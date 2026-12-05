# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "syntax"
require_relative "value"

module Strata
  BASE_TYPES = %i[integer symbol string].freeze

  # Column types other than a base type (R13). An interval keeps the base
  # its upper bound is written in, which R61 prints by.
  Interval = Data.define(:low, :high, :base)
  Domain = Data.define(:relation)

  # A declared column. type is a base type (a Symbol of BASE_TYPES), an
  # Interval or a Domain; base is its base type; root is what its domain
  # chain ends in, a base type or an Interval (the type itself for a
  # column that is not a domain column).
  Column = Data.define(:name, :type, :base, :root)

  # A clause of R15. key is the list of key columns, empty without `per`.
  Clause = Data.define(:word, :key, :at)

  # A declared relation. row is its row class, Data over the column names
  # (docs/design.md section 5.2); by_name indexes the columns, so a
  # lookup costs the same in a relation of any width.
  Relation = Data.define(:name, :columns, :clauses, :at, :row, :by_name) do
    def initialize(name:, columns:, clauses:, at:, row:, by_name: columns.to_h { [_1.name, _1] }.freeze) = super
    def column_names = columns.map(&:name)
    def find_column(name) = by_name[name]
  end

  # Turns the declarations of a program into its relations (R12 to R15).
  # Every check runs before the first row class is built, so a program
  # refused here defines no class.
  module Declarations
    module_function

    # The relations by name, in declaration order.
    def resolve(declarations)
      by_name = unique(declarations)
      roots = Roots.new(by_name)
      by_name.transform_values do |declaration|
        columns = declaration.columns.map { column(_1, declaration, by_name, roots) }
        index = columns.to_h { [_1.name, _1] }
        clauses = declaration.clauses.map { clause(_1, declaration, index) }
        distinct_keys(clauses, declaration)
        Relation.new(name: declaration.name, columns: columns.freeze, clauses: clauses.freeze, at: declaration.at, row: nil)
      end.then { |relations| relations.transform_values { row_class(_1) } }
    end

    # The relation with its row class, Data over the column names, whose
    # class method relation gives the relation back
    # (docs/design.md section 5.2). Building a row checks its columns and
    # values and keeps a copy of each string (R56), with new or with:
    # before Ruby 3.3, Data#with builds a row without initialize, so with
    # builds it through new.
    def row_class(relation)
      row = Data.define(*relation.column_names) do
        def initialize(**given) = super(**Value.row(self.class.relation, given))
        def with(**changes) = changes.empty? ? self : self.class.new(**to_h, **changes)
      end
      relation.with(row:).tap { |with_row| row.define_singleton_method(:relation) { with_row } }
    end

    # R14: a column named after a public method that Ruby itself gives
    # every Data, asked of the running Ruby, or beginning with initialize.
    def refused_column?(name) =
      name.start_with?("initialize") || PROTOCOLS.include?(name) || ruby_data_method?(name)

    # Methods Ruby's core calls on any object when it is there, so a row
    # answering to one stops behaving as a row: to_ary (puts, flatten,
    # multiple assignment), to_a (splat), to_str, to_hash (keyword
    # splat), to_proc (&), to_int, to_io, to_path, to_regexp, coerce
    # (arithmetic with a row as the right operand) and method_missing.
    PROTOCOLS = %i[to_ary to_a to_str to_hash to_proc to_int to_io to_path to_regexp coerce
                   method_missing].freeze

    # Ruby's own: owned by Data or a class or module Ruby makes every Data
    # inherit, and defined in C or an <internal:> file. A library may add
    # a method in C too (json does on some Ruby versions), but into a
    # module of its own, so the owner tells it apart.
    def ruby_data_method?(name)
      return false unless Data.public_method_defined?(name)

      method = Data.instance_method(name)
      location = method.source_location
      RUBY_OWNERS.include?(method.owner) && (location.nil? || location.first.start_with?("<internal:"))
    end

    RUBY_OWNERS = [Data, Object, Kernel, BasicObject].freeze

    def unique(declarations)
      declarations.each_with_object({}) do |declaration, by_name|
        name = declaration.name
        error(declaration, "relation #{name} is declared twice") if by_name.key?(name)
        error(declaration, "a relation may not be named #{name}") if BASE_TYPES.include?(name)
        error(declaration, "relation #{name} has no columns") if declaration.columns.empty?
        columns = declaration.columns.map(&:name)
        repeated = columns.tally.find { _2 > 1 }&.first
        error(declaration, "column #{repeated} is declared twice") if repeated
        refused = columns.find { refused_column?(_1) }
        error(declaration, "column #{refused} is refused: every row answers to #{refused}") if refused
        by_name[name] = declaration
      end
    end

    def column(column, declaration, by_name, roots)
      type = column_type(column.type, declaration, by_name)
      root = type.is_a?(Domain) ? roots.fetch(type.relation) : type
      Column.new(name: column.name, type:, base: root.is_a?(Interval) ? :integer : root, root:)
    end

    def column_type(type, declaration, by_name)
      case type
      in Syntax::Interval[low:, high:]
        error(declaration, "interval #{type} is empty") if low.value > high.value
        Interval.new(low: low.value, high: high.value, base: high.base)
      in Syntax::TypeName[name:] if BASE_TYPES.include?(name) then name
      in Syntax::TypeName[name:] if by_name.key?(name) then Domain.new(relation: name)
      in Syntax::TypeName[name:] then error(declaration, "type #{name} is no type and no relation")
      end
    end

    # index maps the declaration's column names to its columns.
    def clause(clause, declaration, index)
      key = (clause.key || []).freeze
      unknown = key.find { !index.key?(_1) }
      error(declaration, "clause #{clause} names no column #{unknown}") if unknown
      error(declaration, "clause #{clause} names a column twice") if key.uniq.size < key.size
      if %i[lone one].include?(clause.word) && key.size == index.size
        error(declaration, "clause #{clause} names every column, so it always holds")
      end
      if %i[some one].include?(clause.word) && clause.key && !(key.size == 1 && index[key.first].type.is_a?(Domain))
        error(declaration, "clause #{clause} needs one column typed by a relation")
      end
      Clause.new(word: clause.word, key:, at: clause.at)
    end

    def distinct_keys(clauses, declaration)
      repeated = clauses.group_by { _1.key.sort }.find { _2.size > 1 }
      error(declaration, "clauses #{repeated.last.map(&:word).join(' and ')} have the same key") if repeated
    end

    def error(declaration, text) = raise ProgramError.new(text, at: declaration.at)

    # The root of each relation's first column, followed through domains
    # (R13), each found once and without recursion; a chain that comes
    # back to a relation already passed raises.
    class Roots
      def initialize(by_name)
        @by_name = by_name
        @roots = {}
      end

      def fetch(name)
        path = {}
        until @roots.key?(name)
          declaration = @by_name.fetch(name)
          raise ProgramError.new("the first columns of #{name} lead back to it", at: declaration.at) if path.key?(name)

          path[name] = true
          type = Declarations.column_type(declaration.columns.first.type, declaration, @by_name)
          if type.is_a?(Domain) then name = type.relation
          else @roots[name] = type
          end
        end
        @roots.fetch(name).tap { |root| path.each_key { @roots[_1] = root } }
      end
    end
  end
end
