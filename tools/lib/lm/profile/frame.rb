# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The frame table: the call block on the regular PDL, the fields of its
    # call, exit and entry state words, the additional-information (ADI)
    # words below it, the special-PDL records, and the micro-stack, M-FLAGS
    # and error-substatus fields, from six release files
    # (docs/source-map.md).
    #
    # * The constants file (sys/cold/qcom.lisp):
    #   - call_block: the enumeration LINEAR-PDL-QS, each word's index from
    #     the frame pointer. Its assignment must have shift 0, so that the
    #     value is the index.
    #   - call_block_layout (derived): %LP-CALL-BLOCK-LENGTH, written as the
    #     length of LINEAR-PDL-QS, the older LLPFRM, and
    #     %LP-INITIAL-LOCAL-BLOCK-OFFSET, the index of the first argument.
    #   - state_fields: the alternating list LINEAR-PDL-FIELDS-VALUES. Each
    #     field belongs to the state word its prefix names (STATE_WORDS, as
    #     the list's comments name the words); RELATIVE_FIELDS are bytes
    #     within another field rather than fields of the word.
    #   - adi_kinds, adi_storing_options: enumerations whose codes are values
    #     of an ADI field (ADI_VALUES); the shift must be 0 and the codes must
    #     fit the field.
    #   - adi_fields, specpdl_fields: alternating lists.
    #   - micro_stack_fields, m_flags_fields, error_substatus_fields:
    #     alternating lists, each compared with the microcode's own
    #     definition of the same bits.
    # * The structure accessors (sys/sys2/sgdefs.lisp):
    #   - accessors: each (DEFINE-RP-MACROS ((name field) ...) word-macro)
    #     form. The macro, defined in the same file, makes each name read
    #     that field of the word the word macro fetches; the word macro is a
    #     DEFSUBST indexing the PDL with the frame pointer plus a call-block
    #     word. That meaning is read from the cited definitions, not checked.
    # * The microcode (sys/ucadr/uc-parameters.lisp, read as Isa reads it):
    #   the micro-stack bits (DEF-DATA-FIELD %%-PPB...) and the fields of the
    #   M-FLAGS and M-ERROR-SUBSTATUS registers (DEF-NEXT-BIT and
    #   DEF-NEXT-FIELD, which the microcode assembler, DEF-NEXT-FIELD in
    #   sys/sys/cadrlp.lisp, places one after another from bit 0).
    # * The call, macroinstruction and stack-group microcode
    #   (sys/ucadr/uc-call-return.lisp, sys/ucadr/uc-macrocode.lisp,
    #   sys/ucadr/uc-stack-groups.lisp): adi_layout and special_pdl_records
    #   are prose written from the microcode blocks they cite by label. The
    #   extractor checks only that the labels exist and that the fields the
    #   prose names are defined (the stack-group state field it names is
    #   looked up in SG-STATE-FIELD-VALUES).
    module Frame
      CONSTANTS = "sys/cold/qcom.lisp"
      ACCESSORS = "sys/sys2/sgdefs.lisp"
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      CALL_MICROCODE = "sys/ucadr/uc-call-return.lisp"
      MACROCODE = "sys/ucadr/uc-macrocode.lisp"
      STACK_GROUPS = "sys/ucadr/uc-stack-groups.lisp"
      MICROCODE_FILES = [PARAMETERS, CALL_MICROCODE, MACROCODE, STACK_GROUPS].freeze
      # The microcode assembler reads in base 8 (Isa); the microcode files
      # have no Base attribute.
      SOURCES = { CONSTANTS => {}, ACCESSORS => {}, **MICROCODE_FILES.to_h { [_1, { base: 8 }] } }.freeze
      ORDER = %w[call_block call_block_layout state_fields accessors adi_kinds adi_storing_options adi_fields
                 adi_layout specpdl_fields special_pdl_records micro_stack_fields m_flags_fields
                 error_substatus_fields].freeze
      CALL_BLOCK = "LINEAR-PDL-QS"
      LENGTH = "%LP-CALL-BLOCK-LENGTH"
      OLD_LENGTH = "LLPFRM"
      FIRST_ARGUMENT = "%LP-INITIAL-LOCAL-BLOCK-OFFSET"
      STATE_FIELDS = "LINEAR-PDL-FIELDS-VALUES"
      # The state word each field prefix belongs to, as the comments heading
      # each group of LINEAR-PDL-FIELDS-VALUES name them; accessors checks
      # it against the guest's accessors.
      STATE_WORDS = { "%%LP-CLS-" => "%LP-CALL-STATE", "%%LP-EXS-" => "%LP-EXIT-STATE",
                      "%%LP-ENS-" => "%LP-ENTRY-STATE" }.freeze
      # Fields whose position counts within another field, not the word, as
      # the comment above the first says.
      RELATIVE_FIELDS = { "%%LP-ENS-UNSAFE-REST-ARG-1" => "%%LP-ENS-NUM-ARGS-AND-UNSAFE-FLAG" }.freeze
      ACCESSOR_MACRO = "DEFINE-RP-MACROS"
      ADI_VALUES = { "adi_kinds" => ["ADI-KINDS", "%%ADI-TYPE"],
                     "adi_storing_options" => ["ADI-STORING-OPTIONS", "%%ADI-RET-STORING-OPTION"] }.freeze
      ALTERNATING = { "adi_fields" => "ADI-FIELD-VALUES", "specpdl_fields" => "SPECPDL-FIELD-VALUES" }.freeze
      # The stack-group state fields, read only to check the names the
      # special-PDL prose uses (they belong to the sg table).
      SG_STATE_FIELDS = "SG-STATE-FIELD-VALUES"
      # Each list compared with the microcode: the list, the microcode's
      # definitions to compare with, and the experiment that settles a
      # disagreement.
      MICROCODE_LISTS = {
        "micro_stack_fields" => { list: "MICRO-STACK-FIELDS-VALUES", prefix: "%%-PPB",
                                  confirm: "E7: read the micro-stack words a stack-group switch saves" },
        "m_flags_fields" => { list: "M-FLAGS-FIELDS-VALUES", register: "M-FLAGS",
                              confirm: "S2.1: the state contract's classification of M-FLAGS" },
        "error_substatus_fields" => { list: "M-ERROR-SUBSTATUS-FIELDS-VALUES", register: "M-ERROR-SUBSTATUS",
                                      confirm: "E7: trace an argument-count error" }
      }.freeze
      MAX_REGISTER_BITS = 32
      CALL_CONFIRM = "design.md 13.1: the lockstep differential against the reference microcode, once it " \
                     "covers calls, returns and multiple values"
      SPECIAL_PDL_CONFIRM = "E7: read the special PDL of a stack group holding a binding and a saved micro-stack, " \
                            "before and after a resume switches it out"
      # Prose of adi_layout, written from the cited microcode blocks.
      ADI_LAYOUT = {
        "words_per_entry" => 2,
        "info_word" => "the higher-addressed word of a pair: %%ADI-TYPE, the fields of that kind, and " \
                       "%%ADI-PREVIOUS-ADI-FLAG, always set",
        "datum_word" => "the lower-addressed word: the datum of that kind, with %%ADI-PREVIOUS-ADI-FLAG set " \
                        "when another pair lies below it",
        "present_when" => "%%LP-CLS-ADI-PRESENT"
      }.freeze
      ADI_FIELD_NAMES = %w[%%ADI-TYPE %%ADI-PREVIOUS-ADI-FLAG %%LP-CLS-ADI-PRESENT].freeze
      ADI_LABELS = { CALL_MICROCODE => %w[SBPL-ADI MVR QRAD1R] }.freeze
      # Prose of special_pdl_records, written from the cited microcode
      # blocks. The special PDL grows upward; lower is the word pushed first.
      SPECIAL_PDL = {
        "discriminator" => "walking down from the top, a record is told apart by its top word: a DTP-LOCATIVE " \
                           "word is the upper word of a binding; any other word is the top of a saved " \
                           "micro-stack block, which reaches down to its word with %%SPECPDL-BLOCK-START-FLAG " \
                           "set (a binding's lower word may itself be a locative, so the test holds only at a " \
                           "record's top)",
        "fields" => %w[%%SPECPDL-BLOCK-START-FLAG],
        "labels" => { STACK_GROUPS => %w[SGLV3 SGVSP] }
      }.freeze
      SPECIAL_PDL_RECORDS = [
        { "record" => "binding", "words" => 2,
          "lower" => "the data type and pointer of the value the binding displaced (the cell keeps its own " \
                     "CDR code); the CDR-code bits hold only the flags: %%SPECPDL-BLOCK-START-FLAG on the " \
                     "first binding of a block, %%SPECPDL-CLOSURE-BINDING on a binding made for the function " \
                     "on entry rather than by its code (such as a closure's bindings, SELF and its mapping " \
                     "table)",
          "upper" => "a locative to the bound cell",
          "swapped" => "while the stack group is out with %%SG-ST-IN-SWAPPED-STATE set, the lower word's data " \
                       "type and pointer are the group's own value of the cell and the cell holds the " \
                       "displaced value; leaving the group swaps them unless the switch asks not to (a " \
                       "stack-group call may leave them unswapped, the flag then clear), and entering a " \
                       "group with the flag set swaps them back",
          "fields" => %w[%%SPECPDL-BLOCK-START-FLAG %%SPECPDL-CLOSURE-BINDING %%SG-ST-IN-SWAPPED-STATE],
          "labels" => { MACROCODE => %w[QBND4-CLOSURE QBND4], CALL_MICROCODE => %w[BBLKP3],
                        STACK_GROUPS => %w[SGLV3 SGENT5] } },
        { "record" => "saved micro-stack", "words" => nil,
          "contents" => "one fixnum word per saved micro-stack entry, the most recent entry lowest (MLLV's " \
                        "own return is not saved); the lowest word has " \
                        "%%SPECPDL-BLOCK-START-FLAG set, and the frame's %%LP-EXS-MICRO-STACK-SAVED says " \
                        "the block is there",
          "fields" => %w[%%SPECPDL-BLOCK-START-FLAG %%LP-EXS-MICRO-STACK-SAVED],
          "labels" => { CALL_MICROCODE => %w[MLLV QMMPOP] } }
      ].freeze

      Sym = LispReader::Sym
      List = LispReader::List
      Int = LispReader::Int

      module_function

      # The table's sections, in a fixed order, from the files in SOURCES.
      def extract(*files)
        by_path = files.to_h { [_1.path, _1] }
        file = ->(path) { by_path.fetch(path) { raise ExtractError, "#{path} was not read" } }
        constants = file[CONSTANTS]
        items = MICROCODE_FILES.to_h { [_1, Profile.microcode_items(file[_1])] }
        block = call_block(constants)
        state = state_fields(constants, block)
        fields = ALTERNATING.transform_values { Profile.alternating(constants, _1) }
        compared = MICROCODE_LISTS.transform_values do |spec|
          compared_list(constants, spec, file: file[PARAMETERS], items: items.fetch(PARAMETERS))
        end
        sg_state = Profile.alternating(constants, SG_STATE_FIELDS)
        defined = by_name(constants, [state, *fields.values, sg_state].flat_map { _1.fetch("entries") })
        adi = ADI_VALUES.to_h { |key, (list, field)| [key, adi_values(constants, list:, field: defined[field])] }
        sections = fields.merge(compared, adi,
                                "call_block" => block, "call_block_layout" => call_block_layout(constants, block),
                                "state_fields" => state,
                                "accessors" => accessors(file[ACCESSORS], block:, state:),
                                "adi_layout" => adi_layout(block, defined:, file:, items:),
                                "special_pdl_records" => special_pdl_records(defined:, file:, items:))
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # -- Call block ---------------------------------------------------------

      def call_block(file)
        section = Profile.enumeration(file, CALL_BLOCK)
        indexes = section.fetch("entries").map { _1.fetch("value") }
        unless section.dig("assignment", "shift").zero? && contiguous?(indexes)
          raise ExtractError, "#{file.path}:#{section.dig("assignment", "citation", "line")}: #{CALL_BLOCK} is not " \
                              "numbered with shift 0 as a run of distinct indexes"
        end
        return section if indexes.include?(0)

        raise ExtractError, "#{file.path}:#{section.dig("citation", "line")}: no #{CALL_BLOCK} word has index 0"
      end

      def contiguous?(indexes) = !indexes.empty? && indexes.uniq.size == indexes.size &&
                                 indexes.max - indexes.min == indexes.size - 1

      # The block's length, frame pointer and first argument. The length
      # must be written as the length of the list; LLPFRM and the first
      # argument's index are plain numbers, unverified when they disagree.
      def call_block_layout(file, block)
        entries = block.fetch("entries")
        indexes = entries.map { _1.fetch("value") }
        length = Profile.single_call(file, heads: ["DEFCONST"], name: LENGTH, top_level: true)
        unless length.items in [_, _, List[items: [Sym[name: "LENGTH"], Sym[name: CALL_BLOCK]], tail: nil]]
          raise ExtractError, "#{file.path}:#{length.line}: #{LENGTH} is not (LENGTH #{CALL_BLOCK})"
        end

        old, first = [OLD_LENGTH, FIRST_ARGUMENT].map { constant(file, _1) }
        layout = { "status" => "derived", "words" => entries.size,
                   "frame_pointer" => entries.find { _1.fetch("value").zero? }.fetch("name"),
                   "lowest_index" => indexes.min, "first_argument" => first.fetch("value"),
                   "rule" => "the block is the #{CALL_BLOCK} words, at indexes #{indexes.min} to #{indexes.max} " \
                             "from the frame pointer; arguments follow from #{FIRST_ARGUMENT}",
                   "derived_from" => [{ "name" => LENGTH, "citation" => file.cite(length) },
                                      old.slice("name", "citation"), first.slice("name", "citation"),
                                      { "name" => CALL_BLOCK, "citation" => block.fetch("citation") }] }
        conflicts = [[old, entries.size], [first, indexes.max + 1]].reject { |entry, want| entry.fetch("value") == want }
        layout.merge(**conflict(conflicts.map(&:first)), "confirm" => CALL_CONFIRM)
      end

      # (DEFCONST name integer) as a name, value and citation.
      def constant(file, name)
        call = Profile.single_call(file, heads: ["DEFCONST"], name:, top_level: true)
        unless call.items in [_, _, Int => value]
          raise ExtractError, "#{file.path}:#{call.line}: #{name} is not an integer constant"
        end

        { "name" => name, "value" => value.value, "citation" => file.cite(call) }
      end

      def conflict(entries)
        return {} if entries.empty?

        { "status" => "unverified",
          "conflicts_with" => entries.map { { "name" => _1.fetch("name"), "line" => _1.dig("citation", "line") } } }
      end

      # -- State words ------------------------------------------------------

      def state_fields(file, block)
        section = Profile.alternating(file, STATE_FIELDS)
        names = block.fetch("entries").map { _1.fetch("name") }
        fields = by_name(file, section.fetch("entries"))
        section.merge("entries" => section.fetch("entries").map do |entry|
          word = state_word(file, entry, names:)
          placed = relative_placement(file, entry, fields:)
          entry.except("citation").merge("word" => word, **placed, "citation" => entry.fetch("citation"))
        end)
      end

      def state_word(file, entry, names:)
        name = entry.fetch("name")
        word = STATE_WORDS.find { |prefix, _| name.start_with?(prefix) }&.last
        unless entry.key?("position") && word && names.include?(word)
          raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{name} is not a field of a " \
                              "#{CALL_BLOCK} word"
        end

        word
      end

      # For a field in RELATIVE_FIELDS: the field it lies within and its
      # position in the word. It must fit inside that field.
      def relative_placement(file, entry, fields:)
        return {} unless RELATIVE_FIELDS.key?(entry.fetch("name"))

        outer = fields[RELATIVE_FIELDS.fetch(entry.fetch("name"))]
        unless outer && entry.fetch("position") + entry.fetch("size") <= outer.fetch("size")
          raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{entry.fetch("name")} does not lie " \
                              "within #{RELATIVE_FIELDS.fetch(entry.fetch("name"))}"
        end

        { "within" => outer.fetch("name"), "word_position" => outer.fetch("position") + entry.fetch("position") }
      end

      # entries keyed by name; a name defined twice is refused.
      def by_name(file, entries)
        entries.each_with_object({}) do |entry, out|
          name = entry.fetch("name")
          raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{name} is defined twice" if out.key?(name)

          out[name] = entry
        end
      end

      # One entry per (name field) of each DEFINE-RP-MACROS form, with the
      # call-block word its word macro reads. An accessor of a field the
      # constants file does not define, or of a field of another word, is
      # kept and marked unverified.
      def accessors(file, block:, state:)
        forms = Profile.top_level_forms(file, what: ACCESSOR_MACRO) do
          _1 in List[items: [Sym[name: ACCESSOR_MACRO], *]]
        end
        raise ExtractError, "#{file.path}: no #{ACCESSOR_MACRO} form" if forms.empty?

        fields = by_name(file, state.fetch("entries"))
        words = block.fetch("entries").map { _1.fetch("name") }
        entries = forms.flat_map do |form|
          case form
          in List[items: [_, List[items: specs, tail: nil], Sym => macro], tail: nil]
            word = word_macro(file, macro.name, words:)
            specs.map { accessor(file, _1, word:, macro: macro.name, fields:) }
          else raise ExtractError, "#{file.path}:#{form.line}: #{ACCESSOR_MACRO} is not (specs word-macro)"
          end
        end
        by_name(file, entries)
        { "form" => ACCESSOR_MACRO, "entries" => entries }
      end

      # The call-block word a (DEFSUBST macro (pdl frame) (AREF pdl (+ frame
      # word))) reads.
      def word_macro(file, name, words:)
        call = Profile.single_call(file, heads: ["DEFSUBST"], name:, top_level: true)
        word = case call.items
               in [_, _, List[items: [Sym[name: pdl], Sym[name: frame]], tail: nil],
                   List[items: [Sym[name: "AREF"], Sym[name: ^pdl],
                                List[items: [Sym[name: "+"], Sym[name: ^frame], Sym[name: word]], tail: nil]],
                        tail: nil]]
                 word
               else nil
               end
        return word if words.include?(word)

        raise ExtractError, "#{file.path}:#{call.line}: #{name} does not read a #{CALL_BLOCK} word of a frame"
      end

      def accessor(file, spec, word:, macro:, fields:)
        unless spec in List[items: [Sym => name, Sym => field], tail: nil]
          raise ExtractError, "#{file.path}:#{spec.line}: #{ACCESSOR_MACRO} entry is not (name field)"
        end

        entry = { "name" => name.name, "field" => field.name, "word" => word, "word_macro" => macro }
        layout = fields[field.name]
        checked = if layout.nil?
                    { "status" => "unverified",
                      "confirm" => "#{CALL_CONFIRM}; #{field.name} is not defined in #{CONSTANTS}" }
                  elsif layout.fetch("word") == word
                    layout.slice("position", "size")
                  else
                    { **layout.slice("position", "size"), **conflict([layout]), "confirm" => CALL_CONFIRM }
                  end
        entry.merge(checked, "citation" => file.cite(name))
      end

      # -- ADI ----------------------------------------------------------------

      # An enumeration of the values of field: the shift must be 0 (the code
      # is the field's value) and the codes must be distinct and fit the
      # field.
      def adi_values(file, list:, field:)
        section = Profile.enumeration(file, list)
        raise ExtractError, "#{file.path}: #{list} has no field in #{ALTERNATING.fetch("adi_fields")}" unless field

        codes = section.fetch("entries").map { _1.fetch("code") }
        limit = (1 << field.fetch("size")) - 1
        unless section.dig("assignment", "shift").zero? && codes.all? { (0..limit).cover?(_1) } &&
               codes.uniq.size == codes.size
          raise ExtractError, "#{file.path}:#{section.dig("citation", "line")}: #{list}: codes are not distinct " \
                              "values of the #{field.fetch("size")}-bit field #{field.fetch("name")}"
        end

        { "list" => list, "field" => field.fetch("name"), **section.slice("citation", "assignment", "entries") }
      end

      # Where the ADI pairs lie (below the call block's lowest word) and the
      # prose of ADI_LAYOUT.
      def adi_layout(block, defined:, file:, items:)
        { "status" => "unverified", "highest_word" => block.fetch("entries").map { _1.fetch("value") }.min - 1,
          **ADI_LAYOUT, "fields" => named_fields(ADI_FIELD_NAMES, defined),
          "citations" => labels(ADI_LABELS, file:, items:), "confirm" => CALL_CONFIRM }
      end

      # -- Special PDL --------------------------------------------------------

      # SPECIAL_PDL and its records, each with its fields checked and its
      # labels cited.
      def special_pdl_records(defined:, file:, items:)
        cited = lambda do |prose|
          prose.except("labels").merge("fields" => named_fields(prose.fetch("fields"), defined),
                                       "citations" => labels(prose.fetch("labels"), file:, items:))
        end
        { "status" => "unverified", **cited[SPECIAL_PDL], "records" => SPECIAL_PDL_RECORDS.map(&cited),
          "confirm" => SPECIAL_PDL_CONFIRM }
      end

      def named_fields(names, defined)
        missing = names.reject { defined.key?(_1) }
        raise ExtractError, "#{CONSTANTS}: #{missing.join(", ")} not defined" unless missing.empty?

        names
      end

      # The citation of each microcode label, by file.
      def labels(by_file, file:, items:)
        by_file.flat_map do |path, names|
          names.map do |label|
            at = Profile.label_index(file[path], items.fetch(path), label:)
            { "label" => label, "citation" => file[path].cite(items.fetch(path)[at]) }
          end
        end
      end

      # -- Lists compared with the microcode ---------------------------------

      # The alternating list, each entry with the names of the microcode
      # fields of the same position and size (unverified when there is
      # none), and the microcode fields no entry matches. Every entry must
      # be a byte specifier.
      def compared_list(constants, spec, file:, items:)
        section = Profile.alternating(constants, spec.fetch(:list))
        stray = section.fetch("entries").find { !_1.key?("position") }
        if stray
          raise ExtractError, "#{constants.path}:#{stray.dig("citation", "line")}: #{stray.fetch("name")} is not " \
                              "a byte specifier"
        end

        fields = case spec
                 in { prefix: } then prefixed_fields(file, items, prefix)
                 in { register: } then register_fields(file, items, register)
                 end
        bits = ->(entry) { entry.values_at("position", "size") }
        entries = section.fetch("entries").map do |entry|
          names = fields.select { bits[_1] == bits[entry] }.map { _1.fetch("name") }
          unverified = names.empty? ? { "status" => "unverified", "confirm" => spec.fetch(:confirm) } : {}
          entry.except("citation").merge("microcode" => names, **unverified, "citation" => entry.fetch("citation"))
        end
        unmatched = fields.reject { |field| section.fetch("entries").any? { bits[_1] == bits[field] } }
        section.merge("entries" => entries, "microcode_only" => unmatched)
      end

      # The (DEF-DATA-FIELD name size position) items whose name starts with
      # prefix.
      def prefixed_fields(file, items, prefix)
        fields = items.filter_map do |item|
          next unless item in List[items: [Sym[name: "DEF-DATA-FIELD"], Sym[name: String => name], *]]
          next unless name.start_with?(prefix)

          case item
          in List[items: [_, _, Int[value: ^(1..MAX_REGISTER_BITS)] => size, Int[value: ^(0...MAX_REGISTER_BITS)] => at],
                  tail: nil] if at.value + size.value <= MAX_REGISTER_BITS
            field(file, item, name:, position: at.value, size: size.value)
          else raise ExtractError, "#{file.path}:#{item.line}: #{name} is not (DEF-DATA-FIELD name size position)"
          end
        end
        raise ExtractError, "#{file.path}: no DEF-DATA-FIELD #{prefix}..." if fields.empty?

        fields
      end

      # The DEF-NEXT-BIT and DEF-NEXT-FIELD items of register, placed one
      # after another from bit 0 as the microcode assembler places them. A
      # (RESET-BIT-POINTER register), which restarts the placement, is
      # refused before the last of them.
      def register_fields(file, items, register)
        at = items.each_index.select do
          items[_1] in List[items: [Sym[name: "DEF-NEXT-BIT" | "DEF-NEXT-FIELD"], *, Sym[name: ^register]]]
        end
        raise ExtractError, "#{file.path}: no DEF-NEXT-BIT or DEF-NEXT-FIELD of #{register}" if at.empty?

        reset = items.take(at.last).find { _1 in List[items: [Sym[name: "RESET-BIT-POINTER"], Sym[name: ^register]]] }
        raise ExtractError, "#{file.path}:#{reset.line}: #{register}'s bit pointer is reset among its fields" if reset

        forms = items.values_at(*at)
        forms.each_with_object([]) do |form, fields|
          name, size = case form
                       in List[items: [Sym[name: "DEF-NEXT-BIT"], Sym => name, _], tail: nil] then [name.name, 1]
                       in List[items: [Sym[name: "DEF-NEXT-FIELD"], Sym => name, Int[value: ^(1..MAX_REGISTER_BITS) => size],
                                       _], tail: nil]
                         [name.name, size]
                       else raise ExtractError, "#{file.path}:#{form.line}: malformed field of #{register}"
                       end
          position = fields.sum { _1.fetch("size") }
          if position + size > MAX_REGISTER_BITS
            raise ExtractError, "#{file.path}:#{form.line}: #{register} has more than #{MAX_REGISTER_BITS} bits"
          end

          fields << field(file, form, name:, position:, size:)
        end
      end

      def field(file, node, name:, position:, size:) =
        { "name" => name, "position" => position, "size" => size, "citation" => file.cite(node) }

      private_class_method :call_block, :contiguous?, :call_block_layout, :constant, :conflict, :state_fields,
                           :state_word, :relative_placement, :by_name, :accessors, :word_macro, :accessor, :adi_values,
                           :adi_layout, :special_pdl_records, :named_fields, :labels, :compared_list,
                           :prefixed_fields, :register_fields, :field
    end
  end
end
