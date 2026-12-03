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
  BASES = %w[usim unused safety documents_agree].freeze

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

  # A text document is cited by 1-based lines, a binary one by 0-based
  # byte offsets.
  def test_every_citation_names_a_known_document_and_a_range
    documents = TABLE["documents"]
    entries.each do |where, entry|
      entry["sources"].each do |citation|
        assert documents.key?(citation["doc"]), "#{where}: #{citation}"
        unit = documents.dig(citation["doc"], "binary") ? "bytes" : "lines"
        assert_match(/\A\[\d+, \d+\]\z/, citation[unit].to_s, "#{where}: #{citation}")
        first, last = citation[unit]
        assert (unit == "bytes" || first.positive?) && first <= last, "#{where}: #{citation}"
        assert citation["file"], "#{where}: usim citation needs a file" if citation["doc"] == "usim"
        assert citation["section"], "#{where}: memo citation needs a section" if citation["doc"] == "memo"
      end
    end
  end

  def test_every_document_but_usim_names_a_release_file_and_digest
    TABLE["documents"].reject { |name, _| name == "usim" }.each do |name, doc|
      assert doc["file"].start_with?("sys/"), name
      assert_match(/\A\h{64}\z/, doc["sha256"], name)
    end
  end

  def test_names_are_unique_within_each_section
    entries.group_by { |where, _| where[/\A[^\[]+/] }.each do |section, members|
      names = members.filter_map { |_, entry| entry["name"] }
      assert_equal names.uniq, names, section
    end
  end

  def test_register_bit_fields_tile_the_register_width
    # The word's own width is the 48-bit microinstruction, laid out in fields.
    registers = entries.select { |where, entry| entry.key?("width") && where != "word" }
    registers.each { |where, entry| assert entry.key?("bit_fields"), where }
    entries.select { |_, entry| entry.key?("bit_fields") }.each do |where, entry|
      field_names = entry.fetch("bit_fields").map { _1["name"] }
      bits = entry["bit_fields"].flat_map { |f| (f["bits"][1]..f["bits"][0]).to_a }

      assert_equal field_names.uniq, field_names, where
      assert_equal (0...entry.fetch("width")).to_a, bits.sort, where
    end
  end

  def test_the_bus_address_space_tiles_the_22_bit_word_addresses
    ranges = TABLE["bus_address_space"].map { range(_1) }

    assert_equal 0, ranges.first.first
    assert_equal (1 << 22) - 1, ranges.last.last
    ranges.each_cons(2) { |a, b| assert_equal a.last + 1, b.first, "#{a} then #{b}" }
  end

  def test_device_ranges_lie_in_their_window_and_do_not_overlap
    { "xbus_io_devices" => window("xbus_io"), "unibus_addresses" => (0..0o777777) }.each do |section, outer|
      ranges = TABLE[section].map { range(_1) }
      ranges.each { assert outer.cover?(_1.first) && outer.cover?(_1.last), "#{section}: #{_1}" }
      ranges.sort_by(&:first).each_cons(2) { |a, b| assert_operator a.last, :<, b.first, "#{section}: #{a} #{b}" }
    end
  end

  def test_spy_registers_are_unique_and_inside_the_diagnostic_interface
    keys = TABLE["spy_registers"].map { [_1["address"], _1["access"]] }
    spy = range(TABLE["unibus_addresses"].find { _1["name"] == "diagnostic_interface" })

    assert_equal keys.uniq, keys
    keys.each do |address, access|
      assert_includes %w[read write], access
      assert spy.cover?(octal(address)) && octal(address).even?, address
    end
  end

  def test_bus_interface_registers_are_inside_the_bus_interface
    bus = range(TABLE["unibus_addresses"].find { _1["name"] == "bus_interface" })
    addresses = TABLE["bus_interface_registers"].map { octal(_1["address"]) }

    assert_equal addresses.uniq, addresses
    addresses.each { assert bus.cover?(_1) && _1.even?, _1.to_s(8) }
  end

  def test_every_unproven_entry_names_its_experiment_and_default
    entries.each do |where, entry|
      assert_includes STATUSES, entry["status"], where
      next unless entry["status"]

      %w[confirm default].each { assert_kind_of String, entry[_1], "#{where}: #{_1}" }
      %w[confirm default].each { refute_empty entry[_1].strip, "#{where}: #{_1}" }
    end
  end

  # A disputed fact defaults to usim unless usim would be unsafe in the
  # runtime or the census shows no loaded word has the form; the basis
  # says which, and carries its evidence.
  def test_every_disputed_entry_names_the_basis_of_its_default
    entries.select { |_, entry| entry["discrepancy"] || entry["default_basis"] }.each do |where, entry|
      basis = entry["default_basis"]
      assert_includes BASES, basis, where
      assert_equal basis == "safety", entry.key?("safety"), "#{where}: a safety reason goes with the safety basis"
      case basis
      in "usim" then assert entry["sources"].any? { _1["doc"] == "usim" }, "#{where}: usim basis needs a usim citation"
      in "safety" then refute_empty entry["safety"].strip, "#{where}: safety basis needs a reason"
      in "unused" then assert entry["census"], "#{where}: unused basis needs a census member"
      in "documents_agree" then refute entry["discrepancy"], "#{where}: a discrepancy contradicts documents_agree"
      end
    end
  end

  def test_a_settled_entry_carries_no_experiment_default_or_discrepancy
    entries.reject { |_, entry| entry["status"] }.each do |where, entry|
      assert_empty entry.keys & %w[confirm default default_basis discrepancy safety], where
    end
  end

  private

  def fields = TABLE["fields"]

  def shares(field) = field.fetch("shares", [])

  def overlap?(a, b) = a["bits"][1] <= b["bits"][0] && b["bits"][1] <= a["bits"][0]

  # An entry's "octal" pair of address strings as an Integer range.
  def range(entry)
    entry.fetch("octal").each { assert_match(/\A[0-7]+\z/, _1, entry["name"]) }
    first, last = entry["octal"].map { Integer(_1, 8) }
    assert_operator first, :<=, last, entry["name"]
    first..last
  end

  def octal(string)
    assert_match(/\A[0-7]+\z/, string)
    Integer(string, 8)
  end

  def window(name) = range(TABLE["bus_address_space"].find { _1["name"] == name })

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
