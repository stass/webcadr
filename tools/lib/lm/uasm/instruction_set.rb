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
    # classes and their codes, every field's bit range and the classes it
    # belongs to, the dispatch-memory word's fields, and the code tables
    # (every top-level list whose entries carry a numeric code and a name).
    # The assembler knows no field, class or code of its own: all of them
    # come from here, read from the table at run time.
    class InstructionSet
      # A bit range [low, high] of a word, high-low as cadr.json writes it.
      Field = Data.define(:name, :high, :low, :classes) do
        def width = high - low + 1
        def limit = 1 << width
        def mask = (limit - 1) << low
        def place(value) = value << low
      end

      # The instruction field the class code fills, and the dispatch-memory
      # field the assembler computes (odd parity over the word, per the
      # table's microload_format dispatch_memory entry), both as cadr.json
      # names them.
      OPCODE = "opcode"
      PARITY = "parity"
      DMEM_BITS = Microload::DMEM_LIMIT.bit_length - 1

      WORD_BITS = Microload::IMEM_WORD_LIMIT.bit_length - 1

      attr_reader :opcode, :dispatch_fields

      def self.load(path)
        new(JSON.parse(File.read(path)))
      rescue JSON::ParserError => e
        raise TableError, "processor table #{path}: #{e.message}"
      end

      def initialize(table)
        width = table.fetch("word").fetch("width")
        raise TableError, "word width #{width.inspect} is not #{WORD_BITS}" unless width == WORD_BITS

        @classes = table.fetch("classes").to_h { [_1.fetch("name"), _1.fetch("code")] }.freeze
        @fields = table.fetch("fields").to_h { [_1.fetch("name"), field(_1, bits: WORD_BITS)] }.freeze
        @opcode = @fields.fetch(OPCODE)
        @dispatch_fields = table.fetch("dispatch_memory").fetch("fields")
                                .to_h { [_1.fetch("name"), field(_1.merge("classes" => []), bits: DMEM_BITS)] }.freeze
        @codes = table.select { |_, value| code_table?(value) }
                      .transform_values { |entries| entries.filter_map { [_1["name"], _1["code"]] if code?(_1) } }
                      .freeze
        check
      rescue KeyError => e
        raise TableError, "processor table: #{e.message}"
      end

      # The class named name, case ignored, as cadr.json spells it, or nil.
      def find_class(name) = @classes.keys.find { _1.casecmp?(name) }

      def class_code(klass) = @classes.fetch(klass)

      # The field of that name, or nil.
      def find_field(name) = @fields[name]

      # The parity bit of a dispatch-memory word.
      def parity_field = @dispatch_fields.fetch(PARITY)

      # The code of the one entry of code table table named name, or nil
      # when the table does not exist or has no single entry of that name.
      def find_code(table, name) =
        @codes.fetch(table, []).select { _1.first == name }.then { _1.size == 1 ? _1.first.last : nil }

      private

      def field(entry, bits:)
        high, low = entry.fetch("bits")
        unless [high, low].all?(Integer) && low.between?(0, high) && high < bits
          raise TableError, "field #{entry["name"]}: bits #{entry["bits"].inspect} outside a #{bits}-bit word"
        end

        Field.new(name: entry.fetch("name"), high:, low:, classes: entry.fetch("classes").freeze)
      end

      # A code table is a list with at least one entry carrying a code; an
      # entry's code is a non-negative integer (a negative one is refused by
      # check, so it never reaches a word).
      def code_table?(value) = value.is_a?(Array) && value.any? { code?(_1) }

      def code?(entry) = entry.is_a?(Hash) && entry["code"].is_a?(Integer)

      def check
        raise TableError, "dispatch-memory fields lack #{PARITY}" unless @dispatch_fields.key?(PARITY)

        @codes.each do |table, entries|
          raise TableError, "table #{table}: negative code" if entries.any? { |_, code| code.negative? }
        end

        @classes.each do |name, code|
          raise TableError, "class #{name}: code #{code.inspect} does not fit #{OPCODE}" unless (0...@opcode.limit).cover?(code)
        end
        @fields.each_value do |f|
          raise TableError, "field #{f.name}: unknown class in #{f.classes.inspect}" unless (f.classes - @classes.keys).empty?
        end
      end
    end
  end
end
