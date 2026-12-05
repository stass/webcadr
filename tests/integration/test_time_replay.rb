# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

# A logged TIME answer replayed on T0 (docs/reference.md, Deterministic
# mode; docs/chaosnet-peer.md package P1). With LM_REF holding a build of
# the pinned fork, the reference cold-boots with start_time set, so its
# local TIME server answers the boot's request and the boot reaches the
# Listener with no date prompt; it records the packet it delivers to
# events.log as a chaos line and stops at boundary BOUNDARY, writing
# usim.pbm. lm boot --events replays that log on T0 to the same boundary:
# the packet must have been delivered and the screens must be
# byte-identical. T0 without the log stops at the same boundary on another
# screen, so the answer is what the screens show. The runs are made in a
# directory under LM_REF, kept when a check fails and removed otherwise;
# the reference's disk copy is always removed.
class TestTimeReplay < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  START_TIME = "2026-12-03 00:00:00"
  # The Listener is up, its status line clock set, by here (E14 run 8).
  BOUNDARY = 200_000_000
  REFERENCE_SECONDS = 1200
  STEPS = 4_000_000 + (BOUNDARY * 64)

  def test_t0_replays_a_logged_time_answer_to_the_reference_screen
    ref = ENV.fetch("LM_REF", "")
    skip "LM_REF is not set" if ref.empty?
    skip "LM_REF holds no usim build" unless File.executable?(File.join(ref, "usim", "usim"))

    dir = Dir.mktmpdir("time-replay", ref)
    reference = run_reference(File.join(dir, "usim"))
    log = File.join(reference, "events.log")
    events = File.readlines(log).grep_v(/\A#/)
    assert_equal 1, events.size, "the TIME answer alone: #{events.inspect}"
    assert_match(/\A\d+ chaos( [0-7]+)+\n\z/, events.first)

    t0 = boot(screen: File.join(dir, "t0.pbm"), log:, events: 1)
    # assert ==, not assert_equal: a failure names the kept files instead of diffing 750 KB screens.
    assert File.binread(File.join(reference, "usim.pbm")) == File.binread(t0),
           "the screens differ at boundary #{BOUNDARY}: #{reference}/usim.pbm and #{t0}"

    without = boot(screen: File.join(dir, "without.pbm"), log: nil, events: 0)
    refute File.binread(without) == File.binread(t0), "the TIME answer left the screen unchanged: #{without}"
    FileUtils.rm_rf(dir)
  end

  private

  # Runs the reference in run (a new directory) to BOUNDARY with start_time, recording to events.log;
  # returns run.
  def run_reference(run)
    ini = "#{run}.ini"
    File.write(ini, "[adapter]\nstart_time = #{START_TIME}\nrecord = events.log\nstop_at = #{BOUNDARY}\n")
    output, status = Open3.capture2e(File.join(ROOT, "reference", "run-usim.sh"), run,
                                     REFERENCE_SECONDS.to_s, ini)
    FileUtils.rm_f(File.join(run, "disk-sys-100-0.img"))
    assert status.success?, output
    # The wall-time limit also ends a run successfully: require the stop_at stop.
    assert_match(/^adapter: stopping after #{BOUNDARY} macroinstructions$/,
                 File.read(File.join(run, "usim.log")))
    run
  end

  # Runs lm boot to BOUNDARY, replaying log when given, writing screen; `events` events are delivered.
  def boot(screen:, log:, events:)
    replay = log ? ["--events", log] : []
    out, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--boundaries", BOUNDARY.to_s,
                                      "--steps", STEPS.to_s, *replay, "--screen", screen,
                                      PROM, File.join(ENV.fetch("LM_REF"), "disk-sys-100-0.img"))
    assert_equal 0, status.exitstatus, err
    assert_match(/\Astop BOUNDARY: /, out)
    assert_includes out.lines, "icount #{BOUNDARY - 1}\n"
    assert_includes out.lines, "events #{events}\n"
    screen
  end
end
