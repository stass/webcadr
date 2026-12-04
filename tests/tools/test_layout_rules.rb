# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/layout"
require_relative "fact_text"

# The checks Datalog makes of the layout table: each constraint of
# rules/layout.dl, and each declaration that stands for a check, has a
# hand-broken copy of layout.dl that draws it (docs/profile-datalog.md
# section 7). The shared metadata constraints have theirs in
# test_device_rules.rb and test_metadata_rules.rb.
class TestLayoutRules < Minitest::Test
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TEXT = FactText.flatten(File.read(File.join(PROFILE, "layout.dl")), columns: FactText.profile_columns(PROFILE)).freeze
  RULES = File.read(File.join(PROFILE, "rules/layout.dl")).freeze

  # The line of layout.dl for relation whose columns name key (an id, or a
  # quoted name); exactly one line must. Cases built from it do not depend on
  # how layout.dl spells its integers.
  def self.fact(relation, key)
    lines = TEXT.lines(chomp: true).grep(/\A#{relation}\(.*#{Regexp.escape(key)}[,)]/)
    raise "#{relation} #{key}: #{lines.size} lines" unless lines.size == 1
    lines.first
  end

  # The columns of a fact line, the id first.
  def self.columns(line) = line[/\((.*)\)\.\z/, 1].scan(/"[^"]*"|[^,\s]+/)

  # The line with its columns replaced: a hash of column index to new value.
  def self.with_columns(line, replacements)
    cols = columns(line).each_with_index.map { replacements.fetch(_2, _1) }
    "#{line[/\A\w+/]}(#{cols.join(", ")})."
  end

  ADDRESS_SPACE = "layout_address_space(layout_address_space, 256, 8, 25, 24, 65536)."
  AREA_LAYOUT = fact("layout_area_layout", "layout_area_layout")
  PHT2_STATUS_VALUE = fact("layout_page_value", '"%%PHT2-MAP-STATUS-CODE"')
  PHT2_STATUS_FIELD = fact("layout_microcode_field", '"PHT2-MAP-STATUS-CODE"')
  UNIBUS = fact("layout_window", '"UNIBUS-VIRTUAL-ADDRESS"')
  UNIBUS_MICROCODE = fact("layout_assign", '"LOWEST-UNIBUS-VIRTUAL-ADDRESS"')
  UNIBUS_INTERNAL = fact("layout_assign", '"INTERNAL-LOWEST-UNIBUS-VIRTUAL-ADDRESS"')
  IO_SPACE = fact("layout_window", '"IO-SPACE-VIRTUAL-ADDRESS"')
  IO_SPACE_MICROCODE = fact("layout_assign", '"LOWEST-IO-SPACE-VIRTUAL-ADDRESS"')
  IO_SPACE_INTERNAL = fact("layout_assign", '"INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS"')
  LOWEST_DIRECT = fact("layout_lowest_direct", "layout_address_windows_lowest_direct")
  RESIDENT_PLACE = fact("layout_area_place", "layout_areas_resident_symbol_area")
  SYS_COM_PLACE = fact("layout_area_place", "layout_areas_system_communication_area")
  INIT_LIST_PLACE = fact("layout_area_place", "layout_areas_init_list_area")
  WORKING_STORAGE_PAGES = "layout_area_pages(layout_areas_working_storage_area, 256)."
  ASSIGNMENT = "layout_assignment(layout_system_communication_assignment, 0, 0, 1)."
  POINTER_WIDTH = '"%SYS-COM-POINTER-WIDTH", 26, 26)'
  LAST_TEMP = 'layout_scratch_pad_temps, "SPECIALS-IN-LAST-BLOCK-SLOW-ENTERED", 5)'
  SWAPIN_QUANTUM = '"%%REGION-SWAPIN-QUANTUM", 5)'
  SWAPIN_QUANTUM_BIT = 'layout_region_bits, 21, "%%REGION-SWAPIN-QUANTUM"'
  PHT = "layout_page_hash_table(layout_page_hash_table, 2, 128, 16384)."
  PROBE_STRIDE = "layout_value(layout_page_hash_table_probe_stride, 2)."
  AGE_MICROCODE = '"PHT1-AGE", 3, 2)'
  HASH_BYTE0 = "layout_hash_byte(layout_page_hash_table_hash_byte_fields0, layout_page_hash_table_hash, 0, 14)."
  INDEX_LIMIT = 'layout_hash_register(layout_page_hash_table_hash, 1, "A-PHT-INDEX-LIMIT").'
  SIZE_LESS = 'layout_hash_byte_size_less(layout_page_hash_table_hash_byte_fields1, "Q-POINTER-WIDTH", 4).'
  THIRD_PHT_REGISTER = "layout_pht_register(layout_page_hash_table, 2,"
  INDEX_LIMIT_SYMBOL = fact("layout_memory_symbol", '"A-PHT-INDEX-LIMIT"')
  LOCALP = fact("layout_memory_symbol", '"A-LOCALP"')
  PPD = "layout_physical_page_data(layout_physical_page_data, 32, 8192, 2097152)."
  MAP_BITS = '"MAP-ACCESS-STATUS-AND-META-BITS", 14, 10)'
  RELOAD_WORD = '"MAP-WRITE-SECOND-LEVEL-MAP", 0, 24)'
  MULTIBUS = fact("layout_window", '"MULTIBUS-VIRTUAL-ADDRESS"')

  # layout.dl's text with each [from, to] edit made; every from must occur.
  def edited(edits) =
    edits.reduce(TEXT) do |text, (from, to)|
      from.is_a?(Regexp) ? assert_match(from, text) : assert_includes(text, from)
      from.is_a?(Regexp) ? text.gsub(from, to) : text.sub(from, to)
    end

  # The model the edited facts load to.
  def loaded(*edits)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "layout.dl")
      File.write(path, edited(edits))
      LM::Layout.load(PROFILE, layout: path)
    end
  end

  # The error loading the edited facts raises.
  def rejection(*edits) = assert_raises(LM::Datalog::Error) { loaded(*edits) }.message

  def assert_violates(label, *edits) = assert_match(/constraint #{label} violated/, rejection(*edits))

  # An edit that removes every line naming the fact id.
  def dropping(id) = [/^.*\(#{id}, .*\n/, ""]

  # An edit that removes the line.
  def deleting(line) = ["#{line}\n", ""]

  # An edit that adds the line after the line after.
  def adding(line, after:) = ["#{after}\n", "#{after}\n#{line}\n"]

  # An edit that appends the lines to layout.dl.
  def appending(*lines) = [/\z/, lines.map { "#{_1}\n" }.join]

  # The rows that mark a fact that has no status as unverified and in
  # conflict with other, the part of it that holds the disagreeing value,
  # with a confirm, as the extractor writes them.
  def disputed(id, other) =
    appending("status(#{id}, unverified).", %(confirm(#{id}, "E15").), "conflicts_with(#{id}, #{other}).")

  def fact(relation, key) = self.class.fact(relation, key)

  # The integer in a column of a fact line.
  def number(line, column) = Integer(self.class.columns(line)[column])

  # An edit that replaces columns of the line (column index to new value).
  def setting(line, columns) = [line, self.class.with_columns(line, columns)]

  # An edit of the text: its from becomes to.
  def changing(text, from, to)
    assert_includes text, from
    [text, text.sub(from, to)]
  end

  def test_the_table_loads
    model = LM::Layout.load(PROFILE)
    assert_equal 256, model.address_space.page_size
    assert_equal 42, model.areas.entries.size
    assert_equal 294_912, model.area_layout.dynamic_origin
  end

  # ---- Declarations ----

  def test_a_table_without_its_address_space_is_rejected =
    assert_match(/layout_address_space: no row \(one\)/, rejection(deleting(ADDRESS_SPACE)))

  def test_a_table_without_its_page_hash_table_is_rejected =
    assert_match(/layout_page_hash_table: no row \(one\)/, rejection(deleting(PHT)))

  def test_an_area_list_without_last_fixed_is_rejected =
    assert_match(/layout_last_fixed: no row \(one\)/,
                 rejection(deleting("layout_part(layout_areas, last_fixed, layout_areas_last_fixed).")))

  def test_a_page_bits_outside_its_range_is_rejected =
    assert_match(/17 is outside 1\.\.16 \(column page_bits\)/,
                 rejection(changing(ADDRESS_SPACE, "256, 8,", "256, 17,")))

  def test_pages_of_an_area_the_list_lacks_are_rejected =
    assert_match(/layout_areas_bogus is not a value of layout_area/,
                 rejection(changing(WORKING_STORAGE_PAGES, "working_storage_area", "bogus")))

  def test_two_constants_of_one_name_are_rejected =
    assert_match(/layout_constant: 2 rows for name="PAGE-SIZE"/,
                 rejection(['"SIZE-OF-AREA-ARRAYS", 255)', '"PAGE-SIZE", 255)']))

  def test_two_areas_of_one_number_are_rejected =
    assert_match(/layout_area: 2 rows for number=5 /,
                 rejection(['layout_areas, 6, "REGION-BITS")', 'layout_areas, 5, "REGION-BITS")']))

  def test_two_areas_of_one_name_are_rejected =
    assert_match(/layout_area: 2 rows for name="REGION-LENGTH"/,
                 rejection(['layout_areas, 6, "REGION-BITS")', 'layout_areas, 6, "REGION-LENGTH")']))

  def test_two_system_communication_words_of_one_code_are_rejected =
    assert_match(/layout_sys_com_word: 2 rows for code=25 /, rejection(changing(POINTER_WIDTH, "26, 26", "25, 25")))

  def test_two_scratch_words_at_one_index_are_rejected =
    assert_match(/layout_scratch_word: 2 rows for .*index=4/, rejection(changing(LAST_TEMP, "5)", "4)")))

  def test_two_region_bits_at_one_ordinal_are_rejected =
    assert_match(/layout_region_bit: 2 rows for ordinal=20 /, rejection(changing(SWAPIN_QUANTUM_BIT, "21,", "20,")))

  def test_two_page_values_of_one_name_are_rejected =
    assert_match(/layout_page_value: 2 rows for name="%PHT-SWAP-STATUS-NORMAL"/,
                 rejection(setting(fact("layout_page_value", '"%PHT-SWAP-STATUS-FLUSHABLE"'),
                                  2 => '"%PHT-SWAP-STATUS-NORMAL"')))

  def test_two_hash_byte_fields_at_one_ordinal_are_rejected =
    assert_match(/layout_hash_byte: 2 rows for .*ordinal=1/, rejection(changing(HASH_BYTE0, "0, 14)", "1, 14)")))

  def test_two_registers_at_one_address_are_rejected
    taken = number(INDEX_LIMIT_SYMBOL, 3)
    assert_match(/layout_memory_symbol: 2 rows for value=#{taken} /, rejection(setting(LOCALP, 3 => taken)))
  end

  def test_two_page_hash_table_registers_at_one_ordinal_are_rejected =
    assert_match(/layout_pht_register: 2 rows for .*ordinal=1/, rejection(changing(THIRD_PHT_REGISTER, "2,", "1,")))

  def test_two_state_registers_at_one_ordinal_are_rejected =
    assert_match(/layout_state_register: 2 rows for ordinal=6 /,
                 rejection(["layout_state_register(7,", "layout_state_register(6,"]))

  def test_two_windows_of_one_name_are_rejected =
    assert_match(/layout_window: 2 rows for window=unibus /,
                 rejection(["layout_address_windows, multibus,", "layout_address_windows, unibus,"]))

  def test_two_parts_under_one_key_are_rejected =
    assert_match(/layout_part: 2 rows for .*key=sizes/,
                 rejection(["layout_part(layout_areas, region_sizes,", "layout_part(layout_areas, sizes,"]))

  def test_one_fact_the_part_of_two_owners_is_rejected =
    assert_match(/layout_part: 2 rows for part=layout_areas_sizes /,
                 rejection(["layout_part(layout_areas, region_sizes, layout_areas_region_sizes).",
                            "layout_part(layout_areas, region_sizes, layout_areas_sizes)."]))

  def test_a_pointer_wider_than_31_bits_is_rejected =
    assert_match(/32 is outside 1\.\.31 \(column pointer_bits\)/,
                 rejection(changing(ADDRESS_SPACE, "8, 25, 24,", "8, 32, 24,")))

  def test_a_page_hash_table_entry_of_more_than_16_words_is_rejected =
    assert_match(/17 is outside 1\.\.16 \(column entry_words\)/,
                 rejection(changing(PHT, "(layout_page_hash_table, 2,", "(layout_page_hash_table, 17,")))

  def test_a_negative_halting_map_status_is_rejected =
    assert_match(/-1 is outside 0\.\.7 \(column status\)/,
                 rejection(["layout_halting_map_status(layout_map_loads_reload_verify, 7).",
                            "layout_halting_map_status(layout_map_loads_reload_verify, -1)."]))

  def test_two_system_communication_words_of_one_name_are_rejected =
    assert_match(/layout_sys_com_word: 2 rows for name="%SYS-COM-AREA-ORIGIN-PNTR"/,
                 rejection(['"%SYS-COM-VALID-SIZE", 1, 1)', '"%SYS-COM-AREA-ORIGIN-PNTR", 1, 1)']))

  def test_two_memory_symbols_of_one_name_are_rejected =
    assert_match(/layout_memory_symbol: 2 rows for name="A-V-PAGE-TABLE-AREA"/,
                 rejection(setting(fact("layout_memory_symbol", '"A-PHT-INDEX-MASK"'), 1 => '"A-V-PAGE-TABLE-AREA"')))

  def test_one_hash_register_named_twice_is_rejected =
    assert_match(/layout_hash_register: 2 rows for .*name="A-PHT-INDEX-MASK"/,
                 rejection(changing(INDEX_LIMIT, "A-PHT-INDEX-LIMIT", "A-PHT-INDEX-MASK")))

  # ---- Extracted facts ----

  def test_a_default_of_a_layout_fact_is_rejected =
    assert_violates("no_default", adding('default(layout_scratch_pad, "a guess").',
                                         after: "status(layout_scratch_pad, derived)."))

  def test_a_default_of_a_source_is_rejected =
    assert_violates("no_default_source", adding('default(layout_scratch_pad_temps, "a guess").',
                                                after: 'source(layout_scratch_pad_temps, list, "SCRATCH-PAD-TEMPS").'))

  # ---- Address space ----

  def test_a_page_size_other_than_two_to_page_bits_is_rejected =
    assert_violates("page_size", changing(ADDRESS_SPACE, "256, 8,", "512, 8,"))

  def test_a_page_count_other_than_the_mapped_pages_is_rejected =
    assert_violates("page_count", changing(ADDRESS_SPACE, "65536)", "32768)"))

  def test_mapped_bits_at_page_bits_are_rejected =
    assert_violates("mapped_bits", changing(ADDRESS_SPACE, "25, 24,", "25, 8,"))

  def test_mapped_bits_reaching_the_pointer_are_rejected =
    assert_violates("mapped_below_pointer", changing(ADDRESS_SPACE, "25, 24,", "24, 24,"))

  def test_a_page_size_other_than_page_size_constant_is_rejected =
    assert_violates("page_size_constant", ['"PAGE-SIZE", 256)', '"PAGE-SIZE", 512)'])

  def test_a_virtual_page_field_short_of_mapped_bits_is_rejected =
    assert_violates("virtual_page_field",
                    changing("layout_byte_spec(layout_page_hash_fields_pht1_virtual_page_number, 8, 16).",
                             "16)", "15)"))

  def test_a_second_virtual_page_field_is_rejected =
    assert_violates("virtual_page_fields", ['"%PHT-DUMMY-VIRTUAL-ADDRESS"', '"%%PHT2-VIRTUAL-PAGE-NUMBER"'])

  # ---- Joins ----

  def test_a_part_under_a_key_its_owner_lacks_is_rejected =
    assert_violates("part_kind", ["layout_part(layout_areas, sizes,", "layout_part(layout_areas, temps,"])

  def test_a_value_nothing_holds_is_rejected =
    assert_violates("held",
                    deleting("layout_part(layout_page_hash_table, probe_stride, layout_page_hash_table_probe_stride)."))

  def test_a_missing_named_constant_is_rejected =
    assert_violates("named_constant", ['"SCRATCH-PAD-PARAMETER-OFFSET", 16)', '"SCRATCH-PAD-PARAMETER-BASE", 16)'])

  def test_a_missing_named_page_field_is_rejected =
    assert_violates("named_page_field",
                    setting(fact("layout_page_value", '"%%PHT2-MAP-STATUS-CODE"'), 2 => '"%%PHT2-MAP-STATUS-CODES"'))

  # ---- Areas ----

  def test_a_gap_in_the_area_numbers_is_rejected =
    assert_violates("area_numbers", ['layout_areas, 41, "FASL-TEMP-AREA")', 'layout_areas, 42, "FASL-TEMP-AREA")'])

  def test_an_area_up_to_last_fixed_not_fixed_is_rejected =
    assert_violates("area_fixed", deleting("layout_fixed_area(layout_areas_resident_symbol_area)."))

  def test_a_fixed_area_past_last_fixed_is_rejected =
    assert_violates("area_not_fixed",
                    adding("layout_fixed_area(layout_areas_working_storage_area).", after: WORKING_STORAGE_PAGES))

  def test_a_fixed_area_without_a_place_is_rejected = assert_violates("area_unplaced", deleting(RESIDENT_PLACE))

  def test_a_place_of_a_dynamic_area_is_rejected =
    assert_violates("area_placed", adding("layout_area_place(layout_areas_working_storage_area, 294912, 65536).",
                                          after: INIT_LIST_PLACE))

  def test_a_first_area_away_from_zero_is_rejected =
    assert_violates("area_first", setting(RESIDENT_PLACE, 1 => 256))

  def test_a_fixed_area_other_than_its_pages_is_rejected =
    assert_violates("area_pages", setting(SYS_COM_PLACE, 2 => 512))

  def test_a_last_fixed_area_short_of_its_pages_is_rejected =
    assert_violates("area_last_short", setting(INIT_LIST_PLACE, 2 => 32_768))

  def test_a_last_fixed_area_padded_by_a_quantum_is_rejected =
    assert_violates("area_last_padding", setting(INIT_LIST_PLACE, 2 => 73_728))

  def test_a_gap_between_fixed_areas_is_rejected =
    assert_violates("area_follows", setting(SYS_COM_PLACE, 1 => 512))

  def test_a_dynamic_origin_away_from_the_last_fixed_area_is_rejected =
    assert_violates("area_dynamic", setting(AREA_LAYOUT, 1 => number(AREA_LAYOUT, 1) + 16_384))

  def test_a_dynamic_origin_off_the_quantum_is_rejected =
    assert_violates("area_quantum", ['"%ADDRESS-SPACE-QUANTUM-SIZE", 16384)', '"%ADDRESS-SPACE-QUANTUM-SIZE", 16385)'])

  def test_an_area_layout_not_derived_from_the_area_list_is_rejected =
    assert_violates("area_list", deleting("derived_from(layout_area_layout, layout_area_layout_from2)."))

  # ---- System communication words ----

  def test_a_value_other_than_the_shifted_code_is_rejected =
    assert_violates("sys_com_value", changing(POINTER_WIDTH, "26, 26", "26, 27"))

  def test_a_code_off_the_assignment_delta_is_rejected =
    assert_violates("sys_com_code", changing(ASSIGNMENT, "0, 0, 1)", "0, 0, 2)"))

  def test_a_code_below_the_assignment_init_is_rejected =
    assert_violates("sys_com_init", changing(ASSIGNMENT, "0, 0, 1)", "0, 1, 1)"))

  def test_a_word_past_the_first_page_is_rejected =
    assert_violates("sys_com_page", changing(POINTER_WIDTH, "26, 26", "256, 256"))

  # ---- Scratch pad ----

  def test_a_scratch_word_of_a_list_outside_the_scratch_pad_is_rejected =
    assert_violates("scratch_list", [LAST_TEMP, 'layout_a_memory_arrays, "SPECIALS-IN-LAST-BLOCK-SLOW-ENTERED", 0)'])

  def test_a_gap_in_a_scratch_list_is_rejected = assert_violates("scratch_index", changing(LAST_TEMP, "5)", "6)"))

  def test_a_pointer_away_from_its_index_is_rejected =
    assert_violates("scratch_pointer",
                    changing("layout_scratch_offset(layout_scratch_pad_pointers_last_array_element_accessed, 4).",
                             "4)", "5)"))

  def test_a_parameter_away_from_its_offset_is_rejected =
    assert_violates("scratch_parameter",
                    changing("layout_scratch_offset(layout_scratch_pad_parameters_active_micro_code_entries, 25).",
                             "25)", "26)"))

  # ---- Byte specifiers ----

  def test_a_byte_value_other_than_its_ppss_is_rejected =
    assert_violates("byte_value", ['"%%REGION-MAP-BITS", 906)', '"%%REGION-MAP-BITS", 907)'])

  def test_a_byte_specifier_past_the_word_is_rejected =
    assert_violates("byte_in_word",
                    changing("layout_byte_spec(layout_region_bits_region_swapin_quantum, 0, 5).", "0, 5)", "30, 5)"),
                    changing(SWAPIN_QUANTUM, "5)", "1925)"))

  def test_a_microcode_field_past_the_word_is_rejected =
    assert_violates("field_in_word", changing('"PHT1-ALL-BUT-SWAP-STATUS-CODE", 3, 29)', "29)", "30)"))

  def test_a_cited_field_past_the_word_is_rejected =
    assert_violates("own_field_in_word",
                    changing("layout_field(layout_physical_page_data_gc_data, 16, 16).", "16, 16)", "16, 17)"))

  # ---- Region bits ----

  def test_a_gap_in_the_region_bit_order_is_rejected =
    assert_violates("region_order", changing(SWAPIN_QUANTUM_BIT, "21,", "22,"))

  def test_a_region_byte_specifier_not_named_region_is_rejected =
    assert_violates("region_byte_name", changing(SWAPIN_QUANTUM, "%%REGION-", "%%"))

  def test_a_region_value_not_named_region_is_rejected =
    assert_violates("region_value_name", ['"%REGION-SPACE-COPY"', '"%SPACE-COPY"'])

  # ---- Page hash table ----

  def test_a_field_past_the_entry_words_is_rejected =
    assert_violates("pht_word", ['"%%PHT2-PHYSICAL-PAGE-NUMBER"', '"%%PHT3-PHYSICAL-PAGE-NUMBER"'])

  # Three entry words, the cold load and probe stride kept consistent.
  def test_an_entry_word_no_field_lies_in_is_rejected =
    assert_violates("pht_words", changing(PHT, "2, 128,", "3, 192,"), changing(PROBE_STRIDE, "2)", "3)"))

  def test_a_microcode_field_at_another_position_is_rejected =
    assert_violates("microcode_byte", changing(AGE_MICROCODE, "3, 2)", "4, 2)"))

  def test_a_microcode_field_of_another_size_is_rejected =
    assert_violates("microcode_size", changing(AGE_MICROCODE, "3, 2)", "3, 3)"))

  def test_a_probe_stride_other_than_an_entry_is_rejected =
    assert_violates("probe_stride", changing(PROBE_STRIDE, "2)", "4)"))

  def test_cold_load_entries_other_than_its_pages_are_rejected =
    assert_violates("pht_cold_load", changing(PHT, "16384)", "8192)"))

  def test_a_lookup_ending_elsewhere_is_rejected = assert_violates("lookup_end", ['"first-invalid"', '"first-match"'])

  # ---- Page hash ----

  def test_a_hash_of_one_byte_field_is_rejected =
    assert_violates("hash_bytes", dropping("layout_page_hash_table_hash_byte_fields1"))

  def test_a_hash_without_its_constant_is_rejected =
    assert_violates("hash_constants", dropping("layout_page_hash_table_hash_constants0"))

  def test_a_hash_of_one_register_is_rejected = assert_violates("hash_registers", deleting(INDEX_LIMIT))

  def test_a_hash_register_the_table_lacks_is_rejected =
    assert_violates("hash_register", changing(INDEX_LIMIT, "LIMIT", "BOUND"))

  def test_a_hash_byte_field_without_size_is_rejected =
    assert_violates("hash_size", deleting("layout_hash_byte_size(layout_page_hash_table_hash_byte_fields0, 10)."))

  def test_a_hash_byte_field_of_two_sizes_is_rejected =
    assert_violates("hash_sizes", adding("layout_hash_byte_size(layout_page_hash_table_hash_byte_fields1, 21).",
                                         after: SIZE_LESS))

  def test_a_hash_width_other_than_the_pointer_is_rejected =
    assert_violates("hash_width", changing(SIZE_LESS, "Q-POINTER-WIDTH", "Q-DATA-TYPE-WIDTH"))

  def test_a_hash_byte_field_past_the_pointer_is_rejected =
    assert_violates("hash_in_pointer", changing(HASH_BYTE0, "0, 14)", "0, 16)"))

  def test_an_empty_hash_byte_field_is_rejected = assert_violates("hash_empty", changing(SIZE_LESS, "4)", "25)"))

  # ---- A-memory registers ----

  def test_a_gap_in_the_page_hash_table_registers_is_rejected =
    assert_violates("pht_register_order", changing(THIRD_PHT_REGISTER, "2,", "3,"))

  def test_a_gap_in_the_state_registers_is_rejected =
    assert_violates("state_register_order", ["layout_state_register(7,", "layout_state_register(8,"])

  def test_a_register_outside_a_memory_is_rejected =
    assert_violates("register_memory", changing(LOCALP, '"A-MEM"', '"M-MEM"'))

  def test_a_register_not_named_a_is_rejected =
    assert_violates("register_name", changing(LOCALP, '"A-LOCALP"', '"LOCALP"'))

  def test_a_register_past_the_a_memory_is_rejected =
    assert_violates("register_address", setting(LOCALP, 3 => 1024))

  # ---- Physical page data ----

  def test_frames_other_than_the_cold_load_pages_are_rejected =
    assert_violates("ppd_frames", changing(PPD, "8192, 2097152)", "4096, 1048576)"))

  def test_memory_other_than_the_frames_is_rejected =
    assert_violates("ppd_memory", changing(PPD, "8192, 2097152)", "8192, 1048576)"))

  def test_a_no_entry_other_than_pht_index_all_ones_is_rejected =
    assert_violates("ppd_no_entry",
                    changing("layout_value(layout_physical_page_data_no_entry, 65535).", "65535", "65534"))

  # ---- Map reload ----

  def test_map_bits_at_another_position_than_the_entry_bits_are_rejected =
    assert_violates("reload_position", changing(MAP_BITS, "14, 10", "13, 10"))

  def test_map_bits_of_another_size_than_the_entry_bits_are_rejected =
    assert_violates("reload_size", changing(MAP_BITS, "14, 10", "14, 9"))

  def test_a_map_word_off_bit_zero_is_rejected = assert_violates("reload_word", changing(RELOAD_WORD, "0, 24", "1, 24"))

  def test_a_map_word_short_of_the_map_bits_is_rejected =
    assert_violates("reload_covers", changing(RELOAD_WORD, "0, 24", "0, 23"))

  def test_a_verify_dispatch_halting_at_no_status_is_rejected =
    assert_violates("halting_some", [/^layout_halting_map_status\(.*\n/, ""])

  # Narrows the map status field to two bits, past which status 7 lies.
  def test_a_halting_status_the_map_status_field_cannot_hold_is_rejected =
    assert_violates("halting_status",
                    setting(fact("layout_byte_spec", "layout_page_hash_fields_pht2_map_status_code"), 2 => 2),
                    setting(PHT2_STATUS_VALUE, 3 => number(PHT2_STATUS_VALUE, 3) - 1),
                    setting(PHT2_STATUS_FIELD, 3 => 2))

  # ---- Address windows ----

  def test_a_window_off_a_page_is_rejected =
    assert_violates("window_aligned", setting(MULTIBUS, 4 => number(MULTIBUS, 4) + 128, 5 => number(MULTIBUS, 4) + 128))

  def test_a_window_in_the_paged_space_is_rejected =
    assert_violates("window_above_mapped", setting(MULTIBUS, 4 => 16_776_960, 5 => 16_776_960))

  def test_a_window_past_the_pointer_is_rejected =
    assert_violates("window_in_pointer", setting(MULTIBUS, 4 => 33_554_432, 5 => 33_554_432, 7 => 26))

  def test_a_window_other_than_its_literal_is_rejected =
    assert_violates("window_literal", setting(MULTIBUS, 5 => number(MULTIBUS, 4) + 1))

  def test_a_microcode_assign_other_than_its_window_is_rejected =
    assert_violates("window_microcode", setting(UNIBUS_MICROCODE, 2 => number(UNIBUS_MICROCODE, 2) + 256))

  def test_an_internal_assign_other_than_its_window_below_mapped_bits_is_rejected =
    assert_violates("window_internal", setting(UNIBUS_INTERNAL, 2 => number(UNIBUS_INTERNAL, 2) + 256))

  def test_a_routed_window_without_internal_assign_is_rejected =
    assert_violates("window_no_internal",
                    deleting("layout_part(layout_address_windows_unibus_virtual_address, internal, " \
                             "layout_address_windows_unibus_virtual_address_internal)."))

  def test_an_internal_assign_of_an_unrouted_window_is_rejected =
    assert_violates("window_internal_alone",
                    deleting("layout_part(layout_address_windows_unibus_virtual_address, microcode, " \
                             "layout_address_windows_unibus_virtual_address_microcode)."))

  # Moves the IO space window, with its ASSIGNs, onto the Unibus window.
  def test_two_routed_windows_at_one_address_are_rejected =
    assert_violates("window_shared",
                    setting(IO_SPACE, 4 => number(UNIBUS, 4), 5 => number(UNIBUS, 5)),
                    setting(IO_SPACE_MICROCODE, 2 => number(UNIBUS_MICROCODE, 2)),
                    setting(IO_SPACE_INTERNAL, 2 => number(UNIBUS_INTERNAL, 2)))

  def test_an_unrouted_window_at_its_own_address_is_rejected =
    assert_violates("window_unrouted", setting(MULTIBUS, 4 => 33_292_544, 5 => 33_292_544))

  def test_windows_none_routed_are_rejected =
    assert_violates("windows_routed", [/^layout_part\(layout_address_windows_\w+, microcode, .*\n/, ""])

  # ---- Lowest direct address ----

  def test_a_lowest_direct_address_other_than_the_paged_limit_is_rejected =
    assert_violates("lowest_direct", setting(LOWEST_DIRECT, 1 => number(LOWEST_DIRECT, 1) + 256))

  def test_a_lowest_direct_form_naming_another_value_is_rejected =
    assert_violates("lowest_direct_form", ['name, "INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS")',
                                           'name, "INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS")'])

  # ---- Conflicts ----

  # The rows the extractor writes when two sources disagree
  # (test_profile_layout.rb): the fact is unverified and conflicts with the
  # other source. An area layout the builder places elsewhere loads; a page
  # value, a window or a probe stride that disagrees with the microcode or
  # the entry size is refused by the rule it breaks, unverified or not.
  def test_an_area_layout_in_conflict_with_the_builder_loads
    model = loaded(changing("status(layout_area_layout, derived).", "derived", "unverified"),
                   appending('source(layout_area_layout_conflict0, name, "SYSTEM-COMMUNICATION-AREA").',
                             'cite_line(layout_area_layout_conflict0, "sys/cold/qcom.lisp", 221).',
                             "layout_source_value(layout_area_layout_conflict0, 17).",
                             "conflicts_with(layout_area_layout, layout_area_layout_conflict0)."))
    assert_equal [{ fact: :layout_area_layout, other: :layout_area_layout_conflict0 }],
                 model.metadata.fetch("conflicts_with")
    assert_equal [{ source: :layout_area_layout_conflict0, value: 17 }], model.metadata.fetch("layout_source_value")
  end

  # These cases call assert_refused, not assert_violates: each constraint
  # has its one assert_violates case above (test_every_constraint_has_a_case).
  def test_a_page_value_in_conflict_with_the_microcode_is_still_refused
    pht1 = "layout_page_hash_fields_pht1_virtual_page_number"
    microcode = fact("layout_microcode_field", '"PHT1-VIRTUAL-PAGE-NUMBER"')
    assert_refused("microcode_byte", conflict: [disputed(pht1, "#{pht1}_microcode")],
                                     value: setting(microcode, 2 => number(microcode, 2) + 1))
  end

  def test_a_window_in_conflict_with_the_microcode_is_still_refused
    window = "layout_address_windows_unibus_virtual_address"
    assert_refused("window_internal", conflict: [disputed(window, "#{window}_internal")],
                                      value: setting(UNIBUS_INTERNAL, 2 => number(UNIBUS_INTERNAL, 2) + 1))
  end

  def test_a_probe_stride_in_conflict_with_the_entry_size_is_still_refused
    conflict = [changing("status(layout_page_hash_table, derived).", "derived", "unverified"),
                appending("conflicts_with(layout_page_hash_table, layout_page_hash_table_probe_stride).")]
    assert_refused("probe_stride", conflict:, value: changing(PROBE_STRIDE, "2)", "3)"))
  end

  # The conflict rows load by themselves; with the value edit too, the
  # load is refused by label's constraint alone.
  def assert_refused(label, conflict:, value:)
    loaded(*conflict)
    assert_equal [label], rejection(*conflict, value).scan(/constraint (\w+) violated/).flatten.uniq
  end

  # ---- Coverage ----

  def test_every_constraint_has_a_case
    labels = RULES.scan(/^(\w+) ::/).flatten.sort
    cases = File.read(__FILE__).scan(/assert_violates\("(\w+)"/).flatten.sort
    assert_equal labels, cases.uniq, "a constraint without a case, or a case of no constraint"
    assert_equal cases.uniq, cases, "a constraint with two cases"
  end
end
