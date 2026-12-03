# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/state"

# Runs the state extractor on invented miniatures of its three files, two
# tables and a classification: the names the extractor looks for are kept,
# every other name, size and address is made up. The mini machine has 8
# M words (6 and 7 the M constants) and 64 A words: variables 10-13, the
# A-constant pool 14-15 and one array at 20 (octal).
class TestProfileState < Minitest::Test
  P = LM::Profile
  S = LM::Profile::State
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8 -*-
    (DEFCONST SIZE-OF-HARDWARE-CONTROL-MEMORY 1000)
    (DEFCONST SIZE-OF-HARDWARE-DISPATCH-MEMORY 200)
    (DEFCONST SIZE-OF-HARDWARE-A-MEMORY 100)
    (DEFCONST SIZE-OF-HARDWARE-M-MEMORY #+lambda 20 #+cadr 10)
    (DEFCONST SIZE-OF-HARDWARE-PDL-BUFFER 2000)
    (DEFCONST M-FLAGS-FIELDS-VALUES '(%%M-FLAGS-QBBFL 0001 %%M-FLAGS-PGF-WRITE 1501))
  LISP

  SHADOW = %w[ZERO T AP FLAGS TEM SB].each_with_index.map { |name, i| "A-#{name} A-MEM #{i}" }.join("\n")

  SYMBOLS = <<~SYM
    -4
    (I-MEM-LOC 30 A-MEM-LOC 14 A-CONSTANT-LOC 16 A-CONSTANT-BASE 14 M-CONSTANT-LOC 10 M-CONSTANT-BASE 6)
    -2 M-ZERO M-MEM 0
    M-T M-MEM 1
    M-AP M-MEM 2
    M-FLAGS M-MEM 3
    M-TEM M-MEM 4
    M-SB M-MEM 5
    #{SHADOW}
    A-VAR A-MEM 10
    A-METER A-MEM 11
    A-TEM1 A-MEM 12
    A-DEV A-MEM 13
    A-DEV-TOO A-MEM 13
    QMLP I-MEM 7
    -1
  SYM

  PARAMETERS = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ UC-MINI '(
    (LOCALITY M-MEM)
    M-ZERO (0)
    M-T (0)
    M-AP (0)
    (LOCALITY A-MEM)
    A-VAR (0)
    A-DEV-TOO (0)
    (ASSIGN MOUSE-CURSOR-PATTERN-AMEM-LOC 20)
    ))
  LISP

  CITATION = { "file" => "cold/mini.lisp", "line" => 1, "sha256" => "0" * 64 }.freeze
  UCODE = {
    "m_memory_variables" => { "entries" => [{ "name" => "%MODE-FLAGS", "a_memory" => 3 },
                                            { "name" => "%SB", "a_memory" => 5 }] },
    "a_memory_variables" => { "entries" => [{ "name" => "%VAR", "a_memory" => 8 }] },
    "meters" => { "entries" => [{ "name" => "%METER", "a_memory" => 9 }, { "name" => "%TEM1", "a_memory" => 10 }] }
  }.freeze
  LAYOUT = { "a_memory_arrays" => { "entries" => [{ "name" => "MOUSE-CURSOR-PATTERN", "value" => 16,
                                                    "citation" => CITATION }] } }.freeze

  def self.row(...) = S.row(...)

  M_ROWS = [row("M-ZERO", set: "not_modelled", reason: "zero"),
            row("M-T", set: "hidden", field: "t", reason: "t"),
            row("M-AP", set: "hidden", field: "ap", reason: "ap"),
            row("M-FLAGS", set: "lisp_visible", reason: "flags"),
            row("M-TEM", set: "not_modelled", confirm: "E0", reason: "temporary"),
            row("M-SB", set: "lisp_visible", reason: "enables")].freeze
  A_ROWS = [row("A-VAR", set: "lisp_visible", reason: "variable"),
            row("A-METER", set: "lisp_visible", exclusion: "X2", reason: "meter"),
            row("A-TEM1", set: "not_modelled", exclusion: "X2", lisp_named: true, reason: "temporary"),
            row("A-DEV", set: "device_model", device: "mouse", reason: "device")].freeze
  CLASSIFICATION = S::Classification.new(m: M_ROWS, a: A_ROWS, array_words: { "MOUSE-CURSOR-PATTERN" => 4 },
                                         x3: [{ "exclusion" => "X3", "first" => 0o440, "last" => 0o477, "line" => 2,
                                                "what" => "reverse map" },
                                              { "exclusion" => "X3", "first" => 0o700, "last" => 0o777, "line" => 3,
                                                "what" => "disk command lists" }])
  TEXTS = { S::CONSTANTS => CONSTANTS, S::SYMBOLS => SYMBOLS, S::PARAMETERS => PARAMETERS }.freeze

  def self.table(texts: TEXTS, ucode: UCODE, layout: LAYOUT, classification: CLASSIFICATION)
    files = S::SOURCES.map do |path, options|
      text = texts.fetch(path)
      P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **options)
    end
    S.extract(*files.reverse, ucode:, layout:, classification:)
  end

  def table(**) = self.class.table(**)

  def word(table, memory, address) = table.fetch(memory).fetch("entries").find { _1["address"] == address }

  def refuse(pattern, **)
    error = assert_raises(P::ExtractError) { table(**) }
    assert_match pattern, error.message
  end

  def classified(m: M_ROWS, a: A_ROWS) = CLASSIFICATION.with(m:, a:)

  def test_sections_come_in_a_fixed_order
    assert_equal %w[contract sets registers m_memory a_memory memory_exclusions], table.keys
  end

  def test_hidden_word_names_its_field_and_is_x5
    t = word(table, "m_memory", 1)
    assert_equal ["M-T", "hidden", "t", "X5"], [t["names"][0]["name"], *t.values_at("set", "field", "exclusion")]
    assert_equal({ "file" => S::PARAMETERS, "line" => 5 }, t["definition"].slice("file", "line"))
  end

  def test_lisp_visible_word_carries_its_lisp_name_and_no_exclusion
    flags = word(table, "m_memory", 3)
    assert_equal ["lisp_visible", "%MODE-FLAGS"], flags.values_at("set", "lisp_name")
    refute flags.key?("exclusion")
  end

  def test_provisional_row_is_unverified_with_its_experiment
    assert_equal %w[unverified E0], word(table, "m_memory", 4).values_at("status", "confirm")
  end

  def test_aliases_are_all_named_and_the_defined_one_cited
    device = word(table, "a_memory", 0o13)
    assert_equal %w[A-DEV A-DEV-TOO], device["names"].map { _1["name"] }
    assert_equal 9, device["definition"]["line"]
    assert_equal %w[device_model mouse], device.values_at("set", "device")
    refute device.key?("exclusion")
  end

  def test_x2_rows_keep_x2_and_lisp_named_marks_the_temporary
    assert_equal "X2", word(table, "a_memory", 0o11)["exclusion"]
    assert_equal ["X2", true, "%TEM1"], word(table, "a_memory", 0o12).values_at("exclusion", "lisp_named", "lisp_name")
  end

  def test_unnamed_blocks_cover_the_rest_of_a_memory
    blocks = table["a_memory"]["entries"].select { _1.key?("first") }
    assert_equal [[0o14, 0o15, "A-constant pool", "X5"], [0o16, 0o17, "unused", "X5"],
                  [0o20, 0o23, "MOUSE-CURSOR-PATTERN", nil], [0o24, 0o77, "unused", "X5"]],
                 blocks.map { _1.values_at("first", "last", "what", "exclusion") }
    assert_equal [6, 7, "M constants"], table["m_memory"]["entries"].last.values_at("first", "last", "what")
  end

  def test_registers_give_m_ap_the_pdl_buffer_and_x1
    registers = table["registers"]
    assert_equal 2, registers["m_ap"]["value"]
    assert_equal 1024, registers["pdl_buffer_words"]["value"]
    assert_equal ["M-FLAGS", 13], [registers["x1"]["word"]["name"], registers["x1"]["position"]]
  end

  def test_x3_ranges_each_cite_their_line_in_the_constants_file
    ranges = table["memory_exclusions"]["entries"].map { [_1["first"], _1["last"], _1["citation"]["line"]] }
    assert_equal [[0o440, 0o477, 2], [0o700, 0o777, 3]], ranges
  end

  def test_refuses_a_word_no_row_covers
    refuse(/A-MEM: classification covers 3 words/, classification: classified(a: A_ROWS.take(3)))
  end

  def test_refuses_rows_that_overlap
    refuse(/A-MEM: classification covers 5 words/, classification: classified(a: A_ROWS + [A_ROWS.last]))
  end

  def test_refuses_a_row_in_the_other_memory
    refuse(/A-VAR is not a symbol in M-MEM/, classification: classified(m: M_ROWS + [A_ROWS.first]))
  end

  def test_refuses_a_hidden_row_without_a_field
    refuse(/M-T: set, field, device or exclusion disagree/,
           classification: classified(m: M_ROWS.map { _1.first == "M-T" ? _1.with(field: nil) : _1 }))
  end

  def test_refuses_a_lisp_named_word_classified_otherwise
    rows = A_ROWS.map { _1.first == "A-VAR" ? _1.with(set: "not_modelled") : _1 }
    refuse(/A-VAR: Lisp-visible or Lisp-named exactly when ucode.json names it/, classification: classified(a: rows))
  end

  def test_refuses_an_array_the_parameters_place_elsewhere
    layout = { "a_memory_arrays" => { "entries" => [LAYOUT["a_memory_arrays"]["entries"].first.merge("value" => 17)] } }
    refuse(/MOUSE-CURSOR-PATTERN: layout.json has 17/, layout:)
  end

  def test_refuses_a_shadow_word_without_an_a_name
    refuse(/is not an A- name/, texts: TEXTS.merge(S::SYMBOLS => SYMBOLS.sub("A-TEM A-MEM 4", "M-TEMP A-MEM 4")))
  end

  def test_refuses_an_assembler_state_without_the_pool
    refuse(/assembler state lacks A-CONSTANT-LOC/, texts: TEXTS.merge(S::SYMBOLS => SYMBOLS.sub("A-CONSTANT-LOC 16 ", "")))
  end
end
