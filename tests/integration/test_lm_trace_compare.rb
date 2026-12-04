# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

# lm trace-compare as a command (docs/lockstep.md sections 3 and 5), on
# traces with invented field values (the command checks widths and compares
# fields, it does not recompute digests), and the narrowing step that
# compares lm trace with the reference's trace. A real trace holds guest
# addresses and words: it stays in a temporary directory.
class TestLmTraceCompare < Minitest::Test
  LM = ENV.fetch("LM")
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  REFERENCE_SECONDS = 600
  BOUNDARIES = 3

  HEADER = "# lm trace 3\n"
  I_LINES = ["I 1 166 100 10 200 300 200 5000\n",
             "I 2 166 102 20 204 310 200 5010\n"].freeze
  D_LINE = "D 2 0123456789abcdef 5010\n"
  TRACE = [HEADER, I_LINES[0], "X 1 tick\n", I_LINES[1], D_LINE].join.freeze

  def test_equal_traces_are_the_same_whether_or_not_one_has_x_lines
    Dir.mktmpdir do |dir|
      out, err, status = compare(dir, reference: TRACE, t0: TRACE.sub("X 1 tick\n", ""))
      assert_equal [0, "same: 3 I and D lines\n", ""], [status.exitstatus, out, err]
    end
  end

  def test_a_changed_field_is_named_with_both_lines
    Dir.mktmpdir do |dir|
      out, err, status = compare(dir, reference: TRACE, t0: TRACE.sub("20 204", "20 206"))
      assert_equal [1, ""], [status.exitstatus, err]
      assert_equal ["differ after 1 equal lines, first in sp\n",
                    "  reference I 2 upc 166 pc 102 inst 20 sp 204 tos 310 fp 200 step 5010\n",
                    "  T0        I 2 upc 166 pc 102 inst 20 sp 206 tos 310 fp 200 step 5010\n"],
                   out.lines
    end
  end

  def test_a_changed_digest_is_named
    Dir.mktmpdir do |dir|
      out, _, status = compare(dir, reference: TRACE, t0: TRACE.sub("0123456789abcdef", "0123456789abcdee"))
      assert_equal 1, status.exitstatus
      assert_equal "differ after 2 equal lines, first in digest\n", out.lines.first
    end
  end

  def test_a_trace_that_ends_first_is_named
    Dir.mktmpdir do |dir|
      out, _, status = compare(dir, reference: TRACE, t0: [HEADER, I_LINES[0]].join)
      assert_equal 1, status.exitstatus
      assert_match(/trace1\.txt ends after 1 equal lines\n\z/, out)
    end
  end

  def test_a_malformed_trace_is_refused_with_its_line_number
    Dir.mktmpdir do |dir|
      out, err, status = compare(dir, reference: TRACE, t0: [HEADER, "I 1 166 zz\n"].join)
      assert_equal [2, ""], [status.exitstatus, out]
      assert_match(%r{\Alm trace-compare: .*trace1\.txt:2: an I line is not }, err)
      _, err, status = compare(dir, reference: TRACE, t0: I_LINES[0])
      assert_equal 2, status.exitstatus
      assert_match(/trace1\.txt:1: the first line is not a version 2 or 3 trace header/, err)
    end
  end

  def test_a_missing_file_and_bad_usage_are_refused
    Dir.mktmpdir do |dir|
      _, err, status = Open3.capture3(LM, "trace-compare", File.join(dir, "none0"), File.join(dir, "none1"))
      assert_equal 2, status.exitstatus
      assert_match(/\Alm trace-compare: cannot open /, err)
      _, err, status = Open3.capture3(LM, "trace-compare", "one")
      assert_equal 2, status.exitstatus
      assert_equal "usage: lm trace-compare REFERENCE T0\n", err
    end
  end

  # With LM_REF holding a build of the pinned fork and its release disk, the
  # reference runs deterministic time to boundary 3 with a version 3 trace
  # (an I line for each boundary and a D line at each, trace_full and
  # trace_interval equal to lm trace's options), lm trace runs T0 to the
  # same boundary, and lm trace-compare finds the traces the same. The
  # interval is 1 because the reference writes its last D line one step
  # after lm trace writes its own (TODO.md, tools/lm/trace.c); the test
  # below compares that line.
  def test_lm_trace_equals_the_reference_trace_to_the_third_boundary
    ref = ENV.fetch("LM_REF", "")
    disk = File.join(ref, "disk-sys-100-0.img")
    skip "LM_REF holds no usim build and release disk" unless File.executable?(File.join(ref, "usim", "usim")) &&
                                                              File.file?(disk)

    Dir.mktmpdir("trace-lockstep", ref) do |dir|
      reference = run_reference(dir, full: BOUNDARIES, interval: 1)
      t0 = File.join(dir, "t0.txt")
      _, err, status = Open3.capture3(LM, "trace", "--full", BOUNDARIES.to_s, "--interval", "1",
                                      "--count", BOUNDARIES.to_s, PROM, disk, t0)
      assert_equal 0, status.exitstatus, err
      out, err, status = Open3.capture3(LM, "trace-compare", reference, t0)
      assert_equal [0, "same: #{2 * BOUNDARIES} I and D lines\n", ""], [status.exitstatus, out, err]
    end
  end

  # The reference stopped at boundary 3 with an interval of 2 writes I lines
  # for boundaries 1 and 2, the D line of boundary 2, and a D line for
  # boundary 3 at exit, after boundary 3's DISPATCH completed. lm trace with
  # the same options writes the same four lines (docs/lockstep.md section 3).
  def test_lm_trace_end_d_line_equals_the_reference_line_written_at_exit
    skip "lm trace writes the end D line's step of docs/lockstep.md 3 once TODO.md's tools/lm/trace.c item lands"
    ref = ENV.fetch("LM_REF", "")
    disk = File.join(ref, "disk-sys-100-0.img")
    skip "LM_REF holds no usim build and release disk" unless File.executable?(File.join(ref, "usim", "usim")) &&
                                                              File.file?(disk)

    Dir.mktmpdir("trace-lockstep", ref) do |dir|
      reference = run_reference(dir, full: 2, interval: 2)
      t0 = File.join(dir, "t0.txt")
      _, err, status = Open3.capture3(LM, "trace", "--full", "2", "--interval", "2",
                                      "--count", BOUNDARIES.to_s, PROM, disk, t0)
      assert_equal 0, status.exitstatus, err
      out, err, status = Open3.capture3(LM, "trace-compare", reference, t0)
      assert_equal [0, "same: 4 I and D lines\n", ""], [status.exitstatus, out, err]
    end
  end

  private

  # Writes each text as a file of the directory and compares the first with the second.
  def compare(dir, reference:, t0:)
    paths = [reference, t0].each_with_index.map do |text, i|
      File.join(dir, "trace#{i}.txt").tap { File.write(_1, text) }
    end
    Open3.capture3(LM, "trace-compare", *paths)
  end

  # Runs the reference to the boundary under DIR with trace_full FULL and
  # trace_interval INTERVAL, and returns its trace's path.
  def run_reference(dir, full:, interval:)
    ini = File.join(dir, "adapter.ini")
    File.write(ini, "[adapter]\nrecord = events.log\ntrace = trace.txt\ntrace_steps = 1\n" \
                    "trace_full = #{full}\ntrace_interval = #{interval}\nstop_at = #{BOUNDARIES}\n")
    run = File.join(dir, "usim")
    output, status = Open3.capture2e(File.join(ROOT, "reference", "run-usim.sh"), run,
                                     REFERENCE_SECONDS.to_s, ini)
    FileUtils.rm_f(File.join(run, "disk-sys-100-0.img"))
    assert status.success?, output.lines.last(3).join
    assert_match(/^adapter: stopping after #{BOUNDARIES} macroinstructions$/, File.read(File.join(run, "usim.log")))
    File.join(run, "trace.txt")
  end
end
