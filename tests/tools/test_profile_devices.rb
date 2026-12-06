# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "compatibility_table"
require_relative "../../tools/lib/lm/cadr"
require_relative "../../tools/lib/lm/devices"

# The checks of the device table against files Datalog does not read
# (docs/profile-datalog.md section 2): usim's commit against
# reference/usim.pin, deviations against TODO.md, oracle-only entries
# against docs/compatibility.md, and register addresses against the
# processor table's address ranges (LM::Cadr). The register addresses
# against the io table's placement are strata/rules/io.dl's constraints,
# which test_io_rules.rb breaks. They read the model
# LM::Devices loads, after strata/rules/metadata.dl and
# strata/rules/devices.dl have checked the facts;
# tests/tools/test_device_rules.rb breaks each of those rules.
class TestProfileDevices < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  MODEL = LM::Devices.load(PROFILE)
  CADR = LM::Cadr.profile
  TODO_MD = File.read(File.expand_path("../../TODO.md", __dir__)).freeze
  CADR_SECTIONS = { xbus: "xbus_io_devices", unibus: "unibus_addresses" }.freeze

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

  private

  def registers = MODEL.devices.flat_map { |d| d.registers.map { [d, _1] } }

  def cadr_range(ref)
    range = CADR.address_ranges.fetch(ref.section).find { _1.name == ref.name }
    assert range, "cadr.dl #{ref}"
    range.first..range.last
  end
end
