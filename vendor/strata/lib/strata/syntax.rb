# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "value"

module Strata
  # The tree the parser builds (docs/design.md sections 5.7 and 7.1):
  # frozen Data nodes, one class per construct of LANGUAGE.md. Every node
  # carries its location in `at` and prints back to text with to_s;
  # parsing that text gives an equal tree. Locations take no part in
  # equality, so a tree compares by structure alone.
  module Syntax
    # Equality, eql? and hash over every member but the location. A list
    # member is kept as a frozen copy, so a node is immutable all through.
    module Node
      def initialize(at: nil, **members)
        super(at:, **members.transform_values { _1.is_a?(Array) && !_1.frozen? ? _1.dup.freeze : _1 })
      end

      def ==(other) = other.class == self.class && other.structure == structure
      alias_method :eql?, :==
      def hash = [self.class, structure].hash

      protected def structure = to_h.except(:at)
    end

    # The node classes. Each is Data over its members and a location `at`
    # (nil for a node built in Ruby); the block gives its printed form.
    def self.node(*members, &printer)
      Data.define(*members, :at, &printer).tap { _1.include(Node) }
    end
    private_class_method :node

    # Declarations (R12 to R15). type is a TypeName or an Interval; a
    # clause's key is nil without `per`, else the list of column names.
    Declaration = node(:name, :columns, :clauses) do
      def to_s
        clauses_text = clauses.empty? ? "" : " #{clauses.join(', ')}"
        "relation #{name}(#{columns.join(', ')})#{clauses_text}."
      end
    end
    ColumnDeclaration = node(:name, :type) { def to_s = "#{name}: #{type}" }
    TypeName = node(:name) { def to_s = name.to_s }
    Interval = node(:low, :high) { def to_s = "#{low}..#{high}" }
    Clause = node(:word, :key) do
      def to_s
        case key
        in nil then word.to_s
        in [column] then "#{word} per #{column}"
        else "#{word} per (#{key.join(', ')})"
        end
      end
    end

    # Statements holding atoms (R19, R21, R24, R47). The inner facts of a
    # block are atoms without the head's first column.
    Fact = node(:atom) { def to_s = "#{atom}." }
    Block = node(:head, :facts) do
      def to_s = "#{head} {\n#{facts.map { "  #{_1}.\n" }.join}}"
    end
    Rule = node(:head, :body) { def to_s = "#{head} if #{body.join(', ')}." }
    Forbid = node(:label, :body) { def to_s = "forbid #{label} if #{body.join(', ')}." }
    # A query (R58): a body alone, located at its first literal.
    Query = node(:body) { def to_s = body.join(", ") }

    # Literals (R25, R31, R32, R41). The `column:` shorthand is parsed as
    # `column: column`. An aggregate's of is the x of sum(x), min(x) and
    # max(x), nil for count.
    Atom = node(:relation, :args) { def to_s = "#{relation}(#{args.join(', ')})" }
    Arg = node(:column, :value) { def to_s = "#{column}: #{value}" }
    Negation = node(:atom) { def to_s = "not #{atom}" }
    Comparison = node(:op, :left, :right) { def to_s = "#{left} #{op} #{right}" }
    Aggregate = node(:result, :kind, :of, :body) do
      def to_s = "#{result} = #{kind}#{"(#{of})" if of} { #{body.join(', ')} }"
    end

    # Expressions (R33). An integer constant keeps the base it is written
    # in (:dec, :hex, :oct or :bin), which R61 prints by; other constants
    # have base nil. A Paren is a written pair of parentheses, which
    # counts toward depth. A constant built in Ruby prints only when its
    # value is a Strata value (R56); otherwise to_s raises ValueError.
    Const = node(:value, :base) { def to_s = Syntax.literal(Value.check(value), base) }
    Var = node(:name) { def to_s = name.to_s }
    Neg = node(:operand) do
      def to_s = operand.is_a?(Binary) ? "-(#{operand})" : "-#{operand}"
    end
    Call = node(:function, :args) { def to_s = "#{function}(#{args.join(', ')})" }
    Paren = node(:expression) { def to_s = "(#{expression})" }
    # A tree the parser builds holds a Paren wherever the text did, so
    # these parentheses are only added to a tree built in Ruby whose
    # nesting the operators' precedence would not give back.
    Binary = node(:op, :left, :right) do
      def to_s
        left_text = Syntax.tighter?(self, left, right: false) ? left.to_s : "(#{left})"
        right_text = Syntax.tighter?(self, right, right: true) ? right.to_s : "(#{right})"
        "#{left_text} #{op} #{right_text}"
      end
    end

    PRECEDENCE = { "+": 1, "-": 1, "*": 2, "/": 2, mod: 2 }.freeze
    BASES = { dec: ["", 10], hex: ["0x", 16], oct: ["0o", 8], bin: ["0b", 2] }.freeze
    ESCAPES = { '"' => '\\"', "\\" => "\\\\", "\n" => "\\n", "\t" => "\\t", "\r" => "\\r" }.freeze

    module_function

    # The text of a list of statements: each on a line of its own.
    def print(statements) = statements.map { "#{_1}\n" }.join

    # A value as a constant of R6 to R8, an integer in the given base. A
    # string escapes the five characters R8 escapes and writes every other
    # one as itself, so a string value of R10 reads back as itself.
    def literal(value, base = :dec)
      case value
      in Integer
        prefix, radix = BASES.fetch(base || :dec) { raise ValueError.new("an integer's base is :dec, :hex, :oct or :bin", value: base) }
        "#{'-' if value.negative?}#{prefix}#{value.abs.to_s(radix)}"
      in Symbol then ":#{value}"
      in String then "\"#{value.gsub(/["\\\n\t\r]/, ESCAPES)}\""
      end
    end

    # The names of the variables in an expression, atom, negation or
    # comparison, in text order, each as often as it occurs.
    def variables(node)
      case node
      in Var[name:] then [name]
      in Const then []
      in Neg[operand:] then variables(operand)
      in Paren[expression:] then variables(expression)
      in Binary | Comparison then variables(node.left) + variables(node.right)
      in Call[args:] then args.flat_map { variables(_1) }
      in Atom[args:] then args.flat_map { variables(_1.value) }
      in Negation[atom:] then variables(atom)
      end
    end

    # The variables of a body outside aggregate braces, in order of first
    # appearance, each once (R48, R58): an aggregate gives its result
    # variable, its shared variables appearing where they occur outside.
    def outer_variables(body) =
      body.flat_map { _1.is_a?(Aggregate) ? [_1.result.name] : variables(_1) }.uniq

    # The relations a body reads, in text order, each as often as it
    # occurs: its atoms, negated atoms and the atoms inside its
    # aggregates' braces.
    def relations(body) =
      body.flat_map do |literal|
        case literal
        in Atom[relation:] then [relation]
        in Negation[atom:] then [atom.relation]
        in Aggregate then relations(literal.body)
        else []
        end
      end

    # A node as far as its meaning goes, so a tree built in Ruby compares
    # with the tree its printed text parses to (docs/design.md section
    # 5.7): every location and written parenthesis dropped, an integer's
    # unwritten base read as decimal and any other constant's as none,
    # and a minus on an integer constant folded into it, since the parser
    # reads `-5` as either by where it stands (R6, R33).
    def bare(node)
      case node
      in Array then node.map { bare(_1) }
      in Paren[expression:] then bare(expression)
      in Const[value: Integer => value, base:] then Const.new(value:, base: base || :dec)
      in Const[value:] then Const.new(value:, base: nil)
      in Node then folded(node.class.new(**node.to_h.except(:at).transform_values { bare(_1) }))
      else node
      end
    end

    # A negated integer constant as the negative constant, in its base.
    def folded(node)
      case node
      in Neg[operand: Const[value: Integer => number, base:]] then Const.new(value: -number, base:)
      else node
      end
    end

    # Whether operand prints without parentheses as an operand of binary.
    def tighter?(binary, operand, right:)
      return true unless operand.is_a?(Binary)

      outer = precedence(binary)
      inner = precedence(operand)
      right ? inner > outer : inner >= outer
    end

    def precedence(binary) =
      PRECEDENCE.fetch(binary.op) { raise ProgramError, "an arithmetic operator is one of :+, :-, :*, :/ and :mod" }
    private_class_method :folded, :precedence
  end
end
