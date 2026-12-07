# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/t1_words"

class TestT1Words < Minitest::Test
  Words = LM::T1Words
  MODULE = "\0asm\x01\0\0\0 any module bytes".b.freeze
  REPORT = "00000 0000000000000000 -\n00011 1234567012345670 dispatch write_m\n37777 0000000000000001 -\n"

  def test_set_is_magic_module_digest_and_one_bit_a_word
    bytes = Words.bytes(wasm: MODULE, report: REPORT)
    assert_equal Words::BYTES, bytes.bytesize
    assert_equal Words::MAGIC + Digest::SHA256.digest(MODULE), bytes.byteslice(0, 40)
    bitmap = bytes.byteslice(40, 2048).bytes
    assert_equal [0x01, 0x02], bitmap[0, 2]
    assert_equal 0x80, bitmap[2047]
    assert_equal 3, bitmap.sum { _1.to_s(2).count("1") }
  end

  def test_same_inputs_give_the_same_bytes
    assert_equal Words.bytes(wasm: MODULE, report: REPORT), Words.bytes(wasm: MODULE.dup, report: REPORT.dup)
  end

  def test_addresses_are_the_reports_in_order
    assert_equal [0, 9, 0o37777], Words.addresses(REPORT)
  end

  def test_malformed_or_empty_report_raises
    ["", "0001 0000000000000000 -\n", "40000 0000000000000000 -\n", "00001 000000000000000 -\n", "00001 0000000000000000\n",
     "00002 0000000000000000 -\n00001 0000000000000000 -\n", "00001 0000000000000000 -\n00001 0000000000000000 -\n"]
      .each { |text| assert_raises(Words::Error, text) { Words.addresses(text) } }
  end
end
