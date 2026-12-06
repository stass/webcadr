# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/microload_table"
require_relative "../../tools/lib/lm/ucode"

# An invented microload record, as LM::Ucode loads one.
class TestGenMicroloadTable < Minitest::Test
  REGISTERS = [["M-INST-BUFFER", "M-MEM", 25], ["M-AP", "M-MEM", 17], ["A-PDL-BUFFER-VIRTUAL-ADDRESS", "A-MEM", 281],
               ["A-PDL-BUFFER-HEAD", "A-MEM", 282]]
              .map { |name, memory, value| LM::Ucode::Register.new(name:, memory:, value:, gives: []) }.freeze

  def microloads(registers: REGISTERS, boundary: 1216) =
    [LM::Ucode::Microload.new(name: "MINI", contents: "mini.imem", digest: "AB" * 32,
                              boundary: LM::Ucode::MicrocodeSymbol.new(name: "OPDTB", memory: "D-MEM", value: boundary),
                              registers:)]

  def generate(...) = LM::Gen::MicroloadTable.call(microloads(...), profile: "100")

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
    wrong = REGISTERS.map { _1.name == "M-AP" ? _1.with(memory: "A-MEM") : _1 }
    assert_raises(LM::Error) { generate(registers: wrong) }
  end

  def test_address_outside_its_memory_is_refused
    assert_raises(LM::Error) { generate(boundary: 2048) }
    assert_raises(LM::Error) { generate(registers: REGISTERS.map { _1.with(value: 1024) }) }
  end

  def test_unknown_register_is_refused
    assert_raises(LM::Error) { generate(registers: REGISTERS + [REGISTERS.first.with(name: "M-X")]) }
  end
end
