# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm census` and `lm disasm --band` on the release disk's LOD2 band,
# checked against profiles/100/evidence/S1.8.md. `make check-release-disk`
# runs it with LM and RELEASE_DISK set.

require "minitest/autorun"
require "open3"

class TestReleaseCensus < Minitest::Test
  # The census totals evidence/S1.8.md records: MACRO-COMPILED-PROGRAM's
  # regions in chain order, each walked to its free pointer, and its FEFs.
  TOTALS = ["region 101: origin 27500000, 57157 words used, structure, 1657 objects",
            "region 87: origin 22400000, 131018 words used, structure, 3845 objects",
            "region 73: origin 15640000, 131068 words used, structure, 4187 objects",
            "region 61: origin 12100000, 131061 words used, structure, 4088 objects",
            "region 50: origin 6740000, 50542 words used, list, 19508 objects",
            "region 38: origin 2240000, 131066 words used, structure, 3930 objects",
            "regions walked: 6", "regions stopped: 0", "list objects: 19508",
            "structure objects: 17707", "structure objects of header type 1: 17707", "fast-FEF objects: 0",
            "FEFs: 17707", "first FEF at: 27500000", "first FEF name: MAKE-COLOR-FONT",
            "FEFs whose length is not their object size: 0", "FEF words: 581370", "ADL entries: 17643",
            "instructions: 597525", "instruction halfwords: 597795", "instructions undefined: 0",
            "instructions invalid: 0"].freeze

  def test_census_totals_are_the_recorded_ones_on_every_run
    first, second = 2.times.map { run_lm("census", disk, "LOD2") }
    assert first.last.success?, first[1]
    assert_equal first.first, second.first
    lines = first.first.lines(chomp: true)
    TOTALS.each { assert_includes lines, _1 }
    refute lines.any? { _1.start_with?("word ") }, "every instruction word is in one catalog row"
    refute lines.any? { _1.start_with?("refused: ", "code walk stopped: ", "region chain stopped: ") }
  end

  def test_disassembles_the_lowest_fef_with_its_name
    out, err, status = run_lm("disasm", "--band", disk, "LOD2", "2240000")
    assert status.success?, err
    lines = out.lines(chomp: true)
    assert_includes lines, "FEF at 2240000: length 17, start PC 22, limit PC 36"
    assert_includes lines, "name: SPECIAL"
  end

  def test_disassembles_the_first_fef_the_census_finds
    out, err, status = run_lm("census", disk, "LOD2")
    assert status.success?, err
    address = out[/^first FEF at: ([0-7]+)$/, 1]
    refute_nil address
    out, err, status = run_lm("disasm", "--band", disk, "LOD2", address)
    assert status.success?, err
    assert_match(/^FEF at #{address}: length [0-7]+, start PC [0-7]+, limit PC [0-7]+$/, out)
  end

  private

  def disk = ENV.fetch("RELEASE_DISK")

  def run_lm(*args) = Open3.capture3(ENV.fetch("LM"), *args)
end
