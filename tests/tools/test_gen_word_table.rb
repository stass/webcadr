# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/word_table"

# An invented miniature word table and builders for its entries: the section
# names are the real ones, the layout and the entries are made up.
module MiniWordTable
  module_function

  def citation(line) = {file: "cold/mini.lisp", line:, sha256: "0" * 64}

  def section(list, entries, shift: nil) =
    {list:, citation: citation(1), **(shift ? {assignment: {shift:, init: 0, delta: 1}} : {}), entries:}

  def enum(names, shift: 0) =
    names.each_with_index.map { |name, code| {name:, code:, value: code << shift, citation: citation(2)} }

  def spec(name, position, size) =
    {name:, value: position * 64 + size, position:, size:, citation: citation(3)}

  def value(name, value) = {name:, value:, citation: citation(4)}

  # A valid table: a 24-bit pointer under a 6-bit data type.
  BASE = {
    table: "word",
    archive: {name: "mini.tar.gz", sha256: "0" * 64},
    data_types: section("Q-DATA-TYPES", enum(%w[DTP-A DTP-B DTP-C]), shift: 0),
    cdr_codes: section("Q-CDR-CODES", enum(%w[CDR-X CDR-Y]), shift: 0),
    q_fields: section("Q-FIELD-VALUES", [
      spec("%%Q-CDR-CODE", 30, 2), spec("%%Q-BOXED-SIGN-BIT", 23, 1),
      spec("%%Q-DATA-TYPE", 24, 6), spec("%%Q-POINTER", 0, 24), value("%Q-LIMIT", 63)
    ]),
    fixnum: {status: "derived", bits: 24, min: -(2**23), max: 2**23 - 1, rule: "two's complement",
             derived_from: [], confirm: "E1: read the limits"},
    header_types: section("Q-HEADER-TYPES", enum(%w[%HEADER-TYPE-A %HEADER-TYPE-B]), shift: 0),
    header_fields: section("HEADER-FIELD-VALUES", [spec("%%HEADER-TYPE-FIELD", 19, 5), spec("%%HEADER-REST-FIELD", 0, 19)]),
    array_types: section("ARRAY-TYPES", enum(%w[ART-A ART-B], shift: 19), shift: 19),
    array_fields: section("ARRAY-FIELD-VALUES", [spec("%%ARRAY-TYPE-FIELD", 19, 5)]),
    array_leader_fields: section("ARRAY-LEADER-FIELD-VALUES", [spec("%%ARRAY-LEADER-LENGTH", 0, 18)]),
    array_misc: section("ARRAY-MISC-VALUES", [value("ARRAY-SHIFT", -4)]),
    array_elements_per_q: section("ARRAY-ELEMENTS-PER-Q", [value("ART-A", 2), value("ART-B", -2)]),
    array_bits_per_element: section("ARRAY-BITS-PER-ELEMENT", [value("ART-A", 16), value("ART-B", nil)])
  }.freeze
end

# Runs the word-table header generator on MiniWordTable and on broken copies.
class TestGenWordTable < Minitest::Test
  include MiniWordTable

  G = LM::Gen::WordTable

  def generate(table = BASE) = G.call(table, profile: "mini")

  def with_entries(key, entries) = BASE.merge(key => BASE.fetch(key).merge(entries:))

  def assert_rejected(table, message)
    error = assert_raises(LM::Error) { generate(table) }
    assert_match message, error.message
  end

  def test_enumerated_names_become_their_codes_and_a_count
    out = generate
    assert_includes out, "#define LM_DTP_B 1\n"
    assert_includes out, "#define LM_DATA_TYPE_COUNT 3\n"
    assert_includes out, "#define LM_CDR_CODE_COUNT 2\n"
    assert_includes out, "#define LM_HEADER_TYPE_B 1\n"
    assert_includes out, "#define LM_ART_B 1\n"
  end

  def test_byte_specifiers_give_position_size_and_in_place_mask
    out = generate
    assert_includes out, "#define LM_Q_POINTER_POS 0\n#define LM_Q_POINTER_SIZE 24\n#define LM_Q_POINTER_MASK 0x00ffffffu\n"
    assert_includes out, "#define LM_Q_CDR_CODE_MASK 0xc0000000u\n"
  end

  def test_plain_values_keep_their_sign
    out = generate
    assert_includes out, "#define LM_Q_LIMIT 63\n"
    assert_includes out, "#define LM_ARRAY_SHIFT (-4)\n"
  end

  def test_fixnum_range_carries_its_derivation
    out = generate
    assert_includes out, "/* The fixnum range. */\n/* derived: two's complement; confirm: E1: read the limits */\n" \
                         "#define LM_FIXNUM_BITS 24\n#define LM_FIXNUM_MIN (-8388608)\n"
    assert_includes out, "#define LM_FIXNUM_MAX 8388607\n"
  end

  def test_element_tables_are_indexed_by_array_type_with_null_as_zero
    out = generate
    assert_includes out, "static const int8_t lm_array_elements_per_q[1u << LM_ARRAY_TYPE_FIELD_SIZE] = {\n\t[LM_ART_A] = 2,\n\t[LM_ART_B] = -2,\n};"
    assert_includes out, "\t[LM_ART_B] = 0,\n"
  end

  def test_unverified_entries_are_marked_in_a_comment
    entry = value("%Q-LIMIT", 63).merge(status: "unverified", confirm: "E9: count them")
    out = generate(with_entries(:q_fields, [*BASE[:q_fields][:entries][0, 4], entry]))
    assert_includes out, "/* UNVERIFIED; confirm: E9: count them */\n#define LM_Q_LIMIT 63\n"
  end

  def test_output_is_ascii_and_names_the_profile
    out = generate
    assert out.ascii_only?
    assert_includes out, "from profiles/mini/word.json"
  end

  def test_rejects_overlapping_word_fields
    fields = [spec("%%Q-CDR-CODE", 29, 2), spec("%%Q-BOXED-SIGN-BIT", 23, 1),
              spec("%%Q-DATA-TYPE", 24, 6), spec("%%Q-POINTER", 0, 24)]
    assert_rejected with_entries(:q_fields, fields), /%%Q-CDR-CODE and %%Q-DATA-TYPE overlap/
  end

  def test_rejects_word_fields_not_summing_to_32_bits
    fields = [spec("%%Q-CDR-CODE", 30, 2), spec("%%Q-BOXED-SIGN-BIT", 22, 1),
              spec("%%Q-DATA-TYPE", 24, 6), spec("%%Q-POINTER", 0, 23)]
    assert_rejected with_entries(:q_fields, fields), /31 bits wide, not 32/
  end

  def test_rejects_overlapping_fields_of_a_header_layout
    fields = [spec("%%HEADER-TYPE-FIELD", 18, 5), spec("%%HEADER-REST-FIELD", 0, 19)]
    assert_rejected with_entries(:header_fields, fields), /header_fields: .* overlap/
  end

  def test_rejects_a_header_field_outside_the_pointer_field
    assert_rejected with_entries(:array_fields, [spec("%%ARRAY-TYPE-FIELD", 22, 5)]), /not inside %%Q-POINTER/
  end

  def test_rejects_a_missing_word_field_or_a_misplaced_sign_bit
    assert_rejected with_entries(:q_fields, BASE[:q_fields][:entries].reject { _1[:name] == "%%Q-POINTER" }),
                    /defines no %%Q-POINTER/
    fields = BASE[:q_fields][:entries].map { _1[:name] == "%%Q-BOXED-SIGN-BIT" ? spec("%%Q-BOXED-SIGN-BIT", 22, 1) : _1 }
    assert_rejected with_entries(:q_fields, fields), /not the top bit/
  end

  def test_rejects_malformed_entries_and_sections
    assert_rejected with_entries(:array_misc, [value("A", 1), "x"]), /array_misc: no entries, or an entry/
    assert_rejected with_entries(:array_misc, []), /array_misc: no entries/
    assert_rejected with_entries(:array_misc, [value("A", 2**31)]), /malformed value "A"/
    assert_rejected with_entries(:array_misc, [value("A", -(2**31))]), /malformed value "A"/
    assert_rejected with_entries(:array_fields, [{name: "%%ARRAY-TYPE-FIELD", value: 1}]), /malformed byte specifier/
    assert_rejected BASE.merge(cdr_codes: BASE[:cdr_codes].merge(assignment: "x")), /no assignment shift/
    assert_rejected BASE.merge(cdr_codes: BASE[:cdr_codes].merge(assignment: {shift: 10**9})), /no assignment shift/
    assert_rejected BASE.merge(array_misc: BASE[:array_misc].except(:citation)), /without list name or citation/
    assert_rejected BASE.merge(fixnum: {bits: "24"}), /fixnum: malformed/
  end

  def test_rejects_bad_profile_names
    ["", ".", "..", "a/b", nil].each do |profile|
      error = assert_raises(LM::Error) { G.call(BASE, profile:) }
      assert_match(/bad profile name/, error.message)
    end
  end

  def test_rejects_a_field_past_bit_31
    assert_rejected with_entries(:header_fields, [spec("%%HEADER-TYPE-FIELD", 30, 5)]), /does not fit/
  end

  def test_rejects_a_byte_specifier_whose_value_disagrees
    assert_rejected with_entries(:array_fields, [spec("%%ARRAY-TYPE-FIELD", 19, 5).merge(value: 1)]),
                    /not position\*64\+size/
  end

  def test_rejects_duplicate_names
    assert_rejected with_entries(:data_types, enum(%w[DTP-A DTP-A DTP-C])), /collide in C: LM_DTP_A/
    assert_rejected with_entries(:array_misc, [value("ARRAY-SHIFT", 1), value("ARRAY-SHIFT", 2)]), /collide/
  end

  def test_rejects_names_that_collide_once_converted
    assert_rejected with_entries(:array_misc, [value("Q-LIMIT", 1)]), /collide in C: LM_Q_LIMIT/
  end

  def test_rejects_names_that_are_not_identifiers
    %w[DTP-A* 1DTP dtp-a DTP--A %%%DTP].each do |name|
      assert_rejected with_entries(:data_types, enum(["DTP-A", name])), /does not make a C identifier/
    end
  end

  def test_rejects_codes_out_of_order
    entries = enum(%w[DTP-A DTP-B]).then { [_1[0], _1[1].merge(code: 5, value: 5)] }
    assert_rejected with_entries(:data_types, entries), /not code 1/
  end

  def test_rejects_more_codes_than_the_field_holds
    assert_rejected with_entries(:cdr_codes, enum(%w[CDR-A CDR-B CDR-C CDR-D CDR-E])), /do not fit %%Q-CDR-CODE/
  end

  def test_rejects_a_fixnum_range_that_is_not_the_pointer_range
    assert_rejected BASE.merge(fixnum: BASE[:fixnum].merge(max: 2**23)), /not the 24-bit range/
    assert_rejected BASE.merge(fixnum: BASE[:fixnum].merge(bits: 25)), /25 bits, but %%Q-POINTER has 24/
  end

  def test_rejects_element_entries_for_unknown_types_or_bad_sizes
    assert_rejected with_entries(:array_bits_per_element, [value("ART-Z", 8)]), /bad entry "ART-Z"/
    assert_rejected with_entries(:array_bits_per_element, [value("ART-A", 33)]), /bad entry "ART-A"/
    assert_rejected with_entries(:array_elements_per_q, [value("ART-A", nil)]), /bad entry "ART-A"/
    assert_rejected with_entries(:array_elements_per_q, [value("ART-A", 0)]), /bad entry "ART-A"/
    assert_rejected with_entries(:array_elements_per_q, [value("ART-A", 1), value("ART-A", 2)]), /duplicate entries LM_ART_A/
  end

  def test_rejects_unknown_and_missing_sections
    assert_rejected BASE.merge(extra: {}), /unknown sections: extra/
    assert_rejected BASE.except(:array_misc), /missing sections: array_misc/
    assert_rejected BASE.merge(table: "isa"), /not a word table/
  end

  def test_rejects_malformed_status_and_comment_text
    assert_rejected with_entries(:array_misc, [value("X", 1).merge(status: "guessed")]), /malformed status/
    ["E1 */ int x;", "E1 /* x", "E1\nx", "E1 \u00e9"].each do |confirm|
      assert_rejected BASE.merge(fixnum: BASE[:fixnum].merge(confirm:)), /unfit for a C comment/
    end
  end
end
