# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"
require_relative "declarations"
require_relative "checker"
require_relative "compile"

module Strata
  # A row a rules source states (R19, R21): the relation, the values in
  # column order and the location of its statement (R51).
  Stated = Data.define(:relation, :values, :at)

  # A program: declarations, stated rows, rules and constraints, parsed,
  # resolved, typed and stratified (docs/design.md section 7.1).
  # relations maps each name to its Relation in declaration order; facts
  # lists the stated rows in statement order (R22); rules and constraints
  # hold one Checked each; nodes lists the nodes of R44, each a Node with
  # its compiled chains, every node after the nodes it depends on; checks
  # holds one compiled Check for each constraint, in statement order;
  # sources names the rules sources in order. Every chain is compiled
  # when the program is built and shared by every database and check of
  # the program (design section 6.2). The nodes and checks are derived
  # from the rules and constraints, so a program is built only by build
  # and never copied with members changed.
  Program = Data.define(:relations, :facts, :rules, :constraints, :nodes, :checks, :sources) do
    # The relation of a name, with its row class (docs/design.md section
    # 5.2); raises ProgramError when no relation has that name.
    def [](name) = relations.fetch(name) { raise ProgramError, "no relation #{name.inspect} is declared" }

    def with(**) = raise(Error, "a program is built from its sources, never copied with members changed")

    # The database of this program and its facts sources (R2, R23).
    def database(files: [], text: []) = Database.build(self, files:, text:)

    # Whether a rule derives rows of the relation of this name (R24).
    def derived?(name) = rules.any? { _1.statement.head.relation == name }

    # The relations a facts source may not state (R23): those the rules
    # sources state or a rule derives.
    def fixed_relations = [*facts.map(&:relation), *rules.map { _1.statement.head.relation }].to_h { [_1, true] }

    # The program of a list of statements, in the order the sources give
    # them.
    def self.build(statements, sources:)
      relations = Declarations.resolve(statements.grep(Syntax::Declaration)).freeze
      facts = Facts.new(relations).call(Facts.of(statements))
      rules = statements.grep(Syntax::Rule).map { Checker.rule(_1, relations) }
      constraints = statements.grep(Syntax::Forbid).map { Checker.constraint(_1, relations) }
      labels(constraints.map(&:statement), relations)
      graph = Graph.new(relations, rules)
      by_head = rules.each_with_index.group_by { |checked, _| checked.statement.head.relation }
      nodes = graph.nodes.map do |names|
        deriving = names.flat_map { by_head.fetch(_1, []) }.sort_by(&:last)
        Compile.node(names, reads: graph.reads(names), deriving:, relations:)
      end
      checks = constraints.map { Compile.constraint(_1, relations:) }
      new(relations:, facts:, rules: rules.freeze, constraints: constraints.freeze, nodes: nodes.freeze,
          checks: checks.freeze, sources: sources.freeze)
    end

    # R47: a label names one constraint and no relation.
    def self.labels(forbids, relations)
      forbids.each_with_object({}) do |forbid, seen|
        if seen.key?(forbid.label) || relations.key?(forbid.label)
          raise ProgramError.new("label #{forbid.label} is already a constraint or a relation", at: forbid.at)
        end

        seen[forbid.label] = true
      end
    end
    private_class_method :labels
  end

  # The rows that facts and blocks state, checked against the
  # declarations (R19, R21).
  class Facts
    # A fact or a block as Facts checks it: the relation, the column and
    # value of each argument in written order, and where its atom starts.
    # inner holds a block's inner facts, each without the head's first
    # column; a fact has none, as a block with no inner facts.
    Stating = Data.define(:relation, :pairs, :at, :inner)

    # The Statings of the facts and blocks among statements, in order.
    def self.of(statements)
      statements.filter_map do |statement|
        case statement
        in Syntax::Fact[atom:] then stating(atom, [])
        in Syntax::Block[head:, facts:] then stating(head, facts.map { stating(_1, []) })
        else nil
        end
      end
    end

    def self.stating(atom, inner) =
      Stating.new(relation: atom.relation, pairs: atom.args.map { [_1.column, _1.value.value] }, at: atom.at, inner:)
    private_class_method :stating

    def initialize(relations)
      @relations = relations
    end

    # The rows of the Statings: each one's own, then its inner facts'.
    def call(statings)
      statings.flat_map do |stating|
        head_row = row(stating, stating.pairs)
        [head_row, *stating.inner.map { inner_row(_1, head_row.values.first) }]
      end.freeze
    end

    private

    # An inner fact takes the head's first-column value as its first column.
    def inner_row(stating, first_value)
      first = relation(stating).columns.first.name
      error(stating, "an inner fact of #{stating.relation} takes #{first} from its block") if stating.pairs.any? { _1.first == first }
      row(stating, [[first, first_value], *stating.pairs])
    end

    def row(stating, pairs)
      relation = relation(stating)
      values = pairs.to_h
      unknown = pairs.find { !relation.find_column(_1.first) }&.first
      error(stating, "relation #{stating.relation} has no column #{unknown}") if unknown
      error(stating, "a fact of #{stating.relation} gives a column twice") if values.size < pairs.size
      missing = relation.column_names.find { !values.key?(_1) }
      error(stating, "a fact of #{stating.relation} lacks column #{missing}") if missing
      Stated.new(relation: stating.relation, values: relation.column_names.map { values.fetch(_1) }.freeze, at: stating.at)
    end

    def relation(stating) = @relations.fetch(stating.relation) { error(stating, "relation #{stating.relation} is not declared") }

    def error(stating, text) = raise ProgramError.new(text, at: stating.at)
  end

  # The dependency graph of R44 and the stratification check of R45. A
  # relation depends on the relations typing its columns and on every
  # relation in the body of a rule that derives it.
  class Graph
    def initialize(relations, rules)
      @relations = relations
      @rules = rules
      @edges = relations.to_h { |name, relation| [name, relation.columns.filter_map { _1.type.relation if _1.type.is_a?(Domain) }] }
      rules.each { @edges[_1.statement.head.relation].concat(Syntax.relations(_1.statement.body)) }
    end

    # The nodes, each after the nodes it depends on; raises when a rule
    # negates or folds over its own node.
    def nodes
      components = strongly_connected
      node_of = components.each_with_index.with_object({}) { |(names, index), map| names.each { map[_1] = index } }
      @rules.each { stratified(_1.statement, node_of) }
      components
    end

    # The relations outside a node that its relations depend on, each
    # once: its edges to other nodes.
    def reads(names) = (names.flat_map { @edges.fetch(_1) }.uniq - names).freeze

    private

    def atom_relation(literal)
      case literal
      in Syntax::Atom[relation:] then relation
      in Syntax::Negation[atom:] then atom.relation
      else nil
      end
    end

    # R45: no negated atom, and nothing inside aggregate braces, names a
    # relation of the head's own node.
    def stratified(rule, node_of)
      node = node_of.fetch(rule.head.relation)
      guarded = rule.body.flat_map do |literal|
        case literal
        in Syntax::Negation[atom:] then [atom.relation]
        in Syntax::Aggregate[body:] then body.filter_map { atom_relation(_1) }
        else []
        end
      end
      looped = guarded.find { node_of.fetch(_1) == node }
      return unless looped

      raise ProgramError.new("#{rule.head.relation} depends on #{looped} through not or an aggregate", at: rule.at)
    end

    # Tarjan's algorithm with an explicit stack, so a long chain of
    # relations cannot exhaust the Ruby stack. A component is emitted after
    # every component it reaches, which is the evaluation order.
    def strongly_connected
      index = {}
      low = {}
      stack = []
      on_stack = {}
      components = []
      @edges.each_key do |root|
        next if index.key?(root)

        work = [[root, 0]]
        until work.empty?
          vertex, next_edge = work.last
          if next_edge.zero?
            index[vertex] = low[vertex] = index.size
            stack << vertex
            on_stack[vertex] = true
          end
          successors = @edges.fetch(vertex)
          if next_edge < successors.size
            work[-1] = [vertex, next_edge + 1]
            successor = successors[next_edge]
            if !index.key?(successor) then work << [successor, 0]
            elsif on_stack[successor] then low[vertex] = [low[vertex], index[successor]].min
            end
          else
            work.pop
            low[work.last.first] = [low[work.last.first], low[vertex]].min unless work.empty?
            next unless low[vertex] == index[vertex]

            component = []
            component << stack.pop.tap { on_stack.delete(_1) } until component.last == vertex
            components << component.reverse.freeze
          end
        end
      end
      components.freeze
    end
  end
end
