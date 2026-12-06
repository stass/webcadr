# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# tools/build-listener-checkpoint over a stand-in for `lm boot` that writes
# the image and screen it is asked for: a reproducible build matches its pin
# and is copied out, --repin writes the pin from the build, and a build
# that differs from its pin, or two builds that differ from each other, or
# a failed run, are refused with nothing copied out. The real build needs
# the release disk and runs in `make web-checkpoint`.

require "digest"
require "fileutils"
require "json"
require "minitest/autorun"
require "open3"
require "tmpdir"

class TestBuildListenerCheckpoint < Minitest::Test
  TOOL = File.expand_path("../../tools/build-listener-checkpoint", __dir__)

  # Refuses an existing --save-state, as lm boot does; writes "image <boundary>"
  # (plus the process id when VARY is set) to --save-state and "screen" to --screen.
  FAKE_LM = <<~RUBY
    #!/usr/bin/env ruby
    # frozen_string_literal: true
    exit 3 if ENV["FAIL"]
    at = ->(flag) { ARGV[ARGV.index(flag) + 1] }
    abort "lm boot: \#{at.("--save-state")}: exists" if File.exist?(at.("--save-state"))
    File.binwrite(at.("--save-state"), "image \#{at.("--boundaries")}\#{ENV['VARY'] ? Process.pid : ''}")
    File.binwrite(at.("--screen"), "screen")
  RUBY

  def setup
    @dir = Dir.mktmpdir("listener-checkpoint")
    @lm = File.join(@dir, "lm")
    File.write(@lm, FAKE_LM)
    File.chmod(0o755, @lm)
    @pin = File.join(@dir, "pin.json")
    @out = File.join(@dir, "x.state")
  end

  def teardown = FileUtils.remove_entry(@dir)

  # The image carries its place in the log it ran, and a run resumed from
  # it (lm boot --load-state, the browser tests) continues with events of
  # its own after the boundary: the pin's log ends before it.
  def test_the_shipped_pins_event_log_ends_before_its_boundary
    root = File.expand_path("../..", __dir__)
    pin = JSON.parse(File.read(File.join(root, "web/listener-checkpoint.json")), symbolize_names: true)
    counts = File.readlines(File.join(root, pin[:events]), chomp: true)
                 .reject { _1.empty? || _1.start_with?("#") }
                 .map { Integer(_1.split.first, 10) }
    refute_empty counts
    assert_operator counts.max, :<, pin[:boundary]
  end

  def test_a_reproducible_build_matching_its_pin_is_copied_out
    write_pin(size: 11, sha256: Digest::SHA256.hexdigest("image 12345"), screen_sha256: Digest::SHA256.hexdigest("screen"))
    _, err, status = build
    assert status.success?, err
    assert_equal "image 12345", File.binread(@out)
  end

  def test_a_second_build_in_the_same_work_directory_replaces_the_first_runs_files
    write_pin(size: 11, sha256: Digest::SHA256.hexdigest("image 12345"), screen_sha256: Digest::SHA256.hexdigest("screen"))
    2.times do
      _, err, status = build
      assert status.success?, err
    end
    assert_equal "image 12345", File.binread(@out)
  end

  def test_repin_writes_the_build_into_the_pin
    write_pin
    _, err, status = build("--repin")
    assert status.success?, err
    pin = JSON.parse(File.read(@pin), symbolize_names: true)
    assert_equal({file: "x.state", boundary: 12_345, events: "e.events", size: 11,
                  sha256: Digest::SHA256.hexdigest("image 12345"), screen_sha256: Digest::SHA256.hexdigest("screen")}, pin)
  end

  def test_a_build_other_than_its_pin_is_refused
    write_pin(size: 11, sha256: "0" * 64, screen_sha256: Digest::SHA256.hexdigest("screen"))
    _, err, status = build
    refute status.success?
    assert_match(/is not its pin/, err)
    refute File.exist?(@out)
  end

  def test_two_builds_that_differ_are_refused
    write_pin
    _, err, status = build("--repin", env: {"VARY" => "1"})
    refute status.success?
    assert_match(/two builds differ/, err)
    refute File.exist?(@out)
  end

  def test_an_output_other_than_the_pinned_file_is_refused
    write_pin
    @out = File.join(@dir, "y.state")
    _, err, status = build("--repin")
    refute status.success?
    assert_match(/not the pin's file x.state/, err)
  end

  def test_a_failed_run_is_refused
    write_pin
    _, err, status = build("--repin", env: {"FAIL" => "1"})
    refute status.success?
    assert_match(/failed/, err)
  end

  private

  def write_pin(**pinned) =
    File.write(@pin, JSON.generate({file: "x.state", boundary: 12_345, events: "e.events", **pinned}))

  def build(*extra, env: {}) =
    Open3.capture3(env, "ruby", TOOL, "--lm", @lm, "--prom", "p", "--disk", "d", "--pin", @pin,
                   "--work", File.join(@dir, "work"), "--out", @out, *extra)
end
