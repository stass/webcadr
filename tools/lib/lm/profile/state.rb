# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"
require_relative "symbol_file"

module LM
  module Profile
    # The state table: every M-memory and A-memory word of the CADR, with
    # the set docs/state-contract.md sections 1.1-1.2 put it in (at the
    # git tag macro-interpreter), the
    # lm_state_t field or device model holding a hidden word, and the
    # comparison exclusion (contract section 5, docs/lockstep.md 5.3) that
    # claims it. Three release files and two profile tables are read:
    #
    # * The assembled symbol table (sys/ubin/ucadr.sym), through
    #   SymbolFile: each word's microcode names and address, and from its
    #   assembler-state header the end of the A-memory variables, the
    #   A-constant pool and the M constants.
    # * The microcode parameters (sys/ucadr/uc-parameters.lisp): the line
    #   that defines each named word, and the ASSIGNs of the mouse arrays'
    #   A-memory locations.
    # * The constants file (sys/cold/qcom.lisp): the memory sizes, the PDL
    #   buffer's size and the M-FLAGS field X1 excludes.
    # * ucode.json and layout.json (extracted first): the Lisp-visible
    #   variables and meters, and the A-memory arrays. The classification
    #   must agree with them word for word.
    #
    # The classification itself is CLASSES, kept by hand from the contract:
    # rows of consecutive words named by their first and last microcode
    # symbol. Together the rows cover every named word exactly once.
    module State
      CONSTANTS = "sys/cold/qcom.lisp"
      SYMBOLS = SymbolFile::PATH
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      SOURCES = { CONSTANTS => {}, SYMBOLS => { base: 8 }, PARAMETERS => { base: 8 } }.freeze
      # The profile tables extract reads before this one.
      PROFILE_TABLES = %w[ucode layout].freeze
      ORDER = %w[contract sets registers m_memory a_memory memory_exclusions].freeze

      # The classification is the state contract's as it stood at this tag;
      # the version 3 contract has none.
      CONTRACT = "docs/state-contract.md"
      CONTRACT_TAG = "macro-interpreter"
      SETS = {
        "lisp_visible" => "The guest names it; it lives in guest memory at its A-memory window address and is compared there",
        "hidden" => "A later instruction depends on it and the guest does not name it: an lm_state_t field",
        "device_model" => "Hidden state of one device (the contract's hidden: device record): a field of that " \
                          "device model's record, carried in AMEM",
        "derived" => "Not held by the runtime; computed when needed from state it holds",
        "not_modelled" => "Scratch, a constant, or state of hardware the runtime does not have"
      }.freeze
      # The sets compared as AMEM words; every other A-memory word is X5's.
      COMPARED_SETS = %w[lisp_visible device_model].freeze

      # The assembler-state header entries the table reads.
      HEADER = %w[A-MEM-LOC A-CONSTANT-BASE A-CONSTANT-LOC M-CONSTANT-BASE M-CONSTANT-LOC].freeze
      M_AP = "M-AP"
      PDL_BUFFER = "SIZE-OF-HARDWARE-PDL-BUFFER"
      M_FLAGS = "M-FLAGS"
      M_FLAGS_FIELDS = "M-FLAGS-FIELDS-VALUES"
      X1_FIELD = "%%M-FLAGS-PGF-WRITE"
      # The suffix the parameters file gives each array's location.
      ARRAY_SUFFIX = "-AMEM-LOC"
      # Each A-memory array's length in words, from the comment on its
      # ASSIGN in the parameters file (32x32 bits; 8 4-word entries; 8
      # 2-word entries).
      ARRAY_WORDS = { "MOUSE-CURSOR-PATTERN" => 32, "MOUSE-BUTTONS-BUFFER" => 32,
                      "MOUSE-X-SCALE-ARRAY" => 16, "MOUSE-Y-SCALE-ARRAY" => 16 }.freeze
      # X3: the reverse level-1 map, physical words, cited from its comment
      # in the system-communication list of the constants file. The disk
      # command lists (700-777) are compared: the pager writes them.
      X3 = [{ "exclusion" => "X3", "first" => 0o440, "last" => 0o477, "line" => 128,
              "what" => "system-communication words holding the reverse level-1 map" }.freeze].freeze

      D1 = "lockstep differential (design 13.1) over the instruction classes of S2.3-S2.8 with the runtime " \
           "not modelling it; a divergence traced to it makes it a hidden field (contract D1)"

      # One classification row: the words first..last (microcode symbols)
      # of one memory. field names the lm_state_t field of a hidden row,
      # device the device model of a device_model row. exclusion is X2 or
      # nil (the table computes X5). lisp_named marks words the guest names
      # that are not Lisp-visible. confirm marks a provisional row and names
      # the experiment that settles it.
      Row = Data.define(:first, :last, :set, :field, :device, :exclusion, :lisp_named, :confirm, :reason)

      def self.row(first, last = first, set:, reason:, field: nil, device: nil, exclusion: nil, lisp_named: false,
                   confirm: nil) =
        Row.new(first:, last:, set:, field:, device:, exclusion:, lisp_named:, confirm:, reason:)

      M_CLASSES = [
        row("M-GARBAGE", set: "not_modelled", reason: "write sink for function destinations"),
        row("M-PGF-TEM", set: "not_modelled", reason: "page-fault handler temporary"),
        row("M-ZERO", "M-MINUS-ONE", set: "not_modelled", reason: "microcode constants 0 and -1"),
        row("M-ZR", "M-E", set: "not_modelled", confirm: D1, reason: "working registers of one operation"),
        row("M-T", set: "hidden", field: "t", reason: "the last value, tested by the conditional branches"),
        row("M-R", "M-K", set: "not_modelled", confirm: D1, reason: "working registers of one operation"),
        row("M-AP", set: "hidden", field: "ap", reason: "the current frame, a PDL-buffer index"),
        row("M-1", "M-4", set: "not_modelled", confirm: D1, reason: "working registers of one operation"),
        row("M-FLAGS", set: "lisp_visible", reason: "%MODE-FLAGS; bit M-PGF-WRITE is X1"),
        row("M-PDL-BUFFER-ACTIVE-QS", set: "not_modelled", reason: "PDL-buffer dump and refill bookkeeping"),
        row("M-ERROR-SUBSTATUS", set: "not_modelled", confirm: D1,
                                 reason: "function-entry error bits, set and consumed within an activation"),
        row("M-INST-BUFFER", set: "not_modelled", reason: "the instruction word being dispatched"),
        row("M-LAST-MICRO-ENTRY", set: "not_modelled", confirm: D1, reason: "the last microcode entry jumped to"),
        row("M-TEM", set: "not_modelled", reason: "temporary clobbered by page faults"),
        row("M-SB-SOURCE-ENABLE", "M-METER-ENABLES", set: "lisp_visible",
                                                     reason: "%SEQUENCE-BREAK-SOURCE-ENABLE, %METER-MICRO-ENABLES")
      ].freeze

      A_CLASSES = [
        row("A-VERSION", "A-AR-1-ARRAY-POINTER-2", set: "lisp_visible", reason: "the forwarded A-memory variables"),
        row("A-V-NIL", "A-END-Q-POINTERS", set: "not_modelled", reason: "constants of the booted world"),
        row("A-FIRST-LEVEL-MAP-RELOADS", "A-PDL-BUFFER-MEMORY-FAULTS", set: "lisp_visible", exclusion: "X2",
                                                                       reason: "meters of the map and PDL buffer"),
        row("A-DISK-PAGE-READ-COUNT", "A-DISK-RECALIBRATE-COUNT", set: "lisp_visible", reason: "meters"),
        row("A-META-BITS-MAP-RELOADS", set: "lisp_visible", exclusion: "X2", reason: "a meter of the map"),
        row("A-COUNT-CHAOS-TRANSMIT-ABORTS", "A-TIMESTAMPED-OUTPUT-COUNT-2", set: "lisp_visible", reason: "meters"),
        row("A-TEM1", "A-TEM3", set: "not_modelled", exclusion: "X2", lisp_named: true,
                                reason: "named as meters, used by the microcode as temporaries"),
        row("A-TRANS-TEM", "A-TRANS-SAVE-4", set: "not_modelled",
                                             reason: "temporaries of the transporter, interrupt, page-fault, " \
                                                     "PDL-buffer and cons routines"),
        row("A-CHAOS-TRANSMIT-RETRY-COUNT", "A-CHAOS-TRANSMIT-ABORTED", set: "device_model", device: "chaosnet",
                                                                        reason: "transmit state"),
        row("A-LCTYP", set: "not_modelled", reason: "call type during one call"),
        row("A-SCAV-PTR", "A-SCAV-PDL-BASE", set: "hidden", field: "scav", reason: "the scavenger's position"),
        row("A-SCAV-SAVE-A", "A-SCAV-SAVE-T", set: "not_modelled", reason: "register saves inside the scavenger"),
        row("A-SCONS-CACHE-AREA", "A-SCONS-CACHE-REGION-ORIGIN", set: "hidden", field: "scons_cache",
                                                                 reason: "the structure cons cache"),
        row("A-LCONS-CACHE-AREA", "A-LCONS-CACHE-REGION-ORIGIN", set: "hidden", field: "lcons_cache",
                                                                 reason: "the list cons cache"),
        row("A-PHT-INDEX-MASK", "A-PHT-INDEX-LIMIT", set: "derived", reason: "from the page hash table's size"),
        row("A-FINDCORE-SCAN-POINTER", set: "hidden", field: "findcore_scan", reason: "the replacement scan"),
        row("A-AGING-SCAN-POINTER", set: "hidden", field: "aging_scan", reason: "the aging scan"),
        row("A-V-PHYSICAL-PAGE-DATA-END", "A-PAGE-IN-PHT1", set: "not_modelled",
                                                            reason: "a boot constant and a page-in argument"),
        row("A-DISK-REGS-BASE", "A-DISK-DOING-READ-COMPARE", set: "not_modelled",
                                                             confirm: "lockstep over a paging workload; a boundary " \
                                                                      "with A-DISK-BUSY nonzero makes the transfer " \
                                                                      "words fields",
                                                             reason: "disk geometry and the state of one transfer"),
        row("A-DISK-IDLE-TIME", set: "not_modelled", reason: "counted by the 60 Hz handler, read by nothing"),
        row("A-DISK-RESERVED-FOR-USER", "A-DISK-CYL-END", set: "not_modelled",
                                                          confirm: "lockstep over a paging workload; a boundary " \
                                                                   "with A-DISK-BUSY nonzero makes the transfer " \
                                                                   "words fields",
                                                          reason: "disk geometry and the state of one transfer"),
        row("A-TV-SCREEN-BUFFER-ADDRESS", "A-TV-SCREEN-WIDTH", set: "device_model", device: "display",
                                                               reason: "parameters of the selected sheet"),
        row("A-TV-CLOCK-COUNTER", set: "hidden", field: "tv_clock_counter",
                                  reason: "ticks to the next clock sequence break"),
        row("A-TV-REGS-BASE", set: "not_modelled", reason: "a configuration constant"),
        row("A-LAST-USEC-TIME", set: "not_modelled",
                                confirm: "lockstep over a timestamped input",
                                reason: "the last clock value read for timestamped Unibus input and output"),
        row("A-V-RESIDENT-SYMBOL-AREA", "A-V-MISC-BASE", set: "not_modelled",
                                                         reason: "constants of the booted world"),
        row("A-IPMARK", set: "hidden", field: "ipmark", reason: "the last open call block, a PDL-buffer index"),
        row("A-PDL-BUFFER-VIRTUAL-ADDRESS", "A-PDL-BUFFER-HEAD", set: "not_modelled",
                                                                 reason: "the PDL buffer's mapping"),
        row("A-LOCALP", set: "derived",
                        reason: "the current frame's local block, from M-AP and the entry state"),
        row("A-SINF-PAD", "A-SINF-PDL-BASE", set: "not_modelled", reason: "return values of one structure-info call"),
        row("A-LAST-STACK-GROUP", set: "not_modelled", confirm: "contract D3",
                                  reason: "read only by the stack-group meter event"),
        row("A-CATCH-TAG", set: "not_modelled", reason: "temporaries of throw, argument and switch routines"),
        row("A-CATCH-COUNT", set: "hidden", field: "catch_count",
                              reason: "the throw count or stack-group transmitted value, read by a later " \
                                      "throw to a tag not found"),
        row("A-CATCH-ACTION", set: "hidden", field: "catch_action",
                               reason: "the throw action or stack-group argument list, copied into " \
                                       "A-SG-CALLING-ARGS-POINTER by a later switch"),
        row("A-PAGE-TRACE-PTR", "A-PAGE-TRACE-UPC", set: "not_modelled", reason: "page-fault tracing, off"),
        row("A-METER-LENGTH", "A-METER-START-TIME", set: "not_modelled", reason: "microcode metering, off"),
        row("A-PDL-BUFFER-HIGH-WARNING", "A-PDL-LOOP-COUNT", set: "not_modelled", reason: "the PDL buffer"),
        row("A-QLBNDP", set: "hidden", field: "sb", reason: "the special PDL pointer"),
        row("A-QLBNDO", "A-QLPDLH", set: "derived",
                                    confirm: "lockstep over a trap; a boundary at which a limit differs from the " \
                                             "stack group's makes it a field",
                                    reason: "PDL limits of the current stack group"),
        row("A-AR-1-ARRAY-ADDRESS-1", "A-AR-1-ARRAY-LENGTH-2", set: "derived",
                                                               reason: "decoded copies of the arrays of " \
                                                                       "A-AR-1-ARRAY-POINTER-1 and -2"),
        row("A-ALUF", "A-TRANS-COPY-FWD-DTP", set: "not_modelled",
                                              reason: "temporaries of one drawing, arithmetic or transport operation"),
        row("A-MAIN-DISPATCH", "A-SINGLE-STEP-TRAP", set: "not_modelled",
                                                     reason: "micro-stack return addresses, microcode constants"),
        row("A-TRAP-AP-LEVEL", set: "hidden", field: "trap_ap_level", reason: "where the debug dispatch loop stops"),
        row("A-SECOND-LEVEL-MAP-REUSE-POINTER", "A-SECOND-LEVEL-MAP-REUSE-POINTER-INIT", set: "not_modelled",
                                                                                         reason: "hardware map"),
        row("A-MOUSE-INTERNAL-X", "A-MOUSE-LAST-H2", set: "device_model", device: "mouse",
                                                     reason: "mouse tracking between ticks"),
        row("A-MOUSE-HARDWARE-ADDRESS", set: "not_modelled", reason: "a configuration constant"),
        row("A-MOUSE-SCREEN-BUFFER-ADDRESS", "A-MOUSE-SCREEN", set: "device_model", device: "mouse",
                                                               reason: "the sheet the cursor is drawn on"),
        row("A-MOUSE-SAVE-1", "A-MOUSE-SAVE-E", set: "not_modelled", reason: "temporaries")
      ].freeze

      # The hand-kept part of the table: the M and A rows, each A-memory
      # array's length, and X3.
      Classification = Data.define(:m, :a, :array_words, :x3)
      CLASSIFICATION = Classification.new(m: M_CLASSES, a: A_CLASSES, array_words: ARRAY_WORDS, x3: X3)

      module_function

      # The table's sections, in a fixed order, from the files in SOURCES
      # and the parsed PROFILE_TABLES. classification is replaced only by tests.
      def extract(*files, ucode:, layout:, classification: CLASSIFICATION)
        by_path = files.to_h { [_1.path, _1] }
        file = ->(path) { by_path.fetch(path) { raise ExtractError, "#{path} was not read" } }
        constants = file[CONSTANTS]
        sizes = SymbolFile.memory_sizes(constants)
        symbols = SymbolFile.read(file[SYMBOLS], sizes:)
        header = header(file[SYMBOLS])
        definitions = definitions(file[PARAMETERS])
        named = ->(memory) { symbols.values.select { _1.memory == memory }.group_by(&:value) }
        lisp_names = lisp_names(ucode)
        words = { named: named["M-MEM"], definitions:, lisp_names: }
        m_words = classify(classification.m, memory: "M-MEM", symbols:, **words)
        a_words = classify(classification.a, memory: "A-MEM", symbols:, **words.merge(named: named["A-MEM"]))
        check_shadow(named["A-MEM"], m_size: sizes.fetch("M-MEM"))
        check_cover(m_words, from: 0, to: header.fetch("M-CONSTANT-BASE").fetch("value"), memory: "M-MEM")
        check_cover(a_words, from: sizes.fetch("M-MEM"), to: header.fetch("A-MEM-LOC").fetch("value"), memory: "A-MEM")
        m_entries = m_words + [m_constants(header, m_size: sizes.fetch("M-MEM"))]
        arrays = arrays(layout, file[PARAMETERS], array_words: classification.array_words)
        a_entries = a_words + a_blocks(header, arrays:, a_size: sizes.fetch("A-MEM"))
        check_lisp_names(m_words + a_words, lisp_names)
        sections = {
          "contract" => { "file" => CONTRACT, "tag" => CONTRACT_TAG, "sections" => %w[1.1 1.2 5] },
          "sets" => SETS,
          "registers" => registers(constants, symbols:, sizes:),
          "m_memory" => { "size" => sizes.fetch("M-MEM"), "entries" => m_entries },
          "a_memory" => { "size" => sizes.fetch("A-MEM"), "shadow" => shadow(sizes.fetch("M-MEM")),
                          "header" => header.values, "entries" => a_entries.sort_by { first_address(_1) } },
          "memory_exclusions" => { "entries" => classification.x3.map { x3(constants, _1) } }
        }
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # The assembler-state entries HEADER names, as name => { name, value,
      # citation }: the -4 block's alternating list.
      def header(file)
        state = case file.forms
                in [LispReader::Int[value: -4], LispReader::List[items:, tail: nil], *] if items.size.even? then items
                else raise ExtractError, "#{file.path}: no assembler state after -4"
                end
        pairs = state.each_slice(2).filter_map do |key, value|
          [key.name, { "name" => key.name, "value" => value.value, "citation" => file.cite(key) }] if
            key.is_a?(LispReader::Sym) && HEADER.include?(key.name) && value.is_a?(LispReader::Int)
        end
        found = pairs.to_h
        missing = HEADER - found.keys
        raise ExtractError, "#{file.path}: assembler state lacks #{missing.join(", ")}" unless missing.empty? && pairs.size == HEADER.size

        HEADER.to_h { [_1, found.fetch(_1)] }
      end

      # The line defining each word in the parameters file: a symbol item
      # followed by its initial value list, as in M-AP (0). A name defined
      # that way twice gets no definition.
      def definitions(file)
        items = Profile.microcode_items(file)
        pairs = items.each_cons(2).filter_map do |name, value|
          [name.name, file.cite(name)] if name.is_a?(LispReader::Sym) && value.is_a?(LispReader::List)
        end
        repeated = pairs.map(&:first).tally.select { _2 > 1 }.keys
        pairs.reject { repeated.include?(_1.first) }.to_h
      end

      # The Lisp name of each Lisp-named word, by memory and address: the
      # ucode table's M-memory variables (in M), A-memory variables and
      # meters (in A).
      def lisp_names(ucode)
        section = ->(key) { ucode.fetch(key) { raise ExtractError, "ucode.json lacks #{key}" }.fetch("entries") }
        entry = ->(e) { [e.fetch("a_memory"), e.fetch("name")] }
        { "M-MEM" => section["m_memory_variables"].to_h(&entry),
          "A-MEM" => (section["a_memory_variables"] + section["meters"]).to_h(&entry) }
      end

      # The word entries of one memory's classification rows.
      def classify(rows, memory:, symbols:, named:, definitions:, lisp_names:)
        rows.flat_map do |row|
          check_row(row)
          first, last = [row.first, row.last].map { SymbolFile.fetch(symbols, _1, memory:).value }
          raise ExtractError, "#{row.first}..#{row.last}: last precedes first" if last < first

          (first..last).map do |address|
            names = named.fetch(address) { raise ExtractError, "#{memory} #{address.to_s(8)}: no symbol names it" }
            word(row, address:, index: address - first, single: first == last, names:, definitions:,
                      lisp_name: lisp_names.fetch(memory)[address])
          end
        end
      end

      # A row names a field exactly when hidden, a device exactly when
      # device_model, and no exclusion but X2 (the table computes X5).
      def check_row(row)
        ok = SETS.key?(row.set) && (row.set == "hidden") == !row.field.nil? &&
             (row.set == "device_model") == !row.device.nil? && [nil, "X2"].include?(row.exclusion)
        raise ExtractError, "classification row #{row.first}: set, field, device or exclusion disagree" unless ok
      end

      def word(row, address:, index:, single:, names:, definitions:, lisp_name:)
        defined = names.filter_map { definitions[_1.name] }.first
        {
          "address" => address,
          "names" => names.map { { "name" => _1.name, "citation" => _1.citation } },
          **(defined ? { "definition" => defined } : {}),
          **(lisp_name ? { "lisp_name" => lisp_name } : {}),
          "set" => row.set,
          **(row.field ? { "field" => row.field } : {}),
          **(row.field && !single ? { "field_index" => index } : {}),
          **(row.device ? { "device" => row.device } : {}),
          **(row.lisp_named ? { "lisp_named" => true } : {}),
          **exclusion(row),
          **(row.confirm ? { "status" => "unverified", "confirm" => row.confirm } : {}),
          "reason" => row.reason
        }
      end

      def exclusion(row)
        return { "exclusion" => row.exclusion } if row.exclusion
        return {} if COMPARED_SETS.include?(row.set)

        { "exclusion" => "X5" }
      end

      # A-memory 0 to the M-memory size names the M words (A-x for M-x).
      def check_shadow(a_named, m_size:)
        a_named.select { _1 < m_size }.each_value do |names|
          bad = names.reject { _1.name.start_with?("A-") }
          raise ExtractError, "A-MEM #{names.first.value.to_s(8)}: #{bad.map(&:name).join(", ")} is not an A- name" unless bad.empty?
        end
      end

      def shadow(m_size) =
        { "first" => 0, "last" => m_size - 1, "rule" => "A-memory words below the M-memory size are the M words" }

      def check_cover(words, from:, to:, memory:)
        addresses = words.map { _1.fetch("address") }
        return if addresses == (from...to).to_a

        raise ExtractError, "#{memory}: classification covers #{addresses.size} words, not #{from.to_s(8)}-" \
                            "#{(to - 1).to_s(8)} once each in order"
      end

      def check_lisp_names(words, lisp_names)
        named = words.select { _1.key?("lisp_name") }
        listed = lisp_names.values.sum(&:size)
        raise ExtractError, "ucode.json names #{listed} words, the classification reaches #{named.size}" unless named.size == listed

        words.each do |w|
          visible = w["set"] == "lisp_visible" || w.key?("lisp_named")
          next if visible == w.key?("lisp_name")

          raise ExtractError, "#{w["names"].first["name"]}: Lisp-visible or Lisp-named exactly when ucode.json names it"
        end
      end

      # The M constants: M-CONSTANT-BASE up to M-CONSTANT-LOC, through the
      # end of M-memory.
      def m_constants(header, m_size:)
        base, loc = header.values_at("M-CONSTANT-BASE", "M-CONSTANT-LOC")
        raise ExtractError, "M constants #{base["value"]}-#{loc["value"]} do not end M-memory" unless loc["value"] == m_size

        block(first: base["value"], last: m_size - 1, what: "M constants", set: "not_modelled", citation: base["citation"])
      end

      # The unnamed A-memory blocks: the A-constant pool, the arrays and
      # the unused words between and after them.
      def a_blocks(header, arrays:, a_size:)
        base, loc, mem = header.values_at("A-CONSTANT-BASE", "A-CONSTANT-LOC", "A-MEM-LOC")
        raise ExtractError, "the A-constant pool does not follow the variables" unless base["value"] == mem["value"]

        pool = block(first: base["value"], last: loc["value"] - 1, what: "A-constant pool", set: "not_modelled",
                     citation: base["citation"])
        used = [pool, *arrays]
        gaps = used.each_cons(2).map { [_1["last"] + 1, _2["first"] - 1] } + [[used.last["last"] + 1, a_size - 1]]
        overlap = gaps.find { _1 > _2 + 1 }
        raise ExtractError, "A-memory blocks overlap at #{overlap.first.to_s(8)}" if overlap

        used + gaps.reject { _1 > _2 }.map do |first, last|
          block(first:, last:, what: "unused", set: "not_modelled", citation: loc["citation"])
        end
      end

      # The A-memory arrays, from layout.json, each checked against its
      # ASSIGN in the parameters file; ascending and within A-memory.
      def arrays(layout, parameters, array_words:)
        assigns = assigns(parameters)
        entries = layout.fetch("a_memory_arrays") { raise ExtractError, "layout.json lacks a_memory_arrays" }
                        .fetch("entries")
        entries.map do |entry|
          name, first = entry.values_at("name", "value")
          words = array_words.fetch(name) { raise ExtractError, "#{name}: no length for this A-memory array" }
          assign = assigns.fetch(name + ARRAY_SUFFIX) { raise ExtractError, "#{PARAMETERS}: no ASSIGN of #{name}" }
          raise ExtractError, "#{name}: layout.json has #{first}, #{PARAMETERS} #{assign[:value]}" unless assign[:value] == first

          block(first:, last: first + words - 1, what: name, set: "lisp_visible", citation: assign[:citation])
            .merge("layout_citation" => entry.fetch("citation"))
        end.sort_by { _1["first"] }
      end

      def assigns(file)
        Profile.microcode_items(file).each_with_object({}) do |item, out|
          next unless item in LispReader::List[items: [LispReader::Sym[name: "ASSIGN"], LispReader::Sym => name,
                                                       LispReader::Int => value], tail: nil]

          out[name.name] = { value: value.value, citation: file.cite(item) }
        end
      end

      def block(first:, last:, what:, set:, citation:) =
        { "first" => first, "last" => last, "what" => what, "set" => set, "citation" => citation,
          **(COMPARED_SETS.include?(set) ? {} : { "exclusion" => "X5" }) }

      def first_address(entry) = entry.fetch("address") { entry.fetch("first") }

      # M-AP's M-memory index, the PDL buffer's size and the bit X1
      # excludes.
      def registers(constants, symbols:, sizes:)
        m_ap = SymbolFile.fetch(symbols, M_AP, memory: "M-MEM")
        m_flags = SymbolFile.fetch(symbols, M_FLAGS, memory: "M-MEM")
        field = Profile.alternating(constants, M_FLAGS_FIELDS)["entries"].find { _1["name"] == X1_FIELD }
        raise ExtractError, "#{CONSTANTS}: #{M_FLAGS_FIELDS} lacks #{X1_FIELD}" unless field && field["size"] == 1

        {
          "m_ap" => m_ap.to_h,
          "pdl_buffer_words" => { "constant" => PDL_BUFFER, "value" => SymbolFile.hardware_size(constants, PDL_BUFFER),
                                  "citation" => Profile.single_call(constants, heads: ["DEFCONST"], name: PDL_BUFFER,
                                                                               top_level: true).then { constants.cite(_1) } },
          "x1" => { "exclusion" => "X1", "word" => m_flags.to_h, "field" => X1_FIELD, "position" => field["position"],
                    "citation" => field["citation"] }
        }.tap { raise ExtractError, "M-memory has #{sizes["M-MEM"]} words" unless m_ap.value < sizes.fetch("M-MEM") }
      end

      def x3(constants, x3)
        line = x3.fetch("line")
        last = constants.nodes.map(&:line).max
        raise ExtractError, "#{CONSTANTS}: line #{line} is past the last form" unless line <= last

        x3.except("line").merge("citation" => { "file" => constants.path, "line" => line, "sha256" => constants.sha256 })
      end

      private_class_method :header, :definitions, :lisp_names, :classify, :check_row, :word, :exclusion, :check_shadow, :shadow,
                           :check_cover, :check_lisp_names, :m_constants, :a_blocks, :arrays, :assigns, :block,
                           :first_address, :registers, :x3
    end
  end
end
