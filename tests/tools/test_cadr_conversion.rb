# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require "open3"
require "rbconfig"
require "tmpdir"
require_relative "../../tools/lib/lm/cadr"
require_relative "../../tools/lib/lm/gen/cadr_tables"
require_relative "../../tools/lib/lm/profile/facts"

# Transitional (docs/profile-datalog.md section 9, step 2): cadr.json and
# its facts form cadr.dl say the same. The converter writes the committed
# cadr.dl; the model the loader builds from the facts equals the one built
# here from the JSON, and the generators write the same three files from
# either; every citation, mark and text of the JSON, mapped here
# independently of the converter, is a row of the export and the export
# holds no other; and every check the JSON tests and the generators make
# has its home.
class TestCadrConversion < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROFILE = File.join(ROOT, "profiles/100")
  JSON_TABLE = JSON.parse(File.read(File.join(PROFILE, "cadr.json"))).freeze
  MODEL = LM::Cadr.load(PROFILE)
  C = LM::Cadr
  CONVERTER = File.join(ROOT, "tools/convert-cadr-dl")

  # The sections that are one cited entry each, by their path in the JSON.
  SINGLE = { %w[word] => :cadr_word, %w[alu_mode_bit] => :cadr_alu_mode_bit,
             %w[dispatch_memory] => :cadr_dispatch_memory,
             %w[dispatch_memory parity] => :cadr_dispatch_memory_parity }.freeze

  # Every check the JSON tests (tests/tools/test_profile_cadr.rb) and the
  # generator (tools/lib/lm/gen/cadr_tables.rb) make of cadr.json, with
  # its home after the conversion: constraints of rules/cadr.dl or
  # rules/metadata.dl, declarations of rules/cadr.dl, or a Ruby check
  # that stays (one that reads a file outside the profile, or what a
  # generator emits).
  HOMES = {
    "test_header_names_the_table_and_the_archive_of_the_other_tables" =>
      ["Ruby: the converter takes the table name; archive one (metadata.dl) over documents.dl's archive"],
    "test_every_field_lies_inside_the_48_bit_word" =>
      ["declaration cadr_field high, low 0..47", "constraint field_order", "constraint field_in_word"],
    "test_field_names_are_unique_and_classes_are_known" =>
      ["declaration cadr_entry lone per (section, name)", "declaration cadr_in_class class: cadr_class",
       "constraint field_classes"],
    "test_fields_of_one_class_overlap_only_where_they_share_bits" => ["constraint unshared_overlap"],
    "test_shared_bits_are_declared_on_both_fields" =>
      ["declaration cadr_field_shares other: cadr_field", "constraint shares_both_ways"],
    "test_every_class_has_a_distinct_two_bit_code" =>
      ["constraint class_coded", "constraint class_codes", "constraint class_code_range", "constraint code_once"],
    "test_the_alu_function_table_covers_every_five_bit_code_once" =>
      ["constraint alu_codes", "constraint alu_coded", "constraint code_once", "declaration cadr_code code 0..31"],
    "test_codes_are_unique_within_each_code_table" => ["constraint code_once"],
    "test_every_code_table_entry_has_a_symbol_like_name" =>
      ["constraint code_name_start", "constraint code_name_byte", "constraint code_name_length"],
    "test_two_bit_codes_join_their_bit_values" =>
      ["constraint byte_mode_bits", "constraint byte_mode_code", "constraint byte_mode_coded",
       "constraint transfer_bits", "constraint transfer_code",
       "constraint transfer_coded"],
    "test_every_field_has_a_default_that_fits_it" =>
      ["declaration cadr_field default_value", "constraint class_default_class", "constraint default_fits"],
    "test_overlapping_fields_agree_on_their_defaults" => ["constraint defaults_agree"],
    "test_every_table_link_names_a_code_table_whose_codes_fit_the_field" =>
      ["declaration cadr_field_codes table: cadr_section", "constraint field_codes_table",
       "constraint code_fits_field", "declaration cadr_field_codes_when selector: cadr_field",
       "constraint selector_link", "constraint selector_classes", "constraint selector_value_fits"],
    "test_sizes_name_every_memory_and_match_the_words_they_hold" =>
      ["constraint memory_known", "constraint memory_sized", "constraint memory_section",
       "declaration cadr_memory_words words, word_bits from 1", "constraint control_store_word",
       "constraint dispatch_memory_entries", "constraint control_store_words"],
    "test_prom_size_is_the_geometry_reset_and_boot_gives" =>
      ["constraint prom_geometry", "constraint prom_geometry_words", "constraint prom_words",
       "constraint prom_word_bits"],
    "test_dispatch_memory_fields_tile_the_entry" =>
      ["constraint bit_field_order", "constraint bit_field_overlap", "constraint bit_field_start",
       "constraint bit_field_gap", "constraint bit_field_fills"],
    "test_dispatch_parity_covers_every_other_bit_of_the_entry" =>
      ["constraint parity_field", "declaration cadr_dispatch_parity sense: cadr_parity_sense",
       "constraint parity_covers_below", "constraint parity_covers_from_zero", "constraint cited"],
    "test_every_entry_cites_at_least_one_source" => ["constraint cited"],
    "test_usim_citations_name_the_pinned_commit" => ["Ruby: the usim pin, on the exported commit"],
    "test_every_citation_names_a_known_document_and_a_range" =>
      ["declaration cite_* doc: document", "constraint cites_form", "constraint range_order",
       "declaration cite_* first, last intervals"],
    "test_every_document_but_usim_names_a_release_file_and_digest" =>
      ["constraint release_path", "constraint digest_length", "constraint digest_hex", "constraint no_source"],
    "test_names_are_unique_within_each_section" =>
      ["declaration cadr_entry lone per (section, name)", "declaration cadr_bit_field lone per (owner, name)"],
    "test_register_bit_fields_tile_the_register_width" =>
      ["constraint bit_field_width", "constraint bit_field_start", "constraint bit_field_gap",
       "constraint bit_field_fills", "constraint bit_field_overlap", "constraint bit_field_order",
       "declaration cadr_bit_field lone per (owner, name)"],
    "test_the_bus_address_space_tiles_the_22_bit_word_addresses" =>
      ["constraint bus_space_start", "constraint bus_space_gap", "constraint bus_space_fills",
       "constraint range_overlap", "constraint address_order"],
    "test_device_ranges_lie_in_their_window_and_do_not_overlap" =>
      ["constraint xbus_window", "constraint xbus_window_first", "constraint xbus_window_last",
       "constraint unibus_space", "constraint range_overlap"],
    "test_spy_registers_are_unique_and_inside_the_diagnostic_interface" =>
      ["constraint spy_once", "declaration cadr_spy_access access: cadr_access", "constraint diagnostic_interface",
       "constraint spy_below", "constraint spy_above", "constraint register_even"],
    "test_bus_interface_registers_are_inside_the_bus_interface" =>
      ["constraint bus_interface_once", "constraint bus_interface", "constraint bus_interface_below",
       "constraint bus_interface_above", "constraint register_even"],
    "test_every_unproven_entry_names_its_experiment_and_default" =>
      ["declaration status status: status_kind", "constraint no_derived", "constraint confirm_needed",
       "constraint default_needed", "constraint blank"],
    "test_every_disputed_entry_names_the_basis_of_its_default" =>
      ["declaration default_basis basis: basis", "constraint disputed_basis", "constraint safety_basis",
       "constraint safety_reason", "constraint usim_basis", "constraint unused_basis", "constraint agree_basis",
       "constraint deviation_basis", "Ruby: a deviation's TODO.md line, on the exported metadata"],
    "test_a_settled_entry_carries_no_experiment_default_or_discrepancy" =>
      ["constraint settled_confirm", "constraint settled_default", "constraint settled_basis",
       "constraint settled_discrepancy", "constraint settled_safety"],
    "test_compatibility_lists_every_oracle_only_entry_with_its_sheet" =>
      ["Ruby: docs/compatibility.md, on the exported status"],
    "test_compatibility_lists_every_usim_default_with_its_sheet" =>
      ["Ruby: docs/compatibility.md, on the exported status and default"],
    "generator: sizes words are a power of two" => ["constraint memory_power"],
    "generator: a field lies in the word and is at most 16 bits wide" =>
      ["constraint field_in_word", "constraint field_width", "constraint field_order"],
    "generator: code-table names do not collide in C" => ["Ruby: the generator, on what it emits"],
    "generator: the bit-field tables it emits exist, the mode register at 766012" =>
      ["Ruby: the generator, entries it picks by name"],
    "generator: a bit field lies in bits 31-0" => ["declaration cadr_bit_field high, low 0..31",
                                                   "constraint bit_field_order"],
    "generator: an address range is an octal pair, first to last" =>
      ["declaration cadr_address_range first, last integers", "constraint address_order"],
    "generator: alu_functions are the codes 0-31 in order" => ["constraint alu_codes", "constraint alu_order"],
    "generator: an alu kind is logical or arithmetic" => ["declaration cadr_alu_function kind: cadr_alu_kind"],
    "generator: an alu formula parses and its row agrees with it" => ["Ruby: the generator, on the formula text"]
  }.freeze

  def id(*parts) = LM::Profile::Facts.id("cadr", *parts.map { _1.to_s.gsub("+", " plus ") })

  # [id, section path, entry] for every cited entry of the JSON.
  def json_entries
    listed = C::SECTIONS.flat_map do |section|
      JSON_TABLE.fetch(section.to_s).map { [id(section, _1.fetch("name")), [section.to_s], _1] }
    end
    listed + SINGLE.map { |path, fact| [fact, path, JSON_TABLE.dig(*path)] }
  end

  def test_the_converter_writes_the_committed_facts
    out, err, status = Open3.capture3(RbConfig.ruby, CONVERTER, File.join(PROFILE, "cadr.json"))
    assert status.success?, err
    assert_equal File.read(File.join(PROFILE, "cadr.dl")), out, "cadr.dl is not what cadr.json converts to"
  end

  def test_the_converter_fails_on_a_key_no_rule_takes
    table = JSON.parse(File.read(File.join(PROFILE, "cadr.json")))
    table.fetch("fields").first["width_note"] = "dropped?"
    Dir.mktmpdir do |dir|
      path = File.join(dir, "cadr.json")
      File.write(path, JSON.generate(table))
      _, err, status = Open3.capture3(RbConfig.ruby, CONVERTER, path)
      refute status.success?
      assert_match(/fields\[0\]: no rule takes "width_note"/, err)
    end
  end

  def test_the_models_built_from_the_json_and_from_the_facts_are_equal
    json_model.each { |part, value| assert_equal value, MODEL.public_send(part), part.to_s }
    assert_equal (C::Model.members - [:metadata]).sort, json_model.keys.sort
  end

  def test_the_generators_write_the_same_from_the_json_and_from_the_facts
    %i[header alu_table alu_vectors].each do |mode|
      assert_equal LM::Gen::CadrTables.public_send(mode, JSON_TABLE, profile: "100"),
                   LM::Gen::CadrTables.public_send(mode, generator_input(MODEL), profile: "100"), mode.to_s
    end
  end

  def test_every_citation_and_mark_of_the_json_is_exported_and_no_other
    expected = json_metadata
    (LM::Datalog::MARKS.keys + %w[cite_lines cite_section cite_file cite_bytes]).each do |name|
      assert_equal expected.fetch(name, []).sort_by(&:inspect), MODEL.metadata.fetch(name).sort_by(&:inspect), name
    end
  end

  def test_every_text_of_the_json_is_a_row_of_its_relation
    relations = LM::Datalog.load(facts: C.facts(PROFILE), rules: C.rules(PROFILE), stated: C::STATED,
                                 columns: C::TABLE)
    json_texts.each do |name, rows|
      assert_equal rows.sort_by(&:inspect), relations.fetch(name).sort_by(&:inspect), name
    end
  end

  # The documents cadr.json names are documents.dl's: the same file,
  # digest, commit, pin, note and citation form. Two titles differ, since
  # devices names those files by another purpose, and documents.dl keeps
  # one title per document; the PROM image's note says it is cited by
  # bytes, which its citation form states.
  def test_the_documents_of_the_json_are_documents_dl_s
    meta = MODEL.metadata
    row = ->(name, doc) { meta.fetch(name).find { _1[:doc] == doc } }
    JSON_TABLE.fetch("documents").each do |name, doc|
      key = name.to_sym
      title = { uc_cadr: "Microcode hardware assignments", iob: "Programming documentation on the I/O board" }
      form = doc["binary"] ? :bytes : { memo: :section, usim: :file }.fetch(key, :lines)
      expected = { title: title.fetch(key, doc["title"]), file: doc["file"], sha256: doc["sha256"],
                   commit: doc["commit"], pin: doc["pin"], note: (doc["note"] unless key == :prom_image), form: }
      actual = { title: row.("document", key)&.fetch(:title), file: row.("release_file", key)&.fetch(:file),
                 sha256: row.("release_file", key)&.fetch(:sha256), commit: row.("commit", key)&.fetch(:commit),
                 pin: row.("pin", key)&.fetch(:file), note: row.("document_note", key)&.fetch(:note),
                 form: row.("cites_by", key)&.fetch(:form) }
      assert_equal expected, actual, name
    end
  end

  def test_the_usim_citations_name_the_pinned_commit
    pin = File.read(File.join(ROOT, "reference/usim.pin"))[/^commit=(\h{40})$/, 1]
    assert_equal [pin], MODEL.metadata.fetch("commit").select { _1[:doc] == :usim }.map { _1[:commit] }
  end

  def test_every_check_of_the_json_tests_and_generators_has_its_home
    tests = File.read(File.join(ROOT, "tests/tools/test_profile_cadr.rb")).scan(/^\s*def (test_\w+)/).flatten
    assert_empty tests - HOMES.keys, "a JSON test without a home"
    labels = %w[cadr metadata].flat_map do |name|
      File.read(File.join(PROFILE, "rules", "#{name}.dl")).scan(/^(\w+) ::/).flatten
    end
    named = HOMES.values.flatten.filter_map { _1[/\Aconstraint (\w+)\z/, 1] }
    assert_empty named - labels, "a home names no constraint"
  end

  private

  def json_model
    t = JSON_TABLE
    {
      archive: { name: t.dig("archive", "name"), sha256: t.dig("archive", "sha256") },
      word_bits: t.dig("word", "width"),
      memories: t.fetch("sizes").map { C::Memory.new(name: _1["name"], words: _1["words"], word_bits: _1["word_bits"]) },
      fields: t.fetch("fields").map { json_field(_1) },
      code_tables: json_sections do |entry|
        C::Code.new(name: entry["name"], code: entry["code"], classes: json_classes(entry)) if entry.key?("code")
      end,
      alu_functions: t.fetch("alu_functions").map do
        C::AluFunction.new(code: _1["code"], name: _1["name"], kind: _1["kind"].to_sym, result: _1["result"])
      end,
      dispatch_memory: json_dispatch_memory,
      registers: json_sections { |entry, section| json_register(entry, section) if entry.key?("width") }.values.flatten,
      address_ranges: json_sections do |entry|
        first, last = entry["octal"]&.map { Integer(_1, 8) }
        C::AddressRange.new(name: entry["name"], first:, last:) if first
      end,
      entries: json_entries.map { |fact, path, entry| C::Entry.new(id: fact, section: path.join("."), name: listed_name(path, entry)) }
                           .sort_by(&:id).to_h { [_1.id, _1] }
    }
  end

  # Each list section with an entry the block maps to a value: those
  # values, in list order, by section name.
  def json_sections
    C::SECTIONS.filter_map do |section|
      values = JSON_TABLE.fetch(section.to_s).filter_map { yield(_1, section.to_s) }
      [section.to_s, values] unless values.empty?
    end.to_h
  end

  # An entry's classes in class-code order.
  def json_classes(entry)
    codes = JSON_TABLE.fetch("classes").to_h { [_1["name"], _1["code"]] }
    entry.fetch("classes", []).sort_by { codes.fetch(_1) }
  end

  def json_field(f)
    high, low = f["bits"]
    tables = f.fetch("table", []).map { C::CodeLink.new(table: _1["name"], when: _1.fetch("when", {}).sort.to_h) }
    C::Field.new(name: f["name"], high:, low:, classes: json_classes(f), default_value: f["default_value"],
                 class_defaults: f.fetch("class_default_values", {}).sort.to_h, tables: tables.sort_by(&:table),
                 shares: f.fetch("shares", []).sort)
  end

  def json_bit_fields(list) = list.map { C::BitField.new(name: _1["name"], high: _1["bits"][0], low: _1["bits"][1]) }

  def json_dispatch_memory
    memory = JSON_TABLE.fetch("dispatch_memory")
    parity = memory.fetch("parity")
    C::DispatchMemory.new(entries: memory["entries"], fields: json_bit_fields(memory["fields"]),
                          parity: C::Parity.new(bit: parity["bit"], covers: parity["covers"], sense: parity["sense"].to_sym))
  end

  def json_register(entry, section)
    C::Register.new(section:, name: entry["name"], width: entry["width"], address: entry["address"]&.to_i(8),
                    access: entry["access"]&.to_sym, bit_fields: json_bit_fields(entry["bit_fields"]))
  end

  # A list entry's name; nil for a section that is one entry.
  def listed_name(path, entry) = (entry["name"] if path.size == 1 && C::SECTIONS.include?(path.first.to_sym))

  # The generators' input, the parsed JSON's shape, from a model: what
  # tools/gen-cadr-tables reads and nothing else.
  def generator_input(model)
    bits = ->(list) { list.map { { "name" => _1.name, "bits" => [_1.high, _1.low] } } }
    registers = model.registers.group_by(&:section).transform_values do |list|
      list.map do
        { "name" => _1.name, "address" => _1.address&.to_s(8), "access" => _1.access&.to_s,
          "bit_fields" => bits.(_1.bit_fields) }
      end
    end
    ranges = model.address_ranges.transform_values do |list|
      list.map { { "name" => _1.name, "octal" => [_1.first.to_s(8), _1.last.to_s(8)] } }
    end
    alu = model.alu_functions.map do
      { "code" => _1.code, "name" => _1.name, "kind" => _1.kind.to_s, "result" => _1.result }
    end
    { "word" => { "width" => model.word_bits },
      "sizes" => model.memories.map { { "name" => _1.name, "words" => _1.words, "word_bits" => _1.word_bits } },
      "fields" => model.fields.map { { "name" => _1.name, "bits" => [_1.high, _1.low] } },
      **model.code_tables.transform_values { |codes| codes.map { { "code" => _1.code, "name" => _1.name } } },
      "alu_functions" => alu, "dispatch_memory" => { "fields" => bits.(model.dispatch_memory.fields) },
      **registers, **ranges }
  end


  # Section 2's rows for every citation and mark of the JSON.
  def json_metadata
    json_entries.each_with_object(Hash.new { |h, k| h[k] = [] }) do |(fact, _, entry), rows|
      entry.fetch("sources").each { |source| rows[citation_relation(source)] << citation(fact, source) }
      rows["status"] << { fact:, status: entry["status"].tr("-", "_").to_sym } if entry["status"]
      rows["default_basis"] << { fact:, basis: entry["default_basis"].to_sym } if entry["default_basis"]
      %w[confirm default safety census discrepancy statement note].each do |mark|
        rows[mark] << { fact:, text: entry[mark] } if entry.key?(mark)
      end
    end
  end

  def citation_relation(source)
    return "cite_bytes" if source.key?("bytes")

    { "memo" => "cite_section", "usim" => "cite_file" }.fetch(source.fetch("doc"), "cite_lines")
  end

  def citation(fact, source)
    first, last = source["bytes"] || source.fetch("lines")
    { fact:, doc: source.fetch("doc").to_sym, **source.slice("section", "file").transform_keys(&:to_sym), first:, last: }
  end


  # The rows the JSON gives the table's relations that the model does not
  # hold whole: every list entry, the texts, and the columns some
  # sections' entries carry.
  def json_texts
    t = JSON_TABLE
    listed = json_entries.select { |_, path, entry| listed_name(path, entry) }
    rows = ->(key, &row) { listed.filter_map { |fact, _, e| row.(fact, e[key], e) if e.key?(key) } }
    text = ->(key) { rows.(key) { |fact, value| { entry: fact, text: value } } }
    { "cadr_entry" => listed.map do |fact, (section), e|
        { id: fact, section: section.to_sym, position: JSON_TABLE.fetch(section).index(e), name: e["name"] }
      end,
      "cadr_section_note" => %w[fields m_sources functional_destinations alu_functions].map do
        { section: _1.to_sym, text: t.fetch("#{_1}_note") }
      end,
      "cadr_effect" => text.("effect"), "cadr_selects" => text.("value"), "cadr_range_owner" => text.("owner"),
      "cadr_default_note" => text.("default_note"),
      "cadr_bit_field_meaning" => rows.("bit_fields") do |fact, list|
        list.map { { owner: fact, name: _1["name"], meaning: _1["meaning"] } }
      end.flatten,
      "cadr_byte_mode_bits" => rows.("mr") { |fact, mr, e| { entry: fact, mr:, sr: e["sr"] } },
      "cadr_transfer_bits" => rows.("r") { |fact, r, e| { entry: fact, r:, p: e["p"] } },
      "cadr_memory_words" => rows.("words") { |fact, words, e| { entry: fact, words:, word_bits: e["word_bits"] } },
      "cadr_register_address" => rows.("address") { |fact, address| { entry: fact, address: Integer(address, 8) } },
      "cadr_spy_access" => rows.("access") { |fact, access| { entry: fact, access: access.to_sym } },
      "cadr_field" => t.fetch("fields").map do
        { entry: id(:fields, _1["name"]), high: _1["bits"][0], low: _1["bits"][1], default_value: _1["default_value"],
          meaning: _1["meaning"] }
      end,
      "cadr_word" => [{ id: :cadr_word, width: t.dig("word", "width"), parity_bit: t.dig("word", "parity_bit"),
                        parity_note: t.dig("word", "parity"), bit_numbering: t.dig("word", "bit_numbering") }] }
  end
end
