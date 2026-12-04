# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require_relative "state_layout"

module LM
  # Validates a state image of version 3 (docs/state-contract.md 2 to 4):
  # the framing, the digest, then every section in file order, applying
  # the reader rules in the contract's order and reporting the first broken
  # rule by its identifier. The image is untrusted: no field is used as a
  # length, count or offset before the rule that bounds it has passed, and
  # the whole file is bounded by the absolute maximum (rule F2), since the
  # validator has no machine to bound it by.
  #
  # The field tables come from the layout file through StateLayout. The C
  # reader (src/image/state_image.c) applies the same rules.
  module StateImage
    # A broken rule: rule is its identifier, such as "F7".
    class RuleError < Error
      attr_reader :rule

      def initialize(rule, message)
        @rule = rule
        super("#{rule}: #{message}")
      end
    end

    MAGIC = "LMSTATE\0".b
    VERSION = 3
    TICK = 16_667
    TOP = 1 << 63
    FRAME_WORDS = 256
    MAX_FRAMES = 15_360
    BLOCK_BYTES = 1024
    MAX_DISK_BLOCKS = 421_000
    PROFILE = "100".ljust(16, "\0").b

    Partition = Data.define(:name, :first, :length, :sha256)
    # What a valid image says, for a person (tools/state-image).
    Summary = Data.define(:size, :partial, :tags, :identity, :cpu, :frames, :recorded_frames,
                          :recorded_blocks, :generation, :overlay)

    # Runs the reader rules over one image. skip names a rule whose check
    # is left out: the seeded run (make check-seeded) uses it to prove each
    # rule's sample fails without its check.
    class Validator
      def initialize(model:, prom_sha256:, skip: nil)
        @model = model
        @prom = prom_sha256.b
        @skip = skip
        @max = 154_528 + (1032 * (MAX_FRAMES + MAX_DISK_BLOCKS)) + model.devs.bytes
      end

      # The bound of rule F2: a host reads no more than this.
      def max_bytes = @max

      def call(bytes)
        bytes = bytes.b
        sections = framing(bytes)
        digest(bytes, sections)
        Contents.new(model: @model, prom: @prom, reject: method(:reject_if), sections:).call
                .then { _1.with(size: bytes.bytesize) }
      end

      private

      def reject_if(rule, broken, message)
        raise RuleError.new(rule, message) if broken && rule != @skip
      end

      # The F rules; the sections as [tag, payload, header offset] in file order.
      def framing(b)
        reject_if("F1", b.bytesize < 32, "shorter than the 32-byte header")
        magic, version, count, size, reserved = b.unpack("a8VVQ<Q<")
        reject_if("F2", size > @max, "file size #{size} above the maximum #{@max}")
        reject_if("F1", size != b.bytesize, "file size #{size}, #{b.bytesize} bytes supplied")
        reject_if("F3", magic != MAGIC, "bad magic")
        reject_if("F4", version != VERSION, "version #{version}")
        reject_if("F5", reserved != 0, "nonzero header reserved field")
        reject_if("F6", !(9..11).cover?(count), "section count #{count}")
        sections, at = read_sections(b, count)
        _, end_payload, = sections.last
        reject_if("F11", end_payload.bytesize != 32, "END length #{end_payload.bytesize}")
        reject_if("F12", at != b.bytesize, "bytes after END")
        sections
      end

      def read_sections(b, count)
        order = @model.sections
        at = 32
        expect = 0
        sections = Array.new(count) do |i|
          reject_if("F7", b.bytesize - at < 16, "section header #{i} cut")
          tag, reserved, length = b.unpack("a4VQ<", offset: at)
          reject_if("F7", length > b.bytesize - at - 16, "section #{tag.inspect} past the end")
          reject_if("F8", length % 8 != 0, "section #{tag.inspect} length #{length}")
          reject_if("F9", reserved != 0, "section #{tag.inspect} reserved field")
          position = next_position(order, expect, tag)
          reject_if("F10", position.nil?, "section #{tag.inspect} out of order")
          reject_if("F10", (tag == "END\0") != (i == count - 1), "END is not the last section")
          expect = position + 1
          at += 16 + length
          [tag.delete("\0"), b.byteslice(at - length, length), at - length - 16]
        end
        [sections, at]
      end

      # The index in the section order of tag, which may follow expect
      # only across optional sections.
      def next_position(order, expect, tag)
        (expect...order.size).each do |j|
          return j if order[j].tag.ljust(4, "\0") == tag
          return nil unless order[j].optional
        end
        nil
      end

      def digest(b, sections)
        _, payload, header = sections.last
        reject_if("D1", Digest::SHA256.digest(b.byteslice(0, header)) != payload, "END digest mismatch")
      end
    end

    # The section rules, in file order.
    class Contents
      def initialize(model:, prom:, reject:, sections:)
        @model = model
        @prom = prom
        @reject = reject
        @sections = sections.to_h { [_1, _2] }
      end

      def call
        idnt = identity(@sections.fetch("IDNT"))
        cpu = cpu(@sections.fetch("CPU"))
        %w[AMEM PDLB MAPS].each { fixed(_1) }
        %w[IMEM DMEM].each { memory(_1, idnt) if @sections.key?(_1) }
        frames, recorded_frames = pmem(@sections.fetch("PMEM"), partial: cpu[:partial])
        blocks, generation, overlay = disk(@sections.fetch("DISK"), partial: cpu[:partial], disk_blocks: idnt[:disk_blocks])
        devs(@sections.fetch("DEVS"))
        Summary.new(size: 0, partial: cpu[:partial], tags: @sections.keys, identity: idnt, cpu:, frames:,
                    recorded_frames:, recorded_blocks: blocks, generation:, overlay:)
      end

      private

      def reject_if(rule, broken, message) = @reject.(rule, broken, message)

      def layout(name) = @model.layout(name)

      def length(tag, payload, want) =
        reject_if("L1", payload.bytesize != want, "#{tag} length #{payload.bytesize}, not #{want}")

      def values(payload, name, base: 0) =
        layout(name).fields.to_h { [_1.name.to_sym, read(payload, _1, base)] }

      def read(payload, field, base)
        bytes = payload.byteslice(base + field.offset, field.bytes)
        code = { 1 => "C", 2 => "v", 4 => "V", 8 => "Q<" }[field.size] unless field.type == "bytes"
        return bytes if code.nil?

        field.count == 1 ? bytes.unpack1(code) : bytes.unpack("#{code}*")
      end

      # R1 and W1 over the layout's fields at base.
      def fields(payload, name, base: 0)
        layout(name).fields.each do |f|
          case f.kind
          when "reserved"
            reject_if("R1", payload.byteslice(base + f.offset, f.bytes).bytes.any?(&:positive?),
                      "nonzero #{name}.#{f.name}")
          when "value"
            stray = Array(read(payload, f, base)).any? { (_1 & ~f.mask) != 0 }
            reject_if("W1", stray, "#{name}.#{f.name} has a bit outside #{format('%o', f.mask)}")
          end
        end
      end

      def identity(p)
        length("IDNT", p, layout("idnt").bytes)
        fields(p, "idnt")
        v = values(p, "idnt")
        reject_if("I1", v[:profile] != PROFILE, "profile #{v[:profile].delete("\0").inspect}")
        reject_if("I2", v[:block_bytes] != BLOCK_BYTES, "#{v[:block_bytes]} bytes per block")
        reject_if("I3", !(1..MAX_DISK_BLOCKS).cover?(v[:disk_blocks]), "#{v[:disk_blocks]} disk blocks")
        parts = %i[band microload].to_h { [_1, partition(v, _1)] }
        reject_if("I5", v[:prom_sha256] != @prom, "PROM digest is not the profile's")
        { disk_blocks: v[:disk_blocks], disk_sha256: v[:disk_sha256], **parts, prom_sha256: v[:prom_sha256],
          imem_sha256: v[:imem_sha256], dmem_sha256: v[:dmem_sha256] }
      end

      def partition(v, part)
        name, first, length = %w[name first length].map { v[:"#{part}_#{_1}"] }
        reject_if("I4", !partition_name?(name), "#{part} name #{name.inspect}")
        reject_if("I4", first + length > v[:disk_blocks], "#{part} past the disk")
        Partition.new(name: name.delete("\0"), first:, length:, sha256: v[:"#{part}_sha256"])
      end

      def partition_name?(name) =
        name.match?(/\A[\x20-\x7e]{1,4}\0*\z/n)

      def cpu(p)
        length("CPU", p, layout("cpu").bytes)
        fields(p, "cpu")
        v = values(p, "cpu")
        reject_if("C1", v[:md_due] > 2, "md_due #{v[:md_due]}")
        cs_absent = v[:bits][5].zero?
        reject_if("C2", (v[:md_due].zero? && v[:md_word] != 0) ||
                        (cs_absent && (v[:cs_address] != 0 || v[:cs_word] != 0)), "an absent pending item is nonzero")
        tick = v[:next_tick]
        reject_if("C3", tick.zero? || tick % TICK != 0 || tick - TICK > v[:vtime], "next_tick #{tick}")
        %i[steps icount vtime timer_due events_delivered].each { count(_1, v[_1]) }
        partial = v[:flags][0] == 1
        reject_if("M1", !partial && !(@sections.key?("IMEM") && @sections.key?("DMEM")),
                  "a complete image omits IMEM or DMEM")
        v.merge(partial:)
      end

      def count(name, value) = reject_if("C4", value >= TOP, "#{name} at or above 2^63")

      def fixed(tag)
        p = @sections.fetch(tag)
        length(tag, p, layout(tag.downcase).bytes)
        fields(p, tag.downcase)
      end

      def memory(tag, idnt)
        fixed(tag)
        reject_if("M2", Digest::SHA256.digest(@sections.fetch(tag)) != idnt[:"#{tag.downcase}_sha256"],
                  "#{tag} does not match IDNT's digest")
      end

      def pmem(p, partial:)
        fixed_part(p, "pmem", 16, "PMEM")
        v = values(p, "pmem")
        reject_if("P1", v[:frame_words] != FRAME_WORDS, "#{v[:frame_words]} words per frame")
        reject_if("P2", !(1..MAX_FRAMES).cover?(v[:frames]), "#{v[:frames]} configured frames")
        reject_if("P3", p.bytesize != 16 + (1032 * v[:recorded]), "#{v[:recorded]} frames in #{p.bytesize} bytes")
        records(p, "pmem", v[:recorded]).each_with_object([-1]) do |(base, number), last|
          reject_if("P4", number <= last[0], "frame #{number} out of order")
          reject_if("P5", number >= v[:frames], "frame #{number} past memory")
          words = p.byteslice(base + 8, 4 * FRAME_WORDS)
          reject_if("P6", !partial && words.bytes.all?(&:zero?), "recorded frame #{number} is all zero")
          last[0] = number
        end
        [v[:frames], v[:recorded]]
      end

      def fixed_part(p, name, minimum, tag)
        reject_if("L2", p.bytesize < minimum, "#{tag} shorter than #{minimum}")
        fields(p, name)
      end

      # Each record of a section in file order, after its R1: [base, number].
      def records(p, name, recorded)
        record = layout(layout(name).records.layout)
        (0...recorded).lazy.map do |i|
          base = layout(name).bytes + (i * record.bytes)
          fields(p, record.name, base:)
          [base, p.byteslice(base, 4).unpack1("V")]
        end
      end

      def disk(p, partial:, disk_blocks:)
        fixed_part(p, "disk", 32, "DISK")
        v = values(p, "disk")
        reject_if("K1", v[:block_bytes] != BLOCK_BYTES, "#{v[:block_bytes]} bytes per block")
        reject_if("K2", p.bytesize != 32 + (1032 * v[:recorded]), "#{v[:recorded]} blocks in #{p.bytesize} bytes")
        count(:generation, v[:generation])
        own = v[:overlay].bytes.all?(&:zero?)
        reject_if("K5", own && !partial && v[:generation] < v[:recorded], "write generation below the recorded blocks")
        reject_if("K6", !own && (v[:recorded].positive? || partial), "an overlay identifier with blocks or partial")
        records(p, "disk", v[:recorded]).each_with_object([-1]) do |(_, number), last|
          reject_if("K3", number <= last[0], "block #{number} out of order")
          reject_if("K4", number >= disk_blocks, "block #{number} past the disk")
          last[0] = number
        end
        [v[:recorded], v[:generation], own ? nil : v[:overlay].unpack1("H*")]
      end

      def devs(p)
        reject_if("L2", p.bytesize < 8, "DEVS shorter than 8")
        version, reserved = p.unpack("VV")
        reject_if("V1", version != @model.devs.version || reserved != 0, "device record version #{version}")
        at = @model.devs.blocks.reduce(8) { |offset, block| device_block(p, offset, block) }
        reject_if("V2", at != p.bytesize, "bytes after the last device block")
      end

      # V2 at the block header, then R1 and V3 on each field, then V4.
      def device_block(p, at, block)
        tag, length = p.bytesize - at >= 8 ? p.unpack("a4V", offset: at) : [nil, nil]
        reject_if("V2", tag != block.tag || length != 4 * block.field_words || p.bytesize - at - 8 < length,
                  "device block #{block.tag} missing, out of order or of the wrong length")
        words = p.byteslice(at + 8, 4 * block.field_words).unpack("V*")
        values = block.fields.to_h do |f|
          run = words[f.word, f.count]
          reject_if("R1", f.reserved && run.any?(&:positive?), "nonzero #{block.tag}.#{f.name}")
          reject_if("V3", run.any? { (_1 & ~f.mask) != 0 }, "#{block.tag}.#{f.name} outside #{format('%o', f.mask)}")
          [f.name.to_sym, f.count == 1 ? run.first : run]
        end
        device_rules(block, values)
        at + 8 + (4 * block.field_words)
      end

      def device_rules(block, v)
        block.fields.each do |f|
          max = f.bounds&.fetch("max")
          reject_if("V4", max && v[f.name.to_sym] > max, "#{block.tag}.#{f.name} above #{max}")
        end
        case block.tag
        when "DSKC" then disk_controller(v)
        when "CHAO" then chaosnet(v)
        end
      end

      # Device contract 2: the reset condition clears command, clp, the disk
      # address and flags 1-4; CCW cycle implies nonexistent memory.
      def disk_controller(v)
        reset = v[:flags][0] == 1
        reject_if("V4", reset && (v[:command] | v[:clp] | v[:disk_address]).nonzero?, "DSKC registers in reset")
        reject_if("V4", reset && (v[:flags] & 0o36).nonzero?, "DSKC flags 1-4 in reset")
        reject_if("V4", v[:flags][3] == 1 && v[:flags][4].zero?, "DSKC CCW cycle without nonexistent memory")
      end

      # Device contract 2.1: with a packet held, the pointer is at most its
      # size, equal to it exactly when receive_empty is set, and csr bit 15
      # is set.
      def chaosnet(v)
        size = v[:receive_size]
        return if size.zero?

        pointer = v[:receive_pointer]
        reject_if("V4", pointer > size, "CHAO receive_pointer past receive_size")
        reject_if("V4", (pointer == size) != (v[:flags][0] == 1), "CHAO receive_empty disagrees with the pointer")
        reject_if("V4", v[:csr][15].zero?, "CHAO csr bit 15 clear with a packet held")
      end
    end
  end
end
