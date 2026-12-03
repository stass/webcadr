# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"

module LM
  module Gen
    # Turns a profile's objects table (profiles/*/objects.json), with the
    # region-bits fields and area numbers of its layout table
    # (layout.json), into include/lm/objects_table.h: the C data the core's
    # object walker (src/core/objects.c) reads.
    #
    # Each size dispatch becomes an array of lm_obj_rule_t indexed by the
    # dispatched field: the size kind its entry reaches, and the values that
    # kind needs (a constant's or symbol's words, an array type's elements
    # per word and boxedness). The kinds are the closed set KINDS, the
    # cases src/core/objects.c implements; a dispatch reaching a kind that
    # is not among its own (DISPATCH_KINDS), a kind without the values it
    # needs, or any other shape the walker cannot follow is refused here.
    module ObjectsTable
      # The size kinds of objects.json's `sizes`, and `illegal`.
      KINDS = %w[illegal list structure continue end symbol header header_forward body_forward
                 array instance fef leader constant bignum elements].freeze

      # Each dispatch's field, and the kinds its entries may reach.
      DISPATCH_KINDS = {
        representation: %w[list structure],
        list_words: %w[continue end],
        first_word: %w[symbol header header_forward body_forward array instance],
        header_types: %w[fef leader constant bignum],
        array_types: %w[elements]
      }.freeze

      Rule = Data.define(:kind, :words, :elements_per_q, :boxed)

      extend self

      def call(objects, layout, profile:)
        raise LM::Error, "not an objects table" unless objects in {table: "objects"}
        raise LM::Error, "not a layout table" unless layout in {table: "layout"}

        sizes = size_entries(objects)
        rules = DISPATCH_KINDS.to_h { |name, kinds| [name, dispatch(objects, name:, kinds:, sizes:)] }
        render(profile:, defines: constants(objects, layout:, sizes:, rules:), rules:)
      end

      private

      # The sizes entries by [dispatch, target]; a `return` has target nil.
      def size_entries(objects)
        entries = objects.dig(:sizes, :entries)
        raise LM::Error, "sizes has no entries" unless entries.is_a?(Array)

        entries.each_with_object({}) do |e, by|
          raise LM::Error, "size entry #{e.inspect}: kind #{e[:kind].inspect} is not one the walker implements" unless
            KINDS.include?(e[:kind]) && e[:kind] != "illegal"

          key = [e[:dispatch], e[:target]]
          raise LM::Error, "two size entries for #{key.inspect}" if by.key?(key)

          by[key] = e
        end
      end

      def dispatch(objects, name:, kinds:, sizes:)
        table = objects[name]
        raise LM::Error, "#{name}: no dispatch" unless table in {dispatch: String, bits: 1..8 => bits, entries: Array}

        entries = table[:entries]
        raise LM::Error, "#{name}: #{entries.size} entries for #{bits} bits" unless entries.size == 1 << bits

        entries.each_with_index.map do |e, i|
          raise LM::Error, "#{name}: entry #{i} has value #{e[:value].inspect}" unless e[:value] == i

          rule(e, name:, kinds:, size: sizes[[table[:dispatch], e[:target]]])
        end
      end

      def rule(entry, name:, kinds:, size:)
        return Rule.new(kind: "illegal", words: 0, elements_per_q: 0, boxed: false) if entry[:action] == "illegal"

        where = "#{name} #{entry[:value]} (#{entry[:name].inspect})"
        raise LM::Error, "#{where}: action #{entry[:action].inspect}" unless %w[go return].include?(entry[:action])
        raise LM::Error, "#{where}: no size entry for its target" if size.nil?
        raise LM::Error, "#{where}: kind #{size[:kind]} is not one of #{kinds}" unless kinds.include?(size[:kind])

        case size[:kind]
        when "symbol" then Rule.new(kind: "symbol", words: positive(size[:words], where), elements_per_q: 0, boxed: true)
        when "constant" then constant(size, where)
        when "elements" then elements(entry, where)
        else Rule.new(kind: size[:kind], words: 0, elements_per_q: 0, boxed: false)
        end
      end

      def constant(size, where)
        boxed = size.fetch(:boxed, 0)
        unboxed = size.fetch(:unboxed, 0)
        raise LM::Error, "#{where}: constant words #{boxed.inspect} #{unboxed.inspect}" unless
          [boxed, unboxed].all? { _1.is_a?(Integer) && _1 >= 0 } && (boxed + unboxed).between?(1, 0xffff)

        Rule.new(kind: "constant", words: boxed + unboxed, elements_per_q: 0, boxed: unboxed.zero?)
      end

      # An array type's data words: n elements per word (rounded up) when
      # n is positive, -n words per element when negative.
      def elements(entry, where)
        n = entry[:elements_per_q]
        raise LM::Error, "#{where}: elements_per_q #{n.inspect}" unless n.is_a?(Integer) && n.nonzero? && n.between?(-32, 32)
        raise LM::Error, "#{where}: words #{entry[:words].inspect}" unless %w[boxed unboxed].include?(entry[:words])

        Rule.new(kind: "elements", words: 0, elements_per_q: n, boxed: entry[:words] == "boxed")
      end

      def positive(value, where)
        raise LM::Error, "#{where}: #{value.inspect} is not a positive word count" unless
          value.is_a?(Integer) && value.between?(1, 0xffff)

        value
      end

      def field(value, where)
        case value
        in {position: Integer => pos, size: Integer => size} if size.between?(1, 32) && pos.between?(0, 32 - size)
          [pos, size]
        else raise LM::Error, "#{where}: #{value.inspect} is not a field of a word"
        end
      end

      def kind_entry(sizes, kind)
        found = sizes.values.select { _1[:kind] == kind }
        raise LM::Error, "no single size entry of kind #{kind}" unless found.size == 1

        found.first
      end

      # The #define lines: region lists, region bits, areas, each kind's
      # values, the symbol and string layout and the number fields.
      def constants(objects, layout:, sizes:, rules:)
        [*region_lists(objects[:region_lists], rules), *areas(layout, rules[:representation].size),
         *kind_values(sizes), *symbol_and_strings(objects, rules), *numbers(objects[:numbers])]
      end

      # The bignum and flonum fields and constants (objects.json numbers):
      # LM_OBJ_NUM_<NAME>_POS and _SIZE for a field, LM_OBJ_NUM_<NAME> for a
      # constant.
      def numbers(numbers)
        raise LM::Error, "objects: no numbers" unless numbers in {fields: Array, constants: Array}

        ["/* Number fields and constants (objects.json numbers) */",
         *numbers[:fields].flat_map { number_field(_1) }, *numbers[:constants].map { number_constant(_1) }]
      end

      def number_field(entry)
        raise LM::Error, "numbers field #{entry.inspect}" unless
          entry in {name: String => name, position: 0..31 => pos, size: 1..32 => size}

        [define("NUM_#{c_name(name)}_POS", pos), define("NUM_#{c_name(name)}_SIZE", size)]
      end

      def number_constant(entry)
        raise LM::Error, "numbers constant #{entry.inspect}" unless
          entry in {name: String => name, value: Integer => value}

        define("NUM_#{c_name(name)}", value)
      end

      def c_name(name) = name.tr("-", "_")

      def region_lists(lists, rules)
        raise LM::Error, "region_lists: not the two tables" unless
          lists in {area_table: {area: Integer => area}, thread_table: {area: Integer => thread}}

        end_pos, end_size = field(lists[:end_bit], "region_lists end_bit")
        raise LM::Error, "region_lists: the end bit is #{end_size} bits" unless end_size == 1

        num_pos, num_size = field(lists[:number], "region_lists number")
        ["/* Region lists: the two tables are fixed areas, and fixed area i is region i */",
         define("AREA_TABLE_AREA", area), define("THREAD_TABLE_AREA", thread),
         define("CHAIN_END_POS", end_pos), define("CHAIN_END_SIZE", end_size),
         define("CHAIN_NUMBER_POS", num_pos), define("CHAIN_NUMBER_SIZE", num_size),
         define("REPRESENTATIONS", rules[:representation].size)]
      end

      def areas(layout, representations)
        bits = Array(layout.dig(:region_bits, :entries)).find { _1[:name] == "%%REGION-REPRESENTATION-TYPE" }
        pos, size = field(bits, "%%REGION-REPRESENTATION-TYPE")
        raise LM::Error, "the representation dispatch is not #{size} bits" unless representations == 1 << size
        list = layout.dig(:areas, :entries)
        raise LM::Error, "layout: no areas" unless list.is_a?(Array) && !list.empty?

        ["/* REGION-BITS' representation type (layout.json region_bits) */",
         define("REPRESENTATION_POS", pos), define("REPRESENTATION_SIZE", size),
         "/* Area numbers (layout.json areas) */",
         *list.map { area(_1) }]
      end

      def area(entry)
        case entry
        in {name: /\A[A-Z][A-Z0-9-]*\z/ => name, number: Integer => number} if number.between?(0, 255)
          "#define LM_AREA_#{name.tr("-", "_")} #{number}"
        else raise LM::Error, "area #{entry.inspect}"
        end
      end

      def kind_values(sizes)
        list = kind_entry(sizes, "list")
        instance = kind_entry(sizes, "instance")
        fef = kind_entry(sizes, "fef")
        leader = kind_entry(sizes, "leader")
        bignum = kind_entry(sizes, "bignum")
        leader_pos, leader_size = field(leader[:length_field], "leader length_field")
        big_pos, big_size = field(bignum[:length_field], "bignum length_field")
        plus = bignum[:plus]
        raise LM::Error, "bignum plus #{plus.inspect}" unless plus.is_a?(Integer) && plus.between?(1, 0xffff)

        ["/* The values of each size kind (objects.json sizes) */",
         define("LIST_FORWARD_WORDS", positive(list[:forward_words], "list forward_words")),
         define("INSTANCE_SIZE_WORD", positive(instance.dig(:size_word, :word), "instance size_word")),
         define("FEF_LENGTH_WORD", positive(fef.dig(:length_word, :word), "fef length_word")),
         define("LEADER_LENGTH_POS", leader_pos), define("LEADER_LENGTH_SIZE", leader_size),
         define("BIGNUM_LENGTH_POS", big_pos), define("BIGNUM_LENGTH_SIZE", big_size),
         define("BIGNUM_PLUS", plus)]
      end

      def symbol_and_strings(objects, rules)
        symbol = objects[:symbol]
        words = rules[:first_word].find { _1.kind == "symbol" }&.words
        raise LM::Error, "symbol words #{symbol&.dig(:words).inspect} differ from the size rule's #{words.inspect}" unless
          symbol in {words: ^words, cells: Array}

        pname = symbol[:cells].find { _1[:name] == "print_name" }&.dig(:word)
        raise LM::Error, "symbol: print_name word #{pname.inspect}" unless pname.is_a?(Integer) && pname.between?(0, words - 1)

        ["/* The symbol layout and string packing (objects.json symbol, strings) */",
         define("SYMBOL_PRINT_NAME_WORD", pname), *string(objects[:strings], array_types: objects[:array_types], rules:)]
      end

      # Print names are read a byte at a time, so a string must pack whole
      # bytes from the least significant one: elements_per_q 4.
      def string(strings, array_types:, rules:)
        type = array_types[:entries].index { _1[:name] == strings&.dig(:array_type) }
        per = strings&.dig(:elements_per_q)
        raise LM::Error, "strings: array type #{strings&.dig(:array_type).inspect}" if type.nil?
        raise LM::Error, "strings: elements_per_q #{per.inspect} is not 4 bytes a word" unless
          per == 4 && rules[:array_types][type].elements_per_q == per

        [define("STRING_ARRAY_TYPE", type), define("STRING_CHARS_PER_WORD", per)]
      end

      def define(name, value) = "#define LM_OBJ_#{name} #{value}"

      def c_rule(rule) =
        "\t{ LM_OBJ_#{rule.kind.upcase}, #{rule.words}, #{rule.elements_per_q}, #{rule.boxed} },"

      def render(profile:, defines:, rules:)
        kinds = KINDS.map { "\tLM_OBJ_#{_1.upcase}," }
        arrays = rules.map do |name, list|
          ["static const lm_obj_rule_t lm_obj_#{name}_rules[#{list.size}] = {", *list.map { c_rule(_1) }, "};"]
        end
        <<~C
          /* SPDX-License-Identifier: MIT */
          /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
          /* Generated by tools/gen-objects-table from profiles/#{profile}/objects.json and layout.json; do not edit. */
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
          #{kinds.join("\n")}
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
