# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/microload_table"

# An invented microload entry in the shape of profiles/100/ucode.json.
class TestGenMicroloadTable < Minitest::Test
  REGISTERS = [
    {name: "M-INST-BUFFER", memory: "M-MEM", value: 25},
    {name: "M-AP", memory: "M-MEM", value: 17},
    {name: "A-PDL-BUFFER-VIRTUAL-ADDRESS", memory: "A-MEM", value: 281},
    {name: "A-PDL-BUFFER-HEAD", memory: "A-MEM", value: 282}
  ].freeze

  def ucode(registers: REGISTERS, boundary: 1216) = {
    microloads: {entries: [{name: "MINI", control_store_sha256: "AB" * 32,
                            boundary: {name: "OPDTB", memory: "D-MEM", value: boundary},
                            registers:}]}
  }

  def generate(...) = LM::Gen::MicroloadTable.call(ucode(...), profile: "100")

  def test_entry_carries_the_digest_boundary_and_register_addresses_in_octal
    out = generate
    assert_includes out, "/* MINI */"
    assert_includes out, "0xab, 0xab"
    assert_includes out, ".boundary = 02300,"
    assert_includes out, ".m_inst_buffer = 031,"
    assert_includes out, ".m_ap = 021,"
    assert_includes out, ".a_pdl_virtual_address = 0431,"
    assert_includes out, ".a_pdl_head = 0432,"
    assert out.ascii_only?
  end

  def test_missing_register_is_refused
    assert_raises(LM::Error) { generate(registers: REGISTERS.take(3)) }
  end

  def test_register_in_the_wrong_memory_is_refused
    wrong = REGISTERS.map { _1[:name] == "M-AP" ? _1.merge(memory: "A-MEM") : _1 }
    assert_raises(LM::Error) { generate(registers: wrong) }
  end

  def test_address_outside_its_memory_is_refused
    assert_raises(LM::Error) { generate(boundary: 2048) }
    assert_raises(LM::Error) { generate(registers: REGISTERS.map { _1.merge(value: 1024) }) }
  end

  def test_unknown_register_is_refused
    assert_raises(LM::Error) { generate(registers: REGISTERS + [{name: "M-X", memory: "M-MEM", value: 1}]) }
  end
end
