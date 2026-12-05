# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/boot_measure"

class TestBootMeasure < Minitest::Test
  BM = LM::BootMeasure

  TIME_REPORT = <<~TEXT
    stop BOUNDARY: none, upc 166, word 1400014423006267
            3.24 real         2.87 user         0.04 sys
               123011072  maximum resident set size
                       0  average shared memory size
  TEXT

  BOOT = <<~TEXT
    stop BOUNDARY: none, upc 166, word 1400014423006267
    steps 40077669
    icount 999999
    digest 0123456789abcdef records 500000
    digest fdd41e1ffc477d57 records 1000000
  TEXT

  # Interval 5: periodic lines at 5 and 10, written before the boundary's
  # DISPATCH; a stop_at of 10 ends on the periodic line.
  PERIODIC_END = <<~TEXT
    # usim adapter trace 3
    # header
    I 1 166 0 0 0 0 0 2035604
    D 5 1111111111111111 2035700
    D 10 2222222222222222 2036001
  TEXT

  # Interval 5, stop_at 7: the exit line, written after the DISPATCH.
  EXIT_END = <<~TEXT
    # usim adapter trace 3
    D 5 1111111111111111 2035700
    D 7 3333333333333333 2035800
  TEXT

  def measure(from:, to:, counts:) = BM::Measure.new(from:, to:, steps_by_address: counts)

  def timed_run(engine:, round:, wall:, steps: 100, contaminated: false) =
    BM::Run.new(engine:, round:, time: BM::TimeReport.new(wall:, user: wall, sys: 0.0, max_rss: 1000 * round),
                stop: BM::Stop.new(steps:, digest: "d"), load_before: 0.0, load_after: 0.0, busy: 0, contaminated:)

  def test_time_report_gives_seconds_peak_resident_set_and_off_cpu_time
    time = BM.parse_time(TIME_REPORT)
    assert_equal BM::TimeReport.new(wall: 3.24, user: 2.87, sys: 0.04, max_rss: 123_011_072), time
    assert_in_delta 0.33, time.off_cpu
  end

  def test_time_report_without_the_resident_set_is_refused
    assert_raises(BM::FormatError) { BM.parse_time("        3.24 real         2.87 user         0.04 sys\n") }
  end

  def test_boot_output_gives_steps_and_the_last_digest
    assert_equal BM::Stop.new(steps: 40_077_669, digest: "fdd41e1ffc477d57"), BM.parse_boot(BOOT)
  end

  def test_boot_output_that_stopped_elsewhere_is_refused
    assert_raises(BM::FormatError) { BM.parse_boot(BOOT.sub("stop BOUNDARY", "stop BUDGET")) }
  end

  def test_reference_stop_on_a_periodic_line_is_its_step
    assert_equal BM::Stop.new(steps: 2_036_001, digest: "2222222222222222"),
                 BM.reference_stop(PERIODIC_END, boundary: 10, interval: 5)
  end

  def test_reference_stop_on_the_exit_line_is_its_step_less_the_counted_dispatch
    assert_equal BM::Stop.new(steps: 2_035_799, digest: "3333333333333333"),
                 BM.reference_stop(EXIT_END, boundary: 7, interval: 5)
  end

  def test_reference_stop_refuses_a_trace_that_ends_elsewhere
    assert_raises(BM::FormatError) { BM.reference_stop(PERIODIC_END, boundary: 20, interval: 5) }
  end

  def test_trace_without_step_counts_is_refused
    assert_raises(BM::FormatError) { BM.digest_lines(PERIODIC_END.sub("trace 3", "trace 2")) }
  end

  def test_windows_run_from_power_on_and_between_consecutive_digest_lines
    assert_equal [[0, 5, 2_035_700], [5, 10, 301]], BM.windows(PERIODIC_END)
  end

  def test_spread_of_an_odd_and_an_even_sample
    assert_equal BM::Spread.new(median: 2, min: 1, max: 9), BM.spread([9, 1, 2])
    assert_equal BM::Spread.new(median: 2.5, min: 1, max: 9), BM.spread([9, 1, 2, 3])
  end

  def test_summary_keeps_engine_order_and_counts_contaminated_runs
    runs = [timed_run(engine: "usim", round: 1, wall: 2.0), timed_run(engine: "t0", round: 1, wall: 6.0),
            timed_run(engine: "usim", round: 2, wall: 4.0, contaminated: true),
            timed_run(engine: "t0", round: 2, wall: 5.0)]
    usim, t0 = BM.summarize(runs)
    assert_equal ["usim", 2, 100, 3.0, 2000, 1],
                 [usim.engine, usim.runs, usim.steps, usim.wall.median, usim.max_rss, usim.contaminated]
    assert_equal ["t0", 5.5, 0], [t0.engine, t0.cpu.median, t0.contaminated]
  end

  def test_summary_refuses_runs_that_stopped_in_different_places
    runs = [timed_run(engine: "usim", round: 1, wall: 1.0), timed_run(engine: "t0", round: 1, wall: 1.0, steps: 101)]
    assert_raises(BM::FormatError) { BM.summarize(runs) }
  end

  def test_measure_file_gives_the_span_and_steps_by_address
    text = "# lm-measure 3\nsteps 0 10\nh18 0\nh13 prom 00001 4\nh13 control 00166 6\nh19 17000000 1 0\nend\n"
    assert_equal measure(from: 0, to: 10, counts: { ["prom", 1] => 4, ["control", 0o166] => 6 }),
                 BM.parse_measure(text)
  end

  def test_measure_file_whose_counts_miss_steps_or_lack_its_end_is_refused
    assert_raises(BM::FormatError) { BM.parse_measure("# lm-measure 3\nsteps 0 10\nh13 prom 00001 4\nend\n") }
    assert_raises(BM::FormatError) { BM.parse_measure("# lm-measure 3\nsteps 0 4\nh13 prom 00001 4\n") }
    assert_raises(BM::FormatError) { BM.parse_measure("# lm-measure 2\nsteps 0 4\nh13 prom 00001 4\nend\n") }
  end

  def test_phases_split_the_first_cut_by_space_and_difference_the_rest
    cuts = { 1 => measure(from: 0, to: 10, counts: { ["prom", 1] => 4, ["control", 7] => 6 }),
             50 => measure(from: 0, to: 30, counts: { ["prom", 1] => 4, ["control", 7] => 20, ["control", 9] => 6 }) }
    prom, cold, rest = BM.phases(cuts)
    assert_equal ["PROM", 4, { ["prom", 1] => 4 }], [prom.name, prom.steps, prom.steps_by_address]
    assert_equal ["cold boot", 6], [cold.name, cold.steps]
    assert_equal ["boundaries 1 to 50", 1, 50, 20, { ["control", 7] => 14, ["control", 9] => 6 }],
                 [rest.name, rest.first, rest.last, rest.steps, rest.steps_by_address]
    assert_equal [["control", 7, 14], ["control", 9, 6]], BM.top(rest, 5)
  end

  def test_phases_refuse_cuts_whose_difference_is_not_their_step_span
    cuts = { 1 => measure(from: 0, to: 10, counts: { ["control", 1] => 4, ["control", 2] => 6 }),
             2 => measure(from: 0, to: 30, counts: { ["control", 1] => 4, ["control", 3] => 26 }) }
    assert_raises(BM::FormatError) { BM.phases(cuts) }
  end

  def test_phases_refuse_cuts_not_from_power_on_or_not_starting_at_boundary_1
    assert_raises(BM::FormatError) { BM.phases({ 2 => measure(from: 0, to: 1, counts: {}) }) }
    assert_raises(BM::FormatError) { BM.phases({ 1 => measure(from: 5, to: 6, counts: {}) }) }
  end

  def test_nearest_name_is_the_name_at_or_the_offset_past_the_nearest_below
    names = { 0o164 => "QMLP", 0o365 => "XBIND" }
    assert_equal ["QMLP", "QMLP+2", "XBIND+13", ""],
                 [0o164, 0o166, 0o400, 0o100].map { BM.nearest_name(_1, names) }
  end
end
