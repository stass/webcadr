# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../cadr"
require_relative "../error"
require_relative "../microload"

module LM
  module Uasm
    # A processor table the assembler cannot use: one whose word widths are
    # not the microload writer's, that lacks the opcode or parity field, or
    # whose class codes do not fit the opcode field.
    class TableError < LM::Error; end

    # The microinstruction word as the processor table (LM::Cadr, from
    # profiles/100/strata/cadr.dl) records it: the classes and their codes, every
    # field's bit range, the classes it belongs to, its default in each
    # class and the code tables its values come from, the dispatch-memory
    # word's fields and parity, and the code tables. The assembler knows no
    # field, class, code or size of its own: all of them come from here.
    # The table's load has checked their geometry, defaults, links and
    # parity (strata/rules/cadr.dl); this class checks only what it relies on
    # beyond them: that the microload writer can hold its words and that
    # every class code fits the opcode field it fills.
    class InstructionSet
      # A bit range [low, high] of a word; defaults maps each class to the
      # field's value in a word that does not set it, and tables maps each
      # code table its values come from to the selector values
      # ({field name => value}) that table needs.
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
      # field the assembler computes, both as the table names them.
      OPCODE = "opcode"
      PARITY = "parity"

      attr_reader :opcode, :dispatch_fields

      # cadr is the LM::Cadr model of a loaded table.
      def initialize(cadr)
        check_sizes(cadr)
        @classes = cadr.code_tables.fetch("classes").to_h { [_1.name, _1.code] }.freeze
        @fields = cadr.fields.to_h { [_1.name, field(_1)] }.freeze
        @opcode = @fields.fetch(OPCODE) { raise TableError, "no #{OPCODE} field" }
        @dispatch_fields = cadr.dispatch_memory.fields.to_h do
          [_1.name, Field.new(name: _1.name, high: _1.high, low: _1.low, classes: [], defaults: {}, tables: {})]
        end.freeze
        raise TableError, "dispatch-memory fields lack #{PARITY}" unless @dispatch_fields.key?(PARITY)

        high, low = cadr.dispatch_memory.parity.covers
        @parity_covers = ((1 << (high - low + 1)) - 1) << low
        @classes.each do |name, code|
          raise TableError, "class #{name}: code #{code} does not fit #{OPCODE}" unless code < @opcode.limit
        end
        @codes = cadr.code_tables.transform_values do |codes|
          codes.map { Code.new(name: _1.name, code: _1.code, classes: _1.classes.empty? ? nil : _1.classes) }.freeze
        end.freeze
      end

      # The class named name, case ignored, as the table spells it, or nil.
      def find_class(name) = @classes.keys.find { _1.casecmp?(name) }

      def class_code(klass) = @classes.fetch(klass)

      # The field of that name, or nil.
      def find_field(name) = @fields[name]

      # The fields of class klass.
      def class_fields(klass) = @fields.values.select { _1.classes.include?(klass) }

      # The parity bit of a dispatch-memory word.
      def parity_field = @dispatch_fields.fetch(PARITY)

      # The parity bit's value for a dispatch word holding data: odd parity
      # (the table's only sense) over the bits the table says it covers.
      def parity(data) = (data & @parity_covers).digits(2).sum.even? ? 1 : 0

      # The one entry (a Code) of code table table named name, or nil when
      # the table does not exist or has no single entry of that name.
      def find_code(table, name) =
        @codes.fetch(table, []).select { _1.name == name }.then { _1.size == 1 ? _1.first : nil }

      private

      def field(field)
        defaults = field.classes.to_h { [_1, field.class_defaults.fetch(_1, field.default_value)] }.freeze
        tables = field.tables.to_h { [_1.table, _1.when] }.freeze
        Field.new(name: field.name, high: field.high, low: field.low, classes: field.classes, defaults:, tables:)
      end

      # The assembler writes what the microload writer can hold, so the
      # table's word widths must be the writer's.
      def check_sizes(cadr)
        sizes = cadr.memories.to_h { [_1.name, _1.word_bits] }
        { "control_store" => Microload::IMEM_WORD_LIMIT, "dispatch_memory" => Microload::DMEM_LIMIT }.each do |name, limit|
          raise TableError, "#{name} word of #{sizes[name].inspect} bits is not the microload's" unless 1 << sizes.fetch(name) == limit
        end
      end
    end
  end
end
