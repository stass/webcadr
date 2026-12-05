# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/word_table"

# An invented miniature word table, built as the model LM::Word.load
# returns: the list ids and release names are the real ones, the layout and
# the entries are made up. The rules that check a loaded table are tested
# in test_word_rules.rb; what is tested here is the header and the checks
# C needs.
module MiniWord
  W = LM::Word

  module_function

  def list(id, name) = W::List.new(id:, name:, citation: W::Citation.new(file: "sys/cold/mini.lisp", line: 7))

  def enum(id, name, field, names) = W::Enumeration.new(list: list(id, name), field:, names:)

  def constants(id, name, entries) = W::Constants.new(list: list(id, name), entries:)

  def spec(name, position, size) = W::Field.new(name:, position:, size:)

  def value(name, value) = W::Value.new(name:, value:)

  def per_type(id, name, values) = W::PerArrayType.new(list: list(id, name), values:)

  # A table with a 24-bit pointer under a 6-bit data type.
  LISTS = [
    enum(:word_data_types, "Q-DATA-TYPES", "%%Q-DATA-TYPE", %w[DTP-A DTP-B DTP-C]),
    enum(:word_cdr_codes, "Q-CDR-CODES", "%%Q-CDR-CODE", %w[CDR-X CDR-Y]),
    enum(:word_header_types, "Q-HEADER-TYPES", "%%HEADER-TYPE-FIELD", %w[%HEADER-TYPE-A %HEADER-TYPE-B]),
    enum(:word_array_types, "ARRAY-TYPES", "%%ARRAY-TYPE-FIELD", %w[ART-A ART-B]),
    constants(:word_q_fields, "Q-FIELD-VALUES", [
      spec("%%Q-CDR-CODE", 30, 2), spec("%%Q-BOXED-SIGN-BIT", 23, 1),
      spec("%%Q-DATA-TYPE", 24, 6), spec("%%Q-POINTER", 0, 24), value("%Q-LIMIT", 63)
    ]),
    constants(:word_header_fields, "HEADER-FIELD-VALUES",
              [spec("%%HEADER-TYPE-FIELD", 19, 5), spec("%%HEADER-REST-FIELD", 0, 19)]),
    constants(:word_array_fields, "ARRAY-FIELD-VALUES", [spec("%%ARRAY-TYPE-FIELD", 19, 5)]),
    constants(:word_array_leader_fields, "ARRAY-LEADER-FIELD-VALUES", [spec("%%ARRAY-LEADER-LENGTH", 0, 18)]),
    constants(:word_array_misc, "ARRAY-MISC-VALUES", [value("ARRAY-SHIFT", -4)]),
    per_type(:word_array_elements_per_q, "ARRAY-ELEMENTS-PER-Q", [["ART-A", 2], ["ART-B", -2]]),
    per_type(:word_array_bits_per_element, "ARRAY-BITS-PER-ELEMENT", [["ART-A", 16], ["ART-B", nil]])
  ].to_h { [_1.list.id, _1] }.freeze

  MODEL = W::Model.new(archive: { name: "mini.tar.gz", sha256: "0" * 64 }, lists: LISTS,
                       fixnum: W::Fixnum.new(bits: 24, min: -(2**23), max: 2**23 - 1, rule: "two's complement",
                                             confirm: "E1: read the limits"))
end

# Runs the word-table header generator on MiniWord and on edited copies.
class TestGenWordTable < Minitest::Test
  include MiniWord

  G = LM::Gen::WordTable

  def generate(model = MODEL) = G.call(model, profile: "mini")

  # MODEL with list id's entries (or names, for an enumeration) replaced.
  def with_entries(id, entries)
    list = LISTS.fetch(id)
    edited = list.is_a?(W::Enumeration) ? list.with(names: entries) : list.with(entries:)
    MODEL.with(lists: LISTS.merge(id => edited))
  end

  def assert_rejected(model, message)
    error = assert_raises(LM::Error) { generate(model) }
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

  def test_each_block_is_headed_by_its_release_list_and_citation
    assert_includes generate, "/* Q-DATA-TYPES (sys/cold/mini.lisp:7): the codes of %%Q-DATA-TYPE. */\n"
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

  def test_per_type_tables_are_indexed_by_array_type_with_nil_as_zero
    out = generate
    assert_includes out, "static const int8_t lm_array_elements_per_q[1u << LM_ARRAY_TYPE_FIELD_SIZE] = {\n\t[LM_ART_A] = 2,\n\t[LM_ART_B] = -2,\n};"
    assert_includes out, "\t[LM_ART_B] = 0,\n"
  end

  def test_output_is_ascii_and_names_the_profile
    out = generate
    assert out.ascii_only?
    assert_includes out, "from profiles/mini/strata/word.dl"
  end

  def test_rejects_bad_profile_names
    ["", ".", "..", "a/b", nil].each do |profile|
      error = assert_raises(LM::Error) { G.call(MODEL, profile:) }
      assert_match(/bad profile name/, error.message)
    end
  end

  def test_rejects_duplicate_names
    assert_rejected with_entries(:word_data_types, %w[DTP-A DTP-A DTP-C]), /collide in C: LM_DTP_A/
    assert_rejected with_entries(:word_array_misc, [value("ARRAY-SHIFT", 1), value("ARRAY-SHIFT", 2)]), /collide/
  end

  def test_rejects_names_that_collide_once_converted
    assert_rejected with_entries(:word_array_misc, [value("Q-LIMIT", 1)]), /collide in C: LM_Q_LIMIT/
  end

  def test_rejects_names_that_are_not_identifiers
    %w[DTP-A* 1DTP dtp-a DTP--A %%%DTP].each do |name|
      assert_rejected with_entries(:word_data_types, ["DTP-A", name]), /does not make a C identifier/
    end
  end

  def test_rejects_a_plain_value_that_is_no_c_int
    [2**31, -(2**31) - 1].each do |bad|
      assert_rejected with_entries(:word_array_misc, [value("ARRAY-SHIFT", bad)]), /"ARRAY-SHIFT": .* is not a C int/
    end
  end

  def test_rejects_derivation_text_unfit_for_a_c_comment
    ["E1 */ int x;", "E1 /* x", "E1\nx", "E1 \u00e9"].each do |confirm|
      assert_rejected MODEL.with(fixnum: MODEL.fixnum.with(confirm:)), /unfit for a C comment/
    end
  end
end
