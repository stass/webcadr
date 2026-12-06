# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "open3"
require "pathname"
require "tmpdir"

# A scripted session run in lockstep with the reference
# (docs/reference.md, Deterministic mode and State image export): the
# reference replays a script once per checkpoint, in parallel, each run
# exporting a version 3 state image at its checkpoint and stopping
# there, the run to the last checkpoint recording the keys and mouse
# events it delivers; lm dev boot replays that log on T0 in one run to the
# last checkpoint, saving an image at each earlier one (--save-state-at)
# and at its stop (--save-state). Shared by test_g2_images.rb,
# test_s4_errors.rb, test_s4_gc.rb, test_s4_windows.rb,
# test_s4_pointer.rb, test_s4_peer_lockstep.rb and test_mouse_lockstep.rb,
# which include it in a Minitest::Test and call assert_lockstep_session:
# its methods make Minitest assertions and read LM (the lm binary) and
# LM_REF (the reference build and the release disk) from the
# environment, and LM_MEASURE_DIR (where to keep the session's
# measurement file, docs/lockstep.md section 2). The reference's disk copies are always
# removed.
module LockstepSession
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  DIFF_LINES = 40

  private

  # Skips without a reference build in LM_REF. Otherwise runs script (the
  # event script's text) on the reference to each checkpoint, asserts that
  # the last run's recorded events equal the committed log recorded (a
  # path), replays that log on T0 with lm dev boot under the step limit steps,
  # and asserts that at each checkpoint the two state images are
  # byte-identical and, with screen, that the last screens are too. A
  # block, when given, is then called with the reference's images, one
  # for each checkpoint, to check facts about the session itself. The
  # runs are made in a directory under LM_REF named after name, kept when
  # a check fails and removed otherwise. The lm dev boot run also writes its
  # measurement file (lm dev boot --measure), which must be complete; with
  # LM_MEASURE_DIR set, a session that passes copies it there as
  # name.measure (a failing session keeps it in its runs directory).
  def assert_lockstep_session(name:, script:, recorded:, checkpoints:, steps:, seconds:, screen: false)
    ref = ENV.fetch("LM_REF", "")
    skip "LM_REF is not set" if ref.empty?
    skip "LM_REF holds no usim build" unless File.executable?(File.join(ref, "usim", "usim"))

    measure_dir = measurement_dir
    dir = Dir.mktmpdir(name, ref)
    script_file = File.join(dir, "script.txt")
    File.write(script_file, script)
    reference = reference_exports(dir, script_file, checkpoints, seconds:)
    log = File.join(reference.last, "events.log")
    assert File.read(log) == File.read(recorded), "the recorded events differ from #{recorded}"
    t0_screen = File.join(dir, "t0.pbm") if screen
    measurement = File.join(dir, "t0.measure")
    t0 = boot(dir, log, checkpoints, steps:, screen: t0_screen, measurement:)
    assert_complete_measurement(measurement)
    reports = image_reports(checkpoints, reference, t0)
    reports += screen_reports(File.join(reference.last, "usim.pbm"), t0_screen) if screen
    assert reports.empty?, reports.join("\n")
    yield reference.map { File.join(_1, "state.lmstate") } if block_given?
    keep_measurement(measurement, dir: measure_dir, name:) if measure_dir
    FileUtils.rm_rf(dir)
  end

  # The directory LM_MEASURE_DIR names, created when missing, or nil when
  # it is unset. Measurement files hold run data, which stays out of the
  # repository, so a directory inside it is refused before any run starts.
  def measurement_dir
    dir = ENV.fetch("LM_MEASURE_DIR", "")
    return nil if dir.empty?

    path = File.expand_path(dir)
    FileUtils.mkdir_p(path)
    refute inside_repository?(File.realpath(path)), "LM_MEASURE_DIR #{path} is inside the repository"
    path
  end

  # Whether path (a real path) is the repository or lies in it: some
  # ancestor is the same file as ROOT, which holds whatever the spelling
  # (symbolic links, letter case).
  def inside_repository?(path) =
    path.then { [_1, *Pathname.new(_1).ascend.map(&:to_s)] }.any? { File.identical?(_1, ROOT) }

  def assert_complete_measurement(path) =
    assert_equal "end\n", File.readlines(path).last, "#{path} is not a complete measurement"

  # Puts the measurement in dir as name.measure: written under a new name
  # and renamed over the target, so an existing file or link there is
  # replaced, never written through.
  def keep_measurement(path, dir:, name:)
    staged = File.join(dir, ".#{name}.#{Process.pid}.tmp")
    File.open(staged, File::WRONLY | File::CREAT | File::EXCL, 0o644) { _1.write(File.binread(path)) }
    File.rename(staged, File.join(dir, "#{name}.measure"))
  end

  # No report, or one naming the two screen files when they differ: the
  # screens are 750 KB, too large to diff in a failure message.
  def screen_reports(ref_screen, t0_screen) =
    File.binread(ref_screen) == File.binread(t0_screen) ? [] : ["the screens differ: #{ref_screen} and #{t0_screen}"]

  # Runs the reference once per checkpoint in dir, replaying script, in
  # threads, and asserts, once all have ended, that each succeeded and
  # stopped at its checkpoint; returns each run's directory, holding state.lmstate (the image at its
  # checkpoint), usim.pbm (the screen there) and events.log.
  def reference_exports(dir, script, checkpoints, seconds:)
    # Every run has ended before any result is taken, so none outlives a failure.
    ended = Queue.new
    threads = checkpoints.map do |b|
      Thread.new do
        export(File.join(dir, "usim-#{b}"), script, b, seconds)
      ensure
        ended << b
      end.tap { _1.report_on_exception = false }
    end
    checkpoints.size.times { ended.pop }
    checkpoints.zip(threads.map(&:value)).map { |b, (run, output, success)| check_export(run, output, success, b) }
  end

  # Runs the reference in run (a new directory) to boundary b replaying the
  # script, recording the events it delivers and exporting state.lmstate at
  # b; returns run, the run's output and whether it succeeded. It asserts
  # nothing, so it can run in a thread.
  def export(run, script, b, seconds)
    ini = "#{run}.ini"
    File.write(ini, "[adapter]\nreplay = #{script}\nrecord = events.log\n" \
                    "export_at = #{b}\nexport_file = state.lmstate\nstop_at = #{b}\n")
    output, status = Open3.capture2e(File.join(ROOT, "reference", "run-usim.sh"), run, seconds.to_s, ini)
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

  # Runs lm dev boot replaying log to the last checkpoint, saving t0-B.lmstate
  # at each, the last screen to screen when given and the H18/H19
  # measurement to measurement; every logged event must have been
  # delivered. Returns the images.
  def boot(dir, log, checkpoints, steps:, measurement:, screen: nil)
    images = checkpoints.map { File.join(dir, "t0-#{_1}.lmstate") }
    saves = checkpoints.zip(images)[0...-1].flat_map { ["--save-state-at", "#{_1}:#{_2}"] }
    out, err, status = Open3.capture3(ENV.fetch("LM"), "dev", "boot", "--boundaries", checkpoints.last.to_s,
                                      "--steps", steps.to_s, "--events", log, *saves,
                                      "--save-state", images.last, "--measure", measurement, *(screen ? ["--screen", screen] : []),
                                      PROM, File.join(ENV.fetch("LM_REF"), "disk-sys-100-0.img"))
    assert_equal 0, status.exitstatus, err
    assert_match(/\Astop BOUNDARY: /, out)
    assert_includes out.lines, "icount #{checkpoints.last - 1}\n"
    events = File.readlines(log).grep_v(/\A#/).size
    assert_includes out.lines, "events #{events}\n"
    images
  end

  # One report, with lm state-diff's output, per checkpoint whose
  # reference image (in its run directory) and T0 image differ.
  def image_reports(checkpoints, reference, t0) =
    checkpoints.zip(reference, t0).filter_map do |b, run, image|
      ref_image = File.join(run, "state.lmstate")
      next if File.binread(ref_image) == File.binread(image)

      out, = Open3.capture2e(ENV.fetch("LM"), "state-diff", "--max", DIFF_LINES.to_s, ref_image, image)
      "boundary #{b}: #{ref_image} (A) and #{image} (B) differ:\n#{out}"
    end
end
