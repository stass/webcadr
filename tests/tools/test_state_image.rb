# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/state_image"

# Builds synthetic version 2 state images in the design 10.3 layout, small enough to
# hold in a test (four frames, a 64-block disk), and checks that valid ones
# read back field for field and that every malformed variant is rejected
# with ImageError.
class TestStateImage < Minitest::Test
  SI = LM::StateImage
  GEOMETRY = SI::Geometry.new(profile: "100", frame_words: 256, block_bytes: 1024, max_disk_blocks: 421_000,
                              a_memory_address: 0o176776000, data_type_field: 25...30, fef_type: 16)
  DISK_BLOCKS = 64

  # Field values of a valid image; tests override one piece at a time.
  def spec(**over) = {
    magic: SI::MAGIC, version: 2, sections: 6, reserved: 0, tags: SI::TAGS, profile: "100",
    block_bytes: 1024, disk_blocks: DISK_BLOCKS, band: ["LOD2", 10, 20], microload: ["MCR1", 2, 4],
    flags: 1, time: [41, 50, 16_667, 0, 0], fef: 0o34002327735, pc: 0o34, stack: [0o634010, 0o634010, 0o634010],
    sb: 0o674004, processor_flags: 0, scans: [4, 0], a_address: 0o176776000, amem_reserved: 0, frame_words: 256,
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

  # MACH as state contract 6.2 lays it out; ap, ipmark and sp are :stack.
  def mach(s) =
    u64(*s[:time]) + u32(s[:flags], s[:fef], s[:pc], *s[:stack], s[:sb], 0o600000000, 0o3200000000,
                         s[:processor_flags]) +
    u32(*(1..5).to_a, *(6..10).to_a, *s[:scans], *(11..16).to_a, 0, 0o6000)

  def amem(s) = u32(s[:a_address], 1024, s[:amem_reserved], 0) + u32(*(0...1024).to_a)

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
    machine = image.machine
    assert_equal [41, 50, 16_667], [machine.icount, machine.vtime, machine.next_tick]
    assert_equal [0o34002327735, 0o34, 0o634010], [machine.fef, machine.pc, machine.ipmark]
    assert machine.deterministic
    refute machine.partial
    refute machine.sb_request
    assert_equal [[1, 2, 3, 4, 5], [6, 7, 8, 9, 10], 4, 0], machine.to_h.values_at(:scons_cache, :lcons_cache, :findcore_scan, :aging_scan)
    assert_equal [(11..16).to_a, 0o6000], [machine.scav, machine.bus_status]
    assert_equal 1023, image.a_memory.a.last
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
    assert_rejected(/unsupported version 1/, build(version: 1))
    assert_rejected(/section count 8/, build(sections: 8))
    assert_rejected(/where DEVS belongs/, build(sections: 7))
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
    # MACH is 160 bytes, a multiple of 8; IDNT is 160; AMEM 4112; corrupt the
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

  def test_machine_flags_are_checked
    assert_rejected(/flags 4/, build(flags: 4))
    assert_rejected(/processor flags 2/, build(processor_flags: 2))
    assert parse(build(processor_flags: 1)).machine.sb_request
    assert parse(build(flags: 3)).machine.partial
  end

  def test_deterministic_time_is_checked
    assert_rejected(/vtime 40 is below icount 41/, build(time: [41, 40, 16_667, 0, 0]))
    assert_rejected(/next_tick 16668 is not/, build(time: [41, 50, 16_668, 0, 0]))
    assert_rejected(/next_tick 33334 is not the first tick after vtime 50/, build(time: [41, 50, 33_334, 0, 0]))
    assert_rejected(/next_tick 16667 is not the first tick after vtime 16667/,
                    build(time: [41, 16_667, 16_667, 0, 0]))
    assert_rejected(/timer_due 50 is not after vtime 50/, build(time: [41, 50, 16_667, 50, 0]))
    assert_equal 51, parse(build(time: [41, 50, 16_667, 51, 0])).machine.timer_due
  end

  def test_time_is_zero_without_deterministic_time
    assert_rejected(/next_tick, events_delivered without deterministic time/,
                    build(flags: 0, time: [41, 0, 16_667, 0, 1]))
    machine = parse(build(flags: 0, time: [41, 0, 0, 0, 0])).machine
    refute machine.deterministic
    assert_equal 41, machine.icount
  end

  def test_stack_pointers_are_checked
    assert_rejected(/ap 100634010 has bits above 24/, build(stack: [0o100634010, 0o634010, 0o634010]))
    assert_rejected(/sb 100000000 has bits above 24/, build(sb: 1 << 24))
    assert_rejected(/are out of order/, build(stack: [0o634010, 0o634011, 0o634010]))
    assert_rejected(/are out of order/, build(stack: [0o634011, 0o634010, 0o634011]))
    assert_equal 0o634011, parse(build(stack: [0o634010, 0o634011, 0o634012])).machine.ipmark
  end

  def test_fef_and_pc_are_checked
    assert_rejected(/fef 1002327735 is not a FEF pointer/, build(fef: 0o1002327735))
    assert_rejected(/pc 200000000 is 2\^25 or more/, build(pc: 1 << 25))
  end

  # A scan may equal the frame count (4 here) but not pass it.
  def test_page_scans_are_bounded_by_configured_memory
    assert_equal 4, parse(build(scans: [4, 4])).machine.aging_scan
    assert_rejected(/findcore_scan 5 is past the 4 frames/, build(scans: [5, 0]))
    assert_rejected(/aging_scan 5 is past the 4 frames/, build(scans: [0, 5]))
  end

  def test_partial_image_records_zero_frames_and_no_overlay
    assert_equal Array.new(256, 0), parse(build(flags: 3, frames: { 1 => 0 })).memory.frames[1]
    assert_rejected(/partial image names overlay/, build(flags: 3, blocks: {}, overlay: "\x01" * 16))
  end

  def test_geometry_must_match_the_profile
    assert_rejected(/A-memory window address/, build(a_address: 0o177000000))
    assert_rejected(/AMEM reserved/, build(amem_reserved: 32))
    assert_rejected(/frame words 128/, build(frame_words: 128, frames: {}))
  end

  def test_frames_are_checked
    assert_rejected(/frame 0 is out of order/, build(frames: { 3 => 1, 0 => 2 }))
    assert_rejected(/frame 4 is out of order or past 4/, build(frames: { 4 => 1 }))
    assert_rejected(/all-zero frame is recorded in a complete image/, build(frames: { 1 => 0 }))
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
