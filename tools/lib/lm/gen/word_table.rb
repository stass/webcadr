# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"
require_relative "emit"

module LM
  module Gen
    # Turns a profile's word table (profiles/*/word.json, parsed with
    # symbolized keys) into the C header include/lm/word_table.h.
    #
    # Naming rule: a table name becomes LM_ followed by the name without its
    # leading % signs, with each - written _ (%%Q-CDR-CODE gives LM_Q_CDR_CODE,
    # DTP-FIX gives LM_DTP_FIX). A name that does not make a C identifier that
    # way is rejected, and so is any table whose names collide once converted.
    #
    # The table is validated before anything is written: every section is
    # known, enumerated codes run 0, 1, 2... and fit their field, byte
    # specifiers agree with their PPSS value and fit in 32 bits, the CDR-code,
    # data-type and pointer fields tile the word, the fields of each header
    # layout are disjoint and lie in the pointer field, and the fixnum range is
    # the one its bit count gives.
    module WordTable
      # Enumerated sections, the field their codes are stored in, and the
      # name of the generated count.
      Enum = Data.define(:section, :field, :count)
      ENUMS = [
        Enum.new(section: :data_types, field: "%%Q-DATA-TYPE", count: "LM_DATA_TYPE_COUNT"),
        Enum.new(section: :cdr_codes, field: "%%Q-CDR-CODE", count: "LM_CDR_CODE_COUNT"),
        Enum.new(section: :header_types, field: "%%HEADER-TYPE-FIELD", count: "LM_HEADER_TYPE_COUNT"),
        Enum.new(section: :array_types, field: "%%ARRAY-TYPE-FIELD", count: "LM_ARRAY_TYPE_COUNT")
      ].freeze

      # Sections of byte specifiers and plain values.
      FIELD_SECTIONS = %i[q_fields header_fields array_fields array_leader_fields array_misc].freeze

      # Sections each describing the pointer field of a header word, whose
      # fields must not overlap. q_fields is not one: it also holds views
      # (%%Q-TYPED-POINTER) and the layouts of characters and keyboard codes.
      HEADER_SECTIONS = %i[header_fields array_fields array_leader_fields].freeze

      # The fields that partition a word.
      WORD_FIELDS = %w[%%Q-CDR-CODE %%Q-DATA-TYPE %%Q-POINTER].freeze

      # Per-array-type tables. Each is indexed by every code the array-type
      # field can hold, so any header's type indexes it in bounds.
      ARRAY_TYPE_FIELD = "%%ARRAY-TYPE-FIELD"
      Element = Data.define(:section, :array, :c_type, :values, :nullable)
      ELEMENTS = [
        Element.new(section: :array_elements_per_q, array: "lm_array_elements_per_q",
                    c_type: "int8_t", values: (-128..127), nullable: false),
        Element.new(section: :array_bits_per_element, array: "lm_array_bits_per_element",
                    c_type: "uint8_t", values: (1..32), nullable: true)
      ].freeze

      SECTIONS = [:table, :archive, *ENUMS.map(&:section), *FIELD_SECTIONS, :fixnum,
                  *ELEMENTS.map(&:section)].freeze

      WORD_BITS = Emit::WORD_BITS
      Define = Emit::Define
      Block = Emit::Block
      Table = Emit::Table
      Row = Emit::Row

      extend self

      def call(table, profile:)
        check_sections(table)
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(Emit::PROFILE_NAME)

        by_section = FIELD_SECTIONS.to_h { |key| [key, Emit.entries(table.fetch(key), key).filter_map { Emit.find_field(_1) }] }
        fields = by_section.values.flatten.to_h { [_1.name, _1] }
        pointer = check_word_layout(fields)
        HEADER_SECTIONS.each { check_header_layout(_1, by_section.fetch(_1), pointer:) }
        blocks = [
          *ENUMS.map { enum_block(table.fetch(_1.section), enum: _1, fields:) },
          *FIELD_SECTIONS.map { Emit.field_block(table.fetch(_1), _1) },
          fixnum_block(table.fetch(:fixnum), fields:),
          *ELEMENTS.map { element_block(table.fetch(_1.section), element: _1, types: table.fetch(:array_types), fields:) }
        ]
        Emit.check_unique(blocks)
        render(profile:, blocks:, source: "word.json")
      end

      # The count each enumeration defines, by its list id.
      COUNTS = { word_data_types: "LM_DATA_TYPE_COUNT", word_cdr_codes: "LM_CDR_CODE_COUNT",
                 word_header_types: "LM_HEADER_TYPE_COUNT", word_array_types: "LM_ARRAY_TYPE_COUNT" }.freeze
      # The lists of names with values, in the order the header gives them.
      CONSTANT_LISTS = %i[word_q_fields word_header_fields word_array_fields word_array_leader_fields
                          word_array_misc].freeze
      # The C table of each per-array-type list.
      PerType = Data.define(:list, :array, :c_type)
      PER_TYPE = [PerType.new(list: :word_array_elements_per_q, array: "lm_array_elements_per_q", c_type: "int8_t"),
                  PerType.new(list: :word_array_bits_per_element, array: "lm_array_bits_per_element", c_type: "uint8_t")].freeze

      # The header of the word table loaded by LM::Word.load, whose rules have
      # checked its numbering, layouts and ranges. What is checked here is
      # what C needs: names that make distinct identifiers and plain values
      # that fit an int.
      def generate(model, profile:)
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(Emit::PROFILE_NAME)

        blocks = [*COUNTS.map { |id, count| codes_block(model.list(id), count:) },
                  *CONSTANT_LISTS.map { constants_block(model.list(_1)) },
                  range_block(model.fixnum),
                  *PER_TYPE.map { per_type_block(model.list(_1.list), table: _1) }]
        Emit.check_unique(blocks)
        render(profile:, blocks:, source: "word.dl")
      end

      private

      def check_sections(table)
        raise LM::Error, "not a word table" unless table.is_a?(Hash) && table[:table] == "word"

        unknown = table.keys - SECTIONS
        missing = SECTIONS - table.keys
        raise LM::Error, "unknown sections: #{unknown.join(", ")}" unless unknown.empty?
        raise LM::Error, "missing sections: #{missing.join(", ")}" unless missing.empty?
      end


      # Returns the pointer field.
      def check_word_layout(fields)
        layout = WORD_FIELDS.map { Emit.fetch_field(fields, _1) }
        check_disjoint(:q_fields, layout)
        width = layout.sum(&:size)
        raise LM::Error, "#{WORD_FIELDS.join(", ")} are #{width} bits wide, not #{WORD_BITS}" unless width == WORD_BITS

        layout.last
      end

      def check_header_layout(key, fields, pointer:)
        check_disjoint(key, fields)
        outside = fields.find { _1.position < pointer.position || _1.position + _1.size > pointer.position + pointer.size }
        raise LM::Error, "#{key}: #{outside.name} is not inside #{pointer.name}" if outside
      end

      def check_disjoint(key, fields)
        fields.combination(2).each do |a, b|
          next if a.position + a.size <= b.position || b.position + b.size <= a.position

          raise LM::Error, "#{key}: #{a.name} and #{b.name} overlap"
        end
      end

      def enum_block(section, enum:, fields:)
        list = Emit.entries(section, enum.section)
        field = Emit.fetch_field(fields, enum.field)
        shift = case section
                in {assignment: {shift: Integer => s}} if (0...WORD_BITS).cover?(s) then s
                else raise LM::Error, "#{enum.section}: no assignment shift below #{WORD_BITS}"
                end
        raise LM::Error, "#{enum.section}: #{list.size} codes do not fit #{enum.field}" if list.size > 2**field.size

        defines = list.each_with_index.map do |entry, index|
          case entry
          in {name: String => name, code: ^index, value: Integer => value} if value == index << shift
            Define.new(name: Emit.c_name(name), value: index.to_s, note: Emit.find_note(entry))
          else
            raise LM::Error, "#{enum.section}: entry #{index} (#{entry[:name].inspect}) is not code #{index} with value #{index << shift}"
          end
        end
        Block.new(comment: "#{Emit.heading(section)}: the codes of #{enum.field}.", note: nil,
                  items: [*defines, Define.new(name: enum.count, value: list.size.to_s, note: nil)])
      end


      # The fixnum range must be the two's-complement range of the pointer
      # field, whose top bit is the sign bit.
      def fixnum_block(fixnum, fields:)
        pointer = Emit.fetch_field(fields, "%%Q-POINTER")
        sign = Emit.fetch_field(fields, "%%Q-BOXED-SIGN-BIT")
        case fixnum
        in {bits: Integer => bits, min: Integer => min, max: Integer => max}
          raise LM::Error, "fixnum: #{bits} bits, but %%Q-POINTER has #{pointer.size}" unless bits == pointer.size
          raise LM::Error, "fixnum: %%Q-BOXED-SIGN-BIT is not the top bit of %%Q-POINTER" unless sign.size == 1 && sign.position == pointer.position + pointer.size - 1
          raise LM::Error, "fixnum: range #{min}..#{max} is not the #{bits}-bit range" unless min == -(2**(bits - 1)) && max == 2**(bits - 1) - 1
        else
          raise LM::Error, "fixnum: malformed"
        end

        Block.new(comment: "The fixnum range.", note: Emit.find_note(fixnum),
                  items: [Define.new(name: "LM_FIXNUM_BITS", value: bits.to_s, note: nil),
                          Define.new(name: "LM_FIXNUM_MIN", value: Emit.c_int(min), note: nil),
                          Define.new(name: "LM_FIXNUM_MAX", value: Emit.c_int(max), note: nil)])
      end

      def element_block(section, element:, types:, fields:)
        codes = types[:entries].to_h { [_1[:name], Emit.c_name(_1[:name])] }
        rows = Emit.entries(section, element.section).map do |entry|
          case entry
          in {name: String => name, value: nil} if element.nullable && codes.key?(name)
            Row.new(index: codes[name], value: "0", note: Emit.find_note(entry))
          in {name: String => name, value: Integer => value} if element.values.cover?(value) && !value.zero? && codes.key?(name)
            Row.new(index: codes[name], value: value.to_s, note: Emit.find_note(entry))
          else
            raise LM::Error, "#{element.section}: bad entry #{entry[:name].inspect}"
          end
        end
        duplicates = rows.map(&:index).tally.select { _2 > 1 }.keys
        raise LM::Error, "#{element.section}: duplicate entries #{duplicates.join(", ")}" unless duplicates.empty?

        size = "1u << #{Emit.c_name(Emit.fetch_field(fields, ARRAY_TYPE_FIELD).name)}_SIZE"
        Block.new(comment: "#{Emit.heading(section)}, by array type code; 0 where the table has null or no entry.",
                  note: nil, items: [Table.new(name: element.array, c_type: element.c_type, size:, rows:)])
      end


      def codes_block(enumeration, count:)
        defines = enumeration.names.each_with_index.map { |name, code| Define.new(name: Emit.c_name(name), value: code.to_s, note: nil) }
        Block.new(comment: "#{enumeration.list.heading}: the codes of #{enumeration.field}.", note: nil,
                  items: [*defines, Define.new(name: count, value: enumeration.names.size.to_s, note: nil)])
      end

      def constants_block(constants)
        defines = constants.entries.flat_map do |entry|
          case entry
          in LM::Word::Field then Emit.field_defines(entry, nil)
          in LM::Word::Value[name:, value:] if Emit::INT32.cover?(value)
            [Define.new(name: Emit.c_name(name), value: Emit.c_int(value), note: nil)]
          else raise LM::Error, "#{entry.name}: #{entry.value} is not a C int"
          end
        end
        Block.new(comment: "#{constants.list.heading}.", note: nil, items: defines)
      end

      def range_block(fixnum)
        Block.new(comment: "The fixnum range.", note: "derived: #{fixnum.rule}; confirm: #{fixnum.confirm}",
                  items: [Define.new(name: "LM_FIXNUM_BITS", value: fixnum.bits.to_s, note: nil),
                          Define.new(name: "LM_FIXNUM_MIN", value: Emit.c_int(fixnum.min), note: nil),
                          Define.new(name: "LM_FIXNUM_MAX", value: Emit.c_int(fixnum.max), note: nil)])
      end

      # A table indexed by every code the array-type field holds, so any
      # header's type indexes it in bounds; 0 where the list gives NIL.
      def per_type_block(values, table:)
        rows = values.values.map { |name, value| Row.new(index: Emit.c_name(name), value: (value || 0).to_s, note: nil) }
        Block.new(comment: "#{values.list.heading}, by array type code; 0 where the table has null or no entry.", note: nil,
                  items: [Table.new(name: table.array, c_type: table.c_type, size: "1u << #{Emit.c_name(ARRAY_TYPE_FIELD)}_SIZE",
                                    rows:)])
      end

      def render(profile:, blocks:, source:)
        <<~C
          /* SPDX-License-Identifier: MIT */
          /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
          /* Generated by tools/gen-word-table from profiles/#{profile}/#{source}; do not edit. */
          /* Run `make generate` after changing the profile tables. */

          /*
           * The word table as C constants. A table name becomes LM_ followed by
           * the name without its leading % signs, with each - written _. An
           * enumerated name holds its code, the number its field stores. A byte
           * specifier %%X gives LM_X_POS, LM_X_SIZE and LM_X_MASK (the field's
           * bits in place). An entry the table derives or leaves unverified has
           * a comment giving its status and the experiment that confirms it;
           * grep for UNVERIFIED to list the values still awaiting evidence.
           */

          #ifndef LM_WORD_TABLE_H
          #define LM_WORD_TABLE_H

          #include <stdint.h>

          #{blocks.map { Emit.render_block(_1) }.join("\n\n")}

          #endif
        C
      end
    end
  end
end
