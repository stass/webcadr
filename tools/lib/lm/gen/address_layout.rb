# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"

module LM
  module Gen
    # Turns a profile's layout table (profiles/*/layout.json), the window
    # aliases of its io table (profiles/*/io.json `windows`) and the
    # instruction-fetch rule of its fef table (profiles/*/fef.json), all
    # parsed with symbolized keys, into the C header include/lm/address_layout.h
    # that the access funnel (src/core/mem.c) routes with.
    #
    # The virtual address space it describes (design.md sections 4.3, 4.4):
    #
    #   [0, paged limit)            paged space, translated through xlate
    #   [paged limit, window base)  the gap, but for the windows' 24-bit forms
    #   [window base, 2^pointer)    the direct windows, one after another
    #
    # The paged limit is the lowest window address the microcode assigns
    # below mapped_bits (`internal`), the lowest direct address, and must
    # be the initial value of A-LOWEST-DIRECT-VIRTUAL-ADDRESS; the window
    # base is the lowest window address. A window with no microcode
    # counterpart (the Multibus window) is not routed. A window's 24-bit
    # form is routed to it when the io table gives it an alias bit.
    # Everything is validated before anything is written: the page geometry
    # agrees with itself and with PAGE-SIZE, each routed window's constant,
    # microcode and internal addresses agree, windows are page aligned,
    # distinct and inside the pointer, each alias is exactly a routed window
    # with bit mapped_bits clear, the M-memory fits in the first window, a
    # page hash table entry is a few words whose virtual page number field
    # numbers exactly the pages xlate is indexed by, the valid bit and frame
    # field lie in one entry word each, the page hash has the rule's shape
    # (two byte fields, one constant, a stride of one entry), and the halfword rule
    # selects the two 16-bit halves of a word. The header also gives the
    # A-memory addresses of the registers the pager and the loader use
    # (LM_A_MEM_<name>): A-LOWEST-DIRECT-VIRTUAL-ADDRESS, the page hash
    # table registers and the state registers, each distinct and inside the
    # A-memory.
    module AddressLayout
      Space = Data.define(:page_bits, :page_size, :mapped_bits, :pointer_bits, :pages, :status, :confirm)
      Window = Data.define(:name, :address, :limit, :sources)
      Fetch = Data.define(:even, :odd, :size, :per_word, :citation)
      Alias = Data.define(:window, :address, :limit)
      Constant = Data.define(:name, :value, :citation)
      # A field of a page hash table entry: `size` bits at `position` of its
      # word `word`.
      Field = Data.define(:name, :word, :position, :size, :citation)
      # The page hash: byte field `high` of an address XOR byte field `low`
      # with the bits of `clear` cleared. A probe steps `stride` words.
      PageHash = Data.define(:high, :low, :clear, :stride, :citation, :end_citation, :status, :confirm)
      ByteField = Data.define(:position, :size)
      # A fixed area: its number is its index in the area list.
      Area = Data.define(:number, :name, :origin, :words)

      MAX_POINTER_BITS = 31
      MAX_A_MEMORY_WORDS = 1 << 16
      HALFWORD_BITS = 16
      WORD_BITS = 32 # lm_q_t
      BYTE_SIZE_BITS = 6 # a byte specifier's value is position * 64 + size
      VIRTUAL_PAGE_FIELD = /\A%%PHT([1-9])-VIRTUAL-PAGE-NUMBER\z/
      PHT_FIELD = /\A%%PHT([1-9])-/
      VALID_FIELD = "%%PHT1-VALID-BIT"
      FRAME_FIELD = "%%PHT2-PHYSICAL-PAGE-NUMBER"
      # The entry fields that decide whether a miss on a resident page fills
      # its translation from the table (design.md 8.2), by C name.
      STATUS_FIELDS = {"SWAP_STATUS" => "%%PHT1-SWAP-STATUS-CODE", "MAP_STATUS" => "%%PHT2-MAP-STATUS-CODE",
                       "META_BITS" => "%%PHT2-META-BITS"}.freeze
      # The status codes the fill reads, by C name, each with its field.
      STATUS_CODES = {
        "LM_PHT_SWAP_NORMAL" => ["%PHT-SWAP-STATUS-NORMAL", "SWAP_STATUS"],
        "LM_PHT_SWAP_WIRED" => ["%PHT-SWAP-STATUS-WIRED", "SWAP_STATUS"],
        "LM_PHT_MAP_READ_ONLY" => ["%PHT-MAP-STATUS-READ-ONLY", "MAP_STATUS"],
        "LM_PHT_MAP_READ_WRITE_FIRST" => ["%PHT-MAP-STATUS-READ-WRITE-FIRST", "MAP_STATUS"],
        "LM_PHT_MAP_READ_WRITE" => ["%PHT-MAP-STATUS-READ-WRITE", "MAP_STATUS"],
        "LM_PHT_MAP_PDL_BUFFER" => ["%PHT-MAP-STATUS-PDL-BUFFER", "MAP_STATUS"]
      }.freeze
      WIRED_SIZE_WORD = "%SYS-COM-WIRED-SIZE"
      POINTER_WIDTH = "Q-POINTER-WIDTH"
      # The only end of a page hash table lookup the pager implements.
      SEARCH_END = "first-invalid"
      A_REGISTER = /\AA-[A-Z0-9]+(?:-[A-Z0-9]+)*\z/
      WINDOW_NAME = /\A[a-z][a-z0-9_]*\z/
      PROFILE_NAME = /\A[A-Za-z0-9_-][A-Za-z0-9._-]*\z/
      CITATION_FILE = %r{\A[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*\z}
      COMMENT_WIDTH = 72
      AREA_LIST_SOURCE = "AREA-LIST"
      LISP_NAME = /\A%{0,2}[A-Z0-9]+(?:-[A-Z0-9#]+)*\z/
      REGION_BYTE_PREFIX = "%%REGION-"
      REGION_VALUE_PREFIX = "%REGION-"
      # The system communication words the allocator reads and writes.
      ALLOCATOR_SYS_COM_WORDS = %w[%SYS-COM-TEMPORARY %SYS-COM-FREE-REGION#-LIST %SYS-COM-PAGE-TABLE-SIZE
                                   %SYS-COM-MEMORY-SIZE].freeze
      # The constants the allocator sizes its tables with.
      ALLOCATOR_CONSTANTS = %w[SIZE-OF-AREA-ARRAYS %ADDRESS-SPACE-QUANTUM-SIZE %ADDRESS-SPACE-MAP-BYTE-SIZE
                               SIZE-OF-HARDWARE-PDL-BUFFER].freeze

      extend self

      def call(layout:, fef:, io:, profile:)
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(PROFILE_NAME)

        check_table(layout, "layout")
        check_table(fef, "fef")
        check_table(io, "io")
        space = address_space(layout)
        section = json_object(layout[:address_windows], "address_windows")
        routed = routed_windows(section, space)
        unrouted = section[:entries].select { _1[:microcode].nil? }.map { _1[:window] }
        a_memory_words = int(constant(layout, "SIZE-OF-HARDWARE-A-MEMORY"), :value, within: 1..MAX_A_MEMORY_WORDS)
        lowest_direct = json_object(section[:lowest_direct], "address_windows lowest_direct")
        expect(int(lowest_direct, :initial, within: 0..), wanted: paged_limit(routed, space),
               what: "address_windows lowest_direct initial")
        render(profile:, space:, windows: routed, unrouted:, confirm: text(section[:confirm], "address_windows confirm"),
               aliases: aliases(io, windows: routed, space:), m_memory: m_memory(layout, routed),
               lowest_direct_initial: citation(lowest_direct[:initial_citation], "address_windows lowest_direct"),
               a_registers: a_registers([lowest_direct, *pht_registers(layout), *state_registers(layout)], a_memory_words:),
               pht_entry_words: pht_entry_words(layout),
               pht_virtual_page: pht_virtual_page(layout, space:, entry_words: pht_entry_words(layout)),
               pht_valid: named_pht_field(layout, VALID_FIELD, entry_words: pht_entry_words(layout), size: 1),
               pht_frame: named_pht_field(layout, FRAME_FIELD, entry_words: pht_entry_words(layout)),
               pht_status: pht_status(layout, entry_words: pht_entry_words(layout)),
               map_halts: map_halts(layout, status: pht_status(layout, entry_words: pht_entry_words(layout))),
               wired_size: system_communication_word(layout, WIRED_SIZE_WORD, page_size: space.page_size),
               pht_hash: pht_hash(layout, space:, entry_words: pht_entry_words(layout)), fetch: instruction_fetch(fef),
               allocator: allocator_lines(layout, page_size: space.page_size))
      end

      private

      def check_table(table, name)
        raise LM::Error, "#{name}: not a table" unless table.is_a?(Hash)
        raise LM::Error, "#{name}: table is #{table[:table].inspect}, not #{name.inspect}" unless table[:table] == name
      end

      def address_space(layout)
        space = json_object(layout[:address_space], "address_space")
        page_bits = int(space, :page_bits, within: 1..16)
        pointer_bits = int(space, :pointer_bits, within: (page_bits + 2)..MAX_POINTER_BITS)
        mapped_bits = int(space, :mapped_bits, within: (page_bits + 1)...pointer_bits)
        expect(int(space, :page_size, within: 1..), wanted: 1 << page_bits, what: "address_space page_size")
        expect(int(space, :pages, within: 1..), wanted: 1 << (mapped_bits - page_bits), what: "address_space pages")
        expect(page_size_constant(layout), wanted: 1 << page_bits, what: "PAGE-SIZE")
        Space.new(page_bits:, page_size: 1 << page_bits, mapped_bits:, pointer_bits:, pages: 1 << (mapped_bits - page_bits),
                  status: text(space[:status], "address_space status"),
                  confirm: text(space[:confirm], "address_space confirm"))
      end

      def page_size_constant(layout) = int(constant(layout, "PAGE-SIZE"), :value, within: 1..)

      def constant(layout, name)
        entries = json_object(layout[:constants], "constants")[:entries]
        raise LM::Error, "constants: entries is not a list" unless entries.is_a?(Array)

        entries.find { _1.is_a?(Hash) && _1[:name] == name } or raise LM::Error, "constants: no #{name}"
      end

      # The 24-bit forms of the routed windows: an io window with an alias
      # bit is reached both at its address and with that bit set. The funnel
      # routes an alias to the window it has with bit mapped_bits set, so the
      # alias bit must be mapped_bits and the set form exactly a routed window.
      def aliases(io, windows:, space:)
        found = json_object(io[:windows], "io windows").filter_map do |name, entry|
          io_alias(name, entry, windows:, space:) if entry.is_a?(Hash) && entry.key?(:alias_bit)
        end
        dup = found.map(&:window).tally.find { _2 > 1 }
        raise LM::Error, "io windows: window #{dup.first} has two aliases" if dup

        found.sort_by(&:address)
      end

      def io_alias(name, entry, windows:, space:)
        bit = 1 << space.mapped_bits
        expect(int(entry, :alias_bit, within: 0..), wanted: space.mapped_bits, what: "io window #{name} alias_bit")
        first = int(entry, :first, within: 0...bit)
        limit = int(entry, :limit, within: (first + 1)..bit)
        window = windows.find { _1.address == first + bit } or
          raise LM::Error, "io window #{name}: #{first + bit} is not a routed window's address"
        expect(limit + bit, wanted: window.limit, what: "io window #{name} limit with the alias bit")
        Alias.new(window: window.name, address: first, limit:)
      end

      # The M-memory, whose words are the first of the A-memory window
      # (design.md 4.3).
      def m_memory(layout, windows)
        window = windows.find { _1.name == "a_memory" } or raise LM::Error, "address_windows: no routed a_memory window"
        entry = constant(layout, "SIZE-OF-HARDWARE-M-MEMORY")
        Constant.new(name: entry[:name], value: int(entry, :value, within: 1...(window.limit - window.address)),
                     citation: citation(entry[:citation], entry[:name]))
      end

      # The paged space ends at the lowest window address below mapped_bits.
      def paged_limit(windows, space) = windows.first.address - (1 << space.mapped_bits)

      def pht_registers(layout)
        registers = json_object(layout[:page_hash_table], "page_hash_table")[:registers]
        raise LM::Error, "page_hash_table: registers is not a list" unless registers.is_a?(Array)

        registers
      end

      def state_registers(layout)
        registers = json_object(layout[:state_registers], "state_registers")[:entries]
        raise LM::Error, "state_registers: entries is not a list" unless registers.is_a?(Array)

        registers
      end

      # A-memory registers by their microcode symbols: each an A-MEM symbol
      # of a distinct name and address inside the A-memory, named in C as
      # LM_A_MEM_ and its name less the A- prefix.
      def a_registers(entries, a_memory_words:)
        registers = entries.map do |entry|
          symbol = json_object(entry, "A-memory register")
          name = symbol[:name]
          raise LM::Error, "A-memory register: bad name #{name.inspect}" unless name.is_a?(String) && name.match?(A_REGISTER)
          raise LM::Error, "#{name}: memory is #{symbol[:memory].inspect}, not \"A-MEM\"" unless symbol[:memory] == "A-MEM"

          Constant.new(name:, value: a_memory_address(symbol, name, a_memory_words), citation: citation(symbol[:citation], name))
        end
        %i[name value].each do |key|
          dup = registers.map(&key).tally.find { _2 > 1 }
          raise LM::Error, "A-memory registers: #{key} #{dup.first} appears twice" if dup
        end
        registers
      end

      def a_memory_address(symbol, name, a_memory_words)
        value = symbol[:value]
        return value if value.is_a?(Integer) && (0...a_memory_words).cover?(value)

        raise LM::Error, "#{name}: value #{value.inspect} is not an A-memory address in 0...#{a_memory_words}"
      end

      def a_register_macro(name) = "LM_A_MEM_#{name.delete_prefix("A-").tr("-", "_")}"

      def pht_entry_words(layout) = int(json_object(layout[:page_hash_table], "page_hash_table"), :entry_words, within: 1..16)

      # The page hash table entry's virtual page number field, which the
      # store routine decodes to find the page an entry names (design.md
      # 4.3). An entry has a word for each PHTn field prefix, so PHTn is word
      # n - 1 (the page_hash_table rule). The field must number exactly the
      # pages xlate is indexed by, lie in one word, and agree with its byte
      # specifier value and its microcode counterpart.
      def pht_virtual_page(layout, space:, entry_words:)
        found = pht_entries(layout).select { _1[:name].match?(VIRTUAL_PAGE_FIELD) }
        raise LM::Error, "page_hash_fields: #{found.size} virtual page number fields, not 1" unless found.size == 1

        pht_field(found.first, entry_words:, size: space.mapped_bits - space.page_bits)
      end

      # The entry fields the fixture builder's probe reads (docs/fixtures.md
      # section 3): the valid bit and the physical page number.
      def named_pht_field(layout, name, entry_words:, size: nil)
        found = pht_entries(layout).select { _1[:name] == name }
        raise LM::Error, "page_hash_fields: #{found.size} #{name} fields, not 1" unless found.size == 1

        pht_field(found.first, entry_words:, size:)
      end

      # The status fields by C name, and the codes of STATUS_CODES as
      # Constants named in C, each a value its field can hold.
      def pht_status(layout, entry_words:)
        fields = STATUS_FIELDS.transform_values { named_pht_field(layout, _1, entry_words:) }
        codes = STATUS_CODES.map do |c_name, (name, field)|
          found = pht_entries(layout).select { _1[:name] == name }
          raise LM::Error, "page_hash_fields: #{found.size} #{name} codes, not 1" unless found.size == 1

          value = int(found.first, :value, within: 0...(1 << fields.fetch(field).size))
          Constant.new(name: c_name, value:, citation: "#{name} #{citation(found.first[:citation], name)}")
        end
        {fields:, codes:}
      end

      # The map statuses at which the map reload halts (map_loads reload
      # verify halting_map_statuses), as a bit set over the status field's
      # values. None may be a status the resident fill loads (`status`, as
      # pht_status gives it): the funnel tests for a halt first, so such a
      # page would halt instead of filling.
      def map_halts(layout, status:)
        reload = json_object(json_object(layout[:map_loads], "map_loads")[:reload], "map_loads reload")
        verify = json_object(reload[:verify], "map_loads reload verify")
        statuses = verify[:halting_map_statuses]
        unless statuses.is_a?(Array) && !statuses.empty? &&
               statuses.all? { _1.is_a?(Integer) && (0...(1 << status[:fields].fetch("MAP_STATUS").size)).cover?(_1) }
          raise LM::Error, "map_loads reload verify: halting_map_statuses #{statuses.inspect} are not map statuses"
        end
        loaded = loaded_map_statuses(status[:codes]) & statuses
        unless loaded.empty?
          raise LM::Error, "map_loads reload verify: halting_map_statuses #{statuses.inspect} " \
                           "include statuses the resident fill loads #{loaded.inspect}"
        end

        Constant.new(name: text(verify[:dispatch], "map_loads reload verify dispatch"),
                     value: statuses.uniq.sum { 1 << _1 },
                     citation: citation(verify[:citation], "map_loads reload verify"))
      end

      # The map statuses whose pages the resident fill loads: the values of
      # the MAP_STATUS codes among pht_status's `codes`.
      def loaded_map_statuses(codes) = codes.select { STATUS_CODES.fetch(_1.name).last == "MAP_STATUS" }.map(&:value)

      # The allocator's constants as header lines: the fixed areas, the
      # region bits, two system communication words and four constants.
      def allocator_lines(layout, page_size:)
        areas = fixed_areas(layout)
        words = ALLOCATOR_SYS_COM_WORDS.map { system_communication_word(layout, _1, page_size:) }
        constants = ALLOCATOR_CONSTANTS.map { named_constant(layout, _1) }
        [*area_lines(layout, areas, dynamic_origin(layout, areas)), "", *region_lines(layout), "", *sys_com_lines(words), "",
         *constant_lines(constants)]
      end

      # The area_layout entries in list order, which is area number order:
      # origins ascend and the areas do not overlap.
      def fixed_areas(layout)
        entries = json_object(layout[:area_layout], "area_layout")[:entries]
        raise LM::Error, "area_layout: entries is not a non-empty list" unless entries.is_a?(Array) && !entries.empty?

        areas = entries.each_with_index.map { |entry, number|
          json_object(entry, "area_layout entry #{number}")
          Area.new(number:, name: lisp_name(entry[:name], "area_layout entry #{number}"),
                   origin: int(entry, :origin, within: 0..), words: int(entry, :words, within: 1..))
        }
        areas.each_cons(2) do |before, after|
          next if before.origin + before.words <= after.origin

          raise LM::Error, "area_layout: #{after.name} at #{after.origin} does not follow #{before.name}, " \
                           "which ends at #{before.origin + before.words}"
        end
        check_distinct_names(areas.map { c_name(_1.name) }, "area_layout")
        areas
      end

      def dynamic_origin(layout, areas)
        origin = int(layout[:area_layout], :dynamic_origin, within: 0..)
        last = areas.last
        return origin if origin >= last.origin + last.words

        raise LM::Error, "area_layout: dynamic_origin #{origin} is inside #{last.name}, which ends at #{last.origin + last.words}"
      end

      def area_lines(layout, areas, dynamic_origin)
        section = layout[:area_layout]
        derived = section[:derived_from]
        listed = derived.is_a?(Array) && derived.find { _1.is_a?(Hash) && _1[:list] == AREA_LIST_SOURCE }
        raise LM::Error, "area_layout: derived_from does not cite #{AREA_LIST_SOURCE}" unless listed

        [*comment("area_layout (#{text(section[:status], "area_layout status")}, #{AREA_LIST_SOURCE} " \
                  "#{citation(listed[:citation], AREA_LIST_SOURCE)}): the fixed areas in area number order, " \
                  "each from its origin for its words; LM_AREA_ORIGIN_<name> is the origin; " \
                  "the area number is lm/objects_table.h LM_AREA_<name>. The dynamic areas start at LM_DYNAMIC_ORIGIN. " \
                  "Confirm: #{text(section[:confirm], "area_layout confirm")}"),
         *areas.map { define("LM_AREA_ORIGIN_#{c_name(_1.name)}", "#{_1.origin}u") },
         define("LM_FIXED_AREA_COUNT", "#{areas.size}u"),
         *comment("X(area number, origin, words) for each fixed area."),
         "#define LM_FIXED_AREAS(X) \\",
         *areas.each_with_index.map { |a, i| "    X(#{a.number}u, #{a.origin}u, #{a.words}u)#{" \\" unless i == areas.size - 1}" },
         define("LM_DYNAMIC_ORIGIN", "#{dynamic_origin}u")]
      end

      # The region word's fields (`%%REGION-<name>`: a byte field, as
      # LM_REGION_<name>_POS and _SIZE) and values (`%REGION-<name>`:
      # LM_REGION_<name>).
      def region_lines(layout)
        section = json_object(layout[:region_bits], "region_bits")
        entries = section[:entries]
        raise LM::Error, "region_bits: entries is not a list" unless entries.is_a?(Array)

        regions = entries.map { region_entry(_1) }
        check_distinct_names(regions.map(&:first), "region_bits")
        [*comment("region_bits (#{text(section[:list], "region_bits list")} #{citation(section[:citation], "region_bits")}): " \
                  "the fields (LM_REGION_<name>_POS, LM_REGION_<name>_SIZE) and values (LM_REGION_<name>) of a " \
                  "region bits word."),
         *regions.flat_map(&:last)]
      end

      # [C name stem, define lines] of one region_bits entry.
      def region_entry(entry)
        name = lisp_name(json_object(entry, "region_bits entry")[:name], "region_bits entry")
        if entry.key?(:position)
          stem = region_stem(name, REGION_BYTE_PREFIX)
          size = int(entry, :size, within: 1..WORD_BITS)
          position = int(entry, :position, within: 0..(WORD_BITS - size))
          [stem, [define("LM_REGION_#{stem}_POS", "#{position}u"), define("LM_REGION_#{stem}_SIZE", "#{size}u")]]
        else
          stem = region_stem(name, REGION_VALUE_PREFIX)
          [stem, [define("LM_REGION_#{stem}", "#{int(entry, :value, within: 0..)}u")]]
        end
      end

      def region_stem(name, prefix)
        raise LM::Error, "region_bits: #{name} does not start with #{prefix}" unless name.start_with?(prefix)

        c_name(name.delete_prefix(prefix))
      end

      def sys_com_lines(words)
        [*comment("#{words.map(&:name).join(", ")} (#{words.map(&:citation).join(", ")}): the words of the " \
                  "system communication area that the allocator and the boot use."),
         *words.map { define("LM_SYS_COM_#{c_name(_1.name.delete_prefix("%SYS-COM-"))}", "#{_1.value}u") }]
      end

      def constant_lines(constants)
        [*comment("constants (#{constants.map { "#{_1.name} #{_1.citation}" }.join("; ")}): the allocator's table sizes."),
         *constants.map { define("LM_#{c_name(_1.name)}", "#{_1.value}u") }]
      end

      def named_constant(layout, name)
        entry = constant(layout, name)
        Constant.new(name:, value: int(entry, :value, within: 0..), citation: citation(entry[:citation], name))
      end

      # A Lisp symbol name from the tables: upper case letters, digits and
      # hyphens, with the % and # characters the C names rewrite.
      def lisp_name(value, what)
        raise LM::Error, "#{what}: #{value.inspect} is not a symbol name" unless value.is_a?(String) && value.match?(LISP_NAME)

        value
      end

      # The C identifier part of a Lisp name: "-" is "_", "%" is dropped and
      # "#" is "_NUM" (REGION#-LIST is REGION_NUM_LIST).
      def c_name(name) = name.delete("%").gsub("#", "-NUM").tr("-", "_")

      def check_distinct_names(names, what)
        duplicate = names.tally.find { _2 > 1 }
        raise LM::Error, "#{what}: two entries are named #{duplicate.first} in C" if duplicate
      end

      # A named word of the system communication area: its index, inside
      # the area's first page.
      def system_communication_word(layout, name, page_size:)
        entries = json_object(layout[:system_communication], "system_communication")[:entries]
        raise LM::Error, "system_communication: entries is not a list" unless entries.is_a?(Array)

        found = entries.select { _1.is_a?(Hash) && _1[:name] == name }
        raise LM::Error, "system_communication: #{found.size} #{name} words, not 1" unless found.size == 1

        Constant.new(name:, value: int(found.first, :value, within: 0...page_size),
                     citation: citation(found.first[:citation], name))
      end

      def pht_entries(layout)
        entries = json_object(layout[:page_hash_fields], "page_hash_fields")[:entries]
        raise LM::Error, "page_hash_fields: entries is not a list" unless entries.is_a?(Array)

        entries.select { _1.is_a?(Hash) && _1[:name].is_a?(String) }
      end

      # A field lies in one word of the entry and, when `size` is given, has
      # that many bits.
      def pht_field(entry, entry_words:, size: nil)
        name = entry[:name]
        word = name[PHT_FIELD, 1].to_i - 1
        raise LM::Error, "#{name}: word #{word} is past an entry of #{entry_words} words" unless word < entry_words

        bits = int(entry, :size, within: 1..WORD_BITS)
        expect(bits, wanted: size, what: "#{name} size") if size
        position = int(entry, :position, within: 0..(WORD_BITS - bits))
        expect(int(entry, :value, within: 0..), wanted: (position << BYTE_SIZE_BITS) | bits, what: "#{name} value")
        check_microcode_field(entry, name:, position:, size: bits)
        Field.new(name:, word:, position:, size: bits, citation: citation(entry[:citation], name))
      end

      # The page hash of the page_hash_table rule: two byte fields of the
      # address and one constant, the probe stepping one entry, a lookup
      # ending at the first invalid entry. The rule is unverified in any
      # other shape, so another shape is refused. A field size given as
      # Q-POINTER-WIDTH less n is the pointer width less n.
      def pht_hash(layout, space:, entry_words:)
        table = json_object(layout[:page_hash_table], "page_hash_table")
        hash = json_object(table[:hash], "page_hash_table hash")
        stride = int(json_object(table[:probe_stride], "page_hash_table probe_stride"), :value, within: 1..)
        expect(stride, wanted: entry_words, what: "page_hash_table probe_stride")
        fields = list(hash[:byte_fields], "page_hash_table hash byte_fields", size: 2)
        clear = int(list(hash[:constants], "page_hash_table hash constants", size: 1).first, :value, within: 0...(1 << WORD_BITS))
        check_hash_registers(hash[:registers], pht_registers(layout))
        ending = json_object(table[:end], "page_hash_table end")
        unless ending[:value] == SEARCH_END
          raise LM::Error, "page_hash_table end: #{ending[:value].inspect} is not #{SEARCH_END.inspect}"
        end
        PageHash.new(high: byte_field(fields[0], space), low: byte_field(fields[1], space), clear:, stride:,
                     citation: citation(hash[:citation], "page_hash_table hash"),
                     end_citation: citation(ending[:citation], "page_hash_table end"),
                     status: text(table[:status], "page_hash_table status"),
                     confirm: text(table[:confirm], "page_hash_table confirm"))
      end

      def list(value, what, size:)
        raise LM::Error, "#{what}: not a list of #{size}" unless value.is_a?(Array) && value.size == size && value.all?(Hash)

        value
      end

      def check_hash_registers(names, registers)
        known = registers.map { _1.is_a?(Hash) ? _1[:name] : nil }
        # The rule names two: the index mask and the index limit.
        return if names.is_a?(Array) && names.size == 2 && names.uniq.size == 2 && names.all? { known.include?(_1) }

        raise LM::Error, "page_hash_table hash registers #{names.inspect} are not among the table's registers"
      end

      def byte_field(entry, space)
        position = int(entry, :position, within: 0...space.pointer_bits)
        size = case entry[:size]
               in Integer => bits then bits
               in {name: POINTER_WIDTH, minus: Integer => minus} then space.pointer_bits - minus
               else raise LM::Error, "page_hash_table hash: size #{entry[:size].inspect} is not a width"
               end
        return ByteField.new(position:, size:) if size.positive? && position + size <= space.pointer_bits

        raise LM::Error, "page_hash_table hash: field of #{size} bits at #{position} is outside the pointer"
      end

      # A field's microcode counterpart, when the table records one, is the
      # same byte.
      def check_microcode_field(entry, name:, position:, size:)
        return unless entry.key?(:microcode)

        micro = json_object(entry[:microcode], "#{name} microcode")
        expect(int(micro, :position, within: 0..), wanted: position, what: "#{name} microcode position")
        expect(int(micro, :size, within: 0..), wanted: size, what: "#{name} microcode size")
      end

      # The routed windows in ascending address order, each running to the
      # next one's address and the last to the end of the pointer. A window the
      # microcode does not assign must share a routed window's address, so
      # leaving it out drops no address.
      def routed_windows(section, space)
        entries = section[:entries]
        raise LM::Error, "address_windows: entries is not a list" unless entries.is_a?(Array)

        routed, unrouted = entries.map { json_object(_1, "address_windows entry") }.partition { !_1[:microcode].nil? }
        windows = routed.map { window(_1, space) }.sort_by(&:address)
        raise LM::Error, "address_windows: no window has a microcode address" if windows.empty?

        check_distinct(windows)
        unrouted.each { check_unrouted(_1, windows) }
        limits = windows.drop(1).map(&:address) + [1 << space.pointer_bits]
        windows.zip(limits).map { |w, limit| w.with(limit:) }
      end

      def window(entry, space)
        name = window_name(entry)
        address = int(entry, :address, within: (1 << space.mapped_bits)...(1 << space.pointer_bits))
        microcode = json_object(entry[:microcode], "#{name} microcode")
        internal = json_object(entry[:internal], "#{name} internal")
        expect(int(microcode, :value, within: 0..), wanted: address, what: "#{name} microcode address")
        expect(int(internal, :value, within: 0..), wanted: address - (1 << space.mapped_bits), what: "#{name} internal address")
        raise LM::Error, "#{name}: address #{address} is not page aligned" unless (address % space.page_size).zero?

        Window.new(name:, address:, limit: nil,
                   sources: [entry, microcode, internal].map { source(_1, name) })
      end

      def check_unrouted(entry, windows)
        name = window_name(entry)
        raise LM::Error, "#{name}: an internal address without a microcode one" unless entry[:internal].nil?
        return if windows.any? { _1.address == entry[:address] }

        raise LM::Error, "#{name}: a window the microcode does not assign must share a routed window's address"
      end

      def window_name(entry)
        name = entry[:window]
        raise LM::Error, "address_windows: bad window name #{name.inspect}" unless name.is_a?(String) && name.match?(WINDOW_NAME)

        name
      end

      def check_distinct(windows)
        dup = windows.map(&:name).tally.find { _2 > 1 }
        raise LM::Error, "address_windows: window #{dup.first} appears twice" if dup

        shared = windows.each_cons(2).find { _1.address == _2.address }
        raise LM::Error, "address_windows: #{shared[0].name} and #{shared[1].name} share address #{shared[0].address}" if shared
      end

      # "NAME file:line" for a window's cited constant or assignment.
      def source(entry, window)
        name = text(entry[:name], "#{window} name")
        "#{name} #{citation(entry[:citation], window)}"
      end

      def citation(value, owner)
        cite = json_object(value, "#{owner} citation")
        file = cite[:file]
        raise LM::Error, "#{owner}: bad citation file #{file.inspect}" unless file.is_a?(String) && file.match?(CITATION_FILE)

        "#{file}:#{int(cite, :line, within: 1..)}"
      end

      def instruction_fetch(fef)
        fetch = json_object(fef[:instruction_fetch], "instruction_fetch")
        expect(int(fetch, :halfwords_per_word, within: 1..), wanted: 2, what: "instruction_fetch halfwords_per_word")
        even, odd = %i[even_pc odd_pc].map { half(fetch, _1) }
        raise LM::Error, "instruction_fetch: even and odd PCs select the same half" if even == odd

        Fetch.new(even:, odd:, size: HALFWORD_BITS, per_word: 2, citation: citation(fetch[:citation], "instruction_fetch"))
      end

      def half(fetch, key)
        field = json_object(fetch[key], "instruction_fetch #{key}")
        expect(int(field, :size, within: 1..), wanted: HALFWORD_BITS, what: "instruction_fetch #{key} size")
        position = int(field, :position, within: 0..)
        raise LM::Error, "instruction_fetch #{key}: position #{position} is not a half" unless [0, HALFWORD_BITS].include?(position)

        position
      end

      def json_object(value, what)
        raise LM::Error, "#{what}: not an object" unless value.is_a?(Hash)

        value
      end

      def int(entry, key, within:)
        value = entry[key]
        raise LM::Error, "#{key}: #{value.inspect} is not an integer in #{within}" unless value.is_a?(Integer) && within.cover?(value)

        value
      end

      def expect(actual, wanted:, what:)
        raise LM::Error, "#{what} is #{actual}, not #{wanted}" unless actual == wanted
      end

      # Free text for a C comment: printable ASCII that cannot end it.
      def text(value, what)
        raise LM::Error, "#{what}: not printable ASCII text" unless value.is_a?(String) && value.match?(/\A[ -~]*\z/)
        raise LM::Error, "#{what}: contains a comment delimiter" if value.include?("*/") || value.include?("/*")

        value
      end

      def wrap(prose) =
        prose.split.each_with_object([+""]) { |word, lines|
          lines << +"" if !lines.last.empty? && lines.last.size + word.size + 1 > COMMENT_WIDTH
          lines.last << (lines.last.empty? ? word : " #{word}")
        }

      def comment(prose) = ["/*", *wrap(prose).map { " * #{_1}" }, " */"]

      def define(name, value) = "#define #{name} #{value}"

      def render(profile:, space:, windows:, unrouted:, confirm:, aliases:, m_memory:, lowest_direct_initial:, a_registers:,
                 pht_entry_words:, pht_virtual_page:, pht_valid:, pht_frame:, pht_status:, map_halts:,
                 wired_size:, pht_hash:, fetch:, allocator:)
        unaliased = (windows.map(&:name) - aliases.map(&:window)).then { _1.empty? ? "none" : _1.join(", ") }
        lines = [
          "/* SPDX-License-Identifier: MIT */",
          "/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */",
          "/* Generated by tools/gen-address-layout from profiles/#{profile}/layout.json, */",
          "/* profiles/#{profile}/io.json and profiles/#{profile}/fef.json; do not edit. */",
          "/* Run `make generate` after changing them. */",
          "",
          *comment("The virtual address layout the access funnel routes with (design.md sections 4.3 and 4.4): " \
                   "the paged space [0, LM_PAGED_LIMIT) is translated through xlate, the windows from " \
                   "LM_WINDOW_BASE to LM_VADDR_LIMIT and their 24-bit forms (LM_WINDOW_ALIASES) go to their " \
                   "handlers, and the rest of [LM_PAGED_LIMIT, LM_WINDOW_BASE), the gap, stops with a report. " \
                   "Addresses count words."),
          "",
          "#ifndef LM_ADDRESS_LAYOUT_H",
          "#define LM_ADDRESS_LAYOUT_H",
          "",
          *comment("address_space (#{space.status}): pages of LM_PAGE_SIZE words, numbered by the pointer bits " \
                   "from LM_PAGE_BITS below LM_MAPPED_BITS. Confirm: #{space.confirm}"),
          define("LM_PAGE_BITS", space.page_bits),
          define("LM_PAGE_SIZE", "#{space.page_size}u"),
          define("LM_MAPPED_BITS", space.mapped_bits),
          define("LM_POINTER_BITS", space.pointer_bits),
          define("LM_VIRTUAL_PAGES", "#{space.pages}u"),
          define("LM_VADDR_LIMIT", "#{1 << space.pointer_bits}u"),
          "",
          *comment("The paged space ends at the lowest direct address, the lowest window address the microcode " \
                   "assigns below LM_MAPPED_BITS (#{windows.first.sources.last}), the initial value of " \
                   "A-LOWEST-DIRECT-VIRTUAL-ADDRESS (#{lowest_direct_initial}): the microcode pages only below it (E4)."),
          define("LM_PAGED_LIMIT", "#{paged_limit(windows, space)}u"),
          define("LM_WINDOW_BASE", "#{windows.first.address}u"),
          "",
          *comment("address_windows, ascending: X(NAME, lowest address, address past the end). Each window runs " \
                   "to the next one. A window with no microcode counterpart is not routed: " \
                   "#{unrouted.empty? ? "none" : unrouted.join(", ")}. Confirm: #{confirm}"),
          *windows.flat_map { comment("#{_1.name}: #{_1.sources.join("; ")}") },
          "#define LM_WINDOWS(X) \\",
          *windows.each_with_index.map { |w, i|
            "\tX(#{w.name.upcase}, #{w.address}u, #{w.limit}u)#{i == windows.size - 1 ? '' : ' \\'}"
          },
          define("LM_WINDOW_COUNT", windows.size),
          "",
          *comment("io windows alias_bit, ascending: X(NAME, lowest address, address past the end) of each " \
                   "window's 24-bit form, the window's addresses with bit LM_MAPPED_BITS clear, which the " \
                   "hardware map ignores (E4). A window not listed has no routed 24-bit form (its 24-bit addresses are in the gap): #{unaliased}."),
          "#define LM_WINDOW_ALIASES(X)#{aliases.empty? ? '' : ' \\'}",
          *aliases.each_with_index.map { |a, i|
            "\tX(#{a.window.upcase}, #{a.address}u, #{a.limit}u)#{i == aliases.size - 1 ? '' : ' \\'}"
          },
          "",
          *comment("#{m_memory.name} (#{m_memory.citation}): the first LM_M_MEMORY_WORDS words of the " \
                   "a_memory window are the M-memory (design.md 4.3)."),
          define("LM_M_MEMORY_WORDS", "#{m_memory.value}u"),
          "",
          *comment("A-memory registers the pager and the loader use: the A-memory address of each " \
                   "(address_windows lowest_direct, page_hash_table registers, state_registers)."),
          *a_registers.flat_map { ["/* #{_1.name} (#{_1.citation}) */", define(a_register_macro(_1.name), "#{_1.value}u")] },
          "",
          *comment("page_hash_table entry_words: the words of one page hash table entry."),
          define("LM_PHT_ENTRY_WORDS", "#{pht_entry_words}u"),
          "",
          *comment("#{pht_virtual_page.name} (#{pht_virtual_page.citation}): the virtual page a page hash " \
                   "table entry names is the LM_PHT_VIRTUAL_PAGE_SIZE-bit field at bit LM_PHT_VIRTUAL_PAGE_POS " \
                   "of its word LM_PHT_VIRTUAL_PAGE_WORD, numbered as xlate numbers pages."),
          define("LM_PHT_VIRTUAL_PAGE_WORD", "#{pht_virtual_page.word}u"),
          define("LM_PHT_VIRTUAL_PAGE_POS", pht_virtual_page.position),
          define("LM_PHT_VIRTUAL_PAGE_SIZE", pht_virtual_page.size),
          "",
          *comment("#{pht_valid.name} (#{pht_valid.citation}): an entry is in use when bit LM_PHT_VALID_POS " \
                   "of its word LM_PHT_VALID_WORD is set."),
          define("LM_PHT_VALID_WORD", "#{pht_valid.word}u"),
          define("LM_PHT_VALID_POS", pht_valid.position),
          "",
          *comment("#{pht_frame.name} (#{pht_frame.citation}): the frame an entry names is the " \
                   "LM_PHT_FRAME_SIZE-bit field at bit LM_PHT_FRAME_POS of its word LM_PHT_FRAME_WORD."),
          define("LM_PHT_FRAME_WORD", "#{pht_frame.word}u"),
          define("LM_PHT_FRAME_POS", pht_frame.position),
          define("LM_PHT_FRAME_SIZE", pht_frame.size),
          "",
          *comment("The swap status, map status and map meta bits of an entry, which decide whether a miss on " \
                   "a resident page fills its translation from the table (design.md 8.2): each the " \
                   "LM_PHT_<field>_SIZE-bit field at bit LM_PHT_<field>_POS of word LM_PHT_<field>_WORD. " \
                   "#{pht_status[:fields].values.map { "#{_1.name} (#{_1.citation})" }.join(", ")}."),
          *pht_status[:fields].flat_map { |c_name, f|
            [define("LM_PHT_#{c_name}_WORD", "#{f.word}u"), define("LM_PHT_#{c_name}_POS", f.position),
             define("LM_PHT_#{c_name}_SIZE", f.size)]
          },
          *comment("The status codes the fill reads (page_hash_fields)."),
          *pht_status[:codes].flat_map { ["/* #{_1.citation} */", define(_1.name, "#{_1.value}u")] },
          "",
          *comment("map_loads reload verify (#{map_halts.name}, #{map_halts.citation}): the map statuses at " \
                   "which the map reload halts (ILLOP), as a set: status s halts when bit s of " \
                   "LM_PHT_MAP_HALTING is set."),
          define("LM_PHT_MAP_HALTING", format("0x%02xu", map_halts.value)),
          "",
          *comment("#{wired_size.name} (#{wired_size.citation}): the word of the system communication area " \
                   "that holds the wired size, in words."),
          define("LM_SYS_COM_WIRED_SIZE", "#{wired_size.value}u"),
          "",
          *comment("page_hash_table hash (#{pht_hash.status}, #{pht_hash.citation}): the hash of a virtual " \
                   "address is its LM_PHT_HASH_HIGH_SIZE-bit field at LM_PHT_HASH_HIGH_POS XOR its " \
                   "LM_PHT_HASH_LOW_SIZE-bit field at LM_PHT_HASH_LOW_POS with the bits of LM_PHT_HASH_CLEAR " \
                   "cleared, ANDed with the index mask register and less the index limit register when not " \
                   "below it: the word index of the first entry a lookup reads. A probe moves by " \
                   "LM_PHT_PROBE_STRIDE words and wraps at the limit. A lookup ends at the entry naming the page or " \
                   "at the first entry whose valid bit is clear, where the page is absent (#{pht_hash.end_citation}); " \
                   "it has no pass limit. Confirm: #{pht_hash.confirm}"),
          define("LM_PHT_HASH_HIGH_POS", pht_hash.high.position),
          define("LM_PHT_HASH_HIGH_SIZE", pht_hash.high.size),
          define("LM_PHT_HASH_LOW_POS", pht_hash.low.position),
          define("LM_PHT_HASH_LOW_SIZE", pht_hash.low.size),
          define("LM_PHT_HASH_CLEAR", "#{pht_hash.clear}u"),
          define("LM_PHT_PROBE_STRIDE", "#{pht_hash.stride}u"),
          "",
          *comment("fef instruction_fetch (#{fetch.citation}): the halfword at PC is in word PC / " \
                   "LM_FEF_HALFWORDS_PER_WORD of the FEF, at LM_FEF_EVEN_PC_POS when PC is even and " \
                   "LM_FEF_ODD_PC_POS when it is odd, LM_FEF_HALFWORD_SIZE bits wide."),
          define("LM_FEF_HALFWORDS_PER_WORD", "#{fetch.per_word}u"),
          define("LM_FEF_HALFWORD_SIZE", fetch.size),
          define("LM_FEF_EVEN_PC_POS", fetch.even),
          define("LM_FEF_ODD_PC_POS", fetch.odd),
          "",
          *allocator,
          "",
          "#endif"
        ]
        "#{lines.join("\n")}\n"
      end
    end
  end
end
