# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/layout"
require_relative "strata_declarations"

# The checks Strata makes of the layout table: each constraint of
# strata/rules/layout.dl and strata/rules/extracted.dl has an edit of the
# checked table that draws it, and each declaration check (an interval, a
# domain, a lone, one or some key) of every relation those files declare
# and layout.dl states has one too (StrataDeclarations;
# docs/profile-datalog.md section 7). An edit is made in memory to the
# one database the facts files give, and the test names the complete list
# of findings the edited database has (StrataFindings says what that list
# cannot show). The constraints and declarations of
# strata/rules/metadata.dl have theirs in test_device_rules.rb.
class TestLayoutRules < Minitest::Test
  include StrataDeclarations

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Layout.program(PROFILE)
  TABLE = LM::Layout.database(PROFILE, program: PROGRAM)
  # The table's rules and the extracted-table rules only this table's
  # cases exercise.
  RULES = %w[layout.dl extracted.dl].map { File.read(File.join(PROFILE, "strata", "rules", _1)) }.join.freeze
  UNIBUS_WINDOW = :layout_address_windows_unibus_virtual_address
  # The source an area layout the builder places elsewhere conflicts with.
  AREA_CONFLICT = :layout_area_layout_conflict0
  # A path in no release, so no document of documents.dl names it.
  UNCITED = "sys/test/not-a-release-file.lisp"

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads
    model = LM::Layout.load(PROFILE, database: TABLE)
    assert_equal 256, model.address_space.page_size
    assert_equal 42, model.areas.entries.size
    assert_equal 294_912, model.area_layout.dynamic_origin
  end

  # The table states the archive it was read from as extracted_from, and
  # documents.dl states the archive.
  def test_the_facts_state_their_archive_as_extracted_from
    assert_equal [], PROGRAM.database(files: [File.join(PROFILE, "strata", "layout.dl")]).rows(:archive).to_a
    assert_equal TABLE.rows(:archive).map(&:to_h), TABLE.rows(:extracted_from).map(&:to_h)
  end

  # A cited relation the rules leave out of fact would escape cited and
  # every rule over fact; the loader refuses its rows.
  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::Layout.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end

  # ---- Declarations ----

  def test_a_table_without_its_address_space_is_rejected =
    assert_finds [[:missing, :layout_address_space, {}]], TABLE.without(address_space)

  def test_a_table_without_its_page_hash_table_is_rejected =
    assert_finds [[:missing, :layout_page_hash_table, {}]], TABLE.without(pht)

  def test_an_area_list_without_last_fixed_is_rejected =
    assert_finds [[:missing, :layout_last_fixed, {}]],
                 TABLE.without(stated(:layout_part, owner: :layout_areas, key: :last_fixed))

  def test_a_page_bits_outside_its_range_is_rejected =
    assert_finds [[:misfit, :layout_address_space, :page_bits]], changed(address_space, page_bits: 17)

  def test_pages_of_an_area_the_list_lacks_are_rejected =
    assert_finds [[:dangling, :layout_area_pages, :area]], changed(working_storage_pages, area: :layout_areas_bogus)

  def test_two_constants_of_one_name_are_rejected =
    assert_finds [[:duplicate, :layout_constant, { name: "PAGE-SIZE" }]],
                 changed(constant("SIZE-OF-AREA-ARRAYS"), name: "PAGE-SIZE")

  def test_two_areas_of_one_number_are_rejected =
    assert_finds [[:duplicate, :layout_area, { number: 5 }]], changed(area("REGION-BITS"), number: 5)

  def test_two_areas_of_one_name_are_rejected =
    assert_finds [[:duplicate, :layout_area, { name: "REGION-LENGTH" }]], changed(area("REGION-BITS"), name: "REGION-LENGTH")

  def test_two_system_communication_words_of_one_code_are_rejected =
    assert_finds [[:duplicate, :layout_sys_com_word, { code: 25 }]], changed(pointer_width, code: 25, value: 25)

  def test_two_scratch_words_at_one_index_are_rejected =
    assert_finds [[:duplicate, :layout_scratch_word, { list: :layout_scratch_pad_temps, index: 4 }]],
                 changed(last_temp, index: 4)

  def test_two_region_bits_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :layout_region_bit, { ordinal: 20 }]], changed(swapin_quantum, ordinal: 20)

  def test_two_page_values_of_one_name_are_rejected =
    assert_finds [[:duplicate, :layout_page_value, { name: "%PHT-SWAP-STATUS-NORMAL" }]],
                 changed(page_value("%PHT-SWAP-STATUS-FLUSHABLE"), name: "%PHT-SWAP-STATUS-NORMAL")

  def test_two_hash_byte_fields_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :layout_hash_byte, { page_hash: :layout_page_hash_table_hash, ordinal: 1 }]],
                 changed(hash_byte0, ordinal: 1)

  def test_two_registers_at_one_address_are_rejected =
    assert_finds [[:duplicate, :layout_memory_symbol, { value: index_limit_symbol.value }]],
                 changed(localp, value: index_limit_symbol.value)

  def test_two_page_hash_table_registers_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :layout_pht_register, { table: :layout_page_hash_table, ordinal: 1 }]],
                 changed(third_pht_register, ordinal: 1)

  def test_two_state_registers_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :layout_state_register, { ordinal: 6 }]],
                 changed(stated(:layout_state_register, ordinal: 7), ordinal: 6)

  def test_two_windows_of_one_name_are_rejected =
    assert_finds [[:duplicate, :layout_window, { window: :unibus }]], changed(multibus, window: :unibus)

  def test_two_parts_under_one_key_are_rejected =
    assert_finds [[:duplicate, :layout_part, { owner: :layout_areas, key: :sizes }]], changed(region_sizes, key: :sizes)

  def test_one_fact_the_part_of_two_owners_is_rejected =
    assert_finds [[:duplicate, :layout_part, { part: :layout_areas_sizes }]],
                 changed(region_sizes, part: :layout_areas_sizes)

  def test_a_pointer_wider_than_31_bits_is_rejected =
    assert_finds [[:misfit, :layout_address_space, :pointer_bits]], changed(address_space, pointer_bits: 32)

  def test_a_page_hash_table_entry_of_more_than_16_words_is_rejected =
    assert_finds [[:misfit, :layout_page_hash_table, :entry_words]], changed(pht, entry_words: 17)

  def test_a_negative_halting_map_status_is_rejected =
    assert_finds [[:misfit, :layout_halting_map_status, :status]],
                 changed(stated(:layout_halting_map_status, status: 7), status: -1)

  def test_two_system_communication_words_of_one_name_are_rejected =
    assert_finds [[:duplicate, :layout_sys_com_word, { name: "%SYS-COM-AREA-ORIGIN-PNTR" }]],
                 changed(stated(:layout_sys_com_word, name: "%SYS-COM-VALID-SIZE"), name: "%SYS-COM-AREA-ORIGIN-PNTR")

  def test_two_memory_symbols_of_one_name_are_rejected =
    assert_finds [[:duplicate, :layout_memory_symbol, { name: "A-V-PAGE-TABLE-AREA" }]],
                 changed(memory_symbol("A-PHT-INDEX-MASK"), name: "A-V-PAGE-TABLE-AREA")

  def test_one_hash_register_named_twice_is_rejected =
    assert_finds [[:duplicate, :layout_hash_register, { page_hash: :layout_page_hash_table_hash, name: "A-PHT-INDEX-MASK" }]],
                 changed(index_limit, name: "A-PHT-INDEX-MASK")

  # ---- Extracted facts ----

  def test_a_table_from_another_archive_is_rejected =
    assert_finds [:foreign_archive], changed(TABLE.fetch(:extracted_from), sha256: "0" * 64)

  # A conflict on a fact that is not unverified: the table's derived.
  def test_a_conflict_of_a_fact_not_unverified_is_rejected =
    assert_finds [:conflicted],
                 TABLE.with(fresh(:conflicts_with, fact: :layout_page_hash_table, other: :layout_page_hash_table_probe_stride))

  # Only a derived fact rests on the facts it derives from; any other
  # fact cites its own source.
  def test_a_source_without_a_citation_is_rejected = assert_finds [:cited], TABLE.without(source_cite)

  def test_an_uncited_fact_that_is_not_derived_is_rejected =
    assert_finds [:cited], TABLE.without(source_cite)
                                .with(fresh(:derived_from, fact: source_cite.fact, source: :layout_page_hash_table_from0))

  # A derived fact whose only source is itself rests on no citation.
  def test_a_derivation_that_only_loops_is_rejected =
    assert_finds [:cited], TABLE.without(*TABLE.rows(:derived_from, fact: :layout_page_hash_table))
                                .with(fresh(:derived_from, fact: :layout_page_hash_table, source: :layout_page_hash_table))

  # The map reload cites a line of its own, so without its sources it is
  # still cited.
  def test_a_derived_fact_without_its_sources_is_rejected =
    assert_finds [:derived_sources], TABLE.without(*TABLE.rows(:derived_from, fact: :layout_map_loads_reload))

  # A cited file no line cites, so only its own checks apply.
  def test_a_cited_file_outside_sys_is_rejected =
    assert_finds [:release_path], TABLE.with(fresh(:cited_file, file: "src/cold/qcom.lisp", sha256: "b" * 64))

  # Longer, not shorter: a short digest also fails digest_hex, since
  # position 64 holds no hex digit.
  def test_a_long_digest_is_rejected =
    assert_finds [:digest_length], TABLE.with(fresh(:cited_file, file: UNCITED, sha256: "b" * 65))

  # A short digest draws both checks: position 64 holds no hex digit.
  def test_a_short_digest_is_rejected =
    assert_finds %i[digest_length digest_hex], TABLE.with(fresh(:cited_file, file: UNCITED, sha256: "b" * 63))

  def test_a_digest_with_a_byte_that_is_not_lowercase_hex_is_rejected =
    assert_finds [:digest_hex], TABLE.with(fresh(:cited_file, file: UNCITED, sha256: "B#{"b" * 63}"))

  # A file has one digest, whichever of documents.dl and the table names it.
  def test_a_cited_file_whose_digest_differs_from_its_documents_is_rejected =
    assert_finds [[:duplicate, :digested, { file: "sys/doc/cadr.text" }]],
                 TABLE.with(fresh(:cited_file, file: "sys/doc/cadr.text", sha256: "c" * 64))

  def test_a_blank_source_name_is_rejected = assert_finds [:blank], changed(first_source, name: "")

  def test_a_source_name_with_a_leading_blank_is_rejected =
    assert_finds [:blank_start], changed(first_source, name: " #{first_source.name}")

  def test_a_default_of_a_layout_fact_is_rejected =
    assert_finds [:no_default], TABLE.with(fresh(:default, fact: :layout_scratch_pad, text: "a guess"))

  def test_a_default_of_a_source_is_rejected =
    assert_finds [:no_default_source], TABLE.with(fresh(:default, fact: :layout_scratch_pad_temps, text: "a guess"))

  # ---- Address space ----

  # Every size counted in pages follows the page size.
  def test_a_page_size_other_than_two_to_page_bits_is_rejected =
    assert_finds %i[page_size page_size_constant pht_cold_load ppd_frames ppd_memory], changed(address_space, page_size: 512)

  def test_a_page_count_other_than_the_mapped_pages_is_rejected =
    assert_finds [:page_count], changed(address_space, pages: 32_768)

  # mapped_bits sizes the page count, the virtual page field and the
  # space below the direct windows.
  def test_mapped_bits_at_page_bits_are_rejected =
    assert_finds [:page_count, :mapped_bits, :virtual_page_field, *[:window_internal] * 3, :lowest_direct],
                 changed(address_space, mapped_bits: 8)

  # The routed windows lie between the mapped space and the pointer's top.
  def test_mapped_bits_reaching_the_pointer_are_rejected =
    assert_finds [:mapped_below_pointer, *[:window_in_pointer] * 3], changed(address_space, pointer_bits: 24)

  # Every fixed area's words are its pages of PAGE-SIZE.
  def test_a_page_size_other_than_page_size_constant_is_rejected =
    assert_finds [:page_size_constant, *[:area_pages] * 31, :area_last_short], changed(constant("PAGE-SIZE"), value: 512)

  # The field's PPSS value and its microcode counterpart narrowed with it.
  def test_a_virtual_page_field_short_of_mapped_bits_is_rejected
    field = page_value("%%PHT1-VIRTUAL-PAGE-NUMBER")
    assert_finds [:virtual_page_field],
                 edited([stated(:layout_byte_spec, entry: field.id), { size: 15 }], [field, { value: field.value - 1 }],
                        [microcode_field("PHT1-VIRTUAL-PAGE-NUMBER"), { size: 15 }])
  end

  def test_a_second_virtual_page_field_is_rejected =
    assert_finds [:virtual_page_fields], changed(page_value("%PHT-DUMMY-VIRTUAL-ADDRESS"), name: "%%PHT2-VIRTUAL-PAGE-NUMBER")

  # ---- Joins ----

  def test_a_part_under_a_key_its_owner_lacks_is_rejected =
    assert_finds [:part_kind], changed(stated(:layout_part, owner: :layout_areas, key: :sizes), key: :temps)

  def test_a_value_nothing_holds_is_rejected =
    assert_finds [:held], TABLE.without(stated(:layout_part, owner: :layout_page_hash_table, key: :probe_stride))

  def test_a_missing_named_constant_is_rejected =
    assert_finds [:named_constant], changed(constant("SCRATCH-PAD-PARAMETER-OFFSET"), name: "SCRATCH-PAD-PARAMETER-BASE")

  def test_a_missing_named_page_field_is_rejected =
    assert_finds [:named_page_field], changed(page_value("%%PHT2-MAP-STATUS-CODE"), name: "%%PHT2-MAP-STATUS-CODES")

  # ---- Areas ----

  def test_a_gap_in_the_area_numbers_is_rejected = assert_finds [:area_numbers], changed(area("FASL-TEMP-AREA"), number: 42)

  # The area's place goes with it, as a dynamic area has none.
  def test_an_area_up_to_last_fixed_not_fixed_is_rejected =
    assert_finds [:area_fixed],
                 TABLE.without(stated(:layout_fixed_area, area: :layout_areas_resident_symbol_area), resident_place)

  # A fixed area is placed, and this one has no place.
  def test_a_fixed_area_past_last_fixed_is_rejected =
    assert_finds %i[area_not_fixed area_unplaced], TABLE.with(fresh(:layout_fixed_area, area: :layout_areas_working_storage_area))

  def test_a_fixed_area_without_a_place_is_rejected = assert_finds [:area_unplaced], TABLE.without(resident_place)

  def test_a_place_of_a_dynamic_area_is_rejected =
    assert_finds [:area_placed],
                 TABLE.with(fresh(:layout_area_place, area: :layout_areas_working_storage_area, origin: 294_912,
                                                      words: 65_536))

  # The next area no longer follows it.
  def test_a_first_area_away_from_zero_is_rejected =
    assert_finds %i[area_first area_follows], changed(resident_place, origin: 256)

  # The next area no longer follows it.
  def test_a_fixed_area_other_than_its_pages_is_rejected =
    assert_finds %i[area_pages area_follows], changed(sys_com_place, words: 512)

  # The dynamic origin moved with the area's end, onto another quantum.
  def test_a_last_fixed_area_short_of_its_pages_is_rejected =
    assert_finds [:area_last_short], edited([init_list_place, { words: 49_152 }], [area_layout, { dynamic_origin: 278_528 }])

  def test_a_last_fixed_area_padded_by_a_quantum_is_rejected =
    assert_finds [:area_last_padding],
                 edited([init_list_place, { words: 81_920 }], [area_layout, { dynamic_origin: 311_296 }])

  # Once after the area before it and once before the area after it.
  def test_a_gap_between_fixed_areas_is_rejected =
    assert_finds %i[area_follows area_follows], changed(sys_com_place, origin: 512)

  def test_a_dynamic_origin_away_from_the_last_fixed_area_is_rejected =
    assert_finds [:area_dynamic], changed(area_layout, dynamic_origin: area_layout.dynamic_origin + 16_384)

  def test_a_dynamic_origin_off_the_quantum_is_rejected =
    assert_finds [:area_quantum], changed(constant("%ADDRESS-SPACE-QUANTUM-SIZE"), value: 16_385)

  def test_an_area_layout_not_derived_from_the_area_list_is_rejected =
    assert_finds [:area_list],
                 TABLE.without(stated(:derived_from, fact: :layout_area_layout, source: :layout_area_layout_from2))

  # ---- System communication words ----

  def test_a_value_other_than_the_shifted_code_is_rejected = assert_finds [:sys_com_value], changed(pointer_width, value: 27)

  # Once for each word of an odd code.
  def test_a_code_off_the_assignment_delta_is_rejected =
    assert_finds [:sys_com_code] * 13, changed(assignment, delta: 2)

  def test_a_code_below_the_assignment_init_is_rejected = assert_finds [:sys_com_init], changed(assignment, init: 1)

  def test_a_word_past_the_first_page_is_rejected =
    assert_finds [:sys_com_page], changed(pointer_width, code: 256, value: 256)

  # ---- Scratch pad ----

  def test_a_scratch_word_of_a_list_outside_the_scratch_pad_is_rejected =
    assert_finds [:scratch_list], changed(last_temp, list: :layout_a_memory_arrays, index: 0)

  def test_a_gap_in_a_scratch_list_is_rejected = assert_finds [:scratch_index], changed(last_temp, index: 6)

  def test_a_pointer_away_from_its_index_is_rejected =
    assert_finds [:scratch_pointer],
                 changed(scratch_offset(:layout_scratch_pad_pointers_last_array_element_accessed), offset: 5)

  def test_a_parameter_away_from_its_offset_is_rejected =
    assert_finds [:scratch_parameter],
                 changed(scratch_offset(:layout_scratch_pad_parameters_active_micro_code_entries), offset: 26)

  # ---- Byte specifiers ----

  def test_a_byte_value_other_than_its_ppss_is_rejected =
    assert_finds [:byte_value], changed(region_bit("%%REGION-MAP-BITS"), value: 907)

  def test_a_byte_specifier_past_the_word_is_rejected =
    assert_finds [:byte_in_word],
                 edited([stated(:layout_byte_spec, entry: :layout_region_bits_region_swapin_quantum), { position: 30 }],
                        [swapin_quantum, { value: 1925 }])

  def test_a_microcode_field_past_the_word_is_rejected =
    assert_finds [:field_in_word], changed(microcode_field("PHT1-ALL-BUT-SWAP-STATUS-CODE"), size: 30)

  def test_a_cited_field_past_the_word_is_rejected =
    assert_finds [:own_field_in_word], changed(stated(:layout_field, id: :layout_physical_page_data_gc_data), size: 17)

  # ---- Region bits ----

  def test_a_gap_in_the_region_bit_order_is_rejected = assert_finds [:region_order], changed(swapin_quantum, ordinal: 22)

  def test_a_region_byte_specifier_not_named_region_is_rejected =
    assert_finds [:region_byte_name], changed(swapin_quantum, name: "%%SWAPIN-QUANTUM")

  def test_a_region_value_not_named_region_is_rejected =
    assert_finds [:region_value_name], changed(region_bit("%REGION-SPACE-COPY"), name: "%SPACE-COPY")

  # ---- Page hash table ----

  # Word 3 is a word some field lies in, so there are three.
  def test_a_field_past_the_entry_words_is_rejected =
    assert_finds %i[pht_word pht_words], changed(page_value("%%PHT2-PHYSICAL-PAGE-NUMBER"), name: "%%PHT3-PHYSICAL-PAGE-NUMBER")

  # Three entry words, the cold load and probe stride kept consistent.
  def test_an_entry_word_no_field_lies_in_is_rejected =
    assert_finds [:pht_words], edited([pht, { entry_words: 3, cold_load_pages: 192 }], [probe_stride, { value: 3 }])

  def test_a_microcode_field_at_another_position_is_rejected =
    assert_finds [:microcode_byte], changed(age_microcode, position: 4)

  def test_a_microcode_field_of_another_size_is_rejected = assert_finds [:microcode_size], changed(age_microcode, size: 3)

  def test_a_probe_stride_other_than_an_entry_is_rejected = assert_finds [:probe_stride], changed(probe_stride, value: 4)

  def test_cold_load_entries_other_than_its_pages_are_rejected =
    assert_finds [:pht_cold_load], changed(pht, cold_load_entries: 8192)

  def test_a_lookup_ending_elsewhere_is_rejected =
    assert_finds [:lookup_end], changed(TABLE.fetch(:layout_lookup_end), ending: "first-match")

  # ---- Page hash ----

  def test_a_hash_of_one_byte_field_is_rejected =
    assert_finds [:hash_bytes], dropping(:layout_page_hash_table_hash_byte_fields1)

  def test_a_hash_without_its_constant_is_rejected =
    assert_finds [:hash_constants], dropping(:layout_page_hash_table_hash_constants0)

  def test_a_hash_of_one_register_is_rejected = assert_finds [:hash_registers], TABLE.without(index_limit)

  def test_a_hash_register_the_table_lacks_is_rejected =
    assert_finds [:hash_register], changed(index_limit, name: "A-PHT-INDEX-BOUND")

  def test_a_hash_byte_field_without_size_is_rejected =
    assert_finds [:hash_size], TABLE.without(stated(:layout_hash_byte_size, byte: :layout_page_hash_table_hash_byte_fields0))

  def test_a_hash_byte_field_of_two_sizes_is_rejected =
    assert_finds [:hash_sizes],
                 TABLE.with(fresh(:layout_hash_byte_size, byte: :layout_page_hash_table_hash_byte_fields1, size: 21))

  def test_a_hash_width_other_than_the_pointer_is_rejected =
    assert_finds [:hash_width], changed(size_less, name: "Q-DATA-TYPE-WIDTH")

  def test_a_hash_byte_field_past_the_pointer_is_rejected =
    assert_finds [:hash_in_pointer], changed(hash_byte0, position: 16)

  def test_an_empty_hash_byte_field_is_rejected = assert_finds [:hash_empty], changed(size_less, minus: 25)

  # ---- A-memory registers ----

  def test_a_gap_in_the_page_hash_table_registers_is_rejected =
    assert_finds [:pht_register_order], changed(third_pht_register, ordinal: 3)

  def test_a_gap_in_the_state_registers_is_rejected =
    assert_finds [:state_register_order], changed(stated(:layout_state_register, ordinal: 7), ordinal: 8)

  def test_a_register_outside_a_memory_is_rejected = assert_finds [:register_memory], changed(localp, memory: "M-MEM")

  def test_a_register_not_named_a_is_rejected = assert_finds [:register_name], changed(localp, name: "LOCALP")

  def test_a_register_past_the_a_memory_is_rejected = assert_finds [:register_address], changed(localp, value: 1024)

  # ---- Physical page data ----

  def test_frames_other_than_the_cold_load_pages_are_rejected =
    assert_finds [:ppd_frames], changed(ppd, cold_load_frames: 4096, cold_load_memory_words: 1_048_576)

  def test_memory_other_than_the_frames_is_rejected =
    assert_finds [:ppd_memory], changed(ppd, cold_load_memory_words: 1_048_576)

  def test_a_no_entry_other_than_pht_index_all_ones_is_rejected =
    assert_finds [:ppd_no_entry], changed(stated(:layout_value, id: :layout_physical_page_data_no_entry), value: 65_534)

  # ---- Map reload ----

  def test_map_bits_at_another_position_than_the_entry_bits_are_rejected =
    assert_finds [:reload_position], changed(map_bits, position: 13)

  def test_map_bits_of_another_size_than_the_entry_bits_are_rejected =
    assert_finds [:reload_size], changed(map_bits, size: 9)

  def test_a_map_word_off_bit_zero_is_rejected = assert_finds [:reload_word], changed(reload_word, position: 1)

  def test_a_map_word_short_of_the_map_bits_is_rejected = assert_finds [:reload_covers], changed(reload_word, size: 23)

  def test_a_verify_dispatch_halting_at_no_status_is_rejected =
    assert_finds [:halting_some], TABLE.without(*TABLE.rows(:layout_halting_map_status))

  # Narrows the map status field to two bits, past which status 7 lies.
  def test_a_halting_status_the_map_status_field_cannot_hold_is_rejected
    status = page_value("%%PHT2-MAP-STATUS-CODE")
    assert_finds [:halting_status],
                 edited([stated(:layout_byte_spec, entry: status.id), { size: 2 }], [status, { value: status.value - 1 }],
                        [microcode_field("PHT2-MAP-STATUS-CODE"), { size: 2 }])
  end

  # ---- Address windows ----

  # An unrouted window moved anywhere leaves the routed addresses.
  def test_a_window_off_a_page_is_rejected =
    assert_finds %i[window_aligned window_unrouted], changed(multibus, address: multibus.address + 128, literal: multibus.address + 128)

  def test_a_window_in_the_paged_space_is_rejected =
    assert_finds %i[window_above_mapped window_unrouted], changed(multibus, address: 16_776_960, literal: 16_776_960)

  def test_a_window_past_the_pointer_is_rejected =
    assert_finds %i[window_in_pointer window_unrouted], changed(multibus, address: 33_554_432, literal: 33_554_432, size: 26)

  def test_a_window_other_than_its_literal_is_rejected =
    assert_finds [:window_literal], changed(multibus, literal: multibus.address + 1)

  def test_a_microcode_assign_other_than_its_window_is_rejected =
    assert_finds [:window_microcode], changed(unibus_microcode, value: unibus_microcode.value + 256)

  def test_an_internal_assign_other_than_its_window_below_mapped_bits_is_rejected =
    assert_finds [:window_internal], changed(unibus_internal, value: unibus_internal.value + 256)

  # The ASSIGN goes with its part, so nothing is left unheld.
  def test_a_routed_window_without_internal_assign_is_rejected =
    assert_finds [:window_no_internal], dropping(:"#{UNIBUS_WINDOW}_internal",
                                                 database: TABLE.without(window_part(:internal)))

  # The ASSIGN goes with its part; the window, unrouted, and the window
  # that shares its address leave the routed addresses.
  def test_an_internal_assign_of_an_unrouted_window_is_rejected =
    assert_finds %i[window_internal_alone window_unrouted window_unrouted],
                 dropping(:"#{UNIBUS_WINDOW}_microcode", database: TABLE.without(window_part(:microcode)))

  # Moves the IO space window, with its ASSIGNs, onto the Unibus window:
  # the pair is found once each way round.
  def test_two_routed_windows_at_one_address_are_rejected
    unibus = window("UNIBUS-VIRTUAL-ADDRESS")
    assert_finds %i[window_shared window_shared],
                 edited([window("IO-SPACE-VIRTUAL-ADDRESS"), { address: unibus.address, literal: unibus.literal }],
                        [assign("LOWEST-IO-SPACE-VIRTUAL-ADDRESS"), { value: unibus_microcode.value }],
                        [assign("INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS"), { value: unibus_internal.value }])
  end

  def test_an_unrouted_window_at_its_own_address_is_rejected =
    assert_finds [:window_unrouted], changed(multibus, address: 33_292_544, literal: 33_292_544)

  # Every window's ASSIGNs go with their parts, so nothing is left unheld,
  # each window is unrouted, and the lowest direct form names no ASSIGN.
  def test_windows_none_routed_are_rejected
    windows = TABLE.rows(:layout_window).map(&:id)
    parts = TABLE.rows(:layout_part).select { windows.include?(_1.owner) && %i[microcode internal].include?(_1.key) }
    assert_finds [*[:window_unrouted] * windows.size, :windows_routed, :lowest_direct_form],
                 dropping(*parts.map(&:part), database: TABLE.without(*parts))
  end

  # ---- Lowest direct address ----

  # The initial value is also the value of the ASSIGN its form names.
  def test_a_lowest_direct_address_other_than_the_paged_limit_is_rejected =
    assert_finds %i[lowest_direct lowest_direct_form], changed(lowest_direct, initial: lowest_direct.initial + 256)

  def test_a_lowest_direct_form_naming_another_value_is_rejected =
    assert_finds [:lowest_direct_form],
                 changed(stated(:source, kind: :name, name: "INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS"),
                         name: "INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS")

  # ---- Conflicts ----

  # The rows the extractor writes when two sources disagree
  # (test_profile_layout.rb): the fact is unverified and conflicts with the
  # other source. An area layout the builder places elsewhere loads; a page
  # value, a window or a probe stride that disagrees with the microcode or
  # the entry size is refused by the rule it breaks, unverified or not.
  def test_an_area_layout_in_conflict_with_the_builder_loads
    model = LM::Layout.load(PROFILE, database: area_layout_conflict)
    assert_equal [{ fact: :layout_area_layout, other: AREA_CONFLICT }], model.metadata.fetch("conflicts_with")
    assert_equal [{ source: AREA_CONFLICT, value: 17 }], model.metadata.fetch("layout_source_value")
  end

  def test_a_page_value_in_conflict_with_the_microcode_is_still_refused
    pht1 = :layout_page_hash_fields_pht1_virtual_page_number
    microcode = microcode_field("PHT1-VIRTUAL-PAGE-NUMBER")
    assert_refused :microcode_byte, disputed(pht1, :"#{pht1}_microcode"),
                   [microcode, { position: microcode.position + 1 }]
  end

  def test_a_window_in_conflict_with_the_microcode_is_still_refused =
    assert_refused :window_internal, disputed(UNIBUS_WINDOW, :"#{UNIBUS_WINDOW}_internal"),
                   [unibus_internal, { value: unibus_internal.value + 1 }]

  def test_a_probe_stride_in_conflict_with_the_entry_size_is_still_refused
    conflict = edited([stated(:status, fact: :layout_page_hash_table), { status: :unverified }])
               .with(fresh(:conflicts_with, fact: :layout_page_hash_table, other: :layout_page_hash_table_probe_stride))
    assert_refused :probe_stride, conflict, [probe_stride, { value: 3 }]
  end

  # ---- Coverage ----

  # Every constraint is named in the expected findings of some case: the
  # first argument of an assert_finds, which is written on its line.
  def test_every_constraint_has_a_case
    expected = File.read(__FILE__).scan(/assert_finds (\S.*)$/).flatten.map { first_argument(_1) }
    named = expected.flat_map { [*_1.scan(/(?<![\w:]):(\w+)/).flatten, *_1.scan(/%i\[([^\]]*)\]/).flatten.flat_map(&:split)] }
    labels = RULES.scan(/^forbid (\w+)/).flatten
    refute_empty labels
    assert_equal [], labels - named, "a constraint without a case"
  end

  private

  # The text of a call's first argument: text up to its first comma
  # outside brackets.
  def first_argument(text)
    depth = 0
    text.each_char.take_while do |char|
      depth += { "[" => 1, "]" => -1 }.fetch(char, 0)
      char != "," || depth.positive?
    end.join
  end

  # The one stated row of relation with the key's values.
  def stated(relation, **key) = TABLE.fetch(relation, **key)

  # The relations layout.dl and extracted.dl declare that the facts
  # state; test_device_rules.rb sweeps those of metadata.dl.
  def stated_relations = super.select { %w[layout.dl extracted.dl].include?(File.basename(_1.at.file)) }

  # A database holding a row of relation, and that row: a stated row, or,
  # for a relation the table leaves empty, the area layout's conflict.
  def base_row(relation)
    row = TABLE.rows(relation.name).first
    return [TABLE, row] if row

    area_layout_conflict.then { [_1, _1.rows(relation.name).first || raise("no #{relation.name} row to edit")] }
  end

  # The table with the rows the extractor writes when the builder places
  # the area layout elsewhere: the fact is unverified and conflicts with
  # a named source, cited, that gives the other value.
  def area_layout_conflict =
    edited([stated(:status, fact: :layout_area_layout), { status: :unverified }])
      .with(fresh(:source, id: AREA_CONFLICT, kind: :name, name: "SYSTEM-COMMUNICATION-AREA"),
            fresh(:cite_line, fact: AREA_CONFLICT, file: "sys/cold/qcom.lisp", line: 221),
            fresh(:layout_source_value, source: AREA_CONFLICT, value: 17),
            fresh(:conflicts_with, fact: :layout_area_layout, other: AREA_CONFLICT))

  # A named source and its one citation.
  def first_source = TABLE.rows(:source).first
  def source_cite = stated(:cite_line, fact: first_source.id)

  # database with each [row, columns] edit made: row's columns changed.
  def edited(*edits, database: TABLE) = edits.reduce(database) { |db, (row, columns)| db.replace(row, row.with(**columns)) }

  def changed(row, **columns) = edited([row, columns])

  # database without every stated row whose first column is one of ids.
  def dropping(*ids, database: TABLE) =
    database.without(*PROGRAM.relations.each_key.reject { PROGRAM.derived?(_1) }
                             .flat_map { |name| database.rows(name).select { ids.include?(_1.deconstruct.first) } })

  # The table with the rows that mark a fact that has no status as
  # unverified and in conflict with other, the part of it that holds the
  # disagreeing value, with a confirm, as the extractor writes them.
  def disputed(id, other) =
    TABLE.with(fresh(:status, fact: id, status: :unverified), fresh(:confirm, fact: id, text: "E15"),
               fresh(:conflicts_with, fact: id, other:))

  # The conflict rows have no finding by themselves; with the value edit
  # too, label's constraint is the one finding.
  def assert_refused(label, conflict, edit)
    assert_finds [], conflict
    assert_finds [label], edited(edit, database: conflict)
  end

  # The Unibus window's part under key.
  def window_part(key) = stated(:layout_part, owner: UNIBUS_WINDOW, key:)

  def address_space = TABLE.fetch(:layout_address_space)
  def pht = TABLE.fetch(:layout_page_hash_table)
  def ppd = TABLE.fetch(:layout_physical_page_data)
  def area_layout = TABLE.fetch(:layout_area_layout)
  def lowest_direct = TABLE.fetch(:layout_lowest_direct)
  def constant(name) = stated(:layout_constant, name:)
  def area(name) = stated(:layout_area, name:)
  def page_value(name) = stated(:layout_page_value, name:)
  def region_bit(name) = stated(:layout_region_bit, name:)
  def microcode_field(name) = stated(:layout_microcode_field, name:)
  def memory_symbol(name) = stated(:layout_memory_symbol, name:)
  def window(name) = stated(:layout_window, name:)
  def assign(name) = stated(:layout_assign, name:)
  def scratch_offset(word) = stated(:layout_scratch_offset, word:)
  def working_storage_pages = stated(:layout_area_pages, area: :layout_areas_working_storage_area)
  def resident_place = stated(:layout_area_place, area: :layout_areas_resident_symbol_area)
  def sys_com_place = stated(:layout_area_place, area: :layout_areas_system_communication_area)
  def init_list_place = stated(:layout_area_place, area: :layout_areas_init_list_area)
  def region_sizes = stated(:layout_part, owner: :layout_areas, key: :region_sizes)
  def assignment = stated(:layout_assignment, id: :layout_system_communication_assignment)
  def pointer_width = stated(:layout_sys_com_word, name: "%SYS-COM-POINTER-WIDTH")
  def last_temp = stated(:layout_scratch_word, list: :layout_scratch_pad_temps, name: "SPECIALS-IN-LAST-BLOCK-SLOW-ENTERED")
  def swapin_quantum = region_bit("%%REGION-SWAPIN-QUANTUM")
  def probe_stride = stated(:layout_value, id: :layout_page_hash_table_probe_stride)
  def age_microcode = microcode_field("PHT1-AGE")
  def hash_byte0 = stated(:layout_hash_byte, id: :layout_page_hash_table_hash_byte_fields0)
  def index_limit = stated(:layout_hash_register, name: "A-PHT-INDEX-LIMIT")
  def size_less = stated(:layout_hash_byte_size_less, byte: :layout_page_hash_table_hash_byte_fields1)
  def third_pht_register = stated(:layout_pht_register, ordinal: 2)
  def index_limit_symbol = memory_symbol("A-PHT-INDEX-LIMIT")
  def localp = memory_symbol("A-LOCALP")
  def map_bits = microcode_field("MAP-ACCESS-STATUS-AND-META-BITS")
  def reload_word = microcode_field("MAP-WRITE-SECOND-LEVEL-MAP")
  def multibus = window("MULTIBUS-VIRTUAL-ADDRESS")
  def unibus_microcode = assign("LOWEST-UNIBUS-VIRTUAL-ADDRESS")
  def unibus_internal = assign("INTERNAL-LOWEST-UNIBUS-VIRTUAL-ADDRESS")
end
