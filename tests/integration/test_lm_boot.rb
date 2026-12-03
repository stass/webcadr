# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm boot` on the synthetic disk the unit tests build
# (tests/unit/boot_disk.h), which the unit test
# save_writes_the_disk_the_lm_boot_test_boots writes to LM_BOOT_DISK: the
# entry it prints, the state image it writes and that `lm state` and
# `lm run` read, with and without the disk it was booted from, its
# comparison with a reference image (here its own, as written and with
# words changed), and its refusals. `make check-unit` runs it with LM and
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
  END_BYTES = 16 + 32 # END's section header and SHA-256
  IDNT_DISK_DIGEST_AT = 32 + 16 + 32 # the base disk's SHA-256 in IDNT
  # MACH's first two u64 fields, after the header and IDNT (each with its
  # section header) and MACH's section header; the low words, little-endian.
  MACH_AT = { icount: 32 + 16 + 160 + 16, vtime: 32 + 16 + 160 + 16 + 8 }.freeze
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
      # The image carries the paging partition (lm/save.h) but without
      # --disk lm run attaches no disk (lm/load.h): the first page-in, the
      # FEF's in PAGE, stops before the swap-in changes anything.
      run = run_lm("run", out, "2")
      assert_equal 1, run.status.exitstatus, run.err
      assert_equal ["boundary 1", "stop UNIMPLEMENTED: reading a FEF stopped"],
                   run.out.lines(chomp: true).first(2)
    end
  end

  def test_runs_a_saved_image_on_its_disk_past_the_first_page_in
    Dir.mktmpdir do |dir|
      out = File.join(dir, "boot.lmstate")
      assert run_lm("boot", "--state", out, disk).status.success?
      before = File.binread(disk)
      %w[run trace].each do |command|
        result = run_lm(command, "--disk", disk, out, "2")
        assert_equal 1, result.status.exitstatus, result.err
        # The swap-in ran; the synthetic FEF's first instruction then
        # reads a LOCAL before any frame is entered (state contract D7).
        text = command == "run" ? result.out : result.err
        assert_match(/^stop UNIMPLEMENTED: a LOCAL address before the first frame is entered/, text)
      end
      # lm trace's standard output is the trace alone: no image size line.
      assert_equal "# lm trace 2", run_lm("trace", "--disk", disk, out, "2").out.lines(chomp: true).first
      assert_equal before, File.binread(disk), "the base is never written"
    end
  end

  def test_refuses_to_run_on_a_disk_that_is_not_the_images_base
    Dir.mktmpdir do |dir|
      out = File.join(dir, "boot.lmstate")
      other = File.join(dir, "other.img")
      assert run_lm("boot", "--state", out, disk).status.success?
      bytes = File.binread(disk)
      last = bytes.bytesize - 1
      File.binwrite(other, bytes.byteslice(0, last) + (bytes.getbyte(last) ^ 1).chr.b)
      result = run_lm("run", "--disk", other, out, "2")
      assert_equal 2, result.status.exitstatus
      assert_equal "lm: #{other}: the disk is not the image's base: its SHA-256 differs\n", result.err
      assert_equal "", result.out
      absent = File.join(dir, "absent.img")
      result = run_lm("run", "--disk", absent, out, "2")
      assert_equal 2, result.status.exitstatus
      assert_equal "lm: #{absent}: No such file or directory\n", result.err
      result = run_lm("run", "--disk", disk, "--disk", disk, out, "2")
      assert_equal 2, result.status.exitstatus
      assert_match(/\Ausage: lm run /, result.err)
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

  def test_compares_with_its_own_state_image_and_agrees
    Dir.mktmpdir do |dir|
      ref = File.join(dir, "ref.lmstate")
      assert run_lm("boot", disk, "--state", ref).status.success?
      result = run_lm("boot", "--compare", ref, disk)
      assert_equal 0, result.status.exitstatus, result.err
      assert_equal ["compare #{ref}: agrees", "absorbed: X1 0 X2 0 X3 0 X4 0 X5 0 X6 0 X7 0 X8 0"],
                   result.out.lines(chomp: true).last(2)
      both = run_lm("boot", disk, "--state", File.join(dir, "again"), "--compare", ref)
      assert_equal 0, both.status.exitstatus, both.err
      assert_equal File.binread(ref), File.binread(File.join(dir, "again"))
    end
  end

  # REF is read before OUT is written, so naming one file for both
  # compares with the file as it was, then replaces it.
  def test_compares_with_the_reference_as_it_was_when_out_names_it_too
    Dir.mktmpdir do |dir|
      ref = File.join(dir, "ref.lmstate")
      assert run_lm("boot", disk, "--state", ref).status.success?
      own = File.binread(ref)
      File.binwrite(ref, reseal(add_to_word(own, a_word(0o40), 1)))
      result = run_lm("boot", disk, "--state", ref, "--compare", ref)
      assert_equal 1, result.status.exitstatus, result.err
      assert_includes result.out, "differs in 1 locations"
      assert_equal own, File.binread(ref)
    end
  end

  # A-memory 40 is compared (A-VERSION); 300 lies outside the compared set
  # and is X5's.
  def test_prints_a_difference_and_counts_an_excluded_one
    Dir.mktmpdir do |dir|
      ref = File.join(dir, "ref.lmstate")
      assert run_lm("boot", disk, "--state", ref).status.success?
      bytes = File.binread(ref)
      File.binwrite(ref, reseal(add_to_word(add_to_word(bytes, a_word(0o40), 1), a_word(0o300), 1)))
      result = run_lm("boot", disk, "--compare", ref)
      assert_equal 1, result.status.exitstatus, result.err
      version = bytes.byteslice(a_word(0o40), 4).unpack1("L<")
      assert_equal ["compare #{ref}: differs in 1 locations; the first 1:",
                    format("  A-memory 40: reference %011o, engine %011o", version + 1, version),
                    "absorbed: X1 0 X2 0 X3 0 X4 0 X5 1 X6 0 X7 0 X8 0"],
                   result.out.lines(chomp: true).last(3)
    end
  end

  def test_refuses_a_reference_of_another_disk_or_not_an_image
    Dir.mktmpdir do |dir|
      ref = File.join(dir, "ref.lmstate")
      assert run_lm("boot", disk, "--state", ref).status.success?
      bytes = File.binread(ref)
      File.binwrite(ref, reseal(add_to_word(bytes, IDNT_DISK_DIGEST_AT, 1)))
      result = run_lm("boot", disk, "--compare", ref)
      assert_equal 2, result.status.exitstatus
      assert_equal "lm: #{ref}: its IDNT differs from the boot's\n", result.err
      result = run_lm("boot", disk, "--compare", disk)
      assert_equal 2, result.status.exitstatus
      assert_match(/\Alm: #{Regexp.escape(disk)}: /, result.err)
    end
  end

  # One instruction later: icount and vtime each one more.
  def test_refuses_a_reference_at_another_boundary
    Dir.mktmpdir do |dir|
      ref = File.join(dir, "ref.lmstate")
      assert run_lm("boot", disk, "--state", ref).status.success?
      bytes = %i[icount vtime].reduce(File.binread(ref)) { |b, field| add_to_word(b, MACH_AT.fetch(field), 1) }
      File.binwrite(ref, reseal(bytes))
      result = run_lm("boot", disk, "--compare", ref)
      assert_equal 2, result.status.exitstatus
      assert_equal "lm: #{ref}: it stands at boundary 2, the boot at 1\n", result.err
    end
  end

  def test_refuses_bad_arguments_with_the_usage
    [[], %w[--state], %w[a b], %w[--state x], %w[--dump x a], %w[a --state x --state y],
     %w[a --compare], %w[a --compare x --compare y]].each do |args|
      result = run_lm("boot", *args)
      assert_equal 2, result.status.exitstatus, args.inspect
      assert_equal "usage: lm boot DISK [--state OUT] [--compare REF]\n", result.err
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

  # The byte offset of A-memory word index in a state image: the 32-byte
  # header, IDNT and MACH (each a 16-byte section header and 160 bytes),
  # AMEM's section header and its 16 bytes before the words
  # (include/lm/state_image.h).
  def a_word(index) = 32 + (2 * (16 + 160)) + 16 + 16 + (4 * index)

  def add_to_word(bytes, offset, delta)
    word = bytes.byteslice(offset, 4).unpack1("L<")
    bytes.byteslice(0, offset) + [word + delta].pack("L<") + bytes.byteslice((offset + 4)..)
  end

  # The image with END's SHA-256, its last 32 bytes, made again over every
  # byte before END's 16-byte section header.
  def reseal(bytes)
    covered = bytes.byteslice(0, bytes.bytesize - END_BYTES)
    covered + bytes.byteslice(covered.bytesize, 16) + Digest::SHA256.digest(covered)
  end

  def digest(first, blocks) =
    Digest::SHA256.hexdigest(File.binread(disk, blocks * BLOCK, first * BLOCK))

  def run_lm(*args, **spawn)
    out, err, status = Open3.capture3(ENV.fetch("LM"), *args, **spawn)
    Result.new(out:, err:, status:)
  end
end
