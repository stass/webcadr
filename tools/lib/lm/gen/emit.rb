# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"

module LM
  module Gen
    # The table readers and C emitters the word-table, FEF-layout and
    # transport-table generators share (LM::Gen::WordTable, FefLayout,
    # TransportTable). Its public functions are exactly that shared set:
    # entries, find_field, fetch_field, find_note and heading read a
    # profile table; c_name, c_int, comment, field_block, check_unique and
    # render_block build the C text, field_defines a byte field's defines.
    # Everything else is private. c_name implements the naming rule
    # LM::Gen::WordTable states.
    module Emit
      WORD_BITS = 32
      # INT32_MIN is left out: its literal is not an int in C.
      INT32 = (-(2**31) + 1..(2**31) - 1)
      LISP_NAME = /\A%{0,2}([A-Z][A-Z0-9]*(?:-[A-Z0-9]+)*)\z/
      PROFILE_NAME = /\A[A-Za-z0-9_-][A-Za-z0-9._-]*\z/

      Field = Data.define(:name, :position, :size)
      # One #define, with an optional comment line (the entry's status).
      Define = Data.define(:name, :value, :note)
      # A static array of type c_type with size entries, filled from rows.
      Table = Data.define(:name, :c_type, :size, :rows)
      Row = Data.define(:index, :value, :note)
      # A group of items under one comment; note, if any, applies to them all.
      Block = Data.define(:comment, :note, :items)

      extend self

      def entries(section, key)
        case section
        in {entries: [Hash, *] => list} if list.all?(Hash) then list
        else raise LM::Error, "#{key}: no entries, or an entry that is not an object"
        end
      end

      def fetch_field(fields, name) =
        fields.fetch(name) { raise LM::Error, "the table defines no #{name}" }

      # The entry as a Field when it is a byte specifier (its name starts
      # with %%), nil when it is a plain value.
      def find_field(entry)
        return nil unless entry[:name].to_s.start_with?("%%")

        case entry
        in {name: String => name, value: Integer => value, position: Integer => position, size: Integer => size}
          raise LM::Error, "#{name}: value #{value} is not position*64+size" unless value == position * 64 + size
          raise LM::Error, "#{name}: does not fit in a #{WORD_BITS}-bit word" unless size.positive? && !position.negative? && position + size <= WORD_BITS

          Field.new(name:, position:, size:)
        else
          raise LM::Error, "malformed byte specifier #{entry[:name].inspect}"
        end
      end

      def field_block(section, key)
        defines = entries(section, key).flat_map do |entry|
          note = find_note(entry)
          field = find_field(entry)
          next field_defines(field, note) if field

          case entry
          in {name: String => name, value: Integer => value} if INT32.cover?(value)
            [Define.new(name: c_name(name), value: c_int(value), note:)]
          else
            raise LM::Error, "#{key}: malformed value #{entry[:name].inspect}"
          end
        end
        Block.new(comment: "#{heading(section)}.", note: nil, items: defines)
      end

      # Rejects names that repeat or that take the word table's include
      # guard, LM_WORD_TABLE_H.
      def check_unique(blocks)
        names = blocks.flat_map(&:items).map(&:name) + %w[LM_WORD_TABLE_H]
        duplicates = names.tally.select { _2 > 1 }.keys
        raise LM::Error, "names collide in C: #{duplicates.join(", ")}" unless duplicates.empty?
      end

      def c_name(name)
        match = LISP_NAME.match(name.to_s)
        raise LM::Error, "#{name.inspect} does not make a C identifier" unless match

        "LM_#{match[1].tr("-", "_")}"
      end

      def c_int(value) = value.negative? ? "(#{value})" : value.to_s

      # The entry's status as comment text, nil when it has none (read
      # directly from the source).
      def find_note(entry)
        case entry
        in {status: "unverified", confirm: String => confirm}
          "UNVERIFIED; confirm: #{confirm}"
        in {status: "derived", rule: String => rule, confirm: String => confirm}
          "derived: #{rule}; confirm: #{confirm}"
        in {status: status}
          raise LM::Error, "#{entry[:name] || "entry"}: malformed status #{status.inspect}"
        else
          nil
        end
      end

      def heading(section)
        case section
        in {list: String => list, citation: {file: String => file, line: Integer => line}}
          "#{list} (#{file}:#{line})"
        else
          raise LM::Error, "section without list name or citation"
        end
      end

      def comment(text)
        raise LM::Error, "text unfit for a C comment: #{text.inspect}" unless text.match?(/\A[ -~]*\z/) && !text.match?(%r{/\*|\*/})

        "/* #{text} */"
      end

      def render_block(block) =
        [comment(block.comment), *(block.note && comment(block.note)), *block.items.flat_map { render_item(_1) }].join("\n")

      # The _POS, _SIZE and _MASK defines of a byte field.
      def field_defines(field, note)
        base = c_name(field.name)
        mask = ((1 << field.size) - 1) << field.position
        [Define.new(name: "#{base}_POS", value: field.position.to_s, note:),
         Define.new(name: "#{base}_SIZE", value: field.size.to_s, note:),
         Define.new(name: "#{base}_MASK", value: format("0x%08xu", mask), note:)]
      end

      private

      def render_item(item)
        case item
        in Define[name:, value:, note:]
          [*(note && comment(note)), "#define #{name} #{value}"]
        in Table[name:, c_type:, size:, rows:]
          ["static const #{c_type} #{name}[#{size}] = {",
           *rows.flat_map { [*(_1.note && "\t#{comment(_1.note)}"), "\t[#{_1.index}] = #{_1.value},"] },
           "};"]
        end
      end
    end
  end
end
