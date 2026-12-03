# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"

# Schema and consistency checks on the hand-written processor table
# profiles/100/cadr.json: field geometry, citations and the status rules of
# profiles/100/README.md.
class TestProfileCadr < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TABLE = JSON.parse(File.read(File.join(PROFILE, "cadr.json"))).freeze
  WORD_BITS = (0..47)
  STATUSES = [nil, "unverified", "oracle-only"].freeze

  def test_header_names_the_table_and_the_archive_of_the_other_tables
    word = JSON.parse(File.read(File.join(PROFILE, "word.json")))

    assert_equal "cadr", TABLE["table"]
    assert_equal word["archive"], TABLE["archive"]
  end

  def test_every_field_lies_inside_the_48_bit_word
    fields.each do |field|
      high, low = field["bits"]
      assert_operator low, :<=, high, field["name"]
      assert WORD_BITS.cover?(low) && WORD_BITS.cover?(high), field["name"]
    end
  end

  def test_field_names_are_unique_and_classes_are_known
    class_names = TABLE["classes"].map { _1["name"] }

    assert_equal fields.size, fields.map { _1["name"] }.uniq.size
    fields.each { assert_empty _1["classes"] - class_names, _1["name"] }
  end

  def test_fields_of_one_class_overlap_only_where_they_share_bits
    TABLE["classes"].map { _1["name"] }.each do |klass|
      fields.select { _1["classes"].include?(klass) }.combination(2).each do |a, b|
        next unless overlap?(a, b)

        assert_includes shares(a), b["name"], "#{klass}: #{a["name"]} overlaps #{b["name"]}"
      end
    end
  end

  def test_shared_bits_are_declared_on_both_fields
    by_name = fields.to_h { [_1["name"], _1] }
    fields.each do |field|
      shares(field).each do |other|
        assert by_name.key?(other), "#{field["name"]} shares unknown #{other}"
        assert_includes shares(by_name.fetch(other)), field["name"]
      end
    end
  end

  def test_every_class_has_a_distinct_two_bit_code
    assert_equal [0, 1, 2, 3], TABLE["classes"].map { _1["code"] }.sort
  end

  def test_the_alu_function_table_covers_every_five_bit_code_once
    assert_equal (0..31).to_a, TABLE["alu_functions"].map { _1["code"] }
  end

  def test_codes_are_unique_within_each_code_table
    %w[m_sources functional_destinations output_bus q_control].each do |section|
      codes = TABLE[section].map { _1["code"] }
      assert_equal codes.uniq, codes, section
    end
  end

  def test_dispatch_memory_fields_tile_the_18_bit_entry
    bits = TABLE["dispatch_memory"]["fields"].flat_map { |f| (f["bits"][1]..f["bits"][0]).to_a }
    assert_equal (0..17).to_a, bits.sort
  end

  def test_every_entry_cites_at_least_one_source
    refute_empty entries
    entries.each { |where, entry| refute_empty entry.fetch("sources", []), where }
  end

  def test_usim_citations_name_the_pinned_commit
    pin = File.read(File.expand_path("../../reference/usim.pin", __dir__))[/^commit=(\h{40})$/, 1]

    assert_equal pin, TABLE["documents"]["usim"]["commit"]
  end

  def test_every_citation_names_a_known_document_and_a_line_range
    documents = TABLE["documents"]
    entries.each do |where, entry|
      entry["sources"].each do |citation|
        assert documents.key?(citation["doc"]), "#{where}: #{citation}"
        assert_match(/\A\[\d+, \d+\]\z/, citation["lines"].to_s, "#{where}: #{citation}")
        first, last = citation["lines"]
        assert first.positive? && first <= last, "#{where}: #{citation}"
        assert citation["file"], "#{where}: usim citation needs a file" if citation["doc"] == "usim"
        assert citation["section"], "#{where}: memo citation needs a section" if citation["doc"] == "memo"
      end
    end
  end

  def test_every_unproven_entry_names_its_experiment_and_default
    entries.each do |where, entry|
      assert_includes STATUSES, entry["status"], where
      next unless entry["status"]

      %w[confirm default].each { assert_kind_of String, entry[_1], "#{where}: #{_1}" }
      %w[confirm default].each { refute_empty entry[_1].strip, "#{where}: #{_1}" }
    end
  end

  def test_a_settled_entry_carries_no_experiment_default_or_discrepancy
    entries.reject { |_, entry| entry["status"] }.each do |where, entry|
      assert_empty entry.keys & %w[confirm default discrepancy], where
    end
  end

  private

  def fields = TABLE["fields"]

  def shares(field) = field.fetch("shares", [])

  def overlap?(a, b) = a["bits"][1] <= b["bits"][0] && b["bits"][1] <= a["bits"][0]

  # Every list section's members and every top-level object with sources,
  # each with a label for failure messages.
  def entries
    @entries ||= TABLE.flat_map do |key, value|
      case value
      in Array if value.all?(Hash) then value.each_with_index.map { |e, i| ["#{key}[#{i}]", e] }
      in Hash if value.key?("sources") then [[key, value]]
      else []
      end
    end
  end
end
