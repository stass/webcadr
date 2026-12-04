# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/datalog"

# The reader of awklog's export (docs/profile-datalog.md section 4): typed
# rows under the columns a loader names, a loud failure on a renamed
# column, a missing relation, a rejected run or a facts file holding more
# than facts.
class TestDatalog < Minitest::Test
  # Loads program as a rules file, and facts as a facts file (t.dl) when
  # given, with columns.
  def load(program, columns, facts: nil)
    Dir.mktmpdir do |dir|
      write = ->(name, text) { File.join(dir, name).tap { File.write(_1, text) } }
      LM::Datalog.load(facts: facts ? [write.("t.dl", facts)] : [], rules: [write.("rules.dl", program)],
                       stated: %w[item ready], columns:)
    end
  end

  def test_rows_come_back_typed_with_tsv_escapes_undone
    program = <<~'DL'
      #decl note(name: symbol, at: integer, text: string).
      note(tab, -3, "a\tb\\c").
      note(blank, 7, "").
      note(line, 0, "x\ny\re").
      #decl word(text: string).
      word("").
    DL
    relations = load(program, { "note" => { name: Symbol, at: Integer, text: String }, "word" => { text: String } })
    assert_equal [{ name: :blank, at: 7, text: "" }, { name: :line, at: 0, text: "x\ny\re" },
                  { name: :tab, at: -3, text: "a\tb\\c" }], relations.fetch("note")
    assert_equal [{ text: "" }], relations.fetch("word")
  end

  def test_a_renamed_column_fails
    error = assert_raises(LM::Datalog::Error) do
      load("#decl item(name: symbol, offset: 0..9).\nitem(a, 1).\n", { "item" => { name: Symbol, at: Integer } })
    end
    assert_match(/item has columns name, offset, the loader expects name, at/, error.message)
  end

  def test_a_relation_the_export_lacks_fails
    error = assert_raises(LM::Datalog::Error) { load("#decl item(name: symbol).\nitem(a).\n", { "other" => { name: Symbol } }) }
    assert_match(/the export has no relation other/, error.message)
  end

  def test_a_rejected_run_raises_with_awklogs_report
    program = "#decl item(name: symbol, offset: 0..9).\nitem(a, 1).\nitem(b, 1).\nclash :: :- item(A, O), item(B, O), A != B.\n"
    error = assert_raises(LM::Datalog::Error) { load(program, {}) }
    assert_match(/constraint clash violated: A=a, O=1, B=b/, error.message)
  end

  def test_a_relation_without_columns_reads_as_one_empty_row_when_true
    relations = load("#decl ready.\n#decl done.\n", { "ready" => {}, "done" => {} }, facts: "ready.\n")
    assert_equal({ "ready" => [{}], "done" => [] }, relations)
  end

  def test_an_ambient_dump_switch_does_not_reach_the_engine
    previous = ENV.fetch("AWKLOG_DUMP", nil)
    ENV["AWKLOG_DUMP"] = "1"
    assert_equal({ "item" => [{ name: :a }] }, load("#decl item(name: symbol).\nitem(a).\n", { "item" => { name: Symbol } }))
  ensure
    ENV["AWKLOG_DUMP"] = previous
  end

  def test_a_facts_file_with_a_rule_or_constraint_is_refused
    ["item(b) :- item(a).\n", "clash :: :- item(a).\n", "#decl other(name: symbol).\n", "item(a). item(b) :- item(a).\n",
     "derived(a).\n", "item(b) { derived. }\n", "item(b) { item(X). }\n", "item(name: b) :- item(a).\n"]
      .each do |line|
        error = assert_raises(LM::Datalog::Error) { load("#decl item(name: symbol).\n", {}, facts: "item(a).\n#{line}") }
        assert_match(/t\.dl":2: a facts file holds only facts of item, ready and comments/, error.message)
      end
  end
end
