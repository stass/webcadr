# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/io"
require_relative "strata_findings"

# The checks Strata makes of the io table: each constraint of
# strata/rules/io.dl has an edit of the checked tables that draws it
# (docs/profile-datalog.md section 7). An edit is made in memory to the
# one database the facts files give (the io, cadr and device tables), and
# the test names the complete list of findings the edited database has
# (StrataFindings says what that list cannot show). The shared metadata
# constraints have theirs in test_device_rules.rb and
# test_layout_rules.rb.
class TestIoRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Io.program(PROFILE)
  TABLE = LM::Io.database(PROFILE, program: PROGRAM)
  RULES = File.read(File.join(PROFILE, "strata", "rules", "io.dl")).freeze

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_its_windows_and_devices
    model = LM::Io.load(PROFILE)
    assert_equal [[:xbus_io, 0o77000000, 0o77400000, 24], [:unibus, 0o77400000, 0o100000000, 24]],
                 model.windows.map { [_1.name, _1.first, _1.limit, _1.alias_bit] }
    assert_equal 12, model.devices.size
    assert_equal "sys-100-0.tar.gz", model.archive.fetch(:name)
  end

  # ---- Windows and devices ----

  # Every Unibus device then lies outside its window.
  def test_an_empty_window_is_rejected =
    assert_finds [:window_empty, *[:device_outside] * 9], changed(window(:unibus), limit: window(:unibus).first)

  # Widened by a word each way, the Xbus I/O window overlaps the Unibus
  # one (found once from each side), its devices' offsets move and its
  # size leaves the cadr bus range's.
  def test_overlapping_windows_are_rejected =
    assert_finds [:window_overlap, :window_overlap, *[:offset_wrong] * 3, :xbus_window_size],
                 changed(window(:xbus_io), first: window(:xbus_io).first - 1, limit: window(:xbus_io).limit + 1)

  # Moved to the Unibus window, the TV registers lie outside it, have an
  # offset where a byte address is needed, and no longer place the
  # register that names them on its bus.
  def test_a_device_outside_its_window_is_rejected =
    assert_finds %i[device_outside byte_address_needed offset_wrong register_io_bus],
                 changed(device("TV-REGS-ADDRESS-BASE"), window: :unibus)

  def test_an_xbus_device_without_its_offset_is_rejected =
    assert_finds %i[offset_needed unbased], TABLE.without(placement(:io_device_offset, "TV-REGS-ADDRESS-BASE"))

  def test_a_unibus_device_without_its_byte_address_is_rejected =
    assert_finds %i[byte_address_needed unbased], TABLE.without(placement(:io_device_unibus, "CHAOS-CSR-ADDRESS"))

  # The register that names the device is then no longer at its address.
  def test_a_wrong_offset_is_rejected
    row = placement(:io_device_offset, "TV-REGS-ADDRESS-BASE")
    assert_finds %i[offset_wrong register_io_address], changed(row, offset: row.offset + 1)
  end

  def test_a_wrong_byte_address_is_rejected
    row = placement(:io_device_unibus, "CHAOS-CSR-ADDRESS")
    assert_finds %i[byte_address_wrong register_io_address], changed(row, unibus_address: row.unibus_address + 2)
  end

  def test_a_channel_store_without_value_or_address_is_rejected =
    assert_finds [:store_unvalued], TABLE.without(TABLE.rows(:io_channel_value).first)

  def test_a_settled_display_quantity_without_its_value_is_rejected =
    assert_finds [:display_unvalued], TABLE.without(TABLE.fetch(:io_display_value, entry: :io_display_bits_per_pixel))

  # ---- Placement: the cadr and device tables ----

  def test_an_xbus_window_of_another_size_than_the_bus_range_is_rejected =
    assert_finds [:xbus_window_size], changed(window(:xbus_io), limit: window(:xbus_io).limit - 1)

  # Without the cadr table's Xbus I/O range no Xbus I/O device has a bus
  # address; cadr.dl's own xbus_window constraint finds the range gone.
  def test_xbus_devices_without_the_bus_range_are_rejected =
    assert_finds %i[xbus_window unbased unbased unbased],
                 changed(TABLE.fetch(:cadr_entry, id: :cadr_bus_address_space_xbus_io), name: "xbus_i_o")

  def test_a_register_naming_no_assign_is_rejected =
    assert_finds [:register_io_unplaced], changed(TABLE.rows(:register_io).first, io: "NOWHERE")

  # The Chaosnet CSR register named by the TV's ASSIGN is on the wrong
  # bus, of a device whose io devices lack the TV, at another address.
  def test_a_register_naming_another_bus_assign_is_rejected =
    assert_finds %i[register_io_bus register_io_device register_io_address],
                 changed(register_io("CHAOS-CSR-ADDRESS"), io: "TV-REGS-ADDRESS-BASE")

  # The beeper's address then lies in no Chaosnet register.
  def test_a_register_of_a_device_without_that_io_device_is_rejected =
    assert_finds %i[register_io_device io_address_unregistered],
                 changed(TABLE.fetch(:device_io, device: :chaosnet, io_device: "chaosnet"), io_device: "beeper")

  def test_a_register_at_another_address_than_its_assign_is_rejected
    row = device("CHAOS-CSR-ADDRESS")
    byte = placement(:io_device_unibus, "CHAOS-CSR-ADDRESS")
    assert_finds [:register_io_address],
                 changed(row, address: row.address + 1).then { _1.replace(byte, byte.with(unibus_address: byte.unibus_address + 2)) }
  end

  def test_an_assign_address_no_register_covers_is_rejected
    address = 0o77370000
    assert_finds [:io_address_unregistered],
                 TABLE.with(fresh(:io_device, id: :io_device_x, name: "X", device: "tv", address:, window: :xbus_io),
                            fresh(:io_device_offset, device: :io_device_x, offset: address - window(:xbus_io).first),
                            fresh(:cite_line, fact: :io_device_x, file: "sys/ucadr/uc-cadr.lisp", line: 1))
  end

  # Every constraint is named in the expected findings of some case: a
  # :label symbol, or a word of an %i[...] list, in the first line of an
  # assert_finds.
  def test_every_constraint_has_a_case
    lines = File.read(__FILE__).scan(/assert_finds (.*)$/).flatten
    named = lines.flat_map { [*_1.scan(/(?<![\w:]):(\w+)/).flatten, *_1.scan(/%i\[([^\]]*)\]/).flatten.flat_map(&:split)] }
    labels = RULES.scan(/^\s*forbid (\w+)/).flatten
    refute_empty labels
    assert_equal [], labels - named, "a constraint without a case"
  end

  private

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = PROGRAM[relation].row.new(**values)

  def changed(row, **columns) = TABLE.replace(row, row.with(**columns))

  def window(name) = TABLE.fetch(:io_window, window: name)
  def device(name) = TABLE.fetch(:io_device, name:)
  def placement(relation, name) = TABLE.fetch(relation, device: device(name).id)
  def register_io(name) = TABLE.rows(:register_io).find { _1.io == name }
end
