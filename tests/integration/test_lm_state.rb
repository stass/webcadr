# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm state` and `lm state --rewrite` on a synthetic image, a damaged
# copy and files they must refuse, to check the host side of both: the
# summary, the exit status and messages, and the rewritten file, which
# replaces its path whole and is readable by its owner only. The image is
# the "frames-and-blocks" seed of tests/fuzz/state-image-seeds, which
# test_state_image_seeds.rb holds to the reader's format. `make check-unit`
# runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_state.rb

require "minitest/autorun"
require "open3"
require "tmpdir"

class TestLmState < Minitest::Test
  GENERATOR = File.expand_path("../fuzz/state-image-seeds", __dir__)
  Result = Data.define(:out, :err, :status)

  def test_prints_the_summary_of_a_valid_image
    Dir.mktmpdir do |dir|
      result = run_lm("state", image_in(dir))
      assert result.status.success?, result.err
      assert_empty result.err
      lines = result.out.lines(chomp: true)
      ["size 8768", "profile 100", "flags 1 (deterministic)", "vtime 12400",
       "pc 400 (byte address 45320)", "ap 10005", "ipmark 10006", "sp 10007",
       "scav 1400 1401 1402 1403 1404 1405", "icount 12345", "next-tick 16667", "timer-due 0",
       "events-delivered 2", "t 33653337357", "trap-ap-level 61", "sb-request 0",
       "scons-cache 400 401 402 403 404", "lcons-cache 1000 1001 1002 1003 1004",
       "findcore-scan 20", "aging-scan 0", "tv-clock-counter 7", "bus-status 6000",
       "frames recorded 2 of 16",
       "disk blocks recorded 2 generation 5 overlay #{'0' * 32}"]
        .each { assert_includes lines, _1 }
    end
  end

  def test_refuses_a_damaged_copy
    Dir.mktmpdir do |dir|
      bytes = File.binread(image_in(dir))
      path = File.join(dir, "damaged")
      truncated = bytes.byteslice(0, bytes.bytesize - 8)
      version1 = bytes.dup.tap { _1[8, 4] = [1].pack("V") }
      { damaged(bytes) => "SHA-256 digest mismatch",
        truncated => "file size does not match the header",
        version1 => "unsupported state image version" }.each do |copy, message|
        File.binwrite(path, copy)
        result = run_lm("state", path)
        refute result.status.success?
        assert_empty result.out
        assert_equal "lm: #{path}: #{message}\n", result.err
      end
    end
  end

  def test_refuses_a_directory_and_a_missing_file
    Dir.mktmpdir do |dir|
      result = run_lm("state", dir)
      refute result.status.success?
      assert_match(/\Alm: #{Regexp.escape(dir)}: not a regular file of at most \d+ bytes\n\z/,
                   result.err)

      result = run_lm("state", "--rewrite", File.join(dir, "missing"), File.join(dir, "out"))
      refute result.status.success?
      assert_match(/missing: No such file or directory/, result.err)
      refute_path_exists File.join(dir, "out")
    end
  end

  # The output replaces an existing file whole and is mode 0600 whatever
  # the umask and the mode of the file it replaces: an image's memory holds
  # whatever was typed.
  def test_rewrite_reproduces_the_image_readable_by_its_owner_only
    Dir.mktmpdir do |dir|
      input = image_in(dir)
      out = File.join(dir, "out")
      File.write(out, "old")
      File.chmod(0o644, out)
      result = run_lm("state", "--rewrite", input, out, umask: 0)
      assert result.status.success?, result.err
      assert_empty result.out
      assert_equal File.binread(input), File.binread(out)
      assert_equal 0o600, File.stat(out).mode & 0o777
      assert_equal %w[image out], Dir.children(dir).sort
    end
  end

  def test_rewrite_of_a_damaged_image_leaves_the_output_as_it_was
    Dir.mktmpdir do |dir|
      input = image_in(dir)
      File.binwrite(input, damaged(File.binread(input)))
      out = File.join(dir, "out")
      File.write(out, "old")
      result = run_lm("state", "--rewrite", input, out)
      refute result.status.success?
      assert_equal "lm: #{input}: SHA-256 digest mismatch\n", result.err
      assert_equal "old", File.read(out)
      assert_equal %w[image out], Dir.children(dir).sort
    end
  end

  # The image is written to a temporary file that cannot replace a
  # non-empty directory: the rename fails and the temporary file, which
  # holds the image's memory, is removed.
  def test_failed_write_removes_its_temporary_file
    Dir.mktmpdir do |dir|
      out = File.join(dir, "out")
      Dir.mkdir(out)
      File.write(File.join(out, "kept"), "old")
      result = run_lm("state", "--rewrite", image_in(dir), out)
      refute result.status.success?
      assert_equal "lm: #{out}: write failed\n", result.err
      assert_equal %w[kept], Dir.children(out)
      assert_equal %w[image out], Dir.children(dir).sort
    end
  end

  def test_reports_an_output_directory_that_does_not_exist
    Dir.mktmpdir do |dir|
      out = File.join(dir, "absent", "out")
      result = run_lm("state", "--rewrite", image_in(dir), out)
      refute result.status.success?
      assert_equal "lm: #{out}: No such file or directory\n", result.err
    end
  end

  # As in test_lm_label.rb: a read-only stdout, not a closed one, which the
  # next file the process opens would take.
  def test_fails_when_stdout_cannot_be_written
    Dir.mktmpdir do |dir|
      err_path = File.join(dir, "err")
      pid = File.open(File::NULL, "r") do |read_only|
        Process.spawn(ENV.fetch("LM"), "state", image_in(dir), out: read_only, err: err_path)
      end
      _, status = Process.wait2(pid)
      refute status.success?
      assert_match(/lm: write error on standard output/, File.read(err_path))
    end
  end

  private

  # Writes the seed image to dir/image, replacing what is there, and
  # returns its path.
  def image_in(dir)
    path = File.join(dir, "image")
    Dir.mktmpdir do |seeds|
      _, err, status = Open3.capture3(RbConfig.ruby, GENERATOR, seeds)
      assert status.success?, err
      File.binwrite(path, File.binread(File.join(seeds, "frames-and-blocks")))
    end
    path
  end

  # One byte inside IDNT changed, so the digest no longer matches.
  def damaged(bytes) = bytes.dup.tap { _1.setbyte(100, _1.getbyte(100) ^ 1) }

  def run_lm(*args, **spawn)
    out, err, status = Open3.capture3(ENV.fetch("LM"), *args, **spawn)
    Result.new(out:, err:, status:)
  end
end
