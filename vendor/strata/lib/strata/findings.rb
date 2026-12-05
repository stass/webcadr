# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"
require_relative "declarations"

module Strata
  # The runaway guards of R60, given to Database#check: how many rows the
  # rules may derive and how many steps the check may take. Each is a
  # positive Integer; anything else raises ValueError.
  Limits = Data.define(:rows, :steps) do
    def initialize(rows: 2_097_152, steps: 100_000_000)
      [rows, steps].each do |limit|
        next if limit.is_a?(Integer) && limit.positive?

        shown = limit.is_a?(Integer) ? limit : "a #{limit.class}"
        raise ValueError.new("a limit is a positive Integer, not #{shown}", value: limit)
      end

      super
    end
  end

  # The order of R11 as sort keys. Values of different base types meet
  # only in a misfit row; there an integer sorts before a symbol and a
  # symbol before a string, so a key pairs each value with its type's rank.
  module Order
    RANKS = { Integer => 0, Symbol => 1, String => 2 }.freeze

    module_function

    def value_key(value) = [RANKS.fetch(value.class), value]
    def row_key(values) = values.map { value_key(_1) }
    def sort_rows(rows) = rows.sort_by { row_key(_1) }
  end

  # A finding (LANGUAGE.md R47 to R53): a frozen Data with the members of
  # its kind and a location; to_s writes it as one printable line, built
  # only when asked. A row prints its integers in the bases of its
  # relation's columns (R61), which its class gives; a violation's
  # bindings and a key print in the bases the check passes as bases, a
  # Hash from name to base shared by every finding of one constraint or
  # relation.
  module Finding
    def initialize(bases: {}, **members)
      @bases = bases
      super(**members)
    end

    def to_s = Strata.printable("#{location}: #{message}")

    # The base an integer of a column prints in: that of the interval its
    # domain chain ends in, else decimal (R61).
    def self.base(column) = column.root.is_a?(Interval) ? column.root.base : :dec

    # A row as a fact, "register(id: :reg_tv_mode, address: 0o764104)",
    # its integers in their columns' bases.
    def self.row_text(row)
      relation = row.class.relation
      columns = relation.columns.zip(row.to_h.values).map do |column, value|
        "#{column.name}: #{Syntax.literal(value, Finding.base(column))}"
      end
      "#{relation.name}(#{columns.join(', ')})"
    end

    private

    def pairs_text(hash) = hash.map { |name, value| "#{name}: #{Syntax.literal(value, @bases.fetch(name, :dec))}" }.join(", ")
    def key_text = key.empty? ? "the relation" : pairs_text(key)
    def row_text(row) = Finding.row_text(row)
  end

  Violation = Data.define(:label, :bindings, :rows, :location) do
    include Finding
    def message = "constraint #{label} holds#{": #{pairs_text(bindings)}" unless bindings.empty?}"
  end
  Misfit = Data.define(:row, :column, :location) do
    include Finding
    def message = "#{row_text(row)}: #{column} does not fit its type"
  end
  Dangling = Data.define(:row, :column, :location) do
    include Finding
    def message = "#{row_text(row)}: #{column} is not in its domain"
  end
  Duplicate = Data.define(:relation, :key, :rows, :location) do
    include Finding
    def message = "#{relation} holds #{rows.size} rows for #{key_text}"
  end
  Missing = Data.define(:relation, :key, :location) do
    include Finding
    def message = "#{relation} holds no row for #{key_text}"
  end
  Restated = Data.define(:row, :first, :location) do
    include Finding
    def message = "#{row_text(row)} is stated again, first at #{first}"
  end
  Failure = Data.define(:operation, :operands, :location) do
    include Finding
    def message = "#{operation} fails on #{operands.map { Syntax.literal(_1) }.join(', ')}"
  end

  # The kinds in the order R52 sorts findings of one location by.
  FINDING_KINDS = [Violation, Misfit, Dangling, Duplicate, Missing, Restated, Failure].freeze

  # What db.check returns (R49, R50): every finding in the order of R52,
  # the names of the relations and constraints skipped, by R11, and the
  # check's Stats.
  Report = Data.define(:findings, :skipped, :stats) do
    def to_s = findings.map { "#{_1}\n" }.join
  end

  # What a check counted (docs/design.md section 5.5): the rows the
  # database states, each once; a Stats::Node for each node and a
  # Stats::Constraint for each constraint, in the order the check
  # evaluates them, with the rows and steps each counted toward the
  # limits of R60; and the totals of those, which are their sums.
  Stats = Data.define(:stated, :nodes, :constraints) do
    def rows = nodes.sum(&:rows)
    def steps = [*nodes, *constraints].sum(&:steps)
  end

  # One node's or constraint's counts, and its status: :evaluated;
  # :skipped (R50), counting nothing; or :reused, giving again what an
  # earlier check of a database it was edited from counted.
  Stats::Node = Data.define(:relations, :rows, :steps, :status)
  Stats::Constraint = Data.define(:label, :steps, :status)

  # check! on a database with findings (R54): carries them; its message is
  # one line (R53) giving their number and the first.
  class Rejected < Error
    attr_reader :findings

    def initialize(findings)
      @findings = findings
      super("#{findings.size} findings, the first #{findings.first}")
    end
  end
end
