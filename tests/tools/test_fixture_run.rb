# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "stringio"
require "tmpdir"
require_relative "../../tools/lib/lm/fixture_run"

# The pure parts of the fixture run on invented windows, rows and traces:
# the windows file, the greedy choice, the executed rows and the run
# record. The reference-driving part is exercised by a real run.
class TestFixtureRun < Minitest::Test
  FR = LM::FixtureRun

  def window(name, first, last) = FR::Window.new(name:, first:, last:)
  def built(name, first, last, rows, pc: 0) = FR::Built.new(window: window(name, first, last), rows:, pc:)

  def test_windows_file_lines_become_windows_in_order
    windows = FR.parse_windows("10 20 body-10\n21 40 call-21\n")
    assert_equal [window("body-10", 10, 20), window("call-21", 21, 40)], windows
    assert_equal 10, windows.first.length
  end

  def test_windows_file_refuses_overlap_reuse_and_malformed_lines
    { "10 20 a\n20 30 b\n" => "does not start after",
      "10 20 a\n30 40 a\n" => "names used twice",
      "20 20 a\n" => "N is not below M",
      "10 20 A\n" => "line 1 is not",
      "10 20 ../x\n" => "line 1 is not",
      "10 20 a" => "line 1 is not",
      "010 20 a\n" => "line 1 is not" }.each do |text, message|
      error = assert_raises(FR::FormatError) { FR.parse_windows(text) }
      assert_includes error.message, message
    end
    assert_raises(FR::FormatError) { FR.parse_windows((1..257).map { "#{2 * _1} #{2 * _1 + 1} w#{_1}\n" }.join) }
  end

  def test_run_record_windows_are_checked_like_windows_file_lines
    good = {"windows" => [{"name" => "body-10", "first" => 10, "last" => 20}]}
    assert_equal [window("body-10", 10, 20)], FR.recorded_windows(good)
    [{"windows" => [{"name" => "body-10", "first" => "10", "last" => 20}]},
     {"windows" => [{"name" => "../x", "first" => 10, "last" => 20}]},
     {"windows" => [{"name" => "a", "first" => 10, "last" => 10**12}]},
     {"windows" => ["a"]},
     {}].each { |record| assert_raises(FR::FormatError) { FR.recorded_windows(record) } }
  end

  def test_choice_takes_the_fixture_adding_most_uncovered_rows_first
    wide = built("wide", 100, 900, %w[A B C])
    narrow = built("narrow", 10, 20, %w[A])
    other = built("other", 30, 40, %w[D])
    choice = FR.choose([narrow, other, wide], required: %w[A B C D])
    assert_equal [wide, other], choice.chosen.first(2)
    assert_empty choice.uncovered
  end

  def test_choice_breaks_ties_by_length_then_lower_n
    late_short = built("late", 500, 510, %w[A])
    early_short = built("early", 100, 110, %w[A])
    long = built("long", 1, 50, %w[A])
    assert_equal early_short, FR.choose([long, late_short, early_short], required: %w[A]).chosen.first
  end

  def test_choice_stops_when_nothing_adds_a_row_and_reports_the_rest
    only_extra = built("x", 1, 5, %w[Z])
    a = built("a", 10, 15, %w[A Z])
    choice = FR.choose([only_extra, a], required: %w[A B])
    assert_equal [a, only_extra], choice.chosen
    assert_equal %w[B], choice.uncovered
  end

  # The fill takes the most distinct rows first, the shorter on a tie,
  # then the lower N: a one-instruction window adds least.
  def test_choice_fills_to_the_floor_by_most_rows_then_length_then_lower_n
    a = built("a", 100, 200, %w[A])
    one = built("one", 250, 251, %w[Z])
    wide = built("wide", 900, 950, %w[X Y Z])
    early = built("early", 10, 15, %w[Y Z])
    late = built("late", 600, 605, %w[X Z])
    long = built("long", 300, 400, %w[X Z])
    assert_equal [a, wide, early, late, long, one],
                 FR.choose([long, late, one, early, wide, a], required: %w[A]).chosen
  end

  def test_choice_fill_stops_at_the_floor
    many = (1..FR::FLOOR + 5).map { built("w#{_1}", _1 * 10, (_1 * 10) + 1, %w[Z]) }
    assert_equal many.first(FR::FLOOR), FR.choose(many.reverse, required: []).chosen
  end

  def test_choice_of_nothing_built_leaves_every_row_uncovered
    assert_equal FR::Choice.new(chosen: [], uncovered: %w[A]), FR.choose([], required: %w[A])
  end

  def test_executed_rows_exclude_the_last_record_and_rowless_words
    word_rows = Array.new(1 << 16).tap { _1[1] = "A"; _1[2] = "B"; _1[3] = "C" }.freeze
    trace = ["# usim adapter trace 2", "I 7 166 100 1 200 0 200", "I 8 166 102 5 200 0 200",
             "I 9 166 104 2 200 0 200", "I 10 166 106 3 200 0 200"].join("\n") + "\n"
    records = FR.read_records(StringIO.new(trace))
    assert_equal [7, 8, 9, 10], records.map(&:count)
    assert_equal %w[A B], FR.executed_rows(records, word_rows:)
    fixture = FR.built(window("body-8", 8, 10), records.drop(1), word_rows:)
    assert_equal [%w[B], 0o102], [fixture.rows, fixture.pc]
  end

  def test_built_fixtures_whose_instruction_n_is_outside_the_pc_range_are_named
    fixtures = [built("call-10", 10, 20, [], pc: 0o20), built("call-30", 30, 40, [], pc: 0o40),
                built("call-50", 50, 60, [], pc: nil)]
    assert_equal ["call-30: instruction N at pc 40 is outside select_pc 10-20"],
                 FR.outside_pcs(fixtures, 0o10..0o20)
    assert_empty FR.outside_pcs(fixtures, nil)
  end

  def test_records_of_an_overlong_trace_are_refused
    trace = (1..FR::TRACE_LINES_LIMIT + 1).map { "I #{_1} 166 100 1 200 0 200\n" }.join
    assert_raises(FR::FormatError) { FR.read_records(StringIO.new(trace)) }
  end

  def test_a_digest_line_whose_count_goes_back_is_refused
    trace = "# usim adapter trace 2\nD 10 0000000000000000\nI 1 0 0 0 0 0 0\n"
    error = assert_raises(LM::Trace::FormatError) { LM::Trace.each(StringIO.new(trace)).to_a }
    assert_match(/record 1 follows count 10/, error.message)
    trace = "# usim adapter trace 2\nI 5 0 0 0 0 0 0\nD 4 0000000000000000\n"
    error = assert_raises(LM::Trace::FormatError) { LM::Trace.each(StringIO.new(trace)).to_a }
    assert_match(/digest at count 4 follows count 5/, error.message)
  end

  def test_last_digest_is_the_final_d_line_and_holds_only_it
    trace = ["# usim adapter trace 2", "D 5 0000000000000001", "I 6 0 0 0 0 0 0", "D 7 0000000000000002",
             "X 7 tick"].join("\n") + "\n"
    assert_equal LM::Trace::Digest.new(count: 7, digest: "0000000000000002"), FR.last_digest(StringIO.new(trace))
    assert_nil FR.last_digest(StringIO.new("# usim adapter trace 2\nI 1 0 0 0 0 0 0\n"))
  end

  def test_the_producer_of_the_exports_round_trips_and_is_checked
    producer = FR::Producer.new(fork_commit: "f" * 40,
                                adapter: {"trace_interval" => 1000, "trace_full" => 0, "stop_at" => 99,
                                          "replay" => "events.txt"})
    Dir.mktmpdir do |dir|
      path = File.join(dir, FR::PRODUCER_FILE)
      File.write(path, FR.producer_text(producer))
      assert_equal producer, FR.read_producer(path)
      File.write(path, FR.producer_text(producer.with(fork_commit: "c0ffee")))
      assert_raises(FR::FormatError) { FR.read_producer(path) }
      File.write(path, FR.producer_text(producer.with(adapter: producer.adapter.merge("replay" => "other.txt"))))
      assert_raises(FR::FormatError) { FR.read_producer(path) }
      File.write(path, "{}\n")
      assert_raises(FR::FormatError) { FR.read_producer(path) }
    end
  end

  def test_run_record_lists_chosen_windows_by_n_with_relative_files
    record = FR.record(disk: {"artifact" => "disk.img.gz", "image" => "disk.img", "sha256" => "ab"},
                       fork_commit: "c0ffee", memory_frames: 8192,
                       adapter: {"stop_at" => 99, "replay" => "events.txt"}, events_sha256: "ef",
                       last_digest: "D 99 0123456789abcdef",
                       windows: [window("call-50", 50, 60), window("body-10", 10, 20)])
    assert_equal(%w[body-10 call-50], record["windows"].map { _1["name"] })
    assert_equal({"name" => "body-10", "first" => 10, "last" => 20}, record["windows"].first)
    assert_equal "AGPL-3.0-or-later", record["license"]
    assert_equal({"file" => "events.txt", "sha256" => "ef"}, record["events"])
    text = FR.record_text(record)
    assert text.end_with?("}\n")
    assert_equal record, JSON.parse(text)
    refute record.key?("select_pc")
  end

  def test_run_record_keeps_the_pc_range_the_windows_were_selected_by
    record = FR.record(disk: {}, fork_commit: "c0ffee", memory_frames: 8192, adapter: {}, events_sha256: "ef",
                       last_digest: "D 99 0123456789abcdef", windows: [], select_pc: 0o10..0o20)
    assert_equal "10-20", record["select_pc"]
  end
end
