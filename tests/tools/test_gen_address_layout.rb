# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/fef"
require_relative "../../tools/lib/lm/gen/address_layout"
require_relative "../../tools/lib/lm/layout"

# The address layout generator on the profile's layout model and io and
# fef tables, and on copies edited where a check the generator keeps
# should refuse them: the entries it picks by name, its C names and
# comment text, and the io and fef tables. The checks of the layout table
# itself are strata/rules/layout.dl's, which test_layout_rules.rb breaks
# one by one.
class TestGenAddressLayout < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  LAYOUT = LM::Layout.load(PROFILE)
  IO_TABLE = JSON.parse(File.read(File.join(PROFILE, "io.json")), symbolize_names: true)
  FEF = LM::Fef.load(PROFILE).symbolized_table
  G = LM::Gen::AddressLayout

  def generate(layout: LAYOUT, fef: FEF, io: IO_TABLE) = G.call(layout:, fef:, io:, profile: "100")

  def assert_rejected(message, **tables)
    error = assert_raises(LM::Error) { generate(**tables) }
    assert_match message, error.message
  end

  # The model with each entry named name of section's entries edited.
  def with_entry(section, name, **changes)
    part = LAYOUT.public_send(section)
    assert(part.entries.any? { _1.name == name }, name)
    LAYOUT.with(section => part.with(entries: part.entries.map { _1.name == name ? _1.with(**changes) : _1 }))
  end

  def with_metadata(relation, &edit) = LAYOUT.with(metadata: LAYOUT.metadata.merge(relation => edit.(LAYOUT.metadata.fetch(relation))))

  def with_io_window(name, **changes) =
    IO_TABLE.merge(windows: IO_TABLE[:windows].merge(name => IO_TABLE.dig(:windows, name).merge(changes)))

  def with_fetch(**changes) = FEF.merge(instruction_fetch: FEF[:instruction_fetch].merge(changes))

  def test_geometry_windows_registers_and_page_hash_table_fields_are_defined
    header = generate
    ["#define LM_PAGE_BITS 8", "#define LM_PAGE_SIZE 256u", "\tX(A_MEMORY, 33291264u, 33292288u) \\",
     "\tX(IO_SPACE, 16515072u, 16646144u) \\", "#define LM_M_MEMORY_WORDS 32u",
     "#define LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS 136u", "#define LM_PHT_VALID_POS 6",
     "#define LM_PHT_MAP_READ_ONLY 2u"].each { assert_includes header, _1 }
    assert header.ascii_only?
    assert_match(/\A.*#ifndef LM_ADDRESS_LAYOUT_H\n#define LM_ADDRESS_LAYOUT_H\n.*#endif\n\z/m, header)
  end

  # ---- Entries picked by name ----

  def test_an_entry_the_generator_names_that_the_table_lacks_is_rejected
    constants = %w[SIZE-OF-HARDWARE-M-MEMORY SIZE-OF-AREA-ARRAYS
                   %ADDRESS-SPACE-QUANTUM-SIZE %ADDRESS-SPACE-MAP-BYTE-SIZE SIZE-OF-HARDWARE-PDL-BUFFER]
    fields = [*G::STATUS_FIELDS.values, *G::STATUS_CODES.values.map(&:first), G::VALID_FIELD, G::FRAME_FIELD,
              G::VIRTUAL_PAGE_FIELD]
    words = [G::WIRED_SIZE_WORD, *G::ALLOCATOR_SYS_COM_WORDS]
    { constants: constants, page_hash_fields: fields, system_communication: words }.each do |section, names|
      names.each { assert_rejected(/no #{Regexp.escape(_1)}/, layout: with_entry(section, _1, name: "OTHER")) }
    end
  end

  def test_an_m_memory_outside_the_a_memory_window_is_rejected
    [0, 1024].each do |words|
      assert_rejected(/SIZE-OF-HARDWARE-M-MEMORY is #{words}, not inside the a_memory window/,
                      layout: with_entry(:constants, "SIZE-OF-HARDWARE-M-MEMORY", value: words))
    end
  end

  def test_a_valid_bit_wider_than_one_bit_is_rejected =
    assert_rejected(/%%PHT1-VALID-BIT size is 2, not 1/,
                    layout: with_entry(:page_hash_fields, G::VALID_FIELD, byte: LM::Layout::Byte.new(position: 6, size: 2)))

  def test_a_named_field_that_is_no_byte_field_is_rejected =
    assert_rejected(/#{G::FRAME_FIELD} is not a byte field/, layout: with_entry(:page_hash_fields, G::FRAME_FIELD, byte: nil))

  def test_a_status_code_its_field_cannot_hold_is_rejected =
    assert_rejected(/%PHT-MAP-STATUS-READ-ONLY is 8, not a value of %%PHT2-MAP-STATUS-CODE/,
                    layout: with_entry(:page_hash_fields, "%PHT-MAP-STATUS-READ-ONLY", value: 8))

  def test_a_halting_map_status_the_resident_fill_loads_is_rejected =
    assert_rejected(/include statuses the resident fill loads \[2\]/,
                    layout: LAYOUT.with(map_reload: LAYOUT.map_reload.with(halting_map_statuses: [0, 2])))

  # ---- C names and comments ----

  def test_names_that_collide_in_c_are_rejected
    places = LAYOUT.area_layout.places
    assert_rejected(/area_layout: two entries are named/,
                    layout: LAYOUT.with(area_layout: LAYOUT.area_layout.with(places: [*places, places.first])))
    assert_rejected(/region_bits: two entries are named/,
                    layout: with_entry(:region_bits, "%%REGION-SCAVENGE-ENABLE", name: "%%REGION-REPRESENTATION-TYPE"))
    assert_rejected(/A-memory registers: two entries are named/,
                    layout: LAYOUT.with(state_registers: [*LAYOUT.state_registers, LAYOUT.state_registers.first]))
    windows = LAYOUT.address_windows
    renamed = windows.entries.map { _1.window == :io_space ? _1.with(window: :uNIBUS) : _1 }
    assert_rejected(/address_windows: two entries are named UNIBUS/,
                    layout: LAYOUT.with(address_windows: windows.with(entries: renamed)))
  end

  def test_the_area_list_citation_is_of_a_list_source
    named = { id: :layout_area_list_name, kind: :name, name: "AREA-LIST" }
    layout = LAYOUT.with(metadata: LAYOUT.metadata.merge(
      "source" => [named, *LAYOUT.metadata.fetch("source")],
      "derived_from" => [{ fact: :layout_area_layout, source: named[:id] }, *LAYOUT.metadata.fetch("derived_from")]
    ))
    assert_equal generate, generate(layout:)
    without = LAYOUT.metadata.fetch("source").reject { _1[:kind] == :list && _1[:name] == "AREA-LIST" }
    assert_rejected(/derived_from does not cite AREA-LIST/,
                    layout: LAYOUT.with(metadata: LAYOUT.metadata.merge("source" => [named, *without])))
  end

  def test_a_section_without_its_one_mark_is_rejected =
    assert_rejected(/layout_address_space has 0 status marks, not 1/,
                    layout: with_metadata("status") { |rows| rows.reject { _1[:fact] == :layout_address_space } })

  def test_names_that_are_no_c_names_are_rejected
    places = LAYOUT.area_layout.places
    assert_rejected(/area_layout: "BAD NAME" is not a symbol name/,
                    layout: LAYOUT.with(area_layout: LAYOUT.area_layout.with(places: [places.first.with(name: "BAD NAME")])))
    register = LAYOUT.state_registers.first
    assert_rejected(/A-memory register: bad name "A-BAD\.NAME"/,
                    layout: LAYOUT.with(state_registers: [register.with(name: "A-BAD.NAME")]))
  end

  def test_text_that_could_end_a_comment_is_rejected
    assert_rejected(/contains a comment delimiter/, layout: with_metadata("confirm") do |rows|
      rows.map { _1[:fact] == :layout_address_windows ? _1.merge(text: "look */") : _1 }
    end)
    assert_rejected(/bad citation/, layout: with_metadata("cite_line") { |rows| rows.map { _1.merge(file: "a */") } })
    assert_raises(LM::Error) { G.call(layout: LAYOUT, fef: FEF, io: IO_TABLE, profile: "../x") }
  end

  # ---- The io and fef tables ----

  def test_other_tables_are_rejected
    assert_rejected(/io: table is "fef"/, io: FEF)
    assert_rejected(/fef: table is "io"/, fef: IO_TABLE)
  end

  def test_without_aliases_the_alias_list_is_empty_and_names_every_window
    windows = IO_TABLE[:windows].transform_values { _1.is_a?(Hash) ? _1.except(:alias_bit) : _1 }
    header = generate(io: IO_TABLE.merge(windows:))
    assert_includes header, "#define LM_WINDOW_ALIASES(X)\n\n"
    assert_match(/its 24-bit addresses are in the gap\):[a-z_, \n*]*io_space/, header)
  end

  def test_aliases_the_funnel_cannot_route_are_rejected
    assert_rejected(/unibus alias_bit is 23, not 24/, io: with_io_window(:unibus, alias_bit: 23))
    assert_rejected(/is not a routed window's address/, io: with_io_window(:unibus, first: 16_646_400))
    assert_rejected(/xbus_io limit with the alias bit/, io: with_io_window(:xbus_io, limit: 16_646_000))
    assert_rejected(/window io_space has two aliases/,
                    io: with_io_window(:unibus, first: 16_515_072, limit: 16_646_144))
  end

  def test_other_halfword_rules_are_rejected
    fetch = FEF[:instruction_fetch]
    assert_rejected(/halfwords_per_word is 3, not 2/, fef: with_fetch(halfwords_per_word: 3))
    assert_rejected(/even_pc size is 8, not 16/, fef: with_fetch(even_pc: fetch[:even_pc].merge(size: 8)))
    assert_rejected(/odd_pc: position 8 is not a half/, fef: with_fetch(odd_pc: fetch[:odd_pc].merge(position: 8)))
    assert_rejected(/select the same half/, fef: with_fetch(odd_pc: fetch[:even_pc]))
  end
end
