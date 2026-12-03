# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/address_layout"

# Invented miniature layout, io and fef tables: the section names are the
# real ones, the geometry and the windows are made up. Pages of 16 words, 12
# mapped bits of a 13-bit pointer, windows at 7680 (internal 3584), 7936
# and 8064, the last two with 24-bit-style aliases at 3840 and 3968, an
# unrouted window sharing the last address, an M-memory of 4 words, an
# A-memory of 64 words holding the lowest direct address (initially 3584)
# at 10, two page hash table registers at 20 and 21 and two state
# registers at 30 and 31, and page hash
# table entries of 2 words, whose first word holds the virtual page number
# at bit 4.
module MiniAddressLayout
  module_function

  def citation(line) = {file: "cold/mini.lisp", line:, sha256: "0" * 64}

  def assignment(name, value) = {name:, value:, citation: citation(9)}

  def window(name, address, microcode: true) = {
    window: name, name: "#{name.upcase.tr('_', '-')}-ADDRESS", address:, literal: address, position: 0, size: 13,
    citation: citation(2),
    microcode: microcode ? assignment("LOWEST-#{name.upcase}", address) : nil,
    internal: microcode ? assignment("INTERNAL-LOWEST-#{name.upcase}", address - 4096) : nil
  }

  def a_register(name, value) =
    {name:, memory: "A-MEM", value:, citation: {file: "ubin/mini.sym", line: value, sha256: "0" * 64}}

  def half(name, position) = {name:, position:, size: 16}

  def vpage(name = "%%PHT1-VIRTUAL-PAGE-NUMBER", position: 4, size: 8) =
    {name:, value: (position << 6) | size, position:, size:, citation: citation(7),
     microcode: {name: name.delete("%"), position:, size:, citation: citation(8)}}

  # The status fields and codes the resident-page fill reads.
  PHT_STATUS = [{name: "%%PHT1-SWAP-STATUS-CODE", value: 2, position: 0, size: 2, citation: citation(17)},
                {name: "%%PHT2-MAP-STATUS-CODE", value: (12 << 6) | 3, position: 12, size: 3, citation: citation(18)},
                {name: "%%PHT2-META-BITS", value: (10 << 6) | 2, position: 10, size: 2, citation: citation(19)},
                *{"%PHT-SWAP-STATUS-NORMAL" => 1, "%PHT-SWAP-STATUS-WIRED" => 3, "%PHT-MAP-STATUS-READ-ONLY" => 2,
                  "%PHT-MAP-STATUS-READ-WRITE-FIRST" => 3, "%PHT-MAP-STATUS-READ-WRITE" => 4,
                  "%PHT-MAP-STATUS-PDL-BUFFER" => 5}.map { |name, value| {name:, value:, citation: citation(20)} }].freeze

  # The valid bit and the frame field the fixture builder's probe reads.
  PHT_OTHER = [{name: "%%PHT1-VALID-BIT", value: (3 << 6) | 1, position: 3, size: 1, citation: citation(15)},
               {name: "%%PHT2-PHYSICAL-PAGE-NUMBER", value: 10, position: 0, size: 10, citation: citation(16)},
               *PHT_STATUS].freeze

  LAYOUT = {
    table: "layout",
    archive: {name: "mini.tar.gz", sha256: "0" * 64},
    constants: {form: "DEFCONST", entries: [{name: "PAGE-SIZE", value: 16, citation: citation(1)},
                                           {name: "SIZE-OF-HARDWARE-A-MEMORY", value: 64, citation: citation(4)},
                                           {name: "SIZE-OF-HARDWARE-M-MEMORY", value: 4, citation: citation(3)},
                                           {name: "SIZE-OF-AREA-ARRAYS", value: 15, citation: citation(30)},
                                           {name: "%ADDRESS-SPACE-QUANTUM-SIZE", value: 64, citation: citation(31)},
                                           {name: "%ADDRESS-SPACE-MAP-BYTE-SIZE", value: 8, citation: citation(32)},
                                           {name: "SIZE-OF-HARDWARE-PDL-BUFFER", value: 32, citation: citation(33)}]},
    address_space: {status: "derived", page_size: 16, page_bits: 4, pointer_bits: 13, mapped_bits: 12, pages: 256,
                    rule: "pages", derived_from: [], confirm: "E4: compare"},
    address_windows: {form: "DEFCONST", confirm: "E4: reference each window",
                      entries: [window("io", 7936), window("a_memory", 7680), window("bus", 8064),
                                window("other_bus", 8064, microcode: false)],
                      lowest_direct: a_register("A-LOWEST-DIRECT", 10).merge(initial: 3584, initial_form: "INTERNAL-LOWEST-A-MEMORY",
                                                                              initial_citation: citation(6))},
    page_hash_table: {status: "derived", entry_words: 2, probe_stride: {value: 2, citation: citation(10)},
                      end: {value: "first-invalid", citation: citation(14)},
                      hash: {block: "HASH", citation: citation(11),
                             byte_fields: [{position: 6, size: 6, citation: citation(12)},
                                           {position: 2, size: {name: "Q-POINTER-WIDTH", minus: 2}, citation: citation(13)}],
                             constants: [{value: 3, citation: citation(14)}], registers: %w[A-PHT-MASK A-PHT-LIMIT]},
                      confirm: "E15: compare the hash",
                      registers: [a_register("A-PHT-MASK", 20), a_register("A-PHT-LIMIT", 21)]},
    state_registers: {entries: [a_register("A-QLPDLO", 30), a_register("A-V-NIL", 31)]},
    page_hash_fields: {list: "PAGE-VALUES", entries: [{name: "%%PHT1-AGE", position: 0, size: 2}, vpage, *PHT_OTHER]},
    system_communication: {list: "SYSTEM-COMMUNICATION-AREA-QS",
                           entries: [{name: "%SYS-COM-WIRED-SIZE", code: 5, value: 5, citation: citation(21)},
                                     {name: "%SYS-COM-TEMPORARY", code: 11, value: 11, citation: citation(34)},
                                     {name: "%SYS-COM-FREE-REGION#-LIST", code: 13, value: 13, citation: citation(35)},
                                     {name: "%SYS-COM-PAGE-TABLE-SIZE", code: 3, value: 3, citation: citation(36)},
                                     {name: "%SYS-COM-MEMORY-SIZE", code: 14, value: 14, citation: citation(37)}]},
    area_layout: {status: "derived", dynamic_origin: 96, rule: "areas", confirm: "E6: compare",
                  derived_from: [{list: "AREA-LIST", citation: citation(36)}],
                  entries: [{name: "REGION-ORIGIN", origin: 0, words: 16}, {name: "EXTRA-PDL-AREA", origin: 32, words: 64}]},
    region_bits: {list: "REGION-BITS-VALUES", citation: citation(37),
                  entries: [{name: "%%REGION-SPACE-TYPE", value: 580, position: 9, size: 4},
                            {name: "%REGION-SPACE-COPY", value: 12}]},
    map_loads: {reload: {verify: {dispatch: "D-SWAPAR", citation: citation(22), halting_map_statuses: [0, 1, 7]}}}
  }.freeze

  # The io table's aliases: io and bus with bit 12 clear.
  IO = {
    table: "io",
    archive: {name: "mini.tar.gz", sha256: "0" * 64},
    windows: {status: "derived", io: {first: 3840, limit: 3968, alias_bit: 12},
              bus: {first: 3968, limit: 4096, alias_bit: 12, byte_address: "2 * (address - first)"},
              rule: "aliases", derived_from: [], lisp: []}
  }.freeze

  FEF = {
    table: "fef",
    archive: {name: "mini.tar.gz", sha256: "0" * 64},
    instruction_fetch: {function: "FEF-INSTRUCTION", halfwords_per_word: 2, even_pc: half("%%Q-LOW-HALF", 0),
                        odd_pc: half("%%Q-HIGH-HALF", 16), rule: "halves", citation: citation(5)}
  }.freeze
end

# Runs the address-layout header generator on MiniAddressLayout and on
# broken copies.
class TestGenAddressLayout < Minitest::Test
  include MiniAddressLayout

  G = LM::Gen::AddressLayout

  def generate(layout = LAYOUT, fef = FEF, io = IO) = G.call(layout:, fef:, io:, profile: "mini")

  def with(table, key, **changes) = table.merge(key => table.fetch(key).merge(changes))

  def with_windows(entries) = with(LAYOUT, :address_windows, entries:)

  def assert_rejected(message, layout = LAYOUT, fef = FEF, io = IO)
    error = assert_raises(LM::Error) { generate(layout, fef, io) }
    assert_match message, error.message
  end

  def test_geometry_and_limits_are_defined
    header = generate
    ["#define LM_PAGE_BITS 4", "#define LM_PAGE_SIZE 16u", "#define LM_MAPPED_BITS 12",
     "#define LM_POINTER_BITS 13", "#define LM_VIRTUAL_PAGES 256u", "#define LM_VADDR_LIMIT 8192u",
     "#define LM_PAGED_LIMIT 3584u", "#define LM_WINDOW_BASE 7680u"].each { assert_includes header, _1 }
  end

  def test_windows_are_sorted_and_each_runs_to_the_next
    header = generate
    assert_includes header, "#define LM_WINDOWS(X) \\\n\tX(A_MEMORY, 7680u, 7936u) \\\n\tX(IO, 7936u, 8064u) \\\n" \
                            "\tX(BUS, 8064u, 8192u)\n#define LM_WINDOW_COUNT 3\n"
  end

  def test_window_without_microcode_is_listed_not_routed
    header = generate
    refute_includes header, "X(OTHER_BUS"
    assert_match(/not routed: other_bus\./, header)
  end

  def test_fixed_areas_are_numbered_by_list_position
    header = generate
    assert_match(/^#define LM_AREA_ORIGIN_EXTRA_PDL_AREA 32u$/, header)
    refute_match(/_NUMBER /, header)
    assert_match(/^#define LM_FIXED_AREA_COUNT 2u$/, header)
    assert_includes header, "#define LM_FIXED_AREAS(X) \\\n    X(0u, 0u, 16u) \\\n    X(1u, 32u, 64u)\n"
    assert_match(/^#define LM_DYNAMIC_ORIGIN 96u$/, header)
  end

  def test_region_bits_system_words_and_constants_are_defined
    header = generate
    assert_match(/^#define LM_REGION_SPACE_TYPE_POS 9u$/, header)
    assert_match(/^#define LM_REGION_SPACE_TYPE_SIZE 4u$/, header)
    assert_match(/^#define LM_REGION_SPACE_COPY 12u$/, header)
    assert_match(/^#define LM_SYS_COM_TEMPORARY 11u$/, header)
    assert_match(/^#define LM_SYS_COM_FREE_REGION_NUM_LIST 13u$/, header)
    assert_match(/^#define LM_SIZE_OF_AREA_ARRAYS 15u$/, header)
    assert_match(/^#define LM_ADDRESS_SPACE_QUANTUM_SIZE 64u$/, header)
    assert_match(/^#define LM_ADDRESS_SPACE_MAP_BYTE_SIZE 8u$/, header)
    assert_match(/^#define LM_SIZE_OF_HARDWARE_PDL_BUFFER 32u$/, header)
  end

  def with_areas(*entries, **changes) = with(LAYOUT, :area_layout, entries:, **changes)

  def test_malformed_area_lists_are_rejected
    assert_rejected(/not a non-empty list/, with_areas)
    assert_rejected(/does not follow REGION-ORIGIN/,
                    with_areas({name: "REGION-ORIGIN", origin: 0, words: 16}, {name: "REGION-LENGTH", origin: 8, words: 4}))
    assert_rejected(/not a symbol name/, with_areas({name: "bad name", origin: 0, words: 16}))
    assert_rejected(/two entries are named/,
                    with_areas({name: "A-B", origin: 0, words: 1}, {name: "%A-B", origin: 1, words: 1}))
    assert_rejected(/dynamic_origin 40 is inside/, with_areas({name: "A", origin: 0, words: 64}, dynamic_origin: 40))
  end

  def test_malformed_region_bits_are_rejected
    bits = ->(*entries) { with(LAYOUT, :region_bits, entries:) }
    assert_rejected(/does not start with %%REGION-/, bits.call({name: "%%OTHER-X", value: 1, position: 0, size: 1}))
    assert_rejected(/does not start with %REGION-/, bits.call({name: "%OTHER-X", value: 1}))
    assert_rejected(/position/, bits.call({name: "%%REGION-X", value: 1, position: 31, size: 2}))
  end

  def test_missing_allocator_words_and_constants_are_rejected
    assert_rejected(/no SIZE-OF-AREA-ARRAYS/, with(LAYOUT, :constants, entries: LAYOUT[:constants][:entries].first(3)))
    assert_rejected(/0 %SYS-COM-TEMPORARY words/,
                    with(LAYOUT, :system_communication, entries: LAYOUT[:system_communication][:entries].first(1)))
  end

  def test_fef_halves_are_defined
    header = generate
    ["#define LM_FEF_HALFWORDS_PER_WORD 2u", "#define LM_FEF_HALFWORD_SIZE 16", "#define LM_FEF_EVEN_PC_POS 0",
     "#define LM_FEF_ODD_PC_POS 16"].each { assert_includes header, _1 }
  end

  def test_header_is_ascii_with_a_guard
    header = generate
    assert header.ascii_only?
    assert header.start_with?("/* SPDX-License-Identifier: MIT */\n")
    assert header.end_with?("#endif\n")
  end

  def test_wrong_tables_are_rejected
    assert_rejected(/layout: table is "fef"/, FEF)
    assert_rejected(/fef: table is "layout"/, LAYOUT, LAYOUT)
    assert_rejected(/io: table is "layout"/, LAYOUT, FEF, LAYOUT)
    assert_raises(LM::Error) { G.call(layout: LAYOUT, fef: FEF, io: IO, profile: "../x") }
  end

  def test_inconsistent_geometry_is_rejected
    assert_rejected(/page_size is 32, not 16/, with(LAYOUT, :address_space, page_size: 32))
    assert_rejected(/pages is 128, not 256/, with(LAYOUT, :address_space, pages: 128))
    assert_rejected(/mapped_bits/, with(LAYOUT, :address_space, mapped_bits: 13))
    assert_rejected(/pointer_bits/, with(LAYOUT, :address_space, pointer_bits: 32))
    assert_rejected(/page_bits/, with(LAYOUT, :address_space, page_bits: "4"))
    assert_rejected(/PAGE-SIZE is 256, not 16/,
                    with(LAYOUT, :constants, entries: [{name: "PAGE-SIZE", value: 256, citation: citation(1)}]))
    assert_rejected(/no PAGE-SIZE/, with(LAYOUT, :constants, entries: []))
  end

  def test_disagreeing_window_addresses_are_rejected
    base = window("mem", 7680)
    assert_rejected(/mem microcode address is 7681, not 7680/,
                    with_windows([base.merge(microcode: assignment("LOWEST-MEM", 7681))]))
    assert_rejected(/mem internal address is 7680, not 3584/,
                    with_windows([base.merge(internal: assignment("INTERNAL-LOWEST-MEM", 7680))]))
    assert_rejected(/an internal address without a microcode one/, with_windows([base, window("io", 7680).merge(microcode: nil)]))
  end

  def test_misplaced_windows_are_rejected
    assert_rejected(/not page aligned/, with_windows([window("mem", 7681)]))
    assert_rejected(/address: 2048 is not an integer/, with_windows([window("mem", 2048)]))
    assert_rejected(/address: 8192 is not an integer/, with_windows([window("mem", 8192)]))
    assert_rejected(/mem and io share address 7680/, with_windows([window("mem", 7680), window("io", 7680)]))
    assert_rejected(/window mem appears twice/, with_windows([window("mem", 7680), window("mem", 7936)]))
    assert_rejected(/no window has a microcode address/, with_windows([window("mem", 7680, microcode: false)]))
    assert_rejected(/bad window name/, with_windows([window("Mem", 7680)]))
    assert_rejected(/other: a window the microcode does not assign must share/,
                    with_windows([window("mem", 7680), window("other", 7936, microcode: false)]))
    assert_rejected(/bad window name/, with_windows([window("mem", 7680), window("Other", 7680, microcode: false)]))
  end

  def test_text_that_could_break_the_header_is_rejected
    assert_rejected(/comment delimiter/, with(LAYOUT, :address_space, confirm: "E4 */ #define X"))
    assert_rejected(/comment delimiter/, with(LAYOUT, :address_windows, confirm: "E4 /* nested"))
    assert_rejected(/printable ASCII/, with(LAYOUT, :address_windows, confirm: "E4 \u00e9"))
    assert_rejected(/printable ASCII/, with(LAYOUT, :address_space, confirm: "E4\nline"))
    bad_cite = window("mem", 7680).merge(citation: {file: "a/*/b", line: 1})
    assert_rejected(/bad citation file/, with_windows([bad_cite]))
  end

  def test_other_halfword_rules_are_rejected
    assert_rejected(/halfwords_per_word is 3, not 2/, LAYOUT, with(FEF, :instruction_fetch, halfwords_per_word: 3))
    assert_rejected(/even and odd PCs select the same half/, LAYOUT,
                    with(FEF, :instruction_fetch, odd_pc: half("%%Q-LOW-HALF", 0)))
    assert_rejected(/even_pc size is 8, not 16/, LAYOUT,
                    with(FEF, :instruction_fetch, even_pc: {name: "X", position: 0, size: 8}))
    assert_rejected(/position 8 is not a half/, LAYOUT,
                    with(FEF, :instruction_fetch, odd_pc: half("%%Q-HIGH-HALF", 8)))
  end

  def with_io(**windows) = IO.merge(windows: IO[:windows].merge(windows))

  def test_aliases_are_the_windows_with_the_mapped_bit_clear
    header = generate
    assert_includes header, "#define LM_WINDOW_ALIASES(X) \\\n\tX(IO, 3840u, 3968u) \\\n\tX(BUS, 3968u, 4096u)\n"
    assert_includes header.gsub("\n * ", " "), "in the gap): a_memory."
  end

  def test_no_aliases_define_an_empty_list
    header = generate(LAYOUT, FEF, IO.merge(windows: {status: "derived", rule: "none"}))
    assert_includes header, "#define LM_WINDOW_ALIASES(X)\n"
    assert_includes header.gsub("\n * ", " "), "in the gap): a_memory, io, bus."
  end

  def test_m_memory_and_page_hash_entry_sizes_are_defined
    header = generate
    assert_includes header, "#define LM_M_MEMORY_WORDS 4u"
    assert_includes header, "#define LM_PHT_ENTRY_WORDS 2u"
    assert_match(%r{SIZE-OF-HARDWARE-M-MEMORY \(cold/mini.lisp:3\)}, header)
  end

  def test_aliases_the_funnel_cannot_route_are_rejected
    assert_rejected(/io window io alias_bit is 11, not 12/, LAYOUT, FEF,
                    with_io(io: {first: 3840, limit: 3968, alias_bit: 11}))
    assert_rejected(/io window io: 7937 is not a routed window/, LAYOUT, FEF,
                    with_io(io: {first: 3841, limit: 3968, alias_bit: 12}))
    assert_rejected(/io window io limit with the alias bit is 8000, not 8064/, LAYOUT, FEF,
                    with_io(io: {first: 3840, limit: 3904, alias_bit: 12}))
    assert_rejected(/first: 4096 is not an integer/, LAYOUT, FEF, with_io(io: {first: 4096, limit: 4097, alias_bit: 12}))
    assert_rejected(/window io has two aliases/, LAYOUT, FEF, with_io(other: {first: 3840, limit: 3968, alias_bit: 12}))
    assert_rejected(/io windows: not an object/, LAYOUT, FEF, IO.merge(windows: nil))
  end

  def test_bad_m_memory_and_page_hash_entry_sizes_are_rejected
    page_size, a_memory = LAYOUT[:constants][:entries].first(2)
    constants = ->(*m) { {form: "DEFCONST", entries: [page_size, a_memory, *m]} }
    assert_rejected(/no SIZE-OF-HARDWARE-M-MEMORY/, LAYOUT.merge(constants: constants.call))
    assert_rejected(/value: 256 is not an integer in 1...256/,
                    LAYOUT.merge(constants: constants.call({name: "SIZE-OF-HARDWARE-M-MEMORY", value: 256,
                                                            citation: citation(3)})))
    assert_rejected(/entry_words: 0 is not an integer/, with(LAYOUT, :page_hash_table, entry_words: 0))
    assert_rejected(/page_hash_table: not an object/, LAYOUT.merge(page_hash_table: nil))
  end

  def with_vpage(*fields) = with(LAYOUT, :page_hash_fields, entries: [*fields, *PHT_OTHER])

  def with_pht(**changes) = with(LAYOUT, :page_hash_table, **changes)

  def hash_with(**changes) = LAYOUT[:page_hash_table][:hash].merge(changes)

  def test_page_hash_and_probe_are_defined
    header = generate
    ["#define LM_PHT_HASH_HIGH_POS 6", "#define LM_PHT_HASH_HIGH_SIZE 6", "#define LM_PHT_HASH_LOW_POS 2",
     "#define LM_PHT_HASH_LOW_SIZE 11", "#define LM_PHT_HASH_CLEAR 3u", "#define LM_PHT_PROBE_STRIDE 2u",
     "#define LM_PHT_VALID_WORD 0u", "#define LM_PHT_VALID_POS 3", "#define LM_PHT_FRAME_WORD 1u",
     "#define LM_PHT_FRAME_POS 0", "#define LM_PHT_FRAME_SIZE 10"].each { assert_includes header, _1 }
    comments = header.gsub("\n *", "")
    assert_match(/Confirm: E15: compare the hash/, comments)
    assert_match(%r{first entry whose valid bit is clear, where the page is absent \(cold/mini.lisp:14\)}, comments)
  end

  def test_page_hashes_of_another_shape_are_rejected
    assert_rejected(/probe_stride is 3, not 2/, with_pht(probe_stride: {value: 3}))
    assert_rejected(/end: "one-pass" is not "first-invalid"/, with_pht(end: {value: "one-pass", citation: citation(14)}))
    assert_rejected(/end: nil is not "first-invalid"/, with_pht(end: {citation: citation(14)}))
    assert_rejected(/page_hash_table end: not an object/, with_pht(end: nil))
    assert_rejected(/byte_fields: not a list of 2/, with_pht(hash: hash_with(byte_fields: [{position: 1, size: 1}])))
    assert_rejected(/constants: not a list of 1/, with_pht(hash: hash_with(constants: [])))
    assert_rejected(/size "8" is not a width/,
                    with_pht(hash: hash_with(byte_fields: [{position: 6, size: 6}, {position: 2, size: "8"}])))
    assert_rejected(/field of 12 bits at 2 is outside the pointer/,
                    with_pht(hash: hash_with(byte_fields: [{position: 6, size: 6}, {position: 2, size: 12}])))
    assert_rejected(/hash registers \["A-OTHER"\] are not among/, with_pht(hash: hash_with(registers: ["A-OTHER"])))
    assert_rejected(/0 %%PHT1-VALID-BIT fields, not 1/, with(LAYOUT, :page_hash_fields, entries: [vpage, PHT_OTHER[1]]))
    assert_rejected(/VALID-BIT size is 2, not 1/,
                    with(LAYOUT, :page_hash_fields,
                         entries: [vpage, PHT_OTHER[0].merge(size: 2, value: (3 << 6) | 2), PHT_OTHER[1]]))
  end

  def test_page_hash_virtual_page_field_is_defined
    header = generate
    ["#define LM_PHT_VIRTUAL_PAGE_WORD 0u", "#define LM_PHT_VIRTUAL_PAGE_POS 4",
     "#define LM_PHT_VIRTUAL_PAGE_SIZE 8"].each { assert_includes header, _1 }
    assert_match(%r{%%PHT1-VIRTUAL-PAGE-NUMBER \(cold/mini.lisp:7\)}, header)
    assert_includes generate(with_vpage(vpage("%%PHT2-VIRTUAL-PAGE-NUMBER"))), "#define LM_PHT_VIRTUAL_PAGE_WORD 1u"
  end

  def test_virtual_page_fields_the_funnel_cannot_decode_are_rejected
    assert_rejected(/0 virtual page number fields, not 1/, with_vpage)
    assert_rejected(/2 virtual page number fields, not 1/, with_vpage(vpage, vpage("%%PHT2-VIRTUAL-PAGE-NUMBER")))
    assert_rejected(/word 2 is past an entry of 2 words/, with_vpage(vpage("%%PHT3-VIRTUAL-PAGE-NUMBER")))
    assert_rejected(/NUMBER size is 9, not 8/, with_vpage(vpage(size: 9)))
    assert_rejected(/position: 25 is not an integer in 0..24/, with_vpage(vpage(position: 25)))
    assert_rejected(/microcode position is 4, not 5/,
                    with_vpage(vpage.merge(position: 5, value: (5 << 6) | 8)))
    assert_rejected(/NUMBER value is 520, not 264/, with_vpage(vpage.merge(value: 520)))
    assert_rejected(/page_hash_fields: not an object/, LAYOUT.merge(page_hash_fields: nil))
  end

  def test_a_memory_registers_are_defined_by_name
    header = generate
    ["#define LM_A_MEM_LOWEST_DIRECT 10u", "#define LM_A_MEM_PHT_MASK 20u",
     "#define LM_A_MEM_PHT_LIMIT 21u", "#define LM_A_MEM_QLPDLO 30u", "#define LM_A_MEM_V_NIL 31u"].each { assert_includes header, _1 }
    assert_includes header, "/* A-PHT-MASK (ubin/mini.sym:20) */"
    assert_includes header.gsub("\n * ", " "), "A-LOWEST-DIRECT-VIRTUAL-ADDRESS (cold/mini.lisp:6)"
  end

  def with_lowest_direct(**changes) =
    with(LAYOUT, :address_windows, lowest_direct: LAYOUT[:address_windows][:lowest_direct].merge(changes))

  def with_registers(*registers) = with(LAYOUT, :page_hash_table, registers:)

  def test_a_lowest_direct_address_other_than_the_paged_limit_is_rejected
    assert_rejected(/lowest_direct initial is 3600, not 3584/, with_lowest_direct(initial: 3600))
    assert_rejected(/address_windows lowest_direct: not an object/, with(LAYOUT, :address_windows, lowest_direct: nil))
  end

  def test_a_memory_registers_the_pager_cannot_use_are_rejected
    assert_rejected(/A-PHT-MASK: value 64 is not an A-memory address in 0...64/, with_registers(a_register("A-PHT-MASK", 64)))
    assert_rejected(/memory is "M-MEM", not "A-MEM"/, with_registers(a_register("A-PHT-MASK", 20).merge(memory: "M-MEM")))
    assert_rejected(/bad name "M-PHT-MASK"/, with_registers(a_register("M-PHT-MASK", 20)))
    assert_rejected(/name A-PHT-MASK appears twice/,
                    with_registers(a_register("A-PHT-MASK", 20), a_register("A-PHT-MASK", 21)))
    assert_rejected(/value 10 appears twice/, with_registers(a_register("A-PHT-MASK", 10)))
    assert_rejected(/registers is not a list/, with(LAYOUT, :page_hash_table, registers: nil))
    assert_rejected(/value 20 appears twice/, with(LAYOUT, :state_registers, entries: [a_register("A-QLPDLO", 20)]))
    assert_rejected(/state_registers: entries is not a list/, with(LAYOUT, :state_registers, entries: nil))
    assert_rejected(/state_registers: not an object/, LAYOUT.merge(state_registers: nil))
  end

  def test_status_fields_codes_and_wired_size_word_are_defined
    header = generate
    ["#define LM_PHT_SWAP_STATUS_WORD 0u", "#define LM_PHT_SWAP_STATUS_POS 0", "#define LM_PHT_SWAP_STATUS_SIZE 2",
     "#define LM_PHT_MAP_STATUS_WORD 1u", "#define LM_PHT_MAP_STATUS_POS 12", "#define LM_PHT_MAP_STATUS_SIZE 3",
     "#define LM_PHT_META_BITS_WORD 1u", "#define LM_PHT_META_BITS_POS 10", "#define LM_PHT_META_BITS_SIZE 2",
     "#define LM_PHT_SWAP_NORMAL 1u", "#define LM_PHT_SWAP_WIRED 3u", "#define LM_PHT_MAP_READ_ONLY 2u",
     "#define LM_PHT_MAP_READ_WRITE_FIRST 3u", "#define LM_PHT_MAP_READ_WRITE 4u", "#define LM_PHT_MAP_PDL_BUFFER 5u",
     "#define LM_SYS_COM_WIRED_SIZE 5u", "#define LM_PHT_MAP_HALTING 0x83u"].each { assert_includes header, _1 }
  end

  def with_status(name, **changes) =
    with(LAYOUT, :page_hash_fields,
         entries: LAYOUT[:page_hash_fields][:entries].map { _1[:name] == name ? _1.merge(changes) : _1 })

  def test_status_codes_and_wired_size_words_the_fill_cannot_use_are_rejected
    assert_rejected(/value: 4 is not an integer in 0\.\.\.4/,
                    with_status("%PHT-SWAP-STATUS-WIRED", value: 4))
    assert_rejected(/0 %PHT-MAP-STATUS-PDL-BUFFER codes, not 1/,
                    with_status("%PHT-MAP-STATUS-PDL-BUFFER", name: "%PHT-MAP-STATUS-OTHER"))
    assert_rejected(/0 %%PHT2-META-BITS fields, not 1/, with_status("%%PHT2-META-BITS", name: "%%PHT2-OTHER"))
    assert_rejected(/value: 16 is not an integer in 0\.\.\.16/, with(LAYOUT, :system_communication,
                                     entries: [{name: "%SYS-COM-WIRED-SIZE", value: 16, citation: citation(21)}]))
    assert_rejected(/0 %SYS-COM-WIRED-SIZE words, not 1/, with(LAYOUT, :system_communication, entries: []))
  end

  def with_halts(statuses) = with(LAYOUT, :map_loads, reload: {verify: LAYOUT.dig(:map_loads, :reload, :verify)
                                                                       .merge(halting_map_statuses: statuses)})

  def test_halting_map_statuses_outside_the_map_status_field_are_rejected
    [[], [8], [-1], nil, ["0"]].each do |statuses|
      assert_rejected(/halting_map_statuses .* are not map statuses/, with_halts(statuses))
    end
  end

  def test_halting_map_statuses_the_resident_fill_loads_are_rejected
    [[0, 2], [5, 7], [3]].each do |statuses|
      assert_rejected(/halting_map_statuses .* include statuses the resident fill loads/, with_halts(statuses))
    end
  end
end
