# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"
require_relative "declarations"
require_relative "checker"

module Strata
  # A row a rules source states (R19, R21): the relation, the values in
  # column order and the location of its statement (R51).
  Stated = Data.define(:relation, :values, :at)

  # A program: declarations, stated rows, rules and constraints, parsed,
  # resolved, typed and stratified (docs/ruby-datalog.md section 7.1).
  # relations maps each name to its Relation in declaration order; facts
  # lists the stated rows in statement order (R22); rules and constraints
  # hold one Checked each; nodes lists the nodes of R44, each a list of
  # relation names, every node after the nodes it depends on.
  Program = Data.define(:relations, :facts, :rules, :constraints, :nodes) do
    def [](name) = relations.fetch(name)

    # The program of a list of statements, in the order the sources give
    # them.
    def self.build(statements)
      relations = Declarations.resolve(statements.grep(Syntax::Declaration)).freeze
      facts = Facts.new(relations).call(statements)
      rules = statements.grep(Syntax::Rule).map { Checker.rule(_1, relations) }
      constraints = statements.grep(Syntax::Forbid).map { Checker.constraint(_1, relations) }
      labels(constraints.map(&:statement), relations)
      nodes = Graph.new(relations, rules).nodes
      new(relations:, facts:, rules: rules.freeze, constraints: constraints.freeze, nodes:)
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

  # The rows the facts and blocks of a list of statements state, checked
  # against the declarations (R19, R21).
  class Facts
    def initialize(relations)
      @relations = relations
    end

    def call(statements)
      statements.flat_map do |statement|
        case statement
        in Syntax::Fact[atom:] then [row(atom, given: atom.args)]
        in Syntax::Block[head:, facts:] then block(head, facts)
        else []
        end
      end.freeze
    end

    private

    def block(head, inner)
      head_row = row(head, given: head.args)
      first_value = head_row.values.first
      [head_row, *inner.map { inner_row(_1, first_value) }]
    end

    # An inner fact takes the head's first-column value as its first column.
    def inner_row(atom, first_value)
      first = relation(atom).columns.first.name
      error(atom, "an inner fact of #{atom.relation} takes #{first} from its block") if atom.args.any? { _1.column == first }
      row(atom, given: [Syntax::Arg.new(column: first, value: Syntax::Const.new(value: first_value, base: nil)), *atom.args])
    end

    def row(atom, given:)
      relation = relation(atom)
      values = given.to_h { [_1.column, _1.value.value] }
      unknown = given.find { !relation.find_column(_1.column) }&.column
      error(atom, "relation #{atom.relation} has no column #{unknown}") if unknown
      error(atom, "a fact of #{atom.relation} gives a column twice") if values.size < given.size
      missing = relation.column_names.find { !values.key?(_1) }
      error(atom, "a fact of #{atom.relation} lacks column #{missing}") if missing
      Stated.new(relation: atom.relation, values: relation.column_names.map { values.fetch(_1) }.freeze, at: atom.at)
    end

    def relation(atom) = @relations.fetch(atom.relation) { error(atom, "relation #{atom.relation} is not declared") }

    def error(atom, text) = raise ProgramError.new(text, at: atom.at)
  end

  # The dependency graph of R44 and the stratification check of R45. A
  # relation depends on the relations typing its columns and on every
  # relation in the body of a rule that derives it.
  class Graph
    def initialize(relations, rules)
      @relations = relations
      @rules = rules
      @edges = relations.to_h { |name, relation| [name, relation.columns.filter_map { _1.type.relation if _1.type.is_a?(Domain) }] }
      rules.each { @edges[_1.statement.head.relation].concat(body_relations(_1.statement.body)) }
    end

    # The nodes, each after the nodes it depends on; raises when a rule
    # negates or folds over its own node.
    def nodes
      components = strongly_connected
      node_of = components.each_with_index.with_object({}) { |(names, index), map| names.each { map[_1] = index } }
      @rules.each { stratified(_1.statement, node_of) }
      components
    end

    private

    def body_relations(body) =
      body.flat_map { _1.is_a?(Syntax::Aggregate) ? body_relations(_1.body) : [atom_relation(_1)].compact }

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
