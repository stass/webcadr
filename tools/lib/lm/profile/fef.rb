# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The fef table: the layout of a compiled function (FEF), from ten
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
    #   - adl_dispatch, with the microcode parameters (uc-parameters.lisp):
    #     the dispatch tables of ADL_DISPATCH, each on the ADL field its
    #     call-microcode dispatches name, entries keyed by field value.
    # * The compiler (sys/sys/qclap.lisp, sys/sys/qcp1.lisp) and two guest
    #   ADL walkers (sys/sys2/disass.lisp, sys/sys2/describe.lisp):
    #   - adl_entry_words: the words after each ADL entry (name word, init
    #     word), from the walkers' tests on the name and init fields and the
    #     syntaxes the compiler both emits init data for (LAP-ARGP) and lets
    #     take an init form (VAR-COMPUTE-INIT).
    #   - boxed_layout: the parts after the fixed header, in the order
    #     QCOMPILE0 emits them to LAP.
    # * The storage microcode (sys/ucadr/uc-storage-allocation.lisp):
    #   - fast_fef: its dispatches on the header type, with the constants
    #     file's FAST-FEF header types and fields, the call microcode and
    #     the compiler's header emitter LAP-MFEF.
    # * Derived from the above:
    #   - adl_location: the units of the ADL origin and length, from the
    #     call microcode's ADL walk, the compiler's LAP-MFEF, QLP2-Q and
    #     QLP-A-D-L, and the guest's DESCRIBE-FEF.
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
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      ASSEMBLER = "sys/sys/qclap.lisp"
      COMPILER = "sys/sys/qcp1.lisp"
      DISASSEMBLER = "sys/sys2/disass.lisp"
      DESCRIBER = "sys/sys2/describe.lisp"
      STORAGE = "sys/ucadr/uc-storage-allocation.lisp"
      # The microcode assembler reads in base 8 (Isa); the microcode files
      # have no Base attribute.
      SOURCES = { CONSTANTS => {}, ACCESSORS => {}, LOADER => {}, MICROCODE => { base: 8 }, PARAMETERS => { base: 8 },
                  ASSEMBLER => {}, COMPILER => {}, DISASSEMBLER => {}, DESCRIBER => {},
                  STORAGE => { base: 8 } }.freeze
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
               *ADL_VALUES.keys, "adl_location", "adl_entry_words", "adl_dispatch", "boxed_layout", "fast_fef",
               "microcode_references"].freeze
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
      ENTRY_CONFIRM = "design.md 13.1: the lockstep differential against the reference microcode, once it " \
                      "covers FEF entry"
      # The ADL fields and functions adl_entry_words reads.
      NAME_FIELD = "%%FEF-NAME-PRESENT"
      NAME_MASK = "%FEF-NAME-PRESENT"
      SYNTAX_FIELD = "%%FEF-ARG-SYNTAX"
      INIT_FIELD = "%%FEF-INIT-OPTION"
      ARG_NAME_WALKER = "DISASSEMBLE-ARG-NAME"
      DESCRIBE_WALKER = "DESCRIBE-FEF-ADL"
      ARGP = "LAP-ARGP"
      INIT_CHOOSER = "VAR-COMPUTE-INIT"
      ADL_EMITTER = "QLP-A-D-L"
      START_PC_OPTION = "FEF-INI-OPT-SA"
      # What the init word of each option holds, read from the cited
      # describer clause, the compiler's init data and the microcode
      # handlers (adl_dispatch); not checked by the extractor.
      INIT_WORD_HOLDS = {
        "FEF-INI-PNTR" => "the initial value",
        "FEF-INI-C-PNTR" => "a locative; the initial value is the contents of the cell it points to",
        "FEF-INI-EFF-ADR" => "an operand address in the macroinstruction address format (a register and an offset); " \
                             "the initial value is the operand it addresses",
        START_PC_OPTION => "a PC, in halfwords as start_pc counts: when the optional argument is supplied, " \
                           "execution starts there instead of at the start PC"
      }.freeze
      # The call microcode's dispatch tables on ADL fields, and when each is
      # taken (the comment above each table in uc-parameters.lisp).
      ADL_DISPATCH = { "QREDT1" => "an argument is supplied for the entry",
                       "QBOPNP" => "an optional argument is supplied",
                       "QBDT2" => "no argument is left for the entry, or arguments remain past the last " \
                                  "argument entry (too many arguments)",
                       "QBOPTT" => "the variable is initialized without an argument" }.freeze
      # The microcode assembler's dispatch flags; any other symbol in a
      # dispatch entry is its target.
      DISPATCH_FLAGS = %w[P-BIT R-BIT INHIBIT-XCT-NEXT-BIT].freeze
      # The compiler's emission of a FEF's boxed words: QCOMPILE0 hands LAP
      # its pseudo-ops by OUTF; MFEF, the fixed header, comes first.
      LAYOUT_FUNCTION = "QCOMPILE0"
      OUTF = "OUTF"
      HEADER_OP = "MFEF"
      CODE_OP = "PROGSA"
      CONDITIONALS = %w[IF WHEN UNLESS AND OR COND].freeze
      # The forms an OUTF may sit in besides a conditional: straight-line
      # code. An OUTF in any other form (a loop, a dispatch) is refused.
      ENCLOSING = %w[DEFUN LET LET* PROGN].freeze
      # The pseudo-ops that place words after the header, keyed by name (a
      # QTAG by its tag too), with what they place; read from the LAP
      # pseudo-op list at the head of qclap.lisp and its pass-2 emitter
      # QLP2-Q, not checked by the extractor.
      BOXED_PARTS = {
        "S-V-BLOCK" => { "part" => "value_cell_pointers",
                         "contents" => "one word per special variable: a pointer to its value cell" },
        "SELF-FLAVOR" => { "part" => "self_flavor_name", "words" => 1,
                           "contents" => "the flavor whose instance variables the function uses as SELF" },
        "A-D-L" => { "part" => "adl", "contents" => "the binding descriptors, each with the words after it " \
                                                 "(adl_entry_words)" },
        "QTAG QUOTE-BASE" => { "part" => "literals", "contents" => "one word per literal the instructions address" },
        "VARIABLES-USED-IN-LEXICAL-CLOSURES" => { "part" => "lexical_closure_codes", "words" => 1,
                                                  "contents" => "a list naming the variables that lexical closures " \
                                                                "of the function use, by argument number or local " \
                                                                "slot" },
        "DEBUG-INFO" => { "part" => "debugging_info", "words" => 1, "contents" => "the debugging information alist" },
        CODE_OP => { "part" => "instructions", "contents" => "the unboxed part: the packed instructions" }
      }.freeze
      # Pseudo-ops that place no word.
      NO_WORDS = %w[CONSTRUCT-MACRO QTAG PARAM ENDLIST BREAKOFFS].freeze
      # The header word fields that locate the ADL, the functions
      # adl_location reads them in, and the guest's ADL reader.
      MISC_WORD = "%FEFHI-MISC"
      ADL_ORIGIN = "%%FEFHI-MS-ARG-DESC-ORG"
      ADL_LENGTH = "%%FEFHI-MS-BIND-DESC-LENGTH"
      HEADER_EMITTER = "LAP-MFEF"
      TAG_DEFINER = "QLP2-Q"
      FEF_DESCRIBER = "DESCRIBE-FEF"
      # The fast-FEF header types: the Q-HEADER-TYPES names containing
      # FAST_FEF, their header fields, the microcode's dispatches on the
      # header type, and the header type the compiler's header emitter names.
      HEADER_TYPES = "Q-HEADER-TYPES"
      HEADER_TYPE_FIELD = "%%HEADER-TYPE-FIELD"
      FAST_FEF = "FAST-FEF"
      FAST_FEF_FIELDS = "FAST-FEFH-CONSTANT-VALUES"
      HEADER_DISPATCHES = %w[D-FSHSH D-SINFSH].freeze
      HEADER_TYPE_PREFIX = "HEADER-TYPE-"
      FEF_HEADER_TYPE = "HEADER-TYPE-FEF"
      ILLOP = "ILLOP"
      FAST_FEF_CONFIRM = "S1.8, extended to count the header type of every FEF in the LOD2 band, finds no " \
                         "fast-FEF type"

      Sym = LispReader::Sym
      List = LispReader::List
      Int = LispReader::Int
      Prefixed = LispReader::Prefixed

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
                                "adl_location" => adl_location(file[MICROCODE], file[ASSEMBLER], file[COMPILER], file[DESCRIBER],
                                                               word_fields: fields.fetch("header_word_fields")),
                                "adl_entry_words" => adl_entry_words(file[DISASSEMBLER], file[DESCRIBER],
                                                                     compilers: [file[ASSEMBLER], file[COMPILER]], adl:),
                                "adl_dispatch" => adl_dispatch(file[MICROCODE], file[PARAMETERS],
                                                               adl_fields: fields.fetch("adl_fields"), adl:),
                                "boxed_layout" => boxed_layout(file[COMPILER]),
                                "fast_fef" => fast_fef(constants, microcode: file[MICROCODE], storage: file[STORAGE],
                                                                  assembler: file[ASSEMBLER]),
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
                             *uses.map { _1.slice("name", "label", "citation").compact }],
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
                             *[flag, read, *alongside].map { _1.slice("name", "label", "citation").compact }],
          "confirm" => CONFIRM }
      end

      def entry_named(section, name)
        section.fetch("entries").find { _1.fetch("name") == name && _1.key?("position") } ||
          raise(ExtractError, "#{CONSTANTS}: #{name} is not a field of #{section.fetch("list")}")
      end

      # -- ADL entries ------------------------------------------------------

      # The words after an ADL entry: a name word when the name field holds
      # the code DISASSEMBLE-ARG-NAME compares it with, then an init word
      # when the entry's syntax may carry init data and its init option is
      # a key of the one clause of DISASSEMBLE-ARG-NAME's SELECT on the init
      # option. DESCRIBE-FEF-ADL's CASE on the init option must name the
      # same options in its clauses that POP a word; when it does not, the
      # section is unverified.
      def adl_entry_words(disassembler, describer, compilers:, adl:)
        options = adl.dig("adl_init_options", "entries")
        selected = selected_init_options(disassembler, options)
        popped = popped_init_options(describer, options)
        syntaxes = init_word_syntaxes(*compilers, adl.dig("adl_arg_syntax", "entries"))
        agree = selected.fetch(:names).sort == popped.fetch(:names).sort
        conflict = { "name" => DESCRIBE_WALKER, "options" => popped.fetch(:names), "line" => popped.dig(:citation, "line") }
        { "status" => agree ? "derived" : "unverified", "order" => %w[entry name init],
          "name_word" => name_word(disassembler, describer, adl.fetch("adl_name_present"), compilers:),
          "init_word" => { "field" => INIT_FIELD, "syntax_field" => SYNTAX_FIELD, "syntaxes" => syntaxes.fetch(:entries),
                           "options" => options.select { selected.fetch(:names).include?(_1.fetch("name")) }
                                               .map { init_word_option(_1) } },
          "rule" => "an entry is one word; a name word follows when name_word's field holds its code; then an " \
                    "init word follows when the entry's syntax is one of init_word.syntaxes and its init option " \
                    "one of init_word.options; nothing else follows",
          "derived_from" => [{ "name" => ARG_NAME_WALKER, "citation" => selected.fetch(:citation) },
                             { "name" => DESCRIBE_WALKER, "citation" => popped.fetch(:citation) },
                             *syntaxes.fetch(:derived_from)],
          **(agree ? {} : { "conflicts_with" => [conflict] }),
          "confirm" => CONFIRM }
      end

      # option's name and code, and what its word holds when INIT_WORD_HOLDS
      # says.
      def init_word_option(option)
        holds = INIT_WORD_HOLDS[option.fetch("name")]
        holds ? { **option.slice("name", "code"), "holds" => holds } : option.slice("name", "code")
      end

      # The keys of the one clause of the SELECT on (MASK-FIELD init-field
      # var) in DISASSEMBLE-ARG-NAME.
      def selected_init_options(file, options)
        function = defun(file, ARG_NAME_WALKER)
        selects = plain_nodes(function).select do
          _1 in List[items: [Sym[name: "SELECT"], List[items: [Sym[name: "MASK-FIELD"], Sym[name: INIT_FIELD], Sym],
                                                        tail: nil], *]]
        end
        unless selects.size == 1 && selects.first.items.size == 3
          raise ExtractError, "#{file.path}:#{function.line}: #{ARG_NAME_WALKER} has no single one-clause SELECT on " \
                              "#{INIT_FIELD}"
        end

        { names: option_keys(file, selects.first.items.last, options), citation: file.cite(selects.first) }
      end

      # The keys of the clauses that POP a word in DESCRIBE-FEF-ADL's one
      # CASE whose keys are init options.
      def popped_init_options(file, options)
        function = defun(file, DESCRIBE_WALKER)
        names = options.map { _1.fetch("name") }
        cases = plain_nodes(function).select do |node|
          (node in List[items: [Sym[name: "CASE"], _, List[items: [Sym[name: key], *]], *], tail: nil]) &&
            names.include?(key)
        end
        raise ExtractError, "#{file.path}:#{function.line}: #{DESCRIBE_WALKER} has no single CASE on init options" unless cases.size == 1

        names = cases.first.items.drop(2).flat_map do |clause|
          keys = option_keys(file, clause, options)
          clause.items.drop(1).any? { |form| plain_nodes(form).any? { _1 in List[items: [Sym[name: "POP"], *]] } } ? keys : []
        end
        { names:, citation: file.cite(cases.first) }
      end

      # The keys of a SELECT or CASE clause, each an init option.
      def option_keys(file, clause, options)
        keys = case clause
               in List[items: [Sym => key, *]] then [key]
               in List[items: [List[items: [_, *] => keys, tail: nil], *]] if keys.all?(Sym) then keys
               else raise ExtractError, "#{file.path}:#{clause.line}: clause keys are not symbols"
               end
        stray = keys.find { |key| options.none? { _1.fetch("name") == key.name } }
        raise ExtractError, "#{file.path}:#{stray.line}: #{stray.name} is not an init option" if stray

        keys.map(&:name)
      end

      # The code DISASSEMBLE-ARG-NAME compares the name field with, as
      # (= code (LDB name-field var)); every comparison must give the same
      # code. DESCRIBE-FEF-ADL must read the field too. compiler_mentions
      # lists every compiler node naming the field, its mask or the value,
      # where a compiler that emits name words would.
      def name_word(disassembler, describer, values, compilers:)
        function = defun(disassembler, ARG_NAME_WALKER)
        codes = plain_nodes(function).filter_map do |node|
          case node
          in List[items: [Sym[name: "="], Int[value: code],
                          List[items: [Sym[name: "LDB"], Sym[name: NAME_FIELD], Sym], tail: nil]], tail: nil] then code
          else nil
          end
        end
        unless codes.uniq.size == 1
          raise ExtractError, "#{disassembler.path}:#{function.line}: #{ARG_NAME_WALKER} does not compare #{NAME_FIELD} " \
                              "with one code"
        end
        value = values.fetch("entries").find { _1.fetch("code") == codes.first }
        raise ExtractError, "#{disassembler.path}: #{NAME_FIELD} code #{codes.first} is not in #{values.fetch("list")}" unless value

        describing = defun(describer, DESCRIBE_WALKER)
        read = plain_nodes(describing).find { _1 in Sym[name: NAME_FIELD | NAME_MASK] }
        raise ExtractError, "#{describer.path}:#{describing.line}: #{DESCRIBE_WALKER} does not read #{NAME_FIELD}" unless read

        named = [NAME_FIELD, NAME_MASK, value.fetch("name")]
        mentions = compilers.flat_map { |file| file.nodes.select { (_1 in Sym[name:]) && named.include?(name) }.map { file.cite(_1) } }
        { "field" => NAME_FIELD, "code" => value.fetch("code"), "value_name" => value.fetch("name"),
          "compiler_mentions" => mentions,
          "derived_from" => [{ "name" => ARG_NAME_WALKER, "citation" => disassembler.cite(function) },
                             { "name" => DESCRIBE_WALKER, "citation" => describer.cite(read) }] }
      end

      # The syntaxes whose entries may carry an init word: those the
      # assembler's QLP-A-D-L emits init data for (it tests LAP-ARGP, whose
      # list names them) that the compiler's VAR-COMPUTE-INIT also lets take
      # an init form (its one (MEMQ var '(...)) names them).
      def init_word_syntaxes(assembler, compiler, syntaxes)
        emitter = defun(assembler, ADL_EMITTER)
        unless plain_nodes(emitter).any? { _1 in List[items: [Sym[name: ARGP], _], tail: nil] }
          raise ExtractError, "#{assembler.path}:#{emitter.line}: #{ADL_EMITTER} does not test #{ARGP}"
        end

        emitted = argp_syntaxes(assembler, syntaxes)
        allowed = init_form_syntaxes(compiler, syntaxes)
        { entries: emitted.select { |syntax| allowed.any? { _1.fetch("name") == syntax.fetch("name") } },
          derived_from: [{ "name" => ADL_EMITTER, "citation" => assembler.cite(emitter) },
                         *[[ARGP, emitted], [INIT_CHOOSER, allowed]].map do |name, list|
                           { "name" => name, "syntaxes" => list.map { _1.fetch("name") },
                             "citation" => list.first.fetch("citation") }
                         end] }
      end

      # (DEFUN LAP-ARGP (var) (MEMQ (VAR-KIND var) '(syntax...)))
      def argp_syntaxes(file, syntaxes)
        function = defun(file, ARGP)
        kinds = case [function.items[2], body(function)]
                in [List[items: [Sym[name: var]], tail: nil],
                    [List[items: [Sym[name: "MEMQ"], List[items: [Sym[name: "VAR-KIND"], Sym[name: ^var]], tail: nil],
                                  Prefixed[kind: :quote, form: List[items: [_, *] => kinds, tail: nil]]], tail: nil]]]
                  kinds
                else raise ExtractError, "#{file.path}:#{function.line}: #{ARGP} is not (MEMQ (VAR-KIND var) '(...))"
                end
        syntax_entries(file, kinds, syntaxes, what: ARGP)
      end

      # The one (MEMQ var '(syntax...)) in VAR-COMPUTE-INIT whose list names
      # only argument syntaxes.
      def init_form_syntaxes(file, syntaxes)
        function = defun(file, INIT_CHOOSER)
        names = syntaxes.map { _1.fetch("name") }
        lists = plain_nodes(function).filter_map do |node|
          case node
          in List[items: [Sym[name: "MEMQ"], Sym, Prefixed[kind: :quote, form: List[items: [_, *] => kinds, tail: nil]]],
                  tail: nil] if kinds.all? { (_1 in Sym[name:]) && names.include?(name) } then kinds
          else nil
          end
        end
        unless lists.size == 1
          raise ExtractError, "#{file.path}:#{function.line}: #{INIT_CHOOSER} has no single (MEMQ var '(syntax...))"
        end

        syntax_entries(file, lists.first, syntaxes, what: INIT_CHOOSER)
      end

      def syntax_entries(file, kinds, syntaxes, what:)
        kinds.map do |kind|
          syntax = (kind in Sym[name:]) && syntaxes.find { _1.fetch("name") == name }
          raise ExtractError, "#{file.path}:#{kind.line}: #{what} names something not an argument syntax" unless syntax

          syntax.slice("name", "code").merge("citation" => file.cite(kind))
        end
      end

      # -- ADL dispatch -----------------------------------------------------

      # Each table of ADL_DISPATCH (in the parameters file), dispatched on
      # the field its call-microcode dispatches name; each entry keyed by
      # the field value, with the value's name and the entry's handler
      # label and flags.
      def adl_dispatch(microcode, parameters, adl_fields:, adl:)
        sites = dispatch_sites(microcode)
        items = Profile.microcode_items(parameters)
        tables = ADL_DISPATCH.map do |label, taken|
          at = sites.select { _1.fetch("table") == label }
          names = at.map { _1.fetch("field") }.uniq
          unless names.size == 1
            raise ExtractError, "#{microcode.path}: #{label} is dispatched on #{names.size} fields, expected 1"
          end

          field = entry_named(adl_fields, names.first)
          values = adl.values.find { _1.fetch("field") == names.first }&.fetch("entries") || []
          table = Profile.dispatch(parameters, items, label:)
          unless (table.fetch("default") - DISPATCH_FLAGS).empty?
            raise ExtractError, "#{parameters.path}:#{table.dig("citation", "line")}: #{label}'s default is not a " \
                                "dispatch flag"
          end

          { "dispatch" => label, "field" => field.fetch("name"), "when" => taken,
            **table.slice("bits", "default", "citation"), **table_coverage(parameters, table, field:, values:),
            "dispatched_at" => at.map { _1.slice("label", "citation") },
            "entries" => table.fetch("entries").map { dispatch_handler(parameters, _1, values:) } }
        end
        { "flags" => DISPATCH_FLAGS, "tables" => tables, "confirm" => ENTRY_CONFIRM }
      end

      # A table as wide as its field covers every value. A narrower one is
      # accepted only when it covers every named value of the field, and is
      # unverified: the dispatch reads the whole field, so a value past the
      # table would select a word beyond it.
      def table_coverage(file, table, field:, values:)
        bits = table.fetch("bits")
        return {} if bits == field.fetch("size")

        label = table.fetch("dispatch")
        if bits > field.fetch("size") || values.any? { _1.fetch("code") >= 1 << bits }
          raise ExtractError, "#{file.path}: #{label} has #{1 << bits} entries, which do not cover the values of " \
                              "#{field.fetch("name")}"
        end

        { "status" => "unverified",
          "conflicts_with" => [{ "name" => field.fetch("name"), "line" => field.dig("citation", "line") }],
          "confirm" => "#{ENTRY_CONFIRM}; #{label} has #{1 << bits} entries for the #{field.fetch("size")}-bit field " \
                       "#{field.fetch("name")}, so what a value from #{1 << bits} up does is unverified" }
      end

      def dispatch_handler(file, entry, values:)
        symbols = entry.fetch("entry")
        handlers = symbols - DISPATCH_FLAGS
        unless handlers.size == 1
          raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: dispatch entry has no single target"
        end

        { "value" => entry.fetch("value"),
          "value_name" => values.find { _1.fetch("code") == entry.fetch("value") }&.fetch("name"),
          "handler" => handlers.first, "flags" => symbols & DISPATCH_FLAGS, "citation" => entry.fetch("citation") }
      end

      # Every (DISPATCH[-XCT-NEXT] (LISP-BYTE field) source table) in the
      # call microcode naming a table of ADL_DISPATCH, with its label. Any
      # other item naming one is refused.
      def dispatch_sites(file)
        Profile.microcode_items(file).slice_before { _1.is_a?(Sym) }.flat_map do |first, *rest|
          label = first.is_a?(Sym) ? first.name : nil
          (label ? rest : [first, *rest]).filter_map do |item|
            next unless nodes(item).any? { (_1 in Sym[name:]) && ADL_DISPATCH.key?(name) }

            case item
            in List[items: [Sym[name: "DISPATCH" | "DISPATCH-XCT-NEXT"],
                            List[items: [Sym[name: "LISP-BYTE"], Sym[name: field]], tail: nil], _, Sym[name: table]],
                    tail: nil] if ADL_DISPATCH.key?(table)
              { "table" => table, "field" => field, "label" => label, "citation" => file.cite(item) }
            else raise ExtractError, "#{file.path}:#{item.line}: an ADL dispatch table is named outside " \
                                     "(DISPATCH (LISP-BYTE field) source table)"
            end
          end
        end
      end

      # -- Boxed layout -----------------------------------------------------

      # The parts QCOMPILE0 emits after the fixed header, in order: each OUTF
      # whose pseudo-op places words, marked conditional when it is inside
      # an IF, WHEN, UNLESS, AND, OR or COND. Every OUTF must sit in
      # straight-line or conditional code (not a loop, quote or reader
      # conditional), every pseudo-op must be known, each part emitted once
      # and the code last.
      def boxed_layout(file)
        function, calls = layout_calls(file)
        ops = calls.map { [pseudo_op(file, _1.fetch(:call)), _1.fetch(:conditional), _1.fetch(:call)] }
        unless ops.first in [HEADER_OP, false, _]
          raise ExtractError, "#{file.path}:#{function.line}: #{LAYOUT_FUNCTION} does not start with #{HEADER_OP}"
        end

        parts = ops.drop(1).filter_map do |op, conditional, call|
          part = BOXED_PARTS[op]
          next { "pseudo_op" => op, **part, "conditional" => conditional, "citation" => file.cite(call) } if part
          # A QTAG or PARAM is named with its symbol: match its head.
          next if NO_WORDS.include?(op.split.first)

          raise ExtractError, "#{file.path}:#{call.line}: #{op} is not a known LAP pseudo-op"
        end
        placed = parts.map { _1.fetch("pseudo_op") }
        unless placed.sort == BOXED_PARTS.keys.sort && placed.last == CODE_OP
          raise ExtractError, "#{file.path}:#{function.line}: #{LAYOUT_FUNCTION} does not emit each of " \
                              "#{BOXED_PARTS.keys.join(", ")} once, #{CODE_OP} last"
        end

        { "status" => "derived", "function" => LAYOUT_FUNCTION,
          "derived_from" => [{ "name" => LAYOUT_FUNCTION, "citation" => file.cite(function) }],
          "rule" => "after the fixed header the boxed words are these parts, in order; a conditional part is " \
                    "absent when the compiler does not emit it, and any part may be empty; the last part is the " \
                    "unboxed code",
          "parts" => parts, "confirm" => CONFIRM }
      end

      # LAYOUT_FUNCTION and its OUTF calls in order (outf_calls); refuses an
      # OUTF outside straight-line or conditional code.
      def layout_calls(file)
        function = defun(file, LAYOUT_FUNCTION)
        calls = outf_calls(function, conditional: false, straight: true)
        stray = calls.find { !_1.fetch(:straight) }&.fetch(:call) ||
                (calls.size == nodes(function).count { outf?(_1) } ? nil : function)
        raise ExtractError, "#{file.path}:#{stray.line}: an #{OUTF} is in a loop, quote or reader conditional" if stray

        [function, calls]
      end

      def outf?(node)
        node in List[items: [Sym[name: OUTF], *]]
      end

      # Each (OUTF form) inside node reached through lists, in order, with
      # whether it is inside a conditional form and whether every form
      # around it is a conditional or one of ENCLOSING.
      def outf_calls(node, conditional:, straight:)
        case node
        in List if outf?(node) then [{ call: node, conditional:, straight: }]
        in List[items: [Sym[name:], *rest]]
          inner = { conditional: conditional || CONDITIONALS.include?(name),
                    straight: straight && (CONDITIONALS + ENCLOSING).include?(name) }
          rest.flat_map { outf_calls(_1, **inner) }
        in List[items:] then items.flat_map { outf_calls(_1, conditional:, straight:) }
        else []
        end
      end

      # The pseudo-op of (OUTF `op) or (OUTF `(op ...)): its name, and for a
      # QTAG or PARAM its symbol too.
      def pseudo_op(file, call)
        case call
        in List[items: [_, Prefixed[kind: :backquote, form: Sym[name:]]], tail: nil] then name
        in List[items: [_, Prefixed[kind: :backquote, form: List[items: [Sym[name: "QTAG" | "PARAM" => head],
                                                                         Sym[name: tag], *]]]], tail: nil]
          "#{head} #{tag}"
        in List[items: [_, Prefixed[kind: :backquote, form: List[items: [Sym[name:], *]]]], tail: nil] then name
        else raise ExtractError, "#{file.path}:#{call.line}: #{OUTF} is not given a backquoted pseudo-op"
        end
      end

      def defun(file, name) = Profile.single_call(file, heads: ["DEFUN"], name:, top_level: true)

      def nodes(form) = Profile.to_enum(:each_node, form).map { |node, _plain| node }

      # The nodes of form reached through lists alone (not quoted or under a
      # reader conditional).
      def plain_nodes(form) = Profile.to_enum(:each_node, form).filter_map { |node, plain| node if plain }

      # -- ADL location -----------------------------------------------------

      # The units of the ADL origin and length in header word %FEFHI-MISC,
      # from three witnesses: the call microcode that walks the ADL
      # (adl_walk), the compiler that stores both fields (adl_emission) and
      # the guest's DESCRIBE-FEF, which reads the word before the ADL
      # (flavor_name_read).
      def adl_location(microcode, assembler, compiler, describer, word_fields:)
        origin, length = [ADL_ORIGIN, ADL_LENGTH].map { entry_named(word_fields, _1).slice("name", "position", "size") }
        { "status" => "derived", "word_name" => MISC_WORD,
          "origin" => { **origin, "unit" => "words", "from" => "the FEF's first word" },
          "length" => { **length, "unit" => "entries" },
          "rule" => "the ADL's first entry is the word origin words after the FEF's first word; the ADL is length " \
                    "entries, each one word followed by the words adl_entry_words gives, so a walk reads an entry, " \
                    "steps past its name and init words to the next entry and stops after length entries",
          "derived_from" => [*adl_walk(microcode), *adl_emission(assembler, compiler), flavor_name_read(describer)],
          "confirm" => CONFIRM }
      end

      # The call microcode's ADL walk. The one item that reads the length
      # field loads a counter. In the block from the label before it, the
      # origin field is read into a register that the next item adds to the
      # register the block read %FEFHI-MISC relative to (the FEF's address),
      # giving the entry pointer. Every later write of the counter in the
      # file subtracts one, two items after a read at the entry pointer: the
      # counter counts entry words, and name and init words are stepped over
      # without it.
      #
      # Returns the citations: the origin's addition (adl_location's origin
      # unit), the length read (its length unit) and each count-down step.
      def adl_walk(file)
        stream = labelled_items(file)
        reads = stream.select { |_, item| field_read(item, ADL_LENGTH) }
        raise ExtractError, "#{file.path}: #{reads.size} reads of #{ADL_LENGTH}, expected 1" unless reads.size == 1

        label, read = reads.first
        raise ExtractError, "#{file.path}:#{read.line}: #{ADL_LENGTH} is read before any label" unless label

        # The block from the label to the length read.
        block = stream.filter_map { |l, item| item if l == label }.slice_after { _1.equal?(read) }.first
        origin_read, adder = block.each_cons(2).find { |item, _| field_read(item, ADL_ORIGIN) }
        raise ExtractError, "#{file.path}: #{label} reads #{ADL_LENGTH} but not #{ADL_ORIGIN}" unless origin_read

        before = block.take_while { !_1.equal?(origin_read) }
        pointer = entry_pointer(file, before:, origin_read:, adder:, label:)
        counter = field_read(read, ADL_LENGTH)
        # Each write of the counter after the read, with the item two before it.
        steps = stream.each_cons(3).drop_while { |_, (_, middle), _| !middle.equal?(read) }
                      .filter_map { |(_, two_before), _, (l, item)| [l, item, two_before] if writes?(item, counter) }
        raise ExtractError, "#{file.path}: #{counter} is never counted down" if steps.empty?

        stray = steps.find { |_, item, two_before| !entry_step?(item, two_before, counter:, pointer:) }
        raise ExtractError, "#{file.path}:#{stray[1].line}: #{counter} changes other than by one after an entry read" if
          stray

        [{ "name" => ADL_ORIGIN, "label" => label, "role" => "added to the FEF's address: the first entry's address",
           "citation" => file.cite(adder) },
         { "name" => ADL_LENGTH, "label" => label, "role" => "loaded as the count of entries left",
           "citation" => file.cite(read) },
         *steps.map do |l, item, _|
           { "name" => counter, "label" => l, "role" => "counted down by one after reading an entry word",
             "citation" => file.cite(item) }
         end]
      end

      # The microcode items of file in order, each as [label, item]: label is
      # the name of the last label at or before the item (nil before the
      # first). A label is an item too, labelled by itself.
      def labelled_items(file)
        Profile.microcode_items(file).slice_before { _1.is_a?(Sym) }.flat_map do |block|
          label = block.first.is_a?(Sym) ? block.first.name : nil
          block.map { [label, _1] }
        end
      end

      # The register adder (the item after the origin read) sets to the
      # origin plus the register an item before the origin read (before)
      # read %FEFHI-MISC relative to.
      def entry_pointer(file, before:, origin_read:, adder:, label:)
        offset = field_read(origin_read, ADL_ORIGIN)
        bases = before.filter_map { header_word_base(_1) }
        case adder
        in List[items: [List[items: [Sym[name: pointer]], tail: nil], Sym[name: "ADD"], Sym[name: a], Sym[name: b]],
                tail: nil] if bases.size == 1 && [a, b].sort == [offset, bases.first].sort
          pointer
        else raise ExtractError, "#{file.path}: #{label} does not add #{ADL_ORIGIN} to the address it reads " \
                                 "#{MISC_WORD} relative to"
        end
      end

      # The base register of ((VMA-START-READ) ADD base (A-CONSTANT (EVAL
      # %FEFHI-MISC))), or nil.
      def header_word_base(item)
        case item
        in List[items: [List[items: [Sym[name: "VMA-START-READ"]], tail: nil], Sym[name: "ADD"], Sym[name: base],
                        List[items: [Sym[name: "A-CONSTANT"],
                                     List[items: [Sym[name: "EVAL"], Sym[name: MISC_WORD]], tail: nil]], tail: nil]],
                tail: nil]
          base
        else nil
        end
      end

      # Whether a microcode item's destination list names register.
      def writes?(item, register)
        item in List[items: [List[items: [*, Sym[name: ^register], *]], *]]
      end

      # Whether item is ((counter) SUB counter (A-CONSTANT 1)) and the item
      # two before it ((VMA-START-READ) pointer).
      def entry_step?(item, two_before, counter:, pointer:)
        (item in List[items: [List[items: [Sym[name: ^counter]], tail: nil], Sym[name: "SUB"], Sym[name: ^counter],
                              List[items: [Sym[name: "A-CONSTANT"], Int[value: 1]], tail: nil]], tail: nil]) &&
          (two_before in List[items: [List[items: [Sym[name: "VMA-START-READ"]], tail: nil], Sym[name: ^pointer]],
                              tail: nil])
      end

      # The register a microcode item ((register) (LISP-BYTE field) source)
      # loads field into, or nil.
      def field_read(item, field)
        case item
        in List[items: [List[items: [Sym[name: register]], tail: nil],
                        List[items: [Sym[name: "LISP-BYTE"], Sym[name: ^field]], tail: nil], _], tail: nil]
          register
        else nil
        end
      end

      # The LAP header emitter stores the origin as the value of a tag,
      # (QLEVAL 'tag T), and the length as a variable. The tag is the one
      # the compiler emits as (QTAG tag) just before (A-D-L), so it names
      # the ADL's first word (adl_tag); pass 2's QTAG clause defines such a
      # tag as its halfword address halved, a word index from the FEF's
      # first word (qtag_definition). The variable is set from a counter
      # that the ADL emitter steps once per entry (adl_count).
      def adl_emission(file, compiler)
        emitter = nodes(defun(file, HEADER_EMITTER))
        origin = emitter.find { dpb_of?(_1, ADL_ORIGIN) }
        length = emitter.find { dpb_of?(_1, ADL_LENGTH) }
        unless (origin in List[items: [_, List[items: [Sym[name: "QLEVAL"], Prefixed[kind: :quote, form: Sym[name: tag]],
                                                     Prefixed[kind: :quote, form: Sym[name: "T"]]],
                                               tail: nil], *]]) &&
               (length in List[items: [_, Sym[name: variable], *]])
          raise ExtractError, "#{file.path}: #{HEADER_EMITTER} does not store a tag's value in #{ADL_ORIGIN} and a " \
                              "variable in #{ADL_LENGTH}"
        end

        [{ "name" => HEADER_EMITTER, "role" => "stores the value of tag #{tag} as the origin",
           "citation" => file.cite(origin) },
         adl_tag(compiler, tag),
         qtag_definition(file),
         { "name" => HEADER_EMITTER, "role" => "stores the entry count as the length", "citation" => file.cite(length) },
         adl_count(file, variable)]
      end

      # LAYOUT_FUNCTION's unconditional (OUTF `(QTAG tag)) whose next OUTF
      # that places words (NO_WORDS) is (OUTF `(A-D-L)): tag names the
      # ADL's first word.
      def adl_tag(file, tag)
        function, calls = layout_calls(file)
        ops = calls.map { [pseudo_op(file, _1.fetch(:call)), _1] }
        marker = ops.find { |op, call| op == "QTAG #{tag}" && !call.fetch(:conditional) }
        placing = marker && ops.drop(ops.index(marker) + 1).find { |op, _| !NO_WORDS.include?(op.split.first) }
        unless placing&.first == "A-D-L"
          raise ExtractError, "#{file.path}:#{function.line}: #{LAYOUT_FUNCTION} does not emit (QTAG #{tag}) " \
                              "unconditionally with no word placed before (A-D-L)"
        end

        { "name" => LAYOUT_FUNCTION, "role" => "emits (QTAG #{tag}) with no word placed before the ADL",
          "citation" => file.cite(marker.last.fetch(:call)) }
      end

      # The QTAG clause of TAG_DEFINER's dispatch on the pseudo-op, (QTAG
      # (definer (CADR WD) (TRUNCATE address 2)) ...): it defines the tag of
      # (QTAG tag) as its halfword address halved. Other clauses and atom
      # tags (PROGSA, a halfword address) are not it.
      def qtag_definition(file)
        definition = nodes(defun(file, TAG_DEFINER)).filter_map do |node|
          case node
          in List[items: [Sym[name: "QTAG"],
                          List[items: [Sym, List[items: [Sym[name: "CADR"], Sym], tail: nil],
                                       List[items: [Sym[name: "TRUNCATE"], Sym, Int[value: 2]], tail: nil]],
                               tail: nil] => call, *]]
            call
          else nil
          end
        end
        unless definition.size == 1
          raise ExtractError, "#{file.path}: #{TAG_DEFINER}'s QTAG clause does not define its tag as its address " \
                              "halved"
        end

        { "name" => TAG_DEFINER, "role" => "defines the tag of (QTAG tag) as its halfword address halved",
          "citation" => file.cite(definition.first) }
      end

      def dpb_of?(node, field)
        node in List[items: [Sym[name: "DPB"], _, Sym[name: ^field], _], tail: nil]
      end

      # The one (SETQ variable (OR counter 0)) in the file, and the ADL
      # emitter's (SETQ counter (1+ counter)).
      def adl_count(file, variable)
        counters = file.plain_nodes.filter_map do |node|
          case node
          in List[items: [Sym[name: "SETQ"], Sym[name: ^variable],
                          List[items: [Sym[name: "OR"], Sym[name: counter], Int[value: 0]], tail: nil]], tail: nil]
            counter
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{variable} is not set once from a counter" unless counters.size == 1

        counter = counters.first
        step = nodes(defun(file, ADL_EMITTER)).find do
          _1 in List[items: [Sym[name: "SETQ"], Sym[name: ^counter],
                             List[items: [Sym[name: "1+"], Sym[name: ^counter]], tail: nil]], tail: nil]
        end
        raise ExtractError, "#{file.path}: #{ADL_EMITTER} does not step #{counter}" unless step

        { "name" => ADL_EMITTER, "role" => "counts the entries it emits", "citation" => file.cite(step) }
      end

      # DESCRIBE-FEF's (%P-CONTENTS-OFFSET fef (1- (%P-LDB-OFFSET origin fef
      # word))): the word before the ADL, read at the origin less one from
      # the FEF.
      def flavor_name_read(file)
        read = nodes(defun(file, FEF_DESCRIBER)).find do
          _1 in List[items: [Sym[name: "%P-CONTENTS-OFFSET"], Sym[name: fef],
                             List[items: [Sym[name: "1-"], List[items: [Sym[name: "%P-LDB-OFFSET"], Sym[name: ADL_ORIGIN],
                                                                        Sym[name: ^fef], _], tail: nil]], tail: nil]],
                     tail: nil]
        end
        raise ExtractError, "#{file.path}: #{FEF_DESCRIBER} does not read the word before the ADL" unless read

        { "name" => FEF_DESCRIBER, "role" => "reads the word before the ADL at the origin less one from the FEF",
          "citation" => file.cite(read) }
      end

      # -- Fast FEFs --------------------------------------------------------

      # The header types named FAST-FEF and the fields the constants file
      # gives them. Their use is none when the HEADER_DISPATCHES tables send
      # them to ILLOP, the call microcode never reads the
      # header type, and the compiler's header emitter names no header type
      # but HEADER-TYPE-FEF; otherwise the sources do not settle their use.
      def fast_fef(constants, microcode:, storage:, assembler:)
        types = Profile.enumeration(constants, HEADER_TYPES).fetch("entries").select { _1.fetch("name").include?(FAST_FEF) }
        raise ExtractError, "#{constants.path}: #{HEADER_TYPES} names no #{FAST_FEF} type" if types.empty?

        codes = types.map { _1.fetch("code") }
        items = Profile.microcode_items(storage)
        dispatches = HEADER_DISPATCHES.map { header_dispatch(storage, items, label: _1, codes:) }
        type_reads = microcode_references(microcode, names: [HEADER_TYPE_FIELD])
        emitted = emitted_header_types(assembler)
        unused = dispatches.all? { |table| table.fetch("entries").all? { _1.fetch("entry").last == ILLOP } } &&
                 type_reads.empty? && emitted.map { _1.fetch("name") }.uniq == [FEF_HEADER_TYPE]
        { "status" => unused ? "derived" : "unverified", "use" => unused ? "none" : "unknown", "field" => HEADER_TYPE_FIELD,
          "types" => types.map { _1.slice("name", "code", "citation") },
          "fields" => Profile.alternating(constants, FAST_FEF_FIELDS).fetch("entries"),
          "rule" => "a fast-FEF header type is not used: the storage microcode's #{HEADER_DISPATCHES.join(" and ")} " \
                    "dispatches stop (#{ILLOP}) on one, the call microcode enters a FEF without reading its header " \
                    "type, and this compiler's header emitter names no header type but #{FEF_HEADER_TYPE}",
          "header_type_dispatches" => dispatches, "call_microcode_header_type_reads" => type_reads,
          "compiler_header_types" => emitted, "confirm" => FAST_FEF_CONFIRM }
      end

      # The entries for codes of the microcode dispatch table label: it
      # follows a START-DISPATCH, its entries up to the largest code are
      # lists of symbols (so the i-th is taken for header type i), and an
      # item dispatches to it on the header type field.
      def header_dispatch(file, items, label:, codes:)
        at = Profile.label_index(file, items, label:)
        unless at.positive? && (items[at - 1] in List[items: [Sym[name: "START-DISPATCH"], *], tail: nil])
          raise ExtractError, "#{file.path}: #{label} does not follow a START-DISPATCH"
        end

        entries = items.drop(at + 1).take(codes.max + 1)
        unless entries.size == codes.max + 1 &&
               entries.all? { (_1 in List[items: [_, *] => symbols, tail: nil]) && symbols.all?(Sym) }
          raise ExtractError, "#{file.path}: #{label} does not list an entry per header type up to #{codes.max}"
        end

        site = items.find do
          _1 in List[items: [Sym[name: "DISPATCH" | "DISPATCH-XCT-NEXT"],
                             List[items: [Sym[name: "LISP-BYTE"], Sym[name: HEADER_TYPE_FIELD]], tail: nil], _,
                             Sym[name: ^label]], tail: nil]
        end
        raise ExtractError, "#{file.path}: nothing dispatches on #{HEADER_TYPE_FIELD} to #{label}" unless site

        { "dispatch" => label, "citation" => file.cite(items[at]), "dispatched_at" => file.cite(site),
          "entries" => codes.map do
            { "value" => _1, "entry" => entries[_1].items.map(&:name), "citation" => file.cite(entries[_1]) }
          end }
      end

      # Every quoted header type name in the compiler's header emitter.
      def emitted_header_types(file)
        nodes(defun(file, HEADER_EMITTER)).filter_map do |node|
          next unless (node in Prefixed[kind: :quote, form: Sym[name:]]) && name.start_with?(HEADER_TYPE_PREFIX)

          { "name" => name, "citation" => file.cite(node) }
        end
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
                           :references_in, :adl_entry_words, :init_word_option, :selected_init_options,
                           :popped_init_options, :option_keys, :name_word, :init_word_syntaxes, :adl_dispatch,
                           :dispatch_handler, :dispatch_sites, :boxed_layout, :outf?, :outf_calls, :pseudo_op, :defun, :nodes,
                           :plain_nodes, :argp_syntaxes, :init_form_syntaxes, :syntax_entries, :table_coverage,
                           :adl_location, :adl_walk, :field_read, :adl_emission, :adl_count, :flavor_name_read,
                           :fast_fef, :header_dispatch, :emitted_header_types, :entry_pointer, :header_word_base,
                           :writes?, :entry_step?, :dpb_of?
    end
  end
end
