# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm census` and `lm disasm --band` on a small synthetic image: a
# page-image band whose one dynamic region holds two FEFs, header words
# that are not FEFs, and a FEF whose last word is on a page the band does
# not carry. `make check-unit` runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_census.rb

require "minitest/autorun"
require "open3"
require "tmpdir"

class TestLmCensus < Minitest::Test
  BLOCK = 1024
  WORDS = 256
  BAND_START = 8
  BAND_SIZE = 24
  PAGES = 16           # the band carries pages 0-15, the table window's end
  FIXED = 10           # %REGION-SPACE-FIXED
  NEW = 2              # %REGION-SPACE-NEW
  CODE_PAGE = 14       # region 8: pages 14-15
  CODE = CODE_PAGE * WORDS
  RUNAWAY = CODE + 506 # a FEF whose last word is on page 16
  # Word layout (profiles/100/word.json, fef.json).
  DTP_SYMBOL = 3
  DTP_FIX = 5
  DTP_HEADER = 7
  FEF = 1
  ARRAY_LEADER = 2
  FAST_FEF = 9
  Result = Data.define(:out, :err, :status)

  def test_counts_fefs_refusals_and_rows
    result = census
    assert result.status.success?, result.err
    lines = result.out.lines(chomp: true)
    ["regions scanned: 8", "FEF candidates: 4", "FEFs: 2", "first FEF at: #{CODE.to_s(8)}",
     "FEF words: 24", "ADL entries: 2", "header words of type 1: 3", "header words of type 2: 1",
     "header words of type 9: 1", "refused: a fast-FEF header type, which System 100 does not use: 1",
     "refused: a word of the FEF could not be read: 1", "instructions: 6", "instructions legal: 6",
     "row QIMOVE MOVE: 4", "row MISC 201: 2", "misc 201: 2"].each { assert_includes lines, _1 }
    refute lines.any? { _1.start_with?("word ") }, "every word is in one row"
  end

  def test_the_report_is_the_same_on_every_run
    with_image { |image| assert_equal run_lm("census", image, "LOD1").out, run_lm("census", image, "LOD1").out }
  end

  def test_disassembles_a_fef_from_the_band_with_its_adl
    result = with_image { run_lm("disasm", "--band", _1, "LOD1", CODE.to_s(8)) }
    assert result.status.success?, result.err
    lines = result.out.lines(chomp: true)
    # Numbers in octal: length 12, PCs 20 to 23, ADL end word 8.
    assert_includes lines, "FEF at #{CODE.to_s(8)}: length 14, start PC 24, limit PC 27"
    assert_includes lines, "ADL: origin 6 length 1 end 10 ; unverified"
    assert lines.any? { _1.start_with?("ADL 0 at 6: ") && _1.end_with?("; name: dtp 3 pointer 1234") }, lines.join("\n")
    assert_equal 3, lines.count { _1.match?(/\A2[4-6]  /) }
  end

  def test_a_word_on_a_page_the_band_does_not_carry_is_unreadable
    result = with_image { run_lm("disasm", "--band", _1, "LOD1", RUNAWAY.to_s(8)) }
    refute result.status.success?
    assert_includes result.err, "a word of the FEF could not be read"
  end

  private

  def q(data_type, pointer) = (data_type << 25) | pointer

  def halves(even, odd) = (odd << 16) | even

  # MOVE D-PDL FEF|2 and MISC 201 to D-PDL (isa.json, misc_encoding).
  MOVE = (1 << 14) | (2 << 9) | 2
  MISC = (1 << 14) | (13 << 9) | 201

  # A twelve-word FEF: an ADL of one named entry at word 6, two literal
  # words, code at word 10, PC 20 to the limit PC 23 (the last odd half is
  # zero).
  def fef
    [q(DTP_HEADER, (FEF << 19) | 20), q(DTP_FIX, 12), q(DTP_SYMBOL, 0o1234), q(DTP_FIX, 0), q(DTP_FIX, 0),
     q(DTP_FIX, (6 << 7) | (1 << 15)), q(DTP_FIX, 1 << 16), q(DTP_SYMBOL, 0o1234),
     0, 0, halves(MOVE, MISC), halves(MOVE, 0)]
  end

  # As test_lm_band.rb's image, with region 8 (pages 14-15, all used) a
  # NEW region holding: a FEF, an array-leader header, a fast-FEF header,
  # a second FEF, and at RUNAWAY a FEF header whose length runs onto page
  # 16. Every other band word is distinct and has data type 0.
  def image
    blocks = Array.new(BAND_START + BAND_SIZE) { |b| Array.new(WORDS) { |w| (b << 16) | w } }
    label = Array.new(3 * WORDS, 0)
    label[0, 6] = ["LABL".unpack1("V"), 1, 815, 5, 17, 85]
    label[128, 5] = [1, 7, "LOD1".unpack1("V"), BAND_START, BAND_SIZE]
    [0, 2, 4].each_with_index { |block, i| blocks[block] = label[i * WORDS, WORDS] }

    band = blocks[BAND_START, BAND_SIZE]
    band[1][0, 32] = Array.new(32, 0)
    band[1][0] = 7 * WORDS
    band[1][1] = PAGES * WORDS
    tables = (7..10).map { band[_1] }
    tables.each { _1.fill(0) }
    [0, 1, 2, 4, 5, 6, 7].each do |r|
      tables[0][r] = (r < 3 ? r : r + 3) * WORDS
      tables[1][r] = WORDS
      tables[2][r] = FIXED << 9
      tables[3][r] = WORDS
    end
    tables[0][8] = CODE
    tables[1][8] = 2 * WORDS
    tables[2][8] = NEW << 9
    tables[3][8] = 2 * WORDS

    region = band[CODE_PAGE] + band[CODE_PAGE + 1]
    region[0, 12] = fef
    region[12] = q(DTP_HEADER, ARRAY_LEADER << 19)
    region[13] = q(DTP_HEADER, FAST_FEF << 19)
    region[14, 12] = fef
    region[RUNAWAY - CODE, 6] = fef.first(6)
    band[CODE_PAGE] = region.first(WORDS)
    band[CODE_PAGE + 1] = region.drop(WORDS)
    (blocks[0, BAND_START] + band).flatten.pack("V*")
  end

  def with_image
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.img")
      File.binwrite(path, image)
      yield path
    end
  end

  def census = with_image { run_lm("census", _1, "LOD1") }

  def run_lm(*args)
    out, err, status = Open3.capture3(ENV.fetch("LM"), *args)
    Result.new(out:, err:, status:)
  end
end
