# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/word"
require_relative "strata_findings"

# The checks Strata makes of the word table: each constraint of
# strata/rules/word.dl, and each declaration that stands for a check, has
# an edit of the checked table that draws it (docs/profile-datalog.md
# section 7). An edit is made in memory to the one database the facts
# files give, and the test names the complete list of findings the edited
# database has (StrataFindings says what that list cannot show). The
# shared metadata constraints have theirs in test_strata_device_rules.rb
# and test_strata_layout_rules.rb.
class TestWordRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Word.program(PROFILE)
  TABLE = LM::Word.database(PROFILE, program: PROGRAM)
  RULES = File.read(File.join(PROFILE, "strata", "rules", "word.dl")).freeze
  QCOM = "sys/cold/qcom.lisp"

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_with_every_list
    model = LM::Word.load(PROFILE)
    assert_equal 11, model.lists.size
    assert_equal 25, model.fixnum.bits
    assert_equal 3, model.codes(:word_cdr_codes).fetch("CDR-NEXT")
  end

  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::Word.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end

  # ---- Declarations ----

  # The list is gone with its entries; the constraints that read word_list,
  # empty_list among them, are skipped (LANGUAGE.md R50).
  def test_a_list_the_facts_lack_is_rejected =
    assert_finds [[:dangling, :word_list, :list]], dropping(:word_array_misc, *entry_ids(:word_array_misc))

  def test_a_code_outside_its_range_is_rejected =
    assert_finds [[:misfit, :enumerated, :code]], changed(cdr_next, code: 65_536)

  def test_a_negative_code_is_rejected = assert_finds [[:misfit, :enumerated, :code]], changed(cdr_next, code: -1)

  def test_a_negative_shift_is_rejected = assert_finds [[:misfit, :assign_values, :shift]], changed(cdr_assignment, shift: -1)

  def test_a_negative_named_value_ordinal_is_rejected =
    assert_finds [[:misfit, :named_value, :ordinal]], changed(byte_size, ordinal: -1)

  def test_a_negative_entry_ordinal_is_rejected =
    assert_finds [[:misfit, :array_type_entry, :ordinal]], changed(per_q_entry("ART-COMPLEX-FPS-FLOAT"), ordinal: -1)

  def test_a_repeated_code_is_rejected =
    assert_finds [[:duplicate, :enumerated, { list: :word_cdr_codes, code: 2 }]], changed(cdr_next, code: 2)

  def test_a_repeated_name_is_rejected =
    assert_finds [[:duplicate, :enumerated, { list: :word_cdr_codes, name: "CDR-NIL" }]],
                 changed(cdr_next, name: "CDR-NIL")

  def test_two_codes_of_one_id_are_rejected =
    assert_finds [[:duplicate, :enumerated, { id: :word_code_cdr_nil }]],
                 TABLE.with(fresh(:enumerated, id: :word_code_cdr_nil, list: :word_data_types, name: "DTP-EXTRA", code: 29))

  def test_a_shift_past_bit_31_is_rejected = assert_finds [[:misfit, :assign_values, :shift]], changed(array_types_assignment, shift: 32)

  def test_two_assignments_of_one_list_are_rejected =
    assert_finds [[:duplicate, :assign_values, { list: :word_cdr_codes }]],
                 TABLE.with(*cited(fresh(:assign_values, id: :word_cdr_codes_again, list: :word_cdr_codes, shift: 0, init: 0,
                                                         delta: 1)))

  # Every enumeration has its assignment, so the second one of an id is
  # also a second one of its list.
  def test_two_assignments_of_one_id_are_rejected =
    assert_finds [[:duplicate, :assign_values, { id: :word_cdr_codes_assignment }],
                  [:duplicate, :assign_values, { list: :word_cdr_codes }]],
                 TABLE.with(fresh(:assign_values, id: :word_cdr_codes_assignment, list: :word_cdr_codes, shift: 1,
                                                  init: 0, delta: 1))

  def test_a_named_value_wider_than_a_c_int_is_rejected =
    assert_finds [[:misfit, :named_value, :value]], changed(misc_value, value: 0o20000000000)

  def test_a_named_value_of_int32_min_is_rejected =
    assert_finds [[:misfit, :named_value, :value]], changed(misc_value, value: -0o20000000000)

  def test_a_named_value_ordinal_outside_its_range_is_rejected =
    assert_finds [[:misfit, :named_value, :ordinal]], changed(byte_size, ordinal: 65_536)

  def test_two_named_values_of_one_id_are_rejected =
    assert_finds [[:duplicate, :named_value, { id: :word_field_q_cdr_code }]],
                 TABLE.with(fresh(:named_value, id: :word_field_q_cdr_code, list: :word_q_fields, ordinal: 24, name: "Y",
                                                value: 1))

  def test_two_named_values_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :named_value, { list: :word_q_fields, ordinal: 22 }]], changed(byte_size, ordinal: 22)

  def test_a_name_given_twice_in_a_list_is_rejected =
    assert_finds [[:duplicate, :named_value, { list: :word_q_fields, name: "%%BYTE-SPECIFIER-POSITION" }]],
                 changed(byte_size, name: "%%BYTE-SPECIFIER-POSITION")

  def test_an_array_type_given_twice_is_rejected =
    assert_finds [[:duplicate, :array_type_entry, { list: :word_array_elements_per_q, array_type: "ART-Q" }]],
                 changed(per_q_entry("ART-STRING"), array_type: "ART-Q")

  def test_two_entries_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :array_type_entry, { list: :word_array_elements_per_q, ordinal: 17 }]],
                 changed(per_q_entry("ART-COMPLEX-FPS-FLOAT"), ordinal: 17)

  def test_an_entry_ordinal_outside_its_range_is_rejected =
    assert_finds [[:misfit, :array_type_entry, :ordinal]], changed(per_q_entry("ART-COMPLEX-FPS-FLOAT"), ordinal: 65_536)

  def test_two_entries_of_one_id_are_rejected =
    assert_finds [[:duplicate, :array_type_entry, { id: :word_elements_per_q_art_q }]],
                 TABLE.with(fresh(:array_type_entry, id: :word_elements_per_q_art_q, list: :word_array_elements_per_q,
                                                     ordinal: 19, array_type: "ART-Y"))

  def test_two_values_of_one_entry_are_rejected =
    assert_finds [[:duplicate, :array_type_value, { entry: :word_elements_per_q_art_q }]],
                 TABLE.with(fresh(:array_type_value, entry: :word_elements_per_q_art_q, value: 2))

  def test_a_value_of_no_entry_is_rejected =
    assert_finds [[:dangling, :array_type_value, :entry]], TABLE.with(fresh(:array_type_value, entry: :word_nothing, value: 1))

  def test_a_missing_fixnum_is_rejected = assert_finds [[:missing, :fixnum, {}]], dropping(:word_fixnum)

  def test_a_fixnum_wider_than_53_bits_is_rejected = assert_finds [[:misfit, :fixnum, :bits]], changed(fixnum, bits: 54)

  def test_a_fixnum_of_no_bits_is_rejected = assert_finds [[:misfit, :fixnum, :bits]], changed(fixnum, bits: 0)

  def test_two_fixnums_are_rejected =
    assert_finds [[:duplicate, :fixnum, {}]],
                 TABLE.with(fresh(:fixnum, id: :word_fixnum, bits: 26, min: -33_554_432, max: 33_554_431))

  # fact, which reads word_fact, is skipped (LANGUAGE.md R50).
  def test_one_id_of_two_relations_is_rejected =
    assert_finds [[:duplicate, :word_fact, { name: :word_code_cdr_nil }]],
                 TABLE.with(fresh(:named_value, id: :word_code_cdr_nil, list: :word_q_fields, ordinal: 24, name: "X", value: 1))

  # ---- Lists and their kinds ----

  def test_codes_of_a_list_that_is_no_enumeration_are_rejected =
    assert_finds [:enumerated_kind], changed(cdr_next, list: :word_q_fields, code: 0)

  def test_an_assignment_of_a_list_that_is_no_enumeration_is_rejected =
    assert_finds [:assigned_kind],
                 TABLE.with(*cited(fresh(:assign_values, id: :word_q_fields_assignment, list: :word_q_fields, shift: 0,
                                                         init: 0, delta: 1)))

  def test_a_named_value_in_an_enumeration_is_rejected =
    assert_finds [:named_kind], changed(byte_size, list: :word_cdr_codes, ordinal: 0)

  def test_an_array_type_entry_in_another_list_is_rejected =
    assert_finds [:entry_kind], changed(per_q_entry("ART-COMPLEX-FPS-FLOAT"), list: :word_q_fields, ordinal: 0)

  def test_an_empty_list_is_rejected = assert_finds [:empty_list], dropping(*entry_ids(:word_array_misc))

  # ---- Enumerations ----

  def test_an_enumeration_without_assignment_is_rejected =
    assert_finds [:unassigned], dropping(:word_cdr_codes_assignment)

  def test_an_assignment_from_another_init_is_rejected = assert_finds [:assign_init], changed(cdr_assignment, init: 1)

  def test_an_assignment_by_another_delta_is_rejected = assert_finds [:assign_delta], changed(cdr_assignment, delta: 2)

  def test_codes_with_a_gap_are_rejected = assert_finds [:code_gap], changed(code("DTP-CHARACTER"), code: 30)

  def test_a_code_field_the_table_lacks_is_rejected =
    assert_finds [:stored_field], changed(named("%%HEADER-TYPE-FIELD"), name: "%%HEADER-TYPE-FIELX")

  def test_more_codes_than_the_field_holds_are_rejected =
    assert_finds [:code_fits],
                 TABLE.with(*cited(fresh(:enumerated, id: :word_code_cdr_extra, list: :word_cdr_codes, name: "CDR-EXTRA",
                                                      code: 4)))

  # Shifted by 20, each array type code from 16 to 19 passes the fixnum
  # maximum; no code that fits the field does at the release shift of 19.
  def test_a_shifted_code_that_is_no_fixnum_is_rejected =
    assert_finds [:code_fixnum] * 4, changed(array_types_assignment, shift: 20)

  # ---- Named values and byte specifiers ----

  def test_ordinals_with_a_gap_are_rejected = assert_finds [:value_gap], changed(byte_size, ordinal: 25)

  # A negative PPSS also has a size below 1.
  def test_a_negative_ppss_is_rejected = assert_finds %i[ppss_sign field_size], changed(byte_size, value: -0o6)

  def test_a_field_of_no_bits_is_rejected = assert_finds [:field_size], changed(byte_size, value: 0o0)

  def test_a_field_past_bit_31_is_rejected = assert_finds [:field_in_word], changed(byte_size, value: 0o3702)

  def test_a_byte_specifier_named_in_two_lists_is_rejected =
    assert_finds [[:duplicate, :field_named, { name: "%%HEADER-REST-FIELD" }]],
                 changed(named("%%ARRAY-LEADER-LENGTH"), name: "%%HEADER-REST-FIELD")

  def test_a_missing_sign_bit_is_rejected = assert_finds [:field_missing], changed(sign_bit, name: "%%Q-BOXED-SIGN-BIX")

  def test_overlapping_word_fields_are_rejected = assert_finds [:word_overlap], changed(cdr_code, value: 0o3503)

  # The narrowed CDR-code field no longer holds codes 2 and 3.
  def test_word_fields_that_leave_a_bit_uncovered_are_rejected = assert_finds %i[code_fits code_fits word_gap], changed(cdr_code, value: 0o3601)

  def test_overlapping_fields_of_a_header_layout_are_rejected =
    assert_finds [:header_overlap], changed(named("%%HEADER-REST-FIELD"), value: 0o24)

  # The pointer field moved off bit 0 leaves the bit uncovered and is a
  # bit narrower than the fixnum, and each of the three header fields at
  # bit 0 lies below it.
  def test_a_header_field_below_the_pointer_field_is_rejected =
    assert_finds %i[word_gap header_below header_below header_below fixnum_bits], changed(named("%%Q-POINTER"), value: 0o130)

  def test_a_header_field_above_the_pointer_field_is_rejected =
    assert_finds [:header_above], changed(named("%%HEADER-TYPE-FIELD"), value: 0o2406)

  # ---- Per-array-type values ----

  def test_an_entry_for_an_unknown_array_type_is_rejected =
    assert_finds [:entry_type], changed(per_q_entry("ART-Q"), array_type: "ART-ZZ")

  def test_entries_with_a_gap_are_rejected = assert_finds [:entry_gap], changed(per_q_entry("ART-COMPLEX-FPS-FLOAT"), ordinal: 20)

  def test_a_value_below_its_c_type_is_rejected = assert_finds [:value_low], changed(per_q_value, value: -129)

  def test_a_value_above_its_c_type_is_rejected = assert_finds [:value_high], changed(bits_value, value: 33)

  def test_a_zero_value_is_rejected = assert_finds [:value_zero], changed(per_q_value, value: 0)

  def test_nil_where_the_list_needs_a_value_is_rejected = assert_finds [:value_nil], TABLE.without(per_q_value)

  # ---- The fixnum range ----

  def test_a_fixnum_width_other_than_the_pointer_fields_is_rejected =
    assert_finds [:fixnum_bits], changed(fixnum, bits: 26, min: -33_554_432, max: 33_554_431)

  def test_a_wide_sign_bit_is_rejected = assert_finds [:sign_size], changed(sign_bit, value: 0o3002)

  def test_a_sign_bit_below_the_top_of_the_pointer_is_rejected = assert_finds [:sign_on_top], changed(sign_bit, value: 0o2701)

  def test_a_wrong_minimum_is_rejected = assert_finds [:fixnum_min], changed(fixnum, min: -16_777_215)

  def test_a_wrong_maximum_is_rejected = assert_finds [:fixnum_max], changed(fixnum, max: 16_777_214)

  # Only a derived fact rests on the facts it is derived from, so the
  # unverified fixnum also has no evidence.
  def test_a_fixnum_that_is_not_derived_is_rejected =
    assert_finds %i[cited fixnum_derived], changed(stated(:status, fact: :word_fixnum), status: :unverified)

  def test_an_unproven_list_is_rejected = assert_finds [:word_unproven], unverified(:word_q_fields)

  def test_an_unproven_entry_is_rejected = assert_finds [:word_unproven], unverified(:word_code_dtp_trap)

  # ---- Coverage ----

  # Every constraint is named in the expected findings of some case: a
  # :label symbol, or a word of an %i[...] list, in the first line of an
  # assert_finds.
  def test_every_constraint_has_a_case
    lines = File.read(__FILE__).scan(/assert_finds (.*)$/).flatten
    named = lines.flat_map { [*_1.scan(/(?<![\w:]):(\w+)/).flatten, *_1.scan(/%i\[([^\]]*)\]/).flatten.flat_map(&:split)] }
    labels = RULES.scan(/^\s*forbid (\w+)/).flatten
    refute_empty labels
    assert_equal [], labels - named, "a constraint without a case"
  end

  private

  # The one stated row of relation with the key's values.
  def stated(relation, **key) = TABLE.fetch(relation, **key)

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = PROGRAM[relation].row.new(**values)

  # A fresh fact with a citation, as the extractor writes every fact.
  def cited(row) = [row, fresh(:cite_line, fact: row.id, file: QCOM, line: 1)]

  def changed(row, **columns) = TABLE.replace(row, row.with(**columns))

  # The table without every row the facts state whose first column is one
  # of ids: a fact with its cite_line, status and confirm rows, which name
  # it first. Rows the rules state or derive (fixed_relations) stay.
  def dropping(*ids) =
    TABLE.without(*PROGRAM.relations.each_key.reject { PROGRAM.fixed_relations.key?(_1) }
                          .flat_map { |name| TABLE.rows(name).select { ids.include?(_1.deconstruct.first) } })

  # The table with fact marked unverified, with a confirm.
  def unverified(fact) = TABLE.with(fresh(:status, fact:, status: :unverified), fresh(:confirm, fact:, text: "E1: look"))

  def entry_ids(list) = TABLE.rows(:named_value).select { _1.list == list }.map(&:id)

  def code(name) = stated(:enumerated, name:)
  def named(name) = stated(:named_value, name:)
  def per_q_entry(array_type) = stated(:array_type_entry, list: :word_array_elements_per_q, array_type:)
  def cdr_next = code("CDR-NEXT")
  def cdr_assignment = stated(:assign_values, list: :word_cdr_codes)
  def array_types_assignment = stated(:assign_values, list: :word_array_types)
  def cdr_code = named("%%Q-CDR-CODE")
  def sign_bit = named("%%Q-BOXED-SIGN-BIT")
  def byte_size = named("%%BYTE-SPECIFIER-SIZE")
  def misc_value = stated(:named_value, list: :word_array_misc, ordinal: 0)
  def per_q_value = stated(:array_type_value, entry: :word_elements_per_q_art_q)
  def bits_value = stated(:array_type_value, entry: :word_bits_per_element_art_string)
  def fixnum = TABLE.fetch(:fixnum)
end
