# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/disk"
require_relative "fact_text"

# The checks Datalog makes of the disk table: each constraint of
# rules/disk.dl, and each declaration that stands for a check, has a
# hand-broken copy of disk.dl that draws it (docs/profile-datalog.md
# section 7).
class TestDiskRules < Minitest::Test
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TEXT = FactText.flatten(File.read(File.join(PROFILE, "disk.dl")), columns: FactText.profile_columns(PROFILE)).freeze

  # disk.dl's text with each [from, to] edit made: a String once, a Regexp
  # everywhere it matches; every from must occur.
  def edited(edits) =
    edits.reduce(TEXT) do |text, (from, to)|
      if from.is_a?(Regexp)
        assert_match(from, text)
        text.gsub(from) { to }
      else
        assert_includes(text, from)
        text.sub(from) { to }
      end
    end

  # The error loading the edited facts raises.
  def rejection(*edits)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.dl")
      File.write(path, edited(edits))
      assert_raises(LM::Datalog::Error) { LM::Disk.load(PROFILE, disk: path) }.message
    end
  end

  def assert_violates(label, *edits) = assert_match(/constraint #{label} violated/, rejection(*edits))

  # An edit that removes every line naming id as a whole word.
  def without(id) = [/^.*\b#{id}\b.*\n/, ""]

  def test_the_table_loads_with_its_citations
    model = LM::Disk.load(PROFILE)
    assert_equal 256, model.table.dig("block", "words")
    assert_includes model.metadata.fetch("cite_line").map { _1[:fact] }, :disk_character_order_from0
  end

  # ---- Constants and the word encoding ----
  def test_a_missing_constant_is_rejected = assert_violates("constant_missing", without("disk_band_valid_size_floor"))
  def test_a_missing_bit_field_is_rejected = assert_violates("bits_missing", without("disk_band_pointer_field"))

  def test_an_unknown_constant_is_rejected =
    assert_match(/disk_constant/, rejection(["disk_value(disk_band_valid_size_floor, 8).",
                                             "disk_value(disk_band_valid_size_ceiling, 8)."]))

  def test_a_negative_constant_is_rejected =
    assert_match(/outside 0\.\.4294967295/, rejection(["disk_value(disk_band_header_block, 1).",
                                                       "disk_value(disk_band_header_block, -1)."]))

  def test_a_block_of_two_to_the_sixteen_words_is_rejected =
    assert_violates("constant_range", ["disk_value(disk_block_words, 256).", "disk_value(disk_block_words, 65536)."])

  def test_an_empty_block_is_rejected =
    assert_violates("constant_range", ["disk_value(disk_block_words, 256).", "disk_value(disk_block_words, 0)."])

  def test_a_header_block_past_two_to_the_sixteen_is_rejected =
    assert_violates("constant_range", ["disk_value(disk_band_header_block, 1).",
                                       "disk_value(disk_band_header_block, 65536)."])

  def test_a_first_descriptor_word_past_two_to_the_sixteen_is_rejected =
    assert_violates("constant_range", ["disk_value(disk_partition_first_word, 130).",
                                       "disk_value(disk_partition_first_word, 65537)."])

  def test_three_halfwords_a_word_are_rejected =
    assert_violates("encoding_halfwords", ["disk_value(disk_halfwords_per_word, 2).", "disk_value(disk_halfwords_per_word, 3)."])

  def test_a_high_halfword_elsewhere_is_rejected =
    assert_violates("encoding_high_position", ["disk_high_halfword(16, 16).", "disk_high_halfword(15, 16)."])

  def test_a_narrow_high_halfword_is_rejected =
    assert_violates("encoding_high_size", ["disk_high_halfword(16, 16).", "disk_high_halfword(16, 8)."])

  def test_two_characters_a_word_are_rejected =
    assert_violates("encoding_characters", ["disk_value(disk_characters_per_word, 4).", "disk_value(disk_characters_per_word, 2)."])

  def test_another_character_order_is_rejected =
    assert_violates("encoding_order", ["(disk_character_order, low_byte_first).", "(disk_character_order, high_byte_first)."])

  def test_an_underived_character_order_is_rejected =
    assert_violates("order_derived", ["status(disk_character_order, derived).", "status(disk_character_order, unverified)."])

  # ---- Pack types ----
  def test_a_cylinder_that_is_not_heads_times_sectors_is_rejected =
    assert_violates("pack_cylinder", ["17, 85, 69275).", "17, 86, 69275)."])

  def test_a_pack_size_that_is_not_the_product_is_rejected =
    assert_violates("pack_blocks", ["17, 85, 69275).", "17, 85, 69276)."])

  def test_no_pack_types_are_rejected = assert_violates("no_pack", [/^.*\(disk_pack_.*\n/, ""])

  def test_a_pack_name_with_a_backslash_is_rejected =
    assert_violates("c_string_safe", ['"Trident T-80"', '"Trident\\\\T-80"'])

  def test_a_space_kind_name_with_a_quote_is_rejected =
    assert_violates("c_string_safe", ['"%REGION-SPACE-OLD"', '"%REGION\\"OLD"'])

  def test_a_label_block_past_two_to_the_sixteen_is_rejected =
    assert_match(/outside 0\.\.65536/, rejection([/^disk_label_block\(0, \d+\)\./, "disk_label_block(0, 65537)."]))

  def test_a_pack_name_with_a_tab_is_rejected =
    assert_violates("c_string_printable", ['"Trident T-80"', '"Trident\\tT-80"'])

  def test_a_pack_name_outside_ascii_is_rejected =
    assert_violates("c_string_printable", ['"Trident T-80"', "\"Trident T-80\u00e9\""])

  def test_a_pack_name_past_the_printable_check_is_rejected =
    assert_violates("c_string_length", ['"Trident T-80"', "\"#{'T' * 65}\""])

  # ---- The label ----
  def test_label_pages_unlike_its_blocks_are_rejected =
    assert_violates("label_pages", ["disk_value(disk_label_pages, 3).", "disk_value(disk_label_pages, 2)."])

  def test_a_string_field_without_a_length_is_rejected =
    assert_violates("string_length", without_line("disk_field_characters(disk_label_field_check, 4)."))

  def test_a_string_of_part_of_a_word_is_rejected =
    assert_violates("string_words", ["disk_field_characters(disk_label_field_check, 4).",
                                     "disk_field_characters(disk_label_field_check, 6)."])

  def test_a_fixnum_with_a_length_is_rejected =
    assert_violates("fixnum_length", ["disk_field_written(disk_label_field_version, 1).",
                                      "disk_field_written(disk_label_field_version, 1).\n" \
                                      "disk_field_characters(disk_label_field_version, 4)."])

  def test_overlapping_label_fields_are_rejected =
    assert_violates("label_overlap", ["disk_field_characters(disk_label_field_check, 4).",
                                      "disk_field_characters(disk_label_field_check, 8)."])

  def test_two_label_fields_at_one_word_are_rejected =
    assert_match(/2 rows for/, rejection(["(disk_label_field_version, version, 1, fixnum)",
                                          "(disk_label_field_version, version, 0, fixnum)"]))

  def test_a_label_field_of_another_kind_is_rejected =
    assert_match(/disk_field_kind/, rejection(["(disk_label_field_version, version, 1, fixnum)",
                                               "(disk_label_field_version, version, 1, flonum)"]))

  def test_a_label_field_running_into_the_partition_table_is_rejected =
    assert_violates("label_past_table", ["disk_value(disk_partition_first_word, 130).",
                                         "disk_value(disk_partition_first_word, 129)."])

  def test_a_check_word_of_three_characters_is_rejected =
    assert_violates("check_length", ['disk_label_check(disk_label_check, 0, 4, "LABL").',
                                     'disk_label_check(disk_label_check, 0, 3, "LAB").'])

  def test_a_check_word_longer_than_its_length_is_rejected =
    assert_violates("check_text", ['(disk_label_check, 0, 4, "LABL")', '(disk_label_check, 0, 4, "LABLX")'])

  def test_an_unprintable_check_word_is_rejected =
    assert_violates("check_printable", ['(disk_label_check, 0, 4, "LABL")', '(disk_label_check, 0, 4, "LA\tL")'])

  def test_a_check_word_at_no_label_field_is_rejected =
    assert_violates("check_field", ['(disk_label_check, 0, 4, "LABL")', '(disk_label_check, 300, 4, "LABL")'])

  def test_a_label_without_a_version_field_is_rejected =
    assert_violates("version_field", ["(disk_label_field_version, version, 1, fixnum)",
                                      "(disk_label_field_version, edition, 1, fixnum)"])

  def test_a_label_without_its_version_test_is_rejected =
    assert_violates("version_tested", without("disk_read_check_2"))

  def test_a_label_without_its_check_word_tests_is_rejected =
    assert_violates("check_tested", without("disk_read_check_0"))

  def test_a_label_without_its_high_check_word_test_is_rejected =
    assert_violates("check_high_tested", without("disk_read_check_1"))

  def test_a_pack_name_with_a_trigraph_is_rejected =
    assert_violates("c_string_safe", ['"Trident T-80"', '"Trident ??/T-80"'])

  def test_a_test_of_another_word_is_rejected =
    assert_violates("read_check_word", ["disk_read_check(disk_read_check_2, 2, 1).", "disk_read_check(disk_read_check_2, 6, 1)."])

  def test_a_test_value_outside_a_halfword_is_rejected =
    assert_match(/outside 0\.\.65535/, rejection(["disk_read_check(disk_read_check_2, 2, 1).",
                                                  "disk_read_check(disk_read_check_2, 2, 65536)."]))

  def test_a_test_that_is_not_the_check_word_is_rejected =
    assert_violates("check_halfword", ["(disk_read_check_0, 0, 16716)", "(disk_read_check_0, 0, 16717)"])

  def test_a_tests_low_character_unlike_the_check_word_is_rejected =
    assert_violates("check_low_character", ['(disk_read_check_0, "A", "L")', '(disk_read_check_0, "A", "X")'])

  def test_a_tests_high_character_unlike_the_check_word_is_rejected =
    assert_violates("check_high_character", ['(disk_read_check_0, "A", "L")', '(disk_read_check_0, "X", "L")'])

  # ---- Partition descriptors ----
  def test_a_partition_count_that_is_no_label_field_is_rejected =
    assert_violates("partition_count_field", ["disk_partition_table(partition_count, ", "disk_partition_table(partitions, "])

  def test_a_partition_stride_that_is_no_label_field_is_rejected =
    assert_violates("partition_stride_field", ["partition_count, words_per_partition).", "partition_count, stride)."])

  def test_a_descriptor_without_its_size_is_rejected =
    assert_violates("descriptor_missing", without("disk_partition_field_size"))

  def test_a_comment_that_does_not_run_to_the_end_is_rejected =
    assert_violates("comment_to_end", without_line("disk_field_to_end(disk_partition_field_comment, 3, 4)."))

  def test_a_fixnum_comment_is_rejected =
    assert_violates("comment_string", ["(disk_partition_field_comment, comment, 3, string)",
                                       "(disk_partition_field_comment, comment, 3, fixnum)"])

  def test_a_field_other_than_the_comment_running_to_the_end_is_rejected =
    assert_violates("to_end_comment", ["disk_field_to_end(disk_partition_field_comment, 3, 4).",
                                       "disk_field_to_end(disk_partition_field_comment, 3, 4).\n" \
                                       "disk_field_to_end(disk_label_field_comment, 24, 4)."])

  def test_a_comment_running_from_another_offset_is_rejected =
    assert_violates("to_end_start", ["(disk_partition_field_comment, 3, 4)", "(disk_partition_field_comment, 2, 4)"])

  def test_a_comment_read_in_other_words_is_rejected =
    assert_violates("to_end_word", ["(disk_partition_field_comment, 3, 4)", "(disk_partition_field_comment, 3, 2)"])

  def test_a_descriptor_string_without_a_length_is_rejected =
    assert_violates("descriptor_string_length", without_line("disk_field_characters(disk_partition_field_name, 4)."))

  def test_a_fixed_field_past_the_comment_is_rejected =
    assert_violates("descriptor_fixed", ["disk_field_characters(disk_partition_field_name, 4).",
                                         "disk_field_characters(disk_partition_field_name, 16)."])

  def test_a_descriptor_that_does_not_fit_the_label_is_rejected =
    assert_violates("descriptor_room", ["disk_value(disk_partition_first_word, 130).",
                                        "disk_value(disk_partition_first_word, 767)."])

  # ---- The band header ----
  def test_a_header_word_the_reader_does_not_read_is_rejected =
    assert_violates("header_word_unread", ['"%SYS-COM-BAND-FORMAT")', '"%SYS-COM-BAND-FORMATS")'])

  def test_two_header_words_of_one_name_are_rejected =
    assert_violates("header_word_twice", ['"%SYS-COM-HIGHEST-VIRTUAL-ADDRESS")', '"%SYS-COM-VALID-SIZE")'])

  def test_a_missing_header_word_is_rejected =
    assert_violates("header_word_missing", without("disk_header_word_sys_com_desired_microcode_version(_word)?"))

  def test_a_header_word_read_another_way_is_rejected =
    assert_violates("header_read", ["disk_header_word_sys_com_band_format_word, 8, low_halfword)",
                                    "disk_header_word_sys_com_band_format_word, 8, page_number)"])

  def test_a_header_word_past_the_block_is_rejected =
    assert_violates("header_in_block", ["disk_header_word_sys_com_highest_virtual_address_word, 25,",
                                        "disk_header_word_sys_com_highest_virtual_address_word, 256,"])

  def test_an_unknown_format_flag_is_rejected =
    assert_violates("format_flag", ['"COMPRESSED-FORMAT-P", 512', '"COMPRESSED-P", 512'])

  def test_a_missing_format_flag_is_rejected =
    assert_violates("format_missing", without("disk_band_format_incremental_band_p"))

  # ---- The band layout ----
  def test_a_missing_band_layout_is_rejected = assert_violates("layout_missing", without("disk_band_layout_incremental"))

  def test_an_unknown_band_layout_is_rejected =
    assert_match(/disk_layout_kind/, rejection(["regionwise, 512,", "pagewise, 512,"]))

  def test_a_layout_value_that_is_no_format_is_rejected =
    assert_violates("layout_format", ["regionwise, 512,", "regionwise, 514,"])

  def test_a_page_field_away_from_the_shift_is_rejected =
    assert_violates("page_shift", ["0o77777777, 8,", "0o77777777, 9,"])

  def test_a_page_that_is_not_a_block_is_rejected =
    assert_violates("page_is_block", ["disk_bits(disk_band_page_field, 8, 16).", "disk_bits(disk_band_page_field, 9, 16)."])

  def test_rounding_to_less_than_a_page_is_rejected =
    assert_violates("page_round", ["disk_value(disk_band_page_round, 255).", "disk_value(disk_band_page_round, 127)."])

  def test_a_field_past_the_word_is_rejected =
    assert_violates("bits_fit", ["disk_bits(disk_band_pointer_field, 0, 25).", "disk_bits(disk_band_pointer_field, 8, 25)."])

  def test_an_empty_table_window_is_rejected =
    assert_violates("table_window", ["disk_value(disk_band_table_window_end_page, 16).",
                                     "disk_value(disk_band_table_window_end_page, 7)."])

  def test_a_table_window_among_the_low_pages_is_rejected =
    assert_violates("window_low_pages", ["disk_value(disk_band_table_window_first_page, 7).",
                                         "disk_value(disk_band_table_window_first_page, 2)."])

  def test_a_system_communication_page_past_the_low_pages_is_rejected =
    assert_violates("system_communication_page", ["disk_value(disk_band_system_communication_address, 256).",
                                                  "disk_value(disk_band_system_communication_address, 1024)."])

  def test_an_origin_pointer_past_its_page_is_rejected =
    assert_violates("origin_in_page", ['"%SYS-COM-AREA-ORIGIN-PNTR", 0)', '"%SYS-COM-AREA-ORIGIN-PNTR", 256)'])

  def test_a_missing_area_is_rejected = assert_violates("area_missing", without("disk_area_microcode"))

  def test_an_unknown_area_role_is_rejected =
    assert_match(/disk_area_role/, rejection(["(disk_area_bits, bits,", "(disk_area_bits, flags,"]))

  def test_a_space_type_past_its_field_is_rejected =
    assert_violates("space_kind_fits", ['"%REGION-SPACE-COPY", 12)', '"%REGION-SPACE-COPY", 16)'])

  def test_two_space_types_of_one_value_are_rejected =
    assert_match(/2 rows for/, rejection(['"%REGION-SPACE-COPY", 12)', '"%REGION-SPACE-COPY", 11)']))

  def test_a_free_value_that_is_no_space_type_is_rejected =
    assert_violates("space_free", ["disk_value(disk_band_space_type_free, 0).", "disk_value(disk_band_space_type_free, 13)."])

  # ---- Against the release's documents ----
  def test_a_cited_file_with_another_digest_than_the_documents_is_rejected =
    assert_match(/2 rows for/, rejection(['cited_file("sys/ucadr/uc-cold-disk.lisp", "e3bd8ec7',
                                          'cited_file("sys/ucadr/uc-cold-disk.lisp", "f3bd8ec7']))

  def test_a_table_of_another_release_is_rejected =
    assert_match(/archive/, rejection(['archive("sys-100-0.tar.gz", "349e5fc0', 'archive("sys-100-0.tar.gz", "449e5fc0']))

  def test_every_constraint_has_a_negative_case
    labels = File.read(File.join(PROFILE, "rules/disk.dl")).scan(/^(\w+) :: /).flatten.uniq
    assert_empty labels.reject { File.read(__FILE__).include?("assert_violates(\"#{_1}\"") }
  end

  private

  def without_line(line) = [line + "\n", ""]
end
