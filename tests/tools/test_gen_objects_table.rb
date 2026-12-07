# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/objects_table"
require_relative "../../tools/lib/lm/layout"
require_relative "../../tools/lib/lm/objects_table"

# Runs the objects-table generator on the profile's objects and layout
# tables (LM::ObjectsTable, LM::Layout), and checks that it refuses a
# layout table the objects table does not fit. What the generator once
# refused of the objects table, strata/rules/objects.dl refuses
# (tests/tools/test_objects_rules.rb).
class TestGenObjectsTable < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  LAYOUT = LM::Layout.load(PROFILE)
  OBJECTS = LM::ObjectsTable.load(PROFILE)

  def test_generates_the_dispatches_and_values_of_the_profile
    out = generate
    assert out.ascii_only?
    ["static const lm_obj_rule_t lm_obj_representation_rules[4] = {",
     "static const lm_obj_rule_t lm_obj_list_words_rules[4] = {",
     "static const lm_obj_rule_t lm_obj_first_word_rules[32] = {",
     "static const lm_obj_rule_t lm_obj_header_types_rules[32] = {",
     "static const lm_obj_rule_t lm_obj_array_types_rules[32] = {",
     "#define LM_AREA_MACRO_COMPILED_PROGRAM 38", "#define LM_OBJ_AREA_TABLE_AREA 14",
     "#define LM_OBJ_THREAD_TABLE_AREA 12", "#define LM_OBJ_CHAIN_END_POS 24",
     "#define LM_OBJ_REPRESENTATION_POS 16", "#define LM_OBJ_FEF_LENGTH_WORD 1",
     "#define LM_OBJ_SYMBOL_PRINT_NAME_WORD 0", "#define LM_OBJ_SYMBOL_FUNCTION_WORD 2",
     "#define LM_OBJ_STRING_ARRAY_TYPE 9"].each { assert_includes out, _1 }
    first_word = rules(out, "first_word")
    assert_equal "{ LM_OBJ_SYMBOL, 5, 0, true },", first_word[4]
    assert_equal "{ LM_OBJ_ILLEGAL, 0, 0, false },", first_word[5]
    assert_equal "{ LM_OBJ_ELEMENTS, 0, -2, false },", rules(out, "array_types")[14]
    assert_equal "{ LM_OBJ_CONSTANT, 2, 0, false },", rules(out, "header_types")[4]
  end

  def test_refuses_a_representation_field_of_another_width
    bits = LAYOUT.region_bits
    entries = bits.entries.map do |entry|
      entry.name == "%%REGION-REPRESENTATION-TYPE" ? entry.with(byte: entry.byte.with(size: 3)) : entry
    end
    assert_refused(/representation dispatch/, layout: LAYOUT.with(region_bits: bits.with(entries:)))
  end

  def test_refuses_a_layout_without_the_representation_field
    bits = LAYOUT.region_bits
    entries = bits.entries.reject { _1.name == "%%REGION-REPRESENTATION-TYPE" }
    assert_refused(/no %%REGION-REPRESENTATION-TYPE field/, layout: LAYOUT.with(region_bits: bits.with(entries:)))
  end

  def test_refuses_an_area_name_that_is_not_a_c_name
    areas = LAYOUT.areas
    entries = [areas.entries.first.with(name: "BAD NAME"), *areas.entries.drop(1)]
    assert_refused(/area "BAD NAME" is not a C name/, layout: LAYOUT.with(areas: areas.with(entries:)))
  end

  private

  def generate(layout = LAYOUT) = LM::Gen::ObjectsTable.call(OBJECTS, layout, profile: "100")

  # The rule lines of array `name`, in index order.
  def rules(out, name) =
    out[/lm_obj_#{name}_rules\[\d+\] = \{\n(.*?)\n\};/m, 1].lines(chomp: true).map(&:strip)

  def assert_refused(message, layout:)
    error = assert_raises(LM::Error) { generate(layout) }
    assert_match message, error.message
  end
end
