# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/state_layout"

# The layout file of state image version 3 and its generator: every byte
# of a layout in exactly one field, the contract's tables in agreement,
# and the C tables the readers take.
class TestStateLayout < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  CONTRACT = File.read(File.expand_path("../../docs/state-contract.md", __dir__)).freeze
  STATE = JSON.parse(File.read(File.join(PROFILE, "state-image.json"))).freeze
  DEVICES = JSON.parse(File.read(File.join(PROFILE, "devices.json"))).freeze

  def build(state) = LM::StateLayout.build(state:, devices: DEVICES)

  # The layout file with the CPU field name changed by the block.
  def with_cpu_field(name)
    state = JSON.parse(JSON.generate(STATE))
    field = state["layouts"]["cpu"]["fields"].find { _1["name"] == name }
    yield state["layouts"]["cpu"]["fields"], field
    state
  end

  def test_the_layout_file_agrees_with_the_contract_tables
    model = build(STATE)
    LM::StateLayout.check_contract(model, CONTRACT)
    assert_equal 384, model.layout("cpu").bytes
    assert_equal 180_368, model.devs.bytes
  end

  def test_a_cpu_byte_in_no_field_is_rejected
    state = with_cpu_field("reserved") { |fields, field| fields.delete(field) }
    error = assert_raises(LM::StateLayout::LayoutError) { build(state) }
    assert_match(/layout cpu: byte 111 is in no field/, error.message)
  end

  def test_two_overlapping_cpu_fields_are_rejected
    state = with_cpu_field("md_due") { |_, field| field["type"] = "u16" }
    error = assert_raises(LM::StateLayout::LayoutError) { build(state) }
    assert_match(/layout cpu: byte 110 is in md_due and mode/, error.message)
  end

  def test_a_contract_offset_the_file_does_not_hold_is_rejected
    moved = CONTRACT.sub("| 102 | u16 dispatch constant |", "| 104 | u16 dispatch constant |")
    error = assert_raises(LM::StateLayout::LayoutError) { LM::StateLayout.check_contract(build(STATE), moved) }
    assert_match(/layout cpu/, error.message)
  end

  def test_a_contract_width_the_file_does_not_hold_is_rejected
    wider = CONTRACT.sub("| 8 | u32 version, 3 |", "| 8 | u64 version, 3 |")
    assert_raises(LM::StateLayout::LayoutError) { LM::StateLayout.check_contract(build(STATE), wider) }
  end

  def test_an_odd_device_block_is_rejected
    devices = JSON.parse(JSON.generate(DEVICES))
    devices["devices"].find { _1["name"] == "disk_controller" }["devs_fields"].pop
    assert_raises(LM::StateLayout::LayoutError) { LM::StateLayout.build(state: STATE, devices:) }
  end

  def test_the_generated_header_holds_offsets_tables_and_device_words
    header = LM::Gen::StateLayout.call(model: build(STATE))
    assert_includes header, "#define LM_STATE_CPU_UPC_AT 96u\n"
    assert_includes header, "#define LM_STATE_CPU_OPC_COUNT 8u\n"
    assert_includes header, "#define LM_STATE_CPU_INTCTL_MASK UINT64_C(0x3c000000)\n"
    assert_includes header, "#define LM_STATE_DEVS_CHAO_RECEIVE_POINTER 3u\n"
    assert_includes header, "\t{ \"reserved\", 111u, 1u, 1u, LM_STATE_RESERVED, UINT64_C(0x0) },\n"
    assert header.ascii_only?
  end
end
