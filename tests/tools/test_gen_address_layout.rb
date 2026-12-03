# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/address_layout"

# Invented miniature layout and fef tables: the section names are the real
# ones, the geometry and the windows are made up. Pages of 16 words, 12
# mapped bits of a 13-bit pointer, windows at 7680 (internal 3584), 7936
# and 8064, and an unrouted window sharing the last address.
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

  def half(name, position) = {name:, position:, size: 16}

  LAYOUT = {
    table: "layout",
    archive: {name: "mini.tar.gz", sha256: "0" * 64},
    constants: {form: "DEFCONST", entries: [{name: "PAGE-SIZE", value: 16, citation: citation(1)}]},
    address_space: {status: "derived", page_size: 16, page_bits: 4, pointer_bits: 13, mapped_bits: 12, pages: 256,
                    rule: "pages", derived_from: [], confirm: "E4: compare"},
    address_windows: {form: "DEFCONST", confirm: "E4: reference each window",
                      entries: [window("io", 7936), window("mem", 7680), window("bus", 8064),
                                window("other_bus", 8064, microcode: false)]}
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

  def generate(layout = LAYOUT, fef = FEF) = G.call(layout, fef, profile: "mini")

  def with(table, key, **changes) = table.merge(key => table.fetch(key).merge(changes))

  def with_windows(entries) = with(LAYOUT, :address_windows, entries:)

  def assert_rejected(message, layout = LAYOUT, fef = FEF)
    error = assert_raises(LM::Error) { generate(layout, fef) }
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
    assert_includes header, "#define LM_WINDOWS(X) \\\n\tX(MEM, 7680u, 7936u) \\\n\tX(IO, 7936u, 8064u) \\\n" \
                            "\tX(BUS, 8064u, 8192u)\n#define LM_WINDOW_COUNT 3\n"
  end

  def test_window_without_microcode_is_listed_not_routed
    header = generate
    refute_includes header, "X(OTHER_BUS"
    assert_match(/not routed: other_bus\./, header)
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
    assert_raises(LM::Error) { G.call(LAYOUT, FEF, profile: "../x") }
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
end
