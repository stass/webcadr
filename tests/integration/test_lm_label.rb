# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm label` on files it must refuse and on small synthetic images, to
# check its host side: size and file-type refusals, escaping of label
# bytes, and the exit status when a band header fails. `make check-unit`
# runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_label.rb

require "minitest/autorun"
require "open3"
require "tmpdir"

class TestLmLabel < Minitest::Test
  BLOCK = 1024
  # The largest pack type, Fujitsu Eagle (include/lm/disk_layout.h).
  MAX_BLOCKS = 421_000
  Result = Data.define(:out, :err, :status)

  def test_refuses_a_size_that_is_not_whole_blocks
    result = label_of(bytes: "\0".b * (BLOCK + 1))
    refute result.status.success?
    assert_match(/1025 bytes is not a whole number of 1024-byte blocks/, result.err)
  end

  def test_refuses_an_image_larger_than_the_largest_pack
    Dir.mktmpdir do |dir|
      path = File.join(dir, "big.img")
      File.open(path, "wb") { _1.truncate((MAX_BLOCKS + 1) * BLOCK) }
      result = run_lm(path)
      refute result.status.success?
      assert_match(/is larger than the largest pack \(#{MAX_BLOCKS * BLOCK} bytes\)/, result.err)
    end
  end

  def test_refuses_a_directory_and_a_fifo_without_blocking
    Dir.mktmpdir do |dir|
      fifo = File.join(dir, "fifo")
      File.mkfifo(fifo)
      [dir, fifo].each do |path|
        result = run_lm(path)
        refute result.status.success?
        assert_match(/not a regular file/, result.err)
      end
    end
  end

  def test_escapes_label_bytes_that_are_not_printable
    result = label_of(bytes: image(partitions: [["A\e\"\\", 1, 2, "x\x7fy"]]))
    assert result.status.success?, result.err
    assert_includes result.out.lines(chomp: true),
                    'partition "A\\033\\"\\\\" start 1, size 2, comment "x\\177y"'
    refute_includes result.out, "\e"
  end

  def test_fails_when_a_band_header_is_invalid
    # LOD1 holds blocks 2-4; its header (block 3) claims 9 valid pages.
    result = label_of(bytes: image(partitions: [["LOD1", 2, 3, ""]], header: {block: 3, word: 1, value: 9 << 8}))
    refute result.status.success?
    assert_includes result.out, 'band "LOD1" error: band valid size exceeds its partition'
  end

  # Every subcommand ends in main's flush of stdout, so one whose stdout
  # refuses writes fails instead of reporting success with no output. The
  # stdout is open read-only rather than closed: a closed descriptor 1 is
  # taken by the next file the process opens (the sanitizer runtime opens
  # one), and the writes then succeed.
  def test_fails_when_stdout_cannot_be_written
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.img")
      File.binwrite(path, image(partitions: [["A", 1, 2, ""]]))
      err_path = File.join(dir, "err")
      pid = File.open(File::NULL, "r") do |read_only|
        Process.spawn(ENV.fetch("LM"), "label", path, out: read_only, err: err_path)
      end
      Process.wait(pid)
      refute $?.success?
      assert_match(/lm: write error on standard output/, File.read(err_path))
    end
  end

  private

  # A T-80 label on a five-block image: blocks 0, 2 and 4 hold label words
  # 0-255, 256-511 and 512-767.
  def image(partitions:, header: nil)
    words = Array.new(768, 0)
    words[0] = "LABL".unpack1("V")
    words[1, 5] = [1, 815, 5, 17, 85]
    words[128, 2] = [partitions.size, 7]
    partitions.each_with_index do |(name, start, size, comment), i|
      at = 130 + (7 * i)
      words[at, 7] = [chars(name, 1), start, size, *chars(comment, 4)].flatten
    end
    blocks = Array.new(5) { Array.new(256, 0) }
    [0, 2, 4].each_with_index { |block, i| blocks[block] = words[i * 256, 256] }
    blocks[header[:block]][header[:word]] = header[:value] if header
    blocks.flatten.pack("V*")
  end

  def chars(text, words) = text.b.ljust(words * 4, "\0").unpack("V*")

  def label_of(bytes:)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.img")
      File.binwrite(path, bytes)
      run_lm(path)
    end
  end

  def run_lm(path)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "label", path)
    Result.new(out:, err:, status:)
  end
end
