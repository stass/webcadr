# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"
require_relative "value"

module Strata
  # A rule, constraint or query body that passed the checks of R24 to
  # R30, R38, R41 and R42. A variable is keyed by its name, or, when it is
  # local to the aggregate at index i of the body, by [i, name] (R42).
  # types maps each variable to its base type; binders maps each variable
  # an assignment binds (R29) to that literal; order lists those
  # variables so each binder reads only variables bound before it.
  Checked = Data.define(:statement, :types, :binders, :order)

  # Checks one body and, for a rule, its head. Every failure raises a
  # ProgramError at the statement.
  class Checker
    FUNCTIONS = %i[band bor bxor shl shr min max length cat substr index lower upper string hex oct].freeze

    def self.rule(rule, relations) =
      new(relations:, statement: rule, head: rule.head, refuse_single_use: true).call

    def self.constraint(forbid, relations) =
      new(relations:, statement: forbid, head: nil, refuse_single_use: false).call

    # A query (R58): checked like a constraint body, its keywords binding
    # variables outside braces; keywords maps each name to its value's
    # base type.
    def self.query(query, relations, keywords:) =
      new(relations:, statement: query, head: nil, refuse_single_use: false, keywords:).call

    def initialize(relations:, statement:, head:, refuse_single_use:, keywords: {})
      @relations = relations
      @statement = statement
      @head = head
      @body = statement.body
      @refuse_single_use = refuse_single_use
      @keywords = keywords
      @aggregates = @body.grep(Syntax::Aggregate)
      @outer = outer_names.to_h { [_1, true] }
    end

    def call
      atoms.each { |atom, _| resolve(atom) }
      keywords_named
      complete_head if @head
      shared_results_are_outer
      once_used if @refuse_single_use
      binders = binders_of
      order = assignment_order(binders)
      locals_bound
      types = types_of(binders, order)
      Checked.new(statement: @statement, types: types.freeze, binders: binders.freeze, order: order.freeze)
    end

    private

    def error(text) = raise ProgramError.new(text, at: @statement.at)

    # Names: every atom of the body with the scope it stands in (nil
    # outside braces, the aggregate's index inside), resolved against the
    # declarations (R12, R25).

    def atoms
      outer = @body.filter_map { atom_of(_1) }.map { [_1, nil] }
      inner = @aggregates.each_with_index.flat_map do |aggregate, index|
        aggregate.body.filter_map { atom_of(_1) }.map { [_1, index] }
      end
      outer + inner
    end

    def atom_of(literal) = literal.is_a?(Syntax::Negation) ? literal.atom : (literal if literal.is_a?(Syntax::Atom))

    def relation(atom) = @relations.fetch(atom.relation) { error("relation #{atom.relation} is not declared") }

    def resolve(atom)
      relation = relation(atom)
      columns = atom.args.map(&:column)
      unknown = columns.find { !relation.find_column(_1) }
      error("relation #{atom.relation} has no column #{unknown}") if unknown
      repeated = columns.tally.find { _2 > 1 }&.first
      error("column #{repeated} of #{atom.relation} is given twice") if repeated
    end

    def complete_head
      resolve(@head)
      missing = relation(@head).column_names - @head.args.map(&:column)
      error("the head of #{@head.relation} lacks column #{missing.first}") unless missing.empty?
    end

    # R58: a keyword names a variable of the query, outside braces or in.
    # The names are the body's own: outer_names counts the keywords too.
    def keywords_named
      names = [*Syntax.outer_variables(@body), *@aggregates.flat_map { inner_names(_1) }].to_h { [_1, true] }
      unknowns = @keywords.keys.reject { names.key?(_1) }
      return if unknowns.empty?

      unknown = unknowns.first
      shown = unknown.is_a?(Symbol) ? "keyword #{unknown}" : "a keyword named by a #{unknown.class}"
      error("#{shown} names no variable of the query")
    end

    # Scopes (R27, R42, R58): the names that occur outside every
    # aggregate's braces, a query's keywords counting as occurrences
    # outside as a rule's head does; any other name is local to the
    # aggregate it occurs in.

    def outer_names
      literals = @body.reject { _1.is_a?(Syntax::Aggregate) }
      [*(@head && variables(@head)), *@keywords.keys, *literals.flat_map { variables(_1) },
       *@aggregates.map { _1.result.name }].uniq
    end

    def key(name, scope) = scope.nil? || @outer.key?(name) ? name : [scope, name].freeze

    def inner_names(aggregate) = [*aggregate.body.flat_map { variables(_1) }, *aggregate.of&.name]

    def shared_results_are_outer
      @aggregates.each do |aggregate|
        of = aggregate.of&.name
        error("#{of} of #{aggregate.kind}(#{of}) occurs outside the braces") if of && @outer.key?(of)
      end
    end

    def variables(node) = Syntax.variables(node)

    # R27: in a rule, every variable occurs at least twice in its scope.
    def once_used
      outer = [*(@head && variables(@head)),
               *@body.flat_map { _1.is_a?(Syntax::Aggregate) ? [_1.result.name] : variables(_1) }]
      inner = @aggregates.each_with_index.flat_map { |aggregate, index| inner_names(aggregate).map { key(_1, index) } }
      single = (outer + inner).tally.find { _2 == 1 }&.first
      error("variable #{Array(single).last} occurs once") if single
    end

    # Binding (R28, R29): which literal binds each variable no positive
    # atom outside braces or keyword binds.

    def binders_of
      bound = [*@body.grep(Syntax::Atom).flat_map { variables(_1) }, *@keywords.keys]
      candidates = @body.group_by { candidate_name(_1) }
      (@outer.keys - bound).to_h { [_1, binder(_1, candidates.fetch(_1, []))] }
    end

    def candidate_name(literal)
      case literal
      in Syntax::Comparison[op: :"=", left: Syntax::Var[name:]] then name
      in Syntax::Aggregate[result: Syntax::Var[name:]] then name
      else nil
      end
    end

    def binder(name, candidates)
      return candidates.first if candidates.size == 1

      aggregates = candidates.grep(Syntax::Aggregate)
      return aggregates.first if aggregates.size == 1

      error(candidates.empty? ? "variable #{name} is not bound" : "variable #{name} has several assignments")
    end

    # What a binder reads: the right side of `v = e`, or the variables an
    # aggregate shares with the rest of the body.
    def reads(literal)
      case literal
      in Syntax::Comparison[right:] then variables(right)
      in Syntax::Aggregate then inner_names(literal).select { @outer.key?(_1) }
      end
    end

    # The bound variables in an order where each binder reads only
    # variables bound before it; a cycle raises (R29, R42). Depth is at
    # most the number of binders, which R59 bounds.
    def assignment_order(binders)
      state = {}
      order = []
      visit = lambda do |name|
        return if state[name] == :done
        error("variable #{name} is assigned in a cycle") if state[name] == :active

        state[name] = :active
        reads(binders.fetch(name)).each { visit.call(_1) if binders.key?(_1) }
        state[name] = :done
        order << name
      end
      binders.each_key { visit.call(_1) }
      order
    end

    # R28, R42: a variable local to an aggregate, its x included, is bound
    # by a positive atom inside the same braces.
    def locals_bound
      @aggregates.each do |aggregate|
        bound = aggregate.body.grep(Syntax::Atom).flat_map { variables(_1) }
        unbound = (inner_names(aggregate) - @outer.keys - bound).first
        error("variable #{unbound} is not bound inside the braces") if unbound
      end
    end

    # Types (R30, R38, R43).

    def types_of(binders, order)
      types = {}
      assign = lambda do |key, base|
        known = types[key]
        error("variable #{Array(key).last} is both #{known} and #{base}") if known && known != base
        types[key] = base
      end
      atoms.each { |atom, scope| type_atom(atom, scope, assign) }
      @keywords.each do |name, base|
        known = types[name]
        error("keyword #{name} is #{base}, variable #{name} is #{known}") if known && known != base
        types[name] = base
      end
      order.each { assign.call(_1, binder_type(binders.fetch(_1), types)) }
      check_literals(binders, types)
      check_head(types) if @head
      types
    end

    def type_atom(atom, scope, assign)
      relation = relation(atom)
      atom.args.each do |arg|
        base = relation.find_column(arg.column).base
        case arg.value
        in Syntax::Var[name:] then assign.call(key(name, scope), base)
        in Syntax::Const[value:]
          error("#{arg} is not #{base} in #{atom.relation}") unless Value.base(value) == base
        end
      end
    end

    def binder_type(literal, types)
      case literal
      in Syntax::Comparison[right:] then infer(right, nil, types)
      in Syntax::Aggregate then aggregate_type(literal, types)
      end
    end

    def aggregate_type(aggregate, types)
      return :integer if aggregate.kind == :count

      index = @aggregates.index { _1.equal?(aggregate) }
      of = types.fetch([index, aggregate.of.name])
      error("sum(#{aggregate.of}) needs an integer") if aggregate.kind == :sum && of != :integer
      aggregate.kind == :sum ? :integer : of
    end

    # Every comparison that binds nothing, outside braces and in, compares
    # one base type; an aggregate that binds nothing tests its own type.
    def check_literals(binders, types)
      bound = binders.values
      @body.each do |literal|
        next if bound.any? { _1.equal?(literal) }

        case literal
        in Syntax::Comparison then compare(literal, nil, types)
        in Syntax::Aggregate
          type = aggregate_type(literal, types)
          error("#{literal.result} is #{types[literal.result.name]}, its #{literal.kind} is #{type}") unless types[literal.result.name] == type
        else nil
        end
      end
      @aggregates.each_with_index do |aggregate, index|
        aggregate.body.grep(Syntax::Comparison).each { compare(_1, index, types) }
      end
    end

    def compare(comparison, scope, types)
      left = infer(comparison.left, scope, types)
      right = infer(comparison.right, scope, types)
      error("#{comparison} compares #{left} with #{right}") unless left == right
    end

    def check_head(types)
      relation = relation(@head)
      @head.args.each do |arg|
        base = relation.find_column(arg.column).base
        type = infer(arg.value, nil, types)
        error("#{arg} of #{@head.relation} is #{type}, not #{base}") unless type == base
      end
    end

    def infer(expression, scope, types)
      case expression
      in Syntax::Const[value:] then Value.base(value)
      in Syntax::Var[name:] then types.fetch(key(name, scope))
      in Syntax::Paren[expression: inner] then infer(inner, scope, types)
      in Syntax::Neg[operand:] then integers(expression, [operand], scope, types)
      in Syntax::Binary[left:, right:] then integers(expression, [left, right], scope, types)
      in Syntax::Call[args:] then call_type(expression, args.map { infer(_1, scope, types) })
      end
    end

    def integers(expression, operands, scope, types)
      return :integer if operands.all? { infer(_1, scope, types) == :integer }

      error("#{expression} takes integers")
    end

    # The function catalogue (R38).
    def call_type(call, args)
      error("there is no function #{call.function}") unless FUNCTIONS.include?(call.function)
      case [call.function, args]
      in [:band | :bor | :bxor | :shl | :shr, [:integer, :integer]] then :integer
      in [:min | :max, [type, ^type]] then type
      in [:length, [:string]] then :integer
      in [:cat, [:string, *rest]] if rest.all?(:string) then :string
      in [:substr, [:string, :integer, :integer]] then :string
      in [:index, [:string, :string]] then :integer
      in [:lower | :upper, [:string]] then :string
      in [:string, [_]] then :string
      in [:hex | :oct, [:integer, :integer]] then :string
      else error("#{call.function} cannot take (#{args.join(', ')})")
      end
    end
  end
end
