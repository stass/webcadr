# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"

module Strata
  # The runaway guards of one check or query (R60): a count of the rows
  # rules derive and one of the candidate rows atoms examine (steps), each
  # held to its limit in Limits. They detect a mistaken rule, such as a cross
  # product or a recursion that keeps growing, and are not accounting:
  # crossing either limit raises LimitError at the rule or constraint
  # being run, which ends the check. A query on a model counts its steps
  # in a Budget of its own, under the limits of the check that made the
  # model, and crossing it raises LimitError at the query (R60).
  class Budget
    def initialize(limits)
      @limits = limits
      @rows = 0
      @steps = 0
    end

    # A candidate row an atom of statement's body examines.
    def step(statement)
      @steps += 1
      crossed(statement, "#{@limits.steps} steps") if @steps > @limits.steps
    end

    # A new row statement, a rule, derives.
    def row(statement)
      @rows += 1
      crossed(statement, "#{@limits.rows} derived rows") if @rows > @limits.rows
    end

    # The rows and steps counted so far.
    def spent = [@rows, @steps]

    # Counts the rows and steps an earlier evaluation of a node or
    # constraint counted (docs/design.md section 6.2) and returns true,
    # when they stay within the limits. When they do not, counting them
    # one by one would cross a limit: it counts nothing and returns false,
    # and the caller evaluates again so the limit is crossed where a
    # fresh check crosses it.
    def reuse(rows:, steps:)
      return false if @rows + rows > @limits.rows || @steps + steps > @limits.steps

      @rows += rows
      @steps += steps
      true
    end

    private

    def crossed(statement, limit)
      name, at = case statement
                 in Syntax::Rule[head:] then ["a rule of #{head.relation}", head.at]
                 in Syntax::Forbid[label:, at:] then ["constraint #{label}", at]
                 in Syntax::Query[at:] then ["the query", at]
                 end
      raise LimitError.new("#{name} runs past the check's limit of #{limit}", at:)
    end
  end

  # One relation's rows during a check: an append-only list, so a row's
  # position (its id) never changes and what a round added is a range of
  # ids (relic specs/design-storage.md, "the append-only invariant"); a
  # Hash from row to id for membership; and an index per looked-up column
  # set, built at its first lookup, from the key (those columns' values) to
  # the ascending ids of the rows holding it. A row is a frozen Array of
  # values in column order.
  #
  # delta_start splits the rows into the views of relic
  # specs/design-eval.md ("the semi-naive fixed point"): old is
  # [0, delta_start), delta is [delta_start, size) and all is [0, size).
  # The evaluator inserts only between rounds, so size is fixed while a
  # round runs.
  class Table
    NONE = [].freeze

    attr_reader :relation, :rows
    attr_accessor :delta_start

    def initialize(relation)
      @relation = relation
      @rows = []
      @ids = {}
      @indexes = {}
      @delta_start = 0
    end

    def size = @rows.size
    def include?(values) = @ids.key?(values)
    def id(values) = @ids[values]

    # Adds a row; false when it is already held.
    def add(values)
      return false if @ids.key?(values)

      id = @rows.size
      @ids[values] = id
      @rows << values
      @indexes.each { |positions, index| file(index, positions, values, id) }
      true
    end

    # The ascending ids of the rows whose columns at positions (ascending)
    # hold key.
    def lookup(positions, key) = (@indexes[positions] ||= index(positions)).fetch(key, NONE)

    # Each row whose id is in lo...hi, among ids (ascending) or all rows.
    def each_in(lo, hi, ids = nil, &)
      if ids.nil? then (lo...hi).each { yield @rows[_1] }
      else
        start = lo.zero? ? 0 : ids.bsearch_index { _1 >= lo } || ids.size
        ids[start..].each { |id| id < hi ? yield(@rows[id]) : break }
      end
    end

    private

    def index(positions)
      @rows.each_with_index.with_object({}) { |(values, id), index| file(index, positions, values, id) }
    end

    def file(index, positions, values, id)
      (index[values.values_at(*positions)] ||= []) << id
    end
  end
end
