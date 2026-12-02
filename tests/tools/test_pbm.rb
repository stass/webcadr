# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/pbm"

class TestPbm < Minitest::Test
  def test_parse_reads_rows_of_pixels
    image = LM::Pbm.parse("P1\n3 2\n101\n010\n")
    assert_equal [3, 2, %w[101 010]], [image.width, image.height, image.rows]
  end

  def test_parse_ignores_line_breaks_inside_the_pixels
    assert_equal %w[10 01], LM::Pbm.parse("P1\n2 2\n1\n0\n0 1").rows
  end

  def test_parse_rejects_bad_headers_and_counts
    ["P4\n1 1\n1", "P1\n", "P1\n1_0 2\n", "P1\n0 1\n", "P1\n5000 1\n", "P1\n2 2\n101", "P1\n1 1\n\xff".b].each do |text|
      assert_raises(LM::Pbm::Error, text.inspect) { LM::Pbm.parse(text) }
    end
  end

  def test_png_has_signature_header_and_inverted_gray_pixels
    png = LM::Pbm.png(LM::Pbm.parse("P1\n2 1\n10\n"))
    assert_equal "\x89PNG\r\n\x1a\n".b, png[0, 8]
    assert_equal [2, 1, 8, 0], png[16, 10].unpack("NNCC")
    idat_length = png[33, 4].unpack1("N")
    assert_equal "\0\x00\xff".b, Zlib.inflate(png[41, idat_length])
  end
end
