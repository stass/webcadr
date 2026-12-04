# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "typed_session"

# Gate G2w (plan.md): the Wasm core under Node runs the G2 replay with
# equal images. tools/wasm-boot.mjs runs build/wasm/lm-core.wasm and lm
# boot runs T0 natively, both from power-on on the release disk in LM_REF,
# replaying the typed session's recorded keys
# (tests/fixtures/100/typed-session.events: the keys the reference
# delivered replaying TypedSession::SCRIPT, as check-g2 records them), and
# each saves a state image at every checkpoint and dumps the screen at the
# last. Every pair of images, the screens and the counts each run prints
# must be equal byte for byte; the native images are the reference's by
# check-g2. Each run also prints its record digest (docs/reference.md,
# State and digest) folded over every boundary from power-on, at each
# checkpoint and at the stop, so a divergence between checkpoints that
# leaves equal images is caught too: the digests must be equal and count
# every boundary. By default the checkpoints are the first boundary and boundary
# 2,000,000, about 10 s a run, and the session's first keys are moved to
# fall due from boundary 1,000,000, so the log's keys reach the keyboard
# before the run ends (the guest need not read them; both machines must
# deliver them alike). LM_G2W_FULL=1 replays the session unchanged to
# check-g2's checkpoints, to boundary 250,000,000, about 12 minutes a
# run. The two runs go in
# parallel, in a directory under LM_REF that is kept when a check fails.
class TestG2wImages < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  EVENTS = File.join(ROOT, "tests/fixtures/100/typed-session.events")
  HOST = File.join(ROOT, "tools/wasm-boot.mjs")
  SHORT = [1, 2_000_000].freeze
  EARLY_FROM = 1_000_000
  EARLY_KEYS = 8
  FULL = [1, 160_010_000, 160_060_000, TypedSession::BOUNDARY].freeze
  COUNTS = /\A(steps|icount|vtime|events|tv mode|boundary [0-9]+ digest|digest) /
  DIFF_LINES = 40

  # A run's files and what it printed and returned.
  Run = Data.define(:name, :images, :screen, :out, :err, :status)

  def test_wasm_images_and_screen_equal_the_native_runs
    disk = File.join(ENV.fetch("LM_REF", ""), "disk-sys-100-0.img")
    skip "LM_REF holds no release disk" unless File.file?(disk)
    skip "#{node} is not installed" unless node_installed?

    full = ENV["LM_G2W_FULL"] == "1"
    checkpoints = full ? FULL : SHORT
    dir = Dir.mktmpdir("g2w-images", ENV.fetch("LM_REF"))
    log = full ? EVENTS : early_log(dir)
    # Both runs end before anything is checked, so neither outlives a failure.
    native, wasm = { "native" => native_command(disk), "wasm" => wasm_command(disk) }
                   .map { |name, command| Thread.new { boot(dir, name, command, checkpoints, log) } }
                   .map(&:value)
    [native, wasm].each { check_run(_1, checkpoints) }
    refute_includes native.out.lines, "events 0\n"
    assert_equal native.out.lines.grep(COUNTS), wasm.out.lines.grep(COUNTS)
    reports = checkpoints.zip(native.images, wasm.images).filter_map { |b, n, w| difference(b, n, w) }
    assert reports.empty?, reports.join("\n")
    assert File.binread(native.screen) == File.binread(wasm.screen), "the screens differ"
    FileUtils.rm_rf(dir)
  end

  private

  def node = ENV.fetch("NODE", "node")

  def node_installed?
    system(node, "--version", out: File::NULL, err: File::NULL)
  rescue Errno::ENOENT
    false
  end

  def native_command(disk) = ->(options) { [ENV.fetch("LM"), "boot", *options, PROM, disk] }

  def wasm_command(disk)
    core = ENV.fetch("LM_WASM", File.join(ROOT, "build/wasm/lm-core.wasm"))
    ->(options) { [node, HOST, *options, core, PROM, disk] }
  end

  # The session's first EARLY_KEYS keys, due one a boundary from
  # EARLY_FROM, in a log written to dir; returns its path.
  def early_log(dir)
    header, *keys = File.readlines(EVENTS)
    moved = keys.first(EARLY_KEYS).each_with_index.map { |line, i| "#{EARLY_FROM + i} #{line.split(' ', 2).last}" }
    File.join(dir, "early.events").tap { File.write(_1, [header, *moved].join) }
  end

  # Runs command to the last checkpoint replaying log, saving
  # NAME-B.lmstate at each checkpoint B and NAME.pbm at the stop. It
  # asserts nothing, so it can run in a thread.
  def boot(dir, name, command, checkpoints, log)
    images = checkpoints.map { File.join(dir, "#{name}-#{_1}.lmstate") }
    screen = File.join(dir, "#{name}.pbm")
    last = checkpoints.last
    saves = checkpoints.zip(images)[0...-1].flat_map { ["--save-state-at", "#{_1}:#{_2}"] }
    options = ["--boundaries", last.to_s, "--steps", (4_000_000 + (last * 64)).to_s, "--events", log,
               *saves, "--save-state", images.last, "--screen", screen]
    out, err, status = Open3.capture3(*command.call(options))
    Run.new(name:, images:, screen:, out:, err:, status:)
  end

  # Exits 0 at the last checkpoint, having printed a digest of every
  # boundary at each checkpoint: B records at checkpoint B.
  def check_run(run, checkpoints)
    assert_equal 0, run.status.exitstatus, "#{run.name}: #{run.err}"
    assert_match(/\Astop BOUNDARY: /, run.out)
    assert_includes run.out.lines, "icount #{checkpoints.last - 1}\n"
    digests = run.out.lines.grep(/digest/).map { _1.sub(/digest \h{16} /, "digest X ") }
    expected = checkpoints[0...-1].map { "boundary #{_1} digest X records #{_1}\n" }
    assert_equal [*expected, "digest X records #{checkpoints.last}\n"], digests, run.name
  end

  def difference(boundary, native, wasm)
    return if File.binread(native) == File.binread(wasm)

    out, = Open3.capture2e(ENV.fetch("LM"), "state-diff", "--max", DIFF_LINES.to_s, native, wasm)
    "boundary #{boundary}: #{native} (A) and #{wasm} (B) differ:\n#{out}"
  end
end
