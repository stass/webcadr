# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/datalog/facts_text"
require_relative "fact_text"

# LM::Datalog::FactsText, the reader of a facts file's statements
# (docs/profile-datalog.md section 2), and FactText.flatten, the rule
# tests' one-fact-per-line view of a facts file built on it.
class TestFactsText < Minitest::Test
  FactsText = LM::Datalog::FactsText

  TEXT = <<~DL
    % A comment.
    register(id: reg_a, device: iob, note: "one "
        % between the parts
        "two") {
      cite_line(file: "a.c", line: 3).
      flagged.
    }

    device(iob, "x%y").
  DL

  def statements(text) = FactsText.read(text).grep(FactsText::Stated)

  def test_reads_named_arguments_blocks_and_joined_strings_as_the_facts_they_state
    read = FactsText.read(TEXT)
    assert_equal [FactsText::Line.new(text: "% A comment."), FactsText::Line.new(text: "")], read.grep(FactsText::Line)
    assert_equal [%w[register 2], %w[cite_line 5], %w[flagged 6], %w[device 9]], statements(TEXT).map { [_1.relation, _1.line.to_s] }
    head, cite, flag, device = statements(TEXT)
    assert_equal [%w[id reg_a], %w[device iob], ["note", '"one two"']], head.arguments.map { [_1.name, _1.text] }
    assert_equal [[nil, "reg_a"], ["file", '"a.c"'], %w[line 3]], cite.arguments.map { [_1.name, _1.text] }
    assert_equal [[nil, "reg_a"]], flag.arguments.map { [_1.name, _1.text] }
    assert_equal [[nil, "iob"], [nil, '"x%y"']], device.arguments.map { [_1.name, _1.text] }
  end

  def test_flatten_writes_every_fact_positional_on_a_line_of_its_own
    columns = { "register" => %w[id device note], "cite_line" => %w[fact file line] }
    assert_equal <<~DL, FactText.flatten(TEXT, columns:)
      % A comment.
      register(reg_a, iob, "one two").
      cite_line(reg_a, "a.c", 3).
      flagged(reg_a).

      device(iob, "x%y").
    DL
  end

  def test_anything_but_a_fact_is_refused_at_its_line
    { "a(x) :- b(x).\n" => 1, "ok.\nclash :: :- a(x).\n" => 2, "#decl a(x: symbol).\n" => 1, "?- a(X).\n" => 1,
      "a(X).\n" => 1, "a(x) {\n  b(y) {\n  }\n}\n" => 2, "a {\n}\n" => 1, "a(x) {\n  b.\n" => 2,
      "a(x\n" => 1, "a(f(x)).\n" => 1 }.each do |text, line|
      error = assert_raises(FactsText::Error, text) { FactsText.read(text) }
      assert_equal line, error.line, text
    end
  end
end
