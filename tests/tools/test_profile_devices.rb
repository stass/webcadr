# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "compatibility_table"
require_relative "../../tools/lib/lm/cadr"
require_relative "../../tools/lib/lm/devices"

# The checks of the device table against files Datalog does not read
# (docs/profile-datalog.md section 2): the release archive against
# io.json's, usim's commit against reference/usim.pin, deviations
# against TODO.md, oracle-only entries against docs/compatibility.md, and
# register addresses against io.json's derived placement and the
# processor table's address ranges (LM::Cadr). They read the model
# LM::Devices loads, after strata/rules/metadata.dl and
# strata/rules/devices.dl have checked the facts;
# tests/tools/test_device_rules.rb breaks each of those rules.
class TestProfileDevices < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  MODEL = LM::Devices.load(PROFILE)
  CADR = LM::Cadr.profile
  IO_TABLE = JSON.parse(File.read(File.join(PROFILE, "io.json"))).freeze
  TODO_MD = File.read(File.expand_path("../../TODO.md", __dir__)).freeze
  XBUS_IO_FIRST = 0o17000000
  WINDOWS = { xbus: "xbus_io", unibus: "unibus" }.freeze
  CADR_SECTIONS = { xbus: "xbus_io_devices", unibus: "unibus_addresses" }.freeze

  def test_the_release_archive_is_the_other_tables
    assert_equal IO_TABLE["archive"], MODEL.archive.transform_keys(&:to_s)
  end

  def test_usim_citations_name_the_pinned_commit
    pin = File.read(File.expand_path("../../reference/usim.pin", __dir__))[/^commit=(\h+)$/, 1]
    assert_equal [{ doc: :usim, commit: pin }], MODEL.metadata.fetch("commit")
  end

  # A deviation is a departure from usim that the reference fork is to
  # adopt; a TODO.md item names its entry.
  def test_every_deviation_is_tracked_in_todo
    deviations = MODEL.metadata.fetch("default_basis").select { _1[:basis] == :deviation }
    deviations.each do |row|
      name = MODEL.entry(row[:fact]).name
      assert TODO_MD.each_line.any? { _1.include?("`#{name}`") }, "#{row[:fact]}: no TODO.md line names the deviation"
    end
  end

  # docs/compatibility.md lists each oracle-only entry, and nothing else,
  # in its devices.dl table with the sheet that would confirm it.
  def test_every_oracle_only_entry_is_listed_in_compatibility
    oracle_only = MODEL.metadata.fetch("status").select { _1[:status] == :oracle_only }
                       .map { MODEL.entry(_1[:fact]) }.map { "#{_1.section} #{_1.name}" }
    rows = CompatibilityTable.rows("`profiles/100/strata/devices.dl`")
    refute_empty oracle_only
    assert_equal oracle_only.sort, rows.keys.sort
    rows.each { |key, cells| assert(cells.size == 2 && !cells.last.empty?, "#{key}: no sheet") }
  end

  def test_every_register_lies_in_one_of_its_devices_cadr_ranges
    registers.each do |device, register|
      outer = device.cadr.map do |ref|
        assert_equal CADR_SECTIONS.fetch(device.bus), ref.section, device.name
        cadr_range(ref)
      end
      assert outer.any? { _1.cover?(register.first) && _1.cover?(register.last) }, register.id
    end
  end

  def test_every_io_name_a_register_gives_places_the_register_where_io_json_does
    registers.each do |device, register|
      register.io.each do |name|
        placed = io_entry(name)
        assert_equal WINDOWS.fetch(device.bus), placed["window"], name
        assert_includes device.io_devices, placed["device"], name
        assert_equal register.first, io_address(placed), name
      end
    end
  end

  def test_every_io_json_address_of_a_covered_device_is_a_register
    MODEL.devices.each do |device|
      IO_TABLE["devices"]["entries"].select { device.io_devices.include?(_1["device"]) }.each do |placed|
        assert device.registers.any? { _1.range.cover?(io_address(placed)) },
               "#{placed["name"]} at #{io_address(placed).to_s(8)} has no register in #{device.name}"
      end
    end
  end

  private

  def registers = MODEL.devices.flat_map { |d| d.registers.map { [d, _1] } }

  def cadr_range(ref)
    range = CADR.address_ranges.fetch(ref.section).find { _1.name == ref.name }
    assert range, "cadr.dl #{ref}"
    range.first..range.last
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
end
