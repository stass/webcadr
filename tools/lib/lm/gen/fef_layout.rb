# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"
require_relative "emit"

module LM
  module Gen
    # Turns a profile's FEF table (profiles/*/fef.json, parsed with
    # symbolized keys) into the C header include/lm/fef_layout.h, which the
    # FEF reader (src/isa/fef.c) is written against.
    #
    # Names follow the word table's rule (LM::Gen::WordTable): %%FEFH-PC
    # gives LM_FEFH_PC_POS, _SIZE and _MASK; %FEFHI-IPC gives LM_FEFHI_IPC.
    # The header also gives the start PC, halfword fetch, limit PC, fast
    # argument option and ADL-bounds facts under LM_FEF_ names.
    #
    # The C reader implements the table's rules, not its prose, so the
    # generator refuses a table whose rules or shapes differ from the ones
    # the reader implements (RULES, the fetch halves, the length field, the
    # boxed layout ending in the code), whose words and fields disagree
    # between sections, or whose ADL fields the call microcode does not read
    # together. A mask entry (%X beside %%X) must equal its field's mask.
    module FefLayout
      # The rules src/isa/fef.c implements, word for word.
      RULES = {
        start_pc: "the start PC, in halfwords from the FEF's first word (as FEF-INSTRUCTION counts them), " \
                  "is the field FEF-INITIAL-PC reads; %%FEFH-PC-IN-WORDS is that PC halved",
        instruction_fetch: "the halfword at PC is in word PC/2 (rounded down) of the FEF, in field even_pc " \
                           "when PC is even and odd_pc when it is odd",
        limit_pc: "the limit PC is twice the length in words, less one when the halfword before that is zero",
        header_length: "the number of FEFHI-INDEXES less one",
        fast_argument_option: "when %%FEFH-FAST-ARG is set in the header, word %FEFHI-FAST-ARG-OPT is an argument " \
                              "descriptor: its fast-option fields are the argument descriptor's minimum and maximum fields",
        adl_location: "the ADL's first entry is the word origin words after the FEF's first word; the ADL is length " \
                      "entries, each one word followed by the words adl_entry_words gives, so a walk reads an entry, " \
                      "steps past its name and init words to the next entry and stops after length entries",
        adl_entry_words: "an entry is one word; a name word follows when name_word's field holds its code; then an " \
                         "init word follows when the entry's syntax is one of init_word.syntaxes and its init option " \
                         "one of init_word.options; nothing else follows"
      }.freeze

      # Byte-specifier sections emitted whole.
      FIELD_SECTIONS = %i[header_fields header_word_fields argument_descriptor adl_fields].freeze
      # The code lists of the ADL entry fields the call package's entry walk
      # dispatches on.
      CODE_SECTIONS = %i[adl_arg_syntax adl_init_options].freeze

      HALVES = {even_pc: [0, 16], odd_pc: [16, 16]}.freeze
      ADL_WORD = "%FEFHI-MISC"
      ADL_FIELDS = %w[%%FEFHI-MS-ARG-DESC-ORG %%FEFHI-MS-BIND-DESC-LENGTH].freeze
      # The guest's accessor for each ADL field the reader uses, and the
      # fast-option field that is each argument-descriptor field it uses.
      ADL_ACCESSORS = {"FEF-ADL-ORIGIN" => "%%FEFHI-MS-ARG-DESC-ORG",
                       "FEF-ADL-LENGTH" => "%%FEFHI-MS-BIND-DESC-LENGTH"}.freeze
      # The ADL entry fields the walk reads (adl_entry_words).
      ADL_ENTRY_FIELDS = {name_word: "%%FEF-NAME-PRESENT", init_option: "%%FEF-INIT-OPTION",
                          init_syntax: "%%FEF-ARG-SYNTAX"}.freeze
      FAST_FIELDS = {"%%FEFHI-FSO-MIN-ARGS" => "%%ARG-DESC-MIN-ARGS",
                     "%%FEFHI-FSO-MAX-ARGS" => "%%ARG-DESC-MAX-ARGS"}.freeze

      Define = Emit::Define
      Block = Emit::Block
      Table = Emit::Table
      Row = Emit::Row

      extend self

      def call(table, profile:)
        raise LM::Error, "not a fef table" unless table.is_a?(Hash) && table[:table] == "fef"
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(Emit::PROFILE_NAME)

        words = header_words(section(table, :header_words))
        fields = FIELD_SECTIONS.to_h { [_1, section_fields(section(table, _1), _1)] }
        all_fields = fields.values.flatten.to_h { [_1.name, _1] }
        accessors = Emit.entries(section(table, :accessors), :accessors).to_h { [_1[:name], _1] }
        check_boxed_layout(section(table, :boxed_layout))
        blocks = [
          words_block(table, words),
          *FIELD_SECTIONS.map { Emit.field_block(table.fetch(_1), _1) },
          start_pc_block(section(table, :start_pc), words:, fields: all_fields),
          fetch_block(section(table, :instruction_fetch)),
          limit_block(section(table, :limit_pc), words:, accessors:),
          fast_arg_block(section(table, :fast_argument_option), words:, fields: all_fields,
                                                                   format: section(table, :argument_descriptor)[:list]),
          adl_block(table, words:, fields: all_fields, accessors:),
          adl_walk_block(section(table, :adl_location), section(table, :adl_entry_words), fields: all_fields),
          *CODE_SECTIONS.map { codes_block(section(table, _1), _1) }
        ]
        Emit.check_unique(blocks + [Block.new(comment: "", note: nil, items: [Define.new(name: "LM_FEF_LAYOUT_H", value: "", note: nil)])])
        render(profile:, blocks:)
      end

      private

      def section(table, key) =
        table.fetch(key) { raise LM::Error, "missing section #{key}" }
             .then { _1.is_a?(Hash) ? _1 : raise(LM::Error, "#{key}: not an object") }

      # The header word names by index; entries must be codes 0, 1, 2...
      def header_words(section)
        list = Emit.entries(section, :header_words)
        raise LM::Error, "header_words: assignment is not shift 0 from 0 by 1" unless (section[:assignment] in {shift: 0, init: 0, delta: 1})

        list.each_with_index.map do |entry, index|
          case entry
          in {name: String => name, code: ^index, value: ^index} then name
          else raise LM::Error, "header_words: entry #{index} (#{entry[:name].inspect}) is not code #{index}"
          end
        end
      end

      def word_index(words, name) =
        words.index(name) || raise(LM::Error, "no header word #{name}")

      # The section's byte specifiers; its mask entries are checked against
      # them, and any other plain value is refused.
      def section_fields(section, key)
        list = Emit.entries(section, key)
        fields = list.filter_map { Emit.find_field(_1) }.to_h { [_1.name, _1] }
        list.reject { _1[:name].to_s.start_with?("%%") }.each do |entry|
          case entry
          in {name: String => name, value: Integer => value, mask_of: String => of}
            field = Emit.fetch_field(fields, of)
            raise LM::Error, "#{key}: #{name} is not the mask of #{of}" unless value == mask(field)
          in {status: "unverified"} then nil
          else raise LM::Error, "#{key}: #{entry[:name].inspect} is neither a field nor a mask"
          end
        end
        fields.values
      end

      def mask(field) = ((1 << field.size) - 1) << field.position

      def same_field!(where, field, position:, size:)
        return if field.position == position && field.size == size

        raise LM::Error, "#{where}: #{field.name} is (#{field.position}, #{field.size}), not (#{position}, #{size})"
      end

      def check_rule(key, section)
        raise LM::Error, "#{key}: the rule is not the one src/isa/fef.c implements" unless section[:rule] == RULES.fetch(key)
      end

      def check_boxed_layout(section)
        case section
        in {parts: [*, {part: "instructions", conditional: false}]} then nil
        else raise LM::Error, "boxed_layout: the last part is not the unconditional instructions"
        end
      end

      # A field's code list: FEF-ARG-REQ with code 0 gives LM_FEF_ARG_REQ 0.
      def codes_block(section, key)
        defines = Emit.entries(section, key).map do |entry|
          case entry
          in {name: String => name, code: Integer => code} if code.between?(0, 0xff)
            Define.new(name: Emit.c_name(name), value: code.to_s, note: nil)
          else
            raise LM::Error, "#{key}: malformed entry #{entry.inspect}"
          end
        end
        Block.new(comment: "#{Emit.heading(section)}: the codes of #{section[:field]}.",
                  note: Emit.find_note(section), items: defines)
      end

      def words_block(table, words)
        length = section(table, :header_length)
        check_rule(:header_length, length)
        raise LM::Error, "header_length: #{length[:words].inspect} is not #{words.size - 1}" unless length[:words] == words.size - 1

        defines = words.each_with_index.map { |name, index| Define.new(name: Emit.c_name(name), value: index.to_s, note: nil) }
        names = Table.new(name: "lm_fef_header_word_names", c_type: "char *const", size: "LM_FEF_HEADER_WORDS",
                          rows: words.each_with_index.map { Row.new(index: _2.to_s, value: c_string(_1), note: nil) })
        Block.new(comment: "#{Emit.heading(table[:header_words])}: header word indexes and names.", note: nil,
                  items: [*defines, Define.new(name: "LM_FEF_HEADER_WORDS", value: words.size.to_s, note: nil),
                          Define.new(name: "LM_FEF_HEADER_LENGTH", value: length[:words].to_s, note: Emit.find_note(length)),
                          names])
      end

      def c_string(text)
        raise LM::Error, "#{text.inspect} is unfit for a C string" unless text.match?(/\A[ -~]*\z/) && !text.match?(/["\\?]/)

        "\"#{text}\""
      end

      def field_defines(prefix, field) =
        [Define.new(name: "#{prefix}_POS", value: field.position.to_s, note: nil),
         Define.new(name: "#{prefix}_MASK", value: format("0x%08xu", mask(field)), note: nil)]

      def start_pc_block(start, words:, fields:)
        check_rule(:start_pc, start)
        field = Emit.fetch_field(fields, start[:field])
        same_field!(:start_pc, field, position: start[:position], size: start[:size])
        raise LM::Error, "start_pc: word #{start[:word].inspect} is not #{start[:word_name]}" unless start[:word] == word_index(words, start[:word_name])

        Block.new(comment: "The start PC: header word and field.", note: Emit.find_note(start),
                  items: [Define.new(name: "LM_FEF_START_PC_WORD", value: start[:word].to_s, note: nil),
                          *field_defines("LM_FEF_START_PC", field)])
      end

      def fetch_block(fetch)
        check_rule(:instruction_fetch, fetch)
        raise LM::Error, "instruction_fetch: not two halfwords to a word" unless fetch[:halfwords_per_word] == 2

        HALVES.each do |key, (position, size)|
          raise LM::Error, "instruction_fetch: #{key} is not (#{position}, #{size})" unless (fetch[key] in {position: ^position, size: ^size})
        end
        Block.new(comment: "Instruction fetch: the halfword at an even PC is the word's low half.", note: nil,
                  items: [Define.new(name: "LM_FEF_EVEN_PC_POS", value: "0", note: nil),
                          Define.new(name: "LM_FEF_ODD_PC_POS", value: "16", note: nil)])
      end

      def limit_block(limit, words:, accessors:)
        check_rule(:limit_pc, limit)
        raise LM::Error, "limit_pc: not two halfwords to a word" unless limit[:halfwords_per_word] == 2

        length = case limit
                 in {length: {name: String, word: Integer, word_name: String, field: String} => found} then found
                 else raise LM::Error, "limit_pc: malformed length"
                 end
        accessor =accessors.fetch(length[:name]) { raise LM::Error, "limit_pc: no accessor #{length[:name].inspect}" }
        unless accessor in {word: ^(length[:word]), field: ^(length[:field]), position: Integer, size: Integer}
          raise LM::Error, "limit_pc: accessor #{length[:name]} does not read #{length[:field]} of word #{length[:word]}"
        end
        raise LM::Error, "limit_pc: word #{length[:word]} is not #{length[:word_name]}" unless length[:word] == word_index(words, length[:word_name])

        field = Emit::Field.new(name: length[:field], position: accessor[:position], size: accessor[:size])
        Block.new(comment: "The limit PC: the FEF's length in words (#{length[:name]}).", note: Emit.find_note(accessor),
                  items: [Define.new(name: "LM_FEF_LENGTH_WORD", value: length[:word].to_s, note: nil),
                          *field_defines("LM_FEF_LENGTH", field)])
      end

      def fast_arg_block(fast, words:, fields:, format:)
        check_rule(:fast_argument_option, fast)
        FAST_FIELDS.each do |fso, desc|
          field = Emit.fetch_field(fields, desc)
          same_field!(:fast_argument_option, Emit.fetch_field(fields, fso), position: field.position, size: field.size)
        end
        raise LM::Error, "fast_argument_option: format #{fast[:format].inspect} is not #{format}" unless fast[:format] == format
        raise LM::Error, "fast_argument_option: word #{fast[:word].inspect} is not #{fast[:word_name]}" unless fast[:word] == word_index(words, fast[:word_name])

        Emit.fetch_field(fields, fast[:flag])
        Block.new(comment: "The fast argument option: an argument descriptor, read when #{fast[:flag]} is set.",
                  note: Emit.find_note(fast),
                  items: [Define.new(name: "LM_FEF_FAST_ARG_WORD", value: fast[:word].to_s, note: nil)])
      end

      # The ADL's origin and length are read with the fields the call
      # microcode reads together with their header word (design.md 5.2).
      # The guest's own accessors for them name undefined fields; while the
      # table marks either unverified, so is every FEF's ADL bounds, and an
      # accessor the table does not mark must read the reader's field.
      def adl_block(table, words:, fields:, accessors:)
        labels = Emit.entries(section(table, :microcode_references), :microcode_references)
                  .group_by { _1[:label] }.transform_values { |refs| refs.map { _1[:name] } }
        unless labels.values.any? { (ADL_FIELDS + [ADL_WORD] - _1).empty? }
          raise LM::Error, "microcode_references: no label reads #{ADL_WORD} with #{ADL_FIELDS.join(" and ")}"
        end

        word = word_index(words, ADL_WORD)
        unverified = ADL_ACCESSORS.filter_map do |name, field_name|
          field = Emit.fetch_field(fields, field_name)
          accessor = accessors.fetch(name) { raise LM::Error, "accessors: no #{name}" }
          raise LM::Error, "accessors: #{name} does not read #{ADL_WORD}" unless accessor[:word] == word
          next Emit.find_note(accessor) if accessor in {status: "unverified"}

          same_field!("accessors: #{name}", field, position: accessor[:position], size: accessor[:size])
        end.first
        Block.new(comment: "The ADL bounds: the header word whose #{ADL_FIELDS.join(" and ")} the call microcode reads.",
                  note: nil,
                  items: [Define.new(name: "LM_FEF_ADL_WORD", value: word.to_s, note: nil),
                          Define.new(name: "LM_FEF_ADL_BOUNDS_UNVERIFIED", value: unverified ? "1" : "0", note: unverified)])
      end

      # The walk src/isa/fef.c implements: the origin counts words from the
      # FEF's first word, the length counts entries, and an entry is
      # followed by a name word and an init word as adl_entry_words says.
      # The codes that select those words are emitted as bit sets.
      def adl_walk_block(location, entry_words, fields:)
        check_rule(:adl_location, location)
        check_rule(:adl_entry_words, entry_words)
        unless location in {origin: {name: ^(ADL_FIELDS[0]), unit: "words", from: "the FEF's first word"},
                            length: {name: ^(ADL_FIELDS[1]), unit: "entries"}}
          raise LM::Error, "adl_location: the origin is not #{ADL_FIELDS[0]} in words or the length not " \
                           "#{ADL_FIELDS[1]} in entries"
        end
        raise LM::Error, "adl_entry_words: the order is not entry, name, init" unless entry_words[:order] == %w[entry name init]

        name, init = entry_words.values_at(:name_word, :init_word)
        unless (name in {field: ^(ADL_ENTRY_FIELDS[:name_word]), code: Integer}) &&
               (init in {field: ^(ADL_ENTRY_FIELDS[:init_option]), syntax_field: ^(ADL_ENTRY_FIELDS[:init_syntax]),
                         syntaxes: [_, *], options: [_, *]})
          raise LM::Error, "adl_entry_words: the name and init words are not read with " \
                           "#{ADL_ENTRY_FIELDS.values.join(", ")}"
        end
        ADL_ENTRY_FIELDS.each_value { Emit.fetch_field(fields, _1) }
        Block.new(comment: "The ADL walk: the codes that put a name word and an init word after an entry.",
                  note: Emit.find_note(entry_words),
                  items: [Define.new(name: "LM_FEF_ADL_NAME_PRESENT_CODE", value: name[:code].to_s, note: nil),
                          Define.new(name: "LM_FEF_ADL_INIT_SYNTAXES", value: code_set(:syntaxes, init[:syntaxes]), note: nil),
                          Define.new(name: "LM_FEF_ADL_INIT_OPTIONS", value: code_set(:options, init[:options]), note: nil)])
      end

      # Codes below 32 as the bits of a C unsigned constant.
      def code_set(key, entries)
        codes = entries.map do |entry|
          case entry
          in {code: Integer => code} if (0...32).cover?(code) then code
          else raise LM::Error, "adl_entry_words: #{key}: #{entry[:name].inspect} has no code below 32"
          end
        end
        raise LM::Error, "adl_entry_words: #{key}: a code is listed twice" unless codes.uniq.size == codes.size

        format("0x%08xu", codes.sum { 1 << _1 })
      end

      def render(profile:, blocks:)
        <<~C
          /* SPDX-License-Identifier: MIT */
          /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
          /* Generated by tools/gen-fef-layout from profiles/#{profile}/fef.json; do not edit. */
          /* Run `make generate` after changing the profile tables. */

          /*
           * The FEF table as C constants, named as in include/lm/word_table.h: a
           * byte specifier %%X gives LM_X_POS, LM_X_SIZE and LM_X_MASK, a header
           * word index %X gives LM_X. The LM_FEF_ names give the start PC, the
           * halfword fetch, the limit PC, the fast argument option and the ADL
           * bounds. An entry the table derives or leaves unverified has a comment
           * giving its status and the experiment that confirms it.
           */

          #ifndef LM_FEF_LAYOUT_H
          #define LM_FEF_LAYOUT_H

          #{blocks.map { Emit.render_block(_1) }.join("\n\n")}

          #endif
        C
      end
    end
  end
end
