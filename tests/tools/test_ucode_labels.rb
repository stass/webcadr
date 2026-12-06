# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/ucode_labels"

class TestUcodeLabels < Minitest::Test
  def test_labels_keep_the_first_name_per_address_in_address_order
    assert_equal [[0, "ZERO"], [0o20, "ALIAS"]], LM::UcodeLabels.labels("-4 (X) -2 ZERO I-MEM 0 ALIAS I-MEM 20 \nFIRST I-MEM 20 -1")
  end

  def test_text_lists_octal_addresses_after_the_header
    rows = LM::UcodeLabels.text("-2 B I-MEM 7 A-X A-MEM 1 -1").lines.reject { _1.start_with?("#") }
    assert_equal ["00007 B\n"], rows
  end

  def test_address_outside_the_control_store_raises
    assert_raises(LM::Error) { LM::UcodeLabels.labels("-2 BAD I-MEM 40000 -1") }
  end

  def test_non_octal_value_raises
    assert_raises(LM::Error) { LM::UcodeLabels.labels("-2 BAD I-MEM 1x -1") }
  end
end
