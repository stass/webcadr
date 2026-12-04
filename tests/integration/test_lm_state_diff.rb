# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/state_samples"

# lm state-diff on the state contract's base image V (LM::StateSamples)
# and copies of it that differ in one field each: a CPU register, a map
# entry, a word of physical memory, a frame one image records, a disk
# byte and a device field. Each difference is one line naming the field
# and both values; equal images exit 0, differing ones 1, refused ones 2.
class TestLmStateDiff < Minitest::Test
  LM = ENV.fetch("LM")
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  MODEL = ::LM::StateLayout.load(PROFILE)
  V = ::LM::StateSamples.base_images(MODEL, ::LM::StateSamples.prom_sha256(PROFILE)).fetch("V")
  FRAME = 1032

  def state_diff(a, b, *options)
    Dir.mktmpdir do |dir|
      paths = { "a" => a, "b" => b }.map do |name, image|
        File.join(dir, "#{name}.lmstate").tap { File.binwrite(_1, image.is_a?(String) ? image : image.bytes) }
      end
      out, err, status = Open3.capture3(LM, "state-diff", *options, *paths)
      [out.lines(chomp: true), err, status.exitstatus]
    end
  end

  def oct(value) = format("%#o", value)

  # V with the word at byte offset `at` of section tag's payload replaced by value (4 bytes).
  def with_word(tag, at, value) =
    V.with_payload(tag, ::LM::StateSamples.splice(V.payload(tag), at, [value].pack("V")))

  def word(tag, at) = V.payload(tag).byteslice(at, 4).unpack1("V")

  def test_equal_images_compare_equal
    assert_equal [["differences 0"], "", 0], state_diff(V, V)
  end

  def test_a_register_difference_names_the_register_and_both_values
    assert_equal [["CPU upc 0 01234", "differences 1"], "", 1], state_diff(V, V.set("CPU", "cpu", "upc", 0o1234))
  end

  def test_a_count_is_decimal_and_m_memory_is_indexed_by_its_address
    b = V.set("CPU", "cpu", "icount", 1000).set("CPU", "cpu", "m", 0o77, element: 0o12)
    assert_equal [["CPU icount 0 1000", "CPU m[012] 0 077", "differences 2"], "", 1], state_diff(V, b)
  end

  def test_a_map_entry_difference_names_the_entry
    at = 2048 + (4 * 0o17)
    lines, _, status = state_diff(V, with_word("MAPS", at, 0o1234567))
    assert_equal [["MAPS level_2[017] #{oct(word('MAPS', at))} 01234567", "differences 1"], 1], [lines, status]
  end

  def test_a_memory_word_difference_names_the_frame_and_word
    at = 16 + FRAME + 8 + (4 * 0o3)
    lines, _, status = state_diff(V, with_word("PMEM", at, 0o7))
    assert_equal [["PMEM frame 01 word 03 #{oct(word('PMEM', at))} 07", "differences 1"], 1], [lines, status]
  end

  def test_a_frame_only_one_complete_image_records_is_compared_with_zero
    frame = [2, 0].pack("VV") + [0, 0, 0, 0o5].pack("V*") + ("\0".b * (4 * 252))
    pmem = ::LM::StateSamples.splice(V.payload("PMEM"), 8, [3].pack("V")) + frame
    lines, _, status = state_diff(V, V.with_payload("PMEM", pmem))
    assert_equal [["PMEM recorded 2 3", "PMEM frame 02 word 03 0 05", "differences 2"], 1], [lines, status]
  end

  def test_a_frame_only_one_partial_image_records_is_reported_present
    partial = V.without("IMEM").without("DMEM").set("CPU", "cpu", "flags", 1)
    one = partial.with_payload("PMEM", ::LM::StateSamples.splice(V.payload("PMEM"), 8, [1].pack("V"))
                                         .byteslice(0, 16 + FRAME))
    lines, _, status = state_diff(partial, one)
    assert_equal [["PMEM recorded 2 1", "PMEM frame 01 only in A", "differences 2"], 1], [lines, status]
  end

  def test_an_omitted_section_is_reported_once
    partial = V.without("IMEM").set("CPU", "cpu", "flags", 1)
    lines, _, status = state_diff(V, partial)
    assert_equal [["CPU flags 0 01", "IMEM only in A", "differences 2"], 1], [lines, status]
  end

  def test_a_disk_byte_difference_names_the_block_and_byte
    at = 32 + 8 + 10
    old = V.payload("DISK").getbyte(at)
    b = V.with_payload("DISK", ::LM::StateSamples.splice(V.payload("DISK"), at, (old ^ 1).chr))
    lines, _, status = state_diff(V, b)
    assert_equal [["DISK block 0 byte 10 #{oct(old)} #{oct(old ^ 1)}", "differences 1"], 1], [lines, status]
  end

  def test_a_device_field_difference_names_the_device_and_field
    assert_equal [["DEVS IOBD.csr 0 05", "differences 1"], "", 1], state_diff(V, V.set_devs("IOBD", "csr", 5))
  end

  def test_a_partition_name_prints_as_its_bytes
    assert_equal [["IDNT band_name 4c4f4431 4c4f4432", "differences 1"], "", 1],
                 state_diff(V, V.set("IDNT", "idnt", "band_name", "LOD2"))
  end

  def test_max_bounds_the_lines_printed_but_not_the_count
    b = V.set("CPU", "cpu", "upc", 1).set("CPU", "cpu", "unpc", 2).set("CPU", "cpu", "q", 3)
    assert_equal [["CPU q 0 03", "differences 3"], "", 1], state_diff(V, b, "--max", "1")
    assert_equal [["differences 3"], "", 1], state_diff(V, b, "--max", "0")
  end

  def test_a_malformed_image_or_usage_is_refused
    lines, err, status = state_diff(V, V.bytes.byteslice(0, 1000))
    assert_equal [[], 2], [lines, status]
    assert_match(/\Alm state-diff: .*b\.lmstate: rejected by rule F\d+$/, err)
    broken = V.bytes.then { ::LM::StateSamples.splice(_1, _1.bytesize - 1, "x") }
    assert_equal 2, state_diff(V, broken)[2], "a wrong digest"
    Dir.mktmpdir do |dir|
      fifo = File.join(dir, "fifo")
      File.mkfifo(fifo)
      _, err, status = Open3.capture3(LM, "state-diff", fifo, fifo)
      assert_equal [2, "lm: #{fifo}: not a regular file\n"], [status.exitstatus, err]
    end
    [%w[state-diff a], %w[state-diff --max x a b], %w[state-diff --max 1 --max 2 a b],
     %w[state-diff /nonexistent/a /nonexistent/b]].each do |args|
      assert_equal 2, Open3.capture3(LM, *args)[2].exitstatus, args.join(" ")
    end
  end
end
