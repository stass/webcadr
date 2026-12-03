# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require_relative "error"

module LM
  # Reads and validates a state image of version 2 (design 10.3, state
  # contract 6.2): the header, the six sections in their fixed order (seven
  # with the optional device record DEVS, state contract 6.3), every
  # count, length, address and reserved field, the MACH rules, the order of
  # frame and block records, and the closing SHA-256. The image is untrusted: every length is checked against the
  # bytes that remain before anything is read or allocated, and the whole
  # file is bounded by MAX_BYTES.
  #
  # Geometry the image records (words per frame, bytes per disk block, the
  # A-memory window address) is checked against the profile values the
  # caller passes, so an image for another machine is rejected; so is the
  # data type field of fef, which must be DTP-FEF-POINTER (word.json).
  module StateImage
    class ImageError < Error; end
    class ProfileError < Error; end

    MAGIC = "LMSTATE\0".b
    VERSION = 2
    HEADER_BYTES = 32
    SECTION_HEADER_BYTES = 16
    TAGS = %w[IDNT MACH AMEM PMEM DISK DEVS END].freeze
    OPTIONAL_TAG = "DEVS"
    IDNT_BYTES = 160
    MACH_BYTES = 160
    A_WORDS = 1024 # M-memory is not recorded: it equals A-memory 0-37 octal
    CONS_CACHE_WORDS = 5
    SCAV_WORDS = 6
    DETERMINISTIC = 1 # MACH flag bits
    PARTIAL = 2
    TICK_US = 16_667 # the 60 Hz tick period in virtual microseconds
    ADDRESS_MASK = 0o77777777 # ap, ipmark, sp and sb: 24-bit addresses
    PC_LIMIT = 1 << 25 # so 4 * pointer(fef) + 2 * pc cannot wrap 32 bits
    MAX_FRAMES = 1 << 14 # PHT2 frame numbers are 14 bits
    MAX_BYTES = 1 << 30
    DIGEST_BYTES = 32

    # What the image's identity and geometry must match, from the profile
    # tables; max_disk_blocks is the largest pack type's size, the most any
    # disk label can describe; data_type_field is the bit range of a word's
    # data type and fef_type the code of DTP-FEF-POINTER.
    Geometry = Data.define(:profile, :frame_words, :block_bytes, :max_disk_blocks, :a_memory_address,
                           :data_type_field, :fef_type)

    Partition = Data.define(:name, :start, :size, :sha256)
    Identity = Data.define(:profile, :microcode_version, :block_bytes, :disk_blocks, :disk_sha256,
                           :band, :microload)
    # The state contract's section 6.1 fields; the flag bits are booleans.
    Machine = Data.define(:icount, :vtime, :next_tick, :timer_due, :events_delivered, :deterministic, :partial,
                          :fef, :pc, :ap, :ipmark, :sp, :sb, :t, :trap_ap_level, :sb_request, :scons_cache,
                          :lcons_cache, :findcore_scan, :aging_scan, :scav, :tv_clock_counter, :bus_status)
    AMemory = Data.define(:address, :a)
    # frames: frame number => 256 words; total: frames of configured memory.
    Memory = Data.define(:frame_words, :total, :frames)
    # blocks: block number => bytes; generation: block writes since the base
    # image; identifier: the host overlay's (hex), nil when the blocks are here.
    Overlay = Data.define(:block_bytes, :generation, :identifier, :blocks)
    # The device record of state contract 6.3, record version 1: rx and tx
    # are the Chaosnet buffers' words up to their lengths, tv the TV memory.
    Devices = Data.define(:tv_control, :iob_csr, :mouse, :chaos_address, :chaos_enables, :rx_next,
                          :clock_latch, :rx, :tx, :tv)
    DEVS_BYTES = 132_144 # decimal
    DEVS_SLOTS = 256
    TV_WORDS = 0o100000
    RX_MAX = 255
    TX_MAX = 253
    # devices: a Devices, or nil when the image has no DEVS.
    Image = Data.define(:identity, :machine, :a_memory, :memory, :overlay, :devices, :sha256)

    module_function

    # Parses BYTES (a binary String) and returns an Image, or raises ImageError.
    def parse(bytes, geometry:)
      raise ImageError, "image is #{bytes.bytesize} bytes, over the #{MAX_BYTES}-byte limit" if bytes.bytesize > MAX_BYTES

      bytes = bytes.b
      cursor = Cursor.new(bytes)
      tags = header(cursor, size: bytes.bytesize)
      sections = tags.to_h { [_1, section(cursor, _1)] }
      cursor.finish("image after END")
      sha256 = digest(sections.fetch("END"), bytes:)
      identity = identity(sections.fetch("IDNT"), geometry:)
      machine = machine(sections.fetch("MACH"), geometry:)
      a_memory = a_memory(sections.fetch("AMEM"), geometry:)
      memory = memory(sections.fetch("PMEM"), geometry:, partial: machine.partial)
      overlay = overlay(sections.fetch("DISK"), identity:, partial: machine.partial)
      devices = sections["DEVS"]&.then { devices(_1) }
      check_scans(machine, memory)
      Image.new(identity:, machine:, a_memory:, memory:, overlay:, devices:, sha256:)
    end

    # The Geometry the profile tables in DIR (profiles/100, profile "100") give.
    def geometry(dir)
      layout = JSON.parse(File.read(File.join(dir, "layout.json")))
      disk = JSON.parse(File.read(File.join(dir, "disk.json")))
      word = JSON.parse(File.read(File.join(dir, "word.json")))
      window = layout.dig("address_windows", "entries").find { _1["window"] == "a_memory" }
      raise ProfileError, "#{dir}/layout.json has no a_memory window" unless window

      Geometry.new(profile: File.basename(dir), frame_words: layout.dig("address_space", "page_size"),
                   block_bytes: disk.dig("block", "words") * 4,
                   max_disk_blocks: disk.dig("geometry", "entries").map { _1.fetch("blocks") }.max,
                   a_memory_address: window.fetch("address"), data_type_field: data_type_field(word),
                   fef_type: word.dig("data_types", "entries").find { _1["name"] == "DTP-FEF-POINTER" }&.fetch("code") ||
                             raise(ProfileError, "#{dir}/word.json has no DTP-FEF-POINTER"))
    end

    def data_type_field(word)
      field = word.dig("q_fields", "entries").find { _1["name"] == "%%Q-DATA-TYPE" }
      raise ProfileError, "word.json has no %%Q-DATA-TYPE" unless field

      field.fetch("position")...(field.fetch("position") + field.fetch("size"))
    end

    # A bounded reader over the image bytes; every read checks the bytes remain.
    class Cursor
      attr_reader :offset

      def initialize(bytes, offset: 0, limit: bytes.bytesize)
        @bytes = bytes
        @offset = offset
        @limit = limit
      end

      def remaining = @limit - @offset

      def take(count, what)
        raise ImageError, "#{what}: needs #{count} bytes at offset #{@offset}, #{remaining} remain" if count > remaining

        @bytes.byteslice(@offset, count).tap { @offset += count }
      end

      def u32(what) = take(4, what).unpack1("L<")
      def u64(what) = take(8, what).unpack1("Q<")
      def words(count, what) = take(4 * count, what).unpack("L<*")

      def zero(count, what)
        raise ImageError, "#{what} is not zero" unless take(count, what).bytes.all?(&:zero?)
      end

      # A sub-cursor over the next COUNT bytes; this cursor moves past them.
      def sub(count, what)
        raise ImageError, "#{what}: length #{count} runs past the image (#{remaining} bytes remain)" if count > remaining

        Cursor.new(@bytes, offset: @offset, limit: @offset + count).tap { @offset += count }
      end

      def finish(what)
        raise ImageError, "#{what}: #{remaining} bytes left over" unless remaining.zero?
      end
    end

    def header(cursor, size:)
      raise ImageError, "not a state image (bad magic)" unless cursor.take(8, "magic") == MAGIC

      version = cursor.u32("version")
      raise ImageError, "unsupported version #{version}" unless version == VERSION

      count = cursor.u32("section count")
      tags = { TAGS.size - 1 => TAGS - [OPTIONAL_TAG], TAGS.size => TAGS }.fetch(count) do
        raise ImageError, "section count #{count}, expected #{TAGS.size - 1} or #{TAGS.size}"
      end

      recorded = cursor.u64("file size")
      raise ImageError, "header says #{recorded} bytes, the image has #{size}" unless recorded == size

      cursor.zero(8, "header reserved field")
      tags
    end

    # The payload of the next section, which must be TAG; skips its padding.
    def section(cursor, tag)
      found = cursor.take(4, "section tag")
      raise ImageError, "section #{found.inspect} where #{tag} belongs" unless found == tag.ljust(4, "\0").b

      cursor.zero(4, "#{tag} reserved field")
      length = cursor.u64("#{tag} length")
      payload = cursor.sub(length, tag)
      cursor.zero((-length) % 8, "#{tag} padding")
      payload
    end

    def identity(cursor, geometry:)
      exact(cursor, IDNT_BYTES, "IDNT")
      profile = text(cursor.take(16, "profile"), "profile")
      expect(profile, geometry.profile, "profile")
      version = cursor.u32("microcode version")
      block_bytes = cursor.u32("block size")
      expect(block_bytes, geometry.block_bytes, "IDNT block size")
      disk_blocks = cursor.u32("disk blocks")
      within(disk_blocks, 1..geometry.max_disk_blocks, "disk blocks")
      cursor.zero(4, "IDNT reserved field")
      disk_sha256 = cursor.take(DIGEST_BYTES, "disk digest").unpack1("H*")
      band, microload = %w[band microload].map { partition(cursor, _1, disk_blocks:) }
      Identity.new(profile:, microcode_version: version, block_bytes:, disk_blocks:, disk_sha256:, band:, microload:)
    end

    def partition(cursor, what, disk_blocks:)
      name = text(cursor.take(4, "#{what} name"), "#{what} name")
      raise ImageError, "#{what} name \"\" is not a partition name" if name.empty?

      start = cursor.u32("#{what} start")
      size = cursor.u32("#{what} size")
      raise ImageError, "#{what} #{name.inspect} (#{start} + #{size}) runs past #{disk_blocks} blocks" if start + size > disk_blocks

      cursor.zero(4, "#{what} reserved field")
      Partition.new(name:, start:, size:, sha256: cursor.take(DIGEST_BYTES, "#{what} digest").unpack1("H*"))
    end

    def machine(cursor, geometry:)
      exact(cursor, MACH_BYTES, "MACH")
      time = %i[icount vtime next_tick timer_due events_delivered].to_h { [_1, cursor.u64(_1.to_s)] }
      flags = cursor.u32("flags")
      regs = %i[fef pc ap ipmark sp sb t trap_ap_level processor_flags].to_h { [_1, cursor.u32(_1.to_s)] }
      caches = %i[scons_cache lcons_cache].to_h { [_1, cursor.words(CONS_CACHE_WORDS, _1.to_s)] }
      scans = %i[findcore_scan aging_scan].to_h { [_1, cursor.u32(_1.to_s)] }
      scav = cursor.words(SCAV_WORDS, "scav")
      tv_clock_counter, bus_status = cursor.words(2, "tv_clock_counter and bus_status")
      raise ImageError, "MACH flags #{flags} has undefined bits" unless (flags & ~(DETERMINISTIC | PARTIAL)).zero?

      processor_flags = regs.delete(:processor_flags)
      raise ImageError, "processor flags #{processor_flags} has undefined bits" unless (processor_flags & ~1).zero?

      check_time(time, deterministic: flags.anybits?(DETERMINISTIC))
      check_stack(regs)
      check_pc(regs, geometry:)
      Machine.new(**time, deterministic: flags.anybits?(DETERMINISTIC), partial: flags.anybits?(PARTIAL),
                  sb_request: processor_flags == 1, **regs, **caches, **scans, scav:, tv_clock_counter:,
                  bus_status:)
    end

    # Without deterministic time every time field is zero; with it, vtime
    # counts every instruction, next_tick is the first tick after vtime and
    # an armed timer is still ahead (state contract 6.2).
    def check_time(time, deterministic:)
      unless deterministic
        set = time.except(:icount).reject { _2.zero? }.keys
        raise ImageError, "MACH has #{set.join(", ")} without deterministic time" unless set.empty?

        return
      end

      time => { icount:, vtime:, next_tick:, timer_due: }
      raise ImageError, "vtime #{vtime} is below icount #{icount}" if vtime < icount
      unless next_tick % TICK_US == 0 && (vtime + 1..vtime + TICK_US).cover?(next_tick)
        raise ImageError, "next_tick #{next_tick} is not the first tick after vtime #{vtime}"
      end
      raise ImageError, "timer_due #{timer_due} is not after vtime #{vtime}" if timer_due.positive? && timer_due <= vtime
    end

    def check_stack(regs)
      wide = %i[ap ipmark sp sb].find { regs[_1] > ADDRESS_MASK }
      raise ImageError, "#{wide} #{regs[wide].to_s(8)} has bits above 24" if wide

      regs => { ap:, ipmark:, sp: }
      raise ImageError, "ap #{ap.to_s(8)}, ipmark #{ipmark.to_s(8)}, sp #{sp.to_s(8)} are out of order" unless ap <= ipmark && ipmark <= sp
    end

    # That pc lies inside the FEF is the engine's fetch check, not the reader's.
    def check_pc(regs, geometry:)
      type = (regs[:fef] >> geometry.data_type_field.begin) & ((1 << geometry.data_type_field.size) - 1)
      raise ImageError, "fef #{regs[:fef].to_s(8)} is not a FEF pointer" unless type == geometry.fef_type
      raise ImageError, "pc #{regs[:pc].to_s(8)} is 2^25 or more" unless regs[:pc] < PC_LIMIT
    end

    # A scan may equal the frame count: it wraps only when it next runs.
    def check_scans(machine, memory)
      %i[findcore_scan aging_scan].each do |scan|
        value = machine.public_send(scan)
        raise ImageError, "#{scan} #{value} is past the #{memory.total} frames" if value > memory.total
      end
    end

    def a_memory(cursor, geometry:)
      address = cursor.u32("A-memory address")
      expect(address, geometry.a_memory_address, "A-memory window address")
      expect(cursor.u32("A-memory words"), A_WORDS, "A-memory words")
      cursor.zero(8, "AMEM reserved fields")
      AMemory.new(address:, a: cursor.words(A_WORDS, "A-memory")).tap { cursor.finish("AMEM") }
    end

    def memory(cursor, geometry:, partial:)
      frame_words = cursor.u32("frame words")
      expect(frame_words, geometry.frame_words, "frame words")
      total = cursor.u32("frames")
      within(total, 1..MAX_FRAMES, "frames")

      count = cursor.u32("frame count")
      cursor.zero(4, "PMEM reserved field")
      frames = records(cursor, "frame", count:, limit: total, record_bytes: 4 * frame_words)
               .transform_values { frame_contents(_1, partial:) }
      Memory.new(frame_words:, total:, frames:)
    end

    # A partial image records every present frame, all-zero ones included.
    def frame_contents(bytes, partial:)
      bytes.unpack("L<*").tap do
        raise ImageError, "an all-zero frame is recorded in a complete image" if !partial && _1.all?(&:zero?)
      end
    end

    def overlay(cursor, identity:, partial:)
      block_bytes = cursor.u32("block size")
      expect(block_bytes, identity.block_bytes, "DISK block size")
      count = cursor.u32("block count")
      generation = cursor.u64("write generation")
      raise ImageError, "write generation #{generation} is below the #{count} blocks written" if generation < count

      id = cursor.take(16, "overlay identifier")
      identifier = id.bytes.all?(&:zero?) ? nil : id.unpack1("H*")
      raise ImageError, "#{count} blocks recorded with overlay #{identifier}" if identifier && count.positive?
      raise ImageError, "a partial image names overlay #{identifier}" if identifier && partial

      blocks = records(cursor, "block", count:, limit: identity.disk_blocks, record_bytes: block_bytes)
      Overlay.new(block_bytes:, generation:, identifier:, blocks:)
    end

    # COUNT records of (u32 number, u32 0, RECORD_BYTES bytes) filling the
    # rest of CURSOR, numbers strictly increasing below LIMIT; returns
    # number => bytes.
    def records(cursor, what, count:, limit:, record_bytes:)
      raise ImageError, "#{count} #{what}s is more than #{limit}" if count > limit

      needed = count * (8 + record_bytes)
      raise ImageError, "#{count} #{what}s need #{needed} bytes, #{cursor.remaining} remain" unless cursor.remaining == needed

      previous = -1
      count.times.to_h do
        number = cursor.u32("#{what} number")
        raise ImageError, "#{what} #{number} is out of order or past #{limit}" unless number > previous && number < limit

        previous = number
        cursor.zero(4, "#{what} #{number} reserved field")
        [number, cursor.take(record_bytes, "#{what} #{number}")]
      end
    end

    # Checks END's SHA-256 of every byte before END's section header.
    def digest(cursor, bytes:)
      exact(cursor, DIGEST_BYTES, "END")
      actual = Digest::SHA256.digest(bytes.byteslice(0, cursor.offset - SECTION_HEADER_BYTES))
      raise ImageError, "END digest does not match the image" unless cursor.take(DIGEST_BYTES, "END digest") == actual

      actual.unpack1("H*")
    end

    # DEVS: every field within the contract's range, each buffer zero from
    # its length on.
    def devices(cursor)
      exact(cursor, DEVS_BYTES, "DEVS")
      expect(cursor.u32("DEVS record version"), 1, "DEVS record version")
      tv_control, iob_csr, mouse1, mouse2, address, enables, rx_len, rx_next, tx_len, clock_latch =
        Array.new(10) { cursor.u32("DEVS field") }
      cursor.zero(4, "DEVS zero word")
      within(tv_control, 0..0o17, "TV control")
      raise ImageError, "IOB CSR #{iob_csr} is not 0, 4 or 5" unless [0, 4, 5].include?(iob_csr)
      [mouse1, mouse2].each { within(_1, 0..0o177777, "mouse register") }
      within(address, 1..0o177777, "Chaosnet address")
      raise ImageError, "Chaosnet enables #{enables} is not 0, 20, 40 or 60" unless [0, 0o20, 0o40, 0o60].include?(enables)
      within(rx_len, 0..RX_MAX, "rx_len")
      within(rx_next, 0..rx_len, "rx_next")
      within(tx_len, 0..TX_MAX, "tx_len")
      rx = buffer(cursor, rx_len, "rx_words")
      tx = buffer(cursor, tx_len, "tx_words")
      Devices.new(tv_control:, iob_csr:, mouse: [mouse1, mouse2], chaos_address: address, chaos_enables: enables,
                  rx_next:, clock_latch:, rx:, tx:, tv: cursor.words(TV_WORDS, "TV memory"))
    end

    def buffer(cursor, length, what)
      slots = cursor.take(2 * DEVS_SLOTS, what).unpack("S<*")
      raise ImageError, "#{what} nonzero from slot #{length} on" unless slots.drop(length).all?(&:zero?)

      slots.take(length)
    end

    def exact(cursor, bytes, what)
      raise ImageError, "#{what} is #{cursor.remaining} bytes, expected #{bytes}" unless cursor.remaining == bytes
    end

    def within(value, range, what)
      raise ImageError, "#{what} #{value} is outside #{range}" unless range.cover?(value)
    end

    def expect(value, wanted, what)
      raise ImageError, "#{what} #{value}, expected #{wanted}" unless value == wanted
    end

    # NUL-padded printable ASCII.
    def text(bytes, what)
      value = bytes.sub(/\0+\z/, "")
      raise ImageError, "#{what} #{value.inspect} is not NUL-padded printable ASCII" unless value.match?(/\A[\x20-\x7e]*\z/n)

      value
    end

    private_class_method :header, :section, :identity, :partition, :machine, :check_time, :check_stack,
                         :check_pc, :check_scans, :a_memory, :memory, :frame_contents, :overlay, :records,
                         :devices, :buffer,
                         :digest, :exact, :within, :expect, :text, :data_type_field
  end
end
