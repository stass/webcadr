# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm boot` on the synthetic disk the unit tests build
# (tests/unit/boot_disk.h), which the unit test
# save_writes_the_disk_the_lm_boot_test_boots writes to LM_BOOT_DISK: the
# entry it prints, the state image it writes and that `lm state` and
# `lm run` read, and its refusals. `make check-unit` runs it with LM and
# LM_BOOT_DISK set, after the unit tests.
#
#   LM=build/native/lm LM_BOOT_DISK=build/native/boot-disk.img \
#     ruby tests/integration/test_lm_boot.rb

require "digest"
require "minitest/autorun"
require "open3"
require "tmpdir"

class TestLmBoot < Minitest::Test
  BLOCK = 1024
  BAND_START = 40 # the band's first block (boot_disk.h)
  Result = Data.define(:out, :err, :status)

  def test_boots_the_disk_and_prints_the_entry
    result = run_lm("boot", disk)
    assert_equal 0, result.status.exitstatus, result.err
    assert_equal ["image: #{1300 * BLOCK} bytes, 1300 blocks",
                  'band "LOD1", microload "MCR1"', "boundary 1",
                  "fef 04001100100 pc 40"], result.out.lines(chomp: true)
  end

  def test_writes_a_state_image_that_lm_state_and_lm_run_read
    Dir.mktmpdir do |dir|
      out = File.join(dir, "boot.lmstate")
      result = run_lm("boot", "--state", out, disk, umask: 0)
      assert_equal 0, result.status.exitstatus, result.err
      assert_match(/^state #{File.size(out)} bytes, 179 frames, 9 disk blocks, write generation 9$/, result.out)
      assert_equal 0o600, File.stat(out).mode & 0o777
      summary = run_lm("state", out)
      assert summary.status.success?, summary.err
      assert_includes summary.out.lines(chomp: true), "flags 1 (deterministic)"
      assert_includes summary.out.lines(chomp: true), "band LOD1 first 40 blocks 16 sha256 #{digest(BAND_START, 16)}"
      assert_includes summary.out.lines(chomp: true), "disk blocks recorded 9 generation 9 overlay #{"0" * 32}"
      # The image carries no paging partition (lm/save.h): the first
      # page-in, the FEF's in PAGE, stops.
      run = run_lm("run", out, "2")
      assert_equal 1, run.status.exitstatus, run.err
      assert_equal ["boundary 1", "stop UNIMPLEMENTED: reading a FEF stopped"],
                   run.out.lines(chomp: true).first(2)
    end
  end

  def test_writes_the_same_image_twice
    Dir.mktmpdir do |dir|
      paths = %w[a b].map { File.join(dir, _1) }
      paths.each { assert run_lm("boot", disk, "--state", _1).status.success? }
      assert_equal File.binread(paths[0]), File.binread(paths[1])
    end
  end

  def test_reports_a_stop_for_a_disk_cut_inside_the_band
    Dir.mktmpdir do |dir|
      cut = File.join(dir, "cut.img")
      File.binwrite(cut, File.binread(disk, (BAND_START + 2) * BLOCK))
      result = run_lm("boot", cut, "--state", File.join(dir, "out"))
      assert_equal 1, result.status.exitstatus
      assert_match(/^boot stopped\nstop FAULT: /, result.out)
      assert_equal %w[cut.img], Dir.children(dir)
    end
  end

  def test_refuses_bad_arguments_with_the_usage
    [[], %w[--state], %w[a b], %w[--state x], %w[--dump x a], %w[a --state x --state y]].each do |args|
      result = run_lm("boot", *args)
      assert_equal 2, result.status.exitstatus, args.inspect
      assert_equal "usage: lm boot DISK [--state OUT]\n", result.err
    end
  end

  def test_refuses_a_directory_and_a_partial_block
    Dir.mktmpdir do |dir|
      odd = File.join(dir, "odd.img")
      File.binwrite(odd, "\0".b * (BLOCK + 1))
      assert_match(/not a regular file/, run_lm("boot", dir).err)
      result = run_lm("boot", odd)
      assert_equal 2, result.status.exitstatus
      assert_match(/is not a whole number of 1024-byte blocks/, result.err)
    end
  end

  def test_reports_an_output_directory_that_does_not_exist
    Dir.mktmpdir do |dir|
      out = File.join(dir, "absent", "out")
      result = run_lm("boot", disk, "--state", out)
      assert_equal 2, result.status.exitstatus
      assert_equal "lm: #{out}: No such file or directory\n", result.err
    end
  end

  private

  def disk = ENV.fetch("LM_BOOT_DISK")

  def digest(first, blocks) =
    Digest::SHA256.hexdigest(File.binread(disk, blocks * BLOCK, first * BLOCK))

  def run_lm(*args, **spawn)
    out, err, status = Open3.capture3(ENV.fetch("LM"), *args, **spawn)
    Result.new(out:, err:, status:)
  end
end
