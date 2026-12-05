# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "lexer"
require_relative "syntax"

module Strata
  # The recursive-descent parser of LANGUAGE.md sections 1 to 10, from a
  # Source to a list of Syntax statements. A ParseError is raised at the
  # first token that does not fit. A LimitError (an over-long string, a
  # body of too many literals, an expression too deep) is only recorded,
  # and the parse goes on to the end of the source, since a ParseError
  # anywhere wins over it (R46). Parser.parse is the one way in: it
  # parses every source it is given and only then raises the first
  # LimitError, so no caller sees a tree from a parse that met one.
  #
  # The role decides what a source may hold (R2): :rules every statement,
  # :facts only facts and blocks, in which `relation` and `forbid` are
  # ordinary names; :query one body and nothing after it (R58), which
  # parses to one Syntax::Query; :constant one constant as a fact writes
  # it (R6 to R8) and nothing after it, which parses to one Syntax::Const:
  # how the strata command reads a query binding (docs/design.md section
  # 10.1).
  #
  # No input can exhaust the Ruby stack: the parser recurses only into
  # nested expressions, and an operand nested past the depth limit is
  # recognised by skim_operand, a loop with an explicit stack, without
  # building a tree.
  class Parser
    MAX_DEPTH = 32
    MAX_LITERALS = 256
    # Each column is an argument of Data.define, which a few hundred
    # thousand overflow on Ruby 3.2 (LANGUAGE.md decision 25).
    MAX_COLUMNS = 256
    RESERVED = %i[if not mod].freeze
    COMPARISONS = %w[= != < <= > >=].freeze
    CONSTANTS = %i[integer symbol string].freeze

    # What parsing one source gives: its statements, and the first
    # LimitError it recorded, or nil.
    Parsed = Data.define(:statements, :limit_error)
    private_constant :Parsed

    # Stands for an operand too deep to build; only a parse that also
    # records a LimitError holds one, so no tree handed out does.
    Elided = Data.define(:at)
    private_constant :Elided

    # The statements of the sources, in order, all in one role.
    def self.parse(sources, role:) = parse_each(sources, role:).flatten(1)

    # The statements of each source, a list for each, in order.
    def self.parse_each(sources, role:)
      parsed = sources.map { new(_1, role:).parse }
      parsed.filter_map(&:limit_error).first&.then { raise _1 }
      parsed.map(&:statements)
    end

    private_class_method :new

    def initialize(source, role:)
      @lexer = Lexer.new(source)
      @role = role
      @limit_error = nil
    end

    def parse
      statements = []
      case @role
      in :query then statements << query
      in :constant then statements << whole_constant
      in :rules | :facts then statements << statement until peek.kind == :end
      else raise ValueError.new("a role is :rules, :facts, :query or :constant, not #{@role.inspect}", value: @role)
      end
      Parsed.new(statements: statements.freeze, limit_error: @limit_error || @lexer.limit_error)
    end

    private

    # Tokens

    def peek(offset = 0) = @lexer.peek(offset)
    def take = @lexer.take

    def fail_at(token, expected) =
      raise ParseError.new("expected #{expected}, found #{describe(token)}", at: token.at)

    def describe(token)
      case token.kind
      when :end then "the end of the source"
      when :punct then "'#{token.value}'"
      when :column then "column #{token.value}:"
      when :name then token.value.to_s
      when :string then "a string"
      else Syntax.literal(token.value, token.base)
      end
    end

    def expect(text) = peek.punct?(text) ? take : fail_at(peek, "'#{text}'")
    def accept(text) = peek.punct?(text) && take

    def name
      token = peek
      fail_at(token, "a name") unless token.kind == :name && !RESERVED.include?(token.value)
      take.value
    end

    def column_token
      token = peek
      fail_at(token, "a column") unless token.kind == :column && !RESERVED.include?(token.value)
      take
    end
    def keyword(word) = peek.name?(word) ? take : fail_at(peek, "'#{word}'")

    def limit(at, text) = @limit_error ||= LimitError.new(text, at:)

    # Items separated by commas, at least one.
    def comma_list
      items = [yield]
      items << yield while accept(",")
      items
    end

    # Statements (R9)

    def statement
      if @role == :rules && peek.name?(:relation) && peek(1).kind == :name then declaration
      elsif @role == :rules && peek.name?(:forbid) && peek(1).kind == :name then forbid
      else atom_statement
      end
    end

    def declaration
      at = take.at
      relation = name
      expect("(")
      columns = peek.punct?(")") ? [] : comma_list { column_declaration }
      limit(columns[MAX_COLUMNS].at, "a declaration holds more than #{MAX_COLUMNS} columns") if columns.size > MAX_COLUMNS
      expect(")")
      clauses = peek.punct?(".") ? [] : comma_list { clause }
      expect(".")
      Syntax::Declaration.new(name: relation, columns:, clauses:, at:)
    end

    def column_declaration
      token = column_token
      Syntax::ColumnDeclaration.new(name: token.value, type: column_type, at: token.at)
    end

    def column_type
      at = peek.at
      return Syntax::TypeName.new(name: name, at:) if peek.kind == :name

      low = integer_constant
      expect("..")
      Syntax::Interval.new(low:, high: integer_constant, at:)
    end

    def clause
      token = peek
      fail_at(token, "lone, some or one") unless token.name?(:lone, :some, :one)
      take
      key = peek.name?(:per) ? take.then { clause_key } : nil
      Syntax::Clause.new(word: token.value, key:, at: token.at)
    end

    def clause_key
      return [name] unless accept("(")

      comma_list { name }.tap { expect(")") }
    end

    def query
      at = peek.at
      body = body_literals
      fail_at(peek, "',' or the end of the query") unless peek.kind == :end
      Syntax::Query.new(body:, at:)
    end

    def whole_constant = constant.tap { fail_at(peek, "the end of the value") unless peek.kind == :end }

    def forbid
      at = take.at
      label = name
      keyword(:if)
      body = body_literals
      expect(".")
      Syntax::Forbid.new(label:, body:, at:)
    end

    # A fact, a block or a rule: an atom whose arguments are expressions,
    # told apart by the token after it (R9). A fact's and a block's
    # arguments must then be constants (R19). FactReader reads facts
    # sources by this grammar too, and must read what this does.
    def atom_statement
      head = head_atom
      token = peek
      if accept(".") then Syntax::Fact.new(atom: fact_atom(head), at: head.at)
      elsif accept("{") then block(fact_atom(head))
      elsif @role == :rules && token.name?(:if) then take.then { rule(head) }
      else fail_at(token, @role == :rules ? "'.', '{' or 'if'" : "'.' or '{'")
      end
    end

    def head_atom
      at = peek.at
      relation = name
      expect("(")
      args = peek.punct?(")") ? [] : comma_list { head_arg }
      expect(")")
      Syntax::Atom.new(relation:, args: args.freeze, at:)
    end

    def head_arg
      token = column_token
      value = shorthand? ? Syntax::Var.new(name: token.value, at: token.at) : expression
      Syntax::Arg.new(column: token.value, value:, at: token.at)
    end

    # `column:` alone, short for `column: column` (R25).
    def shorthand? = peek.punct?(",") || peek.punct?(")")

    def fact_atom(atom)
      return atom if atom.args.all? { _1.value.is_a?(Syntax::Const) }

      atom.with(args: atom.args.map { _1.with(value: fact_value(_1.value)) }.freeze)
    end

    # A fact's value: a constant, or a `-` touching an integer literal (R6).
    def fact_value(value)
      case value
      in Syntax::Const then value
      in Syntax::Neg[operand: Syntax::Const[value: Integer => number, at: number_at]] if touching?(value.at, number_at)
        Syntax::Const.new(value: -number, base: value.operand.base, at: value.at)
      else raise ParseError.new("a fact holds constants only", at: value.at)
      end
    end

    def touching?(minus, literal) = literal.line == minus.line && literal.column == minus.column + 1

    def block(head)
      facts = []
      until accept("}")
        inner = head_atom
        expect(".")
        facts << fact_atom(inner)
      end
      Syntax::Block.new(head:, facts:, at: head.at)
    end

    def rule(head)
      body = body_literals
      expect(".")
      Syntax::Rule.new(head:, body:, at: head.at)
    end

    # Bodies and literals (R24, R25, R31, R32, R41)

    def body_literals(inside: false)
      literals = comma_list { literal(inside:) }
      limit(literals[MAX_LITERALS].at, "a body holds more than #{MAX_LITERALS} literals") if literals.size > MAX_LITERALS
      literals
    end

    def literal(inside:)
      token = peek
      if token.name?(:not) then take.then { Syntax::Negation.new(atom: body_atom, at: token.at) }
      elsif atom_ahead? then body_atom
      elsif !inside && aggregate_ahead? then aggregate
      else comparison
      end
    end

    # A name and `(` begin an atom when a column or `)` follows (R25).
    def atom_ahead? =
      peek.kind == :name && peek(1).punct?("(") && (peek(2).kind == :column || peek(2).punct?(")"))

    # `v = count {` or `v = sum(x) {`, `min` and `max` alike (R41).
    def aggregate_ahead?
      return false unless peek.kind == :name && peek(1).punct?("=")

      word = peek(2)
      (word.name?(:count) && peek(3).punct?("{")) ||
        (word.name?(:sum, :min, :max) && peek(3).punct?("(") && peek(4).kind == :name &&
          peek(5).punct?(")") && peek(6).punct?("{"))
    end

    def body_atom
      at = peek.at
      relation = name
      expect("(")
      args = peek.punct?(")") ? [] : comma_list { body_arg }
      expect(")")
      Syntax::Atom.new(relation:, args:, at:)
    end

    def body_arg
      token = column_token
      value = shorthand? ? Syntax::Var.new(name: token.value, at: token.at) : term
      Syntax::Arg.new(column: token.value, value:, at: token.at)
    end

    def term
      at = peek.at
      peek.kind == :name ? Syntax::Var.new(name: name, at:) : constant
    end

    def integer_constant
      token = peek
      constant.tap { fail_at(token, "an integer") unless _1.value.is_a?(Integer) }
    end

    # A constant where the grammar asks for one (R6 to R8): a `-` there
    # must touch the integer literal it negates.
    def constant
      token = peek
      if token.punct?("-")
        take
        number = peek
        fail_at(number, "an integer literal right after '-'") unless number.kind == :integer && touching?(token.at, number.at)
        take
        Syntax::Const.new(value: -number.value, base: number.base, at: token.at)
      elsif CONSTANTS.include?(token.kind)
        take
        Syntax::Const.new(value: token.value, base: token.base, at: token.at)
      else fail_at(token, "a constant")
      end
    end

    def aggregate
      at = peek.at
      result = Syntax::Var.new(name: name, at:)
      expect("=")
      kind = take.value
      of = kind == :count ? nil : aggregated
      expect("{")
      body = body_literals(inside: true)
      expect("}")
      Syntax::Aggregate.new(result:, kind:, of:, body:, at:)
    end

    def aggregated
      expect("(")
      at = peek.at
      Syntax::Var.new(name: name, at:).tap { expect(")") }
    end

    def comparison
      left = expression
      operator = peek
      fail_at(operator, "a comparison operator") unless operator.punct?(*COMPARISONS)
      take
      right = expression
      fail_at(peek, "',' or the end of the body (one comparison operator per literal)") if peek.punct?(*COMPARISONS)
      Syntax::Comparison.new(op: operator.value.to_sym, left:, right:, at: left.at)
    end

    # Expressions (R33). Each function returns the tree and its depth;
    # nest counts the enclosing unary minuses, parentheses and calls.

    def expression
      return lone_constant if CONSTANTS.include?(peek.kind) && !operator?(peek(1))

      tree, depth = additive(1)
      limit(tree.at, "expression is deeper than #{MAX_DEPTH}") if depth > MAX_DEPTH
      tree
    end

    # A constant with no operator after it, the whole expression: what
    # additive would give, without descending through every level.
    def lone_constant
      token = take
      Syntax::Const.new(value: token.value, base: token.base, at: token.at)
    end

    def additive(nest) = left_associative(nest, method(:multiplicative)) { additive?(_1) }
    def multiplicative(nest) = left_associative(nest, method(:unary)) { multiplicative?(_1) }

    # The binary operators of R33.
    def additive?(token) = token.punct?("+", "-")
    def multiplicative?(token) = token.punct?("*", "/") || token.name?(:mod)
    def operator?(token) = additive?(token) || multiplicative?(token)

    # Operands joined by the operators the block accepts, grouped to the left.
    def left_associative(nest, operand)
      left, depth = operand.call(nest)
      while yield(peek)
        op = take.value.to_sym
        right, right_depth = operand.call(nest)
        left = Syntax::Binary.new(op:, left:, right:, at: left.at)
        depth = 1 + [depth, right_depth].max
      end
      [left, depth]
    end

    def unary(nest)
      return skim_operand if nest > MAX_DEPTH

      token = peek
      return primary(nest) unless token.punct?("-")

      take
      operand, depth = unary(nest + 1)
      [Syntax::Neg.new(operand:, at: token.at), depth + 1]
    end

    def primary(nest)
      token = peek
      if CONSTANTS.include?(token.kind)
        take
        [Syntax::Const.new(value: token.value, base: token.base, at: token.at), 1]
      elsif token.kind == :name && peek(1).punct?("(") then call(nest)
      elsif token.kind == :name then [Syntax::Var.new(name: name, at: token.at), 1]
      elsif accept("(")
        inner, depth = additive(nest + 1)
        expect(")")
        [Syntax::Paren.new(expression: inner, at: token.at), depth + 1]
      else fail_at(token, "an expression")
      end
    end

    def call(nest)
      at = peek.at
      function = name
      expect("(")
      args = peek.punct?(")") ? [] : comma_list { additive(nest + 1) }
      expect(")")
      [Syntax::Call.new(function:, args: args.map(&:first), at:), 1 + (args.map(&:last).max || 0)]
    end

    # One operand nested past MAX_DEPTH, recognised with an explicit stack
    # of the brackets still open instead of recursion, and checked against
    # the grammar like any other, so a ParseError inside it is still
    # raised. Its depth is past the limit, so it records the LimitError.
    def skim_operand
      at = peek.at
      open = []
      complete = false
      loop do
        token = peek
        if !complete then complete = skim_operand_start(token, open)
        elsif open.empty? then break
        elsif operator?(token) then take.then { complete = false }
        elsif token.punct?(")") then take.then { open.pop }
        elsif token.punct?(",") && open.last == :call then take.then { complete = false }
        else fail_at(token, "an operator or ')'")
        end
      end
      limit(at, "expression is deeper than #{MAX_DEPTH}")
      [Elided.new(at:), MAX_DEPTH + 1]
    end

    # Takes the tokens that begin an operand: a unary minus, an open
    # bracket, or a whole constant, variable or empty call. Returns
    # whether the operand is complete.
    def skim_operand_start(token, open)
      if token.punct?("-") then take
      elsif token.punct?("(") then take.then { open << :paren }
      elsif token.kind == :name && peek(1).punct?("(")
        name
        take
        return true if accept(")")

        open << :call
      elsif token.kind == :name then return name.then { true }
      elsif CONSTANTS.include?(token.kind) then return take.then { true }
      else fail_at(token, "an expression")
      end
      false
    end
  end
end
