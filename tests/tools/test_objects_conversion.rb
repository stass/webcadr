# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/objects_table"
require_relative "../../tools/lib/lm/layout"
require_relative "../../tools/lib/lm/objects_table"
require_relative "../../tools/lib/lm/profile/objects_facts"

# Transitional (docs/profile-datalog.md section 9, until step B):
# objects.json and its facts form objects.dl say the same. The extractor's
# mapping of the committed objects.json writes the committed objects.dl;
# the table the loader rebuilds from the facts equals objects.json; the
# header gen-objects-table writes is the same from either; every
# citation, named source and mark of the JSON, mapped here independently
# of the mapping, is a row of the export and the export holds no other;
# and every check the Ruby readers make of the objects data has its home.
class TestObjectsConversion < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROFILE = File.join(ROOT, "profiles/100")
  JSON_TABLE = JSON.parse(File.read(File.join(PROFILE, "objects.json"))).freeze
  MODEL = LM::ObjectsTable.load(PROFILE)
  T = LM::ObjectsTable

  def id(*parts) = LM::Profile::Facts.id(*parts)

  def test_the_extractor_writes_the_committed_facts_from_the_committed_json
    assert_equal File.read(File.join(PROFILE, "objects.dl")), LM::Profile::ObjectsFacts.write(JSON_TABLE),
                 "objects.dl is not what the extractor writes"
  end

  def test_the_table_rebuilt_from_the_facts_is_the_json
    JSON_TABLE.each_key { assert_equal JSON_TABLE.fetch(_1), MODEL.table.fetch(_1), _1 }
    assert_equal JSON_TABLE.keys.sort, MODEL.table.keys.sort
  end

  # gen-objects-table writes the committed header from the facts, and the
  # same header from the JSON table in their place.
  def test_the_generator_writes_the_committed_header_from_either_form
    layout = LM::Layout.load(PROFILE)
    from_json, from_facts = [MODEL.with(table: JSON_TABLE), MODEL].map do
      LM::Gen::ObjectsTable.call(_1, layout, profile: "100")
    end
    assert_equal File.read(File.join(ROOT, "include/lm/objects_table.h")), from_facts
    assert_equal from_json, from_facts
  end

  def test_every_citation_source_and_mark_of_the_json_is_exported_and_no_other
    expected = json_metadata
    LM::Profile::Facts::METADATA.each_key do |name|
      assert_equal expected.fetch(name, []).sort_by(&:inspect), MODEL.metadata.fetch(name).sort_by(&:inspect), name
    end
    assert_equal citations(JSON_TABLE).size, expected.fetch("cite_line").size, "a JSON citation is not mapped here"
  end

  def test_the_mapping_refuses_a_key_no_rule_takes
    table = edited { _1["strings"]["packing"] = 4 }
    error = assert_raises(LM::Profile::ExtractError) { LM::Profile::ObjectsFacts.write(table) }
    assert_match(/strings: no rule takes packing/, error.message)
  end

  def test_the_mapping_refuses_executes_next_on_an_illegal_entry
    table = edited { |t| t["header_types"]["entries"].find { _1["action"] == "illegal" }["executes_next"] = false }
    error = assert_raises(LM::Profile::ExtractError) { LM::Profile::ObjectsFacts.write(table) }
    assert_match(/executes_next goes with a legal action/, error.message)
  end

  def test_the_mapping_refuses_a_legal_entry_whose_executes_next_is_null
    table = edited { |t| t["list_words"]["entries"].first["executes_next"] = nil }
    error = assert_raises(LM::Profile::ExtractError) { LM::Profile::ObjectsFacts.write(table) }
    assert_match(/executes_next is nil, not true or false/, error.message)
  end

  def test_the_mapping_refuses_dispatch_entries_out_of_value_order
    table = edited { _1["list_words"]["entries"].reverse! }
    error = assert_raises(LM::Profile::ExtractError) { LM::Profile::ObjectsFacts.write(table) }
    assert_match(/list_words: entry 0 is .*, not value 0/, error.message)
  end

  def test_the_mapping_refuses_words_without_elements_per_q
    table = edited { |t| t["array_types"]["entries"].find { _1.key?("words") }.delete("elements_per_q") }
    assert_raises(LM::Profile::ExtractError) { LM::Profile::ObjectsFacts.write(table) }
  end

  # Each check the Ruby readers made of objects.json (tools/lib/lm/gen/
  # objects_table.rb, LM::Objects::Layout) and each rule the extractor and
  # profiles/100/README.md state of the table, with the constraints that
  # hold it; tests/tools/test_objects_rules.rb draws each one. The size
  # kinds, actions and word kinds the readers accept and the ranges they
  # checked (a dispatch's bits, an elements_per_q, a word count, a field's
  # position and size, the packing of 1 to 4 characters) rest on
  # rules/objects.dl's declarations. Checks that stay in Ruby are those
  # against other tables: the representation dispatch's width against
  # layout's %%REGION-REPRESENTATION-TYPE, the area C names, the word
  # table's fields and the fef table's %FEFHI-FCTN-NAME; and those the
  # extractor makes of the release sources (REPEAT counts, the instruction
  # after a dispatch that sizes its entries).
  HOMES = {
    "every dispatch the walker follows is held" => %w[dispatch_held],
    "a dispatch of B bits has the entries 0 to 2^B - 1" => %w[entry_range entry_count],
    "a legal entry goes to a target or returns" => %w[go_target target_go],
    "executes_next is said of legal entries only" => %w[next_legal],
    "a legal entry has a size entry, of a kind of its dispatch's" => %w[entry_sized size_section],
    "one size entry for each dispatch table and target" => %w[size_target_unique size_return_unique],
    "every size entry is reached" => %w[size_reached],
    "one size entry of each kind whose values are read" => %w[single_kind],
    "each kind carries the values it needs and no other's" => %w[size_needs size_value size_part],
    "a constant's boxed and unboxed words are 1 to 65535" => %w[constant_words constant_range constant_total],
    "an array type packs a nonzero count, boxed or unboxed" => %w[array_needed array_legal array_section array_count],
    "array types sharing a target share their count and words" => %w[array_target_count array_target_words],
    "the region lists' tables and fields, the end bit one bit" => %w[region_key region_part end_bit_width],
    "a field lies inside a 32-bit word" => %w[field_in_word number_field_in_word],
    "the symbol's words are the size rule's, its cells inside it" => %w[symbol_words print_name cell_word],
    "strings name an array type packing four characters a word" => %w[string_type string_packing string_count],
    "an entry's name is used once in its dispatch, so a name finds one entry" => %w[entry_name],
    "every cited sub-object is read, every source of its kind" => %w[part_joined site_kind dispatch_kind],
    "lists keep their order" => %w[ordinal_dense],
    "a record has one citation, sizes and strings their confirm" => %w[cited_once confirmed],
    "a number's name makes a C macro name" => %w[c_name_length c_name_byte]
  }.freeze

  def test_every_reader_check_of_the_objects_data_has_its_home
    labels = File.read(File.join(PROFILE, "rules/objects.dl")).scan(/^(\w+) ::/).flatten
    homes = HOMES.values.flatten
    assert_empty homes - labels, "a home names no constraint"
    assert_empty labels - homes, "a constraint is home to no check"
  end

  private

  def edited
    table = JSON.parse(JSON.generate(JSON_TABLE))
    yield table
    table
  end

  def citations(value)
    case value
    in Hash if value.keys.sort == %w[file line sha256] then [value]
    in Hash then value.values.flat_map { citations(_1) }
    in Array then value.flat_map { citations(_1) }
    else []
    end
  end

  def section(name) = JSON_TABLE.fetch(name)
  def cite(fact, citation) = { fact:, file: citation.fetch("file"), line: citation.fetch("line") }

  # The metadata of objects.json by section 2's mapping: each cited record
  # cites its fact, each dispatch header and site is a named source, and
  # the two confirms are on their sections.
  def json_metadata
    cites, sources = [region_metadata, *MODEL.dispatches.map { dispatch_metadata(_1) }].transpose.map { _1.flatten(1) }
    cites += sizes_cites + symbol_cites + numbers_cites
    cites << cite(:objects_strings, section("strings").fetch("citation"))
    {
      "archive" => [section("archive").transform_keys(&:to_sym)],
      "cited_file" => citations(JSON_TABLE).map { { file: _1.fetch("file"), sha256: _1.fetch("sha256") } }.uniq,
      "cite_line" => cites, "source" => sources,
      "confirm" => [{ fact: :objects_sizes, text: section("sizes").fetch("confirm") },
                    { fact: :objects_strings, text: section("strings").fetch("confirm") }]
    }
  end

  def region_metadata
    lists = section("region_lists")
    sites = lists.fetch("sites").each_with_index.map { |site, k| [:"objects_region_lists_sites#{k}", site] }
    [T::REGION_PARTS.keys.map { cite(id(:objects_region_lists, _1), lists.fetch(_1).fetch("citation")) } +
       sites.map { |site_id, site| cite(site_id, site.fetch("citation")) },
     sites.map { |site_id, site| { id: site_id, kind: :label, name: site.fetch("label") } }]
  end

  def dispatch_metadata(name)
    table = section(name)
    [[cite(id(:objects, name), table.fetch("citation")),
      *table.fetch("entries").map { cite(id(:objects, name, _1.fetch("value")), _1.fetch("citation")) }],
     [{ id: id(:objects, name), kind: :dispatch, name: table.fetch("dispatch") }]]
  end

  def sizes_cites =
    section("sizes").fetch("entries").flat_map do |entry|
      size = id(:objects_sizes, entry.fetch("dispatch"), entry.fetch("target") || "return")
      [cite(size, entry.fetch("citation")),
       *entry.slice(*T::SIZE_PARTS.keys).map { |key, part| cite(id(size, key), part.fetch("citation")) }]
    end

  def symbol_cites
    symbol = section("symbol")
    [cite(:objects_symbol_words, symbol.fetch("words_citation")), cite(:objects_symbol_builder, symbol.fetch("builder")),
     *symbol.fetch("cells").map { cite(id(:objects_symbol_cells, _1.fetch("name")), _1.fetch("citation")) }]
  end

  def numbers_cites = section("numbers").values_at("fields", "constants").flatten(1)
                                        .map { cite(id(:objects_numbers, _1.fetch("name")), _1.fetch("citation")) }
end
