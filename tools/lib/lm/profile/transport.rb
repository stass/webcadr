# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The transport table: what the microcode's transporter does with a word
    # it reads, and what its write test does with a word it stores, by data
    # type and access kind, from six release files (docs/source-map.md). The
    # microcode files are read with Profile.microcode_items.
    #
    # * The constants file (sys/cold/qcom.lisp): the data types
    #   (Q-DATA-TYPES), numbered 0, 1, 2, ... so that code is the field value.
    # * The parameters file (sys/ucadr/uc-parameters.lisp):
    #   - dispatch_index (derived): a transport dispatch reads the six bits
    #     Q-DATA-TYPE-PLUS-ONE-BIT, the data type and the bit below it, which
    #     a DISPATCH-ON-MAP-n modifier fills with map bit n of the page the
    #     word points to; so the entry for a word is code * 2 + map bit.
    #   - unused_data_types (derived): NQZUSD, the count of data-type codes
    #     past the last defined one, which the tables fill with REPEAT.
    #   - access_kinds: each (ASSIGN name (PLUS ...)) that dispatches on
    #     Q-DATA-TYPE-PLUS-ONE-BIT through one of TABLES: its I-ARG (the
    #     bits the handlers test), the map bit and the table.
    #   - dispatches: those tables, each entry keyed by data type and map
    #     bit, with the handler it goes to (null when it drops through, the
    #     word being used as read).
    # * The transporter (sys/ucadr/uc-transporter.lisp), with the map bits
    #   in the page-fault file (uc-page-fault.lisp) and the handlers in the
    #   stack-closure (uc-stack-closure.lisp) and first I-memory
    #   (uc-cadr.lisp, ILLOP) files:
    #   - map_bits: the meta bits of the map the dispatches read, with the
    #     test that shows what a set bit means.
    #   - i_arg_bits: what each I-ARG bit asks of each family of handlers,
    #     and which handlers test it.
    #   - handlers: each handler a dispatch entry goes to, with the I-ARG
    #     tests found in its block (label to next label) and what follows
    #     when none is taken. The rules are written here from the cited
    #     blocks and checked against the tests and the jump or fall-through
    #     found there.
    #   - old_space: the dispatches on the word found in old space
    #     (D-TRANS-OLD, by data type) and on the region a header-forward
    #     found there points to (D-TRANS-OLD-HDR-FWD, by representation
    #     type), with what each target does.
    # * Derived from the above:
    #   - data_type_classes: whether the read barrier applies to each data
    #     type, from each transport table's entries for map bit clear and set.
    #   - actions: for each access kind and data type, the outcome for each
    #     map bit, following the handlers' rules under the kind's I-ARG.
    #
    # Symbols are matched by name whatever their package.
    module Transport
      CONSTANTS = "sys/cold/qcom.lisp"
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      TRANSPORTER = "sys/ucadr/uc-transporter.lisp"
      PAGE_FAULT = "sys/ucadr/uc-page-fault.lisp"
      STACK_CLOSURE = "sys/ucadr/uc-stack-closure.lisp"
      HALT = "sys/ucadr/uc-cadr.lisp"
      # The microcode assembler reads in base 8 (Isa); the microcode files
      # have no Base attribute.
      SOURCES = { CONSTANTS => {}, PARAMETERS => { base: 8 }, TRANSPORTER => { base: 8 }, PAGE_FAULT => { base: 8 },
                  STACK_CLOSURE => { base: 8 }, HALT => { base: 8 } }.freeze

      SECTIONS = %w[dispatch_index unused_data_types map_bits i_arg_bits access_kinds handlers
                    forward_addresses dispatches old_space data_type_classes actions direct_addresses].freeze

      DATA_TYPES = "Q-DATA-TYPES"
      DATA_TYPE_FIELD = "Q-DATA-TYPE"
      DISPATCH_FIELD = "Q-DATA-TYPE-PLUS-ONE-BIT"
      UNUSED = "NQZUSD"
      # The dispatch tables indexed by data type and map bit, each with the
      # family of handlers its entries go to.
      TABLES = { "D-TRANSPORT" => "transport", "D-TRANSPORT-NO-EVCP" => "transport",
                 "D-GC-WRITE-TEST" => "write_test" }.freeze
      # The transport tables, which must agree on the read barrier.
      TRANSPORT_TABLES = %w[D-TRANSPORT D-TRANSPORT-NO-EVCP].freeze
      # The terms an access kind's PLUS may hold besides the dispatch field,
      # its I-ARG, its map modifier and its table.
      PLAIN_TERMS = %w[DISPATCH DISPATCH-PUSH-OWN-ADDRESS READ-MEMORY-DATA WRITE-MEMORY-DATA].freeze
      MAP_MODIFIER = /\ADISPATCH-ON-MAP-(?<bit>\d+)\z/
      # The I-ARG field of a dispatch instruction is wider than any bit a
      # handler tests; a value past this has a bit no family defines.
      MAX_I_ARG = 0o77
      # The microcode assembler's dispatch flags; any other symbol in a
      # dispatch entry is its target.
      FLAGS = %w[P-BIT R-BIT INHIBIT-XCT-NEXT-BIT].freeze
      # A dispatch table has at most 2**MAX_DISPATCH_BITS entries, so no
      # REPEAT inside one needs a larger count.
      MAX_REPEAT = 1 << MAX_DISPATCH_BITS

      # The map's meta bits, named by the (DEF-DATA-FIELD name 1 bit) in the
      # page-fault file. tested_at is the label whose block tests the L2-
      # form of the bit and returns when it is set; set_means is what that
      # return shows a set bit to mean.
      MAP_BITS = {
        "MAP-OLDSPACE-META-BIT" => { tested_at: "TRANS-OLD0", test: "L2-MAP-OLDSPACE-META-BIT",
                                     set_means: "the page is not old space (the transporter returns to dispatch " \
                                                "again when the bit is set once the map is valid)" },
        "MAP-EXTRA-PDL-META-BIT" => { tested_at: "EXTRA-PDL-TRAP-1", test: "L2-MAP-EXTRA-PDL-META-BIT",
                                      set_means: "the page is not in the extra-PDL area (the write test returns " \
                                                 "when the bit is set)" }
      }.freeze

      LOCKSTEP = "design.md 13.1: the lockstep differential against the reference microcode"

      # Where the reading of an I-ARG test that names an A-constant and no
      # bit field is established.
      A_CONSTANT_TEST = "profiles/100/evidence/trans-monitor.md"

      # What each I-ARG bit asks of each family of handlers, in the words of
      # this table; the tests that read each bit are found in the handlers.
      I_ARG_BITS = {
        "transport" => {
          0 => "follow an external-value-cell pointer (and resolve a self-reference pointer) instead of returning " \
               "it; trap on a monitored self-reference pointer",
          1 => "do not transport a pointer to old space: the cell is about to be overwritten, or only its CDR code " \
               "is wanted; a forwarding word into old space is still transported",
          2 => "halt on an external-value-cell pointer that would be returned, or a one-Q-forward that would be " \
               "followed",
          3 => "return a one-Q-forward instead of following it: only the CDR code is wanted",
          4 => "return a word of a trapping data type instead of trapping",
          5 => "the cell will be written; no handler tests it (TRANS-MONITOR's test of the A-constant 40 " \
               "assembles as a test of bit 0: #{A_CONSTANT_TEST})"
        },
        "write_test" => {
          0 => "the test comes from the PDL-buffer dumper, whose own site adds this bit: the handlers return " \
               "without copying the stored object"
        }
      }.freeze

      # Outcomes of a transport. A forward follows the word's pointer and
      # dispatches again on what it reaches; a transport moves the object
      # out of old space, stores the new pointer back and dispatches again.
      RETURN = { "action" => "return" }.freeze
      TRANSPORT = { "action" => "transport" }.freeze
      ILLEGAL = { "action" => "illegal" }.freeze
      TRAP = { "action" => "trap", "error" => "TRANS-TRAP" }.freeze
      def self.forward(kind) = { "action" => "forward", "forward" => kind }.freeze
      def self.depends(action, on:) =
        { "action" => action, "status" => "unverified", "confirm" => "#{LOCKSTEP}, with words whose #{on} vary" }.freeze

      # Labels that end a transport rather than handle a data type, and the
      # file each is defined in. TRANS-REALLY-TRAP must hold the
      # (ERROR-TABLE TRANS-TRAP) its outcome names.
      TRAP_LABEL = "TRANS-REALLY-TRAP"
      ENDS = { "TRANS-DROP-THROUGH" => RETURN, TRAP_LABEL => TRAP, "ILLOP" => ILLEGAL }.freeze
      # What a restarted trap does; tests() refuses a handler that jumps to
      # the trap instead of calling it.
      TRAP_RESTART = "each handler that traps calls #{TRAP_LABEL}: when the error handler restarts the trap, the handler " \
                     "continues after its test with its otherwise (TRANS-TRAP returns the replacement word; " \
                     "TRANS-MONITOR discards it and reads the following word)"
      END_FILES = { "TRANS-DROP-THROUGH" => TRANSPORTER, "TRANS-REALLY-TRAP" => TRANSPORTER, "ILLOP" => HALT }.freeze
      # The shared code that follows a forwarding word's pointer.
      FOLLOW = "TRANS-INVZ"

      # The self-reference pointer's flag that makes it a monitor: TRANS-SRP
      # tests it in the word before any I-ARG bit.
      MONITOR_FLAG = "%%SELF-REF-MONITOR-FLAG"

      # Each handler: its file; rules, the tests of its block in order as
      # [bit, :set or :clear, target] for an I-ARG bit or [field, :set or
      # :clear, target] for a named field of the word, the first that holds
      # deciding (a test of the word leaves the outcome to the word);
      # otherwise, what follows when none holds (a label or an outcome);
      # to, the label the block jumps or falls through to for an outcome
      # reached through shared code; family, "write_test" for the write
      # test's handlers (else "transport"); and depends_on_word, set when the
      # outcome also depends on the word or the addresses involved, so the
      # I-ARG alone does not decide it; otherwise names that outcome.
      HANDLERS = {
        "TRANS-OLD" => { file: TRANSPORTER, rules: [[1, :set, "TRANS-DROP-THROUGH"]], otherwise: "TRANS-OLD0" },
        "TRANS-OLD0" => { file: TRANSPORTER, rules: [], otherwise: TRANSPORT },
        "TRANS-TRAP" => { file: TRANSPORTER, rules: [[4, :clear, "TRANS-REALLY-TRAP"]], otherwise: "TRANS-DROP-THROUGH" },
        "TRANS-OLDP-EVCP" => { file: TRANSPORTER, rules: [[1, :clear, "TRANS-OLD0"], [0, :set, "TRANS-OLD0"]],
                               otherwise: "TRANS-EVCP-1" },
        "TRANS-EVCP" => { file: TRANSPORTER, rules: [[0, :clear, "TRANS-EVCP-1"]],
                          otherwise: forward("external_value_cell"), to: FOLLOW },
        "TRANS-EVCP-1" => { file: TRANSPORTER, rules: [[2, :set, "ILLOP"]], otherwise: "TRANS-DROP-THROUGH" },
        "TRANS-HFWD" => { file: TRANSPORTER, rules: [], otherwise: forward("header"), to: FOLLOW },
        "TRANS-OQF" => { file: TRANSPORTER, rules: [[3, :set, "TRANS-DROP-THROUGH"], [2, :set, "ILLOP"]],
                         otherwise: forward("one_q"), to: FOLLOW },
        "TRANS-BFWD" => { file: TRANSPORTER, rules: [], otherwise: forward("body") },
        "TRANS-SRP" => { file: TRANSPORTER, rules: [[MONITOR_FLAG, :set, "TRANS-MONITOR"], [0, :clear, "TRANS-EVCP-1"]],
                         depends_on_word: true,
                         otherwise: depends("self_reference", on: "monitor, relocation and map-leader flags, and SELF,") },
        "TRANS-MONITOR" => { file: TRANSPORTER, rules: [[0, :set, "TRANS-REALLY-TRAP"]],
                             otherwise: forward("following_word") },
        "EXTRA-PDL-TRAP" => { file: TRANSPORTER, rules: [[0, :set, "EXTRA-PDL-TRAP-0"]], family: "write_test",
                              depends_on_word: true, otherwise: depends("extra_pdl_check", on: "pointer and destination") },
        "STACK-CLOSURE-TRAP" => { file: STACK_CLOSURE, rules: [], family: "write_test", depends_on_word: true,
                                  otherwise: depends("stack_closure_check", on: "pointer and destination") }
      }.freeze

      # The old-space dispatches: D-TRANS-OLD on the data type of the word
      # found in old space, dispatched from TRANS-OLD0 on Q-DATA-TYPE, and
      # D-TRANS-OLD-HDR-FWD on the representation type of the region a
      # header-forward found there points to, dispatched from
      # TRANS-OLD-HDR-FWD. Each target's action, by label.
      OLD_SPACE = { "D-TRANS-OLD" => { from: "TRANS-OLD0", field: DATA_TYPE_FIELD },
                    "D-TRANS-OLD-HDR-FWD" => { from: "TRANS-OLD-HDR-FWD", field: "L2-MAP-REPRESENTATION-TYPE" } }.freeze
      OLD_SPACE_ACTIONS = { "TRANS-OLD-COPY" => "copy", "TRANS-OLD-GC-FWD" => "snap",
                            "TRANS-OLD-BODY-FWD" => "snap_through_header",
                            "TRANS-OLD-HDR-FWD" => "by_representation", "ILLOP" => "illegal" }.freeze

      # How each forward finds the address it reads next, by forward kind:
      # the label whose block computes it, which ADDRESS_RULES entry it
      # follows, and the steps that show it, each the symbols that exactly
      # one instruction of the block names.
      VIA_POINTER = { at: FOLLOW, address: "pointer",
                      steps: { "address" => %w[VMA-START-READ SELECTIVE-DEPOSIT VMA Q-ALL-BUT-POINTER] } }.freeze
      FORWARD_ADDRESSES = {
        "external_value_cell" => VIA_POINTER, "one_q" => VIA_POINTER, "header" => VIA_POINTER,
        "body" => { at: "TRANS-BFWD", address: "through_header",
                    steps: { "header" => %w[VMA-START-READ DPB READ-MEMORY-DATA Q-POINTER],
                             "header_check" => %w[DTP-HEADER-FORWARD ILLOP], "offset" => %w[SUB VMA A-TRANS-VMA],
                             "address" => %w[SUB READ-MEMORY-DATA A-TEM1] } },
        "following_word" => { at: "TRANS-MONITOR", address: "next", steps: { "address" => %w[VMA-START-READ ADD VMA] } }
      }.freeze
      ADDRESS_RULES = {
        "pointer" => "the forwarding word's pointer field",
        "through_header" => "the body-forward's pointer is its object's old header, which must hold a " \
                            "DTP-HEADER-FORWARD (else ILLOP); the new address is that header-forward's pointer plus " \
                            "the word's offset from the old header, (header-forward pointer + address - body-forward " \
                            "pointer) modulo 2^25, the pointer field of the 32-bit difference",
        "next" => "the address of the monitor pointer plus one"
      }.freeze

      # Addresses at or above the microcode's lowest direct address (the
      # A-memory, X-bus and Unibus windows, their 24-bit forms and the gap)
      # have no page-table entry. The page-fault file's instructions that
      # give their map meta bits: each step's label and the symbols exactly
      # one instruction of its block names. PGF-MM0's constant (the A-
      # constant the fault map step deposits) is checked to set both map
      # bits.
      DIRECT_LOWEST = "A-LOWEST-DIRECT-VIRTUAL-ADDRESS"
      MAP_STATUS_FIELD = "MAP-ACCESS-STATUS-AND-META-BITS"
      DIRECT_STEPS = {
        "lowest" => { at: "GET-MAP-BITS", names: [DIRECT_LOWEST, "GET-MAP-BITS-1"] },
        "meta_bits" => { at: "GET-MAP-BITS", names: %w[%%REGION-OLDSPACE-META-BIT %%REGION-EXTRA-PDL-META-BIT] },
        "written" => { at: "GET-MAP-BITS-1", names: %w[MD-WRITE-MAP] },
        "fault" => { at: "PGF-MAP-MISS", names: [DIRECT_LOWEST, "PGF-L2A"] },
        "fault_map" => { at: "PGF-MM0", names: ["VMA-WRITE-MAP", MAP_STATUS_FIELD] },
        # The level-1 map reload's fill of a new second-level block: only
        # the write enable, so each meta bit of a map miss reads clear.
        "invalid" => { at: "PGF-L1A", names: %w[VMA-WRITE-MAP MAP-WRITE-ENABLE-SECOND-LEVEL-WRITE] }
      }.freeze
      # The outcomes whose handler validates the map's meta bits (the
      # map_bits test label) before acting on them.
      VALIDATING = { "transport" => "TRANS-OLD0", "extra_pdl_check" => "EXTRA-PDL-TRAP-1" }.freeze

      # The handlers whose entry for map bit clear marks a pointer the read
      # barrier checks.
      BARRIER = %w[TRANS-OLD TRANS-OLD0 TRANS-OLDP-EVCP].freeze

      TEST_HEAD = /\A(?:JUMP|CALL|POPJ)-IF-BIT-(?<sense>SET|CLEAR)(?:-XCT-NEXT)?\z/
      JUMPS = %w[JUMP JUMP-XCT-NEXT].freeze

      List = LispReader::List
      Sym = LispReader::Sym
      Int = LispReader::Int

      module_function

      def extract(constants, parameters, transporter, page_fault, stack_closure, halt)
        files = { CONSTANTS => constants, PARAMETERS => parameters, TRANSPORTER => transporter,
                  PAGE_FAULT => page_fault, STACK_CLOSURE => stack_closure, HALT => halt }
        items = files.except(CONSTANTS).transform_values { Profile.microcode_items(_1) }
        list = data_types(constants)
        types = list.fetch("entries")
        index = dispatch_index(parameters, items[PARAMETERS])
        unused = unused_data_types(parameters, items[PARAMETERS], list:, index:)
        map_bits = map_bits(files, items)
        kinds = access_kinds(parameters, items[PARAMETERS], map_bits:)
        handlers = handlers(files, items)
        dispatches = TABLES.keys.map do |label|
          table(parameters, items[PARAMETERS], label:, types:, unused: unused.fetch("value"), index:, kinds:)
        end
        outcomes = actions(dispatches, kinds:)
        {
          "dispatch_index" => index, "unused_data_types" => unused, "map_bits" => map_bits,
          "i_arg_bits" => i_arg_bits(handlers), "access_kinds" => { "form" => "ASSIGN", "entries" => kinds },
          "handlers" => { "trap_restart" => TRAP_RESTART, "entries" => handlers },
          "forward_addresses" => forward_addresses(files, items),
          "dispatches" => dispatches,
          "old_space" => old_space(files, items, types:, unused: unused.fetch("value"), index:),
          "data_type_classes" => data_type_classes(dispatches), "actions" => outcomes,
          "direct_addresses" => direct_addresses(files, items, map_bits:, actions: outcomes)
        }
      end

      # -- Data types and the dispatch index -------------------------------

      # The data-type enumeration; its numbering must be 0, 1, 2, ... so that
      # the i-th entry has code i.
      def data_types(file)
        section = Profile.enumeration(file, DATA_TYPES)
        unless section.fetch("assignment").values_at("init", "delta") == [0, 1]
          raise ExtractError, "#{file.path}: #{DATA_TYPES} is not numbered 0, 1, 2, ..."
        end

        section
      end

      def dispatch_index(file, items)
        type = data_field(file, items, name: DATA_TYPE_FIELD)
        field = data_field(file, items, name: DISPATCH_FIELD)
        unless field.values_at("position", "size") == [type.fetch("position") - 1, type.fetch("size") + 1]
          raise ExtractError, "#{file.path}: #{DISPATCH_FIELD} is not #{DATA_TYPE_FIELD} and the bit below it"
        end

        { "status" => "derived", "data_type_field" => type, "dispatch_field" => field,
          "rule" => "entry = code * 2 + map bit: the dispatch field is the data type and the bit below it, " \
                    "which the dispatch's DISPATCH-ON-MAP-n modifier fills with map bit n of the page the word " \
                    "points to",
          "derived_from" => [DATA_TYPE_FIELD, DISPATCH_FIELD],
          "confirm" => "#{LOCKSTEP}: whether the CADR's dispatch replaces the field's low bit (pointer bit " \
                       "#{field.fetch("position")}) with the map bit or ORs the two, which differ only for a " \
                       "word with that bit set" }
      end

      # The one (DEF-DATA-FIELD name size position) among items.
      def data_field(file, items, name:)
        found = items.select { _1 in List[items: [Sym[name: "DEF-DATA-FIELD"], Sym[name: ^name], *]] }
        case found
        in [List[items: [_, _, Int[value: 1..32 => size], Int[value: 0..31 => position]], tail: nil] => item]
          { "name" => name, "position" => position, "size" => size, "citation" => file.cite(item) }
        else raise ExtractError, "#{file.path}: #{found.size} (DEF-DATA-FIELD #{name} size position), expected 1"
        end
      end

      # NQZUSD, (ASSIGN-EVAL NQZUSD (EVAL (- n (LENGTH Q-DATA-TYPES)))), where
      # n must be the number of codes the data-type field holds.
      def unused_data_types(file, items, list:, index:)
        types = list.fetch("entries")
        width = 1 << index.dig("data_type_field", "size")
        found = items.select { _1 in List[items: [Sym[name: "ASSIGN-EVAL"], Sym[name: UNUSED], *]] }
        unless found.size == 1 && types.size <= width && unused_formula?(found.first.items.last, width)
          raise ExtractError, "#{file.path}: #{UNUSED} is not one (ASSIGN-EVAL #{UNUSED} (EVAL (- #{width} " \
                              "(LENGTH #{DATA_TYPES})))) over at most #{width} data types"
        end

        { "name" => UNUSED, "value" => width - types.size, "status" => "derived", "citation" => file.cite(found.first),
          "rule" => "the number of data-type codes, #{width}, less the number of #{DATA_TYPES}",
          "derived_from" => [{ "name" => DATA_TYPES, "citation" => list.fetch("citation") }],
          "confirm" => "sys/ubin/ucadr.sym: the assembled value of #{UNUSED} (ucode.json)" }
      end

      # Whether form is (EVAL (- width (LENGTH Q-DATA-TYPES))).
      def unused_formula?(form, width)
        length = ->(term) { term in List[items: [Sym[name: "LENGTH"], Sym[name: DATA_TYPES]], tail: nil] }
        (form in List[items: [Sym[name: "EVAL"], List[items: [Sym[name: "-"], Int[value: ^width], term]]], tail: nil]) &&
          length.call(term)
      end

      # -- Map bits, access kinds, handlers --------------------------------

      def map_bits(files, items)
        MAP_BITS.map do |name, bit|
          field = data_field(files[PAGE_FAULT], items[PAGE_FAULT], name:)
          raise ExtractError, "#{PAGE_FAULT}: #{name} is not one bit" unless field.fetch("size") == 1

          test = one(files[TRANSPORTER], items[TRANSPORTER], label: bit[:tested_at], what: "test of #{bit[:test]}") do
            _1 in List[items: [Sym[name: /\APOPJ-IF-BIT-SET/], Sym[name: ^(bit[:test])], *]]
          end
          { "name" => name, "bit" => field.fetch("position"), "modifier" => "DISPATCH-ON-MAP-#{field.fetch("position")}",
            "set_means" => bit[:set_means], "citation" => field.fetch("citation"),
            "tested_at" => { "label" => bit[:tested_at], "citation" => files[TRANSPORTER].cite(test) } }
        end
      end

      # The access kinds: each ASSIGN whose PLUS names the dispatch field.
      # Every table must be named by one, and no name twice.
      def access_kinds(file, items, map_bits:)
        kinds = items.filter_map do |item|
          next unless item in List[items: [Sym[name: "ASSIGN"], Sym[name:], List[items: [Sym[name: "PLUS"], *terms]]],
                                   tail: nil]
          next unless terms.any? { _1 in Sym[name: DISPATCH_FIELD] }

          access_kind(file, item, name:, terms:, map_bits:)
        end
        unused = TABLES.keys - kinds.map { _1.fetch("dispatch") }
        raise ExtractError, "#{file.path}: no access kind dispatches through #{unused.join(", ")}" unless unused.empty?

        twice = kinds.map { _1.fetch("name") }.tally.select { |_, count| count > 1 }.keys
        raise ExtractError, "#{file.path}: access kinds #{twice.join(", ")} are assigned twice" unless twice.empty?

        kinds
      end

      def access_kind(file, item, name:, terms:, map_bits:)
        groups = terms.group_by do |term|
          case term
          in List[items: [Sym[name: "I-ARG"], Int[value: ^(0..MAX_I_ARG)]], tail: nil] then :i_arg
          in Sym[name: MAP_MODIFIER] then :map
          in Sym[name: symbol] if symbol == DISPATCH_FIELD || PLAIN_TERMS.include?(symbol) then :plain
          in Sym[name: symbol] if TABLES.key?(symbol) then :table
          else :other
          end
        end
        map, table, i_arg = groups.values_at(:map, :table, :i_arg)
        unless groups[:other].nil? && map&.size == 1 && table&.size == 1 && (i_arg.nil? || i_arg.size == 1)
          raise ExtractError, "#{file.path}:#{item.line}: #{name} is not one dispatch on #{DISPATCH_FIELD} with one " \
                              "map modifier, one table of #{TABLES.keys.join(", ")}, at most one I-ARG and no other terms"
        end

        bit = Integer(map.first.name[MAP_MODIFIER, :bit], 10)
        unless map_bits.any? { _1.fetch("bit") == bit }
          raise ExtractError, "#{file.path}:#{item.line}: #{name} dispatches on map bit #{bit}, not one of map_bits"
        end

        dispatch = table.first.name
        { "name" => name, "dispatch" => dispatch, "map_bit" => bit,
          "word" => terms.any? { _1 in Sym[name: "WRITE-MEMORY-DATA"] } ? "written" : "read",
          **i_arg_of(file, item, value: i_arg&.first&.items&.last&.value || 0, family: TABLES.fetch(dispatch), name:),
          "citation" => file.cite(item) }
      end

      # The I-ARG value and its bits, each of which the dispatch's handler
      # family must define.
      def i_arg_of(file, item, value:, family:, name:)
        bits = (0..MAX_I_ARG.bit_length).select { value[_1] == 1 }
        stray = bits - I_ARG_BITS.fetch(family).keys
        unless stray.empty?
          raise ExtractError, "#{file.path}:#{item.line}: #{name} sets I-ARG bits #{stray} no #{family} handler reads"
        end

        { "i_arg" => value, "i_arg_bits" => bits }
      end

      # Each handler with the I-ARG tests found in its block, which must be
      # its rules, and the label it continues at; then each ending, cited.
      def handlers(files, items)
        check_trap(files[TRANSPORTER], items[TRANSPORTER])
        found = HANDLERS.map do |label, handler|
          handler_entry(files.fetch(handler[:file]), items.fetch(handler[:file]), label:, handler:)
        end
        found + ENDS.map do |label, outcome|
          path = END_FILES.fetch(label)
          { "label" => label, "citation" => label_citation(files[path], items[path], label:), "family" => nil,
            "rules" => [], "otherwise" => outcome, "continues_at" => nil, "depends_on_word" => false }
        end
      end

      # The rules are the block's tests up to its last I-ARG test; tests of
      # the word after it belong to an otherwise that depends on the word.
      def handler_entry(file, items, label:, handler:)
        found = tests(file, block(file, items, label:))
        last = found.rindex { !_1.dig("rule", 0).is_a?(String) } || -1
        tests = found.take(last + 1)
        unless tests.map { _1.fetch("rule") } == handler[:rules]
          raise ExtractError, "#{file.path}: the tests at #{label} are not its rules #{handler[:rules]}"
        end
        if found.any? { _1.dig("rule", 0).is_a?(String) } && !handler[:depends_on_word]
          raise ExtractError, "#{file.path}: #{label} tests the word but is not marked as depending on it"
        end

        family = handler.fetch(:family, "transport")
        tests.each do |test|
          next if !test.dig("rule", 0).is_a?(Integer) || I_ARG_BITS.fetch(family).key?(test.dig("rule", 0))

          raise ExtractError, "#{file.path}:#{test.dig("citation", "line")}: #{label} tests an I-ARG bit no " \
                              "#{family} handler defines"
        end
        to = handler[:otherwise].is_a?(String) ? handler[:otherwise] : handler[:to]
        check_continuation(file, items, label:, to:) if to
        { "label" => label, "citation" => label_citation(file, items, label:), "family" => family,
          "rules" => tests.map { rule_entry(_1) }, "otherwise" => step(handler[:otherwise]),
          "continues_at" => handler[:to], "depends_on_word" => handler.fetch(:depends_on_word, false) }
      end

      # The block at label must reach to when no rule is taken: by its last
      # unconditional jump, or, without one, by falling through to the
      # labels that follow it.
      def check_continuation(file, items, label:, to:)
        body = block(file, items, label:)
        jump = body.reverse.find { (_1 in List[items: [Sym[name: String => head], Sym], tail: nil]) && JUMPS.include?(head) }
        after = items.drop(Profile.label_index(file, items, label:) + 1 + body.size).take_while { _1.is_a?(Sym) }
        reached = jump ? [jump.items.last.name] : after.map(&:name)
        return if reached.include?(to)

        raise ExtractError, "#{file.path}: #{label} does not continue at #{to}"
      end

      def rule_entry(test)
        tested, sense, target = test.fetch("rule")
        key, value = case tested
                     in String then ["word_field", tested]
                     in Integer then ["i_arg_bit", tested]
                     end
        { key => value, "when" => sense.to_s, "then" => step(target), **test.except("rule") }
      end

      def step(target) = target.is_a?(String) ? { "label" => target } : target

      # The tests of a block, in order, each a bit test (HEAD) of: an I-ARG
      # bit, (HEAD (BYTE-FIELD 1 bit) READ-I-ARG target); an I-ARG test
      # naming an A-constant and no bit field, (HEAD READ-I-ARG (A-CONSTANT
      # n) target), which TRANS-MONITOR uses and which tests bit 0 (the
      # A-source does not select the tested bit and the rotation is 0); or
      # a named field of the word, (HEAD (LISP-BYTE field) MD target). Any
      # other instruction naming READ-I-ARG is refused. A test that goes to
      # TRANS-REALLY-TRAP must call it, so that a restarted trap continues
      # in the handler.
      def tests(file, block)
        block.filter_map do |item|
          case item
          in List[items: [Sym[name: TEST_HEAD => head], List[items: [Sym[name: "BYTE-FIELD"], Int[value: 1],
                                                                      Int[value: 0..5 => bit]]],
                          Sym[name: "READ-I-ARG"], Sym[name: target]], tail: nil]
            bit_test(file, item, head:, rule: [bit, sense(head), target])
          in List[items: [Sym[name: TEST_HEAD => head], Sym[name: "READ-I-ARG"],
                          List[items: [Sym[name: "A-CONSTANT"], Int], tail: nil], Sym[name: target]], tail: nil]
            bit_test(file, item, head:, rule: [0, sense(head), target]).merge("evidence" => A_CONSTANT_TEST)
          in List[items: [Sym[name: TEST_HEAD => head], List[items: [Sym[name: "LISP-BYTE"], Sym[name: field]]],
                          Sym[name: "MD"], Sym[name: target]], tail: nil]
            bit_test(file, item, head:, rule: [field, sense(head), target])
          else
            next unless nodes(item).any? { _1 in Sym[name: "READ-I-ARG"] }

            raise ExtractError, "#{file.path}:#{item.line}: reads READ-I-ARG but is not a test of one I-ARG bit"
          end
        end
      end

      def bit_test(file, item, head:, rule:)
        if rule.last == TRAP_LABEL && !(head.start_with?("CALL-") && !head.end_with?("-XCT-NEXT"))
          raise ExtractError, "#{file.path}:#{item.line}: goes to #{TRAP_LABEL} without calling it before the next " \
                              "instruction"
        end

        { "rule" => rule, "citation" => file.cite(item) }
      end

      def sense(head) = head[TEST_HEAD, :sense].downcase.to_sym

      # TRANS-REALLY-TRAP must signal the error its outcome names.
      def check_trap(file, items)
        one(file, items, label: "TRANS-REALLY-TRAP", what: "(ERROR-TABLE #{TRAP.fetch("error")})") do
          _1 in List[items: [Sym[name: "ERROR-TABLE"], Sym[name: ^(TRAP.fetch("error"))]], tail: nil]
        end
      end

      def i_arg_bits(handlers)
        I_ARG_BITS.flat_map do |family, bits|
          bits.map do |bit, meaning|
            tested = handlers.select do |handler|
              handler.fetch("family") == family && handler.fetch("rules").any? { _1["i_arg_bit"] == bit }
            end
            { "family" => family, "bit" => bit, "meaning" => meaning, "tested_by" => tested.map { _1.fetch("label") } }
          end
        end
      end

      # -- Forward and direct addresses -----------------------------------

      # For each forward kind, the address the transport reads next, with
      # the handlers that forward so and the cited steps that compute it.
      def forward_addresses(files, items)
        file = files[TRANSPORTER]
        { "rule" => "the handler starts a read at the new address and returns to the dispatch instruction, which " \
                    "dispatches the word read there by the same access kind",
          "entries" => FORWARD_ADDRESSES.map do |kind, how|
            { "forward" => kind,
              "handlers" => HANDLERS.filter_map { |label, handler| label if handler[:otherwise] == forward(kind) },
              "address" => how[:address], "rule" => ADDRESS_RULES.fetch(how[:address]),
              "steps" => steps(file, items[TRANSPORTER], how[:steps].transform_values { { at: how[:at], names: _1 } }) }
          end }
      end

      # The map meta bits of an address at or above the lowest direct
      # address, and the outcome a word pointing there takes: its kind's
      # entry for map bit set, since the entry for map bit clear either has
      # the same outcome or validates the meta bits first, which sets them
      # for such an address, and dispatches again.
      def direct_addresses(files, items, map_bits:, actions:)
        file = files[PAGE_FAULT]
        check_fault_bits(file, items[PAGE_FAULT], map_bits:)
        actions.fetch("entries").each { check_direct(_1) }
        { "status" => "derived", "lowest" => DIRECT_LOWEST, "meta_bits" => "set",
          "rule" => "GET-MAP-BITS gives an address at or above #{DIRECT_LOWEST} both meta bits set instead of " \
                    "reading its region (lowest, meta_bits) and writes them to the map (written); a fault at an " \
                    "X-bus or Unibus address maps the page with both set (fault, fault_map), and one in the " \
                    "A-memory window writes no map; a map miss reads them clear (invalid). So a word pointing at " \
                    "an address whose 24-bit form is at or above it (a window, not the gap) takes its access kind's outcome for map bit set: each outcome for map bit " \
                    "clear is the same, or validates the bits first (#{VALIDATING.values.join(", ")}) and acts " \
                    "on them set",
          "outcome" => "map_bit_set", "derived_from" => %w[map_bits actions],
          "confirm" => "#{LOCKSTEP}, with words pointing into each window and its 24-bit form; a gap pointer " \
                       "(100000000 to 176775777) shares the map entry of the ordinary page 2^24 below it, so its " \
                       "outcome depends on the map's history and is outside this rule",
          "steps" => steps(file, items[PAGE_FAULT], DIRECT_STEPS) }
      end

      # PGF-MM0 maps a faulted direct address with a constant that must set
      # both map bits in the access, status and meta field it goes to.
      def check_fault_bits(file, items, map_bits:)
        field = data_field(file, items, name: MAP_STATUS_FIELD)
        constant = one(file, items, label: "PGF-MM0", what: "A-constant") do
          _1 in List[items: [List, List[items: [Sym[name: "A-CONSTANT"], Int]]], tail: nil]
        end
        value = constant.items.last.items.last.value
        return if map_bits.all? { value[_1.fetch("bit") - field.fetch("position")] == 1 }

        raise ExtractError, "#{file.path}:#{constant.line}: PGF-MM0 does not set both map meta bits"
      end

      def check_direct(kind)
        kind.fetch("entries").each do |entry|
          clear, set = entry.values_at("map_bit_clear", "map_bit_set").map { _1.except("handler") }
          next if clear == set || VALIDATING.key?(clear.fetch("action"))

          raise ExtractError, "#{kind.fetch("access")} #{entry.fetch("data_type")}: the outcome for map bit " \
                              "clear neither matches map bit set nor validates the map"
        end
      end

      # Each named step: the one instruction of its label's block that
      # names all its symbols, cited.
      def steps(file, items, wanted)
        wanted.map do |name, step|
          found = one(file, items, label: step[:at], what: "instruction naming #{step[:names].join(" ")}") do
            (step[:names] - names(_1)).empty?
          end
          { "name" => name, "label" => step[:at], "citation" => file.cite(found) }
        end
      end

      # -- Dispatch tables -------------------------------------------------

      # A table indexed by data type and map bit, its entries named.
      def table(file, items, label:, types:, unused:, index:, kinds:)
        found = Profile.dispatch(file, repeated(file, items, label:, unused:), label:)
        unless found.fetch("bits") == index.dig("dispatch_field", "size")
          raise ExtractError, "#{file.path}: #{label} has #{found.fetch("bits")} bits, not #{DISPATCH_FIELD}'s"
        end

        bits = kinds.select { _1.fetch("dispatch") == label }.map { _1.fetch("map_bit") }.uniq
        raise ExtractError, "#{file.path}: #{label} is dispatched on map bits #{bits}, expected one" unless bits.size == 1

        found.merge("map_bit" => bits.first, "entries" => found.fetch("entries").map do |entry|
          code, map = entry.fetch("value").divmod(2)
          { "data_type" => types[code]&.fetch("name"), "code" => code, "map_bit" => map,
            "target" => target(file, entry, default: found.fetch("default"), label:) }.merge(entry)
        end)
      end

      # items with each (REPEAT count item...) between label's START-DISPATCH
      # and the next END-DISPATCH replaced by count copies of its items, as
      # the microcode assembler does (CONS-LAP-REPEAT-1, sys/sys/cadrlp.lisp).
      # count is a number or NQZUSD.
      def repeated(file, items, label:, unused:)
        at = Profile.label_index(file, items, label:)
        stop = items.drop(at).index { _1 in List[items: [Sym[name: "END-DISPATCH"], *]] }
        raise ExtractError, "#{file.path}: #{label} has no (END-DISPATCH)" unless stop

        body = items[at, stop].flat_map do |item|
          case item
          in List[items: [Sym[name: "REPEAT"], count, *copied], tail: nil]
            [*copied] * repeat_count(file, item:, count:, unused:)
          else [item]
          end
        end
        items.take(at) + body + items.drop(at + stop)
      end

      def repeat_count(file, item:, count:, unused:)
        value = case count
                in Int[value:] then value
                in Sym[name: UNUSED] then unused
                else nil
                end
        return value if value && (0..MAX_REPEAT).cover?(value)

        raise ExtractError, "#{file.path}:#{item.line}: REPEAT count is not a number up to #{MAX_REPEAT} or #{UNUSED}"
      end

      # The label an entry goes to, nil when it drops through: an entry is
      # one target, or the flags P-BIT and R-BIT (with the table default)
      # that return to the dispatch's successor.
      def target(file, entry, default:, label:)
        symbols = entry.fetch("entry") + default
        case symbols - FLAGS
        in [] if (%w[P-BIT R-BIT] - symbols).empty? then nil
        in [String => target] unless symbols.include?("R-BIT") then target
        else raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{label} entry is neither one " \
                                 "target nor a drop-through"
        end
      end

      # -- Old space -------------------------------------------------------

      # The old-space dispatches, and each target's action with its label.
      def old_space(files, items, types:, unused:, index:)
        targets = OLD_SPACE_ACTIONS.map do |label, action|
          path = END_FILES.fetch(label, TRANSPORTER)
          { "label" => label, "action" => action, "citation" => label_citation(files[path], items[path], label:) }
        end
        { "dispatches" => old_space_dispatches(files[TRANSPORTER], items[TRANSPORTER], types:, unused:, index:),
          "targets" => targets }
      end

      def old_space_dispatches(file, items, types:, unused:, index:)
        OLD_SPACE.map do |label, how|
          site = one(file, items, label: how[:from], what: "(DISPATCH #{how[:field]} ... #{label})") do
            (_1 in List[items: [Sym[name: "DISPATCH"], Sym[name: ^(how[:field])], *rest]]) &&
              rest.any? { |term| term in Sym[name: ^label] }
          end
          table = Profile.dispatch(file, repeated(file, items, label:, unused:), label:)
          if how[:field] == DATA_TYPE_FIELD && table.fetch("bits") != index.dig("data_type_field", "size")
            raise ExtractError, "#{file.path}: #{label} has #{table.fetch("bits")} bits, not #{DATA_TYPE_FIELD}'s"
          end

          table.merge("field" => how[:field], "dispatched_at" => { "label" => how[:from], "citation" => file.cite(site) },
                      "entries" => table.fetch("entries").map { old_entry(file, _1, table:, types:, how:) })
        end
      end

      def old_entry(file, entry, table:, types:, how:)
        to = target(file, entry, default: table.fetch("default"), label: table.fetch("dispatch"))
        action = OLD_SPACE_ACTIONS.fetch(to) do
          raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{to.inspect} is not an old-space action"
        end
        named = how[:field] == DATA_TYPE_FIELD ? { "data_type" => types[entry.fetch("value")]&.fetch("name") } : {}
        named.merge(entry).merge("target" => to, "action" => action)
      end

      # -- Derived ---------------------------------------------------------

      # Per data type: read_barrier, for each transport table, whether its
      # entry for map bit clear goes to an old-space handler and differs
      # from the one for map bit set; and class, from D-TRANSPORT:
      # "pointer" under the barrier, "returned" when both entries drop
      # through, else "other" with its handlers.
      def data_type_classes(dispatches)
        by_table = dispatches.to_h { [_1.fetch("dispatch"), _1.fetch("entries")] }
        by_table.fetch("D-TRANSPORT").each_slice(2).map do |clear, set|
          barrier = TRANSPORT_TABLES.to_h { |label| [label, barrier?(by_table.fetch(label), clear.fetch("code"))] }
          targets = [clear, set].map { _1.fetch("target") }
          klass = if barrier.fetch("D-TRANSPORT") then "pointer"
                  elsif targets.all?(&:nil?) then "returned"
                  else "other"
                  end
          entry = { "data_type" => clear.fetch("data_type"), "code" => clear.fetch("code"), "class" => klass,
                    "read_barrier" => barrier }
          klass == "other" ? entry.merge("handlers" => targets.compact.uniq) : entry
        end
      end

      def barrier?(entries, code)
        clear, set = entries.values_at(2 * code, (2 * code) + 1).map { _1.fetch("target") }
        BARRIER.include?(clear) && clear != set
      end

      # For each access kind and data type, the outcome for each map bit.
      def actions(dispatches, kinds:)
        by_table = dispatches.to_h { [_1.fetch("dispatch"), _1.fetch("entries")] }
        { "status" => "derived",
          "rule" => "the access kind's dispatch entry for the data type and map bit; an entry with no target " \
                    "returns the word, and a handler's first rule whose I-ARG bit holds decides, else its otherwise",
          "derived_from" => %w[access_kinds dispatches handlers],
          "confirm" => "#{LOCKSTEP}; E8 for transport outcomes, which need old space",
          "entries" => kinds.map do |kind|
            { "access" => kind.fetch("name"), "map_bit" => kind.fetch("map_bit"),
              "entries" => cells(by_table.fetch(kind.fetch("dispatch")), bits: kind.fetch("i_arg_bits")) }
          end }
      end

      def cells(entries, bits:)
        entries.each_slice(2).map do |clear, set|
          { "data_type" => clear.fetch("data_type"), "code" => clear.fetch("code"),
            "map_bit_clear" => cell(clear.fetch("target"), bits), "map_bit_set" => cell(set.fetch("target"), bits) }
        end
      end

      # The outcome of a dispatch entry, naming the handler it goes to.
      def cell(target, bits) = target.nil? ? RETURN : { "handler" => target }.merge(outcome(target, bits))

      # The outcome of going to label with I-ARG bits set. The handler graph
      # is the fixed, acyclic HANDLERS table; every target was checked to be
      # a handler or an ending when its table was read.
      def outcome(label, bits)
        return ENDS.fetch(label) if ENDS.key?(label)

        handler = HANDLERS.fetch(label) { raise ExtractError, "#{PARAMETERS}: dispatch target #{label} is no handler" }
        rule = handler[:rules].find { |tested, sense, _| tested.is_a?(String) || bits.include?(tested) == (sense == :set) }
        # A test of the word reached first leaves the outcome to the word,
        # which the handler's otherwise names.
        return handler[:otherwise] if rule in [String, *]

        follow = rule ? rule.last : handler[:otherwise]
        follow.is_a?(String) ? outcome(follow, bits) : follow
      end

      # -- Helpers ---------------------------------------------------------

      def block(file, items, label:) =
        items.drop(Profile.label_index(file, items, label:) + 1).take_while { !_1.is_a?(Sym) }

      def label_citation(file, items, label:) = file.cite(items[Profile.label_index(file, items, label:)])

      # The one item of label's block that match accepts.
      def one(file, items, label:, what:, &match)
        found = block(file, items, label:).select(&match)
        raise ExtractError, "#{file.path}: #{found.size} #{what} at #{label}, expected 1" unless found.size == 1

        found.first
      end

      def nodes(form) = [].tap { |out| Profile.each_node(form) { |node, _| out << node } }

      def names(form) = nodes(form).filter_map { _1.name if _1.is_a?(Sym) }

      private_class_method :data_types, :dispatch_index, :data_field, :unused_data_types, :unused_formula?, :map_bits,
                           :access_kinds, :access_kind, :i_arg_of, :handlers, :handler_entry, :check_continuation,
                           :rule_entry, :step, :tests, :sense, :check_trap, :i_arg_bits, :forward_addresses,
                           :direct_addresses, :check_fault_bits, :check_direct, :steps, :table, :repeated,
                           :repeat_count, :target, :old_space, :old_space_dispatches, :old_entry,
                           :data_type_classes, :barrier?, :actions, :cells, :cell, :outcome, :block,
                           :label_citation, :one, :nodes, :names
    end
  end
end
