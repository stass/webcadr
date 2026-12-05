# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"
require_relative "findings"
require_relative "value"

module Strata
  # Reading rows (docs/design.md section 5.3), shared by a model and a
  # database. Each gives, in ordered(relation, pattern), the relation's
  # rows as arrays of values in R11's order, built once and kept, the
  # pattern there only for a refusal to carry; and, in indexes, the Memo
  # Reading keeps its indexes in.
  #
  # A pattern maps column names to values; a row matches when each of
  # those columns equals its value. Each value must be a Strata value of
  # its column's base type; its interval or domain is not checked, so on
  # a model a value outside them matches no row, and on a database it
  # matches only a stated misfit row (R20). An empty pattern reads the ordered
  # rows; any other reads the group of rows holding its values in an
  # index of the ordered rows by the pattern's columns, built on the
  # first read by those columns and kept. Grouping keeps the order, so
  # every read gives its rows in R11's order.
  module Reading
    # The rows of a relation that match the pattern, as row Data, in R11's
    # order.
    def rows(name, **pattern)
      relation, matched = matching(name, pattern)
      matched.map { row(relation, _1) }.each
    end

    # The one row of a relation that matches the pattern; raises RowError
    # when no row or several do.
    def fetch(name, **pattern)
      relation, matched = matching(name, pattern)
      raise row_error(relation, pattern, matched.size) unless matched.size == 1

      row(relation, matched.first)
    end

    # The one row of a relation that matches the pattern, or nil when none
    # does; raises RowError when several do.
    def find(name, **pattern)
      relation, matched = matching(name, pattern)
      raise row_error(relation, pattern, matched.size) if matched.size > 1

      matched.first&.then { row(relation, _1) }
    end

    private

    NONE = [].freeze
    private_constant :NONE

    # The relation of a name and the value arrays of its rows that match
    # the pattern: the ordered rows, or the group holding the pattern's
    # values in the index by its columns. Before any row is read, an unknown relation or column
    # raises ProgramError, a pattern value that is no Strata value
    # ValueError, and one of another base type than its column's
    # ProgramError.
    def matching(name, pattern)
      relation = program[name]
      wanted = pattern.to_h { |column, value| [column_index(relation, column), typed(relation, column, value)] }
      rows = ordered(relation, pattern)
      return [relation, rows] if wanted.empty?

      positions = wanted.keys.sort
      index = indexes.fetch([relation.name, positions]) { rows.group_by { _1.values_at(*positions) }.each_value(&:freeze).freeze }
      [relation, index.fetch(wanted.values_at(*positions), NONE)]
    end

    def column_index(relation, column) =
      relation.column_names.index(column) ||
      raise(ProgramError, "#{relation.name} has no column #{column.inspect}")

    # A pattern's value as a row keeps it (R56), when it is a Strata value
    # of its column's base type.
    def typed(relation, column, value)
      kept = Value.copy(value)
      base = relation.find_column(column).base
      given = Value.base(kept)
      raise ProgramError, "column #{column} of #{relation.name} is #{base}, not #{given}" unless given == base

      kept
    end

    def row(relation, values) = relation.row.new(**relation.column_names.zip(values).to_h)

    # "register holds 2 rows for device: :iob", the integers in their
    # columns' bases (R61).
    def row_error(relation, pattern, count)
      held = count.zero? ? "no row" : "#{count} rows"
      given = pattern.map do |column, value|
        "#{column}: #{Syntax.literal(value, Finding.base(relation.find_column(column)))}"
      end
      text = "#{relation.name} holds #{held}"
      text = "#{text} for #{given.join(', ')}" unless given.empty?
      RowError.new(text, relation: relation.name, pattern:)
    end
  end
end
