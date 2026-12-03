# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require_relative "error"

module LM
  # Reads and validates a state image (design 10.3): the header, the six
  # sections in their fixed order, every count, length, address and
  # reserved field, the order of frame and block records, and the closing
  # SHA-256. The image is untrusted: every length is checked against the
  # bytes that remain before anything is read or allocated, and the whole
  # file is bounded by MAX_BYTES.
  #
  # Geometry the image records (words per frame, bytes per disk block, the
  # A-memory window address) is checked against the profile values the
  # caller passes, so an image for another machine is rejected.
  module StateImage
    class ImageError < Error; end
    class ProfileError < Error; end

    MAGIC = "LMSTATE\0".b
    VERSION = 1
    HEADER_BYTES = 32
    SECTION_HEADER_BYTES = 16
    TAGS = %w[IDNT MACH AMEM PMEM DISK END].freeze
    IDNT_BYTES = 160
    MACH_BYTES = 88
    A_WORDS = 1024
    M_WORDS = 32
    PDL_BUFFER_WORDS = 1024
    POINTER_MASK = 0o77777777 # PDL buffer addresses: the 24 mapped bits
    MAX_FRAMES = 1 << 14 # PHT2 frame numbers are 14 bits
    MAX_BYTES = 1 << 30
    DIGEST_BYTES = 32

    # What the image's identity and geometry must match, from the profile
    # tables; max_disk_blocks is the largest pack type's size, the most any
    # disk label can describe.
    Geometry = Data.define(:profile, :frame_words, :block_bytes, :max_disk_blocks, :a_memory_address)

    Partition = Data.define(:name, :start, :size, :sha256)
    Identity = Data.define(:profile, :microcode_version, :block_bytes, :disk_blocks, :disk_sha256,
                           :band, :microload)
    Machine = Data.define(:icount, :pc, :fef, :ap, :sp, :sb, :sg, :pdl_base, :pdl_words, :lc,
                          :interrupt_control, :bus_interrupt_status, :deterministic, :next_tick,
                          :timer_due, :events_delivered, :pdl_pointer, :pdl_head)
    AMemory = Data.define(:address, :a, :m)
    # frames: frame number => 256 words; total: frames of configured memory.
    Memory = Data.define(:frame_words, :total, :frames)
    # blocks: block number => bytes; generation: block writes since the base
    # image; identifier: the host overlay's (hex), nil when the blocks are here.
    Overlay = Data.define(:block_bytes, :generation, :identifier, :blocks)
    Image = Data.define(:identity, :machine, :a_memory, :memory, :overlay, :sha256)

    module_function

    # Parses BYTES (a binary String) and returns an Image, or raises ImageError.
    def parse(bytes, geometry:)
      raise ImageError, "image is #{bytes.bytesize} bytes, over the #{MAX_BYTES}-byte limit" if bytes.bytesize > MAX_BYTES

      bytes = bytes.b
      cursor = Cursor.new(bytes)
      header(cursor, size: bytes.bytesize)
      sections = TAGS.to_h { [_1, section(cursor, _1)] }
      cursor.finish("image after END")
      sha256 = digest(sections.fetch("END"), bytes:)
      identity = identity(sections.fetch("IDNT"), geometry:)
      Image.new(identity:, machine: machine(sections.fetch("MACH")),
                a_memory: a_memory(sections.fetch("AMEM"), geometry:),
                memory: memory(sections.fetch("PMEM"), geometry:),
                overlay: overlay(sections.fetch("DISK"), identity:),
                sha256:)
    end

    # The Geometry the profile tables in DIR (profiles/100, profile "100") give.
    def geometry(dir)
      layout = JSON.parse(File.read(File.join(dir, "layout.json")))
      disk = JSON.parse(File.read(File.join(dir, "disk.json")))
      window = layout.dig("address_windows", "entries").find { _1["window"] == "a_memory" }
      raise ProfileError, "#{dir}/layout.json has no a_memory window" unless window

      Geometry.new(profile: File.basename(dir), frame_words: layout.dig("address_space", "page_size"),
                   block_bytes: disk.dig("block", "words") * 4,
                   max_disk_blocks: disk.dig("geometry", "entries").map { _1.fetch("blocks") }.max,
                   a_memory_address: window.fetch("address"))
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
      raise ImageError, "section count #{count}, expected #{TAGS.size}" unless count == TAGS.size

      recorded = cursor.u64("file size")
      raise ImageError, "header says #{recorded} bytes, the image has #{size}" unless recorded == size

      cursor.zero(8, "header reserved field")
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

    def machine(cursor)
      exact(cursor, MACH_BYTES, "MACH")
      icount = cursor.u64("icount")
      regs = %i[pc fef ap sp sb sg pdl_base pdl_words lc interrupt_control bus_interrupt_status flags]
             .to_h { [_1, cursor.u32(_1.to_s)] }
      events = %i[next_tick timer_due events_delivered].to_h { [_1, cursor.u64(_1.to_s)] }
      pdl = %i[pdl_pointer pdl_head].to_h { [_1, cursor.u32(_1.to_s)] }
      flags = regs.delete(:flags)
      raise ImageError, "MACH flags #{flags} has undefined bits" unless (flags & ~1).zero?

      check_pdl(regs, pdl)
      raise ImageError, "MACH has replayed events without deterministic time" if flags.zero? && events[:events_delivered].positive?

      Machine.new(icount:, deterministic: flags == 1, **regs, **events, **pdl)
    end

    def check_pdl(regs, pdl)
      pdl.each { |name, index| raise ImageError, "#{name} #{index} is not a PDL buffer index" unless index < PDL_BUFFER_WORDS }
      # Live words run from head to pointer inclusive: 1 through 1024.
      index = (pdl[:pdl_pointer] - pdl[:pdl_head]) % PDL_BUFFER_WORDS
      live = index + 1
      raise ImageError, "pdl_words #{regs[:pdl_words]}, the buffer pointers give #{live}" unless regs[:pdl_words] == live

      sp = (regs[:pdl_base] + index) & POINTER_MASK
      raise ImageError, "sp #{regs[:sp].to_s(8)}, the buffer pointers give #{sp.to_s(8)}" unless regs[:sp] == sp
    end

    def a_memory(cursor, geometry:)
      address = cursor.u32("A-memory address")
      expect(address, geometry.a_memory_address, "A-memory window address")
      expect(cursor.u32("A-memory words"), A_WORDS, "A-memory words")
      expect(cursor.u32("M-memory words"), M_WORDS, "M-memory words")
      cursor.zero(4, "AMEM reserved field")
      AMemory.new(address:, a: cursor.words(A_WORDS, "A-memory"), m: cursor.words(M_WORDS, "M-memory"))
        .tap { cursor.finish("AMEM") }
    end

    def memory(cursor, geometry:)
      frame_words = cursor.u32("frame words")
      expect(frame_words, geometry.frame_words, "frame words")
      total = cursor.u32("frames")
      within(total, 1..MAX_FRAMES, "frames")

      count = cursor.u32("frame count")
      cursor.zero(4, "PMEM reserved field")
      frames = records(cursor, "frame", count:, limit: total, record_bytes: 4 * frame_words)
               .transform_values { frame_contents(_1) }
      Memory.new(frame_words:, total:, frames:)
    end

    def frame_contents(bytes)
      bytes.unpack("L<*").tap { raise ImageError, "an all-zero frame is recorded" if _1.all?(&:zero?) }
    end

    def overlay(cursor, identity:)
      block_bytes = cursor.u32("block size")
      expect(block_bytes, identity.block_bytes, "DISK block size")
      count = cursor.u32("block count")
      generation = cursor.u64("write generation")
      raise ImageError, "write generation #{generation} is below the #{count} blocks written" if generation < count

      id = cursor.take(16, "overlay identifier")
      identifier = id.bytes.all?(&:zero?) ? nil : id.unpack1("H*")
      raise ImageError, "#{count} blocks recorded with overlay #{identifier}" if identifier && count.positive?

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

    private_class_method :header, :section, :identity, :partition, :machine, :check_pdl, :a_memory, :memory,
                         :frame_contents, :overlay, :records, :digest, :exact, :within, :expect, :text
  end
end
