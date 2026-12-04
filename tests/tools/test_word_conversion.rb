# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/word"
require_relative "../../tools/lib/lm/gen/word_table"

# Transitional (docs/profile-datalog.md section 9, steps 2 and 3):
# word.json and its facts form word.dl say the same. Every relation the
# facts state is mapped here from the JSON, independently of the
# converter and the extractor, and must equal the export; the models built
# both ways are equal; the header is the same; and every check the JSON
# generator and tests make has its home.
class TestWordConversion < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TABLE = JSON.parse(File.read(File.join(PROFILE, "word.json"))).freeze
  EXPORT = LM::Datalog.load(facts: LM::Word.facts(PROFILE), rules: LM::Word.rules(PROFILE), stated: LM::Word::STATED,
                            columns: LM::Word::COLUMNS)
  MODEL = LM::Word.load(PROFILE)
  ENUMERATIONS = %w[data_types cdr_codes header_types array_types].freeze
  PER_TYPE = %w[array_elements_per_q array_bits_per_element].freeze

  def test_every_stated_relation_holds_exactly_the_jsons_rows
    expected = json_rows
    (LM::Word::SCHEMA.keys - %w[archive conflicts_with]).each do |name|
      assert_equal expected.fetch(name, []).sort_by(&:inspect), EXPORT.fetch(name).sort_by(&:inspect), name
    end
    assert_equal [TABLE.fetch("archive").transform_keys(&:to_sym)], EXPORT.fetch("archive")
  end

  # The one value the facts leave out is an enumeration's code shifted,
  # which the assignment gives.
  def test_every_enumerated_value_is_its_code_shifted
    ENUMERATIONS.each do |key|
      shift = TABLE.dig(key, "assignment", "shift")
      TABLE.dig(key, "entries").each { assert_equal _1.fetch("code") << shift, _1.fetch("value"), _1["name"] }
    end
  end

  def test_the_models_built_from_the_json_and_from_the_facts_are_equal = assert_equal json_model, MODEL

  def test_the_header_is_the_same_both_ways
    json = JSON.parse(File.read(File.join(PROFILE, "word.json")), symbolize_names: true)
    from_json = LM::Gen::WordTable.call(json, profile: "100")
    assert_equal from_json.sub("profiles/100/word.json", "profiles/100/word.dl"),
                 LM::Gen::WordTable.generate(MODEL, profile: "100")
  end

  # Each test of the JSON generator (test_gen_word_table.rb) and extractor
  # check that the facts form moves: its home, a constraint of
  # rules/word.dl with a negative case in test_word_rules.rb, or the Ruby
  # check that stays.
  HOMES = {
    "test_rejects_overlapping_word_fields" => %w[word_overlap],
    "test_rejects_word_fields_not_summing_to_32_bits" => %w[word_gap field_in_word],
    "test_rejects_overlapping_fields_of_a_header_layout" => %w[header_overlap],
    "test_rejects_a_header_field_outside_the_pointer_field" => %w[header_below header_above],
    "test_rejects_a_missing_word_field_or_a_misplaced_sign_bit" => %w[field_missing sign_size sign_on_top],
    "test_rejects_malformed_entries_and_sections" => %w[empty_list enumerated_kind named_kind entry_kind],
    "test_rejects_a_field_past_bit_31" => %w[field_in_word field_size ppss_sign],
    "test_rejects_a_byte_specifier_whose_value_disagrees" => [], # position and size are derived from the PPSS
    "test_rejects_codes_out_of_order" => %w[code_gap assign_init assign_delta unassigned],
    "test_rejects_more_codes_than_the_field_holds" => %w[code_fits stored_field],
    "test_rejects_a_fixnum_range_that_is_not_the_pointer_range" => %w[fixnum_bits fixnum_min fixnum_max],
    "test_rejects_element_entries_for_unknown_types_or_bad_sizes" =>
      %w[entry_type entry_gap value_low value_high value_zero value_nil],
    "test_rejects_unknown_and_missing_sections" => [], # word_list's source type: test_a_list_the_facts_lack_is_rejected
    "test_rejects_malformed_status_and_comment_text" => %w[fixnum_derived word_unproven],
    "test_enumeration_values_must_stay_fixnums" => %w[code_fixnum]
  }.freeze

  def test_every_json_check_has_a_home_with_a_negative_case
    rules = File.read(File.join(PROFILE, "rules/word.dl"))
    negative = File.read(File.join(__dir__, "test_word_rules.rb"))
    labels = rules.scan(/^(\w+) ::/).flatten
    HOMES.each_value { |homes| homes.each { assert_includes labels, _1 } }
    labels.each { assert_match(/assert_violates\("#{_1}"/, negative, "no negative case for #{_1}") }
  end

  private

  def cite(id, citation) = { fact: id, file: citation.fetch("file"), line: citation.fetch("line") }

  def ident(*parts) = parts.join("_").downcase.gsub(/[^a-z0-9]+/, "_").gsub(/\A_|_\z/, "").to_sym

  # word.json's rows by relation, by the mapping rules/word.dl states.
  def json_rows
    rows = Hash.new { |h, k| h[k] = [] }
    TABLE.except("table", "archive", "fixnum").each do |key, section|
      list = ident("word", key)
      rows["source"] << { id: list, kind: :list, name: section.fetch("list") }
      rows["cite_line"] << cite(list, section.fetch("citation"))
      section["assignment"]&.then do |a|
        id = ident(list, "assignment")
        rows["assign_values"] << { id:, list:, shift: a["shift"], init: a["init"], delta: a["delta"] }
        rows["cite_line"] << cite(id, a.fetch("citation"))
      end
      section.fetch("entries").each_with_index do |entry, ordinal|
        name = entry.fetch("name")
        id = if ENUMERATIONS.include?(key)
               ident("word_code", name).tap { rows["enumerated"] << { id: _1, list:, name:, code: entry.fetch("code") } }
             elsif PER_TYPE.include?(key)
               ident("word", key.delete_prefix("array_"), name).tap do |i|
                 rows["array_type_entry"] << { id: i, list:, ordinal:, array_type: name }
                 rows["array_type_value"] << { entry: i, value: entry["value"] } if entry["value"]
               end
             else
               ident(name.start_with?("%%") ? "word_field" : "word_value", name)
                 .tap { rows["named_value"] << { id: _1, list:, ordinal:, name:, value: entry.fetch("value") } }
             end
        rows["cite_line"] << cite(id, entry.fetch("citation"))
      end
    end
    fixnum = TABLE.fetch("fixnum")
    rows["fixnum"] << { id: :word_fixnum, **fixnum.slice("bits", "min", "max").transform_keys(&:to_sym) }
    rows["status"] << { fact: :word_fixnum, status: fixnum.fetch("status").to_sym }
    %w[rule confirm].each { rows[_1] << { fact: :word_fixnum, text: fixnum.fetch(_1) } }
    fixnum.fetch("derived_from").each_with_index do |source, k|
      rows["source"] << { id: :"word_fixnum_from#{k}", kind: :name, name: source.fetch("name") }
      rows["cite_line"] << cite(:"word_fixnum_from#{k}", source.fetch("citation"))
      rows["derived_from"] << { fact: :word_fixnum, source: :"word_fixnum_from#{k}" }
    end
    rows["cited_file"] = rows["cite_line"].map { _1[:file] }.uniq
                                          .map { |f| { file: f, sha256: TABLE.dig("data_types", "citation", "sha256") } }
    rows
  end

  # The model LM::Word builds, built from word.json.
  def json_model
    w = LM::Word
    list = ->(key) do
      section = TABLE.fetch(key)
      w::List.new(id: ident("word", key), name: section.fetch("list"),
                  citation: w::Citation.new(file: section.dig("citation", "file"), line: section.dig("citation", "line")))
    end
    stored = { "data_types" => "%%Q-DATA-TYPE", "cdr_codes" => "%%Q-CDR-CODE",
               "header_types" => "%%HEADER-TYPE-FIELD", "array_types" => "%%ARRAY-TYPE-FIELD" }
    lists = TABLE.except("table", "archive", "fixnum").to_h do |key, section|
      entries = section.fetch("entries")
      value = if ENUMERATIONS.include?(key)
                w::Enumeration.new(list: list.(key), field: stored.fetch(key), shift: section.dig("assignment", "shift"),
                                   names: entries.sort_by { _1["code"] }.map { _1["name"] })
              elsif PER_TYPE.include?(key)
                w::PerArrayType.new(list: list.(key), values: entries.map { _1.values_at("name", "value") })
              else
                w::Constants.new(list: list.(key), entries: entries.map do |e|
                  e.key?("position") ? w::Field.new(**e.slice("name", "position", "size").transform_keys(&:to_sym))
                                     : w::Value.new(name: e["name"], value: e["value"])
                end)
              end
      [ident("word", key), value]
    end
    fixnum = TABLE.fetch("fixnum")
    w::Model.new(archive: TABLE.fetch("archive").transform_keys(&:to_sym), lists:,
                 fixnum: w::Fixnum.new(**fixnum.slice("bits", "min", "max", "rule", "confirm").transform_keys(&:to_sym)),
                 metadata: MODEL.metadata)
  end
end
