# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/disk"
require_relative "../../tools/lib/lm/profile/disk_facts"

# The disk table's move from disk.json to disk.dl (docs/profile-datalog.md
# section 9): the facts are what the extractor's mapping writes from the
# JSON, the loader's model is the JSON's layout, the generated header is
# byte-identical, every citation, mark, derivation and named source of the
# JSON is in the export, and every Ruby check of the table has its home.
class TestDiskConversion < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROFILE = File.join(ROOT, "profiles/100")
  JSON_TABLE = JSON.parse(File.read(File.join(PROFILE, "disk.json"))).freeze
  MODEL = LM::Disk.load(PROFILE)
  MARKS = %w[status confirm default default_basis safety census discrepancy rule statement note].freeze

  # The JSON without what the model leaves out: citations, the marks other
  # than the character order's status, derivations, nulls and the table name.
  def layout(value) =
    case value
    in Hash
      value.reject { |key, inner| key.end_with?("citation") || (MARKS - ["status"]).include?(key) || inner.nil? }
           .except("derived_from", "table").transform_values { layout(_1) }
    in Array then value.map { layout(_1) }
    else value
    end

  # [path, value] for every key under value, depth first.
  def entries(value, path = []) =
    case value
    in Hash then value.flat_map { |key, inner| [[[*path, key], inner], *entries(inner, [*path, key])] }
    in Array then value.each_with_index.flat_map { |inner, i| entries(inner, [*path, i]) }
    else []
    end

  def test_the_facts_are_what_the_extractor_writes_from_the_json =
    assert_equal File.read(File.join(PROFILE, "disk.dl")), LM::Profile::DiskFacts.write(JSON_TABLE)

  def test_the_model_is_the_jsons_layout = assert_equal layout(JSON_TABLE), MODEL.table

  def test_the_generated_header_is_byte_identical
    Dir.mktmpdir do |dir|
      model = File.join(dir, "100", "disk.json")
      Dir.mkdir(File.dirname(model))
      File.write(model, JSON.generate({ "table" => "disk", **MODEL.table }))
      from_json, from_model = [File.join(PROFILE, "disk.json"), model].map do |path|
        out, status = Open3.capture2(RbConfig.ruby, File.join(ROOT, "tools/gen-disk-layout"), path)
        assert status.success?
        out
      end
      assert_equal from_json, from_model
      assert_equal File.read(File.join(ROOT, "include/lm/disk_layout.h")), from_model
    end
  end

  # Mapped from the JSON without the converter: every citation by file and
  # line, every mark by its text, every derived_from element and every
  # release name a key names.
  def test_every_citation_mark_derivation_and_source_is_in_the_export
    pairs = entries(JSON_TABLE)
    citations = pairs.filter_map { |path, v| [v["file"], v["line"]] if path.last.to_s.end_with?("citation") }
    metadata = MODEL.metadata
    assert_equal citations.tally, metadata.fetch("cite_line").map { [_1[:file], _1[:line]] }.tally

    marks = pairs.filter_map { |path, v| [path.last, v.to_s] if MARKS.include?(path.last) && path[-2] != "to_end" }
    exported = MARKS.flat_map { |m| metadata.fetch(m).map { [m, (_1[:text] || _1[:status] || _1[:basis]).to_s] } }
    assert_equal marks.tally, exported.tally

    derived = pairs.sum { |path, v| path.last == "derived_from" ? v.size : 0 }
    assert_equal derived, metadata.fetch("derived_from").size

    names = [JSON_TABLE.dig("geometry", "list"), JSON_TABLE.dig("band", "page_number", "shift_field"),
             *JSON_TABLE.dig("band", "words").map { _1["name"] }]
    assert_equal names.sort, metadata.fetch("source").map { _1[:name] }.sort
    assert_equal citations.map(&:first).uniq.sort, metadata.fetch("cited_file").map { _1[:file] }.sort
  end

  # Every check the Ruby made of the table, by its message, and the
  # constraint or declaration of rules/disk.dl that makes it. A check the
  # readers keep for their own input (LM::DiskLabel::Layout and
  # LM::Band::Layout check the Hash they are given) is listed with its
  # Datalog home too.
  HOMES = {
    "word encoding ... is not the 32-bit, two-halfword, low-byte-first one" =>
      %w[encoding_halfwords encoding_high_position encoding_high_size encoding_characters encoding_order],
    "the disk table's word encoding is not 4 characters, low byte first (derived)" =>
      %w[encoding_characters encoding_order order_derived],
    "blocks per cylinder is not heads * blocks per track" => %w[pack_cylinder],
    "blocks is not cylinders * blocks per cylinder" => %w[pack_blocks],
    "pack type name is not printable ASCII without \" and \\" => %w[c_string_safe],
    "label blocks do not number label.pages" => %w[label_pages],
    "the disk table names no label blocks" => %w[label_pages],
    "label fields overlap" => %w[label_overlap],
    "label field runs into the partition table" => %w[label_past_table],
    "label field: unsupported kind or size" => %w[string_length string_words fixnum_length disk_field_kind],
    "malformed field" => %w[string_length descriptor_string_length to_end_start disk_field_kind],
    "check word is not 4 ASCII characters" => %w[check_length check_text check_printable],
    "no check word" => %w[check_text],
    "no check field" => %w[check_field],
    "read check of halfword is not the check word" => %w[check_halfword],
    "read check is not a halfword test of the check or version word" => %w[read_check_word halfword_range],
    "label has no version field" => %w[version_field],
    "partition count or stride field missing from the label" => %w[partition_count_field partition_stride_field],
    "descriptor fields are not name, start, size and comment" => %w[descriptor_missing disk_descriptor_field],
    "the descriptor comment does not start where it runs to the end from" => %w[comment_to_end to_end_start],
    "a fixed descriptor field lies past the comment" => %w[descriptor_fixed],
    "no room for a descriptor after label word" => %w[descriptor_room],
    "band words are not the four the reader reads" => %w[header_word_unread header_word_missing],
    "table lacks header words" => %w[header_word_missing],
    "is read as ..., not ..." => %w[header_read],
    "unknown header read" => %w[header_read],
    "lies past the header block" => %w[header_in_block],
    "band formats are not COMPRESSED-FORMAT-P and INCREMENTAL-BAND-P" => %w[format_flag format_missing],
    "page_field does not start at the page-number shift" => %w[page_shift],
    "a page of 2^p words is not a block" => %w[page_is_block],
    "page_round does not round up to whole pages" => %w[page_round],
    "page field and rounding do not match the blocks" => %w[page_is_block page_round],
    "table window is empty or starts before the low pages" => %w[table_window window_low_pages],
    "the low pages, system-communication page and table window are out of order" =>
      %w[system_communication_page window_low_pages table_window],
    "origin word passes the system-communication page" => %w[origin_in_page],
    "field does not fit a 32-bit word" => %w[bits_fit],
    "band layouts are not regionwise and incremental" => %w[layout_missing disk_layout_kind],
    "unknown layout" => %w[disk_layout_kind],
    "space type name is not printable ASCII without \" and \\" => %w[c_string_safe],
    "space type does not fit the field" => %w[space_kind_fits],
    "space type values repeat" => %w[space_value_once],
    "no space type is the free value" => %w[space_free],
    "band areas are not the six roles" => %w[area_missing disk_area_role],
    "table names no ... area" => %w[area_missing],
    "is not a non-negative 32-bit integer" => %w[constant_range],
    "header word has no name" => %w[header_word_missing]
  }.freeze

  # The homes that are declarations rather than labelled constraints, and
  # the test of test_disk_rules.rb that breaks each.
  DECLARATIONS = {
    "disk_field_kind" => "test_a_label_field_of_another_kind_is_rejected",
    "disk_descriptor_field" => "test_a_descriptor_without_its_size_is_rejected",
    "disk_layout_kind" => "test_an_unknown_band_layout_is_rejected",
    "disk_area_role" => "test_an_unknown_area_role_is_rejected",
    "halfword_range" => "test_a_test_value_outside_a_halfword_is_rejected",
    "space_value_once" => "test_two_space_types_of_one_value_are_rejected",
    "constant_range" => "test_a_negative_constant_is_rejected"
  }.freeze

  def test_every_ruby_check_has_a_home_with_a_negative_case
    rules = File.read(File.join(PROFILE, "rules/disk.dl"))
    negatives = File.read(File.join(ROOT, "tests/tools/test_disk_rules.rb"))
    HOMES.values.flatten.uniq.each do |home|
      if DECLARATIONS.key?(home)
        assert_includes negatives, "def #{DECLARATIONS.fetch(home)}"
      else
        assert_match(/^#{home} :: /, rules)
        assert_includes negatives, "assert_violates(\"#{home}\""
      end
    end
  end

  # Every labelled constraint of rules/disk.dl has a negative case.
  def test_every_constraint_has_a_negative_case
    labels = File.read(File.join(PROFILE, "rules/disk.dl")).scan(/^(\w+) :: /).flatten.uniq
    negatives = File.read(File.join(ROOT, "tests/tools/test_disk_rules.rb"))
    assert_empty labels.reject { negatives.include?("assert_violates(\"#{_1}\"") }
  end
end
