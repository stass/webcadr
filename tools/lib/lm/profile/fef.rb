# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The fef table: the layout of a compiled function (FEF), from four
    # release files (docs/source-map.md).
    #
    # * The constants file (sys/cold/qcom.lisp):
    #   - header_words: the enumeration FEFHI-INDEXES, the index of each
    #     header word. Its ASSIGN-VALUES call must number it 0, 1, 2, ...,
    #     so that code, value and index agree.
    #   - header_length (derived): IFEFOFF, written there as the number of
    #     FEFHI-INDEXES less one, and %FEF-HEADER-LENGTH, defined as IFEFOFF.
    #   - header_fields, header_word_fields, argument_descriptor, adl_fields:
    #     the alternating lists FEFH-CONSTANT-VALUES, FEFHI-VALUES,
    #     NUMERIC-ARG-DESC-INFO and ARG-DESC-FIELD-VALUES. A plain value %X
    #     whose list also defines the byte specifier %%X is that field's
    #     mask; it is checked against the field.
    #   - adl_*: the enumerations of binding-descriptor (ADL) field values,
    #     FEF-NAME-PRESENT and the like. Each list FEF-X is the set of values
    #     of the field %%FEF-X in ARG-DESC-FIELD-VALUES; its codes must fit
    #     the field, and its ASSIGN-VALUES shift must be the field's
    #     position, so that each value is the code in place.
    # * The structure accessors (sys/sys2/sgdefs.lisp):
    #   - accessors: the (DEFINE-OFFSET-BYTE-MACROS FEF word...) form. The
    #     macro, defined in the same file, takes one list per header word in
    #     order from word 0, and defines each (name field) in a word's list
    #     as reading that byte field of that word. That meaning is read from
    #     the cited macro, not checked by the extractor.
    # * The loader (sys/sys/qfasl.lisp):
    #   - instruction_fetch: the DEFSUBST FEF-INSTRUCTION, which finds the
    #     halfword at a PC.
    #   - limit_pc: the DEFUN FEF-LIMIT-PC, where the code ends.
    # * The call microcode (sys/ucadr/uc-call-return.lisp, read with
    #   Profile.microcode_items):
    #   - microcode_references: every symbol naming something this table
    #     defines, under the label it follows. A numeric use of a value is
    #     not found.
    # * Derived from the above:
    #   - start_pc: the field FEF-INITIAL-PC reads, and its word count form.
    #   - fast_argument_option: the header word %FEFHI-FAST-ARG-OPT holds an
    #     argument descriptor in the NUMERIC-ARG-DESC-INFO format.
    #
    # Symbols are matched by name whatever their package.
    module Fef
      CONSTANTS = "sys/cold/qcom.lisp"
      ACCESSORS = "sys/sys2/sgdefs.lisp"
      LOADER = "sys/sys/qfasl.lisp"
      MICROCODE = "sys/ucadr/uc-call-return.lisp"
      # The microcode assembler reads in base 8 (Isa); the call microcode has
      # no Base attribute.
      SOURCES = { CONSTANTS => {}, ACCESSORS => {}, LOADER => {}, MICROCODE => { base: 8 } }.freeze
      FIELD_LISTS = {
        "header_fields" => "FEFH-CONSTANT-VALUES", "header_word_fields" => "FEFHI-VALUES",
        "argument_descriptor" => "NUMERIC-ARG-DESC-INFO", "adl_fields" => "ARG-DESC-FIELD-VALUES"
      }.freeze
      ADL_VALUES = {
        "adl_name_present" => "FEF-NAME-PRESENT", "adl_specialness" => "FEF-SPECIALNESS",
        "adl_functional" => "FEF-FUNCTIONAL", "adl_data_types" => "FEF-DES-DT",
        "adl_quote_status" => "FEF-QUOTE-STATUS", "adl_arg_syntax" => "FEF-ARG-SYNTAX",
        "adl_init_options" => "FEF-INIT-OPTION"
      }.freeze
      ORDER = ["header_words", "header_length", "header_fields", "header_word_fields", "accessors", "start_pc",
               "instruction_fetch", "limit_pc", "argument_descriptor", "fast_argument_option", "adl_fields",
               *ADL_VALUES.keys, "microcode_references"].freeze
      HEADER_WORDS = "FEFHI-INDEXES"
      HEADER_LENGTH = "IFEFOFF"
      HEADER_LENGTH_ALIAS = "%FEF-HEADER-LENGTH"
      ACCESSOR_MACRO = "DEFINE-OFFSET-BYTE-MACROS"
      FETCH = "FEF-INSTRUCTION"
      LIMIT = "FEF-LIMIT-PC"
      START_ACCESSOR = "FEF-INITIAL-PC"
      PC_IN_WORDS = "%%FEFH-PC-IN-WORDS"
      FAST_OPTION_WORD = "%FEFHI-FAST-ARG-OPT"
      FAST_OPTION_BIT = "%%FEFH-FAST-ARG"
      # The fast-option fields of FEFHI-VALUES and the argument-descriptor
      # fields they must equal.
      FAST_OPTION_FIELDS = { "%%FEFHI-FSO-MIN-ARGS" => "%%ARG-DESC-MIN-ARGS",
                             "%%FEFHI-FSO-MAX-ARGS" => "%%ARG-DESC-MAX-ARGS" }.freeze
      CONFIRM = "E2/S1.6: compare our FEF decoder with the guest's DISASSEMBLE and DESCRIBE " \
                "on a FEF corpus in the booted LOD2 world"

      Sym = LispReader::Sym
      List = LispReader::List
      Int = LispReader::Int

      module_function

      # The table's sections, in a fixed order, from the files in SOURCES.
      def extract(*files)
        by_path = files.to_h { [_1.path, _1] }
        file = ->(path) { by_path.fetch(path) { raise ExtractError, "#{path} was not read" } }
        constants = file[CONSTANTS]
        words = header_words(constants)
        fields = FIELD_LISTS.transform_values { with_masks(Profile.alternating(constants, _1)) }
        q_fields = Profile.alternating(constants, "Q-FIELD-VALUES").fetch("entries")
        known = (fields.values.flat_map { _1.fetch("entries") } + q_fields).select { _1.key?("position") }
        accessors = accessors(file[ACCESSORS], words:, known:)
        adl = ADL_VALUES.transform_values { adl_values(constants, list: _1, adl_fields: fields.fetch("adl_fields")) }
        length = header_length(constants, words)
        references = microcode_references(file[MICROCODE],
                                          names: defined_names([words, length, *fields.values, *adl.values]))
        sections = fields.merge(adl,
                                "header_words" => words, "header_length" => length,
                                "accessors" => { "form" => ACCESSOR_MACRO, "entries" => accessors },
                                "start_pc" => start_pc(accessors, header_fields: fields.fetch("header_fields"),
                                                                  references:),
                                "instruction_fetch" => instruction_fetch(file[LOADER], q_fields),
                                "limit_pc" => limit_pc(file[LOADER], accessors),
                                "fast_argument_option" => fast_argument_option(words, fields:, references:),
                                "microcode_references" => { "entries" => references })
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # -- Constants --------------------------------------------------------

      def header_words(file)
        section = Profile.enumeration(file, HEADER_WORDS)
        assignment = section.fetch("assignment")
        return section if assignment.values_at("shift", "init", "delta") == [0, 0, 1]

        raise ExtractError, "#{file.path}:#{assignment.dig("citation", "line")}: #{HEADER_WORDS} is not numbered " \
                            "0, 1, 2, ..."
      end

      # IFEFOFF is (1- (LENGTH FEFHI-INDEXES)) and %FEF-HEADER-LENGTH is
      # IFEFOFF; anything else is refused.
      def header_length(file, words)
        length = Profile.single_call(file, heads: ["DEFCONST"], name: HEADER_LENGTH, top_level: true)
        alias_ = Profile.single_call(file, heads: ["DEFCONST"], name: HEADER_LENGTH_ALIAS, top_level: true)
        unless length.items in [_, _, List[items: [Sym[name: "1-"],
                                                   List[items: [Sym[name: "LENGTH"], Sym[name: HEADER_WORDS]],
                                                        tail: nil]], tail: nil]]
          raise ExtractError, "#{file.path}:#{length.line}: #{HEADER_LENGTH} is not (1- (LENGTH #{HEADER_WORDS}))"
        end
        unless alias_.items in [_, _, Sym[name: HEADER_LENGTH]]
          raise ExtractError, "#{file.path}:#{alias_.line}: #{HEADER_LENGTH_ALIAS} is not #{HEADER_LENGTH}"
        end

        { "status" => "derived", "names" => [HEADER_LENGTH, HEADER_LENGTH_ALIAS],
          "words" => words.fetch("entries").size - 1,
          "rule" => "the number of #{HEADER_WORDS} less one",
          "derived_from" => [{ "name" => HEADER_LENGTH, "citation" => file.cite(length) },
                             { "name" => HEADER_LENGTH_ALIAS, "citation" => file.cite(alias_) },
                             { "name" => HEADER_WORDS, "citation" => words.fetch("citation") }],
          "confirm" => CONFIRM }
      end

      # section with each mask (%X beside %%X) checked against its field:
      # a match is marked mask_of, a mismatch unverified.
      def with_masks(section)
        entries = section.fetch("entries")
        fields = entries.select { _1.key?("position") }.to_h { [_1.fetch("name"), _1] }
        section.merge("entries" => entries.map do |entry|
          field = fields[mask_field_name(entry.fetch("name"))]
          next entry unless field

          entry.except("citation").merge(mask_check(entry, field), "citation" => entry.fetch("citation"))
        end)
      end

      def mask_field_name(name) = name.start_with?("%") && !name.start_with?("%%") ? "%#{name}" : nil

      def mask_check(entry, field)
        mask = ((1 << field.fetch("size")) - 1) << field.fetch("position")
        return { "mask_of" => field.fetch("name") } if entry.fetch("value") == mask

        { "status" => "unverified",
          "conflicts_with" => [{ "name" => field.fetch("name"), "line" => field.dig("citation", "line") }],
          "confirm" => CONFIRM }
      end

      # The enumeration list, whose values belong in the field %%list.
      def adl_values(file, list:, adl_fields:)
        name = "%%#{list}"
        field = adl_fields.fetch("entries").find { _1.fetch("name") == name }
        raise ExtractError, "#{file.path}: #{name} is not in #{adl_fields.fetch("list")}" unless field

        section = Profile.enumeration(file, list)
        codes = section.fetch("entries").map { _1.fetch("code") }
        limit = (1 << field.fetch("size")) - 1
        unless codes.all? { (0..limit).cover?(_1) } && codes.uniq.size == codes.size
          raise ExtractError, "#{file.path}:#{section.dig("citation", "line")}: #{list}: codes are not distinct " \
                              "values of the #{field.fetch("size")}-bit field #{name}"
        end

        placed = { "list" => list, "field" => name, **section.slice("citation", "assignment", "entries") }
        return placed if section.dig("assignment", "shift") == field.fetch("position")

        placed.merge("status" => "unverified",
                     "conflicts_with" => [{ "name" => name, "line" => field.dig("citation", "line") }],
                     "confirm" => CONFIRM)
      end

      # Every name a section defines: list entries and derived names.
      def defined_names(sections) =
        sections.flat_map { [*_1.fetch("entries", []).map { |entry| entry.fetch("name") }, *_1.fetch("names", [])] }.uniq

      # -- Accessors --------------------------------------------------------

      # One entry per (name field) of the FEF accessor form; word is the
      # index of the list holding it. A field the constants file does not
      # define is kept and marked unverified.
      def accessors(file, words:, known:)
        Profile.single_call(file, heads: ["DEFMACRO"], name: ACCESSOR_MACRO, top_level: true)
        form = Profile.single_call(file, heads: [ACCESSOR_MACRO], name: "FEF", top_level: true)
        raise ExtractError, "#{file.path}:#{form.line}: #{ACCESSOR_MACRO} FEF is a dotted list" unless form.tail.nil?

        word_names = words.fetch("entries").map { _1.fetch("name") }
        entries = form.items.drop(2).each_with_index.flat_map do |word, index|
          unless index < word_names.size
            raise ExtractError, "#{file.path}:#{word.line}: #{ACCESSOR_MACRO} FEF word #{index} is not in #{HEADER_WORDS}"
          end

          accessor_pairs(file, word).map do |name, field|
            { "name" => name.name, "word" => index, "word_name" => word_names.fetch(index), "field" => field.name,
              **field_layout(known, field.name), "citation" => file.cite(name) }
          end
        end
        repeated = entries.map { _1.fetch("name") }.tally.find { _2 > 1 }
        raise ExtractError, "#{file.path}:#{form.line}: #{ACCESSOR_MACRO} FEF defines #{repeated.first} twice" if repeated

        entries
      end

      def accessor_pairs(file, word)
        items = case word
                in Sym[name: "NIL"] then []
                in List[items:, tail: nil] then items
                else raise ExtractError, "#{file.path}:#{word.line}: #{ACCESSOR_MACRO} word is not a list"
                end
        items.map do |pair|
          next pair.items if pair in List[items: [Sym, Sym], tail: nil]

          raise ExtractError, "#{file.path}:#{pair.line}: #{ACCESSOR_MACRO} entry is not (name field)"
        end
      end

      def field_layout(known, name)
        field = known.find { _1.fetch("name") == name }
        return field.slice("position", "size") if field

        { "status" => "unverified", "confirm" => "#{CONFIRM}; #{name} is not defined in #{CONSTANTS}" }
      end

      # -- Code -------------------------------------------------------------

      # The start PC is the field FEF-INITIAL-PC reads; %%FEFH-PC-IN-WORDS
      # must be the same field without its low bit, the PC in words. The
      # microcode's references to the field are evidence for the unit.
      def start_pc(accessors, header_fields:, references:)
        accessor = accessors.find { _1.fetch("name") == START_ACCESSOR }
        raise ExtractError, "#{ACCESSORS}: no accessor #{START_ACCESSOR}" unless accessor&.key?("position")

        in_words = header_fields.fetch("entries").find { _1.fetch("name") == PC_IN_WORDS }
        unless in_words && in_words.fetch("position") == accessor.fetch("position") + 1 &&
               in_words.fetch("size") == accessor.fetch("size") - 1
          raise ExtractError, "#{CONSTANTS}: #{PC_IN_WORDS} is not #{accessor.fetch("field")} without its low bit"
        end

        uses = references.select { _1.fetch("name") == accessor.fetch("field") }
        { "status" => "derived", **accessor.slice("word", "word_name", "field", "position", "size"),
          "in_words_field" => PC_IN_WORDS,
          "rule" => "the start PC, in halfwords from the FEF's first word (as #{FETCH} counts them), is the " \
                    "field #{START_ACCESSOR} reads; #{PC_IN_WORDS} is that PC halved",
          "derived_from" => [accessor.slice("name", "citation"), in_words.slice("name", "citation"),
                             *uses.map { _1.slice("name", "label", "citation") }],
          "confirm" => CONFIRM }
      end

      # (DEFSUBST FEF-INSTRUCTION (fef pc) [doc]
      #   (%P-LDB-OFFSET (IF (ZEROP (LOGAND 1 pc)) even odd) fef (TRUNCATE pc 2)))
      def instruction_fetch(file, q_fields)
        call = Profile.single_call(file, heads: ["DEFSUBST"], name: FETCH, top_level: true)
        even, odd = case [call.items[2], body(call)]
                    in [List[items: [Sym[name: fef], Sym[name: pc]], tail: nil],
                        [List[items: [Sym[name: "%P-LDB-OFFSET"],
                                      List[items: [Sym[name: "IF"],
                                                   List[items: [Sym[name: "ZEROP"],
                                                                List[items: [Sym[name: "LOGAND"], Int[value: 1],
                                                                             Sym[name: ^pc]], tail: nil]], tail: nil],
                                                   Sym => even, Sym => odd], tail: nil],
                                      Sym[name: ^fef],
                                      List[items: [Sym[name: "TRUNCATE"], Sym[name: ^pc], Int[value: 2]], tail: nil]],
                              tail: nil]]]
                      [even, odd].map { q_field(file, q_fields:, symbol: _1) }
                    else raise ExtractError, "#{file.path}:#{call.line}: #{FETCH} is not the expected halfword fetch"
                    end
        { "function" => FETCH, "halfwords_per_word" => 2, "even_pc" => even, "odd_pc" => odd,
          "rule" => "the halfword at PC is in word PC/2 (rounded down) of the FEF, in field even_pc when PC " \
                    "is even and odd_pc when it is odd",
          "citation" => file.cite(call) }
      end

      def q_field(file, q_fields:, symbol:)
        field = q_fields.find { _1.fetch("name") == symbol.name && _1.key?("position") }
        raise ExtractError, "#{file.path}:#{symbol.line}: #{symbol.name} is not a field of Q-FIELD-VALUES" unless field

        field.slice("name", "position", "size")
      end

      # (DEFUN FEF-LIMIT-PC (fef &AUX lim) [doc]
      #   (SETQ lim (* 2 (length fef)))
      #   (IF (ZEROP (FEF-INSTRUCTION fef (1- lim))) (1- lim) lim))
      def limit_pc(file, accessors)
        call = Profile.single_call(file, heads: ["DEFUN"], name: LIMIT, top_level: true)
        length = case [call.items[2], body(call)]
                 in [List[items: [Sym[name: fef], Sym[name: "&AUX"], Sym[name: lim]], tail: nil],
                     [List[items: [Sym[name: "SETQ"], Sym[name: ^lim],
                                   List[items: [Sym[name: "*"], Int[value: 2],
                                                List[items: [Sym => length, Sym[name: ^fef]], tail: nil]],
                                        tail: nil]], tail: nil],
                      List[items: [Sym[name: "IF"],
                                   List[items: [Sym[name: "ZEROP"],
                                                List[items: [Sym[name: FETCH], Sym[name: ^fef],
                                                             List[items: [Sym[name: "1-"], Sym[name: ^lim]],
                                                                  tail: nil]], tail: nil]], tail: nil],
                                   List[items: [Sym[name: "1-"], Sym[name: ^lim]], tail: nil],
                                   Sym[name: ^lim]], tail: nil]]]
                   length.name
                 else raise ExtractError, "#{file.path}:#{call.line}: #{LIMIT} is not the expected limit rule"
                 end
        accessor = accessors.find { _1.fetch("name") == length }
        raise ExtractError, "#{file.path}:#{call.line}: #{length} is not a FEF accessor" unless accessor&.key?("position")

        { "function" => LIMIT, "length" => accessor.slice("name", "word", "word_name", "field"),
          "halfwords_per_word" => 2,
          "rule" => "the limit PC is twice the length in words, less one when the halfword before that is zero",
          "citation" => file.cite(call) }
      end

      # The forms of a DEFUN or DEFSUBST after its arglist, without a
      # leading documentation string.
      def body(call)
        forms = call.items.drop(3)
        forms.size > 1 && forms.first.is_a?(LispReader::Str) ? forms.drop(1) : forms
      end

      # The word at %FEFHI-FAST-ARG-OPT holds a NUMERIC-ARG-DESC-INFO value
      # when its fast-option fields are the argument descriptor's. The
      # evidence also lists the microcode's references to the flag, to the
      # word, and to argument-descriptor fields under the word's label.
      def fast_argument_option(words, fields:, references:)
        word = words.fetch("entries").find { _1.fetch("name") == FAST_OPTION_WORD }
        raise ExtractError, "#{CONSTANTS}: #{FAST_OPTION_WORD} is not in #{HEADER_WORDS}" unless word

        pairs = FAST_OPTION_FIELDS.map do |fast, plain|
          [entry_named(fields.fetch("header_word_fields"), fast), entry_named(fields.fetch("argument_descriptor"), plain)]
        end
        flag, read = [FAST_OPTION_BIT, FAST_OPTION_WORD].map do |name|
          references.find { _1.fetch("name") == name } || raise(ExtractError, "#{MICROCODE}: #{name} is never used")
        end
        descriptor = fields.dig("argument_descriptor", "entries").map { _1.fetch("name") }
        alongside = references.select { _1.fetch("label") == read.fetch("label") && descriptor.include?(_1.fetch("name")) }
        agree = pairs.all? { |fast, plain| fast.values_at("position", "size") == plain.values_at("position", "size") }
        { "status" => agree ? "derived" : "unverified", "word" => word.fetch("code"), "word_name" => FAST_OPTION_WORD,
          "format" => fields.dig("argument_descriptor", "list"), "flag" => FAST_OPTION_BIT,
          "rule" => "when #{FAST_OPTION_BIT} is set in the header, word #{FAST_OPTION_WORD} is an argument " \
                    "descriptor: its fast-option fields are the argument descriptor's minimum and maximum fields",
          "derived_from" => [*pairs.flatten.map { _1.slice("name", "citation") },
                             *[flag, read, *alongside].map { _1.slice("name", "label", "citation") }],
          "confirm" => CONFIRM }
      end

      def entry_named(section, name)
        section.fetch("entries").find { _1.fetch("name") == name && _1.key?("position") } ||
          raise(ExtractError, "#{CONSTANTS}: #{name} is not a field of #{section.fetch("list")}")
      end

      # -- Microcode --------------------------------------------------------

      # Every symbol in names within the microcode items, in order, with the
      # label (a symbol item) it follows; nil before the first label. One
      # under a conditional or quote inside an item is refused.
      def microcode_references(file, names:)
        wanted = names.to_h { [_1, true] }
        Profile.microcode_items(file).slice_before { _1.is_a?(Sym) }.flat_map do |first, *rest|
          label = first.is_a?(Sym) ? first.name : nil
          (label ? rest : [first, *rest]).flat_map { references_in(file, _1, wanted:, label:) }
        end
      end

      def references_in(file, item, wanted:, label:)
        Profile.to_enum(:each_node, item).filter_map do |node, plain|
          next unless (node in Sym[name:]) && wanted.key?(name)
          raise ExtractError, "#{file.path}:#{node.line}: #{name} is under a conditional or quote" unless plain

          { "name" => name, "label" => label, "citation" => file.cite(node) }
        end
      end

      private_class_method :header_words, :header_length, :with_masks, :mask_field_name, :mask_check, :adl_values,
                           :defined_names, :accessors, :accessor_pairs, :field_layout, :start_pc, :instruction_fetch,
                           :q_field, :limit_pc, :body, :fast_argument_option, :entry_named, :microcode_references,
                           :references_in
    end
  end
end
