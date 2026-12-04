# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require_relative "../error"
require_relative "../microload"

module LM
  module Uasm
    # A processor table the assembler cannot use: a missing or mistyped key,
    # or a field outside its word.
    class TableError < LM::Error; end

    # The microinstruction word as profiles/100/cadr.json records it: the
    # classes and their codes, every field's bit range, the classes it
    # belongs to, its default in each class and the code tables its values
    # come from, the dispatch-memory word's fields and parity, and the code
    # tables (every top-level list whose entries carry a numeric code and a
    # name). The assembler knows no field, class, code or size of its own:
    # all of them come from here, read from the table at run time.
    class InstructionSet
      # A bit range [low, high] of a word, high-low as cadr.json writes it;
      # defaults maps each class to the field's value in a word that does
      # not set it, and tables maps each code table its values come from to
      # the selector values ({field name => value}) that table needs.
      Field = Data.define(:name, :high, :low, :classes, :defaults, :tables) do
        def width = high - low + 1
        def limit = 1 << width
        def mask = (limit - 1) << low
        def place(value) = value << low
      end

      # One entry of a code table: its name, its code, and the classes it
      # belongs to (nil when the entry names none, so it suits every class).
      Code = Data.define(:name, :code, :classes) do
        def suits?(klass) = classes.nil? || classes.include?(klass)
      end

      # The instruction field the class code fills, and the dispatch-memory
      # field the assembler computes, both as cadr.json names them.
      OPCODE = "opcode"
      PARITY = "parity"

      attr_reader :opcode, :dispatch_fields

      def self.load(path)
        new(JSON.parse(File.read(path)))
      rescue JSON::ParserError => e
        raise TableError, "processor table #{path}: #{e.message}"
      end

      def initialize(table)
        @classes = table.fetch("classes").to_h { [_1.fetch("name"), _1.fetch("code")] }.freeze
        sizes = table.fetch("sizes").to_h { [_1.fetch("name"), _1.fetch("word_bits")] }
        check_sizes(table, sizes)
        @fields = table.fetch("fields").to_h { [_1.fetch("name"), field(_1, bits: sizes.fetch("control_store"))] }.freeze
        @opcode = @fields.fetch(OPCODE)
        dmem = table.fetch("dispatch_memory")
        @dispatch_fields = dmem.fetch("fields")
                               .to_h { [_1.fetch("name"), field(_1.merge("classes" => []), bits: sizes.fetch("dispatch_memory"))] }
                               .freeze
        @parity_covers = covered(dmem.fetch("parity"))
        @parity_bit = dmem.fetch("parity").fetch("bit")
        @codes = table.select { |_, value| code_table?(value) }
                      .transform_values { |entries| entries.filter_map { code_entry(_1) if code?(_1) }.freeze }
                      .freeze
        check
      rescue KeyError, TypeError, NoMethodError => e
        raise TableError, "processor table: #{e.message}"
      end

      # The class named name, case ignored, as cadr.json spells it, or nil.
      def find_class(name) = @classes.keys.find { _1.casecmp?(name) }

      def class_code(klass) = @classes.fetch(klass)

      # The field of that name, or nil.
      def find_field(name) = @fields[name]

      # The fields of class klass.
      def class_fields(klass) = @fields.values.select { _1.classes.include?(klass) }

      # The parity bit of a dispatch-memory word.
      def parity_field = @dispatch_fields.fetch(PARITY)

      # The parity bit's value for a dispatch word holding data: odd parity
      # over the bits the table says it covers.
      def parity(data) = (data & @parity_covers).digits(2).sum.even? ? 1 : 0

      # The one entry (a Code) of code table table named name, or nil when
      # the table does not exist or has no single entry of that name.
      def find_code(table, name) =
        @codes.fetch(table, []).select { _1.name == name }.then { _1.size == 1 ? _1.first : nil }

      private

      def field(entry, bits:)
        high, low = entry.fetch("bits")
        unless [high, low].all?(Integer) && low.between?(0, high) && high < bits
          raise TableError, "field #{entry["name"]}: bits #{entry["bits"].inspect} outside a #{bits}-bit word"
        end

        classes = entry.fetch("classes").freeze
        class_defaults = entry.fetch("class_default_values", {})
        defaults = classes.to_h { [_1, class_defaults.fetch(_1) { entry.fetch("default_value") }] }.freeze
        tables = entry.fetch("table", []).to_h { [_1.fetch("name"), _1.fetch("when", {}).freeze] }.freeze
        Field.new(name: entry.fetch("name"), high:, low:, classes:, defaults:, tables:)
      end

      # The mask of the bits the dispatch-memory parity covers.
      def covered(parity)
        high, low = parity.fetch("covers")
        unless [high, low].all?(Integer) && low.between?(0, high)
          raise TableError, "dispatch parity covers #{parity["covers"].inspect}"
        end
        raise TableError, "dispatch parity sense #{parity["sense"].inspect} is not odd" unless parity.fetch("sense") == "odd"

        ((1 << (high - low + 1)) - 1) << low
      end

      # The assembler writes what the microload writer can hold, so the
      # table's word widths must be the writer's.
      def check_sizes(table, sizes)
        expected = { "control_store" => Microload::IMEM_WORD_LIMIT, "dispatch_memory" => Microload::DMEM_LIMIT }
        expected.each do |name, limit|
          raise TableError, "#{name} word of #{sizes[name].inspect} bits is not the microload's" unless 1 << sizes.fetch(name) == limit
        end
        width = table.fetch("word").fetch("width")
        raise TableError, "word width #{width.inspect} is not the control store's" unless width == sizes.fetch("control_store")
      end

      # A code table is a list with at least one entry carrying a code; an
      # entry's code is a non-negative integer (a negative one is refused by
      # check, so it never reaches a word).
      def code_table?(value) = value.is_a?(Array) && value.any? { code?(_1) }

      def code?(entry) = entry.is_a?(Hash) && entry["code"].is_a?(Integer)

      def code_entry(entry) = Code.new(name: entry["name"], code: entry["code"], classes: entry["classes"]&.freeze)

      def check
        raise TableError, "dispatch-memory fields lack #{PARITY}" unless @dispatch_fields.key?(PARITY)
        raise TableError, "dispatch parity covers its own bit" if (@parity_covers & parity_field.mask).nonzero?
        raise TableError, "dispatch parity bit is not the parity field" unless parity_field.mask == 1 << @parity_bit

        @codes.each do |table, entries|
          raise TableError, "table #{table}: negative code" if entries.any? { _1.code.negative? }
        end

        @classes.each do |name, code|
          raise TableError, "class #{name}: code #{code.inspect} does not fit #{OPCODE}" unless (0...@opcode.limit).cover?(code)
        end
        @fields.each_value { check_field(_1) }
      end

      def check_field(field)
        raise TableError, "field #{field.name}: unknown class in #{field.classes.inspect}" unless (field.classes - @classes.keys).empty?
        unless field.defaults.values.all? { _1.is_a?(Integer) && (0...field.limit).cover?(_1) }
          raise TableError, "field #{field.name}: default does not fit"
        end
        unknown = field.tables.keys - @codes.keys
        raise TableError, "field #{field.name}: unknown code table #{unknown.first}" unless unknown.empty?

        field.tables.each_value.flat_map(&:to_a).each do |selector, value|
          other = @fields[selector]
          unless other && (field.classes - other.classes).empty? && value.is_a?(Integer) && (0...other.limit).cover?(value)
            raise TableError, "field #{field.name}: bad table selector #{selector}=#{value.inspect}"
          end
        end
      end
    end
  end
end
