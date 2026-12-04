# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "compatibility_table"

# Schema and consistency checks on the hand-written device table
# profiles/100/devices.json: citations, the status rules of
# profiles/100/README.md, register addresses against io.json's derived
# placement and cadr.json's address ranges, and the device record's fields.
class TestProfileDevices < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TABLE = JSON.parse(File.read(File.join(PROFILE, "devices.json"))).freeze
  CADR = JSON.parse(File.read(File.join(PROFILE, "cadr.json"))).freeze
  IO_TABLE = JSON.parse(File.read(File.join(PROFILE, "io.json"))).freeze
  STATUSES = [nil, "unverified", "oracle-only"].freeze
  BASES = %w[usim unused safety deviation documents_agree].freeze
  TODO_MD = File.read(File.expand_path("../../TODO.md", __dir__)).freeze
  XBUS_IO_FIRST = 0o17000000
  WINDOWS = { "xbus" => "xbus_io", "unibus" => "unibus" }.freeze
  CADR_SECTIONS = { "xbus" => "xbus_io_devices", "unibus" => "unibus_addresses" }.freeze

  def test_header_names_the_table_and_the_archive_of_the_other_tables
    assert_equal "devices", TABLE["table"]
    assert_equal CADR["archive"], TABLE["archive"]
  end

  def test_every_document_but_usim_names_a_release_file_and_digest
    TABLE["documents"].reject { |name, _| name == "usim" }.each do |name, doc|
      assert doc["file"].start_with?("sys/"), name
      assert_match(/\A\h{64}\z/, doc["sha256"], name)
    end
  end

  def test_usim_citations_name_the_pinned_commit
    pin = File.read(File.expand_path("../../reference/usim.pin", __dir__))[/^commit=(\h+)$/, 1]
    assert_equal pin, TABLE["documents"]["usim"]["commit"]
  end

  def test_every_entry_cites_at_least_one_source
    entries.each { |where, entry| refute_empty entry.fetch("sources", []), where }
  end

  def test_every_citation_names_a_known_document_and_a_line_range
    entries.each do |where, entry|
      entry["sources"].each do |citation|
        assert TABLE["documents"].key?(citation["doc"]), "#{where}: #{citation}"
        first, last = citation.fetch("lines")
        assert first.positive? && first <= last, "#{where}: #{citation}"
        assert citation["file"], "#{where}: usim citation needs a file" if citation["doc"] == "usim"
        assert citation["section"], "#{where}: memo citation needs a section" if citation["doc"] == "memo"
      end
    end
  end

  def test_names_are_unique_within_each_list
    lists = devices.flat_map { |d| %w[registers behaviour devs_fields].map { ["#{d["name"]}.#{_1}", d[_1]] } } +
            %w[devices interrupts bus_reset].map { [_1, TABLE[_1]] }
    lists.each do |where, list|
      names = list.map { _1["name"] }
      assert_equal names.uniq, names, where
    end
  end

  def test_every_unproven_entry_names_its_experiment_and_default
    entries.each do |where, entry|
      assert_includes STATUSES, entry["status"], where
      next unless entry["status"]

      %w[confirm default].each { refute_empty entry.fetch(_1).strip, "#{where}: #{_1}" }
    end
  end

  # A disputed fact defaults to usim unless usim would be unsafe in the
  # runtime, the reference fork is to adopt a deviation, or the census shows
  # the form unused; the basis says which and carries its evidence.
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

  # A default is what the model does instead of an unsettled fact, so it
  # always says why: usim's behaviour, a safety reason, a deviation or the census.
  def test_every_unproven_entry_names_the_basis_of_its_default
    entries.select { |_, entry| entry["status"] }.each do |where, entry|
      assert_includes BASES, entry["default_basis"], where
    end
  end

  # docs/compatibility.md lists each oracle-only entry, and nothing else,
  # in its devices.json table with the sheet that would confirm it.
  def test_every_oracle_only_entry_cites_usim_and_is_listed_in_compatibility
    oracle_only = entries.select { |_, entry| entry["status"] == "oracle-only" }
    oracle_only.each { |where, entry| assert entry["sources"].any? { _1["doc"] == "usim" }, where }
    rows = CompatibilityTable.rows("`profiles/100/devices.json`")
    refute_empty oracle_only
    assert_equal oracle_only.map { |where, _| where.sub(".", " ") }.sort, rows.keys.sort
    rows.each { |key, cells| assert(cells.size == 2 && !cells.last.empty?, "#{key}: no sheet") }
  end

  def test_every_discrepancy_is_unverified
    entries.select { |_, entry| entry["discrepancy"] }.each do |where, entry|
      assert_equal "unverified", entry["status"], where
    end
  end

  def test_a_settled_entry_carries_no_experiment_default_or_discrepancy
    entries.reject { |_, entry| entry["status"] }.each do |where, entry|
      assert_empty entry.keys & %w[confirm default default_basis discrepancy safety], where
    end
  end

  def test_register_ranges_do_not_overlap_and_unibus_registers_are_word_aligned
    registers.group_by { |device, _| device["bus"] }.each do |bus, list|
      ranges = list.map { |_, register| range(register) }
      ranges.sort_by(&:first).each_cons(2) { |a, b| assert_operator a.last, :<, b.first, "#{bus}: #{a} #{b}" }
      ranges.each { assert(_1.first.even? && _1.last.even?, "#{bus}: #{_1}") } if bus == "unibus"
    end
  end

  def test_every_register_lies_in_one_of_its_devices_cadr_ranges
    registers.each do |device, register|
      outer = device["cadr"].map do |ref|
        assert_equal CADR_SECTIONS.fetch(device["bus"]), ref["section"], device["name"]
        cadr_range(ref)
      end
      inner = range(register)
      assert outer.any? { _1.cover?(inner.first) && _1.cover?(inner.last) }, "#{device["name"]}.#{register["name"]}"
    end
  end

  def test_every_io_name_a_register_gives_places_the_register_where_io_json_does
    registers.each do |device, register|
      register.fetch("io", []).each do |name|
        placed = io_entry(name)
        assert_equal WINDOWS.fetch(device["bus"]), placed["window"], name
        assert_includes device["io_devices"], placed["device"], name
        assert_equal range(register).first, io_address(placed), name
      end
    end
  end

  def test_every_io_json_address_of_a_covered_device_is_a_register
    devices.each do |device|
      IO_TABLE["devices"]["entries"].select { device["io_devices"].include?(_1["device"]) }.each do |placed|
        assert registers_of(device).any? { range(_1).cover?(io_address(placed)) },
               "#{placed["name"]} at #{io_address(placed).to_s(8)} has no register in #{device["name"]}"
      end
    end
  end

  def test_the_record_has_one_block_per_device_with_a_four_letter_tag
    blocks = TABLE["devs"]["blocks"]

    assert_equal 1, TABLE["devs"]["version"]
    assert_equal devices.map { _1["name"] }.sort, blocks.map { _1["device"] }.sort
    assert_equal blocks.map { _1["tag"] }.uniq, blocks.map { _1["tag"] }
    blocks.each { assert_match(/\A[A-Z]{4}\z/, _1["tag"]) }
  end

  # The state image's sections are whole 8-byte units: the version and its
  # reserved word make one, and every block is an even number of u32.
  def test_the_record_is_a_whole_number_of_eight_byte_units_by_construction
    assert_equal 1, TABLE["devs"]["reserved_words"]
    devices.each do |device|
      words = 2 + device["devs_fields"].sum { _1.fetch("count", 1) }
      assert words.even?, "#{device["name"]}: #{words} u32 in its block"
    end
  end

  def test_reserved_fields_are_single_zero_words
    devices.flat_map { _1["devs_fields"] }.select { _1["reserved"] }.each do |field|
      assert_equal "0", field["mask"], field["name"]
      refute field["count"], field["name"]
    end
  end

  # A guest-controlled index into a buffer is checked against the buffer's
  # length when a record is read; every buffer is reached either through such
  # an index or as a register range exactly its length.
  def test_every_buffer_index_names_its_buffer_and_stays_inside_it
    devices.each do |device|
      buffers = device["devs_fields"].select { _1["count"] }.to_h { [_1["name"], _1["count"]] }
      indexed = device["devs_fields"].filter_map do |field|
        next unless (bounds = field["bounds"])

        count = buffers.fetch(bounds["buffer"]) { flunk("#{field["name"]}: no buffer #{bounds["buffer"]}") }
        assert_operator bounds["max"], :<=, count, field["name"]
        assert_operator bounds["max"], :<=, octal(field["mask"]), "#{field["name"]}: the mask admits the bound"
        assert_match(/at most|indexes/i, field["rule"], "#{field["name"]}: the rule states the bound")
        bounds["buffer"]
      end
      windows = registers_of(device).filter_map { |r| r["devs"].first if r["devs"].size == 1 && range(r).size == buffers[r["devs"].first] }
      buffers.each_key { assert_includes indexed + windows, _1, "#{device["name"]}: buffer #{_1} has no checked index" }
      buffers.each_value { assert_operator _1, :>, 0 }
    end
  end

  def test_record_fields_fit_their_width_and_every_one_belongs_to_a_register
    devices.each do |device|
      fields = device["devs_fields"].reject { _1["reserved"] }
      used = registers_of(device).flat_map { _1.fetch("devs") }

      assert_empty used - fields.map { _1["name"] }, device["name"]
      assert_empty fields.map { _1["name"] } - used, device["name"]
      fields.each do |field|
        assert (1..32).cover?(field["width"]), field["name"]
        assert_operator octal(field["mask"]), :<, 1 << field["width"], field["name"]
        refute_empty field["rule"].strip, field["name"]
      end
    end
  end

  def test_named_flag_bits_are_unique_and_inside_the_width
    devices.flat_map { _1["devs_fields"] }.select { _1["bits"] }.each do |field|
      bits = field["bits"].map { _1["bit"] }

      assert_equal bits.uniq, bits, field["name"]
      assert_equal field["bits"].map { _1["name"] }.uniq.size, bits.size, field["name"]
      bits.each { assert_operator _1, :<, field["width"], "#{field["name"]} bit #{_1}" }
    end
  end

  private

  # A deviation is a departure from usim that the reference fork is to adopt:
  # it gives usim's behaviour as its discrepancy and a TODO.md item names the
  # entry.
  def assert_deviation_is_tracked(where, entry)
    refute_empty entry["discrepancy"].to_s.strip, "#{where}: a deviation gives usim's behaviour as its discrepancy"
    name = entry.fetch("name") { where }
    assert TODO_MD.each_line.any? { _1.include?("`#{name}`") }, "#{where}: no TODO.md line names the deviation"
  end

  def devices = TABLE["devices"]

  def registers_of(device) = device["registers"]

  def registers = devices.flat_map { |d| registers_of(d).map { [d, _1] } }

  def octal(string)
    assert_match(/\A[0-7]+\z/, string)
    Integer(string, 8)
  end

  def range(register) = octal(register["address"])..octal(register.fetch("last", register["address"]))

  def cadr_range(ref)
    entry = CADR.fetch(ref["section"]).find { _1["name"] == ref["name"] }
    assert entry, "cadr.json #{ref}"
    first, last = entry["octal"].map { octal(_1) }
    first..last
  end

  def io_entry(name) = IO_TABLE["devices"]["entries"].find { _1["name"] == name } || flunk("io.json has no #{name}")

  # The register address io.json's placement gives: an Xbus I/O window
  # offset from the window's physical base, a Unibus byte address as is.
  def io_address(placed)
    case placed["window"]
    in "xbus_io" then XBUS_IO_FIRST + placed.fetch("offset")
    in "unibus" then placed.fetch("unibus_address")
    end
  end

  # Every register, behaviour, interrupt and bus-reset entry, labelled.
  def entries
    @entries ||= devices.flat_map do |device|
      %w[registers behaviour].flat_map { |list| device[list].map { ["#{device["name"]}.#{_1["name"]}", _1] } }
    end + %w[interrupts bus_reset].flat_map { |list| TABLE[list].map { ["#{list}.#{_1["name"]}", _1] } }
  end
end
