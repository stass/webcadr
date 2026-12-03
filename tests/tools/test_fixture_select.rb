# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "stringio"
require "tmpdir"
require_relative "../../tools/lib/lm/fixture_select"

# The fixture selector on hand-written traces. Words 1 to 4 belong to the
# invented rows A to D, every other word to no row; frame pointers are
# small numbers chosen per case.
class TestFixtureSelect < Minitest::Test
  FS = LM::FixtureSelect
  ROWS = {1 => "A", 2 => "B", 3 => "C", 4 => "D"}.freeze
  WORD_ROWS = Array.new(1 << 16) { ROWS[_1] }.freeze
  ALL = %w[A B C D].freeze

  # Records: 1 calls A (fp 200), A calls B (fp 300) at 3, B returns at 6,
  # A returns at 8. Body B is 4-5, call B 3-6, call A 1-8; A has a nested
  # activation, so no body window.
  NESTED = [[3, 100], [1, 200], [3, 200], [2, 300], [2, 300], [1, 200], [1, 200], [4, 100]].freeze

  # Steps are [word, fp] or [word, fp, pc] records, counted from 1, event kinds, and
  # [:skip, n], which leaves out the next n counts.
  def trace(steps, header: FS::VERSION_LINE)
    count = 0
    lines = steps.filter_map do |step|
      case step
      in [:skip, n] then (count += n) && nil
      in [word, fp] then format("I %d 166 0 %o 0 0 %o", count += 1, word, fp)
      in [word, fp, pc] then format("I %d 166 %o %o 0 0 %o", count += 1, pc, word, fp)
      in String then "X #{count} #{step}"
      end
    end
    "#{[header, *lines].join("\n")}\n"
  end

  def select(steps, required:, allowed: ALL, pcs: nil) = select_text(trace(steps), required:, allowed:, pcs:)

  def select_text(text, required:, allowed: ALL, pcs: nil) =
    FS.call(StringIO.new(text), word_rows: WORD_ROWS, allowed:, required:, pcs:)

  def lines(result) = result.windows.map(&:to_s)

  def refused(text, pattern)
    error = assert_raises(LM::Trace::FormatError, FS::FormatError) { select_text(text, required: %w[A]) }
    assert_match pattern, error.message
  end

  def test_nested_activations_give_body_and_call_windows
    assert_equal ["4 5 body-4"], lines(select(NESTED, required: %w[B]))
    assert_equal ["3 6 call-3"], lines(select(NESTED, required: %w[C]))
    assert_equal ["1 8 call-1"], lines(select(NESTED, required: %w[A]))
  end

  def test_a_window_overlapping_one_kept_is_not_kept_and_the_row_is_reported
    result = select(NESTED, required: %w[B C])
    assert_equal ["4 5 body-4"], lines(result)
    assert_equal({"B" => 1, "C" => 0}, result.shortfall)
  end

  def test_an_event_inside_an_activation_spoils_its_windows_for_every_kind
    LM::Trace::EVENT_KINDS.each do |kind|
      steps = NESTED.dup.insert(4, kind)
      assert_empty select(steps, required: %w[A]).windows, kind
      assert_empty select(steps, required: %w[B]).windows, kind
      assert_empty select(steps, required: %w[C]).windows, kind
    end
  end

  def test_an_event_after_the_last_record_of_a_body_spoils_only_the_call
    steps = NESTED.dup.insert(5, "pending")
    assert_equal ["4 5 body-4"], lines(select(steps, required: %w[B]))
    assert_empty select(steps, required: %w[C]).windows
  end

  def test_an_event_before_the_first_record_of_a_window_does_not_spoil_it
    steps = NESTED.dup.insert(2, "tick")
    assert_equal ["4 5 body-4"], lines(select(steps, required: %w[B]))
    assert_equal ["3 6 call-3"], lines(select(steps, required: %w[C]))
  end

  def test_a_frame_pointer_returning_below_the_caller_empties_the_stack
    steps = NESTED.dup.tap { _1[5] = [1, 150] }
    ALL.each { assert_empty select(steps, required: [_1]).windows }
  end

  # A (fp 200) opens a call to C, then calls B (fp 300), whose value is
  # C's last argument: B's return activates C at fp 250 (count 6). C
  # returns to A at 8, A to its caller at 9. The call window starts at A's
  # instruction that activated B and holds both calls; B gives no body.
  def test_a_return_that_activates_an_open_call_replaces_the_returning_activation
    steps = [[4, 100], [1, 200], [1, 200], [2, 300], [2, 300], [3, 250], [3, 250], [1, 200], [4, 100]]
    assert_equal ["6 7 body-6"], lines(select(steps, required: %w[C]))
    assert_equal ["3 8 call-3"], lines(select(steps, required: %w[B]))
    assert_equal ["1 9 call-1"], lines(select(steps, required: %w[D]))
  end

  # A (fp 200) calls B (fp 300), which calls C (fp 400) for its value:
  # C's return at 8 goes through B's to A. B gives a call window, C none.
  def test_a_return_past_several_frames_to_a_caller_on_the_stack_closes_the_lowest
    steps = [[3, 100], [1, 200], [1, 200], [2, 300], [2, 300], [3, 400], [3, 400], [1, 200], [4, 100]]
    assert_equal ["3 8 call-3"], lines(select(steps, required: %w[B]))
    assert_empty select(steps, required: %w[C]).windows.select { _1.first == 5 }
  end

  # A, at pc 20, calls B, at pc 40, twice: call windows 3-6 and 7-9 start
  # in A; body 4-5 and call 1-10 do not.
  DRIVER = [[3, 100, 0o10], [1, 200, 0o20], [1, 200, 0o20], [2, 300, 0o40], [2, 300, 0o40], [1, 200, 0o20],
            [1, 200, 0o20], [2, 300, 0o40], [1, 200, 0o20], [4, 100, 0o10]].freeze

  def test_a_pc_range_keeps_every_window_starting_in_it
    result = select(DRIVER, required: %w[B C], pcs: 0o20..0o20)
    assert_equal ["3 6 call-3", "7 9 call-7"], lines(result)
    assert_equal({"B" => 2, "C" => 0}, result.shortfall)
  end

  def test_a_pc_range_keeps_the_earlier_of_overlapping_windows
    assert_equal ["1 10 call-1"], lines(select(DRIVER, required: %w[A], pcs: 0o10..0o20))
  end

  # Each group is a chain of calls DEPTH deep from fp 100, all at pc 20:
  # DEPTH nested call windows, the outer one overlapping the rest, so the
  # choice keeps one window per group, for every group however many
  # candidates come before it (1200 here).
  def test_a_pc_range_chooses_over_every_candidate
    depth = 10
    groups = 120
    chain = [*(1..depth), *(0...depth).reverse_each].map { [1, 100 * (_1 + 1), 0o20] }
    steps = Array.new(groups) { [[1, 100, 0o20], *chain, [1, 100, 0o20]] }.flatten(1)
    result = select(steps, required: %w[A], pcs: 0o20..0o20)
    assert_equal groups, result.windows.size
    assert(result.windows.all? { _1.shape == "call" && _1.length == 2 * depth })
  end

  # A call window of MAX_LENGTH instructions closes after the windows
  # nested in it, which start later; it is kept and they are not.
  def test_a_pc_range_keeps_a_window_of_the_longest_length_over_those_inside_it
    inside = (2..FS::MAX_LENGTH).map { [1, _1.even? ? 200 : 300, 0o20] }
    after = [[1, 100], [1, 200], [1, 100], [1, 100], [1, 200], [1, 200], [1, 100]].map { [*_1, 0o20] }
    result = select([[1, 100, 0o20], *inside, *after], required: %w[A], pcs: 0o20..0o20)
    assert_equal ["1 1001 call-1", "1004 1007 call-1004"], lines(result)
  end

  def test_a_pc_range_is_first_last_in_octal
    assert_equal 0o10..0o20, FS.parse_pcs("10-20")
    %w[20-10 8-9 10 -10 10-20-30].each { |text| assert_raises(FS::FormatError, text) { FS.parse_pcs(text) } }
  end

  def test_an_instruction_outside_the_allowed_set_rejects_the_windows_that_run_it
    assert_empty select(NESTED, required: %w[C], allowed: %w[A C D]).windows
    assert_equal ["4 5 body-4"], lines(select(NESTED.dup.tap { _1[6] = [9, 200] }, required: %w[B]))
    assert_empty select(NESTED.dup.tap { _1[6] = [9, 200] }, required: %w[A]).windows
  end

  def test_the_instruction_at_the_last_boundary_is_not_executed_by_the_window
    steps = NESTED.dup.tap { _1[4] = [9, 300] }
    assert_equal ["4 5 body-4"], lines(select(steps, required: %w[B]))
  end

  def test_a_window_runs_one_to_a_thousand_instructions
    body = ->(boundaries) { [[3, 100], *Array.new(boundaries) { [1, 200] }, [4, 100]] }
    assert_equal ["2 1001 body-2"], lines(select(body.call(1000), required: %w[A]))
    assert_equal ["2 1002 body-2"], lines(select(body.call(1001), required: %w[A]))
    assert_empty select(body.call(1002), required: %w[A]).windows
    assert_equal ["1 3 call-1"], lines(select(body.call(1), required: %w[A]))
  end

  def test_an_activation_open_past_the_length_limit_still_lets_nested_ones_select
    steps = [[4, 100], *Array.new(1500) { [4, 200] }, [3, 200], [1, 300], [1, 300], [4, 200], [4, 100]]
    assert_equal ["1503 1504 body-1503"], lines(select(steps, required: %w[A]))
    assert_equal ["1502 1505 call-1502"], lines(select(steps, required: %w[C]))
  end

  def test_each_row_keeps_its_four_shortest_candidates
    lengths = [5, 1, 4, 2, 3, 1]
    steps = lengths.flat_map { [[3, 100], *Array.new(_1 + 1) { [1, 200] }] } << [3, 100]
    windows = select(steps, required: %w[A]).windows
    assert_equal 4, windows.size
    assert_equal [1, 1, 2, 3], windows.map(&:length).sort
    assert(windows.each_cons(2).all? { |a, b| a.last < b.first })
  end

  def test_the_run_keeps_at_most_256_windows
    rows = Array.new(70) { "R#{_1}" }
    word_rows = Array.new(1 << 16) { rows[_1 - 100] if (100...170).cover?(_1) }
    steps = (0...350).flat_map { [[3, 100], [100 + (_1 % 70), 200], [100 + (_1 % 70), 200]] } << [3, 100]
    result = FS.call(StringIO.new(trace(steps)), word_rows:, allowed: rows, required: rows)
    assert_equal FS::MAX_WINDOWS, result.windows.size
    assert(result.windows.each_cons(2).all? { |a, b| a.last < b.first })
    assert_equal rows.last(6), result.shortfall.keys
  end

  def test_a_trace_not_beginning_with_the_version_line_is_refused
    refused(trace(NESTED, header: "# usim adapter trace 1"), /does not begin/)
    refused(trace(NESTED, header: "# usim\n#{FS::VERSION_LINE}"), /does not begin/)
    refused("", /does not begin/)
  end

  def test_no_window_spans_a_gap_in_the_counts
    steps = [[3, 100], [1, 200], [:skip, 5], [1, 200], [4, 100], [3, 100], [1, 200], [1, 200], [4, 100]]
    assert_equal ["11 12 body-11"], lines(select(steps, required: %w[A]))
    assert_equal ["10 13 call-10"], lines(select(steps, required: %w[C]))
  end

  def test_an_event_line_in_a_gap_does_not_spoil_the_window_after_it
    steps = [[3, 100], [:skip, 5], "tick", [3, 100], [1, 200], [1, 200], [4, 100]]
    assert_equal ["8 9 body-8"], lines(select(steps, required: %w[A]))
    assert_equal ["7 10 call-7"], lines(select(steps, required: %w[C]))
  end

  def test_malformed_trace_lines_are_refused
    header = "#{FS::VERSION_LINE}\n"
    refused("#{header}I 1 166 0 1 0 0 #{'0' * 300}\n", /over 256 bytes/)
    refused("#{header}I 1 166 0 1 0 0 0", /unterminated/)
    refused("#{header}I 2 166 0 1 0 0 0\nI 1 166 0 1 0 0 0\n", /record 1 follows count 2/)
    refused("#{header}I 1 166 0 1 0 0 0\nI 1 166 0 1 0 0 0\n", /record 1 follows count 1/)
    refused("#{header}I 0 166 0 1 0 0 0\n", /record 0 follows count 0/)
    refused("#{header}I 2 166 0 1 0 0 0\nX 1 disk\n", /event at count 1 follows count 2/)
    refused("#{header}X 3 disk\nI 3 166 0 1 0 0 0\n", /record 3 follows count 3/)
    refused("#{header}I 01 166 0 1 0 0 0\n", /bad trace line/)
    refused("#{header}X 0 reboot\n", /bad trace line/)
    refused("#{header}I 1 166 0 1 0 0 40000000000\n", /wider than 32 bits/)
    refused("#{header}I 1 166 0 200000 0 0 0\n", /wider than 16 bits/)
    refused("#{header}D 18446744073709551616 0000000000000000\n", /wider than 64 bits/)
    refused("#{header}Q 1\n", /bad trace line/)
  end

  def test_row_lists_name_known_rows_once
    Dir.mktmpdir do |dir|
      path = File.join(dir, "rows")
      File.write(path, "# comment\n\nA\nB\n")
      assert_equal %w[A B], FS.read_rows(path, known: ALL)
      ["A\nE\n", "A\nA\n", "#{'A' * 200}\n", "A\n" * 40_000].each do |text|
        File.write(path, text)
        assert_raises(FS::FormatError) { FS.read_rows(path, known: ALL) }
      end
    end
  end

  def test_required_rows_must_be_allowed
    assert_raises(FS::FormatError) { select(NESTED, required: %w[B], allowed: %w[A]) }
  end

  def test_the_command_reads_the_profile_and_prints_a_windows_file
    Dir.mktmpdir do |dir|
      rows = File.join(dir, "rows")
      File.write(rows, "QIMOVE MOVE\n")
      move = 0o42401
      text = trace([[move, 100], [move, 200], [move, 200], [move, 100]])
      tool = File.expand_path("../../tools/fixture-select", __dir__)
      profile = File.expand_path("../../profiles/100", __dir__)
      out, err, status = Open3.capture3(tool, "--allowed", rows, "--required", rows, profile, stdin_data: text)
      assert status.success?, err
      assert_equal "2 3 body-2\n", out
      assert_match(/QIMOVE MOVE: held by 1 kept windows/, err)
      out, err, status = Open3.capture3(tool, "--allowed", rows, "--required", rows, "--pc", "0-0", profile,
                                        stdin_data: text)
      assert status.success?, err
      assert_equal "1 4 call-1\n", out
    end
  end
end
