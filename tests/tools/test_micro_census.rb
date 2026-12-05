# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/cadr"
require_relative "../../tools/lib/lm/micro_census"

# The microload census (tools/lib/lm/micro_census.rb): decoding with
# profiles/100/strata/cadr.dl, the unverified-form checks and the report.
class TestMicroCensus < Minitest::Test
  CADR = LM::Cadr.profile
  Census = LM::MicroCensus

  def decoder = Census::Decoder.new(CADR)
  def tables = Census::Tables.new(CADR)

  # A word with the named fields set; the positions come from the
  # table, so the test builds words the way the decoder reads them.
  def word(klass, **values)
    fields = CADR.fields.to_h { [_1.name, _1.low] }
    opcode = CADR.code_tables.fetch("classes").find { _1.name == klass }.code
    values.reduce(opcode << fields.fetch("opcode")) { |w, (name, value)| w | (value << fields.fetch(name.to_s)) }
  end

  def with_census(rows) = CADR.with(metadata: CADR.metadata.merge("census" => rows))

  def hits(form, w) = Census.checks(tables).select { _1.form == form }.map { _1.test.call(decoder.call(w)) }

  def test_decoder_reads_the_class_and_only_that_class_fields
    w = decoder.call(word("JUMP", jump_new_pc: 0x2a, jump_test_kind: 1, jump_test: 3, popj: 1))

    assert_equal "JUMP", w["class"]
    assert_equal [0x2a, 1, 3, 1], w.values_at("jump_new_pc", "jump_test_kind", "jump_test", "popj")
    refute w.key?("alu_function")
    refute w.key?("dispatch_length")
  end

  def test_decoder_rejects_values_wider_than_48_bits
    assert_raises(Census::CensusError) { decoder.call(1 << 48) }
    assert_raises(Census::CensusError) { decoder.call(-1) }
  end

  def test_checks_find_destination_bit_24_in_alu_and_byte_only
    assert_equal [true], hits("ALU or BYTE with destination bit 24 set", word("BYTE", dest_unused_24: 1))
    assert_equal [false], hits("ALU or BYTE with destination bit 24 set", word("DISPATCH", dispatch_advance_stream: 1))
  end

  def test_checks_find_reserved_sources_and_pdl_push_with_pop
    assert_equal [true], hits("functional M source 13", word("ALU", m_functional: 1, m_address: 13))
    assert_equal [false], hits("functional M source 13", word("ALU", m_address: 13))
    push_pop = word("ALU", m_functional: 1, m_address: 20, dest_functional: 9)
    assert_equal [true], hits("PDL pointer pop source with PDL push destination", push_pop)
  end

  def test_checks_separate_high_jump_conditions_from_bit_tests
    assert_equal [true], hits("JUMP on a condition 8-31", word("JUMP", jump_test_kind: 1, jump_test: 9))
    assert_equal [false], hits("JUMP on a condition 8-31", word("JUMP", jump_test: 9))
  end

  def test_the_zero_word_is_counted_apart_from_other_output_bus_0_words
    assert_equal [true], hits("the all-zero word (an ALU word with output bus 0)", 0)
    assert_equal [false], hits("ALU with output bus 0, other than the all-zero word", 0)
    assert_equal [true], hits("ALU with output bus 0, other than the all-zero word", word("ALU", alu_function: 5))
  end

  def test_every_check_names_an_entry_of_the_table
    damaged = CADR.with(entries: CADR.entries.reject { _2.section == "pdl_buffer" && _2.name == "push_and_pop" })
    assert_match(/no entry "push_and_pop"/, assert_raises(Census::CensusError) { Census.checks(Census::Tables.new(damaged)) }.message)
  end

  def test_report_lists_each_form_with_its_counts_and_first_addresses
    prom = Census::Population.new(name: "PROM", words: [[0, 0], [1, word("ALU", m_functional: 1, m_address: 22, output_bus: 1)]])
    mcr1 = Census::Population.new(name: "MCR1", words: [[7, word("JUMP", jump_test_kind: 1, jump_test: 7)]])
    report = Census.report(CADR, [prom, mcr1], dmem: [0x1_c000, 0], preamble: "Synthetic.\n")

    assert_includes report, "| m_sources / reserved_22 | unverified | functional M source 22 | 1 | 0 | PROM 1 |\n"
    assert_includes report, "| functional 22 reserved_22 [unverified] | 1 | 0 |\n"
    assert_includes report, "| r 0, p 0, n 0 | 1 |\n| r 1, p 1, n 1 | 1 |\n"
    assert_match(/### Forms no word of PROM or MCR1 has\n\n.*\* pdl_buffer \/ push_and_pop/m, report)
    assert_equal report, Census.report(CADR, [prom, mcr1], dmem: [0x1_c000, 0], preamble: "Synthetic.\n")
  end

  FIXTURES = File.expand_path("../fixtures/100/microload", __dir__)

  def test_census_marks_mark_exactly_the_unproven_entries_no_loaded_word_uses
    populations, = Census.fixture_populations(FIXTURES)
    assert_empty Census.census_mismatches(CADR, populations)

    unmarked = with_census(CADR.metadata.fetch("census").reject { CADR.entry(_1[:fact]).section == "pdl_buffer" })
    assert_equal [["pdl_buffer", "push_and_pop"]], Census.census_mismatches(unmarked, populations)
    write = CADR.entries.each_value.find { _1.section == "dispatch" && _1.name == "write" }.id
    overmarked = with_census([*CADR.metadata.fetch("census"), { fact: write, text: "x" }])
    assert_equal [["dispatch", "write"]], Census.census_mismatches(overmarked, populations)
  end

  def test_fixture_populations_count_each_loaded_word_once
    populations, dmem = Census.fixture_populations(FIXTURES)

    assert_equal [["PROM", 454, 0, 453], ["MCR1", 12_449, 0, 12_448]],
                 populations.map { [_1.name, _1.words.size, _1.words.first.first, _1.words.last.first] }
    assert_equal 2048, dmem.size
  end

  def test_fixture_populations_refuse_a_malformed_section_line
    Dir.mktmpdir do |dir|
      %w[promh.mcr mcr1.imem mcr1.dmem].each { FileUtils.cp(File.join(FIXTURES, _1), dir) }
      File.write(File.join(dir, "mcr1.sections"), "imem address 0 count 1234567\n")
      assert_match(/malformed section line/, assert_raises(Census::CensusError) { Census.fixture_populations(dir) }.message)
    end
  end

  def test_forms_are_sorted_by_total_count_then_text
    words = [[0, 0], [1, 0], [2, word("JUMP", jump_test_kind: 1, jump_test: 7)]]
    forms = Census.report(CADR, [Census::Population.new(name: "P", words:)], dmem: nil, preamble: "")
                  .split("## Forms by count").last.lines.grep(/\A\| \d/)

    assert_equal ["| 2 | ALU;", "| 1 | JUMP;"], forms.map { _1[/\A\| \d+ \| \w+;/] }
  end
end
