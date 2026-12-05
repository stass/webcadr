# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

# The browser's display is pixel-exact (plan.md S5.2): the Wasm core under
# Node (tools/wasm-boot.mjs --rows-screen) runs from power-on on the
# release disk in LM_REF, replaying the typed session's log
# (tests/fixtures/100/typed-session.events, as check-g2w does), in the
# browser run loop's chunks; after each chunk the worker's display posts
# the changed rows, with one frame of credit, and the page's screen
# applies them. At boundary 2,000,000 the page's pixels, written as a PBM,
# must equal the screen lm boot --screen dumps natively at the same
# boundary, byte for byte, and the two runs must print the same counts.
# The boot has written text by then, so the screen is not blank. About
# 10 s; the two runs go in parallel, in a directory under LM_REF that is
# kept when the check fails.
class TestWebScreen < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  EVENTS = File.join(ROOT, "tests/fixtures/100/typed-session.events")
  HOST = File.join(ROOT, "tools/wasm-boot.mjs")
  BOUNDARY = 2_000_000
  COUNTS = /\A(steps|icount|vtime|events|tv mode) /

  def test_the_screen_the_page_builds_from_posted_rows_equals_the_native_dump
    disk = File.join(ENV.fetch("LM_REF", ""), "disk-sys-100-0.img")
    skip "LM_REF holds no release disk" unless File.file?(disk)
    skip "#{node} is not installed" unless node_installed?

    dir = Dir.mktmpdir("web-screen", ENV.fetch("LM_REF"))
    native, page = %w[native page].map { File.join(dir, "#{_1}.pbm") }
    options = ["--boundaries", BOUNDARY.to_s, "--steps", (4_000_000 + (BOUNDARY * 64)).to_s, "--events", EVENTS]
    commands = [[ENV.fetch("LM"), "boot", *options, "--screen", native, PROM, disk],
                [node, HOST, *options, "--rows-screen", page, core, PROM, disk]]
    # Both runs end before anything is checked, so neither outlives a failure.
    runs = commands.map { |command| Thread.new { Open3.capture3(*command) } }.map(&:value)
    runs.each { |_, err, status| assert status.success?, err }
    assert_equal(*runs.map { |out, _, _| out.lines.grep(COUNTS) })
    expected, actual = [native, page].map { File.binread(_1) }
    assert expected.lines.drop(2).join.count("1").positive?, "the native screen is blank at boundary #{BOUNDARY}"
    assert expected == actual, "the page's screen differs from lm boot's in #{differing(expected, actual)}: #{dir}"
    FileUtils.rm_rf(dir)
  end

  private

  def node = ENV.fetch("NODE", "node")

  def core = ENV.fetch("LM_WASM", File.join(ROOT, "build/wasm/lm-core.wasm"))

  def node_installed?
    system(node, "--version", out: File::NULL, err: File::NULL)
  rescue Errno::ENOENT
    false
  end

  def differing(expected, actual)
    return "length (#{expected.bytesize} and #{actual.bytesize} bytes)" if expected.bytesize != actual.bytesize

    "#{expected.each_char.zip(actual.each_char).count { _1 != _2 }} characters"
  end
end
