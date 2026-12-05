# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require_relative "state_layout"

module LM
  # The reader-rule samples of docs/state-contract.md section 4: the valid
  # base images V (complete), Vp (partial) and Vt (`vtime` below `icount`),
  # and for every rule the samples that break it and nothing else. Each change is made through the
  # layout file (StateLayout), so a field missing from a reader's table
  # fails its sample. Both readers, the C reader's unit test and the Ruby
  # validator's, take their samples from here.
  module StateSamples
    # One rejected sample. limit is the host's bound for the C reader (nil:
    # the absolute maximum); c_only marks a sample the Ruby validator, which
    # has no host limit, does not take.
    Sample = Data.define(:name, :rule, :bytes, :limit, :c_only)

    FRAMES = 4            # the configured frames of V and of the C reader's core
    DISK_BLOCKS = 8       # V's base disk: 8 all-zero blocks
    BLOCK_BYTES = 1024
    FRAME_WORDS = 256
    TICK = 16_667
    TOP = 1 << 63
    PROM = "promh.mcr"    # the profile's PROM image in sources.lock

    # An image as its sections, [tag, payload] in file order. Every change
    # returns a new Image; serialising writes the header and END.
    class Image
      attr_reader :sections

      def initialize(model, sections)
        @model = model
        @sections = sections.map { |tag, payload| [tag, payload.b.freeze].freeze }.freeze
      end

      def payload(tag) = sections.assoc(tag)&.last

      def with_payload(tag, payload) = Image.new(@model, sections.map { _1 == tag ? [_1, payload] : [_1, _2] })

      def without(tag) = Image.new(@model, sections.reject { _1.first == tag })

      # Field name of the layout at offset base of the payload of tag, one
      # element of it, set to value (an Integer or a String of its bytes).
      def set(tag, layout, name, value, element: 0, base: 0)
        field = @model.layout(layout).fields.find { _1.name == name } or raise Error, "no field #{layout}.#{name}"
        at = base + field.offset + (element * field.size)
        with_payload(tag, StateSamples.splice(payload(tag), at, StateSamples.encode(value, field.size)))
      end

      def get(tag, layout, name, element: 0, base: 0)
        field = @model.layout(layout).fields.find { _1.name == name }
        StateSamples.decode(payload(tag).byteslice(base + field.offset + (element * field.size), field.size))
      end

      # A field of record i of PMEM (frame) or DISK (block).
      def set_record(tag, i, name, value)
        layout = @model.layout(tag == "PMEM" ? "pmem" : "disk")
        set(tag, layout.records.layout, name, value, base: layout.bytes + (i * @model.layout(layout.records.layout).bytes))
      end

      # A field of a device block in DEVS.
      def set_devs(block_tag, name, value, element: 0)
        with_payload("DEVS", StateSamples.splice(payload("DEVS"), devs_offset(block_tag, name, element),
                                                 [value].pack("V")))
      end

      def devs_offset(block_tag, name, element = 0)
        blocks = @model.devs.blocks
        block = blocks.find { _1.tag == block_tag }
        field = block.fields.find { _1.name == name }
        8 + (4 * blocks.take_while { _1 != block }.sum(&:words)) + (4 * (2 + field.word + element))
      end

      # The bytes: header (count sections, END included, and the file's size) and END, its
      # digest computed over every byte before its section header unless
      # the END payload is given.
      def bytes(count: sections.size + 1, end_payload: nil)
        body = sections.reject { _1.first == "END" }.map { StateSamples.section(_1, _2) }.join
        total = 32 + body.bytesize + 16 + (end_payload&.bytesize || 32)
        head = ["LMSTATE\0".b, 3, count, total, 0].pack("a8VVQ<Q<")
        digest = end_payload || Digest::SHA256.digest(head + body)
        head + body + StateSamples.section("END", digest)
      end
    end

    module_function

    def encode(value, size) =
      value.is_a?(String) ? value.b.ljust(size, "\0") : [value].pack({ 1 => "C", 2 => "v", 4 => "V", 8 => "Q<" }.fetch(size))

    # An integer field's value, or a byte field's bytes.
    def decode(bytes) = { 1 => "C", 2 => "v", 4 => "V", 8 => "Q<" }[bytes.bytesize]&.then { bytes.unpack1(_1) } || bytes

    def splice(string, at, bytes) = string.byteslice(0, at) + bytes + string.byteslice((at + bytes.bytesize)..)

    def section(tag, payload) = [tag, 0, payload.bytesize].pack("a4VQ<") + payload

    def absolute_max(model) = 154_528 + (1032 * (15_360 + 421_000)) + model.devs.bytes

    def prom_sha256(profile_dir)
      lock = JSON.parse(File.read(File.join(profile_dir, "sources.lock")))
      entry = lock.fetch("fixtures").find { _1.fetch("path").end_with?("/#{PROM}") }
      entry or raise Error, "sources.lock pins no #{PROM}"
      [entry.fetch("sha256")].pack("H*")
    end

    # Deterministic words within mask: a word i of an array.
    def pattern(i, mask, salt) = ((i + 1) * 0x9E37_79B9_7F4A_7C15 + salt) & mask

    def words(count, size, mask, salt) =
      Array.new(count) { pattern(_1, mask, salt) }.pack({ 1 => "C*", 4 => "V*", 8 => "Q<*" }.fetch(size))

    def base(model, prom_sha256)
      zero = ->(blocks) { Digest::SHA256.digest("\0".b * (blocks * BLOCK_BYTES)) }
      imem = words(16_384, 8, (1 << 48) - 1, 1)
      dmem = words(2048, 4, (1 << 17) - 1, 2)
      image = Image.new(model, [
        ["IDNT", "\0".b * 256], ["CPU", "\0".b * 384],
        ["AMEM", words(1024, 4, 0xffff_ffff, 3)], ["PDLB", words(1024, 4, 0xffff_ffff, 4)],
        ["MAPS", words(2048, 1, 0x1f, 5) + words(1024, 4, 0xff_ffff, 6)],
        ["IMEM", imem], ["DMEM", dmem],
        ["PMEM", [FRAME_WORDS, FRAMES, 2, 0].pack("V4") + frame(0, 7) + frame(1, 8)],
        ["DISK", [BLOCK_BYTES, 2, 2].pack("VVQ<") + ("\0".b * 16) + block(0, 9) + block(1, 10)],
        ["DEVS", devs(model)]
      ])
      image.set("IDNT", "idnt", "profile", "100")
           .set("IDNT", "idnt", "block_bytes", BLOCK_BYTES).set("IDNT", "idnt", "disk_blocks", DISK_BLOCKS)
           .set("IDNT", "idnt", "disk_sha256", zero.(DISK_BLOCKS))
           .set("IDNT", "idnt", "band_name", "LOD1").set("IDNT", "idnt", "band_first", 4)
           .set("IDNT", "idnt", "band_length", 2).set("IDNT", "idnt", "band_sha256", zero.(2))
           .set("IDNT", "idnt", "microload_name", "MCR1").set("IDNT", "idnt", "microload_first", 6)
           .set("IDNT", "idnt", "microload_length", 2).set("IDNT", "idnt", "microload_sha256", zero.(2))
           .set("IDNT", "idnt", "prom_sha256", prom_sha256)
           .set("IDNT", "idnt", "imem_sha256", Digest::SHA256.digest(imem))
           .set("IDNT", "idnt", "dmem_sha256", Digest::SHA256.digest(dmem))
           .set("CPU", "cpu", "next_tick", TICK)
    end

    def frame(number, salt) = [number, 0].pack("VV") + words(FRAME_WORDS, 4, 0xffff_ffff, salt)

    def block(number, salt) = [number, 0].pack("VV") + words(BLOCK_BYTES, 1, 0xff, salt)

    # The device record after reset: every field 0 but the disk controller's
    # reset condition and the Chaosnet interface's receive_empty.
    def devs(model)
      blocks = model.devs.blocks.map { [_1.tag, 4 * _1.field_words].pack("a4V") + ("\0".b * (4 * _1.field_words)) }
      image = Image.new(model, [["DEVS", [model.devs.version, 0].pack("VV") + blocks.join]])
      image.set_devs("DSKC", "flags", 1).set_devs("CHAO", "flags", 1).payload("DEVS")
    end

    # Vp: V with flags bit 0, IMEM and DMEM omitted and frame 1 all zero.
    def partial(v)
      pmem = v.payload("PMEM").byteslice(0, 16 + 1032) + [1, 0].pack("VV") + ("\0".b * (4 * FRAME_WORDS))
      v.without("IMEM").without("DMEM").set("CPU", "cpu", "flags", 1).with_payload("PMEM", pmem)
    end

    # Every sample of section 4, in the order of its tables.
    def samples(model, prom_sha256)
      v = base(model, prom_sha256)
      vp = partial(v)
      ok = ->(name, rule, image, **opts) { Sample.new(name:, rule:, bytes: image.bytes(**opts), limit: nil, c_only: false) }
      raw = ->(name, rule, bytes, limit: nil, c_only: false) { Sample.new(name:, rule:, bytes:, limit:, c_only:) }
      [*framing(model, v, vp, raw), *digest(v, raw), *lengths(v, ok), *reserved(model, v, ok),
       *widths(model, v, ok), *identity(v, ok), *cpu(v, ok), *presence(v, ok), *pmem(v, ok),
       *disk(v, vp, ok), *device_record(model, v, ok)]
    end

    # V, Vp, and Vt: V with icount 7 and vtime 6. No rule relates `vtime` to
    # `icount` (state contract 1.4), so every reader accepts it.
    def base_images(model, prom_sha256) =
      base(model, prom_sha256).then do |v|
        { "V" => v, "Vp" => partial(v), "Vt" => v.set("CPU", "cpu", "icount", 7).set("CPU", "cpu", "vtime", 6) }
      end

    # Overwrites the bytes at offset.
    def patch(bytes, at, value) = splice(bytes, at, value)

    def section_at(image, tag) = 32 + image.sections.take_while { _1.first != tag }.sum { 16 + _2.bytesize }

    def framing(model, v, vp, raw)
      b = v.bytes
      size = b.bytesize
      cut = section_at(v, "END")
      [raw.("short-header", "F1", b.byteslice(0, 31)),
       raw.("size-mismatch", "F1", patch(b, 16, [size + 8].pack("Q<"))),
       raw.("size-over-max", "F2", patch(b, 16, [absolute_max(model) + 8].pack("Q<"))),
       raw.("size-over-limit", "F2", b, limit: size - 8, c_only: true),
       raw.("bad-magic", "F3", patch(b, 0, "X")),
       raw.("version-2", "F4", patch(b, 8, [2].pack("V"))),
       raw.("header-reserved", "F5", patch(b, 24, "\1")),
       raw.("count-8", "F6", patch(b, 12, [8].pack("V"))),
       raw.("count-12", "F6", patch(b, 12, [12].pack("V"))),
       raw.("header-cut", "F7", patch(b.byteslice(0, cut), 16, [cut].pack("Q<"))),
       raw.("length-past-end", "F7", patch(b, cut + 8, [40].pack("Q<"))),
       raw.("length-huge", "F7", patch(b, section_at(v, "PMEM") + 8, [(1 << 64) - 8].pack("Q<"))),
       raw.("length-unaligned", "F8", patch(b, section_at(v, "IDNT") + 8, [257].pack("Q<"))),
       raw.("section-reserved", "F9", patch(b, section_at(v, "CPU") + 4, "\1")),
       raw.("tag-swap", "F10", patch(patch(b, section_at(v, "AMEM"), "PDLB"), section_at(v, "PDLB"), "AMEM")),
       raw.("tag-repeat", "F10", patch(b, section_at(v, "PDLB"), "AMEM")),
       raw.("missing-amem", "F10", v.without("AMEM").bytes),
       raw.("count-10", "F10", patch(b, 12, [10].pack("V"))),
       raw.("end-early", "F10", vp.bytes(count: 10)),
       raw.("end-length", "F11", v.bytes(end_payload: b.byteslice(-32, 32) + ("\0".b * 8))),
       raw.("trailing", "F12", patch(b + ("\0".b * 8), 16, [size + 8].pack("Q<")))]
    end

    def digest(v, raw)
      b = v.bytes
      flip = ->(at) { patch(b, at, (b.getbyte(at) ^ 1).chr) }
      [raw.("digest-body", "D1", flip.(section_at(v, "AMEM") + 16)),
       raw.("digest-end", "D1", flip.(b.bytesize - 1))]
    end

    def lengths(v, ok)
      fixed = %w[IDNT CPU AMEM PDLB MAPS IMEM DMEM].map do |tag|
        image = v.with_payload(tag, v.payload(tag) + ("\0".b * 8))
        image = redigest(image, tag) if %w[IMEM DMEM].include?(tag)
        ok.("length-#{tag.downcase}", "L1", image)
      end
      fixed + [["PMEM", 8], ["DISK", 24], ["DEVS", 0]].map do |tag, keep|
        ok.("short-#{tag.downcase}", "L2", v.with_payload(tag, v.payload(tag).byteslice(0, keep)))
      end
    end

    def reserved(model, v, ok)
      fixed = { "IDNT" => "idnt", "CPU" => "cpu", "PMEM" => "pmem" }.flat_map do |tag, layout|
        model.layout(layout).fields.select { _1.kind == "reserved" }.map do |f|
          ok.("reserved-#{layout}-#{f.name}", "R1", v.set(tag, layout, f.name, 1))
        end
      end
      devs = model.devs.blocks.flat_map do |b|
        b.fields.select(&:reserved).map { ok.("reserved-devs-#{b.tag}-#{_1.name}", "R1", v.set_devs(b.tag, _1.name, 1)) }
      end
      fixed + [ok.("reserved-frame-reserved", "R1", v.set_record("PMEM", 1, "reserved", 1)),
               ok.("reserved-block-reserved", "R1", v.set_record("DISK", 1, "reserved", 1))] + devs
    end

    # The lowest bit outside a mask of a storage of size bytes, or nil.
    def outside(mask, size) = (0...(8 * size)).find { mask[_1].zero? }&.then { 1 << _1 }

    def widths(model, v, ok)
      { "IDNT" => "idnt", "CPU" => "cpu", "MAPS" => "maps", "IMEM" => "imem", "DMEM" => "dmem" }
        .flat_map do |tag, layout|
          model.layout(layout).fields.select { _1.kind == "value" }.filter_map do |f|
            bit = outside(f.mask, f.size) or next
            last = f.count - 1
            image = v.set(tag, layout, f.name, v.get(tag, layout, f.name, element: last) | bit, element: last)
            image = image.set("CPU", "cpu", "bits", 1 << 5) if %w[cs_address cs_word].include?(f.name)
            image = redigest(image, tag) if %w[IMEM DMEM].include?(tag)
            ok.("width-#{layout}-#{f.name}", "W1", image)
          end
        end
    end

    def redigest(image, tag) =
      image.set("IDNT", "idnt", "#{tag.downcase}_sha256", Digest::SHA256.digest(image.payload(tag)))

    def identity(v, ok)
      flip = v.get("IDNT", "idnt", "prom_sha256", element: 0)
      [ok.("profile", "I1", v.set("IDNT", "idnt", "profile", "101")),
       ok.("block-bytes", "I2", v.set("IDNT", "idnt", "block_bytes", 512)),
       ok.("disk-blocks-0", "I3", v.set("IDNT", "idnt", "disk_blocks", 0)),
       ok.("disk-blocks-over", "I3", v.set("IDNT", "idnt", "disk_blocks", 421_001)),
       ok.("band-name-empty", "I4", v.set("IDNT", "idnt", "band_name", "\0\0\0\0")),
       ok.("band-name-gap", "I4", v.set("IDNT", "idnt", "band_name", "A\0B\0")),
       ok.("microload-past-disk", "I4", v.set("IDNT", "idnt", "microload_first", DISK_BLOCKS)
                                          .set("IDNT", "idnt", "microload_length", 1)),
       ok.("band-wrap", "I4", v.set("IDNT", "idnt", "band_first", 0xffff_ffff).set("IDNT", "idnt", "band_length", 2)),
       ok.("prom-digest", "I5", v.set("IDNT", "idnt", "prom_sha256", flip_bit(flip)))]
    end

    def flip_bit(bytes) = (bytes.getbyte(0) ^ 1).chr + bytes.byteslice(1..)

    def cpu(v, ok)
      set = ->(name, value, image = v) { image.set("CPU", "cpu", name, value) }
      counts = %w[steps icount vtime timer_due events_delivered].map { ok.("count-#{_1}", "C4", set.(_1, TOP)) }
      [ok.("md-due-3", "C1", set.("md_due", 3)),
       ok.("md-word-absent", "C2", set.("md_word", 1)),
       ok.("cs-address-absent", "C2", set.("cs_address", 1)),
       ok.("cs-word-absent", "C2", set.("cs_word", 1)),
       ok.("tick-zero", "C3", set.("next_tick", 0)),
       ok.("tick-unaligned", "C3", set.("next_tick", TICK + 1, set.("vtime", 1))),
       ok.("tick-ahead", "C3", set.("next_tick", 2 * TICK)),
       *counts,
       ok.("count-generation", "C4", v.set("DISK", "disk", "generation", TOP))]
    end

    def presence(v, ok)
      [ok.("omit-imem-complete", "M1", v.without("IMEM")),
       ok.("omit-dmem-complete", "M1", v.without("DMEM")),
       ok.("imem-digest", "M2", v.set("IDNT", "idnt", "imem_sha256", flip_bit(v.get("IDNT", "idnt", "imem_sha256")))),
       ok.("dmem-digest", "M2", v.set("IDNT", "idnt", "dmem_sha256", flip_bit(v.get("IDNT", "idnt", "dmem_sha256"))))]
    end

    def pmem(v, ok)
      number = ->(a, b) { v.set_record("PMEM", 0, "number", a).set_record("PMEM", 1, "number", b) }
      zero = v.payload("PMEM").byteslice(0, 16 + 1032 + 8) + ("\0".b * (4 * FRAME_WORDS))
      [ok.("frame-words", "P1", v.set("PMEM", "pmem", "frame_words", 512)),
       ok.("frames-0", "P2", v.set("PMEM", "pmem", "frames", 0)),
       ok.("frames-over", "P2", v.set("PMEM", "pmem", "frames", 15_361)),
       ok.("frames-count", "P3", v.set("PMEM", "pmem", "recorded", 3)),
       ok.("frames-count-huge", "P3", v.set("PMEM", "pmem", "recorded", 0xffff_ffff)),
       ok.("frame-order", "P4", number.(1, 0)),
       ok.("frame-repeat", "P4", number.(0, 0)),
       ok.("frame-past-memory", "P5", number.(0, FRAMES)),
       ok.("zero-frame", "P6", v.with_payload("PMEM", zero))]
    end

    def disk(v, vp, ok)
      number = ->(a, b) { v.set_record("DISK", 0, "number", a).set_record("DISK", 1, "number", b) }
      overlay = "\1".b + ("\0".b * 15)
      no_blocks = vp.with_payload("DISK", vp.payload("DISK").byteslice(0, 32)).set("DISK", "disk", "recorded", 0)
      [ok.("disk-block-bytes", "K1", v.set("DISK", "disk", "block_bytes", 512)),
       ok.("blocks-count", "K2", v.set("DISK", "disk", "recorded", 3).set("DISK", "disk", "generation", 3)),
       ok.("blocks-count-huge", "K2", v.set("DISK", "disk", "recorded", 0xffff_ffff)
                                        .set("DISK", "disk", "generation", 0xffff_ffff)),
       ok.("block-order", "K3", number.(1, 0)),
       ok.("block-repeat", "K3", number.(0, 0)),
       ok.("block-past-disk", "K4", number.(0, DISK_BLOCKS)),
       ok.("disk-generation", "K5", v.set("DISK", "disk", "generation", 1)),
       ok.("overlay-with-blocks", "K6", v.set("DISK", "disk", "overlay", overlay)),
       ok.("overlay-partial", "K6", no_blocks.set("DISK", "disk", "overlay", overlay))]
    end

    def device_record(model, v, ok)
      devs = v.payload("DEVS")
      blocks = model.devs.blocks
      first, second = blocks.take(2).map { |b| devs.byteslice(v.devs_offset(b.tag, b.fields.first.name) - 8, 4 * b.words) }
      tail = devs.byteslice((8 + first.bytesize + second.bytesize)..)
      length = 8 + 4 # the first block's byte length
      chaos = v.devs_offset("CHAO", model.devs.blocks.last.fields.first.name) - 8
      [ok.("devs-version", "V1", v.with_payload("DEVS", patch(devs, 0, [model.devs.version + 1].pack("V")))),
       ok.("devs-reserved", "V1", v.with_payload("DEVS", patch(devs, 4, [1].pack("V")))),
       ok.("devs-block-order", "V2", v.with_payload("DEVS", devs.byteslice(0, 8) + second + first + tail)),
       ok.("devs-block-length", "V2",
           v.with_payload("DEVS", patch(devs, length, [devs.byteslice(length, 4).unpack1("V") + 4].pack("V")))),
       ok.("devs-trailing", "V2", v.with_payload("DEVS", devs + ("\0".b * 8))),
       ok.("devs-missing-block", "V2", v.with_payload("DEVS", devs.byteslice(0, chaos))),
       ok.("devs-cut-block", "V2", v.with_payload("DEVS", devs.byteslice(0, chaos + 16))),
       *device_masks(model, v, ok), *device_rules(v, ok)]
    end

    # One sample per narrowed field, plus interrupt-status bit 14, the
    # derived Xbus line, whose lowest outside bit (1) would not show it.
    def device_masks(model, v, ok)
      model.devs.blocks.flat_map do |b|
        b.fields.reject(&:reserved).filter_map do |f|
          bit = outside(f.mask, 4) or next
          ok.("devs-mask-#{b.tag}-#{f.name}", "V3", v.set_devs(b.tag, f.name, bit, element: f.count - 1))
        end
      end + [ok.("devs-mask-BUSI-xbus-line", "V3", v.set_devs("BUSI", "interrupt_status", 1 << 14))]
    end

    # One sample per rule of devs_fields (device contract 2 and 2.1).
    # V holds the reset condition (DSKC flags 1) and receive_empty (CHAO
    # flags 1) with every other field 0.
    def device_rules(v, ok)
      chaos = ->(size:, pointer:, empty:, csr:) {
        v.set_devs("CHAO", "receive_size", size).set_devs("CHAO", "receive_pointer", pointer)
         .set_devs("CHAO", "flags", empty).set_devs("CHAO", "csr", csr)
      }
      [*%w[command clp disk_address].map { ok.("devs-rule-DSKC-#{_1}", "V4", v.set_devs("DSKC", _1, 1)) },
       ok.("devs-rule-DSKC-flags-reset", "V4", v.set_devs("DSKC", "flags", 3)),
       ok.("devs-rule-DSKC-flags-ccw", "V4", v.set_devs("DSKC", "flags", 8)),
       ok.("devs-rule-CHAO-receive_size", "V4", v.set_devs("CHAO", "receive_size", 4097)),
       ok.("devs-rule-CHAO-receive_pointer-bound", "V4", v.set_devs("CHAO", "receive_pointer", 4097)),
       ok.("devs-rule-CHAO-receive_pointer-size", "V4", chaos.(size: 2, pointer: 3, empty: 0, csr: 0x8000)),
       ok.("devs-rule-CHAO-receive_pointer-empty", "V4", chaos.(size: 2, pointer: 1, empty: 1, csr: 0x8000)),
       ok.("devs-rule-CHAO-csr", "V4", chaos.(size: 2, pointer: 2, empty: 1, csr: 0)),
       ok.("devs-rule-CHAO-transmit_pointer", "V4", v.set_devs("CHAO", "transmit_pointer", 4095))]
    end
  end
end
