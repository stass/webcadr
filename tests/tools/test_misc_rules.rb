# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/misc"
require_relative "strata_findings"

# The checks Strata makes of the misc table: each constraint of
# strata/rules/misc.dl has an edit of the table that draws it
# (docs/profile-datalog.md section 7). An edit is made in memory to the
# database the facts files give, and the test names the complete list of
# findings the edited database has (StrataFindings says what that list
# cannot show). The shared metadata constraints have theirs in
# test_device_rules.rb and test_layout_rules.rb.
class TestMiscRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Misc.program(PROFILE)
  TABLE = LM::Misc.database(PROFILE, program: PROGRAM)

  def entry(name) = TABLE.rows(:misc_entry).find { _1.name == name }

  def changed(name, **values) = entry(name).then { TABLE.replace(_1, _1.with(**values)) }

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_its_entries_in_file_order_with_their_conflicts
    model = LM::Misc.load(PROFILE)
    assert_equal 439, model.entries.size
    assert_equal ["CAR", 162, nil, "sys/cold/defmic.lisp", 28],
                 model.entries.first.then { [_1.name, _1.number, _1.rest_arguments, *_1.citation.values_at("file", "line")] }
    assert_equal [["ARRAY-LENGTH", ["ARRAY-TOTAL-SIZE"]], ["ARRAY-TOTAL-SIZE", ["ARRAY-LENGTH"]]],
                 model.entries.select { _1.number == 361 }.map { [_1.name, _1.conflicts_with] }
    assert model.entries.find { _1.name == "LIST" }.then { _1.rest_arguments == 1 && !_1.unverified? }
  end

  # ---- Aliases and conflicts ----

  # FIXP no longer agrees with INTEGERP on the arguments, so the two
  # conflict, unmarked, and their number has two argument counts (found
  # from each side).
  def test_an_alias_with_other_arguments_is_rejected =
    assert_finds %i[conflict_unmarked conflict_unmarked number_arguments number_arguments],
                 changed("FIXP", arguments: 2)

  def rest(name) = TABLE.rows(:misc_rest).find { _1.entry == entry(name).id }

  def test_an_alias_with_other_rest_arguments_is_rejected =
    assert_finds %i[conflict_unmarked conflict_unmarked number_rest number_rest],
                 rest("CATCH").then { TABLE.replace(_1, _1.with(count: 2)) }

  # CATCH without &REST and *CATCH with it are no aliases either.
  def test_an_alias_without_rest_arguments_is_rejected =
    assert_finds %i[conflict_unmarked conflict_unmarked number_rest number_rest], TABLE.without(rest("CATCH"))

  # Aliases agree on their flags too.
  def test_an_alias_with_another_flag_conflicts =
    assert_finds %i[conflict_unmarked conflict_unmarked], changed("NULL", qintcmp: :false)

  # CDR, named as CAR's instruction elsewhere, shares a symbol with it.
  def test_entries_sharing_a_symbol_conflict =
    assert_finds %i[conflict_unmarked conflict_unmarked], changed("CDR", name: "M-CAR")

  # ARRAY-LENGTH, left unverified, then names no conflict.
  def test_a_conflict_without_its_mark_is_rejected
    mark = TABLE.rows(:conflicts_with).find { _1.fact == entry("ARRAY-LENGTH").id }
    assert_finds %i[conflict_unmarked status_unfounded], TABLE.without(mark)
  end

  # Marked against CDR, CAR is in no conflict and is not unverified.
  def test_a_conflict_mark_without_a_conflict_is_rejected
    mark = TABLE.rows(:conflicts_with).first.with(fact: entry("CAR").id, other: entry("CDR").id)
    assert_finds %i[conflicted conflict_unfounded], TABLE.with(mark)
  end

  def test_a_status_without_a_conflict_is_rejected
    status = TABLE.rows(:status).first.with(fact: entry("CAR").id)
    confirm = TABLE.rows(:confirm).first.with(fact: entry("CAR").id)
    assert_finds [:status_unfounded], TABLE.with(status, confirm)
  end
end
