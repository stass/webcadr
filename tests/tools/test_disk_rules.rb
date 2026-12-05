# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/disk"
require_relative "strata_findings"

# The checks Strata makes of the disk table: each constraint of
# strata/rules/disk.dl, and each declaration that stands for a check, has
# an edit of the checked table that draws it (docs/profile-datalog.md
# section 7). An edit is made in memory to the one database the facts
# files give, and the test names the complete list of findings the edited
# database has (StrataFindings says what that list cannot show). The
# shared metadata constraints have theirs in test_strata_device_rules.rb
# and test_strata_layout_rules.rb.
class TestDiskRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Disk.program(PROFILE)
  TABLE = LM::Disk.database(PROFILE, program: PROGRAM)
  RULES = File.read(File.join(PROFILE, "strata", "rules", "disk.dl")).freeze
  DISK = "sys/io/disk.lisp"

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_with_its_citations
    model = LM::Disk.load(PROFILE, database: TABLE)
    assert_equal 256, model.table.dig("block", "words")
    assert_includes model.metadata.fetch("cite_line").map { _1[:fact] }, :disk_character_order_from0
  end

  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::Disk.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end

  # ---- Declarations: values outside their intervals ----

  def test_a_negative_constant_is_rejected =
    assert_finds [[:misfit, :disk_value, :value]], changed(value(:disk_band_header_block), value: -1)

  def test_a_high_halfword_past_bit_31_is_rejected =
    assert_finds [[:misfit, :disk_high_halfword, :position]], changed(high_halfword, position: 32)

  def test_an_empty_high_halfword_is_rejected =
    assert_finds [[:misfit, :disk_high_halfword, :size]], changed(high_halfword, size: 0)

  def test_a_cited_halfword_past_a_halfword_is_rejected =
    assert_finds [[:misfit, :disk_cited_halfword, :halfword]],
                 changed(stated(:disk_cited_halfword, id: :disk_character_order_from1), halfword: 65_536)

  def test_a_pack_with_no_heads_is_rejected = assert_finds [[:misfit, :disk_pack, :heads]], changed(t80, heads: 0)

  def test_a_pack_ordinal_past_a_byte_is_rejected = assert_finds [[:misfit, :disk_pack, :ordinal]], changed(t80, ordinal: 256)

  def test_a_label_block_past_two_to_the_sixteen_is_rejected =
    assert_finds [[:misfit, :disk_label_block, :block]], changed(label_block(0), block: 65_537)

  def test_a_check_word_of_no_characters_is_rejected =
    assert_finds [[:misfit, :disk_label_check, :characters]], changed(label_check, characters: 0)

  def test_a_test_value_outside_a_halfword_is_rejected =
    assert_finds [[:misfit, :disk_read_check, :value]], changed(read_check(2), value: 65_536)

  def test_a_label_field_past_a_halfword_of_words_is_rejected =
    assert_finds [[:misfit, :disk_label_field, :word]], changed(label_field(:version), word: 65_536)

  def test_a_negative_descriptor_offset_is_rejected =
    assert_finds [[:misfit, :disk_partition_field, :offset]], changed(partition_field(:size), offset: -1)

  def test_a_string_of_no_characters_is_rejected =
    assert_finds [[:misfit, :disk_field_characters, :characters]], changed(characters(:disk_label_field_check), characters: 0)

  def test_a_written_value_past_32_bits_is_rejected =
    assert_finds [[:misfit, :disk_field_written, :value]],
                 changed(stated(:disk_field_written, field: :disk_label_field_version), value: 4_294_967_296)

  def test_a_comment_from_offset_zero_is_rejected =
    assert_finds [[:misfit, :disk_field_to_end, :from_offset]], changed(to_end, from_offset: 0)

  def test_a_comment_of_no_characters_a_word_is_rejected =
    assert_finds [[:misfit, :disk_field_to_end, :characters_per_word]], changed(to_end, characters_per_word: 0)

  def test_a_header_word_past_a_halfword_is_rejected =
    assert_finds [[:misfit, :disk_header_word, :word]], changed(header_word("%SYS-COM-BAND-FORMAT"), word: 65_536)

  def test_a_page_number_shift_past_bit_31_is_rejected =
    assert_finds [[:misfit, :disk_page_number, :shift]], changed(page_number, shift: 32)

  def test_a_page_number_mask_past_32_bits_is_rejected =
    assert_finds [[:misfit, :disk_page_number, :mask]], changed(page_number, mask: 0o40000000000)

  def test_a_negative_format_value_is_rejected =
    assert_finds [[:misfit, :disk_band_format, :value]], changed(band_format("COMPRESSED-FORMAT-P"), value: -1)

  def test_a_negative_layout_value_is_rejected =
    assert_finds [[:misfit, :disk_band_layout, :value]], changed(layout(:regionwise), value: -1)

  def test_a_bit_field_past_bit_31_is_rejected =
    assert_finds [[:misfit, :disk_bits, :position]], changed(page_field, position: 32)

  def test_a_bit_field_wider_than_a_word_is_rejected = assert_finds [[:misfit, :disk_bits, :size]], changed(page_field, size: 33)

  def test_an_empty_bit_field_is_rejected = assert_finds [[:misfit, :disk_bits, :size]], changed(page_field, size: 0)

  def test_an_area_region_past_a_halfword_is_rejected =
    assert_finds [[:misfit, :disk_area, :region]], changed(area(:microcode), region: 65_536)

  def test_an_origin_pointer_past_a_halfword_is_rejected =
    assert_finds [[:misfit, :disk_origin_pointer, :word]], changed(origin_pointer, word: 65_536)

  def test_a_space_type_past_a_halfword_is_rejected =
    assert_finds [[:misfit, :disk_space_kind, :value]], changed(space_kind("%REGION-SPACE-COPY"), value: 65_536)

  # ---- Declarations: values of no known thing ----

  def test_an_unknown_constant_is_rejected =
    assert_finds [[:dangling, :disk_value, :id]],
                 TABLE.with(*cited(fresh(:disk_value, id: :disk_band_valid_size_ceiling, value: 8)))

  def test_a_bit_field_the_rules_do_not_name_is_rejected =
    assert_finds [[:dangling, :disk_bits, :id]],
                 TABLE.with(*cited(fresh(:disk_bits, id: :disk_band_cdr_field, position: 30, size: 2)))

  def test_characters_of_no_test_are_rejected =
    assert_finds [[:dangling, :disk_read_check_characters, :check]],
                 TABLE.with(fresh(:disk_read_check_characters, check: :disk_read_check_9, high: "A", low: "L"))

  def test_a_name_of_no_bit_field_is_rejected =
    assert_finds [[:dangling, :disk_bits_name, :bits]],
                 TABLE.with(fresh(:disk_bits_name, bits: :disk_band_cdr_field, name: "%%Q-CDR-CODE"))

  def test_a_length_of_no_field_is_rejected =
    assert_finds [[:dangling, :disk_field_characters, :field]],
                 TABLE.with(fresh(:disk_field_characters, field: :disk_label_field_x, characters: 4))

  def test_a_written_value_of_no_field_is_rejected =
    assert_finds [[:dangling, :disk_field_written, :field]],
                 TABLE.with(fresh(:disk_field_written, field: :disk_label_field_x, value: 1))

  def test_an_editor_name_of_no_field_is_rejected =
    assert_finds [[:dangling, :disk_field_editor_name, :field]],
                 TABLE.with(fresh(:disk_field_editor_name, field: :disk_label_field_x, name: "X"))

  def test_a_run_to_the_end_of_no_field_is_rejected =
    assert_finds [[:dangling, :disk_field_to_end, :field]],
                 TABLE.with(fresh(:disk_field_to_end, field: :disk_label_field_x, from_offset: 3, characters_per_word: 4))

  def test_a_pack_of_no_list_is_rejected = assert_finds [[:dangling, :disk_pack, :list]], changed(t80, list: :disk_packs)

  def test_a_header_word_listed_nowhere_is_rejected =
    assert_finds [[:dangling, :disk_header_word, :listed_at]],
                 changed(header_word("%SYS-COM-BAND-FORMAT"), listed_at: :disk_nowhere)

  def test_a_header_word_read_an_unknown_way_is_rejected =
    assert_finds [[:dangling, :disk_header_word, :read]], changed(header_word("%SYS-COM-BAND-FORMAT"), read: :high_halfword)

  def test_a_page_number_shift_of_no_source_is_rejected =
    assert_finds [[:dangling, :disk_page_number, :shift_field]], changed(page_number, shift_field: :disk_nowhere)

  def test_a_label_field_of_another_kind_is_rejected =
    assert_finds [[:dangling, :disk_label_field, :kind]], changed(label_field(:version), kind: :flonum)

  def test_an_unknown_descriptor_field_is_rejected =
    assert_finds [[:dangling, :disk_partition_field, :field]], changed(partition_field(:size), field: :length)

  def test_a_descriptor_field_of_another_kind_is_rejected =
    assert_finds [[:dangling, :disk_partition_field, :kind]], changed(partition_field(:size), kind: :flonum)

  def test_an_unknown_band_layout_is_rejected =
    assert_finds [[:dangling, :disk_band_layout, :layout]], changed(layout(:regionwise), layout: :pagewise)

  def test_an_unknown_area_role_is_rejected = assert_finds [[:dangling, :disk_area, :role]], changed(area(:bits), role: :flags)

  # ---- Declarations: rows a key allows once ----

  def test_two_values_of_one_constant_are_rejected =
    assert_finds [[:duplicate, :disk_value, { id: :disk_block_words }]],
                 TABLE.with(fresh(:disk_value, id: :disk_block_words, value: 512))

  def test_a_missing_high_halfword_is_rejected = assert_finds [[:missing, :disk_high_halfword, {}]], TABLE.without(high_halfword)

  def test_two_high_halfwords_are_rejected =
    assert_finds [[:duplicate, :disk_high_halfword, {}]], TABLE.with(fresh(:disk_high_halfword, position: 0, size: 16))

  def test_a_missing_character_order_is_rejected =
    assert_finds [[:missing, :disk_character_order, {}]], dropping(:disk_character_order)

  def test_two_character_orders_are_rejected =
    assert_finds [[:duplicate, :disk_character_order, {}]],
                 TABLE.with(*cited(fresh(:disk_character_order, id: :disk_character_order_again, order: :low_byte_first)))

  def test_two_cited_texts_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_cited_text, { id: :disk_character_order_from0 }]],
                 TABLE.with(fresh(:disk_cited_text, id: :disk_character_order_from0, text: "LABX"))

  def test_two_cited_halfwords_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_cited_halfword, { id: :disk_character_order_from1 }]],
                 TABLE.with(fresh(:disk_cited_halfword, id: :disk_character_order_from1, halfword: 5))

  def test_two_packs_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_pack, { id: :disk_pack_trident_t_80 }]],
                 TABLE.with(t80.with(ordinal: 3, name: "Trident T-80 again"))

  def test_two_packs_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :disk_pack, { ordinal: 0 }]], changed(stated(:disk_pack, name: "Trident T-300"), ordinal: 0)

  def test_two_packs_of_one_name_are_rejected =
    assert_finds [[:duplicate, :disk_pack, { name: "Trident T-80" }]],
                 changed(stated(:disk_pack, name: "Trident T-300"), name: "Trident T-80")

  def test_missing_label_blocks_are_rejected = assert_finds [[:missing, :disk_label_blocks, {}]], dropping(:disk_label_blocks)

  def test_two_label_block_facts_are_rejected =
    assert_finds [[:duplicate, :disk_label_blocks, {}]],
                 TABLE.with(*cited(fresh(:disk_label_blocks, id: :disk_label_blocks_again)))

  def test_two_label_blocks_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :disk_label_block, { ordinal: 0 }]], changed(label_block(1), ordinal: 0)

  def test_one_label_block_read_twice_is_rejected =
    assert_finds [[:duplicate, :disk_label_block, { block: 0 }]], changed(label_block(1), block: 0)

  def test_a_missing_check_word_is_rejected = assert_finds [[:missing, :disk_label_check, {}]], dropping(:disk_label_check)

  def test_two_check_words_are_rejected =
    assert_finds [[:duplicate, :disk_label_check, {}]], TABLE.with(*cited(label_check.with(id: :disk_label_check_again)))

  def test_two_tests_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_read_check, { id: :disk_read_check_2 }]], TABLE.with(read_check(2).with(halfword: 3))

  def test_two_tests_of_one_halfword_are_rejected =
    assert_finds [[:duplicate, :disk_read_check, { halfword: 2 }]], TABLE.with(*cited(read_check(2).with(id: :disk_read_check_3)))

  def test_two_character_pairs_of_one_test_are_rejected =
    assert_finds [[:duplicate, :disk_read_check_characters, { check: :disk_read_check_0 }]],
                 TABLE.with(read_characters(0).with(high: "B"))

  def test_two_label_fields_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_label_field, { id: :disk_label_field_version }]],
                 TABLE.with(label_field(:version).with(field: :edition, word: 50))

  def test_two_label_fields_of_one_field_are_rejected =
    assert_finds [[:duplicate, :disk_label_field, { field: :version }]],
                 TABLE.with(*cited(label_field(:version).with(id: :disk_label_field_edition, word: 50)))

  def test_two_label_fields_at_one_word_are_rejected =
    assert_finds [[:duplicate, :disk_label_field, { word: 0 }]], changed(label_field(:version), word: 0)

  def test_a_missing_partition_table_is_rejected =
    assert_finds [[:missing, :disk_partition_table, {}]], TABLE.without(partition_table)

  def test_two_partition_tables_are_rejected =
    assert_finds [[:duplicate, :disk_partition_table, {}]], TABLE.with(partition_table.with(count_field: :version))

  # Every descriptor field has its row, so the second row's field is
  # another's too.
  def test_two_descriptor_fields_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_partition_field, { id: :disk_partition_field_size }],
                  [:duplicate, :disk_partition_field, { field: :start }]],
                 TABLE.with(partition_field(:size).with(field: :start, offset: 9))

  def test_two_descriptor_fields_of_one_field_are_rejected =
    assert_finds [[:duplicate, :disk_partition_field, { field: :size }]],
                 TABLE.with(*cited(partition_field(:size).with(id: :disk_partition_field_size_again, offset: 9)))

  def test_two_descriptor_fields_at_one_offset_are_rejected =
    assert_finds [[:duplicate, :disk_partition_field, { offset: 1 }]], changed(partition_field(:size), offset: 1)

  def test_two_lengths_of_one_field_are_rejected =
    assert_finds [[:duplicate, :disk_field_characters, { field: :disk_label_field_check }]],
                 TABLE.with(fresh(:disk_field_characters, field: :disk_label_field_check, characters: 8))

  def test_two_written_values_of_one_field_are_rejected =
    assert_finds [[:duplicate, :disk_field_written, { field: :disk_label_field_version }]],
                 TABLE.with(fresh(:disk_field_written, field: :disk_label_field_version, value: 2))

  def test_two_editor_names_of_one_field_are_rejected =
    assert_finds [[:duplicate, :disk_field_editor_name, { field: :disk_label_field_heads }]],
                 TABLE.with(fresh(:disk_field_editor_name, field: :disk_label_field_heads, name: "HEADS"))

  def test_two_runs_to_the_end_of_one_field_are_rejected =
    assert_finds [[:duplicate, :disk_field_to_end, { field: :disk_partition_field_comment }]],
                 TABLE.with(to_end.with(characters_per_word: 2))

  def test_two_header_words_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_header_word, { id: :disk_header_word_sys_com_band_format }]],
                 TABLE.with(header_word("%SYS-COM-BAND-FORMAT").with(ordinal: 4, listed_at: :disk_band_page_number_shift,
                                                                     word: 9))

  def test_two_header_words_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :disk_header_word, { ordinal: 0 }]], changed(header_word("%SYS-COM-VALID-SIZE"), ordinal: 0)

  def test_two_header_words_listed_at_one_place_are_rejected =
    assert_finds [[:duplicate, :disk_header_word, { listed_at: :disk_header_word_sys_com_band_format_word }]],
                 changed(header_word("%SYS-COM-DESIRED-MICROCODE-VERSION"), listed_at: :disk_header_word_sys_com_band_format_word)

  def test_a_missing_page_number_is_rejected = assert_finds [[:missing, :disk_page_number, {}]], dropping(:disk_band_page_number)

  def test_two_page_numbers_are_rejected =
    assert_finds [[:duplicate, :disk_page_number, {}]], TABLE.with(*cited(page_number.with(id: :disk_band_page_number_again)))

  def test_two_formats_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_band_format, { id: :disk_band_format_compressed_format_p }]],
                 TABLE.with(band_format("COMPRESSED-FORMAT-P").with(flag: "COMPRESSED-P", value: 514))

  def test_two_formats_of_one_flag_are_rejected =
    assert_finds [[:duplicate, :disk_band_format, { flag: "COMPRESSED-FORMAT-P" }]],
                 changed(band_format("INCREMENTAL-BAND-P"), flag: "COMPRESSED-FORMAT-P")

  def test_two_formats_of_one_value_are_rejected =
    assert_finds [[:duplicate, :disk_band_format, { value: 512 }]], changed(band_format("INCREMENTAL-BAND-P"), value: 512)

  # Both layouts have their rows, so the second row's layout is the other's.
  def test_two_layouts_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_band_layout, { id: :disk_band_layout_regionwise }],
                  [:duplicate, :disk_band_layout, { layout: :incremental }]],
                 TABLE.with(layout(:regionwise).with(layout: :incremental, value: 514))

  def test_two_layouts_of_one_kind_are_rejected =
    assert_finds [[:duplicate, :disk_band_layout, { layout: :regionwise }]], changed(layout(:incremental), layout: :regionwise)

  def test_two_layouts_of_one_value_are_rejected =
    assert_finds [[:duplicate, :disk_band_layout, { value: 512 }]], changed(layout(:incremental), value: 512)

  def test_two_placements_of_one_bit_field_are_rejected =
    assert_finds [[:duplicate, :disk_bits, { id: :disk_band_page_field }]], TABLE.with(page_field.with(size: 8))

  def test_two_names_of_one_bit_field_are_rejected =
    assert_finds [[:duplicate, :disk_bits_name, { bits: :disk_band_page_field }]],
                 TABLE.with(fresh(:disk_bits_name, bits: :disk_band_page_field, name: "VMA-PAGE"))

  # Every role has its area, so the second row's role is another's too.
  def test_two_areas_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_area, { id: :disk_area_bits }], [:duplicate, :disk_area, { role: :microcode }]],
                 TABLE.with(area(:bits).with(role: :microcode, region: 9))

  def test_two_areas_of_one_role_are_rejected =
    assert_finds [[:duplicate, :disk_area, { role: :bits }]],
                 TABLE.with(*cited(area(:bits).with(id: :disk_area_bits_again, region: 9)))

  def test_two_areas_of_one_region_are_rejected =
    assert_finds [[:duplicate, :disk_area, { region: 6 }]], changed(area(:microcode), region: 6)

  def test_a_missing_origin_pointer_is_rejected =
    assert_finds [[:missing, :disk_origin_pointer, {}]], dropping(:disk_band_origin_pointer)

  def test_two_origin_pointers_are_rejected =
    assert_finds [[:duplicate, :disk_origin_pointer, {}]],
                 TABLE.with(*cited(origin_pointer.with(id: :disk_band_origin_pointer_again)))

  def test_two_space_types_of_one_id_are_rejected =
    assert_finds [[:duplicate, :disk_space_kind, { id: :disk_space_kind_region_space_copy }]],
                 TABLE.with(space_kind("%REGION-SPACE-COPY").with(name: "%REGION-SPACE-MOVE", value: 13))

  def test_two_space_types_of_one_name_are_rejected =
    assert_finds [[:duplicate, :disk_space_kind, { name: "%REGION-SPACE-OLD" }]],
                 changed(space_kind("%REGION-SPACE-COPY"), name: "%REGION-SPACE-OLD")

  def test_two_space_types_of_one_value_are_rejected =
    assert_finds [[:duplicate, :disk_space_kind, { value: 11 }]], changed(space_kind("%REGION-SPACE-COPY"), value: 11)

  # The constraints that read fact, cited among them, are skipped
  # (LANGUAGE.md R50).
  def test_one_id_of_two_relations_is_rejected =
    assert_finds [[:duplicate, :fact, { name: :disk_block_words }]],
                 TABLE.with(fresh(:disk_cited_text, id: :disk_block_words, text: "BLOCK"))

  # ---- Constants and the word encoding ----

  def test_a_missing_constant_is_rejected = assert_finds [:constant_missing], dropping(:disk_band_valid_size_floor)

  def test_a_missing_bit_field_is_rejected = assert_finds [:bits_missing], dropping(:disk_band_pointer_field)

  # A block is a page: the page field and the page rounding no longer
  # match it.
  def test_a_block_of_two_to_the_sixteen_words_is_rejected =
    assert_finds %i[constant_range page_is_block page_round], changed(value(:disk_block_words), value: 65_536)

  # A block of no words is no page and rounds to none, holds none of the
  # four header words and makes a label of no words, with no room for a
  # descriptor.
  def test_an_empty_block_is_rejected =
    assert_finds [:constant_range, :descriptor_room, *[:header_in_block] * 4, :page_is_block, :page_round],
                 changed(value(:disk_block_words), value: 0)

  def test_a_header_block_past_two_to_the_sixteen_is_rejected =
    assert_finds [:constant_range], changed(value(:disk_band_header_block), value: 65_536)

  # A descriptor that starts past the label has no room in it.
  def test_a_first_descriptor_word_past_two_to_the_sixteen_is_rejected =
    assert_finds %i[constant_range descriptor_room], changed(value(:disk_partition_first_word), value: 65_537)

  def test_three_halfwords_a_word_are_rejected =
    assert_finds [:encoding_halfwords], changed(value(:disk_halfwords_per_word), value: 3)

  def test_a_high_halfword_elsewhere_is_rejected = assert_finds [:encoding_high_position], changed(high_halfword, position: 15)

  def test_a_narrow_high_halfword_is_rejected = assert_finds [:encoding_high_size], changed(high_halfword, size: 8)

  # The fields are placed in characters: at two a word each string field
  # runs into the field after it, the check word is two words long and the
  # comment is read four characters a word.
  def test_two_characters_a_word_are_rejected =
    assert_finds [:encoding_characters, *[:label_overlap] * 5, :check_length, :to_end_word],
                 changed(value(:disk_characters_per_word), value: 2)

  def test_another_character_order_is_rejected =
    assert_finds [:encoding_order], changed(stated(:disk_character_order), order: :high_byte_first)

  # Only a derived fact rests on the facts it is derived from, so the
  # unverified order also has no evidence.
  def test_an_underived_character_order_is_rejected =
    assert_finds %i[cited order_derived], changed(stated(:status, fact: :disk_character_order), status: :unverified)

  # ---- Pack types ----

  def test_a_cylinder_that_is_not_heads_times_sectors_is_rejected =
    assert_finds [:pack_cylinder], changed(t80, blocks_per_track: 18)

  def test_a_pack_size_that_is_not_the_product_is_rejected = assert_finds [:pack_blocks], changed(t80, blocks: 69_276)

  def test_no_pack_types_are_rejected = assert_finds [:no_pack], dropping(*TABLE.rows(:disk_pack).map(&:id))

  def test_a_pack_name_with_a_backslash_is_rejected = assert_finds [:c_string_safe], changed(t80, name: "Trident\\T-80")

  def test_a_pack_name_with_a_trigraph_is_rejected = assert_finds [:c_string_safe], changed(t80, name: "Trident ??/T-80")

  def test_a_space_kind_name_with_a_quote_is_rejected =
    assert_finds [:c_string_safe], changed(space_kind("%REGION-SPACE-OLD"), name: "%REGION\"OLD")

  def test_a_pack_name_with_a_tab_is_rejected = assert_finds [:c_string_printable], changed(t80, name: "Trident\tT-80")

  def test_a_pack_name_outside_ascii_is_rejected = assert_finds [:c_string_printable], changed(t80, name: "Trident T-80\u00e9")

  def test_a_pack_name_past_the_printable_check_is_rejected = assert_finds [:c_string_length], changed(t80, name: "T" * 65)

  # ---- The label ----

  def test_label_pages_unlike_its_blocks_are_rejected = assert_finds [:label_pages], changed(value(:disk_label_pages), value: 2)

  def test_a_string_field_without_a_length_is_rejected =
    assert_finds [:string_length], TABLE.without(characters(:disk_label_field_check))

  def test_a_string_of_part_of_a_word_is_rejected =
    assert_finds [:string_words], changed(characters(:disk_label_field_comment), characters: 98)

  def test_a_fixnum_with_a_length_is_rejected =
    assert_finds [:fixnum_length], TABLE.with(fresh(:disk_field_characters, field: :disk_label_field_version, characters: 4))

  def test_overlapping_label_fields_are_rejected =
    assert_finds [:label_overlap], changed(characters(:disk_label_field_check), characters: 8)

  def test_a_label_field_running_into_the_partition_table_is_rejected =
    assert_finds [:label_past_table], changed(value(:disk_partition_first_word), value: 129)

  def test_a_check_word_of_other_than_four_characters_is_rejected =
    assert_finds [:check_length], changed(label_check, characters: 8, value: "LABLLABL")

  def test_a_check_word_longer_than_its_length_is_rejected = assert_finds [:check_text], changed(label_check, value: "LABLX")

  # The test of the second halfword records the B the tab replaces.
  def test_an_unprintable_check_word_is_rejected =
    assert_finds %i[check_printable check_low_character], changed(label_check, value: "LA\tL")

  def test_a_check_word_at_no_label_field_is_rejected = assert_finds [:check_field], changed(label_field(:check), word: 50)

  # The version test then reads a word that is no longer tested.
  def test_a_label_without_a_version_field_is_rejected =
    assert_finds %i[version_field read_check_word], changed(label_field(:version), field: :edition)

  def test_a_label_without_its_version_test_is_rejected = assert_finds [:version_tested], dropping(:disk_read_check_2)

  def test_a_label_without_its_check_word_tests_is_rejected = assert_finds [:check_tested], dropping(:disk_read_check_0)

  def test_a_label_without_its_high_check_word_test_is_rejected = assert_finds [:check_high_tested], dropping(:disk_read_check_1)

  def test_a_test_of_another_word_is_rejected =
    assert_finds [:read_check_word], TABLE.with(*cited(fresh(:disk_read_check, id: :disk_read_check_3, halfword: 6, value: 1)))

  def test_a_test_that_is_not_the_check_word_is_rejected = assert_finds [:check_halfword], changed(read_check(0), value: 16_717)

  def test_a_tests_low_character_unlike_the_check_word_is_rejected =
    assert_finds [:check_low_character], changed(read_characters(0), low: "X")

  def test_a_tests_high_character_unlike_the_check_word_is_rejected =
    assert_finds [:check_high_character], changed(read_characters(0), high: "X")

  # ---- Partition descriptors ----

  def test_a_partition_count_that_is_no_label_field_is_rejected =
    assert_finds [:partition_count_field], changed(partition_table, count_field: :partitions)

  def test_a_partition_stride_that_is_no_label_field_is_rejected =
    assert_finds [:partition_stride_field], changed(partition_table, stride_field: :stride)

  def test_a_descriptor_without_its_size_is_rejected = assert_finds [:descriptor_missing], dropping(:disk_partition_field_size)

  def test_a_comment_that_does_not_run_to_the_end_is_rejected = assert_finds [:comment_to_end], TABLE.without(to_end)

  # A fixnum comment takes its one word past the offset the fixed fields
  # end at.
  def test_a_fixnum_comment_is_rejected =
    assert_finds %i[comment_string descriptor_fixed], changed(partition_field(:comment), kind: :fixnum)

  def test_a_field_other_than_the_comment_running_to_the_end_is_rejected =
    assert_finds [:to_end_comment],
                 TABLE.with(fresh(:disk_field_to_end, field: :disk_label_field_comment, from_offset: 24, characters_per_word: 4))

  def test_a_comment_running_from_another_offset_is_rejected = assert_finds [:to_end_start], changed(to_end, from_offset: 4)

  def test_a_comment_read_in_other_words_is_rejected = assert_finds [:to_end_word], changed(to_end, characters_per_word: 2)

  def test_a_descriptor_string_without_a_length_is_rejected =
    assert_finds [:descriptor_string_length], TABLE.without(characters(:disk_partition_field_name))

  def test_a_fixed_field_past_the_comment_is_rejected =
    assert_finds [:descriptor_fixed], changed(characters(:disk_partition_field_name), characters: 16)

  def test_a_descriptor_that_does_not_fit_the_label_is_rejected =
    assert_finds [:descriptor_room], changed(value(:disk_partition_first_word), value: 767)

  # ---- The band header ----

  def test_a_header_word_the_reader_does_not_read_is_rejected =
    assert_finds [:header_word_unread], TABLE.with(*extra_header_word("%SYS-COM-BAND-FORMATS", read: :low_halfword))

  # Each of the two words of the name is the other's twin.
  def test_two_header_words_of_one_name_are_rejected =
    assert_finds %i[header_word_twice header_word_twice],
                 TABLE.with(*extra_header_word("%SYS-COM-VALID-SIZE", read: :page_number))

  def test_a_missing_header_word_is_rejected =
    assert_finds [:header_word_missing],
                 dropping(:disk_header_word_sys_com_desired_microcode_version,
                          :disk_header_word_sys_com_desired_microcode_version_word)

  def test_a_header_word_read_another_way_is_rejected =
    assert_finds [:header_read], changed(header_word("%SYS-COM-BAND-FORMAT"), read: :page_number)

  def test_a_header_word_past_the_block_is_rejected =
    assert_finds [:header_in_block], changed(header_word("%SYS-COM-HIGHEST-VIRTUAL-ADDRESS"), word: 256)

  def test_an_unknown_format_flag_is_rejected =
    assert_finds [:format_flag],
                 TABLE.with(*cited(fresh(:disk_band_format, id: :disk_band_format_compressed_p, flag: "COMPRESSED-P",
                                                            value: 514)))

  # The incremental layout's value is no longer a format value.
  def test_a_missing_format_flag_is_rejected =
    assert_finds %i[format_missing layout_format], dropping(:disk_band_format_incremental_band_p)

  # ---- The band layout ----

  def test_a_missing_band_layout_is_rejected = assert_finds [:layout_missing], dropping(:disk_band_layout_incremental)

  def test_a_layout_value_that_is_no_format_is_rejected = assert_finds [:layout_format], changed(layout(:regionwise), value: 514)

  def test_a_page_field_away_from_the_shift_is_rejected = assert_finds [:page_shift], changed(page_number, shift: 9)

  # The page-number shift is the page field's position.
  def test_a_page_that_is_not_a_block_is_rejected = assert_finds %i[page_shift page_is_block], changed(page_field, position: 9)

  def test_rounding_to_less_than_a_page_is_rejected =
    assert_finds [:page_round], changed(value(:disk_band_page_round), value: 127)

  def test_a_field_past_the_word_is_rejected =
    assert_finds [:bits_fit], changed(stated(:disk_bits, id: :disk_band_pointer_field), position: 8)

  def test_an_empty_table_window_is_rejected =
    assert_finds [:table_window], changed(value(:disk_band_table_window_end_page), value: 7)

  def test_a_table_window_among_the_low_pages_is_rejected =
    assert_finds [:window_low_pages], changed(value(:disk_band_table_window_first_page), value: 2)

  def test_a_system_communication_page_past_the_low_pages_is_rejected =
    assert_finds [:system_communication_page], changed(value(:disk_band_system_communication_address), value: 1024)

  def test_an_origin_pointer_past_its_page_is_rejected = assert_finds [:origin_in_page], changed(origin_pointer, word: 256)

  def test_a_missing_area_is_rejected = assert_finds [:area_missing], dropping(:disk_area_microcode)

  def test_a_space_type_past_its_field_is_rejected =
    assert_finds [:space_kind_fits], changed(space_kind("%REGION-SPACE-COPY"), value: 16)

  def test_a_free_value_that_is_no_space_type_is_rejected =
    assert_finds [:space_free], changed(value(:disk_band_space_type_free), value: 13)

  # ---- Against the release's documents ----

  def test_a_cited_file_with_another_digest_than_the_documents_is_rejected =
    assert_finds [[:duplicate, :digested, { file: "sys/ucadr/uc-cold-disk.lisp" }]],
                 changed(cited_file("sys/ucadr/uc-cold-disk.lisp"),
                         sha256: "f3bd8ec79584232bad6b91d273f6e74dc8fe13d9812e8963a344fc1b69dad5a2")

  def test_a_table_of_another_release_is_rejected =
    assert_finds [:foreign_archive],
                 changed(TABLE.fetch(:extracted_from), sha256: "449e5fc0ea25cdfcfd594c72ffc061b0c1f7ead65d567c4c57c743d1171b7a2d")

  # ---- Coverage ----

  # Every constraint is named in the expected findings of some case: a
  # :label symbol, or a word of an %i[...] list, in the expected list an
  # assert_finds starts with (the first line's text up to the bracket that
  # closes it, so the edit's own symbols do not count).
  def test_every_constraint_has_a_case
    lines = File.read(__FILE__).scan(/assert_finds (.*)$/).flatten.map { expected_list(_1) }
    named = lines.flat_map { [*_1.scan(/(?<![\w:]):(\w+)/).flatten, *_1.scan(/%i\[([^\]]*)\]/).flatten.flat_map(&:split)] }
    labels = RULES.scan(/^\s*forbid (\w+)/).flatten
    refute_empty labels
    assert_equal [], labels - named, "a constraint without a case"
  end

  private

  # The text of the bracketed list text starts with, to its closing bracket.
  def expected_list(text)
    depth = 0
    finish = text.each_char.with_index.find do |char, _|
      depth += { "[" => 1, "]" => -1 }.fetch(char, 0)
      depth.zero? && char == "]"
    end
    text[0..finish&.last.to_i]
  end

  # The one stated row of relation with the key's values.
  def stated(relation, **key) = TABLE.fetch(relation, **key)

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = PROGRAM[relation].row.new(**values)

  # A fresh fact with a citation, as the extractor writes every fact.
  def cited(row) = [row, fresh(:cite_line, fact: row.id, file: DISK, line: 1)]

  def changed(row, **columns) = TABLE.replace(row, row.with(**columns))

  # The table without every row the facts state whose first column is one
  # of ids: a fact with its cite_line, status and confirm rows, which name
  # it first. Rows the rules state or derive (fixed_relations) stay.
  def dropping(*ids) =
    TABLE.without(*PROGRAM.relations.each_key.reject { PROGRAM.fixed_relations.key?(_1) }
                          .flat_map { |name| TABLE.rows(name).select { ids.include?(_1.deconstruct.first) } })

  # A fifth band header word, cited, and the source that names it.
  def extra_header_word(name, read:) =
    [*cited(fresh(:disk_header_word, id: :disk_header_word_extra, ordinal: 4, listed_at: :disk_header_word_extra_word, word: 9,
                                     read:)),
     *cited(fresh(:source, id: :disk_header_word_extra_word, kind: :name, name:))]

  def value(id) = stated(:disk_value, id:)
  def high_halfword = TABLE.fetch(:disk_high_halfword)
  def t80 = stated(:disk_pack, name: "Trident T-80")
  def label_block(ordinal) = stated(:disk_label_block, ordinal:)
  def label_check = TABLE.fetch(:disk_label_check)
  def read_check(halfword) = stated(:disk_read_check, halfword:)
  def read_characters(halfword) = stated(:disk_read_check_characters, check: read_check(halfword).id)
  def label_field(field) = stated(:disk_label_field, field:)
  def partition_table = TABLE.fetch(:disk_partition_table)
  def partition_field(field) = stated(:disk_partition_field, field:)
  def characters(field) = stated(:disk_field_characters, field:)
  def to_end = stated(:disk_field_to_end, field: :disk_partition_field_comment)
  def header_word(name) = stated(:disk_header_word, listed_at: stated(:source, name:).id)
  def page_number = TABLE.fetch(:disk_page_number)
  def band_format(flag) = stated(:disk_band_format, flag:)
  def layout(kind) = stated(:disk_band_layout, layout: kind)
  def page_field = stated(:disk_bits, id: :disk_band_page_field)
  def area(role) = stated(:disk_area, role:)
  def origin_pointer = TABLE.fetch(:disk_origin_pointer)
  def space_kind(name) = stated(:disk_space_kind, name:)
  def cited_file(file) = stated(:cited_file, file:)
end
