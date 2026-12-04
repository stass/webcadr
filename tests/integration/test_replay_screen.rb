# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

# A typed session replayed on T0 against the reference (docs/reference.md,
# Deterministic mode). With LM_REF holding a build of the pinned fork, the
# reference replays SCRIPT, which types a date at the cold boot's prompt,
# confirms it, and types FORM at the Listener; it records the keys it
# delivers to events.log and stops at boundary BOUNDARY, where the form's
# value is on the screen, writing usim.pbm. lm boot --events replays
# events.log on T0 to the same boundary; every logged key must have been
# delivered and the two screens must be byte-identical. The reference also
# replays the log without the form's keys to the same boundary: that
# screen must differ, so the form and its value are part of what the
# screens show. The runs are made in a directory under LM_REF, kept when a
# check fails and removed otherwise; the reference's disk copies are
# always removed.
class TestReplayScreen < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  FORM = "(expt 2 10)"
  FORM_AT = 230_000_000
  # The date prompt is up by 150000000; after the confirming y, the
  # Listener's banner is complete by 160060000 (not yet at 160030000).
  SCRIPT = <<~EVENTS
    150000000 type 12/2/86 12:00
    150000000 key return
    160000000 type y
    #{FORM_AT} type #{FORM}
    #{FORM_AT} key return
  EVENTS
  BOUNDARY = 250_000_000
  # The reference's wall-time limit in seconds, and T0's step limit: the
  # session takes about 37 steps a boundary, so this is ample and a T0
  # that never reaches the boundary still ends.
  REFERENCE_SECONDS = 2400
  STEPS = 4_000_000 + (BOUNDARY * 64)

  def test_t0_replays_a_typed_form_to_the_reference_screen
    ref = ENV.fetch("LM_REF", "")
    skip "LM_REF is not set" if ref.empty?
    skip "LM_REF holds no usim build" unless File.executable?(File.join(ref, "usim", "usim"))

    dir = Dir.mktmpdir("replay-screen", ref)
    script = File.join(dir, "script.txt")
    File.write(script, SCRIPT)
    reference = run_reference(File.join(dir, "usim"), replay: script, record: true)
    log = File.join(reference, "events.log")
    keys = File.readlines(log).grep_v(/\A#/)
    date_keys = keys.take_while { Integer(_1[/\A\d+/], 10) < FORM_AT }
    assert_equal 2 * (FORM.size + 1), keys.size - date_keys.size, "the form's keys, pressed and released"

    t0 = boot(screen: File.join(dir, "t0.pbm"), log:, events: keys.size)
    # assert ==, not assert_equal: a failure names the kept files instead of diffing 750 KB screens.
    assert File.binread(File.join(reference, "usim.pbm")) == File.binread(t0),
           "the screens differ at boundary #{BOUNDARY}: #{reference}/usim.pbm and #{t0}"

    date = File.join(dir, "date.log")
    File.write(date, date_keys.join)
    without = File.join(run_reference(File.join(dir, "date"), replay: date, record: false), "usim.pbm")
    refute File.binread(without) == File.binread(t0), "the form left the screen unchanged: #{without}"
    FileUtils.rm_rf(dir)
  end

  private

  # Runs the reference in run (a new directory) to BOUNDARY replaying the log or script `replay`,
  # recording its delivered events to events.log when `record`; returns run.
  def run_reference(run, replay:, record:)
    ini = "#{run}.ini"
    File.write(ini, "[adapter]\nreplay = #{replay}\n#{record ? "record = events.log\n" : ''}" \
                    "stop_at = #{BOUNDARY}\n")
    output, status = Open3.capture2e(File.join(ROOT, "reference", "run-usim.sh"), run,
                                     REFERENCE_SECONDS.to_s, ini)
    FileUtils.rm_f(File.join(run, "disk-sys-100-0.img"))
    assert status.success?, output
    # The wall-time limit also ends a run successfully: require the stop_at stop.
    assert_match(/^adapter: stopping after #{BOUNDARY} macroinstructions$/,
                 File.read(File.join(run, "usim.log")))
    run
  end

  # Runs lm boot with the event log to BOUNDARY, writing screen; all `events` keys are delivered.
  def boot(screen:, log:, events:)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--boundaries", BOUNDARY.to_s,
                                      "--steps", STEPS.to_s, "--events", log, "--screen", screen,
                                      PROM, File.join(ENV.fetch("LM_REF"), "disk-sys-100-0.img"))
    assert_equal 0, status.exitstatus, err
    assert_match(/\Astop BOUNDARY: /, out)
    assert_includes out.lines, "icount #{BOUNDARY - 1}\n"
    assert_includes out.lines, "events #{events}\n"
    screen
  end
end
