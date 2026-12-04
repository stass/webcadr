# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"

# lm micro-record and lm micro-compare on the committed PROM fixture,
# without the reference. The disk controller attaches the disk image by
# its label, so the tests make a sparse T-80 image holding a label and
# zeros; the first steps never reach it. Records hold microcode words:
# they stay in a temporary directory.
class TestLmMicro < Minitest::Test
  LM = ENV.fetch("LM")
  PROM = File.expand_path("../fixtures/100/microload/promh.mcr", __dir__)
  T80 = { cylinders: 815, heads: 5, blocks_per_track: 17 }.freeze

  def lm(*args) = Open3.capture3(LM, *args)

  def record(dir, *options, name: "t0.txt") =
    lm("micro-record", *options, PROM, disk(dir), File.join(dir, name))

  # A T-80 label with no partitions in block 0, the rest of the pack zero.
  def disk(dir)
    File.join(dir, "disk.img").tap do |path|
      next if File.exist?(path)

      label = Array.new(256, 0)
      label[0, 6] = ["LABL".unpack1("V"), 1, *T80.values, T80[:heads] * T80[:blocks_per_track]]
      label[128, 2] = [0, 7] # no partitions, 7 words each
      File.open(path, "wb") do |f|
        f.write(label.pack("V*"))
        f.truncate(T80.values.reduce(:*) * 1024)
      end
    end
  end

  def test_record_of_the_first_steps_is_complete_and_owner_only
    Dir.mktmpdir do |dir|
      _, err, status = record(dir, "--steps", "50")
      assert status.success?, err
      path = File.join(dir, "t0.txt")
      lines = File.readlines(path)
      assert_equal "# lm micro record 1\n", lines.first
      assert_equal (0..49).map { "S #{_1}" }, lines.grep(/\AS /).map { _1.split[0, 2].join(" ") }
      assert_equal "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n", lines.grep(/\AS 0 /).first
      assert_equal "E 50\n", lines.last
      assert_equal 0o600, File.stat(path).mode & 0o777
    end
  end

  def test_digest_record_compares_same_with_itself
    Dir.mktmpdir do |dir|
      _, err, status = record(dir, "--start", "10", "--steps", "40", "--digest", "16")
      assert status.success?, err
      path = File.join(dir, "t0.txt")
      assert_equal %w[D D D E], File.readlines(path).grep(/\A[SDE] /).map { _1[0] }
      out, _, status = lm("micro-compare", "--start", "10", path, path)
      assert_equal [0, "the records are the same\n"], [status.exitstatus, out]
    end
  end

  def test_a_t0_record_cut_short_compares_incomplete
    Dir.mktmpdir do |dir|
      _, err, status = record(dir, "--steps", "50")
      assert status.success?, err
      full = File.join(dir, "t0.txt")
      short = File.join(dir, "short.txt")
      File.write(short, File.readlines(full).take_while { !_1.start_with?("S 30 ") }.join)
      out, _, status = lm("micro-compare", full, short)
      assert_equal 1, status.exitstatus
      assert_match(/\Athe T0 record is incomplete: .*agree to step 29$/, out)
    end
  end

  def test_an_existing_file_or_link_is_never_overwritten
    Dir.mktmpdir do |dir|
      File.write(File.join(dir, "t0.txt"), "kept")
      File.symlink(File.join(dir, "elsewhere"), File.join(dir, "link.txt"))
      assert_equal 2, record(dir, "--steps", "1")[2].exitstatus
      assert_equal 2, record(dir, "--steps", "1", name: "link.txt")[2].exitstatus
      assert_equal "kept", File.read(File.join(dir, "t0.txt"))
      refute File.exist?(File.join(dir, "elsewhere"))
    end
  end

  def test_another_prom_image_and_bad_usage_are_refused
    Dir.mktmpdir do |dir|
      other = File.join(dir, "prom.mcr")
      File.binwrite(other, File.binread(PROM).tap { _1.setbyte(100, _1.getbyte(100) ^ 1) })
      _, err, status = lm("micro-record", "--steps", "1", other, PROM, File.join(dir, "t0.txt"))
      assert_equal 2, status.exitstatus
      assert_match(/not the profile's PROM image/, err)
      _, err, status = lm("micro-record", "--steps", "1", PROM, PROM, File.join(dir, "t0.txt"))
      assert_equal 2, status.exitstatus
      assert_match(/the disk image's label is refused/, err)
      short = File.join(dir, "short.img")
      File.binwrite(short, File.binread(disk(dir), 1024 * 5))
      _, err, status = lm("micro-record", "--steps", "1", PROM, short, File.join(dir, "t0.txt"))
      assert_equal 2, status.exitstatus
      assert_match(/does not hold its geometry's blocks/, err)
      [%w[micro-record --steps 0 a b c], %w[micro-record a b c], %w[micro-record --steps 1x a b c],
       %w[micro-compare a], %w[micro-compare --digest 1 a b]].each do |args|
        assert_equal 2, lm(*args)[2].exitstatus, args.join(" ")
      end
    end
  end

  def boot(dir, *options) = lm("boot", *options, PROM, disk(dir))

  def test_boot_runs_its_budget_and_dumps_an_owner_only_screen
    Dir.mktmpdir do |dir|
      screen = File.join(dir, "screen.pbm")
      out, err, status = boot(dir, "--steps", "50", "--screen", screen)
      assert status.success?, err
      assert_equal ["stop BUDGET: none, upc 0, word 0", "steps 50", "icount 0", "vtime 0", "tv mode 0"],
                   out.lines(chomp: true)
      text = File.binread(screen)
      assert_equal ["P1\n768 963\n", 750_160], [text[0, 11], text.bytesize]
      assert_equal 0o600, File.stat(screen).mode & 0o777
    end
  end

  def test_boot_steps_bound_a_run_that_never_reaches_its_boundary
    Dir.mktmpdir do |dir|
      out, err, status = boot(dir, "--boundaries", "1", "--steps", "60")
      assert status.success?, err
      assert_equal ["stop BUDGET: none, upc 0, word 0", "steps 60", "icount 0"], out.lines(chomp: true)[0, 3]
    end
  end

  def test_boot_runs_under_interactive_time
    Dir.mktmpdir do |dir|
      out, err, status = boot(dir, "--interactive", "--steps", "120000")
      assert status.success?, err
      assert_includes out.lines, "steps 120000\n"
    end
  end

  def test_boot_refuses_an_existing_screen_file_before_it_runs
    Dir.mktmpdir do |dir|
      screen = File.join(dir, "screen.pbm")
      File.write(screen, "keep")
      out, err, status = boot(dir, "--steps", "50", "--screen", screen)
      assert_equal [2, "", "keep"], [status.exitstatus, out, File.read(screen)]
      assert_match(/cannot create/, err)
      link = File.join(dir, "link.pbm")
      File.symlink(File.join(dir, "absent.pbm"), link)
      assert_equal 2, boot(dir, "--steps", "50", "--screen", link)[2].exitstatus
      refute File.exist?(File.join(dir, "absent.pbm"))
    end
  end

  def test_boot_refuses_bad_options_and_images
    Dir.mktmpdir do |dir|
      [[], %w[--steps 0], %w[--boundaries 0], %w[--boundaries 1 --boundaries 2], %w[--steps 1 --steps 2],
       %w[--steps 1x], %w[--interactive --interactive --steps 1], %w[--steps 1 --screen a --screen b],
       %w[--start 1 --steps 1]].each do |options|
        _, err, status = boot(dir, *options)
        assert_equal 2, status.exitstatus, options.join(" ")
        assert_match(/\Ausage: lm boot/, err)
      end
      assert_equal 2, lm("boot", "--steps", "1", PROM)[2].exitstatus
      assert_equal 2, lm("boot", "--steps", "1", "--screen")[2].exitstatus
      _, err, status = lm("boot", "--steps", "1", disk(dir), disk(dir))
      assert_equal 2, status.exitstatus
      assert_match(/not the profile's PROM image/, err)
    end
  end
end
