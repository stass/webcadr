# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"
require_relative "findings"
require_relative "store"
require_relative "plan"

module Strata
  # One check of a database (LANGUAGE.md R49 to R52): the stated rows are
  # stored, then the nodes run in the program's order, each to its fixed
  # point and then checked against its declarations, then the
  # constraints. call returns the report, with what the check counted
  # (Stats), the tables and the check's Record. An evaluator is used
  # once; it raises only LimitError (R60).
  # The chains it runs are the program's, compiled when the program was
  # built; the check's tables and budget reach a chain through its run's
  # Plan::Context, and its leaf through the run as well.
  #
  # earlier, when given, is the Record of an earlier check of the same
  # program under the same limits and the relations whose stated rows
  # changed since (docs/design.md section 6.2). A node or constraint none
  # of whose relations, or relations it reads, changed or was evaluated
  # again in this check gives what it gave then: its rows, its findings
  # and whether it is unclean, its counts charged to the budget. When
  # those counts do not fit what is left of the budget it is evaluated
  # again, so a limit is crossed where a fresh check crosses it. Reuse
  # is exact because evaluating a node reads only the tables of its own
  # relations and of the relations it reads, and the budget, and changes
  # only what an Outcome and the Record keep: its findings, whether it is
  # unclean, its relations' rows and its counts. What else a check keeps
  # (row origins, domains, pending rows, an aggregate's folds) belongs to
  # one node, or one constraint, alone.
  #
  # store is the table class, a seam for tests that replace it.
  class Evaluator
    # What evaluating one node or constraint gave: its findings, each
    # with its sort key; whether it is unclean (R50); and the rows and
    # steps it counted toward the budget (R60).
    Outcome = Data.define(:findings, :unclean, :rows, :steps)

    # How one node or constraint ran in this check: its Outcome, nil for
    # one skipped, and its status in Stats (:evaluated, :reused or
    # :skipped).
    Ran = Data.define(:outcome, :status)
    SKIPPED = Ran.new(outcome: nil, status: :skipped)

    # What a check keeps for a later one to reuse: the Outcome of each
    # node and of each constraint, by index, nil for one skipped; and the
    # rows of every relation, frozen, in the order the check added them.
    Record = Data.define(:nodes, :checks, :rows)

    # A Record and the relations whose stated rows changed since its
    # check, a Hash from name to true. It inspects as its changed names
    # only: the Record holds rows an edit may have removed.
    Earlier = Data.define(:record, :changed) do
      def inspect = "#<#{self.class.name} changed=#{changed.keys.inspect}>"
    end

    def initialize(program, stated, limits:, earlier: nil, store: Table)
      @program = program
      @budget = Budget.new(limits)
      @tables = program.relations.transform_values { store.new(_1) }
      @context = Plan::Context.of(@tables, @budget)
      @stated = stated
      @earlier = earlier
      @changed = earlier ? earlier.changed.dup : {}
      @findings = []
      @unclean = {}
      @skipped = []
      @stated_at = {}
      @origin = Hash.new { |origins, name| origins[name] = {} }
      @pending = Hash.new { |pending, table| pending[table] = {} }
      @domains = {}
    end

    def call
      @stated.each { state(_1) }
      nodes = @program.nodes.each_with_index.map { node(_1, _2) }
      checks = @program.checks.each_with_index.map { constraint(_1, _2) }
      findings = @findings.sort_by(&:first).map(&:last).freeze
      record = Record.new(nodes: nodes.map(&:outcome).freeze, checks: checks.map(&:outcome).freeze,
                          rows: @tables.transform_values { _1.rows.freeze }.freeze)
      [Report.new(findings:, skipped: @skipped.sort.freeze, stats: stats(nodes, checks)), @tables, record]
    end

    private

    # What the check counted (design section 5.5), from the Ran of each
    # node and constraint: the rows stored as stated, and each one's
    # counts, 0 for one skipped, with its status.
    def stats(nodes, checks)
      Stats.new(
        stated: @stated_at.size,
        nodes: @program.nodes.zip(nodes).map do |node, ran|
          Stats::Node.new(relations: node.relations, rows: ran.outcome&.rows || 0, steps: ran.outcome&.steps || 0,
                          status: ran.status)
        end.freeze,
        constraints: @program.checks.zip(checks).map do |check, ran|
          Stats::Constraint.new(label: check.checked.statement.label, steps: ran.outcome&.steps || 0, status: ran.status)
        end.freeze
      )
    end

    # R22: a row stated again is a Restated finding and makes its relation
    # unclean (R50); it is stored once.
    def state(row)
      values = row.values.map { _1.is_a?(String) ? -_1 : _1 }.freeze
      key = [row.relation, values]
      first = @stated_at[key]
      if first
        report(Restated, at: row.at, row: row_data(row.relation, values), first:)
        @unclean[row.relation] = true
      else
        @stated_at[key] = row.at
        @tables.fetch(row.relation).add(values)
      end
    end

    # R49, R50: the Ran of a node. One reading an unclean or skipped
    # relation is skipped; any other gives its earlier Outcome again
    # (reused) when that stands, else it is evaluated. Every relation of
    # a node not given its earlier Outcome counts as changed for what
    # reads it.
    def node(node, index)
      if node.reads.any? { @unclean.key?(_1) }
        changed(node.relations)
        @skipped.concat(node.relations)
        node.relations.each { @unclean[_1] = true }
        return SKIPPED
      end
      earlier = earlier_outcome(@earlier&.record&.nodes, index, [*node.relations, *node.reads])
      reused = reuse(earlier, node.relations)
      outcome = reused || evaluate(node)
      node.relations.each { @unclean[_1] = true } if outcome.unclean
      Ran.new(outcome:, status: reused ? :reused : :evaluated)
    end

    def changed(names) = names.each { @changed[_1] = true }

    # The Outcome at index of an earlier check's outcomes, when none of the
    # relations names changed since; nil otherwise.
    def earlier_outcome(outcomes, index, names)
      return nil if outcomes.nil? || names.any? { @changed.key?(_1) }

      outcomes[index]
    end

    # Gives an earlier Outcome, if any, again: charges its counts to the
    # budget, adds its findings and the earlier check's rows of the
    # relations names, and returns it. Returns nil, doing nothing, when
    # there is none or its counts do not fit the budget (Budget#reuse).
    def reuse(outcome, names)
      return nil unless outcome && @budget.reuse(rows: outcome.rows, steps: outcome.steps)

      names.each do |name|
        table = @tables.fetch(name)
        @earlier.record.rows.fetch(name).each { table.add(_1) }
      end
      @findings.concat(outcome.findings)
      outcome
    end

    # Runs a node's rules to their fixed point and checks its relations;
    # one that fails reports only its Failure and keeps none of the rows
    # its last round derived. Its relations count as changed for what
    # reads them.
    def evaluate(node)
      changed(node.relations)
      measured(node.relations) do
        failure = catch(Plan::FAIL) do
          fixpoint(node)
          nil
        end
        if failure
          node.relations.each { @unclean[_1] = true }
          failed(failure)
        else
          node.relations.each { check(@program[_1]) }
        end
      end
    end

    # Runs the block and gives its Outcome: the findings it reported,
    # whether a relation of names is unclean, and what it counted.
    def measured(names = [])
      rows, steps = @budget.spent
      first = @findings.size
      yield
      rows_after, steps_after = @budget.spent
      Outcome.new(findings: @findings[first..].freeze, unclean: names.any? { @unclean.key?(_1) },
                  rows: rows_after - rows, steps: steps_after - steps)
    end

    # A Failure (R40): what a leaf threw, the Failed and its statement.
    def failed(failure)
      @pending.clear
      report(Failure, at: location_of(failure.statement), operation: failure.failed.operation,
                      operands: failure.failed.operands)
    end

    def location_of(statement) = statement.is_a?(Syntax::Rule) ? statement.head.at : statement.at

    # The semi-naive fixed point of relic specs/design-eval.md: round 0
    # runs the node's exits; then the first delta of each relation of the
    # node is the whole of it, and each round runs the variants (Node). A
    # variant whose delta or one of whose old views is empty derives
    # nothing and is not run. What a round derives is inserted after it,
    # so every view of a round is fixed while it runs.
    def fixpoint(node)
      node.exits.each { runner(_1).() }
      members = node.relations.map { @tables.fetch(_1) }
      flush
      members.each { _1.delta_start = 0 }
      variants = variants(node)
      loop do
        due = variants.select(&:due?)
        break if due.empty?

        due.each { _1.run.() }
        members.each { _1.delta_start = _1.size }
        flush
      end
    end

    # A variant in this check: a lambda running its chain, its rule's
    # index, the table it reads the delta of and the tables it reads the
    # old rows of.
    Running = Data.define(:run, :rule, :reads_delta, :reads_old) do
      def due? = reads_delta.delta_start < reads_delta.size && reads_old.all? { _1.delta_start.positive? }
    end

    def variants(node) =
      node.variants.map do |variant|
        Running.new(run: runner(variant.compiled), rule: variant.compiled.index,
                    reads_delta: @tables.fetch(variant.delta), reads_old: variant.olds.map { @tables.fetch(_1) })
      end

    # A lambda running a compiled rule (or variant) in this check,
    # gathering what it derives; it is run in every round. A failing
    # binding throws Plan::FAIL with a Plan::Thrown.
    def runner(compiled)
      plan, chain, head, index = compiled.deconstruct
      table = @tables.fetch(@program.rules.fetch(index).statement.head.relation)
      leaf = lambda do |b, failed|
        plan.fail(failed) if failed
        values = head.map { _1.(b) }
        failure = values.find { _1.is_a?(Failed) }
        plan.fail(failure) if failure
        derived(table, values.freeze, index)
      end
      -> { plan.run(chain, context: @context, leaf:) }
    end

    # A derived row: the first rule in statement order deriving it locates
    # it (R51); a new one counts toward the rows limit (R60), charged to
    # the rule at index, and is kept until the round ends.
    def derived(table, values, index)
      origin = @origin[table.relation.name]
      known = origin[values]
      origin[values] = index if known.nil? || index < known
      return if table.include?(values) || @pending[table].key?(values)

      @budget.row(@program.rules.fetch(index).statement)
      @pending[table][values] = true
    end

    def flush
      @pending.each { |table, rows| rows.each_key { table.add(_1) } }
      @pending.clear
    end

    # R20 and R16 to R18 for one relation of a node that did not fail.
    def check(relation)
      table = @tables.fetch(relation.name)
      table.rows.each { fit(relation, _1) }
      bases = relation.columns.to_h { [_1.name, Finding.base(_1)] }.freeze
      relation.clauses.each_with_index { |clause, position| clause(relation, table, clause, position, bases) }
    end

    # A row's findings share its row Data and sort key.
    def fit(relation, values)
      row = nil
      key = nil
      relation.columns.each_with_index do |column, position|
        value = values[position]
        kind = if misfit?(column, value) then Misfit
               elsif column.type.is_a?(Domain) && !domain(column.type.relation).key?(value) then Dangling
               end
        next unless kind

        report(kind, at: row_location(relation.name, values), order: [key ||= Order.row_key(values), position],
                     row: row ||= row_data(relation.name, values), column: column.name)
        @unclean[relation.name] = true
      end
    end

    def misfit?(column, value)
      return true unless value.is_a?(Plan::CLASSES.fetch(column.base))

      column.type.is_a?(Interval) && !(column.type.low..column.type.high).cover?(value)
    end

    def domain(name) = @domains[name] ||= @tables.fetch(name).rows.to_h { [_1.first, true] }

    def row_location(name, values) =
      @stated_at[[name, values]] || location_of(@program.rules.fetch(@origin[name].fetch(values)).statement)

    def clause(relation, table, clause, position, bases)
      columns = clause.key.map { |name| relation.columns.index { _1.name == name } }
      duplicates(relation, table, clause, position, columns, bases) if %i[lone one].include?(clause.word)
      missing(relation, table, clause, position, bases) if %i[some one].include?(clause.word)
    end

    def duplicates(relation, table, clause, position, columns, bases)
      table.rows.group_by { _1.values_at(*columns) }.each do |key, rows|
        next if rows.size < 2

        report(Duplicate, at: relation.at, order: [position, Order.row_key(key)], bases:, relation: relation.name,
                          key: clause.key.zip(key).to_h, rows: Order.sort_rows(rows).map { row_data(relation.name, _1) })
        @unclean[relation.name] = true
      end
    end

    def missing(relation, table, clause, position, bases)
      if clause.key.empty?
        return unless table.size.zero?

        values = [[]]
      else
        column = relation.columns.index { _1.name == clause.key.first }
        held = table.rows.to_h { [_1[column], true] }
        values = domain(relation.columns[column].type.relation).keys.reject { held.key?(_1) }.map { [_1] }
      end
      values.each do |key|
        report(Missing, at: relation.at, order: [position, Order.row_key(key)], bases:, relation: relation.name,
                        key: clause.key.zip(key).to_h)
        @unclean[relation.name] = true
      end
    end

    # R47, R48, R50: the Ran of a constraint. One reading an unclean or
    # skipped relation is skipped; any other gives its earlier Outcome
    # again (reused) when that stands, else it is evaluated.
    def constraint(check, index)
      if check.reads.any? { @unclean.key?(_1) }
        @skipped << check.checked.statement.label
        return SKIPPED
      end
      reused = reuse(earlier_outcome(@earlier&.record&.checks, index, check.reads), [])
      reused ? Ran.new(outcome: reused, status: :reused) : Ran.new(outcome: measured { violations(check) }, status: :evaluated)
    end

    # One Violation for each distinct combination of the constraint's
    # variables, with the least combination of rows giving it.
    def violations(check)
      forbid = check.checked.statement
      plan, chain, = check.compiled.deconstruct
      names = Syntax.outer_variables(forbid.body)
      slots = names.map { plan.slot(_1) }
      row_slots = plan.row_slots
      found = {}
      leaf = lambda do |b, failed|
        plan.fail(failed) if failed
        values = slots.map { b[_1] }
        rows = row_slots.map { b[_1] }
        known = found[values]
        found[values] = rows if known.nil? || (rows_key(rows) <=> rows_key(known)).negative?
      end
      failure = catch(Plan::FAIL) do
        plan.run(chain, context: @context, leaf:)
        nil
      end
      return failed(failure) if failure

      bases = names.to_h { [_1, binding_base(forbid, _1)] }.freeze
      found.each { |values, rows| violation(forbid, names, values, rows, bases) }
    end

    def rows_key(rows) = rows.map { Order.row_key(_1) }

    def violation(forbid, names, values, rows, bases)
      atoms = forbid.body.grep(Syntax::Atom)
      report(Violation, at: forbid.at, order: Order.row_key(values), bases:, label: forbid.label,
                        bindings: names.zip(values).to_h, rows: atoms.zip(rows).map { |atom, row| row_data(atom.relation, row) })
    end

    # R61: a binding prints in the base of the first column its variable
    # fills in the constraint's text, else in decimal.
    def binding_base(forbid, name)
      atoms = forbid.body.flat_map do |literal|
        case literal
        in Syntax::Atom then [literal]
        in Syntax::Negation[atom:] then [atom]
        in Syntax::Aggregate then literal.body.filter_map { _1.is_a?(Syntax::Negation) ? _1.atom : (_1 if _1.is_a?(Syntax::Atom)) }
        else []
        end
      end
      variable = Syntax::Var.new(name:)
      column = atoms.lazy.filter_map do |atom|
        arg = atom.args.find { _1.value == variable }
        @program[atom.relation].find_column(arg.column) if arg
      end.first
      column ? Finding.base(column) : :dec
    end

    # Findings, sorted by R52: location (source, line, column), kind, then
    # the kind's own order. Its lists and hashes are frozen, as the
    # finding is.
    def report(kind, at:, order: [], **members)
      frozen = members.transform_values { _1.is_a?(Array) || _1.is_a?(Hash) ? _1.freeze : _1 }
      @findings << [[at.source, at.line, at.column, FINDING_KINDS.index(kind), order], kind.new(location: at, **frozen)]
    end

    def row_data(name, values)
      relation = @program[name]
      relation.row.new(**relation.column_names.zip(values).to_h)
    end
  end
end
