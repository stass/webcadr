# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/profile/facts"
require_relative "../../vendor/strata/lib/strata"

# LM::Profile::Facts, the writer every extractor writes T.dl through
# (docs/profile-datalog.md section 2, "Extracted tables"): its exact
# output, its escaping and integer forms, what it refuses, and that awklog
# reads back every value it writes.
class TestProfileFacts < Minitest::Test
  Facts = LM::Profile::Facts
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  Archive = Data.define(:name, :sha256)
  ARCHIVE = Archive.new(name: "sys-100-0.tar.gz", sha256: "3" * 64)
  QCOM = "sys/cold/qcom.lisp"
  FILES = { QCOM => "a" * 64, "sys/io/disk.lisp" => "b" * 64, "sys/unused.lisp" => "c" * 64 }.freeze
  SCHEMA = Facts::METADATA.merge("entry" => { id: Symbol, name: String, value: Integer },
                                 "mask" => { id: Symbol, value: LM::Datalog::Octal }).freeze

  # A string longer than a line, with escapes, a percent sign and runs of
  # spaces where the writer may cut it.
  LONG = ((1..40).map { "word#{_1} \"q\" 100%  " }.join).freeze

  def write(sections, schema: SCHEMA, files: FILES) =
    Facts.write(table: "word", archive: ARCHIVE, files:, schema:, sections:)

  def section(*facts, comment: nil) = Facts::Section.new(comment:, facts:)

  def entry(value, name: "X") = Facts.fact("entry", id: :word_x, name:, value:)
  def mask(value) = Facts.fact("mask", id: :word_m, value:)

  def refusal(pattern, &) = assert_match(pattern, assert_raises(LM::Profile::ExtractError, &).message)

  def test_writes_the_header_the_archive_the_cited_files_and_each_section_in_order
    text = write([section(Facts.fact("source", id: :word_from0, kind: :name, name: "%%Q-POINTER"),
                          Facts.cite(:word_from0, { "file" => "sys/io/disk.lisp", "line" => 54, "sha256" => "b" * 64 }),
                          comment: "Q fields (sys/io/disk.lisp)"),
                  section(Facts.fact("entry", value: 0o766042, name: "X", id: :word_x),
                          Facts.cite(:word_x, { "file" => QCOM, "line" => 7 }),
                          Facts.cite(:word_x, { "file" => "sys/io/disk.lisp", "line" => 9 }))])
    assert_equal <<~DL, text
      % SPDX-License-Identifier: MIT
      % Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
      %
      % The word table, written by profiles/100/extract from the
      % System 100 release; do not edit. rules/word.dl and rules/metadata.dl
      % say what must hold of these facts; docs/profile-datalog.md is the design.

      archive(name: "sys-100-0.tar.gz",
          sha256: "#{'3' * 64}").
      cited_file(file: "sys/cold/qcom.lisp",
          sha256: "#{'a' * 64}").
      cited_file(file: "sys/io/disk.lisp",
          sha256: "#{'b' * 64}").

      % Q fields (sys/io/disk.lisp)
      source(id: word_from0, kind: name, name: "%%Q-POINTER") {
        cite_line(file: "sys/io/disk.lisp", line: 54).
      }

      entry(id: word_x, name: "X", value: 257058) {
        cite_line(file: "sys/cold/qcom.lisp", line: 7).
        cite_line(file: "sys/io/disk.lisp", line: 9).
      }
    DL
  end

  def test_writes_each_integer_in_its_columns_base
    text = write([section(entry(-5), entry(0o17), mask(-0o17), mask(0), mask(0o766042))])
    assert_match(/^entry\(id: word_x, name: "X", value: -5\)\.\nentry\(id: word_x, name: "X", value: 15\)\.\n/, text)
    assert_match(/^mask\(id: word_m, value: -0o17\)\.\nmask\(id: word_m, value: 0o0\)\.\n/, text)
    assert_match(/^mask\(id: word_m, value: 0o766042\)\.$/, text)
  end

  def test_a_fact_wider_than_the_width_fills_its_arguments_and_cuts_a_long_string_at_spaces
    lines = write([section(entry(1, name: LONG))]).lines(chomp: true).drop_while { !_1.start_with?("entry") }
    assert_equal 'entry(id: word_x,', lines.first
    assert(lines.all? { _1.size <= Facts::WIDTH }, lines.join("\n"))
    literals = lines.drop(1).map { _1[/"(.*)"/, 1] }
    assert(literals[0...-1].all? { _1.end_with?(" ") }, "every literal but the last ends after a space")
    assert_equal LM::Profile::Facts.format_value(LONG, String, "x")[1...-1], literals.join
    assert_equal "    value: 1).", lines.last
  end

  def test_a_word_longer_than_a_line_is_never_cut
    word = "w" * 100
    text = write([section(entry(1, name: "#{word} tail"))])
    assert_includes text, %[\n    name: "#{word} "\n      "tail",\n    value: 1).\n]
  end

  def test_a_block_holds_the_facts_after_an_entity_that_name_it_and_no_other_entity
    text = write([section(entry(1), Facts.cite(:word_x, { "file" => QCOM, "line" => 7 }),
                          Facts.fact("status", fact: :word_x, status: :settled),
                          mask(2), Facts.cite(:word_x, { "file" => QCOM, "line" => 8 }),
                          entry(2), entry(3))])
    assert_includes text, <<~DL
      entry(id: word_x, name: "X", value: 1) {
        cite_line(file: "sys/cold/qcom.lisp", line: 7).
        status(status: settled).
      }
      mask(id: word_m, value: 0o2).
      cite_line(fact: word_x, file: "sys/cold/qcom.lisp", line: 8).
      entry(id: word_x, name: "X", value: 2).
      entry(id: word_x, name: "X", value: 3).
    DL
  end

  def test_escapes_quote_backslash_newline_tab_and_carriage_return
    assert_includes write([section(entry(1, name: "a\"b\\c\nd\te\rf"))]),
                    'entry(id: word_x, name: "a\\"b\\\\c\\nd\\te\\rf", value: 1).'
  end

  # Every value the writer accepts reads back from awklog as written.
  def test_awklog_reads_back_every_value_the_writer_writes
    names = ["a\"b\\c\nd\te\rf", "%%Q-POINTER", " ", "", "tail\\", LONG, "#{'w' * 120} #{'\\"' * 50} end"]
    values = [(2**53) - 1, -((2**53) - 1), 0o17, 0, 1, 2, 3]
    rows = names.zip(values).each_with_index.map do |(name, value), index|
      Facts.fact("entry", id: :"word_x#{index}", name:, value:)
    end
    masks = [(2**53) - 1, -((2**53) - 1), 0o766042, 0].each_with_index.map { Facts.fact("mask", id: :"word_m#{_2}", value: _1) }
    exported = Dir.mktmpdir do |dir|
      path = File.join(dir, "word.dl")
      File.write(path, write([section(*rows, *masks)]))
      rules = File.join(dir, "rules.dl")
      File.write(rules, "#decl entry(id: symbol, name: string, value: integer).\n" \
                        "#decl mask(id: symbol, value: integer).\nfact(I, mask) :- mask(I, _).\n" \
                        "#decl archive(name: string, sha256: string).\n#decl cited_file(file: string, sha256: string).\n" \
                        "#decl fact(name: symbol, relation: symbol).\nfact(I, entry) :- entry(I, _, _).\n")
      LM::Datalog.load(facts: [path], rules: [rules], stated: %w[archive cited_file entry mask],
                       columns: SCHEMA.slice("entry", "mask"))
    end
    assert_equal rows.map(&:values).sort_by { _1[:id] }, exported.fetch("entry").sort_by { _1[:id] }
    assert_equal masks.map(&:values).sort_by { _1[:id] }, exported.fetch("mask").sort_by { _1[:id] }
  end

  # The Strata copy of a table (docs/strata-trial.md): # comments, a
  # symbol's colon, an inner fact with no column of its own written with
  # empty parentheses, the archive as extracted_from; Strata reads back
  # what it writes.
  def test_writes_strata_syntax_that_strata_reads_back
    schema = SCHEMA.merge("fixed" => { entry: Symbol }, "extracted_from" => { name: String, sha256: String })
    text = Facts.write(table: "word", archive: ARCHIVE, files: FILES, schema:, syntax: Facts::STRATA,
                       sections: [section(entry(1, name: "a\"b\\c\nd"), Facts.fact("fixed", entry: :word_x),
                                          Facts.fact("status", fact: :word_x, status: :settled),
                                          Facts.cite(:word_x, { "file" => QCOM, "line" => 7 }), mask(0o17),
                                          comment: "entries")])
    assert_equal <<~DL, text.lines.drop(7).join
      extracted_from(name: "sys-100-0.tar.gz",
          sha256: "#{'3' * 64}").
      cited_file(file: "sys/cold/qcom.lisp",
          sha256: "#{'a' * 64}").

      # entries
      entry(id: :word_x, name: "a\\"b\\\\c\\nd", value: 1) {
        fixed().
        status(status: :settled).
        cite_line(file: "sys/cold/qcom.lisp", line: 7).
      }
      mask(id: :word_m, value: 0o17).
    DL
    assert_equal "# SPDX-License-Identifier: MIT\n", text.lines.first
    program = Strata.program(text: <<~DL)
      relation entry(id: symbol, name: string, value: integer).
      relation fixed(entry: entry).
      relation mask(id: symbol, value: 0..0o77).
      relation fact(name: symbol, relation: symbol).
      relation status(fact: fact, status: symbol).
      relation cited_file(file: string, sha256: string).
      relation extracted_from(name: string, sha256: string).
      relation cite_line(fact: fact, file: cited_file, line: integer).
      fact(name: i, relation: :entry) if entry(id: i).
    DL
    model = program.database(text:).check!
    assert_equal [{ id: :word_x, name: "a\"b\\c\nd", value: 1 }], model.rows(:entry).map(&:to_h)
    assert_equal [{ id: :word_m, value: 0o17 }], model.rows(:mask).map(&:to_h)
    assert_equal 3, model.rows(:fixed).size + model.rows(:status).size + model.rows(:cite_line).size
  end

  def test_an_integer_outside_awklogs_exact_range_is_refused
    [2**53, -(2**53)].each do |value|
      refusal(/entry\.value: -?9007199254740992 is outside awklog's exact range/) { write([section(entry(value))]) }
      refusal(/mask\.value: -?9007199254740992 is outside awklog's exact range/) { write([section(mask(value))]) }
    end
  end

  def test_a_string_with_a_byte_that_is_not_printable_ascii_is_refused
    ["caf\u00e9", "esc\e", "del\x7f", "nul\0", "\xff".b, "\xff".dup.force_encoding("UTF-8")].each do |name|
      refusal(/entry\.name: .* holds a byte that is not printable ASCII/) { write([section(entry(1, name:))]) }
    end
  end

  def test_a_value_of_the_wrong_type_is_refused
    [["7", /entry\.value: expected Integer, got "7"/], [nil, /entry\.value: expected Integer, got nil/],
     [true, /expected Integer, got/], [1.0, /expected Integer, got/]]
      .each { |value, pattern| refusal(pattern) { write([section(entry(value))]) } }
    refusal(/mask\.value: expected LM::Datalog::Octal, got "7"/) { write([section(mask("7"))]) }
    refusal(/entry\.name: expected String, got :x/) { write([section(entry(1, name: :x))]) }
    refusal(/entry\.id: expected Symbol, got "word_x"/) do
      write([section(Facts.fact("entry", id: "word_x", name: "X", value: 1))])
    end
  end

  def test_a_symbol_awklog_cannot_read_is_refused
    [*%i[Word 1word word-x _word not], :"w#{'x' * 65_536}"].each do |id|
      refusal(/is not a symbol/) { write([section(Facts.fact("entry", id:, name: "X", value: 1))]) }
    end
  end

  def test_a_fact_whose_columns_differ_from_its_relations_is_refused
    refusal(/entry has columns id, name, value, the fact gives id, value/) do
      write([section(Facts.fact("entry", id: :word_x, value: 1))])
    end
    refusal(/entry has columns id, name, value, the fact gives id, name, value, extra/) do
      write([section(Facts.fact("entry", id: :word_x, name: "X", value: 1, extra: 2))])
    end
    refusal(/no relation entries in the schema/) { write([section(Facts.fact("entries", id: :word_x))]) }
  end

  def test_a_comment_that_is_not_one_printable_line_is_refused
    ["two\nlines", "caf\u00e9", :symbol].each do |comment|
      refusal(/a facts comment is one line of printable ASCII/) { write([section(entry(1), comment:)]) }
    end
  end

  def test_a_citation_of_a_file_without_a_digest_is_refused
    refusal(%r{word: no digest for cited "sys/sys/qmisc\.lisp"}) do
      write([section(Facts.cite(:word_x, { "file" => "sys/sys/qmisc.lisp", "line" => 1 }))])
    end
  end

  def test_an_id_joins_its_parts_lower_cased_with_punctuation_runs_made_underscores
    assert_equal :layout_q_pointer, Facts.id(:layout, "%%Q-POINTER")
    assert_equal :layout_scratch_args_loaded_from0, Facts.id("layout", "SCRATCH-#-ARGS-LOADED", "from0")
    refusal(/"1" is not a symbol|:"1" is not a symbol/) { Facts.id("1+") }
    refusal(/is not a symbol/) { Facts.id("%%") }
  end
end
