# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../datalog"
require_relative "../error"

module LM
  module Gen
    # Turns a profile's layout table (the LM::Layout model of
    # profiles/*/layout.dl), the window aliases of its io table
    # (profiles/*/io.json `windows`) and the instruction-fetch rule of its
    # fef table (profiles/*/fef.json), both parsed with symbolized keys,
    # into the C header include/lm/address_layout.h that the access funnel
    # (src/core/mem.c) routes with.
    #
    # The virtual address space it describes (design.md sections 4.3, 4.4):
    #
    #   [0, paged limit)            paged space, translated through xlate
    #   [paged limit, window base)  the gap, but for the windows' 24-bit forms
    #   [window base, 2^pointer)    the direct windows, one after another
    #
    # The paged limit is the lowest window address the microcode assigns
    # below mapped_bits (`internal`), the lowest direct address, and the
    # initial value of A-LOWEST-DIRECT-VIRTUAL-ADDRESS; the window base is
    # the lowest window address. A window with no microcode counterpart
    # (the Multibus window) is not routed. A window's 24-bit form is routed
    # to it when the io table gives it an alias bit.
    #
    # Loading the model has checked the layout table (the profile's
    # rules/layout.dl): the page geometry and PAGE-SIZE, the windows and the
    # lowest direct address, the page hash table's fields, hash and lookup
    # end, the halting map statuses, the fixed areas, the region bits, the
    # system communication words and the A-memory registers. What is
    # checked here, before anything is written, is what this generator
    # picks by name and emits: each entry it looks up exists (the M-memory
    # size, which fits in the a_memory window; the valid bit, one bit
    # wide; the frame and status fields; the status codes, each a value
    # its field holds and no map status the map reload halts at; the
    # system communication words and constants the allocator uses), every
    # C name is distinct and every comment text
    # printable, each io alias is exactly a routed window with bit
    # mapped_bits clear, and the fef halfword rule selects the two 16-bit
    # halves of a word. The header also gives the A-memory addresses of the
    # registers the pager and the loader use (LM_A_MEM_<name>):
    # A-LOWEST-DIRECT-VIRTUAL-ADDRESS, the page hash table registers and
    # the state registers.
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
      HALFWORD_BITS = 16
      VIRTUAL_PAGE_FIELD = "%%PHT1-VIRTUAL-PAGE-NUMBER"
      # An entry has a word for each PHTn field prefix: PHTn is word n - 1.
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
      A_REGISTER = /\AA-[A-Z0-9]+(?:-[A-Z0-9]+)*\z/
      PROFILE_NAME = /\A[A-Za-z0-9_-][A-Za-z0-9._-]*\z/
      # A citation a C comment can hold: a release path and a line.
      CITATION = %r{\A[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*:[1-9][0-9]*\z}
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

        check_table(fef, "fef")
        check_table(io, "io")
        space = address_space(layout)
        section = layout.address_windows
        routed = routed_windows(layout, space)
        status = pht_status(layout)
        render(profile:, space:, windows: routed, unrouted: section.entries.reject(&:microcode).map { _1.window.to_s },
               confirm: mark(layout, "confirm", section.id), aliases: aliases(io, windows: routed, space:),
               m_memory: m_memory(layout, routed), lowest_direct_initial: cite(layout, section.lowest_direct.initial_form.id),
               a_registers: a_registers(layout, [section.lowest_direct.symbol, *layout.page_hash_table.registers,
                                                 *layout.state_registers]),
               pht_entry_words: layout.page_hash_table.entry_words, pht_virtual_page: pht_field(layout, VIRTUAL_PAGE_FIELD),
               pht_valid: pht_field(layout, VALID_FIELD, size: 1), pht_frame: pht_field(layout, FRAME_FIELD),
               pht_status: status, map_halts: map_halts(layout, status:),
               wired_size: system_communication_word(layout, WIRED_SIZE_WORD), pht_hash: pht_hash(layout, space:),
               fetch: instruction_fetch(fef), allocator: allocator_lines(layout))
      end

      private

      def check_table(table, name)
        raise LM::Error, "#{name}: not a table" unless table.is_a?(Hash)
        raise LM::Error, "#{name}: table is #{table[:table].inspect}, not #{name.inspect}" unless table[:table] == name
      end

      def address_space(layout)
        space = layout.address_space
        Space.new(**space.to_h.except(:id), status: mark(layout, "status", space.id),
                                            confirm: mark(layout, "confirm", space.id))
      end

      def constant(layout, name)
        layout.constants.entries.find { _1.name == name } or raise LM::Error, "constants: no #{name}"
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
        unless (1...(window.limit - window.address)).cover?(entry.value)
          raise LM::Error, "#{entry.name} is #{entry.value}, not inside the a_memory window"
        end

        Constant.new(name: entry.name, value: entry.value, citation: cite(layout, entry.id))
      end

      # The paged space ends at the lowest window address below mapped_bits.
      def paged_limit(windows, space) = windows.first.address - (1 << space.mapped_bits)

      # A-memory registers by their microcode symbols, named in C as
      # LM_A_MEM_ and their name less the A- prefix.
      def a_registers(layout, symbols)
        registers = symbols.map do |symbol|
          name = symbol.name
          raise LM::Error, "A-memory register: bad name #{name.inspect}" unless name.match?(A_REGISTER)

          Constant.new(name:, value: symbol.value, citation: cite(layout, symbol.id))
        end
        check_distinct_names(registers.map { a_register_macro(_1.name) }, "A-memory registers")
        registers
      end

      def a_register_macro(name) = "LM_A_MEM_#{name.delete_prefix("A-").tr("-", "_")}"

      def page_value(layout, name)
        layout.page_hash_fields.entries.find { _1.name == name } or raise LM::Error, "page_hash_fields: no #{name}"
      end

      # A page hash table entry field by name: its word, its byte and, when
      # `size` is given, that many bits. The virtual page number field
      # (design.md 4.3) is the one the store routine decodes; the valid bit
      # and the frame are the ones the fixture builder's probe reads
      # (docs/fixtures.md section 3).
      def pht_field(layout, name, size: nil)
        entry = page_value(layout, name)
        byte = entry.byte or raise LM::Error, "page_hash_fields: #{name} is not a byte field"
        expect(byte.size, wanted: size, what: "#{name} size") if size
        Field.new(name:, word: name[PHT_FIELD, 1].to_i - 1, position: byte.position, size: byte.size,
                  citation: cite(layout, entry.id))
      end

      # The status fields by C name, and the codes of STATUS_CODES as
      # Constants named in C, each a value its field can hold.
      def pht_status(layout)
        fields = STATUS_FIELDS.transform_values { pht_field(layout, _1) }
        codes = STATUS_CODES.map do |c_name, (name, field)|
          entry = page_value(layout, name)
          unless (0...(1 << fields.fetch(field).size)).cover?(entry.value)
            raise LM::Error, "#{name} is #{entry.value}, not a value of #{STATUS_FIELDS.fetch(field)}"
          end

          Constant.new(name: c_name, value: entry.value, citation: "#{name} #{cite(layout, entry.id)}")
        end
        {fields:, codes:}
      end

      # The map statuses at which the map reload halts (map_loads reload
      # verify halting_map_statuses), as a bit set over the status field's
      # values. None may be a status the resident fill loads (`status`, as
      # pht_status gives it): the funnel tests for a halt first, so such a
      # page would halt instead of filling.
      def map_halts(layout, status:)
        reload = layout.map_reload
        statuses = reload.halting_map_statuses
        loaded = loaded_map_statuses(status[:codes]) & statuses
        unless loaded.empty?
          raise LM::Error, "map_loads reload verify: halting_map_statuses #{statuses.inspect} " \
                           "include statuses the resident fill loads #{loaded.inspect}"
        end

        Constant.new(name: text(reload.verify.name, "map_loads reload verify dispatch"),
                     value: statuses.uniq.sum { 1 << _1 }, citation: cite(layout, reload.verify.id))
      end

      # The map statuses whose pages the resident fill loads: the values of
      # the MAP_STATUS codes among pht_status's `codes`.
      def loaded_map_statuses(codes) = codes.select { STATUS_CODES.fetch(_1.name).last == "MAP_STATUS" }.map(&:value)

      # The allocator's constants as header lines: the fixed areas, the
      # region bits, the system communication words and constants it uses.
      def allocator_lines(layout)
        words = ALLOCATOR_SYS_COM_WORDS.map { system_communication_word(layout, _1) }
        constants = ALLOCATOR_CONSTANTS.map { named_constant(layout, _1) }
        [*area_lines(layout), "", *region_lines(layout), "", *sys_com_lines(words), "", *constant_lines(constants)]
      end

      # The fixed areas in area number order, each from its origin.
      def area_lines(layout)
        section = layout.area_layout
        areas = section.places
        areas.each { lisp_name(_1.name, "area_layout") }
        check_distinct_names(areas.map { c_name(_1.name) }, "area_layout")
        [*comment("area_layout (#{mark(layout, "status", section.id)}, #{AREA_LIST_SOURCE} " \
                  "#{area_list_citation(layout, section.id)}): the fixed areas in area number order, " \
                  "each from its origin for its words; LM_AREA_ORIGIN_<name> is the origin; " \
                  "the area number is lm/objects_table.h LM_AREA_<name>. The dynamic areas start at LM_DYNAMIC_ORIGIN. " \
                  "Confirm: #{mark(layout, "confirm", section.id)}"),
         *areas.map { define("LM_AREA_ORIGIN_#{c_name(_1.name)}", "#{_1.origin}u") },
         define("LM_FIXED_AREA_COUNT", "#{areas.size}u"),
         *comment("X(area number, origin, words) for each fixed area."),
         "#define LM_FIXED_AREAS(X) \\",
         *areas.each_with_index.map { |a, i| "    X(#{a.number}u, #{a.origin}u, #{a.words}u)#{" \\" unless i == areas.size - 1}" },
         define("LM_DYNAMIC_ORIGIN", "#{section.dynamic_origin}u")]
      end

      # The citation of the AREA-LIST source the area layout derives from.
      def area_list_citation(layout, id)
        sources = layout.metadata.fetch("derived_from").select { _1[:fact] == id }.map { _1[:source] }
        listed = layout.metadata.fetch("source").find do
          sources.include?(_1[:id]) && _1[:kind] == :list && _1[:name] == AREA_LIST_SOURCE
        end
        raise LM::Error, "area_layout: derived_from does not cite #{AREA_LIST_SOURCE}" unless listed

        cite(layout, listed[:id])
      end

      # The region word's fields (`%%REGION-<name>`: a byte field, as
      # LM_REGION_<name>_POS and _SIZE) and values (`%REGION-<name>`:
      # LM_REGION_<name>).
      def region_lines(layout)
        section = layout.region_bits
        regions = section.entries.map { region_entry(_1) }
        check_distinct_names(regions.map(&:first), "region_bits")
        [*comment("region_bits (#{text(section.source.name, "region_bits list")} #{cite(layout, section.source.id)}): " \
                  "the fields (LM_REGION_<name>_POS, LM_REGION_<name>_SIZE) and values (LM_REGION_<name>) of a " \
                  "region bits word."),
         *regions.flat_map(&:last)]
      end

      # [C name stem, define lines] of one region_bits entry.
      def region_entry(entry)
        name = lisp_name(entry.name, "region_bits entry")
        if entry.byte
          stem = c_name(name.delete_prefix(REGION_BYTE_PREFIX))
          [stem, [define("LM_REGION_#{stem}_POS", "#{entry.byte.position}u"),
                  define("LM_REGION_#{stem}_SIZE", "#{entry.byte.size}u")]]
        else
          stem = c_name(name.delete_prefix(REGION_VALUE_PREFIX))
          [stem, [define("LM_REGION_#{stem}", "#{entry.value}u")]]
        end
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
        Constant.new(name:, value: entry.value, citation: cite(layout, entry.id))
      end

      # A Lisp symbol name from the tables: upper case letters, digits and
      # hyphens, with the % and # characters the C names rewrite.
      def lisp_name(value, what)
        raise LM::Error, "#{what}: #{value.inspect} is not a symbol name" unless value.match?(LISP_NAME)

        value
      end

      # The C identifier part of a Lisp name: "-" is "_", "%" is dropped and
      # "#" is "_NUM" (REGION#-LIST is REGION_NUM_LIST).
      def c_name(name) = name.delete("%").gsub("#", "-NUM").tr("-", "_")

      def check_distinct_names(names, what)
        duplicate = names.tally.find { _2 > 1 }
        raise LM::Error, "#{what}: two entries are named #{duplicate.first} in C" if duplicate
      end

      # A named word of the system communication area: its index.
      def system_communication_word(layout, name)
        word = layout.system_communication.entries.find { _1.name == name } or
          raise LM::Error, "system_communication: no #{name}"
        Constant.new(name:, value: word.value, citation: cite(layout, word.id))
      end

      # The page hash of the page_hash_table rule: byte fields high and low
      # of the address and one constant; a field size given as
      # Q-POINTER-WIDTH less n is the pointer width less n.
      def pht_hash(layout, space:)
        table = layout.page_hash_table
        high, low = table.page_hash.byte_fields.map do |field|
          ByteField.new(position: field.position, size: field.size || (space.pointer_bits - field.size_less.minus))
        end
        PageHash.new(high:, low:, clear: table.page_hash.constants.first.value, stride: table.probe_stride.value,
                     citation: cite(layout, table.page_hash.source.id), end_citation: cite(layout, table.end.id),
                     status: mark(layout, "status", table.id), confirm: mark(layout, "confirm", table.id))
      end

      # The routed windows in ascending address order, each running to the
      # next one's address and the last to the end of the pointer, with the
      # "NAME file:line" of its constant, microcode and internal addresses.
      def routed_windows(layout, space)
        windows = layout.address_windows.entries.select(&:microcode).sort_by(&:address)
        limits = windows.drop(1).map(&:address) + [1 << space.pointer_bits]
        routed = windows.zip(limits).map do |w, limit|
          Window.new(name: w.window.to_s, address: w.address, limit:,
                     sources: [w, w.microcode, w.internal].map { "#{text(_1.name, "#{w.window} name")} #{cite(layout, _1.id)}" })
        end
        check_distinct_names(routed.map { _1.name.upcase }, "address_windows")
        routed
      end

      # "file:line" of fact id's one citation, as a C comment can hold it.
      def cite(layout, id)
        citation = layout.citation(id)
        raise LM::Error, "#{id}: bad citation #{citation.inspect}" unless citation.match?(CITATION)

        citation
      end

      # The one value of the mark relation (status, confirm) fact id has:
      # its last column, a status's name or a confirm's text.
      def mark(layout, relation, id)
        rows = layout.metadata.fetch(relation).select { _1[:fact] == id }
        raise LM::Error, "#{id} has #{rows.size} #{relation} marks, not 1" unless rows.size == 1

        text(rows.first.fetch(LM::Datalog::MARKS.fetch(relation).keys.last).to_s, "#{id} #{relation}")
      end

      def json_citation(value, owner)
        record = json_object(value, "#{owner} citation")
        citation = "#{record[:file]}:#{record[:line]}"
        raise LM::Error, "#{owner}: bad citation #{citation.inspect}" unless citation.match?(CITATION)

        citation
      end

      def instruction_fetch(fef)
        fetch = json_object(fef[:instruction_fetch], "instruction_fetch")
        expect(int(fetch, :halfwords_per_word, within: 1..), wanted: 2, what: "instruction_fetch halfwords_per_word")
        even, odd = %i[even_pc odd_pc].map { half(fetch, _1) }
        raise LM::Error, "instruction_fetch: even and odd PCs select the same half" if even == odd

        Fetch.new(even:, odd:, size: HALFWORD_BITS, per_word: 2, citation: json_citation(fetch[:citation], "instruction_fetch"))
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
          "/* Generated by tools/gen-address-layout from profiles/#{profile}/layout.dl, */",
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
