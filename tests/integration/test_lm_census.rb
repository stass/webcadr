# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm census` and `lm disasm --band` on a small synthetic image: a
# page-image band whose region lists chain area MACRO-COMPILED-PROGRAM's
# two regions, a structure region of two FEFs, a symbol and its print
# name, ending in a fast-FEF header, and a list region of three lists; and
# a FEF whose last word is on a page the band does not carry. `make
# check-unit` runs it with LM set.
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
  STRUCTURE = 1 << 16  # %REGION-REPRESENTATION-TYPE-STRUCTURE in REGION-BITS
  AREA = 38            # MACRO-COMPILED-PROGRAM (layout.dl areas)
  END_BIT = 1 << 24    # the region lists' end bit (strata/objects.dl objects_region_lists_end_bit)
  THREAD_PAGE = 11     # region 12, REGION-LIST-THREAD
  AREA_PAGE = 12       # region 14, AREA-REGION-LIST
  LIST_PAGE = 13       # region 9: three lists
  CODE_PAGE = 14       # region 8: pages 14-15
  CODE = CODE_PAGE * WORDS
  SYMBOL = CODE + 12   # a symbol, then its print name at SYMBOL + 5
  SECOND = CODE + 19   # the second FEF, named by a list
  FAST = CODE + 31     # a fast-FEF header, where the walk stops
  RUNAWAY = CODE + 506 # a FEF whose last word is on page 16
  # Word layout (profiles/100/strata/word.dl, fef.dl).
  DTP_SYMBOL = 3
  DTP_SYMBOL_HEADER = 4
  DTP_FIX = 5
  DTP_HEADER = 7
  DTP_HEADER_FORWARD = 11
  DTP_BODY_FORWARD = 12
  DTP_LIST = 14
  DTP_ARRAY_HEADER = 18
  CDR_NORMAL = 0
  CDR_ERROR = 1
  CDR_NIL = 2
  CDR_NEXT = 3
  FEF = 1
  FAST_FEF = 9
  ART_STRING = 9
  Result = Data.define(:out, :err, :status)

  def test_walks_the_area_and_counts_fefs_and_rows
    result = census
    assert result.status.success?, result.err
    lines = result.out.lines(chomp: true)
    ["area MACRO-COMPILED-PROGRAM: 38",
     "region 8: origin #{CODE.to_s(8)}, 40 words used, structure, 4 objects",
     "region 8: stopped at #{FAST.to_s(8)}: an illegal header type",
     "region 9: origin #{(LIST_PAGE * WORDS).to_s(8)}, 7 words used, list, 3 objects",
     "regions walked: 2", "regions stopped: 1", "words walked: 38", "list objects: 3",
     "structure objects: 4", "structure objects without a DTP-HEADER: 2",
     "structure objects of header type 1: 2", "fast-FEF objects: 1", "FEFs: 2",
     "first FEF at: #{CODE.to_s(8)}", "first FEF name: F\\134O\\001",
     "FEFs whose length is not their object size: 0", "FEF words: 24", "ADL entries: 2",
     "instructions: 6", "instructions legal: 6", "row QIMOVE MOVE: 4", "row MISC 201: 2",
     "misc 201: 2"].each { assert_includes lines, _1 }
    assert_operator lines.index { _1.start_with?("region 8:") }, :<, lines.index { _1.start_with?("region 9:") },
                    "regions in chain order"
    refute lines.any? { _1.start_with?("word ") }, "every word is in one row"
  end

  def test_the_report_is_the_same_on_every_run
    with_image { |image| assert_equal run_lm("census", image, "LOD1").out, run_lm("census", image, "LOD1").out }
  end

  def test_a_broken_chain_is_reported
    result = with_image(thread_end: END_BIT | 5) { run_lm("census", _1, "LOD1") }
    assert result.status.success?, result.err
    assert_includes result.out.lines(chomp: true),
                    "region chain stopped: an area's region chain ends with another area's number"
  end

  def test_disassembles_a_fef_from_the_band_with_its_name_and_adl
    result = with_image { run_lm("disasm", "--band", _1, "LOD1", CODE.to_s(8)) }
    assert result.status.success?, result.err
    lines = result.out.lines(chomp: true)
    # Numbers in octal: length 12, PCs 20 to 23, ADL end word 8.
    assert_includes lines, "FEF at #{CODE.to_s(8)}: length 14, start PC 24, limit PC 27"
    assert_includes lines, "name: F\\134O\\001"
    assert_includes lines, "ADL: origin 6 length 1 end 10 ; unverified"
    assert lines.any? { _1.start_with?("ADL 0 at 6: ") && _1.end_with?("; name: dtp 3 pointer 1234") }, lines.join("\n")
    assert_equal 3, lines.count { _1.match?(/\A2[4-6]  /) }
  end

  def test_a_name_that_is_no_symbol_prints_as_its_data_type_and_address
    result = with_image { run_lm("disasm", "--band", _1, "LOD1", SECOND.to_s(8)) }
    assert result.status.success?, result.err
    assert_includes result.out.lines(chomp: true), "name: dtp 16 pointer 4321"
  end

  def test_a_word_on_a_page_the_band_does_not_carry_is_unreadable
    result = with_image { run_lm("disasm", "--band", _1, "LOD1", RUNAWAY.to_s(8)) }
    refute result.status.success?
    assert_includes result.err, "a word of the FEF could not be read"
  end

  private

  def q(data_type, pointer, cdr: CDR_NORMAL) = (cdr << 30) | (data_type << 25) | pointer

  def halves(even, odd) = (odd << 16) | even

  # MOVE D-PDL FEF|2 and MISC 201 to D-PDL (strata/isa.dl, isa_misc_encoding).
  MOVE = (1 << 14) | (2 << 9) | 2
  MISC = (1 << 14) | (13 << 9) | 201

  # A twelve-word FEF named `name`: an ADL of one named entry at word 6,
  # two literal words, code at word 10, PC 20 to the limit PC 23 (the last
  # odd half is zero).
  def fef(name)
    [q(DTP_HEADER, (FEF << 19) | 20), q(DTP_FIX, 12), name, q(DTP_FIX, 0), q(DTP_FIX, 0),
     q(DTP_FIX, (6 << 7) | (1 << 15)), q(DTP_FIX, 1 << 16), q(DTP_SYMBOL, 0o1234),
     0, 0, halves(MOVE, MISC), halves(MOVE, 0)]
  end

  # A symbol whose print name, an ART-STRING of 4 characters packed from
  # the low byte, is F, a backslash, O and the byte 1.
  def symbol_and_name
    [q(DTP_SYMBOL_HEADER, SYMBOL + 5), *Array.new(4) { q(DTP_FIX, 0) },
     q(DTP_ARRAY_HEADER, (ART_STRING << 19) | (1 << 12) | 4), "F\\O\x01".unpack1("V")]
  end

  # Three lists: CDR-NEXT, CDR-NEXT, CDR-NIL; CDR-NORMAL, CDR-ERROR; and a
  # forwarded cell.
  def lists
    [q(DTP_FIX, 1, cdr: CDR_NEXT), q(DTP_FIX, 2, cdr: CDR_NEXT), q(DTP_FIX, 3, cdr: CDR_NIL),
     q(DTP_FIX, 4), q(DTP_LIST, CODE, cdr: CDR_ERROR),
     q(DTP_HEADER_FORWARD, CODE), q(DTP_BODY_FORWARD, LIST_PAGE * WORDS + 5)]
  end

  def region(tables, r, origin:, length:, used:, bits:)
    tables[0][r] = origin
    tables[1][r] = length
    tables[2][r] = bits
    tables[3][r] = used
  end

  # As test_lm_band.rb's image, with the region lists (regions 12 and 14)
  # chaining area 38 to region 8 (pages 14-15, a NEW structure region) and
  # region 9 (page 13, a NEW list region), whose last thread entry is
  # `thread_end`. Every other band word is distinct and has data type 0.
  def image(thread_end: END_BIT | AREA)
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
      region(tables, r, origin: (r < 3 ? r : r + 3) * WORDS, length: WORDS, used: WORDS, bits: FIXED << 9)
    end
    region(tables, 12, origin: THREAD_PAGE * WORDS, length: WORDS, used: WORDS, bits: FIXED << 9)
    region(tables, 14, origin: AREA_PAGE * WORDS, length: WORDS, used: WORDS, bits: FIXED << 9)
    region(tables, 8, origin: CODE, length: 2 * WORDS, used: 40, bits: (NEW << 9) | STRUCTURE)
    region(tables, 9, origin: LIST_PAGE * WORDS, length: WORDS, used: lists.size, bits: NEW << 9)

    band[AREA_PAGE] = Array.new(WORDS) { END_BIT | _1 }
    band[AREA_PAGE][AREA] = 8
    band[THREAD_PAGE] = Array.new(WORDS, 0)
    band[THREAD_PAGE][8] = 9
    band[THREAD_PAGE][9] = thread_end
    band[LIST_PAGE][0, lists.size] = lists

    code = band[CODE_PAGE] + band[CODE_PAGE + 1]
    code[0, 12] = fef(q(DTP_SYMBOL, SYMBOL))
    code[SYMBOL - CODE, 7] = symbol_and_name
    code[SECOND - CODE, 12] = fef(q(DTP_LIST, 0o4321))
    code[FAST - CODE] = q(DTP_HEADER, FAST_FEF << 19)
    code[RUNAWAY - CODE, 6] = fef(0).first(6)
    band[CODE_PAGE] = code.first(WORDS)
    band[CODE_PAGE + 1] = code.drop(WORDS)
    (blocks[0, BAND_START] + band).flatten.pack("V*")
  end

  def with_image(**options)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.img")
      File.binwrite(path, image(**options))
      yield path
    end
  end

  def census = with_image { run_lm("census", _1, "LOD1") }

  def run_lm(*args)
    out, err, status = Open3.capture3(ENV.fetch("LM"), *args)
    Result.new(out:, err:, status:)
  end
end
