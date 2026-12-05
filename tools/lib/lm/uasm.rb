# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"
require_relative "microload"
require_relative "uasm/instruction_set"

module LM
  # The CADR microassembler: turns a microprogram in the text syntax of
  # docs/uasm.md into a Microload::Image, which Microload.stream writes as a
  # microload. Every class, field and code comes from the InstructionSet
  # (profiles/100/strata/cadr.dl); the assembler adds only the syntax.
  #
  # Assembly is two passes over the parsed lines: the first gives each
  # instruction its control-store address and binds the labels, the second
  # encodes every statement with all labels known. Any fault in the source
  # raises a SourceError naming its line.
  module Uasm
    # A fault in the source program, raised with the line it is on.
    class SourceError < LM::Error
      attr_reader :line

      def initialize(message, line:)
        @line = line
        super("line #{line}: #{message}")
      end
    end

    # A line that does not parse: a malformed token, number or directive.
    class ParseError < SourceError; end
    # A field or class the table does not define, or a field of another class.
    class FieldError < SourceError; end
    # A value too wide for its place, an unknown label or code-table entry.
    class ValueError < SourceError; end
    # Two fields of one word that cover the same bit.
    class OverlapError < SourceError; end
    # A label bound twice, or a location loaded twice or outside its memory.
    class AddressError < SourceError; end

    # One source line: its number, an optional label, and an optional
    # statement (head is a class name or a directive, args its tokens).
    Line = Data.define(:number, :label, :head, :args)

    LABEL = /\A[A-Za-z_][\w-]*\z/
    TABLE_ENTRY = /\A(\w+)\.([\w+-]+)\z/
    ASSIGNMENT = /\A([a-z_][a-z0-9_]*)=(\S+)\z/
    DIRECTIVES = %w[.org .a .dmem .mem].freeze

    module_function

    # The Image the program text loads, assembled against set.
    def assemble(text, set:)
      lines = text.each_line.with_index(1).filter_map { |source, number| parse(source, number) }
      Assembly.new(set:, lines:).image
    end

    private_class_method def parse(source, number)
      raise ParseError.new("line is not ASCII", line: number) unless source.b.ascii_only?

      tokens = source.sub(/;.*/m, "").split
      label = tokens.first&.end_with?(":") ? tokens.shift.delete_suffix(":") : nil
      raise ParseError.new("bad label #{label.inspect}", line: number) unless label.nil? || label.match?(LABEL)
      return nil if label.nil? && tokens.empty?

      head, *args = tokens
      raise ParseError.new("unknown directive #{head}", line: number) if head&.start_with?(".") && !DIRECTIVES.include?(head)

      Line.new(number:, label:, head:, args:)
    end

    # One assembly of a parsed program. Built once; image is the result.
    class Assembly
      attr_reader :image

      def initialize(set:, lines:)
        @set = set
        @addresses, @labels = place(lines)
        @memories = { imem: {}, dmem: {}, amem: {}, main: {} }
        lines.each { statement(_1) }
        @image = Microload::Image.new(**@memories.transform_values(&:freeze))
      end

      private

      # Pass one: the control-store address of each instruction line and the
      # address each label names: that of the next instruction, after any
      # .org on the label's own line.
      def place(lines)
        addresses = {}
        labels = {}
        lines.reduce(0) do |counter, line|
          here = line.head == ".org" ? org(line) : counter
          bind(labels, line, here) if line.label
          next here unless instruction?(line)

          in_memory(kind: :imem, address: here, line:)
          addresses[line.number] = here
          here + 1
        end
        [addresses.freeze, labels.freeze]
      end

      def instruction?(line) = !(line.head.nil? || line.head.start_with?("."))

      def bind(labels, line, counter)
        raise AddressError.new("label #{line.label} bound twice", line: line.number) if labels.key?(line.label)

        labels[line.label] = counter
      end

      def org(line)
        raise ParseError.new(".org takes one number", line: line.number) unless line.args.size == 1

        find_number(line.args.first, line:) || raise(ParseError.new("bad .org #{line.args.first}", line: line.number))
      end

      # Pass two: one statement's words into @memories.
      def statement(line)
        case line.head
        when nil, ".org" then nil
        when ".a" then data(line, kind: :amem)
        when ".mem" then data(line, kind: :main)
        when ".dmem" then store(kind: :dmem, address: address(line), word: dispatch_word(line), line:)
        else store(kind: :imem, address: @addresses.fetch(line.number), word: instruction(line), line:)
        end
      end

      def instruction(line)
        klass = @set.find_class(line.head) || raise(FieldError.new("unknown class #{line.head}", line: line.number))
        assigned = assignments(line.args, line:) { |name| class_field(klass, name, line:) }
        given = [[@set.opcode, @set.class_code(klass)], *assigned.map { _1.take(2) }]
        bits = word(given, line:) | defaults(klass, given.map(&:first))
        assigned.each { |field, _, code| check_code(klass, field, code, bits, line:) if code }
        bits
      end

      # A code-table value must suit the word it is in: its entry belongs to
      # the word's class, and the selector fields of the field's link to the
      # table (given or by default) hold the values the link names.
      def check_code(klass, field, code, bits, line:)
        table, entry = code
        raise ValueError.new("#{table}.#{entry.name} is not a #{klass} code", line: line.number) unless entry.suits?(klass)

        field.tables.fetch(table).each do |selector, wanted|
          other = @set.find_field(selector)
          next if (bits & other.mask) >> other.low == wanted

          raise ValueError.new("#{table}.#{entry.name} in #{field.name} needs #{selector}=#{wanted}", line: line.number)
        end
      end

      # The default bits of class klass's fields that no given field
      # touches. Fields that share bits agree on their defaults there
      # (strata/rules/cadr.dl defaults_agree), so the order does not matter.
      def defaults(klass, given)
        taken = given.map(&:mask).reduce(0, :|)
        @set.class_fields(klass).reject { (_1.mask & taken).nonzero? }.map { _1.place(_1.defaults.fetch(klass)) }.reduce(0, :|)
      end

      def class_field(klass, name, line:)
        field = @set.find_field(name) || raise(FieldError.new("unknown field #{name}", line: line.number))
        raise FieldError.new("field #{name} is not a #{klass} field", line: line.number) unless field.classes.include?(klass)

        field
      end

      # A dispatch-memory word: the named fields, and the parity bit the
      # table's parity rule gives them.
      def dispatch_word(line)
        parity = @set.parity_field
        fields = assignments(line.args.drop(1), line:) do |name|
          raise FieldError.new("#{name} is computed, not assembled", line: line.number) if name == parity.name

          @set.dispatch_fields[name] || raise(FieldError.new("unknown dispatch-memory field #{name}", line: line.number))
        end
        data = word(fields.map { _1.take(2) }, line:)
        data | parity.place(@set.parity(data))
      end

      # The [field, value, code] triples of name=value tokens, each field
      # found by the block; code is [table, Code] for a TABLE.NAME value,
      # else nil.
      def assignments(tokens, line:)
        tokens.map do |token|
          name, text = token.match(ASSIGNMENT)&.captures || raise(ParseError.new("expected field=value, got #{token}", line: line.number))
          field = yield(name)
          code = find_table_code(text, line:, field:)
          [field, code ? code.last.code : value(text, line:), code]
        end
      end

      # The word of [field, value] pairs; no two fields may share a bit.
      def word(pairs, line:)
        pairs.reduce([0, []]) do |(bits, placed), (field, value)|
          unless (0...field.limit).cover?(value)
            raise ValueError.new("#{field.name}=#{value} does not fit #{field.width} bits", line: line.number)
          end
          clash = placed.find { (_1.mask & field.mask).nonzero? }
          raise OverlapError.new("#{field.name} overlaps #{clash.name}", line: line.number) if clash

          [bits | field.place(value), placed + [field]]
        end.first
      end

      def data(line, kind:)
        first = address(line)
        values = line.args.drop(1).map { value(_1, line:) }
        raise ParseError.new("#{line.head} has no words", line: line.number) if values.empty?

        values.each.with_index(first) do |word, at|
          unless (0...Microload::WORD_LIMIT).cover?(word)
            raise ValueError.new("word #{word} does not fit #{Microload::WORD_LIMIT.bit_length - 1} bits", line: line.number)
          end

          store(kind:, address: at, word:, line:)
        end
      end

      def address(line)
        raise ParseError.new("#{line.head} needs an address", line: line.number) if line.args.empty?

        value(line.args.first, line:)
      end

      def store(kind:, address:, word:, line:)
        in_memory(kind:, address:, line:)
        memory = @memories.fetch(kind)
        raise AddressError.new("#{kind} #{address} loaded twice", line: line.number) if memory.key?(address)

        memory[address] = word
      end

      def in_memory(kind:, address:, line:)
        size = Microload::SIZES.fetch(kind)
        return if (0...size).cover?(address)

        raise AddressError.new("#{kind} address #{address} outside 0..#{size - 1}", line: line.number)
      end

      # A number, a label, or table.NAME: the code of entry NAME of a
      # code table of the processor table.
      def value(text, line:)
        find_number(text, line:) || find_table_code(text, line:)&.last&.code || label(text, line:)
      end

      # [table, Code] for a TABLE.NAME token, nil for any other. In a field
      # the table must be one the field links.
      def find_table_code(text, line:, field: nil)
        table, name = text.match(TABLE_ENTRY)&.captures
        return nil if table.nil? || text.match?(/\A\d/)

        if field && !field.tables.key?(table)
          raise ValueError.new("field #{field.name} takes no code from table #{table}", line: line.number)
        end
        [table, @set.find_code(table, name) || raise(ValueError.new("no single entry #{name} in table #{table}", line: line.number))]
      end

      def label(text, line:)
        raise ParseError.new("bad value #{text}", line: line.number) unless text.match?(LABEL)

        @labels.fetch(text) { raise ValueError.new("unknown label #{text}", line: line.number) }
      end

      # The integer a numeric token writes (decimal, or 0x, 0o, 0b
      # prefixed), nil for a token that does not start with a digit.
      def find_number(text, line:)
        return nil unless text.match?(/\A\d/)

        case text
        when /\A\d+\z/ then Integer(text, 10)
        when /\A0(x\h+|o[0-7]+|b[01]+)\z/i then Integer(text)
        else raise ParseError.new("bad number #{text}", line: line.number)
        end
      end
    end
  end
end
