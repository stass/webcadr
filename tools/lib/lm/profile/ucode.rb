# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require_relative "../profile"
require_relative "../sources"
require_relative "symbol_file"

module LM
  module Profile
    # The ucode table: the microcode variables Lisp reaches through forwarded
    # value cells, the microcode's meters, the assembled microcode-323
    # symbols the profile names, and the microcode error table, from six
    # release files (docs/source-map.md).
    #
    # * The assembled symbol table (sys/ubin/ucadr.sym), read as the guest's
    #   loader reads it (SYM-HEADER-DISPATCH and READ-OCTAL in
    #   sys/sys2/usymld.lisp): in base 8, a -4 header and the assembler
    #   state, a -2 header and (name memory value) triples, then -1
    #   (SymbolFile). It gives the microcode version and the address of
    #   every label and register.
    # * The constants file (sys/cold/qcom.lisp) lists the variables
    #   (A-MEMORY-LOCATION-NAMES, and M-MEMORY-LOCATION-NAMES, each with a
    #   PUTPROP of its forwarding address) and the meters
    #   (A-MEMORY-COUNTER-BLOCK-NAMES), and defines A-MEMORY-VIRTUAL-ADDRESS,
    #   whose literal must equal the microcode's LOWEST-A-MEM-VIRTUAL-ADDRESS.
    # * The cold-load builder (sys/cold/coldut.lisp) forwards the variables'
    #   value cells: STORE-MEM-LOCATION gives the forward's data type, and
    #   every call of it must be one of the three kinds STORE-A-MEM-
    #   LOCATION-NAMES makes: a loop over the A-memory list from a first
    #   index, a loop over the M-memory list by property, or a store of one
    #   quoted name. The meters are not forwarded.
    # * The error table (sys/ubin/ucadr.tbl), written in base 8 by
    #   WRITE-ERROR-TABLE (sys/sys/cadrlp.lisp): its version and entries.
    #   ANNOTATIONS, the entry names the error handler files apart from the
    #   errors, are written from ASSURE-TABLE-PROCESSED in sys/eh/eh.lisp,
    #   which the reader cannot read whole.
    # * The microload records (docs/microcode-engine.md 3.6) join two
    #   things: the key, which is the SHA-256 profiles/100/sources.lock
    #   records for the committed control-store contents of a microload
    #   (tests/fixtures/100/microload), and the symbol file's addresses of
    #   the dispatch table and registers the reference's boundary record
    #   reads (docs/reference.md, Boundary and State and digest). The lock
    #   and the contents are not release files, so they are read here and
    #   not listed in SOURCES. The symbol file and the contents are
    #   separate artifacts, so a record is written only when the contents
    #   hold the boundary dispatches the symbols describe (microloads).
    #
    # Forms are matched as plain data (datum): a symbol is its name, an
    # integer itself, a proper list an array and 'x the list (QUOTE x).
    module Ucode
      CONSTANTS = "sys/cold/qcom.lisp"
      COLD_LOAD = "sys/cold/coldut.lisp"
      SYMBOLS = SymbolFile::PATH
      ERRORS = "sys/ubin/ucadr.tbl"
      LOADER = "sys/sys2/usymld.lisp"
      ASSEMBLER = "sys/sys/cadrlp.lisp"
      # The release files extract reads, each with its reader options. The
      # symbol and error files have no attribute line; their reader and
      # writer bind the base to 8.
      SOURCES = { CONSTANTS => {}, COLD_LOAD => {}, SYMBOLS => { base: 8 }, ERRORS => { base: 8 },
                  LOADER => {}, ASSEMBLER => {} }.freeze
      ORDER = %w[version symbol_file a_memory_virtual_address forwarding a_memory_variables m_memory_variables
                 other_forwarded meters symbols continuation_tokens microloads error_table].freeze

      NUMBER = SymbolFile::NUMBER
      VERSION_SYMBOL = "VERSION-NUMBER"
      BASE_SYMBOL = "LOWEST-A-MEM-VIRTUAL-ADDRESS"
      METER_BASE_SYMBOL = "A-COUNTER-BLOCK-BASE"
      # The A-memory variable holding the meters' first A-memory index.
      METER_POINTER = "%COUNTER-BLOCK-A-MEM-ADDRESS"
      # Labels the reference trace needs: the macroinstruction loop.
      TRACE_LABELS = %w[QMLP].freeze
      # A continuation token: the return address of a microcode call that
      # a saved micro-stack block can hold (design 5.4), as an I-memory
      # label and an offset in microinstructions, the address the contracts
      # state for it (octal) and the contract file and section that name
      # its continuation. The misc destination tokens M-T-TO-STACK, QMDDL
      # and QMDDR are the returns of the CALL 0 that each destination's
      # dispatch target makes (uc-macrocode 516-520, 797-799); M-T-TO-CPDL
      # and POP-PP-J are pushed by name (MICRO-STACK-DATA-PUSH, uc-arith).
      Token = Data.define(:label, :offset, :address, :contract)
      INSTRUCTIONS = "docs/microcode-notes/instruction-contract.md"
      STACK_GROUPS = "docs/microcode-notes/stack-group-contract.md"
      NONLOCAL = "docs/microcode-notes/nonlocal-contract.md"
      CALLEE = "docs/microcode-notes/callee-contract.md"
      NUMBERS = "docs/microcode-notes/numbers-contract.md"
      # The one registry of the tokens the contracts name. Each offset is
      # counted from the label in the microcode source: a CALL returns to
      # the instruction after it, a CALL-XCT-NEXT to the one after that,
      # and a TRANSPORT dispatch pushes its own address (the walk of the
      # higher-context rows, uc-stack-closure 676-714; DISPATCH-PUSH-OWN-ADDRESS
      # in the TRANSPORT definition, uc-parameters 320-321).
      # The extractor checks that label plus offset is the stated address.
      CONTINUATION_TOKENS = [
        Token.new(label: "M-T-TO-STACK", offset: 0, address: 0o444, contract: "#{STACK_GROUPS} 7.4"),
        Token.new(label: "QMDDL", offset: 0, address: 0o665, contract: "#{STACK_GROUPS} 7.4"),
        Token.new(label: "QMDDR", offset: 0, address: 0o1530, contract: "#{STACK_GROUPS} 7.4"),
        Token.new(label: "PUSH-CDR-IF-CAR-EQUAL", offset: 0o7, address: 0o635, contract: "#{INSTRUCTIONS} 17.10"),
        Token.new(label: "PUSH-CDR-IF-CAR-EQUAL", offset: 0o13, address: 0o641, contract: "#{INSTRUCTIONS} 17.3"),
        Token.new(label: "XUWR1", offset: 1, address: 0o2535, contract: "#{NONLOCAL} 9.6"),
        Token.new(label: "UAPLY4R", offset: 1, address: 0o3116, contract: "#{CALLEE} 12.4"),
        Token.new(label: "XEQUALP-COMMON", offset: 0o6, address: 0o6461, contract: "#{INSTRUCTIONS} 17.10"),
        Token.new(label: "XEQUALP-COMMON", offset: 0o11, address: 0o6464, contract: "#{INSTRUCTIONS} 17.10"),
        Token.new(label: "XEQUAL-CDR", offset: 0, address: 0o6466, contract: "#{INSTRUCTIONS} 17.3"),
        Token.new(label: "XEQUAL-CDR", offset: 0o3, address: 0o6471, contract: "#{INSTRUCTIONS} 17.10"),
        Token.new(label: "XEQUAL-CDR", offset: 0o6, address: 0o6474, contract: "#{INSTRUCTIONS} 17.10"),
        Token.new(label: "XEQUAL-SLOW-RECURSE-1", offset: 0o5, address: 0o6511, contract: "#{INSTRUCTIONS} 17.7"),
        Token.new(label: "XEQUAL-ARRAY-BOTH-BITVEC", offset: 0o7, address: 0o6572, contract: "#{INSTRUCTIONS} 17.7"),
        Token.new(label: "M-T-TO-CPDL", offset: 0, address: 0o13416, contract: "#{NUMBERS} 6.5"),
        Token.new(label: "POP-PP-J", offset: 0, address: 0o13506, contract: "#{NUMBERS} 6.5"),
        Token.new(label: "XSTORE-IN-HIGHER-CONTEXT", offset: 1, address: 0o20653, contract: "#{CALLEE} 4.3"),
        Token.new(label: "XLOCATE-IN-HIGHER-CONTEXT", offset: 1, address: 0o20660, contract: "#{CALLEE} 4.3"),
        Token.new(label: "XLOAD-FROM-HIGHER-CONTEXT-1", offset: 2, address: 0o20667, contract: "#{CALLEE} 4.3"),
        Token.new(label: "XLOAD-FROM-HIGHER-CONTEXT-2", offset: 2, address: 0o20675, contract: "#{CALLEE} 4.3"),
        Token.new(label: "XLOAD-FROM-HIGHER-CONTEXT-3", offset: 0, address: 0o20710, contract: "#{CALLEE} 4.3")
      ].freeze
      # The microloads the table holds a record for, by partition name: the
      # committed file holding the whole control store as the microload
      # leaves it, each word 8 bytes, least significant first. The engine's
      # digest of a control store is the SHA-256 of exactly those bytes, so
      # the file's SHA-256 in the lock is the record's key.
      MICROLOADS = { "MCR1" => "tests/fixtures/100/microload/mcr1.imem" }.freeze
      # A contents file: its path, the SHA-256 the lock records for it and
      # its bytes.
      Contents = Data.define(:path, :sha256, :bytes)
      LOCK = "profiles/100/sources.lock"
      WORD_BYTES = 8
      KEY = "control_store_sha256: the SHA-256 of the control-store words in address order, each as " \
            "#{WORD_BYTES} bytes, least significant first, which is the SHA-256 of the contents file"
      # A macroinstruction boundary is a DISPATCH through this dispatch
      # table; the boundary record reads these registers, each in its
      # memory, for the values named (docs/reference.md).
      BOUNDARY = "OPDTB"
      BOUNDARY_DEFINITIONS = "docs/reference.md, Boundary and State and digest"
      INSTRUCTION_REGISTER = "M-INST-BUFFER"
      BOUNDARY_REGISTERS = { INSTRUCTION_REGISTER => ["M-MEM", %w[inst]],
                             "M-AP" => ["M-MEM", %w[fp]],
                             "A-PDL-BUFFER-VIRTUAL-ADDRESS" => ["A-MEM", %w[sp fp]],
                             "A-PDL-BUFFER-HEAD" => ["A-MEM", %w[sp fp]] }.freeze
      # Microinstruction fields (cadr.json fields): the opcode, whose code 2
      # is DISPATCH; the M source; a DISPATCH's dispatch address; the
      # miscellaneous function; the rotation's top bit.
      OPCODE = (43..44)
      DISPATCH = 2
      M_SOURCE = (26..31)
      DISPATCH_ADDRESS = (12..22)
      MISC = (10..11)
      ROTATION_TOP = (4..4)
      # Miscellaneous function 3 on a DISPATCH: LC chooses the halfword of
      # the M source the byte is taken from. (Function 2 would make the
      # word a dispatch-memory write and not a dispatch.)
      HALFWORD_BY_LC = 3
      # A virtual address fits the pointer field (word.json %%Q-POINTER).
      POINTER_BITS = 25

      A_VARIABLES = "A-MEMORY-LOCATION-NAMES"
      METERS = "A-MEMORY-COUNTER-BLOCK-NAMES"
      M_VARIABLES = "M-MEMORY-LOCATION-NAMES"
      COMMUNICATION_AREA = "SYSTEM-COMMUNICATION-AREA-QS"
      BASE_CONSTANT = "A-MEMORY-VIRTUAL-ADDRESS"
      FORWARDING_PROPERTY = "FORWARDING-VIRTUAL-ADDRESS"
      STORE = "STORE-MEM-LOCATION"
      STORES = "STORE-A-MEM-LOCATION-NAMES"
      ERROR_TABLE = "MICROCODE-ERROR-TABLE"
      ERROR_TABLE_VERSION = "MICROCODE-ERROR-TABLE-VERSION-NUMBER"
      RESTART = "RESTART"

      # Error-table entry names ASSURE-TABLE-PROCESSED (sys/eh/eh.lisp)
      # files in lists of their own, with what it keeps; every other entry
      # is an error description. Prose written from that function.
      ANNOTATIONS = {
        RESTART => "(name . address + 1) in RESTART-LIST: the first argument names a restart at the next address",
        "CALLS-SUB" => "(address . first argument) in CALLS-SUB-LIST",
        "ARG-POPPED" => "(address . arguments) in ARG-POPPED-LIST",
        "DEFAULT-ARG-LOCATIONS" => "the arguments, without the address, in DEFAULT-ARG-LOCATIONS-LIST",
        "STACK-WORDS-PUSHED" => "(address . first argument) in STACK-WORDS-PUSHED-LIST"
      }.freeze
      ANNOTATIONS_SOURCE = { "file" => "sys/eh/eh.lisp", "function" => "ASSURE-TABLE-PROCESSED" }.freeze
      # What an entry's address is, from the assembler's comment on the
      # error table (sys/sys/cadrlp.lisp, near its start).
      ADDRESS_MEANING = "the I-memory address of the microinstruction before the entry's ERROR-TABLE pseudo-op"

      E9_CONFIRM = "E9: in the booted LOD2 world follow the value cells of three listed variables and check " \
                   "each holds the forward to the virtual address given"
      METER_CONFIRM = "E9: in the booted LOD2 world read #{METER_POINTER} and check it equals first"
      E7_CONFIRM = "E7: trace one type error and check the error handler finds the trap address in this table"
      VERSION_CONFIRM = "E1: read %MICROCODE-VERSION-NUMBER in the booted world"


      module_function

      # The table's sections, in a fixed order, from the files in SOURCES
      # and the lock's entries for MICROLOADS. tokens and contents are
      # replaced only by tests.
      def extract(*files, tokens: CONTINUATION_TOKENS, contents: committed_contents)
        by_path = files.to_h { [_1.path, _1] }
        file = ->(path) { by_path.fetch(path) { raise ExtractError, "#{path} was not read" } }
        constants = file[CONSTANTS]
        sizes = SymbolFile.memory_sizes(constants)
        symbols = SymbolFile.read(file[SYMBOLS], sizes:)
        errors = error_table(file[ERRORS], assembler: file[ASSEMBLER], sizes:)
        base = a_memory_virtual_address(constants, symbols:)
        stores = cold_load_stores(file[COLD_LOAD])
        layout = { symbols:, base:, sizes: }
        a_variables = listed(constants, A_VARIABLES, first: stores.fetch(:a_first), **layout)
        sections = {
          "version" => version(symbols, errors: file[ERRORS]),
          "symbol_file" => symbol_file(file[SYMBOLS], loader: file[LOADER], symbols:),
          "a_memory_virtual_address" => base,
          "forwarding" => forwarding(file[COLD_LOAD], stores:),
          "a_memory_variables" => a_variables.merge("status" => "derived", "confirm" => E9_CONFIRM),
          "m_memory_variables" => m_memory_variables(constants, **layout),
          "other_forwarded" => other_forwarded(file[COLD_LOAD], stores.fetch(:quoted), constants:),
          "meters" => meters(constants, a_variables:, **layout),
          "symbols" => named_symbols(symbols, errors:),
          "continuation_tokens" => continuation_tokens(symbols, tokens:, sizes:),
          "microloads" => microloads(symbols, contents:, sizes:),
          "error_table" => errors
        }
        unique_names(sections.values_at("a_memory_variables", "m_memory_variables", "other_forwarded", "meters"))
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # node as plain data: a symbol's name, an integer, an array for a
      # proper list, (QUOTE x) for 'x. Anything else is refused.
      def datum(node, file:)
        case node
        in LispReader::Sym then node.name
        in LispReader::Int then node.value
        in LispReader::List[items:, tail: nil] then items.map { datum(_1, file:) }
        in LispReader::Prefixed[kind: :quote, form:] then ["QUOTE", datum(form, file:)]
        else raise ExtractError, "#{file.path}:#{node.line}: unexpected #{node.class.name.split("::").last} form"
        end
      end

      # The microcode's version and the error table's, which the error
      # handler requires to agree.
      def version(symbols, errors:)
        microcode = SymbolFile.fetch(symbols, VERSION_SYMBOL, memory: NUMBER)
        form = errors.forms.first
        table = case datum(form, file: errors)
                in ["SETQ", ERROR_TABLE_VERSION, Integer => value] then value
                else raise ExtractError, "#{errors.path}: does not start with (SETQ #{ERROR_TABLE_VERSION} n)"
                end
        section = { "microcode" => microcode.value, "citation" => microcode.citation,
                    "error_table" => table, "error_table_citation" => errors.cite(form) }
        return section if microcode.value == table

        section.merge("status" => "unverified", "confirm" => VERSION_CONFIRM)
      end

      # The symbol file's layout as its loader reads it, with counts.
      def symbol_file(file, loader:, symbols:)
        { "file" => file.path, "base" => 8,
          "reader" => cite_defun(loader, "SYM-HEADER-DISPATCH"),
          "base_citation" => cite_defun(loader, "READ-OCTAL"),
          "blocks" => [{ "header" => -4, "holds" => "the assembler state, one form" },
                       { "header" => -2, "holds" => "symbols, each a name, a memory and a value" },
                       { "header" => -1, "holds" => "end of file" }],
          "symbols" => symbols.size,
          "memories" => symbols.each_value.map(&:memory).tally.sort.to_h }
      end

      # A-MEMORY-VIRTUAL-ADDRESS is written as the low 25 bits (PPSS 0031)
      # of a literal, which must equal the microcode's value.
      def a_memory_virtual_address(constants, symbols:)
        call = defconst(constants, BASE_CONSTANT)
        microcode = SymbolFile.fetch(symbols, BASE_SYMBOL, memory: NUMBER)
        literal = case datum(call, file: constants)
                  in [_, _, ["%P-LDB-OFFSET", 0o0031, Integer => literal, 1]] then literal
                  else raise ExtractError, "#{constants.path}:#{call.line}: #{BASE_CONSTANT} is not (%P-LDB-OFFSET 0031 n 1)"
                  end
        unless (0...(1 << POINTER_BITS)).cover?(microcode.value)
          raise ExtractError, "#{SYMBOLS}: #{BASE_SYMBOL} does not fit #{POINTER_BITS} bits"
        end

        agree = (literal & ((1 << POINTER_BITS) - 1)) == microcode.value
        { "value" => microcode.value, "citation" => microcode.citation,
          "constant" => BASE_CONSTANT, "literal" => literal, "constant_citation" => constants.cite(call),
          "status" => agree ? "derived" : "unverified",
          "rule" => "#{BASE_CONSTANT} is the low #{POINTER_BITS} bits of its literal, which equal #{BASE_SYMBOL}",
          **(agree ? {} : { "conflicts_with" => [BASE_CONSTANT] }),
          "confirm" => "E9: read #{BASE_CONSTANT} in the booted world" }
      end

      # Every STORE-MEM-LOCATION call of the cold load, sorted by kind: the
      # loop over the A-memory list (:a_loop, with its first index
      # :a_first), the loop over the M-memory list (:m_loop) and the stores
      # of a quoted name (:quoted). A call of any other kind is refused, so
      # the kinds cover every forward the cold load makes.
      def cold_load_stores(cold)
        stores = defun(cold, STORES)
        a_loop, a_first = one_loop(cold, stores, A_VARIABLES) { a_memory_loop(_1, file: cold) }
        m_loop, = one_loop(cold, stores, M_VARIABLES) { [_1] if m_memory_loop(_1, file: cold) }
        in_loops = [a_loop, m_loop].flat_map { |loop| nodes_in(loop) { _1 if store_call?(_1) } }
        others = cold.forms.flat_map { |form| nodes_in(form) { _1 if store_call?(_1) } }
                     .reject { |call| in_loops.any? { _1.equal?(call) } }
        bad = others.find { !(datum(_1, file: cold) in [_, ["QUOTE", String], _]) }
        if bad
          raise ExtractError, "#{cold.path}:#{bad.line}: #{STORE} call is neither in a list loop nor of a quoted name"
        end

        { a_loop:, a_first:, m_loop:, quoted: others }
      end

      # The one node of stores the block maps to [node, value...].
      def one_loop(cold, stores, list, &)
        case nodes_in(stores, &)
        in [found] then found
        else raise ExtractError, "#{cold.path}:#{stores.line}: expected one loop over #{list}"
        end
      end

      def store_call?(node) = (node in LispReader::List[items: [LispReader::Sym[name: STORE], *]])

      # [node, n] for a DO over the A-memory list (stepped by CDR, ended
      # when empty) whose location variable starts at (+ n
      # A-MEMORY-VIRTUAL-ADDRESS), steps by 1+ and is stored for each name;
      # nil for any other node.
      def a_memory_loop(node, file:)
        return nil unless node.is_a?(LispReader::List)

        case datum(node, file:)
        in ["DO", [[var, A_VARIABLES, ["CDR", ^var]], [loc, ["+", Integer => first, BASE_CONSTANT], ["1+", ^loc]]],
            [["NULL", ^var]], [STORE, ["CAR", ^var], ^loc]]
          [node, first]
        else nil
        end
      rescue ExtractError
        nil
      end

      # Whether node is an old-style DO over the M-memory list (stepped by
      # CDR, ended when empty) storing each name at its
      # FORWARDING-VIRTUAL-ADDRESS property.
      def m_memory_loop(node, file:)
        return false unless node.is_a?(LispReader::List)

        datum(node, file:) in ["DO", var, M_VARIABLES, ["CDR", ^var], ["NULL", ^var],
                               [STORE, ["CAR", ^var], ["GET", ["CAR", ^var], ["QUOTE", FORWARDING_PROPERTY]]]]
      rescue ExtractError
        false
      end

      # How the cold load forwards the variables' value cells: the data
      # type of the forward STORE-MEM-LOCATION stores in a value cell, the
      # A-memory index of the first listed variable, and the property
      # holding each M-memory variable's virtual address.
      def forwarding(cold, stores:)
        definition = defun(cold, STORE)
        type = case datum(definition, file: cold)
               in [_, _, [name, location],
                   ["STOREIN-Q-VALUE-CELL", ^name, ["VMAKE-POINTER", String => type, ^location]]]
                 type
               else raise ExtractError, "#{cold.path}:#{definition.line}: #{STORE} does not store one forward"
               end
        { "forward" => type, "forward_citation" => cold.cite(definition),
          "a_memory_first" => stores.fetch(:a_first), "citation" => cold.cite(stores.fetch(:a_loop)),
          "m_memory_property" => FORWARDING_PROPERTY, "m_memory_citation" => cold.cite(stores.fetch(:m_loop)) }
      end

      # The stores of a quoted name: each at origin plus the value of a
      # system-communication-area word.
      def other_forwarded(cold, quoted, constants:)
        area = Profile.enumeration(constants, COMMUNICATION_AREA).fetch("entries")
        entries = quoted.map do |node|
          origin, word = case datum(node, file: cold)
                         in [_, _, ["+", Integer => origin, String => word]] then [origin, word]
                         else raise ExtractError, "#{cold.path}:#{node.line}: store is not at (+ origin word)"
                         end
          index = area.find { _1.fetch("name") == word }
          raise ExtractError, "#{cold.path}:#{node.line}: #{word} is not in #{COMMUNICATION_AREA}" unless index

          address = origin + index.fetch("value")
          raise ExtractError, "#{cold.path}:#{node.line}: #{address} is not a virtual address" unless pointer?(address)

          { "name" => datum(node, file: cold).dig(1, 1), "origin" => origin, "word" => word,
            "index" => index.fetch("value"), "virtual_address" => address, "citation" => cold.cite(node),
            "word_citation" => index.fetch("citation") }
        end
        { "rule" => "virtual_address = origin + the word's value in #{COMMUNICATION_AREA}", "entries" => entries }
      end

      # A list of names at consecutive A-memory locations from first: each
      # entry with its A-memory index, virtual address and, as a
      # cross-reference, the microcode's A-memory symbols at that index.
      def listed(constants, list_name, first:, symbols:, base:, sizes:)
        list = Profile.defconst_list(constants, list_name)
        labels = labels_by_address(symbols)
        entries = list.items.each_with_index.map do |item, index|
          name = list_symbol(item, file: constants, list: list_name)
          address = first + index
          unless (0...sizes.fetch("A-MEM")).cover?(address)
            raise ExtractError, "#{constants.path}:#{name.line}: #{name.name} lies outside A memory"
          end

          entry(name.name, address:, base:, microcode: labels.fetch(["A-MEM", address], []),
                           citation: constants.cite(name))
        end
        { "list" => list_name, "citation" => constants.cite(list), "first" => first,
          "rule" => "a_memory = first + position in the list; virtual_address = base + a_memory",
          "entries" => entries }
      end

      # The meters: not forwarded, but read at the A-memory index the
      # A-memory variable METER_POINTER holds, which the microcode
      # initializes to its counter block's base.
      def meters(constants, a_variables:, symbols:, base:, sizes:)
        first = SymbolFile.fetch(symbols, METER_BASE_SYMBOL, memory: "A-MEM")
        pointer = a_variables.fetch("entries").find { _1.fetch("name") == METER_POINTER }
        raise ExtractError, "#{CONSTANTS}: #{METER_POINTER} is not in #{A_VARIABLES}" unless pointer

        listed(constants, METERS, first: first.value, symbols:, base:, sizes:)
          .merge("first_symbol" => first.to_h, "pointer" => METER_POINTER, "pointer_a_memory" => pointer.fetch("a_memory"),
                 "status" => "derived", "confirm" => METER_CONFIRM)
      end

      # The M-memory variables, each forwarded to the address its PUTPROP
      # gives, with the microcode's M- and A-memory symbols at that index.
      def m_memory_variables(constants, symbols:, base:, sizes:)
        list = Profile.defconst_list(constants, M_VARIABLES)
        labels = labels_by_address(symbols)
        properties = forwarding_properties(constants)
        names = list.items.map { list_symbol(_1, file: constants, list: M_VARIABLES).name }
        stray = properties.keys - names
        raise ExtractError, "#{constants.path}: #{FORWARDING_PROPERTY} given for #{stray.join(", ")}" unless stray.empty?

        entries = names.map do |name|
          node, address = properties.fetch(name) do
            raise ExtractError, "#{constants.path}: no #{FORWARDING_PROPERTY} for #{name}"
          end
          unless (0...sizes.fetch("M-MEM")).cover?(address)
            raise ExtractError, "#{constants.path}:#{node.line}: #{name} is not forwarded into M memory"
          end

          microcode = %w[M-MEM A-MEM].flat_map { labels.fetch([_1, address], []) }
          entry(name, address:, base:, microcode:, citation: constants.cite(node))
        end
        { "list" => M_VARIABLES, "citation" => constants.cite(list), "status" => "derived",
          "rule" => "a_memory from the name's #{FORWARDING_PROPERTY} property, base + a_memory",
          "confirm" => E9_CONFIRM, "entries" => entries }
      end

      # Every PUTPROP of FORWARDING-VIRTUAL-ADDRESS, by name: each a
      # top-level (PUTPROP 'name (+ A-MEMORY-VIRTUAL-ADDRESS n) 'property),
      # as [node, n], one per name.
      def forwarding_properties(constants)
        calls = constants.nodes.select do
          _1 in LispReader::List[items: [LispReader::Sym[name: "PUTPROP"], _, _,
                                         LispReader::Prefixed[kind: :quote,
                                                              form: LispReader::Sym[name: FORWARDING_PROPERTY]]]]
        end
        calls.each_with_object({}) do |call, by_name|
          name, address = case datum(call, file: constants)
                          in [_, ["QUOTE", String => name], ["+", BASE_CONSTANT, Integer => address], _]
                            [name, address]
                          else raise ExtractError, "#{constants.path}:#{call.line}: #{FORWARDING_PROPERTY} " \
                                                   "is not (+ #{BASE_CONSTANT} n)"
                          end
          unless constants.forms.any? { _1.equal?(call) } && !by_name.key?(name)
            raise ExtractError, "#{constants.path}:#{call.line}: #{FORWARDING_PROPERTY} for #{name} is not " \
                                "the one top-level PUTPROP"
          end

          by_name[name] = [call, address]
        end
      end

      def entry(name, address:, base:, microcode:, citation:)
        { "name" => name, "a_memory" => address, "virtual_address" => base.fetch("value") + address,
          "microcode" => microcode.map { _1.to_h.slice("name", "citation") }, "citation" => citation }
      end

      def labels_by_address(symbols) = symbols.each_value.group_by { [_1.memory, _1.value] }

      def pointer?(address) = (0...(1 << POINTER_BITS)).cover?(address)

      # A name may be listed once across the variable and meter sections.
      def unique_names(sections)
        names = sections.flat_map { |section| section.fetch("entries").map { _1.fetch("name") } }
        repeated = names.tally.select { _2 > 1 }.keys
        raise ExtractError, "#{CONSTANTS}: listed more than once: #{repeated.join(", ")}" unless repeated.empty?
      end

      # The symbols the profile names: TRACE_LABELS, then every symbol an
      # error-table argument mentions that the symbol file defines (a match
      # by name only; a restart's name is not looked up), in first-use order.
      def named_symbols(symbols, errors:)
        trace = TRACE_LABELS.map { [SymbolFile.fetch(symbols, _1, memory: "I-MEM"), "trace"] }
        mentioned = errors.fetch("entries").reject { _1.fetch("name") == RESTART }
                          .flat_map { [_1.fetch("arguments")].flatten.grep(String) }
                          .uniq.filter_map { symbols[_1] }.map { [_1, "error_table"] }
        entries = (trace + mentioned).group_by(&:first).map do |symbol, uses|
          { **symbol.to_h.except("citation"), "uses" => uses.map(&:last), "citation" => symbol.citation }
        end
        { "entries" => entries }
      end

      # Each token's address: its I-memory label's value plus its offset,
      # which must be the address the token states, named LABEL or
      # LABEL+offset (octal), citing the label's symbol.
      def continuation_tokens(symbols, tokens:, sizes:)
        entries = tokens.map do |token|
          symbol = SymbolFile.fetch(symbols, token.label, memory: "I-MEM")
          value = symbol.value + token.offset
          name = token.offset.zero? ? token.label : "#{token.label}+#{token.offset.to_s(8)}"
          raise ExtractError, "#{SYMBOLS}: #{name} is past I-MEM" unless value < sizes.fetch("I-MEM")
          unless value == token.address
            raise ExtractError, "#{SYMBOLS}: #{name} is #{value.to_s(8)}, not the stated #{token.address.to_s(8)}"
          end

          { "name" => name, "label" => token.label, "offset" => token.offset, "value" => value,
            "contract" => token.contract, "citation" => symbol.citation }
        end
        repeated = entries.map { _1.fetch("value") }.tally.select { _2 > 1 }.keys
        raise ExtractError, "continuation tokens repeat #{repeated.join(", ")}" unless repeated.empty?

        { "entries" => entries }
      end

      # The committed control-store contents of each of MICROLOADS, by
      # partition name, with the SHA-256 the lock records for the file.
      def committed_contents
        root = File.expand_path("../../../..", __dir__)
        lock = Sources.parse_lock(File.read(File.join(root, LOCK)))
        MICROLOADS.transform_values do |path|
          fixture = lock.fixtures.find(-> { raise ExtractError, "#{LOCK} has no fixture #{path}" }) { _1.path == path }
          Contents.new(path:, sha256: fixture.sha256, bytes: File.binread(File.join(root, path)))
        end
      end

      # One record per microload: its key, the boundary's dispatch table and
      # the registers the boundary record reads, each the symbol file's
      # symbol in the memory stated. A record is refused unless its
      # contents are the file the lock records, hold the whole control
      # store (else the file's SHA-256 is not the digest the engine
      # computes) and hold the boundary dispatches the symbols describe.
      def microloads(symbols, contents:, sizes:)
        entries = contents.map do |name, store|
          boundary = SymbolFile.fetch(symbols, BOUNDARY, memory: "D-MEM")
          registers = registers(symbols)
          source = registers.find { _1.fetch("name") == INSTRUCTION_REGISTER }.fetch("value")
          words = control_store(store, words: sizes.fetch("I-MEM"))
          check_boundary_dispatches(words, path: store.path, table: boundary.value, source:)
          { "name" => name, "contents" => store.path, "control_store_sha256" => store.sha256,
            "boundary" => boundary.to_h, "registers" => registers }
        end
        { "key" => KEY, "lock" => LOCK, "definitions" => BOUNDARY_DEFINITIONS, "entries" => entries }
      end

      # Each of BOUNDARY_REGISTERS with its address and the values it gives.
      def registers(symbols)
        BOUNDARY_REGISTERS.map do |name, (memory, gives)|
          symbol = SymbolFile.fetch(symbols, name, memory:)
          { **symbol.to_h.except("citation"), "gives" => gives, "citation" => symbol.citation }
        end
      end

      # The words of a contents file, which must be the file the lock
      # records and hold exactly the control store.
      def control_store(store, words:)
        actual = Digest::SHA256.hexdigest(store.bytes)
        raise ExtractError, "#{store.path}: SHA-256 #{actual} is not the #{store.sha256} of #{LOCK}" unless actual == store.sha256
        unless store.bytes.bytesize == words * WORD_BYTES
          raise ExtractError, "#{store.path}: #{store.bytes.bytesize} bytes, the control store is #{words * WORD_BYTES}"
        end

        store.bytes.unpack("Q<*")
      end

      # The symbol file describes these contents only if they dispatch
      # macroinstructions as the boundary record's definitions assume
      # (docs/reference.md): at least one DISPATCH goes through the table,
      # and every one takes its byte from the instruction register at
      # address source, the halfword chosen by LC, with the rotation's top
      # bit set.
      def check_boundary_dispatches(words, path:, table:, source:)
        field = ->(word, bits) { (word >> bits.begin) & ((1 << bits.size) - 1) }
        through = words.each_with_index.select { |word, _| field[word, OPCODE] == DISPATCH && field[word, DISPATCH_ADDRESS] == table }
        raise ExtractError, "#{path}: no DISPATCH goes through #{BOUNDARY} (#{table.to_s(8)})" if through.empty?

        other = through.reject do |word, _|
          field[word, M_SOURCE] == source && field[word, MISC] == HALFWORD_BY_LC && field[word, ROTATION_TOP] == 1
        end
        return if other.empty?

        raise ExtractError, "#{path}: the DISPATCH through #{BOUNDARY} at #{other.map { _2.to_s(8) }.join(", ")} " \
                            "does not take a halfword of #{INSTRUCTION_REGISTER} (#{source.to_s(8)}) chosen by LC"
      end

      # The error table after its version form: the writer's citation, the
      # annotation names and every entry.
      def error_table(file, assembler:, sizes:)
        unless file.forms in [_, LispReader::List[items: [_, _, LispReader::Prefixed[form: list]]] => form]
          raise ExtractError, "#{file.path}: is not a version form and a table form"
        end
        unless datum(form, file:) in ["SETQ", ERROR_TABLE, ["QUOTE", Array]]
          raise ExtractError, "#{file.path}:#{form.line}: is not (SETQ #{ERROR_TABLE} '(...))"
        end

        { "list" => ERROR_TABLE, "citation" => file.cite(list), "base" => 8,
          "writer" => cite_defun(assembler, "WRITE-ERROR-TABLE"), "address" => ADDRESS_MEANING,
          "annotations" => ANNOTATIONS.map { |name, holds| { "name" => name, "holds" => holds } },
          "annotations_source" => ANNOTATIONS_SOURCE, "confirm" => E7_CONFIRM,
          "entries" => list.items.map { error_entry(_1, file:, i_memory: sizes.fetch("I-MEM")) } }
      end

      # One (address name argument...) entry; the address is an I-memory
      # address, the arguments are kept as data, and a restart gives the
      # address it names.
      def error_entry(node, file:, i_memory:)
        address, name, arguments = case datum(node, file:)
                                   in [Integer => address, String => name, *arguments] then [address, name, arguments]
                                   else raise ExtractError, "#{file.path}:#{node.line}: error-table entry is not " \
                                                            "(address name argument...)"
                                   end
        unless (0...i_memory).cover?(address)
          raise ExtractError, "#{file.path}:#{node.line}: #{address} is not an address in I-MEM"
        end

        { "address" => address, "name" => name, "kind" => ANNOTATIONS.key?(name) ? "annotation" : "error",
          "arguments" => arguments, **(name == RESTART ? { "restart_address" => address + 1 } : {}),
          "citation" => file.cite(node) }
      end

      def list_symbol(node, file:, list:)
        return node if node.is_a?(LispReader::Sym)

        raise ExtractError, "#{file.path}:#{node.line}: #{list}: expected a symbol"
      end

      def defconst(file, name) = Profile.single_call(file, heads: ["DEFCONST"], name:, top_level: true)

      def defun(file, name) = Profile.single_call(file, heads: ["DEFUN"], name:, top_level: true)

      def cite_defun(file, name) = file.cite(defun(file, name))

      # The non-nil results of the block over form and every node inside it.
      def nodes_in(form, &block)
        found = []
        Profile.each_node(form) { |node, _plain| found << block.call(node) }
        found.compact
      end

      private_class_method :datum, :version, :symbol_file,
                           :a_memory_virtual_address, :cold_load_stores, :one_loop, :store_call?, :a_memory_loop,
                           :m_memory_loop, :forwarding, :other_forwarded, :listed, :meters, :m_memory_variables, :forwarding_properties, :entry,
                           :labels_by_address, :pointer?, :unique_names, :named_symbols, :continuation_tokens, :error_table, :error_entry,
                           :list_symbol, :defconst, :defun, :cite_defun, :nodes_in, :microloads, :registers, :control_store,
                           :check_boundary_dispatches
    end
  end
end
