# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/state_image"

# Builds synthetic state images in the design 10.3 layout, small enough to
# hold in a test (four frames, a 64-block disk), and checks that valid ones
# read back field for field and that every malformed variant is rejected
# with ImageError.
class TestStateImage < Minitest::Test
  SI = LM::StateImage
  GEOMETRY = SI::Geometry.new(profile: "100", frame_words: 256, block_bytes: 1024, max_disk_blocks: 421_000,
                              a_memory_address: 0o176776000)
  DISK_BLOCKS = 64

  # Field values of a valid image; tests override one piece at a time.
  def spec(**over) = {
    magic: SI::MAGIC, version: 1, sections: 6, reserved: 0, tags: SI::TAGS, profile: "100",
    block_bytes: 1024, disk_blocks: DISK_BLOCKS, band: ["LOD2", 10, 20], microload: ["MCR1", 2, 4],
    flags: 1, events: [16_667, 0, 0], pdl: { words: 4, pointer: 3, head: 0 }, sp: 0o634010, a_address: 0o176776000, frame_words: 256,
    total: 4, frames: { 0 => 1, 3 => 7 }, blocks: { 5 => 9, 6 => 0 }, generation: 3, overlay: "\0" * 16,
    mutate: nil
  }.merge(over)

  def u32(*values) = values.pack("L<*")
  def u64(*values) = values.pack("Q<*")
  def padded_text(text, size) = text.b.ljust(size, "\0")
  def pad(bytes) = bytes + ("\0" * ((-bytes.bytesize) % 8))

  def partition((label, start, size)) = padded_text(label, 4) + u32(start, size, 0) + Digest::SHA256.digest(label)

  def idnt(s) =
    padded_text(s[:profile], 16) + u32(0o1200000503, s[:block_bytes], s[:disk_blocks], 0) + ("\x11" * 32) +
    partition(s[:band]) + partition(s[:microload])

  def mach(s) =
    u64(41) + u32(0o11537654, 0o34002327735, 0o634010, s[:sp], 0o674004, 0o34601740053, 0o634005,
                  s[:pdl][:words], 0o11537656, 1 << 27, 0o6000, s[:flags]) +
    u64(*s[:events]) + u32(s[:pdl][:pointer], s[:pdl][:head])

  def amem(s) = u32(s[:a_address], 1024, 32, 0) + u32(*(0...1024).to_a) + u32(*(0...32).map { _1 * 3 })

  def pmem(s) =
    u32(s[:frame_words], s[:total], s[:frames].size, 0) +
    s[:frames].map { |number, fill| u32(number, 0) + u32(*Array.new(s[:frame_words], fill)) }.join.b

  def disk(s) =
    u32(1024, s[:blocks].size) + u64(s[:generation]) + s[:overlay].b +
    s[:blocks].map { |number, fill| u32(number, 0) + (fill.chr * 1024) }.join.b

  def build(**over)
    s = spec(**over)
    payloads = { "IDNT" => idnt(s), "MACH" => mach(s), "AMEM" => amem(s), "PMEM" => pmem(s), "DISK" => disk(s) }
    body = s[:tags].first(5).map { |tag| padded_text(tag, 4) + u32(0) + u64(payloads.fetch(tag).bytesize) + pad(payloads.fetch(tag)) }.join.b
    size = 32 + body.bytesize + 16 + 32
    head = s[:magic] + u32(s[:version], s[:sections]) + u64(size, s[:reserved])
    bytes = (head + body + padded_text(s[:tags].last, 4) + u32(0) + u64(32)).b
    bytes = s[:mutate].call(bytes) if s[:mutate]
    bytes + Digest::SHA256.digest(bytes.byteslice(0, bytes.bytesize - 16))
  end

  def parse(bytes) = SI.parse(bytes, geometry: GEOMETRY)

  def assert_rejected(pattern, bytes)
    error = assert_raises(SI::ImageError) { parse(bytes) }
    assert_match pattern, error.message
  end

  def test_valid_image_reads_back_every_section
    image = parse(build)
    assert_equal "100", image.identity.profile
    assert_equal 0o503, image.identity.microcode_version & 0o177777777
    assert_equal SI::Partition.new(name: "LOD2", start: 10, size: 20, sha256: Digest::SHA256.hexdigest("LOD2")),
                 image.identity.band
    assert_equal 41, image.machine.icount
    assert_equal 0o11537654, image.machine.pc
    assert image.machine.deterministic
    assert_equal 4, image.machine.pdl_words
    assert_equal [1023, [0, 3, 93]], [image.a_memory.a.last, image.a_memory.m.values_at(0, 1, 31)]
    assert_equal [0, 3], image.memory.frames.keys
    assert_equal Array.new(256, 7), image.memory.frames[3]
    assert_equal [5, 6], image.overlay.blocks.keys
    assert_equal 3, image.overlay.generation
    assert_equal "\t".b * 1024, image.overlay.blocks[5]
  end

  def test_empty_memory_and_overlay_are_valid
    image = parse(build(frames: {}, blocks: {}, generation: 0))
    assert_empty image.memory.frames
    assert_empty image.overlay.blocks
  end

  def test_header_fields_are_checked
    assert_rejected(/bad magic/, build(magic: "LMSTATX\0".b))
    assert_rejected(/unsupported version 2/, build(version: 2))
    assert_rejected(/section count 7/, build(sections: 7))
    assert_rejected(/header reserved/, build(reserved: 1))
  end

  def test_file_size_must_match
    image = build
    assert_rejected(/header says/, image + "\0" * 8)
    assert_rejected(/header says/, image.byteslice(0, image.bytesize - 8))
  end

  def test_sections_must_come_in_order
    assert_rejected(/"MACH" where IDNT belongs/, build(tags: %w[MACH IDNT AMEM PMEM DISK END]))
    assert_rejected(/where END belongs/, build(tags: %w[IDNT MACH AMEM PMEM DISK DISK]))
  end

  def test_digest_must_match
    image = build.b
    image.setbyte(32 + 16 + 20, image.getbyte(32 + 16 + 20) ^ 1)
    assert_rejected(/END digest/, image)
  end

  def test_section_length_past_the_image_is_rejected
    # IDNT's length field claims more than the file holds.
    assert_rejected(/runs past the image/, build(mutate: ->(b) { b.byteslice(0, 40) + u64(1 << 40) + b.byteslice(48..) }))
  end

  def test_nonzero_padding_is_rejected
    # MACH is 88 bytes, a multiple of 8; IDNT is 160; AMEM 4240; corrupt the
    # reserved word of the first section header instead.
    assert_rejected(/IDNT reserved/, build(mutate: ->(b) { b.byteslice(0, 36) + u32(1) + b.byteslice(40..) }))
  end

  def test_identity_is_checked
    assert_rejected(/profile/, build(profile: "10\x01"))
    assert_rejected(/profile 999, expected 100/, build(profile: "999"))
    assert_rejected(/profile , expected 100/, build(profile: ""))
    assert_rejected(/IDNT block size 512/, build(block_bytes: 512))
    assert_rejected(/band "LOD2" \(60 \+ 20\) runs past 64/, build(band: ["LOD2", 60, 20]))
    assert_rejected(/microload/, build(microload: ["MCR1", 0xffff_ffff, 2]))
  end

  def test_disk_size_is_bounded_by_the_largest_pack
    assert_rejected(/disk blocks 0 is outside 1\.\.421000/, build(disk_blocks: 0, band: ["LOD2", 0, 0], microload: ["MCR1", 0, 0]))
    assert_rejected(/disk blocks 421001 is outside 1\.\.421000/, build(disk_blocks: 421_001))
    assert_equal 421_000, parse(build(disk_blocks: 421_000)).identity.disk_blocks
  end

  def test_partition_names_must_not_be_empty
    assert_rejected(/band name "" is not/, build(band: ["", 10, 20]))
    assert_rejected(/microload name "" is not/, build(microload: ["", 2, 4]))
  end

  def test_machine_state_is_checked
    assert_rejected(/flags 3/, build(flags: 3))
    assert_rejected(/replayed events without deterministic time/, build(flags: 0, events: [16_667, 0, 1]))
    assert_rejected(/sp 634010, the buffer pointers give 634007/, build(pdl: { words: 3, pointer: 2, head: 0 }))
    assert_rejected(/pdl_words 5/, build(pdl: { words: 5, pointer: 3, head: 0 }))
    assert_rejected(/pdl_head 1024/, build(pdl: { words: 4, pointer: 3, head: 1024 }))
  end

  def test_timing_fields_are_free_without_deterministic_time
    machine = parse(build(flags: 0, events: [16_667, 33_334, 0])).machine
    refute machine.deterministic
    assert_equal [16_667, 33_334, 0], [machine.next_tick, machine.timer_due, machine.events_delivered]
  end

  # Live words run from head to pointer inclusive, so a full buffer holds
  # 1024 and an empty one cannot be written.
  def test_pdl_buffer_live_count_spans_head_to_pointer
    full = parse(build(pdl: { words: 1024, pointer: 1023, head: 0 }, sp: 0o634005 + 1023)).machine
    assert_equal 1024, full.pdl_words
    wrapped = parse(build(pdl: { words: 1024, pointer: 4, head: 5 }, sp: 0o634005 + 1023)).machine
    assert_equal 1024, wrapped.pdl_words
    assert_rejected(/pdl_words 0, the buffer pointers give 1024/,
                    build(pdl: { words: 0, pointer: 1023, head: 0 }, sp: 0o634005 + 1023))
    assert_rejected(/pdl_words 0, the buffer pointers give 1/, build(pdl: { words: 0, pointer: 0, head: 0 }, sp: 0o634005))
  end

  def test_geometry_must_match_the_profile
    assert_rejected(/A-memory window address/, build(a_address: 0o177000000))
    assert_rejected(/frame words 128/, build(frame_words: 128, frames: {}))
  end

  def test_frames_are_checked
    assert_rejected(/frame 0 is out of order/, build(frames: { 3 => 1, 0 => 2 }))
    assert_rejected(/frame 4 is out of order or past 4/, build(frames: { 4 => 1 }))
    assert_rejected(/all-zero frame/, build(frames: { 1 => 0 }))
    assert_rejected(/3 frames is more than 2/, build(total: 2, frames: { 0 => 1, 1 => 1, 2 => 1 }))
    assert_rejected(/frames 32768 is outside 1\.\.16384/, build(total: 1 << 15))
    assert_rejected(/frames 0 is outside 1\.\.16384/, build(total: 0, frames: {}))
  end

  def test_disk_overlay_is_checked
    assert_rejected(/block 64 is out of order or past 64/, build(blocks: { 64 => 1 }, generation: 1))
    assert_rejected(/block 5 is out of order/, build(blocks: { 6 => 1, 5 => 1 }))
    assert_rejected(/write generation 1 is below the 2/, build(generation: 1))
    assert_rejected(/2 blocks recorded with overlay/, build(overlay: "\x01" * 16))
  end

  def test_overlay_identifier_stands_for_the_blocks
    image = parse(build(blocks: {}, generation: 7, overlay: "\xab" * 16))
    assert_equal "ab" * 16, image.overlay.identifier
    assert_equal 7, image.overlay.generation
    assert_nil parse(build).overlay.identifier
  end

  def test_truncation_at_any_section_is_rejected
    image = build
    [0, 7, 31, 40, 200, 400, image.bytesize - 33].each do |length|
      assert_raises(SI::ImageError) { parse(image.byteslice(0, length)) }
    end
  end

  # Corrupts bytes before the digest is computed, so the digest matches and
  # the structural and field checks behind it are what must reject.
  def test_random_corruption_raises_only_image_errors
    random = Random.new(1)
    corrupt = lambda do |bytes|
      bytes.dup.tap { |copy| 3.times { copy.setbyte(random.rand(copy.bytesize), random.rand(256)) } }
    end
    outcomes = Array.new(300) do
      parse(build(frames: { 0 => 1 }, blocks: { 1 => 2 }, generation: 1, mutate: corrupt))
      :accepted
    rescue SI::ImageError
      :rejected
    end
    assert_includes outcomes, :rejected
  end

  def test_geometry_comes_from_the_profile_tables
    assert_equal GEOMETRY, SI.geometry(File.expand_path("../../profiles/100", __dir__))
  end
end
