# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "syntax"
require_relative "plan"

module Strata
  # A compiled rule or constraint: its plan, the chain the plan compiled
  # for one set of views and, for a rule, the head's column values in
  # column order and the rule's index in statement order (R51). The plan
  # is frozen once compiled, so nothing a check does can be kept in it.
  Compiled = Data.define(:plan, :chain, :head, :index)

  # One node of R44, compiled when its program is built (docs/design.md
  # sections 6.1, 6.2): the names of its relations; the indexes of the
  # rules deriving them; reads, the relations outside the node it reads,
  # its edges in the dependency graph; and its chains for the semi-naive
  # fixed point of relic specs/design-eval.md. exits holds one chain for
  # each rule reading no relation of the node in a positive atom outside
  # braces; variants holds k for each rule with k such atoms.
  Node = Data.define(:relations, :rules, :reads, :exits, :variants)

  # One semi-naive variant: its chain, the relation whose delta it reads
  # and the relations whose old rows it reads.
  Variant = Data.define(:compiled, :delta, :olds)

  # One constraint, compiled when its program is built: its Checked, its
  # chain and the relations its body reads.
  Check = Data.define(:checked, :compiled, :reads)

  # Compiling a program's rules and constraints, once, when it is built:
  # every check of every database of the program runs these chains.
  module Compile
    module_function

    # The Node of the relations names. reads lists the relations outside
    # it that it reads; deriving lists, in statement order, each rule
    # deriving one of names as a pair of its Checked and its index;
    # relations are the program's.
    def node(names, reads:, deriving:, relations:)
      own = names.to_h { [_1, true] }
      exits, recursive = deriving.partition { |checked, _| members(checked, own).empty? }
      Node.new(relations: names, rules: deriving.map(&:last).freeze, reads:,
               exits: exits.map { |checked, index| rule(checked, index:, relations:) }.freeze,
               variants: recursive.flat_map { |checked, index| variants(checked, index, own, relations) }.freeze)
    end

    # A rule's chain for the views given (Plan#chain).
    def rule(checked, index:, relations:, views: {})
      plan = Plan.new(checked, relations:)
      head = checked.statement.head
      values = relations.fetch(head.relation).column_names.map do |column|
        Expressions.compile(head.args.find { _1.column == column }.value, plan.slot_reader)
      end
      Compiled.new(plan:, chain: plan.chain(views:), head: values.freeze, index:).tap { plan.freeze }
    end

    def constraint(checked, relations:)
      plan = Plan.new(checked, relations:)
      compiled = Compiled.new(plan:, chain: plan.chain, head: nil, index: nil).tap { plan.freeze }
      Check.new(checked:, compiled:, reads: Syntax.relations(checked.statement.body).uniq.freeze)
    end

    # The positions, among the positive atoms outside braces, of those
    # over the node's own relations.
    def members(checked, own) =
      checked.statement.body.grep(Syntax::Atom).each_with_index.select { |atom, _| own.key?(atom.relation) }.map(&:last)

    # A rule whose atoms over the node are m1 to mk, in text order, has k
    # variants: variant i reads mi's delta, the old rows of m1 to mi-1 and
    # all rows of the rest, so each derivation is made exactly once.
    def variants(checked, index, own, relations)
      atoms = checked.statement.body.grep(Syntax::Atom)
      members = members(checked, own)
      members.each_with_index.map do |delta, position|
        olds = members.take(position)
        views = { delta => :delta, **olds.to_h { [_1, :old] } }
        Variant.new(compiled: rule(checked, index:, relations:, views:), delta: atoms[delta].relation,
                    olds: olds.map { atoms[_1].relation }.freeze)
      end
    end
    private_class_method :members, :variants
  end
end
