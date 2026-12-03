# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/catalog_rows"

# Runs the census row generator on the profile's catalog and on rows of
# each encoding shape, and checks that it refuses any other shape.
class TestGenCatalogRows < Minitest::Test
  CATALOG = File.expand_path("../../profiles/100/catalog/catalog.json", __dir__)

  def test_generates_one_entry_per_catalog_row
    catalog = JSON.parse(File.read(CATALOG), symbolize_names: true)
    out = LM::Gen::CatalogRows.call(catalog)
    assert_equal catalog[:rows].size, out.scan(/^\tX\(/).size
    assert_includes out, "\tX(\"QIMOVE MOVE\", 2, OPCODE, 0, 0, 0, 0) \\\n"
    assert out.ascii_only?
  end

  def test_each_encoding_shape_becomes_its_kind
    {{opcode: 9, index: [{variable: "SUBOP", value: 3}]} => "9, SUBOP, 3, 0, 0, 0",
     {opcode: 14, when: [{variable: "SUBOP", test: "=", value: 2}]} => "14, SUBOP, 2, 0, 0, 0",
     {opcode: 16, index: [{variable: "REG", value: 1}]} => "16, REG, 1, 0, 0, 0",
     {opcode: 13, misc: 304, variants: ["FLOOR"]} => "13, MISC, 304, 0, 0, 0",
     {opcode: 13, when: [{variable: "DISP", test: "<", value: 128}],
      index: [{variable: "DISP", position: 4, size: 3, value: 5}]} => "13, DISP_FIELD, 5, 4, 3, 128"}.each do |encoding, entry|
      assert_includes generate(encoding), "\tX(\"ROW\", #{entry}) \\\n"
    end
  end

  def test_escapes_c_string_characters
    assert_includes generate({opcode: 0}, id: "A\"B\\C?"), "X(\"A\\\"B\\\\C\\?\", 0,"
  end

  def test_refuses_an_encoding_it_cannot_count
    [{opcode: 9, index: [{variable: "DEST", value: 1}]},
     {opcode: 9, index: [{variable: "SUBOP", value: 1}, {variable: "REG", value: 2}]},
     {opcode: 13, misc: 200, extra: 1},
     {opcode: 13, when: [{variable: "DISP", test: "in", value: [1]}]},
     {}].each do |encoding|
      assert_raises(LM::Error) { generate(encoding) }
    end
    assert_raises(LM::Error) { generate({opcode: 0}, id: "tab\there") }
    assert_raises(LM::Error) { LM::Gen::CatalogRows.call({table: "isa", rows: []}) }
  end

  private

  def generate(encoding, id: "ROW") =
    LM::Gen::CatalogRows.call({table: "catalog", rows: [{id:, encoding:}]})
end
