# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"

load File.expand_path("../../tools/gen-disk-layout", __dir__)

# The generator writes every C string literal through one check, whatever
# strata/rules/disk.dl lets through.
class TestGenDiskLayout < Minitest::Test
  def test_a_printable_name_is_written_quoted = assert_equal '"Trident T-80"', GenDiskLayout.literal("Trident T-80")

  def test_a_name_with_a_quote_is_refused = assert_raises(LM::Error) { GenDiskLayout.literal('Trident "T-80"') }

  def test_a_name_with_a_backslash_is_refused = assert_raises(LM::Error) { GenDiskLayout.literal("Trident\\T-80") }

  def test_a_name_with_a_trigraph_is_refused = assert_raises(LM::Error) { GenDiskLayout.literal("Trident ??/T-80") }

  def test_a_name_outside_ascii_is_refused = assert_raises(LM::Error) { GenDiskLayout.literal("Trident T-80\u00e9") }

  def test_a_name_past_sixty_four_bytes_is_refused = assert_raises(LM::Error) { GenDiskLayout.literal("T" * 65) }
end
