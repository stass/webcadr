# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_findings"

# The declaration sweeps a Strata rules test includes: for every relation
# the table's facts state, every interval column, every column typed by a
# relation, and every lone, one or some clause has an edit of the checked
# table that draws exactly that check's finding (docs/profile-datalog.md
# section 7). The including test defines the constants TABLE, the table's
# database, and PROGRAM, its program, and the method base_row(relation),
# which returns a database without findings that holds a row of relation,
# and that row: TABLE and a stated row, or, for a relation TABLE leaves
# empty, TABLE with the row added (the one-clause sweep removes TABLE's
# own rows). A test whose suite covers some of the program's relations
# elsewhere narrows stated_relations. The module gives the including test
# assert_each and fresh(relation, **values).
module StrataDeclarations
  include StrataFindings

  # Each edit below starts from a base without findings, so the finding it
  # draws is its own and no constraint's finding hides behind it (R50).
  def test_every_base_row_draws_no_finding
    assert_each(stated_relations.map { |relation| [[], base_row(relation).first, "#{relation.name} base"] })
  end

  # A value just past either end of an interval column is a misfit.
  def test_every_interval_column_refuses_a_value_outside_it
    assert_each(stated_relations.flat_map do |relation|
      database, row = base_row(relation)
      relation.columns.select { _1.type.is_a?(Strata::Interval) }.flat_map do |column|
        [column.type.low - 1, column.type.high + 1].map do |value|
          [[[:misfit, relation.name, column.name]], database.replace(row, row.with(column.name => value)),
           "#{relation.name}.#{column.name} = #{value}"]
        end
      end
    end)
  end

  # A value of no entry in a column typed by a relation dangles; where the
  # column is one per itself and the row was the value's only one, the
  # value has none left.
  def test_every_domain_column_refuses_a_value_of_no_entry
    assert_each(stated_relations.flat_map do |relation|
      database, row = base_row(relation)
      relation.columns.select { _1.type.is_a?(Strata::Domain) }.map do |column|
        old = row.public_send(column.name)
        alone = database.rows(relation.name).one? { _1.public_send(column.name) == old }
        missing = relation.clauses.select { _1.word == :one && _1.key == [column.name] && alone }
                          .map { [:missing, relation.name, { column.name => old }] }
        value = { symbol: :nowhere, string: "NOWHERE" }.fetch(column.base)
        [[*missing, [:dangling, relation.name, column.name]], database.replace(row, row.with(column.name => value)),
         "#{relation.name}.#{column.name}"]
      end
    end)
  end

  # A second row that agrees with a stated one on a lone or one key, and
  # differs elsewhere, duplicates that key and every other key some row
  # shares with it.
  def test_every_lone_key_refuses_a_second_row
    assert_each(stated_relations.flat_map do |relation|
      database, row = base_row(relation)
      keys = relation.clauses.select { %i[lone one].include?(_1.word) }.map(&:key)
      keys.map do |key|
        second = second_row(database, relation, row, key)
        expected = keys.select { |other| database.rows(relation.name).any? { _1.to_h.slice(*other) == second.to_h.slice(*other) } }
                       .map { [:duplicate, relation.name, second.to_h.slice(*_1)] }
        [expected, database.with(second), "#{relation.name} per #{key.join(", ")}"]
      end
    end)
  end

  # Without its rows a relation declared one or some has none, and one
  # declared so per a column none for the value its rows held.
  def test_every_one_clause_refuses_a_missing_row
    assert_each(stated_relations.flat_map do |relation|
      relation.clauses.select { %i[one some].include?(_1.word) }.map do |clause|
        key = table.rows(relation.name).first.to_h.slice(*clause.key)
        gone = table.rows(relation.name).select { _1.to_h.slice(*clause.key) == key }
        [[[:missing, relation.name, key]], table.without(*gone), "#{relation.name} #{clause.word} #{key}"]
      end
    end)
  end

  private

  # Asserts each [expected, database, what] case, reporting every case
  # whose findings differ.
  def assert_each(cases)
    refute_empty cases
    wrong = cases.filter_map do |expected, database, what|
      found = database.check.findings.map { summary(_1) }
      "#{what}: expected #{expected.inspect}, found #{found.inspect}" unless found == expected
    end
    assert_empty wrong, wrong.join("\n")
  end

  def table = self.class::TABLE
  def program = self.class::PROGRAM

  # The relations the facts files state: every relation of the program
  # that no rule derives and no rules file states.
  def stated_relations = program.relations.values.reject { program.fixed_relations.key?(_1.name) }

  # A row agreeing with row on key and differing in every other column: a
  # string or symbol made new; the highest interval value and the first
  # domain value no row of the relation holds there, or, where every one
  # is held, the first other than row's.
  def second_row(database, relation, row, key)
    rows = database.rows(relation.name)
    relation.columns.reject { key.include?(_1.name) }.each_with_object(row.to_h) do |column, values|
      old = values[column.name]
      held = rows.map { _1.public_send(column.name) }
      choose = ->(candidates) { candidates.find { !held.include?(_1) } || candidates.find { _1 != old } || old }
      values[column.name] = case column.type
                            in Strata::Interval[low:, high:] then choose.(high.downto(low))
                            in Strata::Domain[relation: domain] then choose.(table.check!.rows(domain).map { _1.deconstruct.first })
                            in :string then "#{old} again"
                            in :symbol then :"#{old}_again"
                            end
    end.then { fresh(relation.name, **_1) }
  end

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = program[relation].row.new(**values)
end
