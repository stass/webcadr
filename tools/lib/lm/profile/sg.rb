# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The sg table: the layout of a stack group and its two PDL arrays, the
    # fields of its state word, and what its saved state holds of the
    # microcode, from five release files (docs/source-map.md).
    #
    # * The constants file (sys/cold/qcom.lisp):
    #   - leader, regular_pdl_leader, special_pdl_leader: the enumerations
    #     naming each array's leader words. Their ASSIGN-VALUES calls must
    #     number them 0, 1, 2, ..., so that code is the leader index.
    #   - state_fields: the alternating list SG-STATE-FIELD-VALUES.
    #   - states, inst_dispatches: the enumerations SG-STATES and
    #     SG-INST-DISPATCHES, whose values must fit the state field holding
    #     them.
    # * The structure definitions (sys/sys2/sgdefs.lisp):
    #   - structure, regular_pdl_structure, special_pdl_structure: the
    #     (DEFSTRUCT (name :ARRAY-LEADER ...) slot...) forms. An unnamed
    #     array-leader structure keeps slot i in leader word i, and the
    #     accessor is the :CONC-NAME, empty by default, followed by the slot
    #     name (the release's DEFSTRUCT, sys/sys2/struct.lisp). A slot written
    #     ((word) (field byte-spec ...) ...) is one word with byte fields;
    #     a byte-spec is (BYTE size position) or a %% symbol of
    #     M-FLAGS-FIELDS-VALUES in the constants file.
    #   Each structure is compared word by word with its leader list, and the
    #     state word's byte fields with state_fields; a disagreement keeps both
    #     sides and marks them unverified.
    # * The stack-group microcode (sys/ucadr/uc-stack-groups.lisp), with the
    #   trap entry (uc-interrupt.lisp) and the frame-leave routine
    #   (uc-call-return.lisp), all read with Profile.microcode_items:
    #   - saved_block (derived): the leader words the switch routines write
    #     and read as one block, from their (DIFFERENCE (EVAL last) (EVAL
    #     first)) word counts, and the leader offset from their (PLUS n
    #     (EVAL word)) addresses.
    #   - saved_state: what each word of the saved block holds, and the
    #     micro-stack state kept outside it, marking microcode state
    #     (registers, micro-PCs, micro-stack entries), each with the
    #     instructions that set, save and restore it. Every word of the
    #     block belongs to exactly one piece. What each holds is prose
    #     written from the cited lines; the extractor finds each cited
    #     instruction.
    #   - microcode_references: every symbol in the stack-group microcode
    #     and the trap entry naming something this table defines, under the
    #     label it follows.
    #
    # Symbols are matched by name whatever their package.
    module Sg
      CONSTANTS = "sys/cold/qcom.lisp"
      STRUCTURES = "sys/sys2/sgdefs.lisp"
      MICROCODE = "sys/ucadr/uc-stack-groups.lisp"
      TRAP = "sys/ucadr/uc-interrupt.lisp"
      LEAVE = "sys/ucadr/uc-call-return.lisp"
      # The microcode assembler reads in base 8 (Isa); the microcode files
      # have no Base attribute.
      SOURCES = { CONSTANTS => {}, STRUCTURES => {}, MICROCODE => { base: 8 }, TRAP => { base: 8 },
                  LEAVE => { base: 8 } }.freeze
      # Each array with a leader: the section prefix, the constants file's
      # list of its leader words and the structure laying them out.
      LEADERS = {
        "" => { list: "STACK-GROUP-HEAD-LEADER-QS", structure: "STACK-GROUP" },
        "regular_pdl_" => { list: "REG-PDL-LEADER-QS", structure: "REGULAR-PDL" },
        "special_pdl_" => { list: "SPECIAL-PDL-LEADER-QS", structure: "SPECIAL-PDL" }
      }.freeze
      STATE_FIELDS = "SG-STATE-FIELD-VALUES"
      # The coded enumerations and the state field each value is stored in.
      CODED = {
        "states" => { list: "SG-STATES", field: "%%SG-ST-CURRENT-STATE" },
        "inst_dispatches" => { list: "SG-INST-DISPATCHES", field: "%%SG-ST-INST-DISP" }
      }.freeze
      # The stack-group leader word whose byte fields are the state fields.
      STATE_WORD = "SG-STATE"
      # The lists a structure's %% byte-spec symbols are looked up in.
      BYTE_SPEC_LISTS = ["M-FLAGS-FIELDS-VALUES"].freeze
      ORDER = %w[leader structure state_fields states inst_dispatches regular_pdl_leader regular_pdl_structure
                 special_pdl_leader special_pdl_structure saved_block saved_state microcode_references].freeze
      # A byte field lies within one 32-bit word.
      WORD_BITS = 32
      LAYOUT_CONFIRM = "E7: in the booted System 100 world, read a stack group's leader through the guest's " \
                       "accessors and compare each word's name, index and byte fields with the constants file"
      STATE_CONFIRM = "E7: in usim, switch stack groups and take one error trap, then compare the saved " \
                      "leader words with the registers, micro-PC and micro-stack the microcode held"

      # An instruction the table cites: role, the file and label it is
      # under, and symbols it must contain; exactly one may match.
      Site = Data.define(:role, :file, :label, :symbols)
      # A piece of saved state: the leader words holding it (or list, a
      # structure-file list naming them), whether it is microcode state
      # rather than values the guest reads as Lisp data, what it holds,
      # and its sites. Together the pieces cover the saved block once.
      Saved = Data.define(:name, :leader_words, :list, :microcode, :holds, :sites)

      PUSH = "C-PDL-BUFFER-POINTER-PUSH"
      POP = "C-PDL-BUFFER-POINTER-POP"
      SAVED_STATE = [
        Saved.new(name: "linkage", list: nil, microcode: false,
                  leader_words: %w[SG-STATE SG-PREVIOUS-STACK-GROUP SG-CALLING-ARGS-POINTER SG-CALLING-ARGS-NUMBER
                                   SG-TRAP-AP-LEVEL],
                  holds: "values the microcode keeps in A-memory while the stack group runs and copies to and " \
                         "from the leader: the state word (whose current-state and swapped-state fields the " \
                         "switch updates on the way), the previous stack group, the calling " \
                         "arguments' pointer and count, and A-TRAP-AP-LEVEL",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV2", symbols: [PUSH, "A-SG-STATE"]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT", symbols: ["A-SG-STATE", POP])]),
        Saved.new(name: "pdl_positions", list: nil, microcode: false,
                  leader_words: %w[SG-REGULAR-PDL-POINTER SG-SPECIAL-PDL-POINTER SG-AP SG-IPMARK],
                  holds: "the regular-PDL level, the special-PDL level (A-QLBNDP), M-AP and A-IPMARK, each as a " \
                         "fixnum index from the base of its PDL array, not as a PDL-buffer address",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV2", symbols: %w[M-K A-IPMARK]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT", symbols: %w[A-IPMARK M-K])]),
        Saved.new(name: "trap_micro_pc", leader_words: ["SG-TRAP-MICRO-PC"], list: nil, microcode: true,
                  holds: "the micro-PC of the microcode call to TRAP: the trap entry pops its return address " \
                         "from the micro-stack and keeps that address less one",
                  sites: [Site.new(role: "set", file: TRAP, label: "TRAP", symbols: %w[MICRO-STACK-DATA-POP]),
                          Site.new(role: "set", file: TRAP, label: "TRAP", symbols: %w[A-TRAP-MICRO-PC]),
                          Site.new(role: "saved", file: MICROCODE, label: "SGLV2", symbols: [PUSH, "A-TRAP-MICRO-PC"]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT1",
                                   symbols: ["A-TRAP-MICRO-PC", POP])]),
        Saved.new(name: "array_registers", leader_words: %w[SG-SAVED-QLARYH SG-SAVED-QLARYL], list: nil, microcode: true,
                  holds: "the A-memory registers A-QLARYH and A-QLARYL",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV2", symbols: [PUSH, "A-QLARYH"]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT1", symbols: ["A-QLARYH", POP])]),
        Saved.new(name: "saved_m_flags", leader_words: ["SG-SAVED-M-FLAGS"], list: nil, microcode: true,
                  holds: "the pointer field of M-FLAGS as a fixnum, taken after the switch has set M-FLAGS's " \
                         "stack-group-switch flag, so that flag is set in every saved word",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV0", symbols: [PUSH, "M-FLAGS"]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT1", symbols: ["M-FLAGS", POP])]),
        Saved.new(name: "accumulators", leader_words: nil, list: "SG-ACCUMULATORS", microcode: true,
                  holds: "the M-memory registers M-ZR through M-K, by loops over their M-memory addresses; in " \
                         "leader order the words run from M-K down to M-ZR",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV0", symbols: [PUSH, "M-GARBAGE"]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT0", symbols: ["M-GARBAGE", POP])]),
        Saved.new(name: "vma_m1_m2", leader_words: %w[SG-AC-2 SG-AC-1 SG-VMA-M1-M2-TAGS SG-SAVED-VMA], list: nil,
                  microcode: true,
                  holds: "the registers M-2, M-1 and VMA split into words: SG-AC-2 and SG-AC-1 the pointer " \
                         "fields of M-2 and M-1, SG-VMA-M1-M2-TAGS the tags of VMA, M-1 and M-2 in bits 0-7, " \
                         "8-15 and 16-23, SG-SAVED-VMA the pointer field of VMA with a locative tag",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV", symbols: [PUSH, "DTP-LOCATIVE"]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT0", symbols: ["M-1", POP])]),
        Saved.new(name: "pdl_phase", leader_words: ["SG-PDL-PHASE"], list: nil, microcode: true,
                  holds: "the PDL-buffer pointer register itself, so that PDL-buffer addresses keep their values " \
                         "across the switch",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV", symbols: [PUSH, "M-4"]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT",
                                   symbols: %w[PDL-BUFFER-POINTER READ-MEMORY-DATA])]),
        Saved.new(name: "micro_stack", leader_words: [], list: nil, microcode: true,
                  holds: "no leader word: when a frame is left with micro-stack entries above the base (by a " \
                         "stack-group switch or a microcode call into Lisp), the frame-leave routine moves " \
                         "them, except its own return and the switch routine's, to the special PDL as one block " \
                         "of fixnums and sets %%LP-EXS-MICRO-STACK-SAVED in that frame's exit-state word; the " \
                         "block comes back when the stack group resumes in that frame, or when the frame " \
                         "returns or is thrown through, so a saved stack group may hold such blocks in any frame",
                  sites: [Site.new(role: "saved", file: MICROCODE, label: "SGLV2", symbols: %w[MLLV]),
                          Site.new(role: "saved", file: LEAVE, label: "MMCAL4", symbols: %w[MLLV]),
                          Site.new(role: "saved", file: LEAVE, label: "MLLV1", symbols: %w[%%LP-EXS-MICRO-STACK-SAVED]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT1",
                                   symbols: %w[%%LP-EXS-MICRO-STACK-SAVED QMMPOP]),
                          Site.new(role: "restored", file: LEAVE, label: "QMEX1A",
                                   symbols: %w[%%LP-EXS-MICRO-STACK-SAVED QMMPOP]),
                          Site.new(role: "restored", file: LEAVE, label: "XTHRW1B",
                                   symbols: %w[%%LP-EXS-MICRO-STACK-SAVED QMMPOP])]),
        Saved.new(name: "micro_stack_base", leader_words: [], list: nil, microcode: true,
                  holds: "not saved: on resume the bottom micro-stack entry is rebuilt as the contents of the " \
                         "A-memory word whose address is A-MAIN-DISPATCH's plus the state word's " \
                         "instruction-dispatch field",
                  sites: [Site.new(role: "restored", file: MICROCODE, label: "SGENT1", symbols: %w[%%SG-ST-INST-DISP]),
                          Site.new(role: "restored", file: MICROCODE, label: "SGENT1", symbols: %w[A-MAIN-DISPATCH])])
      ].freeze

      Sym = LispReader::Sym
      List = LispReader::List
      Int = LispReader::Int

      module_function

      # The table's sections, in a fixed order, from the files in SOURCES.
      def extract(*files)
        by_path = files.to_h { [_1.path, _1] }
        file_at = ->(path) { by_path.fetch(path) { raise ExtractError, "#{path} was not read" } }
        constants = file_at[CONSTANTS]
        structures = file_at[STRUCTURES]
        byte_specs = BYTE_SPEC_LISTS.flat_map { Profile.alternating(constants, _1).fetch("entries") }
                                    .to_h { [_1.fetch("name"), _1] }
        leaders = LEADERS.each_with_object({}) do |(prefix, names), out|
          words, slots = reconcile(leader(constants, names.fetch(:list)),
                                   structure(structures, names.fetch(:structure), byte_specs:))
          out["#{prefix}leader"] = words
          out["#{prefix}structure"] = slots
        end
        fields = Profile.alternating(constants, STATE_FIELDS).tap { within_words(constants, _1.fetch("entries")) }
        # The state word's fields are paired with state_fields, which
        # replaces the stack-group structure section.
        state_fields, structure = reconcile_state(fields, leaders.fetch("structure"))
        coded = CODED.transform_values { coded(constants, **_1, state_fields:) }
        leader = leaders.fetch("leader")
        block = saved_block(file_at[MICROCODE], leader)
        names = defined_names([*leaders.values, state_fields, *coded.values])
        references = [MICROCODE, TRAP].flat_map { microcode_references(file_at[_1], names:) }
        sections = { **leaders, **coded, "structure" => structure, "state_fields" => state_fields,
                     "saved_block" => block,
                     "saved_state" => saved_state(file_at, leader, block:, structures:),
                     "microcode_references" => { "entries" => references } }
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # -- Leaders and structures -------------------------------------------

      # A leader list, numbered 0, 1, 2, ... so that code is the index, and
      # naming each word once.
      def leader(file, name)
        section = Profile.enumeration(file, name)
        assignment = section.fetch("assignment")
        unless assignment.slice("shift", "init", "delta") == { "shift" => 0, "init" => 0, "delta" => 1 }
          raise ExtractError, "#{file.path}:#{assignment.dig("citation", "line")}: #{name} is not numbered 0, 1, 2, ..."
        end

        names = section.fetch("entries").map { _1.fetch("name") }
        repeated = names.find { names.count(_1) > 1 }
        raise ExtractError, "#{file.path}: #{name} names #{repeated} twice" if repeated

        section
      end

      # The section for (DEFSTRUCT (name option...) slot...): each slot is
      # one leader word, named by the accessor, with its byte fields if any.
      def structure(file, name, byte_specs:)
        form = defstruct(file, name)
        conc = conc_name(file, form.items[1])
        slots = form.items.drop(2).each_with_index.map { |node, index| slot(file, node, index:, conc:, byte_specs:) }
        { "structure" => name, "citation" => file.cite(form), "conc_name" => conc, "entries" => slots }
      end

      def defstruct(file, name)
        forms = Profile.top_level_forms(file, what: "DEFSTRUCT #{name}") do
          _1 in List[items: [Sym[name: "DEFSTRUCT"], List[items: [Sym[name: ^name], *]], *], tail: nil]
        end
        raise ExtractError, "#{file.path}: #{forms.size} DEFSTRUCT forms for #{name}, expected 1" unless forms.size == 1

        forms.first
      end

      # The :CONC-NAME of a structure's (name option...) list, "" without
      # one. :ARRAY-LEADER is required; the only other options read are
      # (:CONSTRUCTOR NIL) and (:ALTERANT NIL), which define no function and
      # leave the layout alone. Any other option could move the slots.
      def conc_name(file, head)
        name = head.items.first.name
        options = head.items.drop(1)
        unless head.tail.nil? && options.count { _1 in Sym[name: "ARRAY-LEADER"] } == 1
          raise ExtractError, "#{file.path}:#{head.line}: #{name} is not one :ARRAY-LEADER structure"
        end

        concs = options.filter_map do |option|
          case option
          in Sym[name: "ARRAY-LEADER"] then nil
          in List[items: [Sym[name: "CONC-NAME"], Sym[name: conc]], tail: nil] if conc != "NIL" then conc
          in List[items: [Sym[name: "CONSTRUCTOR" | "ALTERANT"], Sym[name: "NIL"]], tail: nil] then nil
          else raise ExtractError, "#{file.path}:#{option.line}: #{name}: option the table does not read"
          end
        end
        raise ExtractError, "#{file.path}:#{head.line}: #{name}: more than one :CONC-NAME" if concs.size > 1

        concs.first || ""
      end

      def slot(file, node, index:, conc:, byte_specs:)
        case node
        in Sym then word(file, node, index:, conc:)
        in List[items: [Sym => symbol, *], tail: nil] then word(file, symbol, index:, conc:)
        in List[items: [List[items: [Sym => symbol, *], tail: nil], *fields], tail: nil]
          word(file, symbol, index:, conc:)
            .merge("fields" => fields.map { byte_field(file, _1, conc:, byte_specs:) })
        else raise ExtractError, "#{file.path}:#{node.line}: slot is not a symbol, (slot ...) or ((slot) field...)"
        end
      end

      def word(file, symbol, index:, conc:) =
        { "name" => conc + symbol.name, "index" => index, "citation" => file.cite(symbol) }

      # (field (BYTE size position) ...) or (field %%spec ...).
      def byte_field(file, node, conc:, byte_specs:)
        case node
        in List[items: [Sym => symbol, List[items: [Sym[name: "BYTE"], Int[value: size], Int[value: position]],
                                             tail: nil], *], tail: nil]
          within_word(file, node.line, "(BYTE #{size} #{position})", position:, size:)
          { "name" => conc + symbol.name, "position" => position, "size" => size, "citation" => file.cite(symbol) }
        in List[items: [Sym => symbol, Sym[name: spec], *], tail: nil]
          entry = byte_specs[spec]
          unless entry&.key?("position")
            raise ExtractError, "#{file.path}:#{node.line}: #{spec} is not a byte specifier of #{BYTE_SPEC_LISTS.join(", ")}"
          end

          within_word(file, node.line, spec, **entry.slice("position", "size").transform_keys(&:to_sym))
          { "name" => conc + symbol.name, "byte_specifier" => entry.slice("name", "citation"),
            "position" => entry.fetch("position"), "size" => entry.fetch("size"), "citation" => file.cite(symbol) }
        else raise ExtractError, "#{file.path}:#{node.line}: byte field is not (name (BYTE size position)) or (name %%spec)"
        end
      end

      def within_word(file, line, what, position:, size:)
        return if size.positive? && position >= 0 && position + size <= WORD_BITS

        raise ExtractError, "#{file.path}:#{line}: #{what} is not within a #{WORD_BITS}-bit word"
      end

      # Every byte specifier among entries must lie within a word.
      def within_words(file, entries)
        entries.select { _1.key?("position") }.each do |entry|
          within_word(file, entry.dig("citation", "line"), entry.fetch("name"),
                      position: entry.fetch("position"), size: entry.fetch("size"))
        end
      end

      # The leader list and structure with each word compared by index: a
      # word whose name differs, or that one side lacks, is marked
      # unverified on each side that has it.
      def reconcile(leader, structure)
        words, slots = [leader, structure].map { _1.fetch("entries") }
        size = [words.size, slots.size].max
        pairs = pad(words, size).zip(pad(slots, size)).map do |word, slot|
          next [word, slot] if word && slot && word.fetch("name") == slot.fetch("name")

          [word && disagree(word, slot ? reference(slot) : section_reference(structure, "structure")),
           slot && disagree(slot, word ? reference(word) : section_reference(leader, "list"))]
        end
        [leader.merge("entries" => pairs.filter_map(&:first)), structure.merge("entries" => pairs.filter_map(&:last))]
      end

      # The state fields and the stack-group structure with the state
      # word's byte fields paired by position and size: each side names its
      # counterpart, or is unverified when it has none.
      def reconcile_state(fields, structure)
        state = structure.fetch("entries").find { _1.fetch("name") == STATE_WORD && _1.key?("fields") }
        raise ExtractError, "#{structure.dig("citation", "file")}: no byte-field word #{STATE_WORD}" unless state

        layout = ->(entry) { entry.values_at("position", "size") }
        subfields = state.fetch("fields")
        marked_fields = fields.fetch("entries").map do |entry|
          match = subfields.find { layout[_1] == layout[entry] }
          match ? entry.merge("accessor" => match.fetch("name")) : disagree(entry, reference(state))
        end
        marked_subfields = subfields.map do |subfield|
          match = fields.fetch("entries").find { layout[_1] == layout[subfield] }
          match ? subfield.merge("field" => match.fetch("name")) : disagree(subfield, section_reference(fields, "list"))
        end
        entries = structure.fetch("entries").map { _1.equal?(state) ? state.merge("fields" => marked_subfields) : _1 }
        [fields.merge("entries" => marked_fields), structure.merge("entries" => entries)]
      end

      def pad(list, size) = list + Array.new(size - list.size)

      def disagree(entry, other) =
        entry.merge("status" => "unverified", "conflicts_with" => [other], "confirm" => LAYOUT_CONFIRM)

      def reference(entry) = entry.slice("name", "citation")

      def section_reference(section, key) = { "name" => section.fetch(key), "citation" => section.fetch("citation") }

      # An enumeration whose values are stored in a state field, so must
      # fit it.
      def coded(file, list:, field:, state_fields:)
        holder = state_fields.fetch("entries").find { _1.fetch("name") == field }
        raise ExtractError, "#{file.path}: #{field} is not defined" unless holder&.key?("size")

        Profile.enumeration(file, list).tap do |section|
          section.fetch("entries").each do |entry|
            next if (0...(1 << holder.fetch("size"))).cover?(entry.fetch("value"))

            raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{list}: #{entry.fetch("value")} " \
                                "does not fit #{field}"
          end
        end.merge("field" => field)
      end

      # -- Microcode --------------------------------------------------------

      # The leader words written and read as one block, from every (DIFFERENCE
      # (EVAL last) (EVAL first)) word count, and the leader offset from every
      # (PLUS n (EVAL word)) address: all must agree.
      def saved_block(file, leader)
        index = leader.fetch("entries").to_h { [_1.fetch("name"), _1.fetch("code")] }
        counts = nodes_matching(file) { difference(_1) }
        offsets = nodes_matching(file) { leader_address(_1) }
        bounds = counts.map { |_label, _node, value| value }.uniq
        offset = offsets.map { |_label, _node, value| value.first }.uniq
        raise ExtractError, "#{file.path}: #{bounds.size} block extents, expected 1" unless bounds.size == 1
        raise ExtractError, "#{file.path}: #{offset.size} leader offsets, expected 1" unless offset.size == 1
        raise ExtractError, "#{file.path}: leader offset #{offset.first} is not positive" unless offset.first.positive?

        first, last = bounds.first.map { leader_index(file, index, _1) }
        offsets.each { |_label, node, (_n, name)| leader_index(file, index, name, line: node.line) }
        raise ExtractError, "#{file.path}: block ends before it starts" if last.fetch("index") < first.fetch("index")

        { "status" => "derived", "first" => first, "last" => last,
          "words" => last.fetch("index") - first.fetch("index") + 1, "leader_offset" => offset.first,
          "rule" => "the switch routines write and read leader words first through last as one block; leader " \
                    "word i of the stack group at address a is at a - (leader_offset + i)",
          "derived_from" => (counts + offsets).map { |label, node, _value| { "label" => label, "citation" => file.cite(node) } },
          "confirm" => STATE_CONFIRM }
      end

      def difference(node)
        case node
        in List[items: [Sym[name: "DIFFERENCE"], List[items: [Sym[name: "EVAL"], Sym[name: last]], tail: nil],
                        List[items: [Sym[name: "EVAL"], Sym[name: first]], tail: nil]], tail: nil]
          [first, last]
        else nil
        end
      end

      def leader_address(node)
        case node
        in List[items: [Sym[name: "PLUS"], Int[value: offset],
                        List[items: [Sym[name: "EVAL"], Sym[name: word]], tail: nil]], tail: nil]
          [offset, word]
        else nil
        end
      end

      def leader_index(file, index, name, line: nil)
        found = index[name]
        raise ExtractError, "#{file.path}:#{line}: #{name} is not a stack-group leader word" unless found

        { "name" => name, "index" => found }
      end

      # Each piece of saved state with its sites found. The pieces' leader
      # words must be the saved block's words, each once, so that no saved
      # word goes unclassified.
      def saved_state(file_at, leader, block:, structures:)
        entries = SAVED_STATE.map do |saved|
          words = saved.list ? list_names(structures, saved.list) : saved.leader_words
          { "name" => saved.name, "leader_words" => words, **(saved.list ? { "list" => saved.list } : {}),
            "microcode" => saved.microcode, "holds" => saved.holds,
            "sites" => saved.sites.map { site(file_at[_1.file], _1) } }
        end
        covered = entries.flat_map { _1.fetch("leader_words") }
        span = block.dig("first", "index")..block.dig("last", "index")
        expected = leader.fetch("entries").select { span.cover?(_1.fetch("code")) }.map { _1.fetch("name") }
        return { "entries" => entries } if covered.sort == expected.sort

        problems = { "missing" => expected - covered,
                     "outside or repeated" => ((covered - expected) + covered.select { covered.count(_1) > 1 }).uniq }
        raise ExtractError, "saved_state does not cover the saved block once: " +
                            problems.reject { _2.empty? }.map { "#{_1} #{_2.join(" ")}" }.join("; ")
      end

      def list_names(file, name)
        Profile.defconst_list(file, name).items.map do |item|
          raise ExtractError, "#{file.path}:#{item.line}: #{name}: expected a symbol" unless item.is_a?(Sym)

          item.name
        end
      end

      # The one instruction under site's label containing all its symbols.
      def site(file, site)
        found = instructions(file).select do |label, item|
          label == site.label && (site.symbols - plain_symbols(item)).empty?
        end
        unless found.size == 1
          raise ExtractError, "#{file.path}: #{found.size} instructions under #{site.label} with " \
                              "#{site.symbols.join(" ")}, expected 1"
        end

        { "role" => site.role, "label" => site.label, "symbols" => site.symbols, "citation" => file.cite(found.first.last) }
      end

      # Every symbol in names within the microcode, in order, with the label
      # it follows; one under a conditional or quote inside an item is
      # refused.
      def microcode_references(file, names:)
        wanted = names.to_h { [_1, true] }
        instructions(file).flat_map do |label, item|
          Profile.to_enum(:each_node, item).filter_map do |node, plain|
            next unless (node in Sym[name:]) && wanted.key?(name)
            raise ExtractError, "#{file.path}:#{node.line}: #{name} is under a conditional or quote" unless plain

            { "name" => name, "label" => label, "citation" => file.cite(node) }
          end
        end
      end

      def defined_names(sections) =
        sections.flat_map { _1.fetch("entries") }.map { _1.fetch("name") }.uniq

      # The microcode items other than labels, each with the label it
      # follows (nil before the first).
      def instructions(file)
        Profile.microcode_items(file).slice_before { _1.is_a?(Sym) }.flat_map do |first, *rest|
          first.is_a?(Sym) ? rest.map { [first.name, _1] } : [first, *rest].map { [nil, _1] }
        end
      end

      # The instructions' nodes the block maps to a value, as [label, node,
      # value]; only plain nodes count.
      def nodes_matching(file)
        instructions(file).flat_map do |label, item|
          Profile.to_enum(:each_node, item).filter_map do |node, plain|
            value = plain && yield(node)
            [label, node, value] if value
          end
        end
      end

      def plain_symbols(item) =
        Profile.to_enum(:each_node, item).filter_map { |node, plain| node.name if plain && node.is_a?(Sym) }

      private_class_method :leader, :structure, :defstruct, :conc_name, :slot, :word, :byte_field, :within_word,
                           :within_words, :reconcile, :reconcile_state, :pad, :disagree, :reference,
                           :section_reference, :coded, :saved_block,
                           :difference, :leader_address, :leader_index, :saved_state, :list_names, :site,
                           :microcode_references, :defined_names, :instructions, :nodes_matching, :plain_symbols
    end
  end
end
