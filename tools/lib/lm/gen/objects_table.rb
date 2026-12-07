# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"

module LM
  module Gen
    # Turns a profile's objects table (the LM::ObjectsTable model of
    # strata/objects.dl), with the region-bits fields and area numbers of its
    # layout table (the LM::Layout model of layout.dl), into
    # include/lm/objects_table.h: the C data the core's object walker
    # (src/core/objects.c) reads.
    #
    # Each size dispatch becomes an array of lm_obj_rule_t indexed by the
    # dispatched field: the size kind its entry reaches, and the values that
    # kind needs (a constant's or symbol's words, an array type's elements
    # per word and boxedness). The dispatches and the kinds are the model's,
    # the cases src/core/objects.c implements. strata/rules/objects.dl has checked
    # the table's shape: dense dispatches, a size entry of one of its
    # dispatch's kinds for every legal entry, each kind's values present and
    # in range, the symbol's words, the string packing and the fields. The
    # checks made here are those against the layout table: the
    # representation dispatch's width and the area names.
    module ObjectsTable
      Rule = Data.define(:kind, :words, :elements_per_q, :boxed)
      ILLEGAL = Rule.new(kind: "illegal", words: 0, elements_per_q: 0, boxed: false)

      extend self

      def call(objects, layout, profile:)
        table = objects.table
        sizes = table.dig("sizes", "entries")
        by_target = sizes.to_h { [[_1["dispatch"], _1["target"]], _1] }
        rules = objects.dispatches.to_h { [_1, dispatch(table.fetch(_1), by_target:)] }
        render(profile:, kinds: ["illegal", *objects.kinds], rules:,
               defines: define_lines(table, layout:, sizes:, rules:))
      end

      private

      # The rules of a dispatch's entries, in value order. by_target holds
      # the size entries by dispatch table and target, a return's target nil.
      def dispatch(table, by_target:)
        table["entries"].map do |entry|
          entry["action"] == "illegal" ? ILLEGAL : rule(entry, size: by_target.fetch([table["dispatch"], entry["target"]]))
        end
      end

      def rule(entry, size:)
        case size["kind"]
        when "symbol" then Rule.new(kind: "symbol", words: size["words"], elements_per_q: 0, boxed: true)
        when "constant"
          unboxed = size.fetch("unboxed", 0)
          Rule.new(kind: "constant", words: size.fetch("boxed", 0) + unboxed, elements_per_q: 0, boxed: unboxed.zero?)
        when "elements"
          Rule.new(kind: "elements", words: 0, elements_per_q: entry["elements_per_q"], boxed: entry["words"] == "boxed")
        else Rule.new(kind: size["kind"], words: 0, elements_per_q: 0, boxed: false)
        end
      end

      # A field's position and size.
      def field(value) = value.values_at("position", "size")

      # The one size entry of kind, a kind strata/rules/objects.dl's
      # objects_single_kind names; any other kind fails to match.
      def kind_entry(sizes, kind)
        sizes.select { _1["kind"] == kind } => [entry]
        entry
      end

      # The #define lines: region lists, region bits, areas, each kind's
      # values, the symbol and string layout and the number fields.
      def define_lines(table, layout:, sizes:, rules:)
        [*region_lists(table["region_lists"], rules), *areas(layout, rules["representation"].size),
         *kind_values(sizes), *symbol_and_strings(table), *numbers(table["numbers"])]
      end

      # The bignum and flonum fields and constants (strata/objects.dl's numbers):
      # LM_OBJ_NUM_<NAME>_POS and _SIZE for a field, LM_OBJ_NUM_<NAME> for a
      # constant. strata/rules/objects.dl requires each name to make a C name.
      def numbers(numbers)
        fields = numbers["fields"].flat_map do
          [define("NUM_#{c_name(_1["name"])}_POS", _1["position"]), define("NUM_#{c_name(_1["name"])}_SIZE", _1["size"])]
        end
        ["/* Number fields and constants (strata/objects.dl objects_number_field, objects_number_constant) */", *fields,
         *numbers["constants"].map { define("NUM_#{c_name(_1["name"])}", _1["value"]) }]
      end

      def c_name(name) = name.tr("-", "_")

      def region_lists(lists, rules)
        end_pos, end_size = field(lists["end_bit"])
        num_pos, num_size = field(lists["number"])
        ["/* Region lists: the two tables are fixed areas, and fixed area i is region i */",
         define("AREA_TABLE_AREA", lists.dig("area_table", "area")),
         define("THREAD_TABLE_AREA", lists.dig("thread_table", "area")),
         define("CHAIN_END_POS", end_pos), define("CHAIN_END_SIZE", end_size),
         define("CHAIN_NUMBER_POS", num_pos), define("CHAIN_NUMBER_SIZE", num_size),
         define("REPRESENTATIONS", rules["representation"].size)]
      end

      def areas(layout, representations)
        bits = layout.region_bits.entries.find { _1.name == "%%REGION-REPRESENTATION-TYPE" }&.byte or
          raise LM::Error, "layout: no %%REGION-REPRESENTATION-TYPE field"
        raise LM::Error, "the representation dispatch is not #{bits.size} bits" unless representations == 1 << bits.size

        ["/* REGION-BITS' representation type (strata/layout.dl region_bits) */",
         define("REPRESENTATION_POS", bits.position), define("REPRESENTATION_SIZE", bits.size),
         "/* Area numbers (strata/layout.dl areas) */",
         *layout.areas.entries.map { area(_1) }]
      end

      # An area's number as LM_AREA_<name>; the name must make a C name.
      def area(entry)
        raise LM::Error, "area #{entry.name.inspect} is not a C name" unless entry.name.match?(/\A[A-Z][A-Z0-9-]*\z/)

        "#define LM_AREA_#{entry.name.tr("-", "_")} #{entry.number}"
      end

      def kind_values(sizes)
        leader_pos, leader_size = field(kind_entry(sizes, "leader")["length_field"])
        bignum = kind_entry(sizes, "bignum")
        big_pos, big_size = field(bignum["length_field"])
        ["/* The values of each size kind (strata/objects.dl objects_size and its parts) */",
         define("LIST_FORWARD_WORDS", kind_entry(sizes, "list")["forward_words"]),
         define("INSTANCE_SIZE_WORD", kind_entry(sizes, "instance").dig("size_word", "word")),
         define("FEF_LENGTH_WORD", kind_entry(sizes, "fef").dig("length_word", "word")),
         define("LEADER_LENGTH_POS", leader_pos), define("LEADER_LENGTH_SIZE", leader_size),
         define("BIGNUM_LENGTH_POS", big_pos), define("BIGNUM_LENGTH_SIZE", big_size),
         define("BIGNUM_PLUS", bignum["plus"])]
      end

      # The symbol's print-name and function-cell words, and the strings'
      # array type: the value of the array_types entry they name, which
      # packs four characters a word, since print names are read a byte at
      # a time.
      def symbol_and_strings(table)
        strings = table["strings"]
        cell = ->(name) { table.dig("symbol", "cells").find { _1["name"] == name }.fetch("word") }
        type = table.dig("array_types", "entries").find { _1["name"] == strings["array_type"] }
        ["/* The symbol layout and string packing (strata/objects.dl objects_symbol_words, objects_cell, objects_strings) */",
         define("SYMBOL_PRINT_NAME_WORD", cell.("print_name")),
         define("SYMBOL_FUNCTION_WORD", cell.("function")),
         define("STRING_ARRAY_TYPE", type["value"]), define("STRING_CHARS_PER_WORD", strings["elements_per_q"])]
      end

      def define(name, value) = "#define LM_OBJ_#{name} #{value}"

      def c_rule(rule) =
        "\t{ LM_OBJ_#{rule.kind.upcase}, #{rule.words}, #{rule.elements_per_q}, #{rule.boxed} },"

      def render(profile:, kinds:, defines:, rules:)
        enum = kinds.map { "\tLM_OBJ_#{_1.upcase}," }
        arrays = rules.map do |name, list|
          ["static const lm_obj_rule_t lm_obj_#{name}_rules[#{list.size}] = {", *list.map { c_rule(_1) }, "};"]
        end
        <<~C
          /* SPDX-License-Identifier: MIT */
          /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
          /* Generated by tools/gen-objects-table from profiles/#{profile}/strata/objects.dl and strata/layout.dl; do not edit. */
          /* Run `make generate` after changing the profile tables. */

          /*
           * The objects table as C data, for the object walker
           * (src/core/objects.c, lm/objects.h). Each size dispatch is an
           * array of rules indexed by its field: representation by the
           * region's representation type, list_words by a word's CDR code,
           * first_word by a structure's first word's data type, header_types
           * by the header type, array_types by the array type.
           */

          #ifndef LM_OBJECTS_TABLE_H
          #define LM_OBJECTS_TABLE_H

          #include <stdbool.h>
          #include <stdint.h>

          /* The size kinds; ILLEGAL is the microcode's ILLOP. */
          typedef enum lm_obj_kind {
          #{enum.join("\n")}
          \tLM_OBJ_KIND_COUNT
          } lm_obj_kind_t;

          /* words: a constant's or symbol's size; elements_per_q and boxed:
           * an array type's packing (n elements a word when positive, -n
           * words an element when negative). */
          typedef struct lm_obj_rule {
          \tlm_obj_kind_t kind;
          \tuint16_t      words;
          \tint8_t        elements_per_q;
          \tbool          boxed;
          } lm_obj_rule_t;

          #{defines.join("\n")}

          #{arrays.map { _1.join("\n") }.join("\n\n")}

          #endif
        C
      end
    end
  end
end
