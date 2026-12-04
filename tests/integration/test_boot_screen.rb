# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

# The screen of the cold boot against the reference's (docs/reference.md,
# Build and run). With LM_REF holding a build of the pinned fork, the
# reference runs deterministic time to boundary BOUNDARY (stop_at) and
# writes usim.pbm; lm boot runs T0 to the same boundary and writes its
# screen; the two files must be byte-identical. At the default boundary
# the screen shows the cold boot's date prompt in Lisp Listener 1;
# LM_BOOT_SCREEN_BOUNDARY overrides it. T0's vtime must be the virtual
# time of the reference's log less the microsecond of the stop boundary's
# work, which the log counts and the stopped machine has not done; at
# boundary 1 that work adds nothing (docs/reference.md, Deterministic
# mode). The runs are made in a directory under LM_REF, kept when a
# check fails and removed otherwise; the reference's disk copy is
# always removed.
class TestBootScreen < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  BOUNDARY = Integer(ENV.fetch("LM_BOOT_SCREEN_BOUNDARY", "150000000"), 10)
  # The reference's wall-time limit in seconds, and T0's step limit: the
  # first boundary comes at step 2035603 and the boot to the date prompt
  # takes about 37 steps a boundary, so this is ample and a T0 that never
  # reaches the boundary still ends.
  REFERENCE_SECONDS = 1800
  STEPS = 4_000_000 + (BOUNDARY * 64)

  def test_t0_screen_equals_the_reference_screen_at_the_boundary
    ref = ENV.fetch("LM_REF", "")
    skip "LM_REF is not set" if ref.empty?
    skip "LM_REF holds no usim build" unless File.executable?(File.join(ref, "usim", "usim"))

    dir = Dir.mktmpdir("boot-screen", ref)
    reference = File.join(dir, "usim")
    t0 = File.join(dir, "t0.pbm")
    log_vtime = run_reference(dir, reference)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--boundaries", BOUNDARY.to_s,
                                      "--steps", STEPS.to_s, "--screen", t0, PROM,
                                      File.join(ref, "disk-sys-100-0.img"))
    assert_equal 0, status.exitstatus, err
    assert_match(/\Astop BOUNDARY: /, out)
    assert_includes out.lines, "icount #{BOUNDARY - 1}\n"
    assert_includes out.lines, "vtime #{BOUNDARY > 1 ? log_vtime - 1 : log_vtime}\n"
    assert File.binread(File.join(reference, "usim.pbm")) == File.binread(t0),
           "the screens differ at boundary #{BOUNDARY}: #{reference}/usim.pbm and #{t0}"
    FileUtils.rm_rf(dir)
  end

  private

  # Runs the reference to BOUNDARY under DIR and returns the virtual time its log reports.
  def run_reference(dir, reference)
    ini = File.join(dir, "adapter.ini")
    File.write(ini, "[adapter]\nrecord = events.log\nstop_at = #{BOUNDARY}\n")
    output, status = Open3.capture2e(File.join(ROOT, "reference", "run-usim.sh"), reference,
                                     REFERENCE_SECONDS.to_s, ini)
    FileUtils.rm_f(File.join(reference, "disk-sys-100-0.img"))
    assert status.success?, output
    # The wall-time limit also ends a run successfully: require the stop_at stop.
    log = File.read(File.join(reference, "usim.log"))
    assert_match(/^adapter: stopping after #{BOUNDARY} macroinstructions$/, log)
    time = log[/^adapter: virtual time (\d+) us at count #{BOUNDARY - 1},/, 1]
    refute_nil time, "the reference's log reports no virtual time at count #{BOUNDARY - 1}"
    Integer(time, 10)
  end
end
