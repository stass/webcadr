# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/word"
require_relative "fact_text"

# The checks Datalog makes of the word table: each constraint of
# rules/word.dl, and each declaration that stands for a check, has a
# hand-broken copy of word.dl that draws it (docs/profile-datalog.md
# section 7). The shared metadata constraints have theirs in
# test_device_rules.rb and test_metadata_rules.rb.
class TestWordRules < Minitest::Test
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TEXT = FactText.flatten(File.read(File.join(PROFILE, "word.dl")), columns: FactText.profile_columns(PROFILE)).freeze
  CDR_CODE = 'named_value(word_field_q_cdr_code, word_q_fields, 0, "%%Q-CDR-CODE", 0o3602).'
  SIGN_BIT = '"%%Q-BOXED-SIGN-BIT", 0o3001)'
  HEADER_TYPE = '"%%HEADER-TYPE-FIELD", 0o2305)'
  PER_Q = "array_type_value(word_elements_per_q_art_q, 1)."
  BITS = "array_type_value(word_bits_per_element_art_string, 8)."
  FIXNUM = "fixnum(word_fixnum, 25, -16777216, 16777215)."

  # word.dl's text with each [from, to] edit made; every from must occur.
  def edited(edits) =
    edits.reduce(TEXT) do |text, (from, to)|
      from.is_a?(Regexp) ? assert_match(from, text) : assert_includes(text, from)
      from.is_a?(Regexp) ? text.gsub(from, to) : text.sub(from, to)
    end

  # The error loading the edited facts raises.
  def rejection(*edits)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "word.dl")
      File.write(path, edited(edits))
      assert_raises(LM::Datalog::Error) { LM::Word.load(PROFILE, word: path) }.message
    end
  end

  def assert_violates(label, *edits) = assert_match(/constraint #{label} violated/, rejection(*edits))

  # An edit that removes every line naming the fact id.
  def dropping(id) = [/^.*\(#{id}, .*\n/, ""]

  def test_the_table_loads_with_every_list
    model = LM::Word.load(PROFILE)
    assert_equal 11, model.lists.size
    assert_equal 25, model.fixnum.bits
    assert_equal 3, model.codes(:word_cdr_codes).fetch("CDR-NEXT")
  end

  # ---- Lists and their kinds ----

  def test_a_list_the_facts_lack_is_rejected =
    assert_match(/word_array_misc/, rejection(['source(word_array_misc, list, "ARRAY-MISC-VALUES").' + "\n", ""]))

  def test_codes_of_a_list_that_is_no_enumeration_are_rejected =
    assert_violates("enumerated_kind", ["word_code_cdr_next, word_cdr_codes", "word_code_cdr_next, word_q_fields"])

  def test_an_assignment_of_a_list_that_is_no_enumeration_is_rejected =
    assert_violates("assigned_kind", ["word_cdr_codes_assignment, word_cdr_codes", "word_cdr_codes_assignment, word_q_fields"])

  def test_a_named_value_in_an_enumeration_is_rejected =
    assert_violates("named_kind", ["word_field_q_cdr_code, word_q_fields", "word_field_q_cdr_code, word_cdr_codes"])

  def test_an_array_type_entry_in_another_list_is_rejected =
    assert_violates("entry_kind", ["word_elements_per_q_art_q, word_array_elements_per_q",
                                   "word_elements_per_q_art_q, word_q_fields"])

  # Drops every entry of ARRAY-MISC-VALUES (and the other ARRAY- values).
  def test_an_empty_list_is_rejected =
    assert_violates("empty_list", [/^.*\(word_value_array_[a-z_]+, .*\n/, ""])

  # ---- Enumerations ----

  def test_an_enumeration_without_assignment_is_rejected = assert_violates("unassigned", dropping("word_cdr_codes_assignment"))

  def test_an_assignment_from_another_init_is_rejected =
    assert_violates("assign_init", ["word_cdr_codes, 0, 0, 1)", "word_cdr_codes, 0, 1, 1)"])

  def test_an_assignment_by_another_delta_is_rejected =
    assert_violates("assign_delta", ["word_cdr_codes, 0, 0, 1)", "word_cdr_codes, 0, 0, 2)"])

  def test_codes_with_a_gap_are_rejected = assert_violates("code_gap", ['"CDR-NEXT", 3)', '"CDR-NEXT", 5)'])

  def test_a_repeated_code_is_rejected = assert_match(/2 rows/, rejection(['"CDR-NEXT", 3)', '"CDR-NEXT", 2)']))

  def test_a_repeated_name_is_rejected = assert_match(/2 rows/, rejection(['"CDR-NEXT", 3)', '"CDR-NIL", 3)']))

  def test_a_code_field_the_table_lacks_is_rejected =
    assert_violates("stored_field", ['"%%HEADER-TYPE-FIELD"', '"%%HEADER-TYPE-FIELX"'])

  def test_more_codes_than_the_field_holds_are_rejected =
    assert_violates("code_fits", [/(word_code_cdr_next, word_cdr_codes, "CDR-NEXT"), 3\)/, '\1, 4)'],
                    ['"CDR-NIL", 2)', '"CDR-NIL", 3)'])

  def test_a_shifted_code_that_is_no_fixnum_is_rejected =
    assert_violates("code_fixnum", ["word_array_types, 19, 0, 1)", "word_array_types, 31, 0, 1)"])

  def test_a_shift_past_bit_31_is_rejected =
    assert_match(/outside 0\.\.31/, rejection(["word_array_types, 19, 0, 1)", "word_array_types, 32, 0, 1)"]))

  # ---- Named values and byte specifiers ----

  def test_ordinals_with_a_gap_are_rejected =
    assert_violates("value_gap", ["word_q_fields, 0, \"%%Q-CDR-CODE\"", "word_q_fields, 40, \"%%Q-CDR-CODE\""])

  def test_a_negative_ppss_is_rejected = assert_violates("ppss_sign", ['"%%Q-CDR-CODE", 0o3602', '"%%Q-CDR-CODE", -0o3602'])

  def test_a_field_of_no_bits_is_rejected = assert_violates("field_size", [CDR_CODE, CDR_CODE.sub("0o3602", "0o3600")])

  def test_a_field_past_bit_31_is_rejected = assert_violates("field_in_word", [CDR_CODE, CDR_CODE.sub("0o3602", "0o3702")])

  def test_a_byte_specifier_named_in_two_lists_is_rejected =
    assert_match(/2 rows for name=/, rejection(['"%%ARRAY-LEADER-LENGTH", 0o22', '"%%HEADER-REST-FIELD", 0o22']))

  def test_a_missing_sign_bit_is_rejected = assert_violates("field_missing", [SIGN_BIT, SIGN_BIT.sub("BIT", "BIX")])

  def test_overlapping_word_fields_are_rejected =
    assert_violates("word_overlap", [CDR_CODE, CDR_CODE.sub("0o3602", "0o3502")])

  def test_word_fields_that_leave_a_bit_uncovered_are_rejected =
    assert_violates("word_gap", [CDR_CODE, CDR_CODE.sub("0o3602", "0o3601")])

  def test_overlapping_fields_of_a_header_layout_are_rejected =
    assert_violates("header_overlap", ['"%%HEADER-REST-FIELD", 0o23)', '"%%HEADER-REST-FIELD", 0o24)'])

  def test_a_header_field_below_the_pointer_field_is_rejected =
    assert_violates("header_below", ['"%%Q-POINTER", 0o31)', '"%%Q-POINTER", 0o130)'])

  def test_a_header_field_above_the_pointer_field_is_rejected =
    assert_violates("header_above", [HEADER_TYPE, HEADER_TYPE.sub("0o2305", "0o2406")])

  # ---- Per-array-type values ----

  def test_an_entry_for_an_unknown_array_type_is_rejected =
    assert_violates("entry_type", ['word_array_elements_per_q, 0, "ART-Q")', 'word_array_elements_per_q, 0, "ART-ZZ")'])

  def test_an_array_type_given_twice_is_rejected =
    assert_match(/2 rows/, rejection(['word_array_elements_per_q, 1, "ART-STRING")', 'word_array_elements_per_q, 1, "ART-Q")']))

  def test_entries_with_a_gap_are_rejected =
    assert_violates("entry_gap", ['word_array_elements_per_q, 0, "ART-Q")', 'word_array_elements_per_q, 30, "ART-Q")'])

  def test_a_value_below_its_c_type_is_rejected = assert_violates("value_low", [PER_Q, PER_Q.sub(", 1)", ", -129)")])

  def test_a_value_above_its_c_type_is_rejected = assert_violates("value_high", [BITS, BITS.sub(", 8)", ", 33)")])

  def test_a_zero_value_is_rejected = assert_violates("value_zero", [PER_Q, PER_Q.sub(", 1)", ", 0)")])

  def test_nil_where_the_list_needs_a_value_is_rejected = assert_violates("value_nil", [PER_Q + "\n", ""])

  # ---- The fixnum range ----

  def test_a_fixnum_width_other_than_the_pointer_fields_is_rejected =
    assert_violates("fixnum_bits", [FIXNUM, "fixnum(word_fixnum, 24, -8388608, 8388607)."])

  def test_a_wide_sign_bit_is_rejected = assert_violates("sign_size", [SIGN_BIT, SIGN_BIT.sub("0o3001", "0o3002")])

  def test_a_sign_bit_below_the_top_of_the_pointer_is_rejected =
    assert_violates("sign_on_top", [SIGN_BIT, SIGN_BIT.sub("0o3001", "0o2701")])

  def test_a_wrong_minimum_is_rejected = assert_violates("fixnum_min", [FIXNUM, FIXNUM.sub("-16777216", "-16777215")])

  def test_a_wrong_maximum_is_rejected = assert_violates("fixnum_max", [FIXNUM, FIXNUM.sub("16777215)", "16777214)")])

  def test_a_fixnum_that_is_not_derived_is_rejected =
    assert_violates("fixnum_derived", ["status(word_fixnum, derived).\n", "status(word_fixnum, unverified).\n"])

  def test_a_missing_fixnum_is_rejected = assert_match(/fixnum/, rejection(dropping("word_fixnum")))

  def test_an_unproven_list_is_rejected =
    assert_violates("word_unproven", [PER_Q, "#{PER_Q}\nstatus(word_q_fields, unverified).\nconfirm(word_q_fields, \"E1: look\")."])

  def test_an_unproven_entry_is_rejected =
    assert_violates("word_unproven", [PER_Q, "#{PER_Q}\nstatus(word_code_dtp_trap, unverified).\n" \
                                             "confirm(word_code_dtp_trap, \"E1: look\")."])
end
