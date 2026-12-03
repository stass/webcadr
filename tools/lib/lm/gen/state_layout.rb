# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"
require_relative "emit"

module LM
  module Gen
    # Turns a profile's state table (profiles/*/state.json), parsed with
    # symbolized keys, into the C header include/lm/state_layout.h: the
    # register facts the loader reads (M-AP's M-memory index, the PDL
    # buffer's size), and the A-memory index sets of docs/state-contract.md
    # sections 1 and 5 as ranges, which the A-memory window and lm compare
    # read:
    #
    # * the window set, the words the guest names: Lisp-visible, plus the
    #   Lisp-named words the runtime keeps but never writes;
    # * the compared set, the Lisp-visible and device-model words, which
    #   include the X2 words; a comparison tests X2 first;
    # * the X2 words, X1's word and bit, and the X3 physical words;
    # * each named word's index, LM_AM_ and its ucadr.sym name in C form
    #   (A-V-NIL is LM_AM_A_V_NIL, M-FLAGS LM_AM_M_FLAGS), one define per
    #   name, so code names a word as the sources do.
    #
    # Every other A-memory word is X5's. Indexes below the M-memory size
    # are the M words (the table's shadow rule), so the M entries join the
    # A entries by address.
    module StateLayout
      Define = Emit::Define
      Block = Emit::Block
      Table = Emit::Table
      Row = Emit::Row

      SETS = %w[lisp_visible hidden device_model derived not_modelled].freeze
      COMPARED = %w[lisp_visible device_model].freeze
      EXCLUSIONS = %w[X2 X5].freeze
      # The physical word limit X3 may name (the 24-bit physical address).
      PHYSICAL_LIMIT = 1 << 24
      # Bounds that keep the emitted values in their C types: A-memory
      # indexes are uint16_t, M-memory indexes lie below the A-memory words
      # that shadow them, and the PDL buffer size is an index range.
      A_SIZE_LIMIT = 1 << 16
      M_WORDS_LIMIT = 1 << 8
      PDL_LIMIT = 1 << 16

      # One A-memory word, flattened from a word or block entry.
      Word = Data.define(:address, :name, :set, :exclusion, :lisp_named)

      extend self

      def call(state:, profile:)
        raise LM::Error, "not a state table" unless state.is_a?(Hash) && state[:table] == "state"
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(Emit::PROFILE_NAME)

        words = a_words(state)
        blocks = [register_block(section(state, :registers), m_size: section(state, :m_memory)[:size]),
                  x1_block(section(state, :registers), words:),
                  x3_block(section(state, :memory_exclusions)),
                  range_block(words.select { _1.set == "lisp_visible" || _1.lisp_named }, "WINDOW_A",
                              "The A-memory window's words: Lisp-visible and Lisp-named (contract 1.1-1.2)."),
                  range_block(words.select { COMPARED.include?(_1.set) }, "COMPARED_A",
                              "Compared AMEM words: Lisp-visible and device-model (contract 1.1-1.2); " \
                              "X2 is tested first; every other word outside is X5's."),
                  x2_block(words.select { _1.exclusion == "X2" }),
                  names_block(state)]
        Emit.check_unique(blocks + [Block.new(comment: "", note: nil,
                                              items: [Define.new(name: "LM_STATE_LAYOUT_H", value: "", note: nil)])])
        render(profile:, blocks:)
      end

      private

      def section(table, key) =
        table.fetch(key) { raise LM::Error, "missing section #{key}" }
             .then { _1.is_a?(Hash) ? _1 : raise(LM::Error, "#{key}: not an object") }

      # Every A-memory word, in address order, exactly once: the M entries
      # (through the shadow) then the A entries, words and blocks.
      def a_words(state)
        a = section(state, :a_memory)
        m = section(state, :m_memory)
        size = a[:size]
        raise LM::Error, "a_memory: size is not 1 to #{A_SIZE_LIMIT}" unless size.is_a?(Integer) && (1..A_SIZE_LIMIT).cover?(size)

        words = [m, a].flat_map { |memory| Emit.entries(memory, :entries).flat_map { expand(_1) } }
        raise LM::Error, "a_memory: words are not 0 to #{size - 1} once each" unless words.map(&:address) == (0...size).to_a

        words
      end

      def expand(entry)
        set, exclusion = entry.values_at(:set, :exclusion)
        raise LM::Error, "#{label(entry)}: set #{set.inspect}" unless SETS.include?(set)
        raise LM::Error, "#{label(entry)}: exclusion #{exclusion.inspect}" unless exclusion.nil? || EXCLUSIONS.include?(exclusion)
        raise LM::Error, "#{label(entry)}: X5 on a compared word, or none on another" unless
          (exclusion == "X5") == !COMPARED.include?(set) || exclusion == "X2"

        lisp_named = entry[:lisp_named] == true
        case entry
        in {address: Integer => address, names: [{name: String => name}, *]}
          [Word.new(address:, name:, set:, exclusion:, lisp_named:)]
        in {first: Integer => first, last: Integer => last, what: String => what} if first <= last
          (first..last).map { Word.new(address: _1, name: what, set:, exclusion:, lisp_named:) }
        else
          raise LM::Error, "#{label(entry)}: malformed entry"
        end
      end

      def label(entry) = entry.dig(:names, 0, :name) || entry[:what] || "entry"

      def register_block(registers, m_size:)
        m_ap = registers[:m_ap]
        pdl = registers[:pdl_buffer_words]
        case m_ap
        in {name: "M-AP", memory: "M-MEM", value: Integer => ap} if m_size.is_a?(Integer) && (0...m_size).cover?(ap)
        else raise LM::Error, "m_ap: not an M-memory index"
        end
        case pdl
        in {value: Integer => words} if (1..PDL_LIMIT).cover?(words) && (words & (words - 1)).zero?
        else raise LM::Error, "pdl_buffer_words: not a power of two"
        end

        Block.new(comment: "M-AP's M-memory index (#{cite(m_ap)}) and the PDL buffer's words (#{pdl[:constant]}, " \
                           "#{cite(pdl)}).",
                  note: nil,
                  items: [Define.new(name: "LM_M_MEM_AP", value: octal(m_ap[:value]), note: nil),
                          Define.new(name: "LM_PDL_BUFFER_WORDS", value: "#{pdl[:value]}u", note: nil)])
      end

      def x1_block(registers, words:)
        x1 = registers[:x1]
        word, position = case x1
                         in {exclusion: "X1", word: {value: Integer => word}, position: Integer => position} if
                           (0...Emit::WORD_BITS).cover?(position) && (0...M_WORDS_LIMIT).cover?(word) &&
                           words[word]&.set == "lisp_visible"
                           [word, position]
                         else raise LM::Error, "x1: not a bit of a Lisp-visible word"
                         end

        Block.new(comment: "X1: bit #{x1[:field].to_s.delete_prefix("%%")} of #{x1.dig(:word, :name)} " \
                           "(#{cite(x1)}).",
                  note: nil,
                  items: [Define.new(name: "LM_STATE_X1_WORD", value: octal(word), note: nil),
                          Define.new(name: "LM_STATE_X1_MASK", value: format("0x%08xu", 1 << position), note: nil)])
      end

      # X3 is one range of physical words; a table with another X3 entry
      # is refused, since the header and the comparison hold one range.
      def x3_block(exclusions)
        x3, *more = Emit.entries(exclusions, :memory_exclusions).select { _1[:exclusion] == "X3" }
        raise LM::Error, "memory_exclusions: more than one X3 range" unless more.empty?

        first, last = case x3
                      in {first: Integer => first, last: Integer => last, what: String} if
                        first <= last && (0...PHYSICAL_LIMIT).cover?(first) && last < PHYSICAL_LIMIT
                        [first, last]
                      else raise LM::Error, "memory_exclusions: no well-formed X3"
                      end

        Block.new(comment: "X3: #{x3[:what]} (#{cite(x3)}), physical words.",
                  note: nil,
                  items: [Define.new(name: "LM_STATE_X3_FIRST", value: octal(first), note: nil),
                          Define.new(name: "LM_STATE_X3_LAST", value: octal(last), note: nil)])
      end

      # The words as ranges of consecutive addresses, each row noting its
      # first and last name.
      def range_block(words, name, comment)
        runs = words.slice_when { _1.address + 1 != _2.address }.to_a
        rows = runs.each_with_index.map do |run, index|
          names = [run.first.name, run.last.name].uniq.join(" to ")
          Row.new(index:, value: "{#{octal(run.first.address)}, #{octal(run.last.address)}}", note: names)
        end
        Block.new(comment:, note: nil,
                  items: [Define.new(name: "LM_STATE_#{name}_RANGES", value: rows.size.to_s, note: nil),
                          Table.new(name: "lm_state_#{name.downcase}", c_type: "lm_a_range_t",
                                    size: "LM_STATE_#{name}_RANGES", rows:)])
      end

      def x2_block(words)
        raise LM::Error, "no X2 words" if words.empty?

        rows = words.each_with_index.map { |w, index| Row.new(index:, value: octal(w.address), note: w.name) }
        Block.new(comment: "X2: meters of hardware the runtime lacks, and microcode temporaries.", note: nil,
                  items: [Define.new(name: "LM_STATE_X2_COUNT", value: rows.size.to_s, note: nil),
                          Table.new(name: "lm_state_x2_words", c_type: "uint16_t", size: "LM_STATE_X2_COUNT", rows:)])
      end

      # One define per name of each single-word entry, M entries first.
      def names_block(state)
        defines = %i[m_memory a_memory].flat_map { Emit.entries(section(state, _1), :entries) }
                                        .flat_map { entry_names(_1) }
        Block.new(comment: "A/M-memory words by their ucadr.sym names.", note: nil, items: defines)
      end

      def entry_names(entry)
        case entry
        in {address: Integer => address, names: Array => names}
          names.map { Define.new(name: Emit.c_name(_1.fetch(:name)).sub("LM_", "LM_AM_"), value: octal(address), note: nil) }
        else []
        end
      end

      def cite(entry)
        case entry
        in {citation: {file: String => file, line: Integer => line}} then "#{file}:#{line}"
        in {word: {citation: {file: String => file, line: Integer => line}}} then "#{file}:#{line}"
        else raise LM::Error, "entry without citation"
        end
      end

      def octal(value) = value.zero? ? "0" : format("0%o", value)

      def render(profile:, blocks:)
        <<~C
          /* SPDX-License-Identifier: MIT */
          /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
          /* Generated by tools/gen-state-layout from profiles/#{profile}/state.json; do not edit. */
          /* Run `make generate` after changing the profile tables. */

          /*
           * The register classification of docs/state-contract.md sections 1.1
           * and 1.2 and the A-memory exclusions of its section 5, as the
           * runtime reads them. A-memory indexes and physical words are
           * octal, as the contract writes them; an index below the M-memory
           * size is the M word of that index.
           */

          #ifndef LM_STATE_LAYOUT_H
          #define LM_STATE_LAYOUT_H

          #include <stdint.h>

          /* A run of A-memory indexes, first to last inclusive. */
          typedef struct lm_a_range {
          	uint16_t first, last;
          } lm_a_range_t;

          #{blocks.map { Emit.render_block(_1) }.join("\n\n")}

          #endif
        C
      end
    end
  end
end
