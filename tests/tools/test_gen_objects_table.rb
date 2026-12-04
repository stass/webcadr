# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/objects_table"
require_relative "../../tools/lib/lm/layout"

# Runs the objects-table generator on the profile's objects and layout
# tables, and checks that it refuses tables the object walker
# (src/core/objects.c) does not implement.
class TestGenObjectsTable < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  LAYOUT = LM::Layout.load(PROFILE)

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
     "#define LM_OBJ_STRING_ARRAY_TYPE 9"].each { assert_includes out, _1 }
    first_word = rules(out, "first_word")
    assert_equal "{ LM_OBJ_SYMBOL, 5, 0, true },", first_word[4]
    assert_equal "{ LM_OBJ_ILLEGAL, 0, 0, false },", first_word[5]
    assert_equal "{ LM_OBJ_ELEMENTS, 0, -2, false },", rules(out, "array_types")[14]
    assert_equal "{ LM_OBJ_CONSTANT, 2, 0, false },", rules(out, "header_types")[4]
  end

  def test_refuses_a_size_kind_it_does_not_implement
    assert_refused(/not one the walker implements/) { _1[:sizes][:entries].first[:kind] = "mystery" }
  end

  def test_refuses_a_dispatch_reaching_another_dispatchs_kind
    assert_refused(/is not one of/) do |objects|
      objects[:first_word][:entries][4] = {value: 4, name: "X", action: "go", target: "SINF-FEF"}
      objects[:sizes][:entries].find { _1[:target] == "SINF-FEF" }[:dispatch] = "D-SINFS"
    end
  end

  def test_refuses_a_dispatch_of_the_wrong_width
    assert_refused(/entries for 5 bits/) { _1[:array_types][:entries].pop }
  end

  def test_refuses_a_symbol_layout_that_differs_from_its_size
    assert_refused(/symbol words/) { _1[:symbol][:words] = 6 }
  end

  def test_refuses_a_string_packing_other_than_bytes
    assert_refused(/not 4 bytes a word/) { _1[:strings][:elements_per_q] = 2 }
  end

  def test_refuses_a_representation_field_of_another_width
    bits = LAYOUT.region_bits
    entries = bits.entries.map do |entry|
      entry.name == "%%REGION-REPRESENTATION-TYPE" ? entry.with(byte: entry.byte.with(size: 3)) : entry
    end
    assert_refused(/representation dispatch/, layout: LAYOUT.with(region_bits: bits.with(entries:))) { nil }
  end

  def test_refuses_a_layout_without_the_representation_field
    bits = LAYOUT.region_bits
    entries = bits.entries.reject { _1.name == "%%REGION-REPRESENTATION-TYPE" }
    assert_refused(/no %%REGION-REPRESENTATION-TYPE field/, layout: LAYOUT.with(region_bits: bits.with(entries:))) { nil }
  end

  def test_refuses_an_area_name_that_is_not_a_c_name
    areas = LAYOUT.areas
    entries = [areas.entries.first.with(name: "BAD NAME"), *areas.entries.drop(1)]
    assert_refused(/area "BAD NAME" is not a C name/, layout: LAYOUT.with(areas: areas.with(entries:))) { nil }
  end

  private

  def load(name) = JSON.parse(File.read(File.join(PROFILE, name)), symbolize_names: true)

  def generate(objects = load("objects.json"), layout = LAYOUT) =
    LM::Gen::ObjectsTable.call(objects, layout, profile: "100")

  # The rule lines of array `name`, in index order.
  def rules(out, name) =
    out[/lm_obj_#{name}_rules\[\d+\] = \{\n(.*?)\n\};/m, 1].lines(chomp: true).map(&:strip)

  def assert_refused(message, layout: LAYOUT)
    objects = load("objects.json")
    yield objects
    error = assert_raises(LM::Error) { generate(objects, layout) }
    assert_match message, error.message
  end
end
