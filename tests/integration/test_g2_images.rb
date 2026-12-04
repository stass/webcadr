# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "typed_session"

# Gate G2 (plan.md): the boot of LOD2 from power-on reaches the Listener
# and runs a scripted session in lockstep with the reference, the whole
# machine images equal at checkpoints. With LM_REF holding a build of the
# pinned fork, the reference replays the typed session (TypedSession: a
# date typed and confirmed at the cold boot's prompt, then a form at the
# Listener) once per checkpoint, in parallel, each run exporting a version
# 3 state image at its checkpoint and stopping there (docs/reference.md,
# State image export); the run to the last checkpoint records the keys it
# delivers. lm boot replays that log on T0 in one run to the last
# checkpoint, saving an image at each earlier one (--save-state-at) and at
# its stop (--save-state). At each checkpoint the two images
# must be byte-identical; for one that is not, the failure shows lm
# state-diff's report. The runs are made in a directory under LM_REF,
# kept when a check fails and removed otherwise; the reference's disk
# copies are always removed. About 4 minutes of reference time and 15 of
# T0 time, one after the other.
class TestG2Images < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  RECORDED = File.join(ROOT, "tests/fixtures/100/typed-session.events")
  include TypedSession
  # The first boundary; one 10000 after the confirming y (typed at
  # 160000000); the Listener's banner complete; the form's value shown.
  CHECKPOINTS = [1, 160_010_000, 160_060_000, BOUNDARY].freeze
  DIFF_LINES = 40

  def test_t0_images_equal_the_reference_images_at_every_checkpoint
    ref = ENV.fetch("LM_REF", "")
    skip "LM_REF is not set" if ref.empty?
    skip "LM_REF holds no usim build" unless File.executable?(File.join(ref, "usim", "usim"))

    dir = Dir.mktmpdir("g2-images", ref)
    script = File.join(dir, "script.txt")
    File.write(script, SCRIPT)
    # Every run has ended before any result is taken, so none outlives a failure.
    ended = Queue.new
    threads = CHECKPOINTS.map do |b|
      Thread.new do
        export(File.join(dir, "usim-#{b}"), script, b)
      ensure
        ended << b
      end.tap { _1.report_on_exception = false }
    end
    CHECKPOINTS.size.times { ended.pop }
    runs = threads.map(&:value)
    reference = CHECKPOINTS.zip(runs).map { |b, (run, output, success)| check_export(run, output, success, b) }
    log = File.join(reference.last, "events.log")
    # check-g2w replays the committed copy of this recording.
    assert File.read(log) == File.read(RECORDED), "the recorded keys differ from #{RECORDED}"
    t0 = boot(dir, log)
    reports = CHECKPOINTS.zip(reference, t0).filter_map do |b, run, image|
      ref_image = File.join(run, "state.lmstate")
      next if File.binread(ref_image) == File.binread(image)

      out, = Open3.capture2e(ENV.fetch("LM"), "state-diff", "--max", DIFF_LINES.to_s, ref_image, image)
      "boundary #{b}: #{ref_image} (A) and #{image} (B) differ:\n#{out}"
    end
    assert reports.empty?, reports.join("\n")
    FileUtils.rm_rf(dir)
  end

  private

  # Runs the reference in run (a new directory) to boundary b replaying the
  # script, recording the keys it delivers and exporting state.lmstate at
  # b; returns run, the run's output and whether it succeeded. It asserts
  # nothing, so it can run in a thread.
  def export(run, script, b)
    ini = "#{run}.ini"
    File.write(ini, "[adapter]\nreplay = #{script}\nrecord = events.log\n" \
                    "export_at = #{b}\nexport_file = state.lmstate\nstop_at = #{b}\n")
    output, status = Open3.capture2e(File.join(ROOT, "reference", "run-usim.sh"), run,
                                     REFERENCE_SECONDS.to_s, ini)
    [run, output, status.success?]
  ensure
    FileUtils.rm_f(File.join(run, "disk-sys-100-0.img"))
  end

  def check_export(run, output, success, b)
    assert success, output
    # The wall-time limit also ends a run successfully: require the stop_at stop.
    assert_match(/^adapter: stopping after #{b} macroinstructions$/, File.read(File.join(run, "usim.log")))
    run
  end

  # Runs lm boot replaying log to the last checkpoint, saving t0-B.lmstate
  # at each; every logged key must have been delivered. Returns the images.
  def boot(dir, log)
    images = CHECKPOINTS.map { File.join(dir, "t0-#{_1}.lmstate") }
    saves = CHECKPOINTS.zip(images)[0...-1].flat_map { ["--save-state-at", "#{_1}:#{_2}"] }
    out, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--boundaries", BOUNDARY.to_s,
                                      "--steps", STEPS.to_s, "--events", log, *saves,
                                      "--save-state", images.last,
                                      PROM, File.join(ENV.fetch("LM_REF"), "disk-sys-100-0.img"))
    assert_equal 0, status.exitstatus, err
    assert_match(/\Astop BOUNDARY: /, out)
    assert_includes out.lines, "icount #{BOUNDARY - 1}\n"
    keys = File.readlines(log).grep_v(/\A#/).size
    assert_includes out.lines, "events #{keys}\n"
    images
  end
end
