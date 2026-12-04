# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "compatibility_table"
require_relative "../../tools/lib/lm/word"

# Schema and consistency checks on the hand-written processor table
# profiles/100/cadr.json: field geometry, citations and the status rules of
# profiles/100/README.md.
class TestProfileCadr < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TABLE = JSON.parse(File.read(File.join(PROFILE, "cadr.json"))).freeze
  WORD_BITS = (0..47)
  STATUSES = [nil, "unverified", "oracle-only"].freeze
  BASES = %w[usim unused safety deviation documents_agree].freeze
  TODO_MD = File.read(File.expand_path("../../TODO.md", __dir__)).freeze
  # A code-table entry name: the assembler's mnemonic, or a stable
  # lower-case one such as reserved_13.
  SYMBOL = /\A[A-Za-z][A-Za-z0-9_+-]*\z/
  MEMORIES = %w[a_memory control_store dispatch_memory m_memory map_level_1 map_level_2
                pdl_buffer physical_memory prom spc_stack].freeze

  def test_header_names_the_table_and_the_archive_of_the_other_tables
    archive = LM::Word.load(PROFILE).archive

    assert_equal "cadr", TABLE["table"]
    assert_equal archive.transform_keys(&:to_s), TABLE["archive"]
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

  # A code is unique within its table among the entries of one class (the
  # transfer types give code 3 a meaning in JUMP and another in DISPATCH).
  def test_codes_are_unique_within_each_code_table
    code_tables.each do |section, coded|
      keys = coded.map { [_1["code"], _1["classes"]] }
      assert_equal keys.uniq, keys, section
    end
  end

  def test_every_code_table_entry_has_a_symbol_like_name
    code_tables.each do |section, coded|
      coded.each { assert_match SYMBOL, _1["name"].to_s, "#{section} #{_1["code"]}" }
    end
  end

  def test_two_bit_codes_join_their_bit_values
    { "byte_modes" => %w[mr sr], "transfer_types" => %w[r p] }.each do |section, (high, low)|
      TABLE[section].each { assert_equal (_1[high] << 1) | _1[low], _1["code"], "#{section} #{_1["name"]}" }
    end
  end

  def test_every_field_has_a_default_that_fits_it
    fields.each do |field|
      assert_kind_of Integer, field["default_value"], field["name"]
      field.fetch("class_default_values", {}).each_key { assert_includes field["classes"], _1, field["name"] }
      defaults(field).each_value { assert (0...(1 << width(field))).cover?(_1), field["name"] }
    end
  end

  # Fields that share bits agree on the default of those bits, so a word
  # gets the same bits whichever of them fills it.
  def test_overlapping_fields_agree_on_their_defaults
    class_names.each do |klass|
      fields.select { _1["classes"].include?(klass) }.combination(2).select { overlap?(*_1) }.each do |a, b|
        shared = mask(a) & mask(b)
        assert_equal placed_default(a, klass) & shared, placed_default(b, klass) & shared, "#{klass}: #{a["name"]} #{b["name"]}"
      end
    end
  end

  def test_every_table_link_names_a_code_table_whose_codes_fit_the_field
    by_name = fields.to_h { [_1["name"], _1] }
    tables = code_tables.to_h
    fields.select { _1.key?("table") }.each do |field|
      field["table"].each do |link|
        coded = tables.fetch(link["name"]) { flunk "#{field["name"]}: #{link["name"]} is not a code table" }
        coded.each { assert_operator _1["code"], :<, 1 << width(field), "#{field["name"]}: #{link["name"]} #{_1["name"]}" }
        link.fetch("when", {}).each do |selector, value|
          other = by_name.fetch(selector) { flunk "#{field["name"]}: unknown selector #{selector}" }
          assert_empty field["classes"] - other["classes"], "#{field["name"]}: #{selector}"
          assert_operator value, :<, 1 << width(other), "#{field["name"]}: #{selector}"
        end
      end
    end
  end

  def test_sizes_name_every_memory_and_match_the_words_they_hold
    sizes = TABLE["sizes"].to_h { [_1["name"], _1] }

    assert_equal MEMORIES, sizes.keys.sort
    sizes.each_value { assert [_1["words"], _1["word_bits"]].all? { |n| n.is_a?(Integer) && n.positive? }, _1["name"] }
    assert_equal TABLE["word"]["width"], sizes["control_store"]["word_bits"]
    assert_equal TABLE["dispatch_memory"]["entries"], sizes["dispatch_memory"]["words"]
    assert_equal 1 << 14, sizes["control_store"]["words"], "a 14-bit micro-PC addresses the control store"
  end

  def test_prom_size_is_the_geometry_reset_and_boot_gives
    prom = TABLE["sizes"].find { _1["name"] == "prom" }
    geometry = TABLE["reset_and_boot"].find { _1["name"] == "prom_geometry" }

    assert_equal geometry.slice("words", "word_bits"), prom.slice("words", "word_bits")
  end

  def test_dispatch_memory_fields_tile_the_entry
    bits = TABLE["dispatch_memory"]["fields"].flat_map { |f| (f["bits"][1]..f["bits"][0]).to_a }
    assert_equal (0...TABLE["sizes"].find { _1["name"] == "dispatch_memory" }["word_bits"]).to_a, bits.sort
  end

  def test_dispatch_parity_covers_every_other_bit_of_the_entry
    parity = TABLE["dispatch_memory"]["parity"]
    field = TABLE["dispatch_memory"]["fields"].find { _1["name"] == "parity" }

    assert_equal [parity["bit"], parity["bit"]], field["bits"]
    assert_equal "odd", parity["sense"]
    assert_equal [parity["bit"] - 1, 0], parity["covers"]
    refute_empty parity["sources"]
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
  # runtime, the reference fork is to adopt a deviation, or the census shows
  # no loaded word has the form; the basis says which, and carries its
  # evidence.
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
      in "deviation" then assert_deviation_is_tracked(where, entry)
      end
    end
  end

  def test_a_settled_entry_carries_no_experiment_default_or_discrepancy
    entries.reject { |_, entry| entry["status"] }.each do |where, entry|
      assert_empty entry.keys & %w[confirm default default_basis discrepancy safety], where
    end
  end

  # docs/compatibility.md lists each oracle-only entry, and each unverified
  # entry whose default is usim's, in a table of its own kind with the
  # sheet that would confirm it, and lists nothing else there.
  def test_compatibility_lists_every_oracle_only_entry_with_its_sheet
    assert_compatibility_rows("`profiles/100/cadr.json`") { _1["status"] == "oracle-only" }
  end

  def test_compatibility_lists_every_usim_default_with_its_sheet
    assert_compatibility_rows("Defaults taken from usim") do
      _1["status"] == "unverified" && _1["default"].include?("marked oracle-only")
    end
  end

  private

  def assert_compatibility_rows(heading, &wanted)
    keys = entries.filter_map { |where, entry| "#{where.sub(/\[\d+\]\z/, "")} #{entry["name"]}" if wanted.(entry) }
    rows = CompatibilityTable.rows(heading)
    refute_empty keys, heading
    assert_equal keys.sort, rows.keys.sort, heading
    rows.each { |key, cells| assert(cells.size == 2 && !cells.last.empty?, "#{key}: no sheet") }
  end

  # A deviation is a departure from usim that the reference fork is to adopt:
  # it gives usim's behaviour as its discrepancy and a TODO.md item names the
  # entry.
  def assert_deviation_is_tracked(where, entry)
    refute_empty entry["discrepancy"].to_s.strip, "#{where}: a deviation gives usim's behaviour as its discrepancy"
    name = entry.fetch("name") { where }
    assert TODO_MD.each_line.any? { _1.include?("`#{name}`") }, "#{where}: no TODO.md line names the deviation"
  end

  def fields = TABLE["fields"]

  def class_names = TABLE["classes"].map { _1["name"] }

  # Every list section with an entry carrying a code, and its coded entries.
  def code_tables =
    TABLE.filter_map do |key, value|
      coded = value.is_a?(Array) ? value.select { _1.is_a?(Hash) && _1["code"].is_a?(Integer) } : []
      [key, coded] unless coded.empty?
    end

  def width(field) = field["bits"][0] - field["bits"][1] + 1

  def mask(field) = ((1 << width(field)) - 1) << field["bits"][1]

  # The field's default in each of its classes.
  def defaults(field) = field["classes"].to_h { [_1, field.fetch("class_default_values", {}).fetch(_1, field["default_value"])] }

  def placed_default(field, klass) = defaults(field).fetch(klass) << field["bits"][1]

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
