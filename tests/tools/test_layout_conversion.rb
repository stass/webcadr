# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/layout"
require_relative "../../tools/lib/lm/profile/layout"

# Transitional (docs/profile-datalog.md section 9, until step B):
# layout.json and its facts form layout.dl say the same. The extractor's
# mapping of the committed layout.json writes the committed layout.dl; the
# model the loader builds from the facts equals the one built here from
# the JSON; every citation, named source and mark of the JSON, mapped here
# independently of the extractor, is a row of the export and the export
# holds no other; the generators, which read the facts, write the
# committed headers; and every check the generators made of the layout
# data has its home.
class TestLayoutConversion < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROFILE = File.join(ROOT, "profiles/100")
  JSON_TABLE = JSON.parse(File.read(File.join(PROFILE, "layout.json"))).freeze
  MODEL = LM::Layout.load(PROFILE)
  L = LM::Layout

  def id(*parts) = LM::Profile::Facts.id(*parts)

  # layout.dl as the extractor writes it from sections (layout.json's).
  def write(sections)
    archive = Data.define(:name, :sha256).new(**JSON_TABLE.fetch("archive").transform_keys(&:to_sym))
    files = citations(sections).to_h { _1.values_at("file", "sha256") }
    LM::Profile::Facts.write(table: "layout", archive:, files:, schema: LM::Profile::Layout::SCHEMA,
                             sections: LM::Profile::Layout.facts(sections))
  end

  def test_the_extractor_writes_the_committed_facts_from_the_committed_json
    assert_equal File.read(File.join(PROFILE, "layout.dl")), write(JSON_TABLE.except("table", "archive")),
                 "layout.dl is not what the extractor writes"
  end

  # The committed table has no conflict; the extractor writes one, with
  # an unverified status, when two sources disagree. The area layout that
  # the builder places elsewhere loads; a page value or a window that
  # disagrees with the microcode, or a probe stride that is not the entry
  # size, is written and then refused by the rule it breaks, as the
  # generators refuse it.
  def test_each_conflict_the_extractor_can_write_is_loaded_or_refused_by_its_rule
    layout = edited do |sections|
      origin = { "name" => "SYSTEM-COMMUNICATION-AREA", "value" => 17, "citation" => sections.dig("areas", "citation") }
      sections.fetch("area_layout").merge!("status" => "unverified", "conflicts_with" => [origin])
    end
    assert_equal [{ fact: :layout_area_layout, other: :layout_area_layout_conflict0 }],
                 load_text(layout).metadata.fetch("conflicts_with")

    { "microcode_byte" => ["page_hash_fields", "microcode", "position"],
      "window_internal" => ["address_windows", "internal", "value"] }.each do |rule, (section, key, field)|
      text = edited do |sections|
        entry = sections.dig(section, "entries").find { _1[key] }
        entry.fetch(key)[field] += 1
        entry.merge!("status" => "unverified", "conflicts_with" => [key], "confirm" => "E15")
      end
      assert_match(/constraint #{rule} violated/, assert_raises(LM::Datalog::Error) { load_text(text) }.message)
    end
    stride = edited do |sections|
      sections.fetch("page_hash_table").then { _1.merge!("status" => "unverified", "conflicts_with" => ["probe_stride"]) }
              .fetch("probe_stride")["value"] += 1
    end
    assert_match(/constraint probe_stride violated/, assert_raises(LM::Datalog::Error) { load_text(stride) }.message)
  end

  # layout.dl from a copy of the committed sections that change edits.
  def edited
    sections = JSON.parse(JSON.generate(JSON_TABLE.except("table", "archive")))
    yield sections
    write(sections)
  end

  def load_text(text) =
    Dir.mktmpdir do |dir|
      File.write(File.join(dir, "layout.dl"), text)
      L.load(PROFILE, layout: File.join(dir, "layout.dl"))
    end

  def test_the_models_built_from_the_json_and_from_the_facts_are_equal
    json_model.each { |section, value| assert_equal value, MODEL.public_send(section), section.to_s }
    assert_equal (L::Model.members - [:metadata]).sort, json_model.keys.sort
  end

  # The headers the generators write from the facts are the committed
  # ones, which `make check-generated` holds to the generators' output.
  def test_the_generators_write_the_committed_headers_from_the_facts
    { "gen-address-layout" => "address_layout.h", "gen-objects-table" => "objects_table.h" }.each do |tool, header|
      out, err, status = Open3.capture3(RbConfig.ruby, File.join(ROOT, "tools", tool), PROFILE)
      assert status.success?, err
      assert_equal File.read(File.join(ROOT, "include/lm", header)), out, "#{tool} does not write #{header}"
    end
  end

  def test_every_citation_source_and_mark_of_the_json_is_exported_and_no_other
    expected = json_metadata
    L::METADATA.each_key do |name|
      next if L::DOCUMENTS.key?(name)

      assert_equal expected.fetch(name, []).sort_by(&:inspect), MODEL.metadata.fetch(name).sort_by(&:inspect), name
    end
  end

  # Each check the generators made of layout.json (tools/lib/lm/gen/
  # address_layout.rb, objects_table.rb) and each rule profiles/100/
  # README.md states of the table, with the constraints that hold it;
  # test_layout_rules.rb breaks each. The checks that stay in the
  # generators, on the model, are those of what a generator emits: the
  # entries it picks by name (the M-memory, the status codes and their
  # disjointness from the halting statuses, the valid and frame fields,
  # the allocator's words and constants), C names and comments, and
  # io.json and fef.json (test_gen_address_layout.rb). The range checks
  # the generators made rest on rules/layout.dl's declarations, which
  # test_layout_rules.rb also breaks.
  HOMES = {
    "address_space page geometry" => %w[page_size page_count mapped_bits mapped_below_pointer],
    "address_space PAGE-SIZE" => %w[page_size_constant],
    "the virtual page number field" => %w[virtual_page_field virtual_page_fields],
    "A-memory registers, in order" => %w[register_memory register_name register_address pht_register_order
                                         state_register_order],
    "the sections and sub-objects a generator looks up exist and have their kinds" =>
      %w[part_kind held named_constant named_page_field scratch_list],
    "lowest_direct initial is the paged limit" => %w[lowest_direct lowest_direct_form],
    "page hash fields lie in an entry word" => %w[pht_word pht_words],
    "a byte specifier's value and its microcode counterpart" => %w[byte_value byte_in_word microcode_byte microcode_size],
    "every byte field lies in a 32-bit word" => %w[field_in_word own_field_in_word],
    "halting map statuses" => %w[halting_some halting_status],
    "fixed areas in order, the dynamic origin after them" => %w[area_numbers area_fixed area_not_fixed area_unplaced
                                                               area_placed area_first area_pages area_last_short
                                                               area_last_padding area_follows area_dynamic
                                                               area_quantum],
    "area_layout derives from AREA-LIST" => %w[area_list],
    "region bits names" => %w[region_order region_byte_name region_value_name],
    "system communication words" => %w[sys_com_value sys_com_code sys_com_init sys_com_page],
    "scratch pad placement" => %w[scratch_index scratch_pointer scratch_parameter],
    "the page hash's shape" => %w[probe_stride hash_bytes hash_constants hash_registers hash_register hash_size
                                  hash_sizes hash_width hash_in_pointer hash_empty],
    "the lookup end" => %w[lookup_end],
    "page hash table and physical page data sizes" => %w[pht_cold_load ppd_frames ppd_memory ppd_no_entry],
    "the map reload's fields" => %w[reload_position reload_size reload_word reload_covers],
    "address windows" => %w[window_aligned window_above_mapped window_in_pointer window_literal window_microcode
                            window_internal window_no_internal window_internal_alone window_shared window_unrouted
                            windows_routed]
  }.freeze

  def test_every_generator_check_of_the_layout_data_has_its_home
    rules = File.read(File.join(PROFILE, "rules/layout.dl"))
    labels = rules.scan(/^(\w+) ::/).flatten
    homes = HOMES.values.flatten
    assert_empty homes - labels, "a home names no constraint"
    assert_empty labels - homes - %w[no_default no_default_source], "a constraint is home to no check"
  end

  private

  # ---- The model, from the JSON ----

  def json_model
    @json_model ||= {
      archive: JSON_TABLE.fetch("archive").transform_keys(&:to_sym),
      constants: L::Constants.new(form: section("constants").fetch("form"),
                                  entries: constants(:layout_constants, section("constants"))),
      address_space: L::Space.new(id: :layout_address_space,
                                  **section("address_space").slice(*%w[page_size page_bits pointer_bits mapped_bits pages])
                                                            .transform_keys(&:to_sym)),
      areas: areas, area_layout: area_layout, system_communication: system_communication, scratch_pad: scratch_pad,
      region_bits: region_bits, page_hash_fields: page_hash_fields, page_hash_table: page_hash_table,
      physical_page_data: physical_page_data, map_reload: map_reload, wired_map: wired_map,
      address_windows: address_windows,
      state_registers: section("state_registers").fetch("entries").map { symbol(id(:layout_state_registers, _1.fetch("name")), _1) },
      a_memory_arrays: L::AMemoryArrays.new(source: header(:layout_a_memory_arrays, section("a_memory_arrays")),
                                            entries: constants(:layout_a_memory_arrays, section("a_memory_arrays")))
    }
  end

  def section(name) = JSON_TABLE.fetch(name)

  # The source a record holding one release name and a citation names.
  def header(source_id, record)
    kind = %w[name list block dispatch].find { record[_1].is_a?(String) }
    L::Source.new(id: source_id, kind: kind.to_sym, name: record.fetch(kind))
  end

  def constants(section_id, record) =
    record.fetch("entries").map { L::Constant.new(id: id(section_id, _1.fetch("name")), name: _1.fetch("name"), value: _1.fetch("value")) }
          .sort_by(&:name)

  SETS = %w[wired read_only pdl_buffer list_structured static].freeze

  def areas
    areas = section("areas")
    L::Areas.new(source: header(:layout_areas, areas),
                 **%w[last_fixed sizes region_sizes].to_h { [_1.to_sym, header(id(:layout_areas, _1), areas.fetch(_1))] },
                 sets: areas.fetch("sets").to_h { |set, list| [set.to_sym, header(id(:layout_areas, "sets", set), list)] }.sort.to_h,
                 entries: areas.fetch("entries").map do |a|
                   L::Area.new(id: id(:layout_areas, a.fetch("name")), number: a.fetch("number"), name: a.fetch("name"),
                               pages: a.fetch("pages"), region_size: a.fetch("region_size"), fixed: a.fetch("fixed"),
                               sets: SETS.select { a.fetch(_1) == true }.map(&:to_sym).sort)
                 end)
  end

  def area_layout
    layout = section("area_layout")
    numbers = section("areas").fetch("entries").to_h { [_1.fetch("name"), _1.fetch("number")] }
    L::AreaLayout.new(id: :layout_area_layout, dynamic_origin: layout.fetch("dynamic_origin"),
                      places: layout.fetch("entries").map do |p|
                        L::Place.new(number: numbers.fetch(p.fetch("name")), name: p.fetch("name"), origin: p.fetch("origin"),
                                     words: p.fetch("words"))
                      end.sort_by(&:number))
  end

  def system_communication
    sys = section("system_communication")
    assignment = sys.fetch("assignment")
    L::SystemCommunication.new(source: header(:layout_system_communication, sys),
                               assignment: L::Assignment.new(id: :layout_system_communication_assignment,
                                                             **assignment.slice("shift", "init", "delta").transform_keys(&:to_sym)),
                               entries: sys.fetch("entries").map do |w|
                                 L::Word.new(id: id(:layout_system_communication, w.fetch("name")),
                                             **w.slice("name", "code", "value").transform_keys(&:to_sym))
                               end.sort_by(&:code))
  end

  def scratch_pad
    pad = section("scratch_pad")
    lists = %w[pointers parameters temps].to_h do |key|
      list_id = id(:layout_scratch_pad, key)
      list = pad.fetch(key)
      [key.to_sym, L::ScratchList.new(source: header(list_id, list),
                                      entries: list.fetch("entries").map do |w|
                                        L::ScratchWord.new(id: id(list_id, w.fetch("name")), name: w.fetch("name"),
                                                           index: w.fetch("index"), offset: w["offset"])
                                      end.sort_by(&:index))]
    end
    L::ScratchPad.new(id: :layout_scratch_pad, **lists)
  end

  def byte(entry) = entry.key?("position") ? L::Byte.new(position: entry.fetch("position"), size: entry.fetch("size")) : nil

  def microcode_field(field_id, field) =
    L::MicrocodeField.new(id: field_id, **field.slice("name", "position", "size").transform_keys(&:to_sym))

  def region_bits
    bits = section("region_bits")
    L::RegionBits.new(source: header(:layout_region_bits, bits),
                      entries: bits.fetch("entries").map do |e|
                        L::RegionBit.new(id: id(:layout_region_bits, e.fetch("name")), name: e.fetch("name"),
                                         value: e.fetch("value"), byte: byte(e))
                      end)
  end

  def page_hash_fields
    fields = section("page_hash_fields")
    entries = fields.fetch("entries").map do |e|
      entry_id = id(:layout_page_hash_fields, e.fetch("name"))
      L::PageValue.new(id: entry_id, name: e.fetch("name"), value: e.fetch("value"), byte: byte(e),
                       microcode: e["microcode"]&.then { microcode_field(id(entry_id, "microcode"), _1) })
    end
    only = fields.fetch("microcode_only").each_with_index.map do |f, k|
      microcode_field(id(:layout_page_hash_fields, "microcode_only#{k}"), f)
    end
    L::PageHashFields.new(source: header(:layout_page_hash_fields, fields), entries: entries.sort_by(&:name),
                          microcode_only: only.sort_by(&:name))
  end

  def symbol(symbol_id, entry) = L::MemorySymbol.new(id: symbol_id, **entry.slice("name", "memory", "value").transform_keys(&:to_sym))

  def page_hash_table
    table = section("page_hash_table")
    hash, ending = table.fetch("hash"), table.fetch("end")
    hash_id = :layout_page_hash_table_hash
    L::PageHashTable.new(
      id: :layout_page_hash_table, **table.slice("entry_words", "cold_load_pages", "cold_load_entries").transform_keys(&:to_sym),
      probe_stride: L::Value.new(id: :layout_page_hash_table_probe_stride, value: table.fetch("probe_stride").fetch("value")),
      hash: L::PageHash.new(
        source: header(hash_id, hash),
        byte_fields: hash.fetch("byte_fields").each_with_index.map do |f, k|
          size = f.fetch("size")
          L::HashByte.new(id: id(hash_id, "byte_fields#{k}"), position: f.fetch("position"),
                          size: size.is_a?(Integer) ? size : nil,
                          size_less: size.is_a?(Hash) ? L::SizeLess.new(name: size.fetch("name"), minus: size.fetch("minus")) : nil)
        end,
        constants: hash.fetch("constants").each_with_index.map { |c, k| L::Value.new(id: id(hash_id, "constants#{k}"), value: c.fetch("value")) },
        registers: hash.fetch("registers")
      ),
      end: L::LookupEnd.new(id: :layout_page_hash_table_end, value: ending.fetch("value"), rule: ending.fetch("rule"),
                            delete: header(:layout_page_hash_table_end_delete, ending.fetch("delete"))),
      registers: table.fetch("registers").each_with_index.map { |r, k| symbol(id(:layout_page_hash_table, "registers#{k}"), r) }
    )
  end

  def physical_page_data
    data = section("physical_page_data")
    field = ->(key) { L::Field.new(id: id(:layout_physical_page_data, key), **data.fetch(key).slice("position", "size").transform_keys(&:to_sym)) }
    L::PhysicalPageData.new(id: :layout_physical_page_data, pht_index: field.("pht_index"), gc_data: field.("gc_data"),
                            no_entry: L::Value.new(id: :layout_physical_page_data_no_entry, value: data.fetch("no_entry").fetch("value")),
                            **data.slice("cold_load_pages", "cold_load_frames", "cold_load_memory_words").transform_keys(&:to_sym))
  end

  def map_reload
    reload = section("map_loads").fetch("reload")
    reload_id = :layout_map_loads_reload
    L::MapReload.new(source: header(reload_id, reload), swap_statuses: reload.fetch("swap_statuses").sort,
                     dispatch: header(id(reload_id, "dispatch"), reload.fetch("dispatch")),
                     verify: header(id(reload_id, "verify"), reload.fetch("verify")),
                     halting_map_statuses: reload.fetch("verify").fetch("halting_map_statuses").sort,
                     **%w[word map_bits entry_bits].to_h { [_1.to_sym, microcode_field(id(reload_id, _1), reload.fetch(_1))] })
  end

  def wired_map
    wired = section("map_loads").fetch("wired")
    L::WiredMap.new(source: header(:layout_map_loads_wired, wired),
                    wired_size: header(:layout_map_loads_wired_wired_size, wired.fetch("wired_size")),
                    byte_values: wired.fetch("byte_values").map { L::ByteValue.new(**_1.transform_keys(&:to_sym)) }.sort_by(&:field),
                    **wired.slice(*%w[map_bits access_code status_code meta_bits representation_type extra_pdl_meta_bit
                                      oldspace_meta_bit rule]).transform_keys(&:to_sym))
  end

  def address_windows
    windows = section("address_windows")
    lowest = windows.fetch("lowest_direct")
    lowest_id = :layout_address_windows_lowest_direct
    L::AddressWindows.new(
      id: :layout_address_windows, form: windows.fetch("form"),
      entries: windows.fetch("entries").map do |w|
        window_id = id(:layout_address_windows, w.fetch("name"))
        assigns = %w[microcode internal].to_h do |key|
          [key.to_sym, w.fetch(key)&.then { L::Assign.new(id: id(window_id, key), name: _1.fetch("name"), value: _1.fetch("value")) }]
        end
        L::Window.new(id: window_id, window: w.fetch("window").to_sym,
                      **w.slice(*%w[name address literal position size]).transform_keys(&:to_sym), **assigns)
      end.sort_by { [_1.address, _1.window] },
      lowest_direct: L::LowestDirect.new(symbol: symbol(lowest_id, lowest), initial: lowest.fetch("initial"),
                                         initial_form: L::Source.new(id: id(lowest_id, "initial"), kind: :name,
                                                                     name: lowest.fetch("initial_form")))
    )
  end

  # ---- The metadata, from the JSON ----

  # The rows docs/profile-datalog.md section 2 gives every citation, named
  # source and mark of the JSON, by a walk of the whole table: a record's
  # id is its section's, layout_<section>; an entries element's is its
  # list's and its name; a sub-object's under key K is its owner's and K;
  # a list element's its owner's, K and its index; a derived_from string
  # names a key of the record, whose sub-object it derives from.
  def json_metadata
    rows = Hash.new { |h, k| h[k] = [] }
    JSON_TABLE.except("table", "archive").each { |name, value| walk(value, id(:layout, name), rows) }
    files = citations(JSON_TABLE.except("archive")).map { _1.values_at("file", "sha256") }.uniq
    rows.merge("archive" => [JSON_TABLE.fetch("archive").transform_keys(&:to_sym)],
               "cited_file" => files.map { |file, sha256| { file:, sha256: } })
  end

  def citations(value)
    case value
    in Hash if value.key?("sha256") then [value]
    in Hash then value.values.flat_map { citations(_1) }
    in Array then value.flat_map { citations(_1) }
    else []
    end
  end

  def cite(fact_id, citation)
    assert_equal %w[file line sha256], citation.keys.sort, "a citation of #{fact_id}"
    { fact: fact_id, file: citation.fetch("file"), line: citation.fetch("line") }
  end

  def walk(record, record_id, rows)
    return unless record.is_a?(Hash)

    record["citation"]&.then do |citation|
      rows["cite_line"] << cite(record_id, citation)
      kind = %w[name list block dispatch].find { record[_1].is_a?(String) }
      rows["source"] << { id: record_id, kind: kind.to_sym, name: record.fetch(kind) } unless data_row?(record)
    end
    record["initial_citation"]&.then do |citation|
      initial = id(record_id, "initial")
      rows["cite_line"] << cite(initial, citation)
      rows["source"] << { id: initial, kind: :name, name: record.fetch("initial_form") }
    end
    record["status"]&.then { rows["status"] << { fact: record_id, status: _1.to_sym } }
    record["confirm"]&.then { rows["confirm"] << { fact: record_id, text: _1 } }
    rows["rule"] << { fact: record_id, text: record.fetch("rule") } if record["status"] == "derived"
    record.fetch("derived_from", []).each_with_index do |source, k|
      next rows["derived_from"] << { fact: record_id, source: id(record_id, source) } if source.is_a?(String)

      source_id = id(record_id, "from#{k}")
      rows["derived_from"] << { fact: record_id, source: source_id }
      walk(source, source_id, rows)
    end
    record.except("derived_from").each do |key, value|
      case value
      in Hash then walk(value, id(record_id, key), rows)
      in Array if key == "entries" then value.each { walk(_1, id(record_id, _1.fetch("name")), rows) }
      in Array then value.each_with_index { |element, k| walk(element, id(record_id, "#{key}#{k}"), rows) }
      else nil
      end
    end
  end

  # A cited record that carries values beside its name is a row of a
  # table relation, not a named source: an entry, a microcode field, a
  # symbol, an ASSIGN, a window, a cited value or byte field.
  def data_row?(record) = (record.keys & %w[value position size memory window code index number shift]).any? && !record.key?("entries")
end
