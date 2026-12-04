# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/devices"
require_relative "../../tools/lib/lm/gen/state_layout"

# Transitional (docs/profile-datalog.md section 9, step 2): devices.json
# and its facts form devices.dl with documents.dl say the same. Every
# relation the facts state is mapped here from the JSON, independently of
# the converter, and must equal the export; the models built both ways are
# equal; and every check the JSON tests make has its home.
class TestDevicesConversion < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TABLE = JSON.parse(File.read(File.join(PROFILE, "devices.json"))).freeze
  LISTS = { "registers" => %w[reg register], "behaviour" => %w[beh behaviour],
            "interrupts" => %w[irq interrupt], "bus_reset" => %w[rst bus_reset] }.freeze
  # The columns of every stated relation (rules/metadata.dl, rules/devices.dl).
  STATED = LM::Devices::METADATA.merge(
    "devs_record" => { version: Integer, reserved_words: Integer, design: String, statement: String },
    "devs_block" => { device: Symbol, tag: String, ordinal: Integer },
    "device" => { name: Symbol, bus: Symbol },
    "device_cadr" => { device: Symbol, section: String, name: String },
    "device_io" => { device: Symbol, io_device: String },
    "devs_field" => { device: Symbol, ordinal: Integer, name: Symbol, count: Integer, width: Integer, mask: Integer,
                      rule: String },
    "devs_reserved" => { device: Symbol, field: Symbol },
    "devs_bit" => { device: Symbol, field: Symbol, bit: Integer, name: Symbol },
    "devs_bound" => { device: Symbol, field: Symbol, buffer: Symbol, max: Integer },
    "register" => LM::Devices::COLUMNS.fetch("register"),
    "register_last" => { register: Symbol, last: Integer },
    "register_io" => { register: Symbol, io: String },
    "register_layout" => { register: Symbol, layout: String },
    "register_devs" => { register: Symbol, field: Symbol },
    "behaviour" => { id: Symbol, device: Symbol, name: Symbol },
    "interrupt" => { id: Symbol, name: Symbol },
    "bus_reset" => { id: Symbol, name: Symbol }
  ).freeze
  EXPORT = LM::Datalog.load(facts: LM::Devices.facts(PROFILE), rules: LM::Devices.rules(PROFILE),
                            stated: LM::Devices::STATED, columns: STATED)
  MODEL = LM::Devices.load(PROFILE)

  def test_every_stated_relation_holds_exactly_the_jsons_rows
    expected = json_rows
    assert_equal STATED.keys.sort, (expected.keys | STATED.keys).sort, "a JSON key maps to no relation"
    STATED.each_key do |name|
      assert_equal expected.fetch(name, []).sort_by(&:inspect), EXPORT.fetch(name).sort_by(&:inspect), name
    end
  end

  def test_every_json_key_is_mapped
    keys = ->(value, path) do
      case value
      in Hash then value.flat_map { |k, v| (p = path == ["documents"] ? path : path + [k]) && [p.join("."), *keys.(v, p)] }
      in Array then value.flat_map { keys.(_1, path) }
      else []
      end
    end
    mapped = %w[table archive scope documents devs devices interrupts bus_reset]
    paths = keys.(TABLE, []).uniq
    unmapped = paths.reject { |p| KEY_HOMES.key?(p) || mapped.include?(p) }
    assert_empty unmapped
  end

  def test_the_models_built_from_the_json_and_from_the_facts_are_equal
    assert_equal json_model.devices, MODEL.devices
    assert_equal json_model.entries, MODEL.entries
    assert_equal json_model.archive, MODEL.archive
  end

  def test_the_device_record_and_the_generated_header_are_the_same_both_ways
    model = LM::StateLayout.load(PROFILE)
    from_json = json_devs
    assert_equal from_json, model.devs
    assert_equal LM::Gen::StateLayout.call(model: model.with(devs: from_json)), LM::Gen::StateLayout.call(model:)
  end

  # Every check of tests/tools/test_profile_devices.rb (the JSON form) and
  # of LM::StateLayout's devices reading has a home: a constraint or
  # declaration with a negative case in test_device_rules.rb, or a Ruby
  # check that reads the loaded model.
  CHECK_HOMES = {
    "test_header_names_the_table_and_the_archive_of_the_other_tables" => %w[ruby:archive],
    "test_every_document_but_usim_names_a_release_file_and_digest" =>
      %w[two_sources no_source release_path digest_length digest_hex],
    "test_usim_citations_name_the_pinned_commit" => %w[ruby:pin],
    "test_every_entry_cites_at_least_one_source" => %w[cited],
    "test_every_citation_names_a_known_document_and_a_line_range" => %w[decl:nodoc decl:line_zero range_order cites_form],
    "test_names_are_unique_within_each_list" => %w[decl:dup_name decl:id_twice decl:two_bits],
    "test_every_unproven_entry_names_its_experiment_and_default" =>
      %w[decl:status confirm_needed default_needed no_derived blank blank_start blank_end],
    "test_every_disputed_entry_names_the_basis_of_its_default" =>
      %w[disputed_basis safety_basis safety_reason usim_basis unused_basis agree_basis deviation_basis ruby:todo],
    "test_every_unproven_entry_names_the_basis_of_its_default" => %w[basis_needed],
    "test_every_oracle_only_entry_cites_usim_and_is_listed_in_compatibility" => %w[oracle_usim ruby:compatibility],
    "test_every_discrepancy_is_unverified" => %w[disputed],
    "test_a_settled_entry_carries_no_experiment_default_or_discrepancy" =>
      %w[settled_confirm settled_default settled_basis settled_discrepancy settled_safety],
    "test_register_ranges_do_not_overlap_and_unibus_registers_are_word_aligned" =>
      %w[register_backwards register_overlap unibus_aligned unibus_aligned_last],
    "test_every_register_lies_in_one_of_its_devices_cadr_ranges" => %w[ruby:cadr],
    "test_every_io_name_a_register_gives_places_the_register_where_io_json_does" => %w[ruby:io],
    "test_every_io_json_address_of_a_covered_device_is_a_register" => %w[ruby:io],
    "test_the_record_has_one_block_per_device_with_a_four_letter_tag" =>
      %w[decl:version decl:block block_order tag_length tag_letter],
    "test_the_record_is_a_whole_number_of_eight_byte_units_by_construction" => %w[decl:reserved_words devs_even],
    "test_reserved_fields_are_single_zero_words" => %w[reserved_field reserved_zero reserved_single],
    "test_every_buffer_index_names_its_buffer_and_stays_inside_it" =>
      %w[bound_field bound_buffer bound_length bound_mask bound_rule buffer_unreached],
    "test_record_fields_fit_their_width_and_every_one_belongs_to_a_register" =>
      %w[decl:width devs_mask_fits blank_end field_unused register_field register_reserved],
    "test_named_flag_bits_are_unique_and_inside_the_width" => %w[decl:two_bits bit_field bit_width],
    "StateLayout.devs: an odd device block" => %w[devs_even field_order]
  }.freeze
  # Where each JSON key path (documents by any name) went.
  KEY_HOMES = {
    "archive.name" => "archive", "archive.sha256" => "archive", "documents.title" => "document",
    "documents.file" => "release_file", "documents.sha256" => "release_file", "documents.pin" => "pin",
    "documents.commit" => "commit", "devs.design" => "devs_record", "devs.version" => "devs_record",
    "devs.statement" => "devs_record", "devs.reserved_words" => "devs_record", "devs.blocks" => "devs_block",
    "devs.blocks.tag" => "devs_block", "devs.blocks.device" => "devs_block"
  }.merge(
    %w[name bus cadr cadr.section cadr.name io_devices registers behaviour devs_fields].to_h { ["devices.#{_1}", "device"] },
    %w[name width mask rule count reserved bits bits.bit bits.name bounds bounds.buffer bounds.max]
      .to_h { ["devices.devs_fields.#{_1}", "devs_field"] },
    %w[devices.registers devices.behaviour interrupts bus_reset].product(
      %w[name statement sources sources.doc sources.section sources.file sources.lines status discrepancy confirm
         default default_basis safety census address width io layout read write power_on bus_reset devs last]
    ).to_h { |list, key| ["#{list}.#{key}", list] }
  ).freeze

  def test_every_json_check_has_a_home_with_a_negative_case
    rules = %w[metadata.dl devices.dl].map { File.read(File.join(PROFILE, "rules", _1)) }.join
    negatives = File.read(File.join(__dir__, "test_device_rules.rb"))
    old = File.read(File.join(__dir__, "test_profile_devices.rb")).scan(/def (test_\w+)/).flatten
    assert_equal old.sort, (CHECK_HOMES.keys - ["StateLayout.devs: an odd device block"]).sort
    CHECK_HOMES.values.flatten.uniq.reject { _1.include?(":") }.each do |label|
      assert_match(/^#{label} :: :-/, rules, label)
      assert_match(/"#{label}"/, negatives, "#{label}: no negative case")
    end
  end

  private

  # The rows each stated relation holds, mapped from the JSON.
  def json_rows
    rows = Hash.new { |h, k| h[k] = [] }
    add = ->(name, **row) { rows[name] << row }
    add.("archive", name: TABLE["archive"]["name"], sha256: TABLE["archive"]["sha256"])
    forms = { "memo" => :section, "usim" => :file }
    TABLE["documents"].each do |name, doc|
      d = name.to_sym
      add.("document", doc: d, title: doc["title"])
      add.("release_file", doc: d, file: doc["file"], sha256: doc["sha256"]) if doc["file"]
      add.("commit", doc: d, commit: doc["commit"]) if doc["commit"]
      add.("pin", doc: d, file: doc["pin"]) if doc["pin"]
      add.("cites_by", doc: d, form: forms.fetch(name, :lines))
    end
    devs = TABLE["devs"]
    add.("devs_record", version: devs["version"], reserved_words: devs["reserved_words"], design: devs["design"],
                        statement: devs["statement"])
    devs["blocks"].each_with_index { |b, i| add.("devs_block", device: b["device"].to_sym, tag: b["tag"], ordinal: i) }
    TABLE["devices"].each do |d|
      dev = d["name"].to_sym
      add.("device", name: dev, bus: d["bus"].to_sym)
      d["cadr"].each { add.("device_cadr", device: dev, section: _1["section"], name: _1["name"]) }
      d["io_devices"].each { add.("device_io", device: dev, io_device: _1) }
      d["devs_fields"].each_with_index do |f, i|
        field = f["name"].to_sym
        add.("devs_field", device: dev, ordinal: i, name: field, count: f.fetch("count", 1), width: f["width"],
                           mask: Integer(f["mask"], 8), rule: f["rule"])
        add.("devs_reserved", device: dev, field:) if f["reserved"]
        f.fetch("bits", []).each { add.("devs_bit", device: dev, field:, bit: _1["bit"], name: _1["name"].to_sym) }
        add.("devs_bound", device: dev, field:, buffer: f["bounds"]["buffer"].to_sym, max: f["bounds"]["max"]) if f["bounds"]
      end
    end
    each_entry do |list, device, entry, id|
      relation = LISTS.fetch(list).last
      case relation
      in "register"
        add.("register", id:, device:, name: entry["name"].to_sym, address: Integer(entry["address"], 8),
                         width: entry["width"], read: entry["read"], write: entry["write"],
                         power_on: entry["power_on"], bus_reset: entry["bus_reset"])
        add.("register_last", register: id, last: Integer(entry["last"], 8)) if entry["last"]
        entry.fetch("io", []).each { add.("register_io", register: id, io: _1) }
        add.("register_layout", register: id, layout: entry["layout"]) if entry["layout"]
        entry["devs"].each { add.("register_devs", register: id, field: _1.to_sym) }
      in "behaviour" then add.("behaviour", id:, device:, name: entry["name"].to_sym)
      else add.(relation, id:, name: entry["name"].to_sym)
      end
      add.("statement", fact: id, text: entry["statement"])
      entry["sources"].each do |s|
        first, last = s["lines"]
        doc = s["doc"].to_sym
        if s["section"] then add.("cite_section", fact: id, doc:, section: s["section"], first:, last:)
        elsif s["file"] then add.("cite_file", fact: id, doc:, file: s["file"], first:, last:)
        else add.("cite_lines", fact: id, doc:, first:, last:)
        end
      end
      add.("status", fact: id, status: entry["status"].tr("-", "_").to_sym) if entry["status"]
      add.("default_basis", fact: id, basis: entry["default_basis"].to_sym) if entry["default_basis"]
      %w[confirm default safety census discrepancy].each { add.(_1, fact: id, text: entry[_1]) if entry[_1] }
    end
    rows
  end

  # Each cited entry: its list, its device (a symbol, or nil), the entry and its id.
  def each_entry(&)
    TABLE["devices"].each do |d|
      %w[registers behaviour].each do |list|
        d[list].each { yield list, d["name"].to_sym, _1, :"#{LISTS[list].first}_#{d["name"]}_#{_1["name"]}" }
      end
    end
    %w[interrupts bus_reset].each { |list| TABLE[list].each { yield list, nil, _1, :"#{LISTS[list].first}_#{_1["name"]}" } }
  end

  def json_model
    devices = TABLE["devices"].map do |d|
      registers = d["registers"].map do |r|
        first = Integer(r["address"], 8)
        LM::Devices::Register.new(id: :"reg_#{d["name"]}_#{r["name"]}", name: r["name"].to_sym, first:,
                                  last: r["last"] ? Integer(r["last"], 8) : first, io: r.fetch("io", []).sort)
      end
      LM::Devices::Device.new(name: d["name"].to_sym, bus: d["bus"].to_sym,
                              cadr: d["cadr"].map { LM::Devices::CadrRange.new(section: _1["section"], name: _1["name"]) }
                                      .sort_by { [_1.section, _1.name] },
                              io_devices: d["io_devices"].sort, registers: registers.sort_by(&:first))
    end
    entries = []
    each_entry { |list, device, entry, id| entries << [id, (device || list).to_s, entry["name"].to_sym] }
    LM::Devices::Model.new(archive: TABLE["archive"].transform_keys(&:to_sym), devices: devices.sort_by(&:name),
                           entries: entries.sort.to_h { |id, section, name| [id, LM::Devices::Entry.new(id:, section:, name:)] },
                           metadata: nil)
  end

  # The device record as LM::StateLayout read it from devices.json.
  def json_devs
    by_name = TABLE["devices"].to_h { [_1["name"], _1] }
    blocks = TABLE["devs"]["blocks"].map do |b|
      specs = by_name.fetch(b["device"])["devs_fields"]
      words = specs.map { _1.fetch("count", 1) }.each_with_object([0]) { |n, acc| acc << (acc.last + n) }
      fields = specs.zip(words).map do |f, word|
        LM::StateLayout::DevsField.new(name: f["name"], word:, count: f.fetch("count", 1), mask: Integer(f["mask"], 8),
                                       reserved: f.fetch("reserved", false), bounds: f["bounds"])
      end
      LM::StateLayout::DevsBlock.new(tag: b["tag"], device: b["device"], fields:)
    end
    LM::StateLayout::Devs.new(version: TABLE["devs"]["version"], blocks:)
  end
end
