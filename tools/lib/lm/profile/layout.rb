# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"
require_relative "layout_facts"
require_relative "symbol_file"

module LM
  module Profile
    # The layout table: the virtual address space, the areas and where the
    # fixed ones lie, the system-communication and scratch-pad words, the
    # region bits, the page hash table and physical-page data, and the
    # directly mapped address windows, from seven release files
    # (docs/source-map.md).
    #
    # * The constants file (sys/cold/qcom.lisp): the integer constants, the
    #   area list and cold-load area sizes, the enumeration
    #   SYSTEM-COMMUNICATION-AREA-QS, and the alternating lists of region
    #   bits, page hash table fields and A-memory array locations.
    # * The cold-load lists (sys/cold/qdefs.lisp): which areas are wired,
    #   read-only, cached in the PDL buffer, list-structured or static; the
    #   region sizes; the scratch-pad words.
    # * The cold-load builder (sys/cold/coldut.lisp): CREATE-AREAS lays the
    #   areas out and names the last fixed area; SCRATCH-STORE-Q places the
    #   scratch-pad words. The table cites these functions for its derived
    #   rules and reads one system-communication address the builder writes
    #   as a number.
    # * The page-fault microcode (sys/ucadr/uc-page-fault.lisp), read as the
    #   isa table reads microcode: its DEF-DATA-FIELDs of the page hash
    #   table, and the byte fields and constants of the blocks that hash,
    #   probe and maintain the tables, and the map field definitions and
    #   map reload block (PGF-RL) that load the map from an entry.
    # * The first CADR microcode file (sys/ucadr/uc-cadr.lisp): the ASSIGNs
    #   of the lowest virtual address of each direct window.
    # * The cold-boot microcode (sys/ucadr/uc-cold-disk.lisp): the block
    #   that maps the wired pages at boot (INIMAP3).
    # * The microcode parameters (sys/ucadr/uc-parameters.lisp): the initial
    #   value of A-LOWEST-DIRECT-VIRTUAL-ADDRESS.
    # * The assembled symbol table (sys/ubin/ucadr.sym), read by SymbolFile:
    #   the A-memory addresses of the page hash table registers, of
    #   A-LOWEST-DIRECT-VIRTUAL-ADDRESS and of the state registers.
    module Layout
      CONSTANTS = "sys/cold/qcom.lisp"
      COLD_LOAD = "sys/cold/qdefs.lisp"
      BUILDER = "sys/cold/coldut.lisp"
      PAGE_FAULT = "sys/ucadr/uc-page-fault.lisp"
      MACHINE = "sys/ucadr/uc-cadr.lisp"
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      COLD_DISK = "sys/ucadr/uc-cold-disk.lisp"
      SYMBOLS = SymbolFile::PATH
      # The microcode assembler reads in base 8 (Isa); the microcode files
      # mostly have no Base attribute. The symbol file has none either; its
      # reader binds the base to 8.
      SOURCES = { CONSTANTS => {}, COLD_LOAD => {}, BUILDER => {}, PAGE_FAULT => { base: 8 },
                  MACHINE => { base: 8 }, PARAMETERS => { base: 8 }, COLD_DISK => { base: 8 },
                  SYMBOLS => { base: 8 } }.freeze
      ORDER = %w[constants address_space areas area_layout system_communication scratch_pad region_bits
                 page_hash_fields page_hash_table physical_page_data map_loads address_windows state_registers
                 mouse_registers a_memory_arrays].freeze

      # The integer constants of each file, in this order.
      CONSTANT_NAMES = {
        CONSTANTS => %w[PAGE-SIZE SIZE-OF-AREA-ARRAYS %ADDRESS-SPACE-MAP-BYTE-SIZE %ADDRESS-SPACE-QUANTUM-SIZE
                        MICRO-CODE-SYMBOL-AREA-SIZE SIZE-OF-HARDWARE-CONTROL-MEMORY
                        SIZE-OF-HARDWARE-DISPATCH-MEMORY SIZE-OF-HARDWARE-A-MEMORY SIZE-OF-HARDWARE-M-MEMORY
                        SIZE-OF-HARDWARE-PDL-BUFFER SIZE-OF-HARDWARE-MICRO-STACK SIZE-OF-HARDWARE-LEVEL-1-MAP
                        SIZE-OF-HARDWARE-LEVEL-2-MAP SIZE-OF-HARDWARE-UNIBUS-MAP],
        COLD_LOAD => %w[SCRATCH-PAD-PARAMETER-OFFSET SCRATCH-PAD-TEMP-OFFSET]
      }.freeze
      # The feature a constant written as feature conditionals is read for.
      FEATURE = "CADR"
      # The area membership lists of the cold-load file, by flag.
      AREA_SETS = { "wired" => "WIRED-AREA-LIST", "read_only" => "READ-ONLY-AREA-LIST",
                    "pdl_buffer" => "PDL-BUFFER-AREA-LIST", "list_structured" => "LIST-STRUCTURED-AREAS",
                    "static" => "STATIC-AREAS" }.freeze
      # Each directly mapped window: the constant naming its lowest virtual
      # address, the microcode's ASSIGN of the same address, and the
      # microcode's ASSIGN of it with the bits above the mapped address
      # cleared (none on the CADR for the Multibus).
      WINDOWS = [
        ["a_memory", "A-MEMORY-VIRTUAL-ADDRESS", "LOWEST-A-MEM-VIRTUAL-ADDRESS",
         "INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS"],
        ["io_space", "IO-SPACE-VIRTUAL-ADDRESS", "LOWEST-IO-SPACE-VIRTUAL-ADDRESS",
         "INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS"],
        ["unibus", "UNIBUS-VIRTUAL-ADDRESS", "LOWEST-UNIBUS-VIRTUAL-ADDRESS", "INTERNAL-LOWEST-UNIBUS-VIRTUAL-ADDRESS"],
        ["multibus", "MULTIBUS-VIRTUAL-ADDRESS", nil, nil]
      ].freeze
      # The page-fault microcode blocks the table reads, by role.
      HASH_BLOCK = "COMPUTE-PAGE-HASH"
      PROBE_BLOCK = "SPHT1"
      FINDCORE_BLOCK = "FINDCORE1"
      PHT_DELETE_BLOCK = "PHTDEL6"
      # The lookup's not-found exit and the delete scan's stop, each a test
      # of the valid bit on the entry just read.
      SEARCH_END_BLOCK = "SPHT2"
      DELETE_SCAN_BLOCK = "PHTDEL3"
      VALID_FIELD = "PHT1-VALID-BIT"
      VPN_FIELD = "PHT1-VIRTUAL-PAGE-NUMBER"
      HASH_REGISTERS = %w[A-PHT-INDEX-MASK A-PHT-INDEX-LIMIT].freeze
      # The A-memory registers that locate and size the page hash table: the
      # table's virtual address, then the hash registers.
      PHT_REGISTERS = ["A-V-PAGE-TABLE-AREA", *HASH_REGISTERS].freeze
      # The A-memory variable holding the lowest directly mapped address.
      LOWEST_DIRECT = "A-LOWEST-DIRECT-VIRTUAL-ADDRESS"
      # The A-memory registers holding the machine state a loaded world
      # resumes from (uc-parameters.lisp): the regular PDL's low and high
      # limits, the special (binding) PDL's, the constants page, the words
      # NIL and T, and the PDL-buffer index of the current frame's locals.
      # The A-memory words a host reads to track the guest mouse
      # (profiles/100/evidence/mouse-position.md).
      MOUSE_REGISTERS = %w[A-MOUSE-CURSOR-STATE A-MOUSE-X A-MOUSE-Y A-MOUSE-LAST-H1 A-MOUSE-LAST-H2].freeze
      STATE_REGISTERS = %w[A-QLPDLO A-QLPDLH A-QLBNDO A-QLBNDH A-V-CONSTANTS-AREA A-V-NIL A-V-TRUE A-LOCALP].freeze
      # The map reload: the dispatch on a found entry's swap status, the
      # block it reaches for a page the table maps, and the map field the
      # block writes from the entry's second word, which must cover the
      # second word's access, status and meta bits.
      RELOAD_DISPATCH = "D-PGF-PHT"
      # The reload's cited parts, the keys its derived_from names.
      RELOAD_PARTS = %w[dispatch verify word map_bits entry_bits].freeze
      RELOAD_BLOCK = "PGF-RL"
      MAP_WORD_FIELD = "MAP-WRITE-SECOND-LEVEL-MAP"
      MAP_BITS_FIELD = "MAP-ACCESS-STATUS-AND-META-BITS"
      MAP_STATUS_FIELD = "PHT2-MAP-STATUS-CODE"
      VERIFY_DISPATCH = "D-SWAPAR"
      WRITE_ENABLE_FIELD = "MAP-WRITE-ENABLE-SECOND-LEVEL-WRITE"
      PHT2_BITS_FIELD = "PHT2-ACCESS-STATUS-AND-META-BITS"
      # The boot block that maps each wired page to its own frame, and the
      # map fields its constant is decoded into.
      WIRED_BLOCK = "INIMAP3"
      WIRED_SIZE_BLOCK = "INITIAL-MAP"
      MAP_FIELDS = { "access_code" => "MAP-ACCESS-CODE", "status_code" => "MAP-STATUS-CODE",
                     "meta_bits" => "MAP-META-BITS", "representation_type" => "MAP-REPRESENTATION-TYPE",
                     "extra_pdl_meta_bit" => "MAP-EXTRA-PDL-META-BIT",
                     "oldspace_meta_bit" => "MAP-OLDSPACE-META-BIT" }.freeze
      PHT_FIELD = /\A%%PHT(\d)-/
      # Bound on a word field and on the words an area layout may span.
      WORD_BITS = 32
      # A literal the release reads as one bignum digit (31 bits).
      DIGIT = (0...(1 << 31))
      ADDRESS_CONFIRM = "E1/E4: translate addresses that differ only above mapped_bits in the booted LOD2 " \
                        "world and compare the words read"
      LAYOUT_CONFIRM = "E6: compare with REGION-ORIGIN and REGION-LENGTH of the fixed areas in LOD2, " \
                       "whose cold load may have used other sizes"
      SCRATCH_CONFIRM = "E6: read SCRATCH-PAD-INIT-AREA in LOD2 and the boot microcode that loads it"
      TEMPS_CONFIRM = "E6: find where the boot microcode places SCRATCH-PAD-TEMPS; no release file " \
                      "places them in SCRATCH-PAD-INIT-AREA"
      PHT_CONFIRM = "E15: read A-PHT-INDEX-MASK, A-PHT-INDEX-LIMIT and %SYS-COM-PAGE-TABLE-SIZE after boot " \
                    "and compare %COMPUTE-PAGE-HASH with the rule"
      MAP_CONFIRM = "E6: read the level-2 map of a wired page and of a resident page after boot and compare " \
                    "them with wired map_bits and the entry's second word"
      PPD_CONFIRM = "E4: read PHYSICAL-PAGE-DATA after boot against the page hash table"
      WINDOW_CONFIRM = "E4: reference each window in usim and compare with the device it reaches"
      FIELD_CONFIRM = "E15: decode page hash table entries after boot by the PAGE-VALUES byte specifier and by " \
                      "the microcode's DEF-DATA-FIELD of the same name"

      module_function

      # The facts of strata/layout.dl from the sections extract returns
      # (Hashes and Arrays of plain values), by LayoutFacts.
      def facts(sections) = LayoutFacts.call(sections, order: ORDER)

      # The table's sections, in a fixed order, from the files in SOURCES.
      def extract(*files)
        by_path = files.to_h { [_1.path, _1] }
        missing = SOURCES.keys - by_path.keys
        raise ExtractError, "layout needs #{missing.join(", ")}" unless missing.empty?

        qcom, qdefs, coldut, fault, machine, parameters, cold_disk, sym =
          by_path.values_at(CONSTANTS, COLD_LOAD, BUILDER, PAGE_FAULT, MACHINE, PARAMETERS, COLD_DISK, SYMBOLS)
        fault_items, machine_items = [fault, machine].map { Profile.microcode_items(_1) }
        constants = CONSTANT_NAMES.flat_map { |path, names| names.map { integer_constant(by_path.fetch(path), _1) } }
        value = constants.to_h { [_1.fetch("name"), _1.fetch("value")] }.method(:fetch)
        symbols = SymbolFile.read(sym, sizes: SymbolFile.memory_sizes(qcom))
        a_memory = ->(name) { SymbolFile.fetch(symbols, name, memory: "A-MEM") }
        lowest_direct = { symbol: a_memory.(LOWEST_DIRECT), file: parameters, items: Profile.microcode_items(parameters) }
        pht_fields = page_hash_fields(qcom, file: fault, items: fault_items)
        space = address_space(qcom, pht_fields:, constants:)
        areas = areas(qcom, qdefs:, coldut:)
        sections = {
          "constants" => { "form" => "DEFCONST", "entries" => constants },
          "address_space" => space, "areas" => areas,
          "area_layout" => area_layout(coldut, areas:, constants:, value:, space:),
          "system_communication" => system_communication(qcom),
          "scratch_pad" => scratch_pad(qdefs, coldut, value:),
          "region_bits" => Profile.alternating(qcom, "Q-REGION-BITS-VALUES"),
          "page_hash_fields" => pht_fields,
          "page_hash_table" => page_hash_table(fault, fault_items, fields: pht_fields, areas:, value:)
                               .merge("registers" => PHT_REGISTERS.map { a_memory.(_1).to_h }),
          "physical_page_data" => physical_page_data(fault, fault_items, areas:, value:),
          "map_loads" => map_loads(fault, fault_items, cold_disk:),
          "address_windows" => address_windows(qcom, file: machine, items: machine_items, space:, lowest_direct:),
          "state_registers" => { "entries" => STATE_REGISTERS.map { a_memory.(_1).to_h } },
          "mouse_registers" => { "entries" => MOUSE_REGISTERS.map { a_memory.(_1).to_h } },
          "a_memory_arrays" => Profile.alternating(qcom, "A-MEMORY-ARRAY-LOCATIONS")
        }
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # (DEFCONST name value), where value is an integer or a series of
      # feature conditionals of which exactly one is #+CADR.
      def integer_constant(file, name)
        call = Profile.single_call(file, heads: ["DEFCONST"], name:, top_level: true)
        value = case call.items
                in [_, _, LispReader::Int => int] then int
                in [_, _, *choices] if !choices.empty? && choices.all?(LispReader::Conditional)
                  feature_choice(file, choices, name:)
                else nil
                end
        raise ExtractError, "#{file.path}:#{call.line}: #{name} is not an integer constant" unless value

        { "name" => name, "value" => value.value, "citation" => file.cite(call) }
      end

      def feature_choice(file, choices, name:)
        chosen = choices.select { _1 in LispReader::Conditional[if_present: true, feature: LispReader::Sym[name: FEATURE]] }
        return chosen.first.form if chosen.size == 1 && chosen.first.form.is_a?(LispReader::Int)

        raise ExtractError, "#{file.path}:#{choices.first.line}: #{name} has no single integer #+#{FEATURE} value"
      end

      # The address space: pages of PAGE-SIZE words, numbered by the page
      # hash table's virtual page number field, which starts at the
      # page-offset bits. Pointer bits from its end up take no part in
      # finding a page.
      def address_space(qcom, pht_fields:, constants:)
        page = constants.find { _1.fetch("name") == "PAGE-SIZE" }
        page_bits = log2(page.fetch("value"), file: qcom, what: "PAGE-SIZE")
        pointer = Profile.alternating(qcom, "Q-FIELD-VALUES").fetch("entries").find { _1.fetch("name") == "%%Q-POINTER" }
        raise ExtractError, "#{qcom.path}: %%Q-POINTER is not defined" unless pointer

        vpn = pht_fields.fetch("entries").filter_map { _1["microcode"] }.find { _1.fetch("name") == VPN_FIELD }
        raise ExtractError, "#{PAGE_FAULT}: #{VPN_FIELD} is not defined for a page hash table field" unless vpn
        unless vpn.fetch("position") == page_bits && vpn.fetch("position") + vpn.fetch("size") <= pointer.fetch("size")
          raise ExtractError, "#{PAGE_FAULT}: #{VPN_FIELD} does not start at the page offset within a pointer"
        end

        mapped = vpn.fetch("position") + vpn.fetch("size")
        { "status" => "derived", "page_size" => page.fetch("value"), "page_bits" => page_bits,
          "pointer_bits" => pointer.fetch("size"), "mapped_bits" => mapped, "pages" => 1 << vpn.fetch("size"),
          "rule" => "a virtual page is PAGE-SIZE words, numbered by #{VPN_FIELD}, which starts at bit " \
                    "log2(PAGE-SIZE); mapped_bits is where it ends, and pointer bits from there up are " \
                    "not part of the page number",
          "derived_from" => [page, pointer, vpn].map { _1.slice("name", "citation") },
          "confirm" => ADDRESS_CONFIRM }
      end

      def log2(value, file:, what:)
        return value.bit_length - 1 if value.positive? && (value & (value - 1)).zero?

        raise ExtractError, "#{file.path}: #{what} #{value} is not a power of two"
      end

      # AREA-LIST in order (the area number is the index), each with its
      # cold-load size in pages (null: not listed, one page), region size
      # (null: not listed), whether it is fixed (up to the last fixed area
      # CREATE-AREAS names) and its membership of each AREA_SETS list.
      def areas(qcom, qdefs:, coldut:)
        list = Profile.defconst_list(qcom, "AREA-LIST")
        names = list.items.map { symbol(_1, file: qcom, list: "AREA-LIST") }
        duplicate = names.group_by(&:name).find { _2.size > 1 }
        raise ExtractError, "#{qcom.path}:#{duplicate.last.last.line}: AREA-LIST names #{duplicate.first} twice" if duplicate

        known = names.map(&:name)
        sizes = area_values(qcom, "COLD-LOAD-AREA-SIZES", known:)
        regions = area_values(qdefs, "COLD-LOAD-REGION-SIZES", known:)
        sets = AREA_SETS.transform_values { area_set(qdefs, _1, known:) }
        last_fixed = last_fixed_area(coldut, known:)
        fixed_through = known.index(last_fixed.fetch("name"))
        entries = names.each_with_index.map do |symbol, number|
          { "name" => symbol.name, "number" => number, "pages" => sizes[symbol.name],
            "region_size" => regions[symbol.name], "fixed" => number <= fixed_through,
            **sets.transform_values { _1.include?(symbol.name) }, "citation" => qcom.cite(symbol) }
        end
        { "list" => "AREA-LIST", "citation" => qcom.cite(list), "last_fixed" => last_fixed,
          "sizes" => sizes_citation(qcom, "COLD-LOAD-AREA-SIZES"), "region_sizes" => sizes_citation(qdefs, "COLD-LOAD-REGION-SIZES"),
          "sets" => AREA_SETS.transform_values { sizes_citation(qdefs, _1) }, "entries" => entries }
      end

      def symbol(node, file:, list:)
        return node if node.is_a?(LispReader::Sym)

        raise ExtractError, "#{file.path}:#{node.line}: #{list}: expected a symbol"
      end

      def sizes_citation(file, name) = { "list" => name, "citation" => file.cite(Profile.defconst_list(file, name)) }

      # An alternating list (area value ...) as area => value; every area
      # must be in AREA-LIST and the value a positive integer.
      def area_values(file, name, known:)
        Profile.alternating(file, name).fetch("entries").to_h do |entry|
          area, value = entry.values_at("name", "value")
          unless known.include?(area) && value.positive?
            raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{name}: #{area} is not an area " \
                                "with a positive value"
          end

          [area, value]
        end
      end

      def area_set(file, name, known:)
        Profile.defconst_list(file, name).items.map do |item|
          symbol = symbol(item, file:, list: name)
          raise ExtractError, "#{file.path}:#{symbol.line}: #{name} names unknown area #{symbol.name}" unless known.include?(symbol.name)

          symbol.name
        end
      end

      # The area CREATE-AREAS compares its loop variable with,
      # (EQ AREA 'name): from it on, areas start on address-space quantum
      # boundaries.
      def last_fixed_area(coldut, known:)
        create = Profile.single_call(coldut, heads: ["DEFUN"], name: "CREATE-AREAS", top_level: true)
        found = Profile.to_enum(:each_node, create).filter_map do |node, _plain|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "EQ"], LispReader::Sym[name: "AREA"],
                                      LispReader::Prefixed[kind: :quote, form: LispReader::Sym => area]]] then area
          else nil
          end
        end
        unless found.size == 1 && known.include?(found.first.name)
          raise ExtractError, "#{coldut.path}: CREATE-AREAS does not compare AREA with one area name"
        end

        { "name" => found.first.name, "citation" => coldut.cite(found.first) }
      end

      # Where the cold load puts each fixed area, as CREATE-AREAS lays
      # them out from address 0 in AREA-LIST order: an area takes its
      # cold-load pages (one if unlisted) of PAGE-SIZE words, and the last
      # fixed area is padded so the first dynamic area starts on a
      # %ADDRESS-SPACE-QUANTUM-SIZE boundary. Unverified if the builder
      # addresses a system-communication word at another origin.
      def area_layout(coldut, areas:, constants:, value:, space:)
        page = value.("PAGE-SIZE")
        quantum = value.("%ADDRESS-SPACE-QUANTUM-SIZE")
        log2(quantum, file: coldut, what: "%ADDRESS-SPACE-QUANTUM-SIZE")
        fixed = areas.fetch("entries").select { _1.fetch("fixed") }
        placed = fixed.each_with_object([]) do |area, out|
          origin = out.empty? ? 0 : out.last.fetch("origin") + out.last.fetch("words")
          words = (area.fetch("pages") || 1) * page
          words += -(origin + words) % quantum if area.equal?(fixed.last)
          out << { "name" => area.fetch("name"), "origin" => origin, "words" => words }
        end
        dynamic = placed.last.fetch("origin") + placed.last.fetch("words")
        raise ExtractError, "#{CONSTANTS}: the fixed areas pass the mapped address space" if dynamic >= 1 << space.fetch("mapped_bits")

        builder = Profile.single_call(coldut, heads: ["DEFUN"], name: "CREATE-AREAS", top_level: true)
        sizer = Profile.single_call(coldut, heads: ["DEFUN"], name: "GET-AREA-SIZE", top_level: true)
        check = system_communication_origin(coldut)
        origin = placed.find { _1.fetch("name") == "SYSTEM-COMMUNICATION-AREA" }&.fetch("origin")
        agrees = check.nil? || check.fetch("value") == origin
        { "status" => agrees ? "derived" : "unverified", "entries" => placed, "dynamic_origin" => dynamic,
          "rule" => "from address 0 in AREA-LIST order each fixed area takes its cold-load pages, one when " \
                    "unlisted, of PAGE-SIZE words; the last fixed area is padded so that its end, where the " \
                    "dynamic areas begin, is a multiple of %ADDRESS-SPACE-QUANTUM-SIZE",
          "derived_from" => [*constants.select { %w[PAGE-SIZE %ADDRESS-SPACE-QUANTUM-SIZE].include?(_1.fetch("name")) }
                                      .map { _1.slice("name", "citation") },
                             areas.slice("list", "citation"), areas.fetch("sizes"),
                             { "name" => "CREATE-AREAS", "citation" => coldut.cite(builder) },
                             { "name" => "GET-AREA-SIZE", "citation" => coldut.cite(sizer) }],
          **(agrees ? {} : { "conflicts_with" => [check] }),
          "confirm" => LAYOUT_CONFIRM }
      end

      # The builder's one (+ origin %SYS-COM-name) with an integer origin:
      # an address it computes from the system-communication area's origin
      # written as a number. nil when there is none.
      def system_communication_origin(coldut)
        found = coldut.nodes.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "+"], LispReader::Int => origin,
                                              LispReader::Sym[name: /\A%SYS-COM-/]], tail: nil] then origin
          else nil
          end
        end
        raise ExtractError, "#{coldut.path}: #{found.size} system-communication origins written as numbers" if found.size > 1

        found.first&.then { { "name" => "SYSTEM-COMMUNICATION-AREA", "value" => _1.value, "citation" => coldut.cite(_1) } }
      end

      # SYSTEM-COMMUNICATION-AREA-QS: each word's code is its index in the
      # area, so the assignment must not shift.
      def system_communication(qcom)
        Profile.enumeration(qcom, "SYSTEM-COMMUNICATION-AREA-QS").tap do |section|
          shift, init = section.fetch("assignment").values_at("shift", "init")
          next if shift.zero? && !init.negative? && section.fetch("entries").all? { _1.fetch("code") >= 0 }

          raise ExtractError, "#{qcom.path}: SYSTEM-COMMUNICATION-AREA-QS is not numbered by word index"
        end
      end

      # The scratch-pad words: the pointers at their index in
      # SCRATCH-PAD-INIT-AREA and the parameters from
      # SCRATCH-PAD-PARAMETER-OFFSET, as SCRATCH-STORE-Q places them. No
      # release file places the temps; they are listed unverified.
      def scratch_pad(qdefs, coldut, value:)
        offset = value.("SCRATCH-PAD-PARAMETER-OFFSET")
        temp_offset = value.("SCRATCH-PAD-TEMP-OFFSET")
        pointers, parameters, temps = %w[SCRATCH-PAD-POINTERS SCRATCH-PAD-PARAMETERS SCRATCH-PAD-TEMPS].map do |name|
          list = Profile.defconst_list(qdefs, name)
          { "list" => name, "citation" => qdefs.cite(list),
            "symbols" => list.items.map { symbol(_1, file: qdefs, list: name) } }
        end
        if pointers.fetch("symbols").size > offset || parameters.fetch("symbols").size > temp_offset
          raise ExtractError, "#{qdefs.path}: scratch-pad pointers or parameters overflow their offset"
        end
        placed_names = [pointers, parameters].flat_map { _1.fetch("symbols") }.map(&:name)
        raise ExtractError, "#{qdefs.path}: a scratch-pad word is named twice" unless placed_names.uniq.size == placed_names.size

        store = Profile.single_call(coldut, heads: ["DEFUN"], name: "SCRATCH-STORE-Q", top_level: true)
        placed = ->(group, base) { group.except("symbols").merge("entries" => words(qdefs, group, base:)) }
        { "status" => "derived",
          "rule" => "a pointer is at its index in SCRATCH-PAD-INIT-AREA, a parameter at " \
                    "SCRATCH-PAD-PARAMETER-OFFSET plus its index",
          "derived_from" => [{ "name" => "SCRATCH-STORE-Q", "citation" => coldut.cite(store) },
                             integer_constant(qdefs, "SCRATCH-PAD-PARAMETER-OFFSET").slice("name", "citation"),
                             *[pointers, parameters].map { _1.slice("list", "citation") }],
          "confirm" => SCRATCH_CONFIRM,
          "pointers" => placed.call(pointers, 0), "parameters" => placed.call(parameters, offset),
          "temps" => { "status" => "unverified", "confirm" => TEMPS_CONFIRM }
            .merge(temps.except("symbols"), "entries" => words(qdefs, temps, base: nil)) }
      end

      def words(file, group, base:) =
        group.fetch("symbols").each_with_index.map do |symbol, index|
          { "name" => symbol.name, "index" => index, **(base ? { "offset" => base + index } : {}),
            "citation" => file.cite(symbol) }
        end

      # PAGE-VALUES, each byte specifier given with the page-fault
      # microcode's DEF-DATA-FIELD of the same name less "%%" when there is
      # one, and unverified, naming it in conflicts_with, when they differ.
      # microcode_only lists the microcode's PHT fields the list lacks.
      def page_hash_fields(qcom, file:, items:)
        section = Profile.alternating(qcom, "PAGE-VALUES")
        defined = data_fields(file, items).select { _1.fetch("name").start_with?("PHT") }
        names = section.fetch("entries").map { _1.fetch("name").delete_prefix("%%") }
        entries = section.fetch("entries").map do |entry|
          field = defined.find { _1.fetch("name") == entry.fetch("name").delete_prefix("%%") }
          next entry unless field && entry.fetch("name").start_with?("%%")

          same = entry.values_at("position", "size") == field.values_at("position", "size")
          entry.merge(**(same ? {} : { "status" => "unverified", "conflicts_with" => ["microcode"], "confirm" => FIELD_CONFIRM }),
                      "microcode" => field)
        end
        section.merge("entries" => entries, "microcode_only" => defined.reject { names.include?(_1.fetch("name")) })
      end

      # Every (DEF-DATA-FIELD name size position) among microcode items.
      def data_fields(file, items)
        items.filter_map do |item|
          next unless item in LispReader::List[items: [LispReader::Sym[name: "DEF-DATA-FIELD"], *]]

          case item
          in LispReader::List[items: [_, LispReader::Sym => name, LispReader::Int[value: ^(1..WORD_BITS)] => size,
                                      LispReader::Int[value: ^(0...WORD_BITS)] => at], tail: nil]
            raise ExtractError, "#{file.path}:#{item.line}: #{name.name} passes bit #{WORD_BITS}" if at.value + size.value > WORD_BITS

            { "name" => name.name, "position" => at.value, "size" => size.value, "citation" => file.cite(item) }
          else raise ExtractError, "#{file.path}:#{item.line}: malformed DEF-DATA-FIELD"
          end
        end.tap do |fields|
          twice = fields.map { _1.fetch("name") }.tally.find { _2 > 1 }
          raise ExtractError, "#{file.path}: DEF-DATA-FIELD #{twice.first} is defined twice" if twice
        end
      end

      # The page hash table: entries of one word per PHTn prefix of its
      # fields, probed with the stride the probe block adds (unverified if
      # they differ); its cold-load size; and the hash, read as the byte
      # fields, constants and A-PHT registers of the hash block.
      def page_hash_table(file, items, fields:, areas:, value:)
        words = fields.fetch("entries").filter_map { PHT_FIELD.match(_1.fetch("name"))&.captures&.first&.to_i }.uniq.sort
        raise ExtractError, "#{CONSTANTS}: PAGE-VALUES fields are not of words 1..n" unless words == (1..words.size).to_a

        probe = block(file, items, label: PROBE_BLOCK)
        stride = probe.fetch(:constants)
        raise ExtractError, "#{file.path}: #{PROBE_BLOCK} adds #{stride.size} constants, expected 1" unless stride.size == 1

        hash = block(file, items, label: HASH_BLOCK)
        pages = cold_load_pages(areas, "PAGE-TABLE-AREA")
        size = pages * value.("PAGE-SIZE")
        raise ExtractError, "#{CONSTANTS}: PAGE-TABLE-AREA is not a whole number of entries" unless (size % words.size).zero?

        stride_agrees = stride.first.fetch("value") == words.size
        agrees = stride_agrees && hash_shape?(hash)
        { "status" => agrees ? "derived" : "unverified", "entry_words" => words.size,
          "probe_stride" => stride.first, "cold_load_pages" => pages, "cold_load_entries" => size / words.size,
          "hash" => { "block" => HASH_BLOCK, "citation" => hash.fetch(:citation), "byte_fields" => hash.fetch(:byte_fields),
                      "constants" => hash.fetch(:constants), "registers" => hash.fetch(:registers).grep(/\AA-PHT-/) },
          "end" => search_end(file, items),
          "rule" => "an entry has a word for each PHTn field prefix; the hash is the first byte field of the " \
                    "address XOR the second with the constant's bits cleared, ANDed with A-PHT-INDEX-MASK and " \
                    "less A-PHT-INDEX-LIMIT when not below it; a probe moves by probe_stride and wraps at " \
                    "A-PHT-INDEX-LIMIT; both registers are set at boot. Unverified when the stride differs " \
                    "from entry_words or the hash block lacks this shape (two byte fields, one constant, both " \
                    "registers); its ALU operations are not read",
          "derived_from" => [fields.slice("list", "citation"), { "name" => PROBE_BLOCK, "citation" => probe.fetch(:citation) },
                             { "name" => HASH_BLOCK, "citation" => hash.fetch(:citation) }],
          **(stride_agrees ? {} : { "conflicts_with" => ["probe_stride"] }),
          "confirm" => PHT_CONFIRM }
      end

      # Where a lookup ends. SPHT2 first returns "page not in PHT" when the
      # entry just read has its valid bit clear, so the first invalid entry
      # from the hash on ends the search (an insert takes that hole); there
      # is no pass count. The delete scan (PHTDEL3) stops at the same hole
      # after moving back each later entry the deleted hole would cut off
      # from its hash, which keeps the rule sound. Another shape is refused:
      # no other end rule is known.
      def search_end(file, items)
        stop = instructions(items, label: SEARCH_END_BLOCK, file:).first
        scan = instructions(items, label: DELETE_SCAN_BLOCK, file:).find { valid_test?(_1, "JUMP-IF-BIT-CLEAR") }
        unless stop && valid_test?(stop, "POPJ-IF-BIT-CLEAR") && scan
          raise ExtractError, "#{file.path}: #{SEARCH_END_BLOCK} and #{DELETE_SCAN_BLOCK} do not both stop at an " \
                              "entry whose #{VALID_FIELD} is clear"
        end

        { "value" => "first-invalid", "citation" => file.cite(stop),
          "delete" => { "name" => DELETE_SCAN_BLOCK, "citation" => file.cite(scan) },
          "rule" => "a lookup reads entries from the hash on and ends at the entry whose virtual page matches " \
                    "(found) or at the first entry whose #{VALID_FIELD} is clear (absent; an insert takes that " \
                    "hole); it has no pass limit, so a table with no hole never ends. Deletion scans from the " \
                    "hole to the next invalid entry and moves into the hole each entry whose hash does not lie " \
                    "cyclically after the hole, making its place the new hole, so no hole splits a probe chain. " \
                    "A valid entry whose virtual page is all ones is a dummy naming no page (it holds a free " \
                    "frame) and always moves into the hole. The delete half is cited, not checked" }
      end

      def instructions(items, label:, file:) =
        items.drop(Profile.label_index(file, items, label:) + 1).take_while { !_1.is_a?(LispReader::Sym) }

      def valid_test?(node, operation)
        node in LispReader::List[items: [LispReader::Sym[name: ^operation], LispReader::Sym[name: VALID_FIELD],
                                         LispReader::Sym[name: "READ-MEMORY-DATA"], *]]
      end

      def hash_shape?(hash) =
        hash.fetch(:byte_fields).size == 2 && hash.fetch(:constants).size == 1 &&
        (HASH_REGISTERS - hash.fetch(:registers)).empty?

      # How the microcode loads the level-2 map. reload: for a found entry
      # whose swap status dispatches to RELOAD_BLOCK, the block checks the
      # entry's map status through VERIFY_DISPATCH and writes the entry's
      # second word, through MAP_WORD_FIELD, into the map whole, so the
      # map's access, status and meta bits are the entry's (unverified when
      # the entry's and the map's access-status-and-meta fields differ, or
      # the field does not start at bit 0 and cover them). wired: each page
      # below the wired size is mapped at boot to its own frame with the map
      # bits of WIRED_BLOCK's constant, decoded into MAP_FIELDS.
      def map_loads(file, items, cold_disk:)
        fields = data_fields(file, items).to_h { [_1.fetch("name"), _1] }
        field = ->(name) { fields.fetch(name) { raise ExtractError, "#{file.path}: no DEF-DATA-FIELD #{name}" } }
        word = field.(MAP_WORD_FIELD)
        outside = MAP_FIELDS.values.find { !covers?(word, field.(_1)) }
        raise ExtractError, "#{file.path}: #{outside} lies outside #{MAP_WORD_FIELD}" if outside

        { "reload" => map_reload(file, items, field:),
          "wired" => wired_map(cold_disk, Profile.microcode_items(cold_disk), field:) }
      end

      def map_reload(file, items, field:)
        word, map_bits, pht_bits = [MAP_WORD_FIELD, MAP_BITS_FIELD, PHT2_BITS_FIELD].map(&field)
        agrees = span(map_bits) == span(pht_bits) && word.fetch("position").zero? && covers?(word, map_bits)
        dispatch = Profile.dispatch(file, items, label: RELOAD_DISPATCH)
        statuses = dispatch.fetch("entries").select { _1.fetch("entry") == [RELOAD_BLOCK] }.map { _1.fetch("value") }
        block = instructions(items, label: RELOAD_BLOCK, file:)
        verify = block.find { verify_dispatch?(_1) }
        write = block.find { map_write?(_1) }
        if statuses.empty? || verify.nil? || write.nil?
          raise ExtractError, "#{file.path}: #{RELOAD_BLOCK} is not a #{RELOAD_DISPATCH} entry that checks " \
                              "#{MAP_STATUS_FIELD} through #{VERIFY_DISPATCH} and writes the map from " \
                              "#{MAP_WORD_FIELD} of READ-MEMORY-DATA"
        end

        halting = Profile.dispatch(file, items, label: VERIFY_DISPATCH).fetch("entries")
                         .select { _1.fetch("entry").include?("ILLOP") }.map { _1.fetch("value") }
        { "status" => agrees ? "derived" : "unverified", "block" => RELOAD_BLOCK, "citation" => file.cite(write),
          "swap_statuses" => statuses, "dispatch" => dispatch.slice("dispatch", "citation"),
          "verify" => { "dispatch" => VERIFY_DISPATCH, "citation" => file.cite(verify), "halting_map_statuses" => halting },
          "word" => word, "map_bits" => map_bits, "entry_bits" => pht_bits,
          "rule" => "a reference that misses the level-2 map to a page whose entry is found with one of " \
                    "swap_statuses (the others first set it to normal and fall into the block) halts when the " \
                    "entry's map status is one of verify halting_map_statuses, and otherwise loads the map with " \
                    "the entry's second word through word, so the map's access, status and meta bits, among them " \
                    "the oldspace and extra-PDL meta bits, are the entry's entry_bits. Only this path is " \
                    "described: a meta-bit check on a page whose map is not loaded reads the region's bits",
          "derived_from" => RELOAD_PARTS, "confirm" => MAP_CONFIRM }
      end

      # (DISPATCH status-field READ-MEMORY-DATA verify-table)
      def verify_dispatch?(node)
        node in LispReader::List[items: [LispReader::Sym[name: "DISPATCH"], LispReader::Sym[name: MAP_STATUS_FIELD],
                                         LispReader::Sym[name: "READ-MEMORY-DATA"], LispReader::Sym[name: VERIFY_DISPATCH]],
                                 tail: nil]
      end

      # ((VMA) map-word-field READ-MEMORY-DATA ...)
      def map_write?(node)
        node in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: "VMA"]], tail: nil],
                                         LispReader::Sym[name: MAP_WORD_FIELD], LispReader::Sym[name: "READ-MEMORY-DATA"], *]]
      end

      def span(field) = field.fetch("position")...(field.fetch("position") + field.fetch("size"))

      def covers?(outer, inner) = span(outer).cover?(span(inner))

      # WIRED_BLOCK's first instruction, (VMA-WRITE-MAP) of the page's own
      # frame plus a constant of BYTE-VALUEs; the constant's map word is
      # decoded into MAP_FIELDS. Only the write enable may lie outside the
      # word.
      def wired_map(file, items, field:)
        write = instructions(items, label: WIRED_BLOCK, file:).first
        values = wired_byte_values(file, write, field:)
        word_field = field.(MAP_WORD_FIELD)
        stray = values.find { _1.fetch("field") != WRITE_ENABLE_FIELD && !covers?(word_field, field.(_1.fetch("field"))) }
        raise ExtractError, "#{file.path}: #{WIRED_BLOCK} sets #{stray.fetch("field")} outside the map word" if stray

        word = values.reject { _1.fetch("field") == WRITE_ENABLE_FIELD }.sum { _1.fetch("value") << _1.fetch("position") }
        { "block" => WIRED_BLOCK, "citation" => file.cite(write), "byte_values" => values, "map_bits" => word,
          **MAP_FIELDS.transform_values { decode(word, field.(_1)) },
          "wired_size" => { "block" => WIRED_SIZE_BLOCK, "citation" => label_citation(file, items, WIRED_SIZE_BLOCK) },
          "rule" => "at boot each page below the wired size (the word count %SYS-COM-WIRED-SIZE, which " \
                    "wired_size reads) is mapped to the frame of the same number with map_bits, decoded into " \
                    "the other fields; wired pages have no page hash table entry" }
      end

      def wired_byte_values(file, write, field:)
        case write
        in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: "VMA-WRITE-MAP"]], tail: nil],
                                    LispReader::Sym[name: "VMA-PHYS-PAGE-ADDR-PART"], LispReader::Sym[name: "MD"],
                                    LispReader::List[items: [LispReader::Sym[name: "A-CONSTANT"], constant], tail: nil]],
                            tail: nil]
          case constant
          in LispReader::List[items: [LispReader::Sym[name: "PLUS"], *terms], tail: nil]
            terms.map { byte_value(file, _1, field:) }
          else raise ExtractError, "#{file.path}: #{WIRED_BLOCK} constant is not (PLUS (BYTE-VALUE field n)...)"
          end
        else raise ExtractError, "#{file.path}: #{WIRED_BLOCK} does not start by mapping a page to its own frame"
        end
      end

      def decode(word, field) = (word >> field.fetch("position")) & ((1 << field.fetch("size")) - 1)

      def label_citation(file, items, label) = file.cite(items[Profile.label_index(file, items, label:)])

      # (BYTE-VALUE field value) of a field defined in the page-fault file,
      # the value within the field.
      def byte_value(file, node, field:)
        case node
        in LispReader::List[items: [LispReader::Sym[name: "BYTE-VALUE"], LispReader::Sym => name, LispReader::Int => value], tail: nil]
          spec = field.(name.name)
          unless (0...(1 << spec.fetch("size"))).cover?(value.value)
            raise ExtractError, "#{file.path}:#{node.line}: #{value.value} does not fit #{name.name}"
          end

          { "field" => name.name, "value" => value.value, "position" => spec.fetch("position") }
        else raise ExtractError, "#{file.path}:#{node.line}: #{WIRED_BLOCK} constant term is not (BYTE-VALUE field n)"
        end
      end

      # Physical-page data: one word per physical page frame holding the
      # frame's page hash table index in the field the findcore block reads
      # (all ones: no entry, which the block compares with) and GC data in
      # the field the PHT delete block keeps.
      def physical_page_data(file, items, areas:, value:)
        findcore = block(file, items, label: FINDCORE_BLOCK)
        index = single(findcore.fetch(:byte_fields), file:, what: "#{FINDCORE_BLOCK} byte fields")
        raise ExtractError, "#{file.path}: #{FINDCORE_BLOCK} reads a field of no fixed size" unless index.fetch("size").is_a?(Integer)

        none = (1 << index.fetch("size")) - 1
        marker = findcore.fetch(:constants).find { _1.fetch("value") == none }
        raise ExtractError, "#{file.path}: #{FINDCORE_BLOCK} never compares with #{none}" unless marker

        delete = block(file, items, label: PHT_DELETE_BLOCK)
        kept = delete.fetch(:byte_fields).select { _1.fetch("size").is_a?(Integer) }
        gc = single(kept.reject { overlap?(_1, index) }, file:, what: "#{PHT_DELETE_BLOCK} byte fields beside the index")
        pages = cold_load_pages(areas, "PHYSICAL-PAGE-DATA")
        page = value.("PAGE-SIZE")
        { "status" => "derived", "pht_index" => index, "no_entry" => marker, "gc_data" => gc,
          "cold_load_pages" => pages, "cold_load_frames" => pages * page, "cold_load_memory_words" => pages * page * page,
          "rule" => "the word for a frame is indexed by its physical page number; pht_index is a page hash " \
                    "table word index, no_entry when the frame holds no hashed page; the cold-load size covers " \
                    "one word per frame",
          "derived_from" => [{ "name" => FINDCORE_BLOCK, "citation" => findcore.fetch(:citation) },
                             { "name" => PHT_DELETE_BLOCK, "citation" => delete.fetch(:citation) }],
          "confirm" => PPD_CONFIRM }
      end

      def overlap?(one, other) =
        one.fetch("position") < other.fetch("position") + other.fetch("size") &&
        other.fetch("position") < one.fetch("position") + one.fetch("size")

      def single(found, file:, what:)
        return found.first if found.size == 1

        raise ExtractError, "#{file.path}: #{found.size} #{what}, expected 1"
      end

      def cold_load_pages(areas, name) = areas.fetch("entries").find { _1.fetch("name") == name }&.fetch("pages") ||
                                         raise(ExtractError, "#{CONSTANTS}: #{name} has no cold-load size")

      # A microcode block, from its label to the next label: the citation
      # of the label, every (BYTE-FIELD size position) in it (a size may be
      # (DIFFERENCE name n)), every (A-CONSTANT n), and the A- and M-
      # registers it names, in order of appearance.
      def block(file, items, label:)
        at = Profile.label_index(file, items, label:)
        nodes = instructions(items, label:, file:).flat_map { |item| Profile.to_enum(:each_node, item).map { |node, _plain| node } }
        { citation: file.cite(items[at]),
          byte_fields: nodes.filter_map { byte_field(file, _1) },
          constants: nodes.filter_map do |node|
            case node
            in LispReader::List[items: [LispReader::Sym[name: "A-CONSTANT"], LispReader::Int => constant], tail: nil] then { "value" => constant.value, "citation" => file.cite(constant) }
            else nil
            end
          end,
          registers: nodes.filter_map { _1.name if _1 in LispReader::Sym[name: /\A[AM]-/] }.uniq }
      end

      def byte_field(file, node)
        return unless node in LispReader::List[items: [LispReader::Sym[name: "BYTE-FIELD"], *]]

        case node
        in LispReader::List[items: [_, LispReader::Int[value: ^(1..WORD_BITS)] => size,
                                    LispReader::Int[value: ^(0...WORD_BITS)] => at], tail: nil]
          { "position" => at.value, "size" => size.value, "citation" => file.cite(node) }
        in LispReader::List[items: [_, LispReader::List[items: [LispReader::Sym[name: "DIFFERENCE"], LispReader::Sym => name,
                                                                LispReader::Int[value: ^(0...WORD_BITS)] => minus]],
                                    LispReader::Int[value: ^(0...WORD_BITS)] => at], tail: nil]
          { "position" => at.value, "size" => { "name" => name.name, "minus" => minus.value }, "citation" => file.cite(node) }
        else raise ExtractError, "#{file.path}:#{node.line}: malformed BYTE-FIELD"
        end
      end

      # The directly mapped windows: each constant's address (the byte its
      # PPSS selects of the literal, which the release loads from the
      # literal's first bignum digit), with the microcode's ASSIGNs of the
      # address and of the address below mapped_bits. Unverified when they
      # disagree. lowest_direct is the symbol of A-LOWEST-DIRECT-VIRTUAL-ADDRESS
      # with the parameters file and items that give its initial value.
      def address_windows(qcom, file:, items:, space:, lowest_direct:)
        assigns = items.each_with_object({}) do |item, out|
          next unless item in LispReader::List[items: [LispReader::Sym[name: "ASSIGN"], LispReader::Sym => name,
                                                       LispReader::Int => assigned], tail: nil]

          raise ExtractError, "#{file.path}:#{item.line}: #{name.name} is assigned twice" if out.key?(name.name)

          out[name.name] = { "name" => name.name, "value" => assigned.value, "citation" => file.cite(item) }
        end
        mask = (1 << space.fetch("mapped_bits")) - 1
        entries = WINDOWS.map do |window, constant, lowest, internal|
          address = window_constant(qcom, constant)
          # The value each microcode ASSIGN should hold, by name.
          expected = { lowest => address.fetch("address"), internal => address.fetch("address") & mask }.except(nil)
          assigned = expected.keys.to_h { [_1, assigns[_1] || raise(ExtractError, "#{file.path}: no ASSIGN #{_1}")] }
          parts = { "microcode" => assigned[lowest], "internal" => assigned[internal] }
          wrong = parts.select { |_, assign| assign && assign.fetch("value") != expected.fetch(assign.fetch("name")) }.keys
          { "window" => window, **address, **parts,
            **(wrong.empty? ? {} : { "status" => "unverified", "conflicts_with" => wrong, "confirm" => WINDOW_CONFIRM }) }
        end
        { "form" => "DEFCONST", "confirm" => WINDOW_CONFIRM, "entries" => entries,
          "lowest_direct" => lowest_direct_address(**lowest_direct, assigns:) }
      end

      # The variable's A-memory address and its initial value: the (name)
      # after its label in the parameters, where name is one of the window
      # ASSIGNs in WINDOWS.
      def lowest_direct_address(symbol:, file:, items:, assigns:)
        at = Profile.label_index(file, items, label: symbol.name)
        initial = items[at + 1]
        unless initial in LispReader::List[items: [LispReader::Sym => name], tail: nil]
          raise ExtractError, "#{file.path}:#{items[at].line}: #{symbol.name} is not followed by (name)"
        end

        window_names = WINDOWS.flat_map { |_, _, lowest, internal| [lowest, internal] }.compact
        unless window_names.include?(name.name)
          raise ExtractError, "#{file.path}:#{initial.line}: #{name.name} is not a window ASSIGN"
        end

        { **symbol.to_h, "initial" => assigns.fetch(name.name).fetch("value"), "initial_form" => name.name,
          "initial_citation" => file.cite(initial) }
      end

      def window_constant(qcom, name)
        call = Profile.single_call(qcom, heads: ["DEFCONST"], name:, top_level: true)
        unless call.items in [_, _, LispReader::List[items: [LispReader::Sym[name: "%P-LDB-OFFSET"], LispReader::Int => ppss,
                                                             LispReader::Int[value: DIGIT] => literal,
                                                             LispReader::Int[value: 1]], tail: nil]]
          raise ExtractError, "#{qcom.path}:#{call.line}: #{name} is not (%P-LDB-OFFSET ppss literal 1)"
        end

        field = Profile.byte_spec(ppss.value)
        { "name" => name, "address" => (literal.value >> field.position) & ((1 << field.size) - 1),
          "literal" => literal.value, "position" => field.position, "size" => field.size, "citation" => qcom.cite(call) }
      end

      private_class_method :integer_constant, :feature_choice, :address_space, :log2, :areas, :sizes_citation,
                           :symbol, :area_values, :area_set, :last_fixed_area, :area_layout, :system_communication_origin,
                           :system_communication, :scratch_pad, :words, :page_hash_fields, :data_fields,
                           :page_hash_table, :search_end, :instructions, :valid_test?, :hash_shape?, :physical_page_data,
                           :map_loads, :map_reload, :verify_dispatch?, :map_write?, :span, :covers?,
                           :wired_map, :wired_byte_values, :decode, :label_citation, :byte_value,
                           :overlap?, :single, :cold_load_pages, :block, :byte_field, :address_windows, :lowest_direct_address, :window_constant
    end
  end
end
