# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/profile/facts"
require_relative "fact_text"

# The rules of rules/metadata.dl that only an extracted table's facts
# exercise: release files cited by line, named sources, derived_from and
# conflicts_with naming them (docs/profile-datalog.md section 2). A small
# table written through LM::Profile::Facts loads with documents.dl; each
# hand-broken copy of it draws its constraint or declaration
# (docs/profile-datalog.md section 7). test_device_rules.rb covers the
# rules a hand-written table exercises.
class TestMetadataRules < Minitest::Test
  parallelize_me!

  Facts = LM::Profile::Facts
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  DOCUMENTS = File.join(PROFILE, "documents.dl")
  RULES = [File.join(PROFILE, "rules", "metadata.dl")].freeze
  COLUMNS = FactText.profile_columns(PROFILE)
  # The relations documents.dl states.
  DOCUMENT_RELATIONS = %w[archive document release_file commit pin document_note cites_by].freeze
  Archive = Data.define(:name, :sha256)
  ARCHIVE = FactText.flatten(File.read(DOCUMENTS), columns: COLUMNS).match(/^archive\("([^"]+)", "(\h{64})"\)\.$/)
                .then { Archive.new(name: _1[1], sha256: _1[2]) }
  QCOM = "sys/cold/qcom.lisp"
  QCOM_SHA = "a380e21ef307d8393f408bda9319631a743d1963edd322e8c8d5369d7f12eae3"
  # A path in no release, so no document of documents.dl names it and its
  # fake digest meets no release_file row.
  UC = "sys/test/not-a-release-file.lisp"
  UC_SHA = "b" * 64

  # A derived fact (a source here, as no table relation is loaded) from
  # two named sources, one of which conflicts with a third. The derived
  # fact has no citation of its own, and a settled source names the
  # experiment that checks it, as README.md's extracted tables do.
  TEXT = FactText.flatten(Facts.write(
    table: "test", archive: ARCHIVE, files: { QCOM => QCOM_SHA, UC => UC_SHA }, schema: Facts::METADATA,
    sections: [
      Facts::Section.new(comment: "Sources", facts: [
        Facts.fact("source", id: :test_from0, kind: :name, name: "PAGE-SIZE"),
        Facts.cite(:test_from0, { "file" => QCOM, "line" => 788 }),
        Facts.fact("source", id: :test_from1, kind: :dispatch, name: "D-PGF-PHT"),
        Facts.cite(:test_from1, { "file" => UC, "line" => 422 }),
        Facts.fact("source", id: :test_other, kind: :name, name: "%%Q-POINTER"),
        Facts.cite(:test_other, { "file" => QCOM, "line" => 54 }),
        Facts.fact("confirm", fact: :test_other, text: "E2: read the pointer field of a booted band"),
        Facts.fact("status", fact: :test_from1, status: :unverified),
        Facts.fact("confirm", fact: :test_from1, text: "E3: trace the dispatch on a page fault")
      ]),
      Facts::Section.new(comment: "A derived fact", facts: [
        Facts.fact("source", id: :test_pages, kind: :block, name: "COMPUTE-PAGE-HASH"),
        Facts.fact("status", fact: :test_pages, status: :derived),
        Facts.fact("rule", fact: :test_pages, text: "a page is PAGE-SIZE words"),
        Facts.fact("confirm", fact: :test_pages, text: "E1: read the page size from a booted band"),
        Facts.fact("derived_from", fact: :test_pages, source: :test_from0),
        Facts.fact("derived_from", fact: :test_pages, source: :test_from1),
        Facts.fact("conflicts_with", fact: :test_from1, other: :test_other)
      ])
    ]
  ), columns: COLUMNS).freeze
  SOURCE = 'source(test_from0, name, "PAGE-SIZE").'
  CITE = 'cite_line(test_from0, "sys/cold/qcom.lisp", 788).'
  CITED_FILE = %(cited_file("sys/cold/qcom.lisp", "#{QCOM_SHA}").).freeze
  # A cited file documents.dl does not list, so its digest is checked alone.
  UC_CITED_FILE = %(cited_file("#{UC}", "#{UC_SHA}").).freeze

  def load(text)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "test.dl")
      File.write(path, text)
      LM::Datalog.load(facts: [DOCUMENTS, path], rules: RULES, stated: DOCUMENT_RELATIONS + Facts::METADATA.keys,
                       columns: Facts::METADATA)
    end
  end

  # The error loading TEXT with each [from, to] edit made, every from replaced; every
  # from must occur.
  def rejection(*edits)
    text = edits.reduce(TEXT) do |out, (from, to)|
      assert_includes out, from
      out.gsub(from, to)
    end
    assert_raises(LM::Datalog::Error) { load(text) }.message
  end

  def assert_violates(label, *edits) = assert_match(/constraint #{label} violated/, rejection(*edits))

  def without(line) = [line + "\n", ""]

  # An edit that adds line after CITE, which occurs once.
  def adding(line) = [CITE, "#{CITE}\n#{line}"]

  def test_the_table_loads_with_its_sources_citations_and_marks
    relations = load(TEXT)
    assert_equal [{ id: :test_from0, kind: :name, name: "PAGE-SIZE" }],
                 relations.fetch("source").select { _1[:id] == :test_from0 }
    assert_equal [{ fact: :test_from0, file: QCOM, line: 788 }],
                 relations.fetch("cite_line").select { _1[:fact] == :test_from0 }
    assert_equal [{ file: QCOM, sha256: QCOM_SHA }, { file: UC, sha256: UC_SHA }], relations.fetch("cited_file")
    assert_equal %i[test_from0 test_from1], relations.fetch("derived_from").map { _1[:source] }.sort
    assert_equal [{ fact: :test_from1, other: :test_other }], relations.fetch("conflicts_with")
  end

  # ---- Citations by line ----

  def test_a_source_without_a_citation_is_rejected = assert_violates("cited", without(CITE))

  def test_a_line_of_a_file_with_no_digest_is_rejected =
    assert_match(/is not a value of cited_file \(column file\)/, rejection(without(CITED_FILE)))

  def test_line_zero_is_rejected = assert_match(/0 is outside 1\.\.10000000/, rejection([CITE, CITE.sub("788", "0")]))

  def test_a_cited_file_outside_sys_is_rejected =
    assert_violates("release_path", [%("#{QCOM}"), %("#{QCOM.sub('sys/', 'src/')}")])

  def test_a_short_digest_is_rejected =
    assert_violates("digest_length", [UC_CITED_FILE, UC_CITED_FILE.sub("bbbb", "bbb")])

  def test_a_digest_with_a_byte_that_is_not_lowercase_hex_is_rejected =
    assert_violates("digest_hex", [UC_CITED_FILE, UC_CITED_FILE.sub("bbbb", "Bbbb")])

  def test_one_file_with_two_digests_is_rejected =
    assert_match(/cited_file: 2 rows for file=.* \(lone per file\)/,
                 rejection(adding(CITED_FILE.sub("a380", "0380"))))

  def test_a_cited_file_whose_digest_differs_from_its_documents_is_rejected =
    assert_match(/digested: 2 rows for file="sys\/doc\/cadr\.text" \(lone per file\)/,
                 rejection(adding(%(cited_file("sys/doc/cadr.text", "#{"c" * 64}").))))

  def test_a_table_from_another_archive_is_rejected =
    assert_match(/archive: 2 rows \(one\)/, rejection([ARCHIVE.sha256, ARCHIVE.sha256.tr("0-9", "1-90")]))

  # ---- Named sources ----

  def test_a_source_kind_outside_the_vocabulary_is_rejected =
    assert_match(/symbol is not a value of source_kind/, rejection([SOURCE, SOURCE.sub("name,", "symbol,")]))

  def test_a_blank_source_name_is_rejected = assert_violates("blank", [SOURCE, SOURCE.sub('"PAGE-SIZE"', '""')])

  def test_a_source_name_with_a_leading_blank_is_rejected =
    assert_violates("blank_start", [SOURCE, SOURCE.sub('"PAGE-SIZE"', '" PAGE-SIZE"')])

  def test_two_sources_with_one_id_are_rejected =
    assert_match(/source: 2 rows for id=test_from0 \(lone per id\)/,
                 rejection(adding('source(test_from0, list, "AREA-LIST").')))

  # ---- Marks that name a fact ----

  def test_derived_from_a_fact_that_does_not_exist_is_rejected =
    assert_match(/test_missing is not a value of fact \(column source\)/,
                 rejection(adding("derived_from(test_pages, test_missing).")))

  def test_a_conflict_with_a_fact_that_does_not_exist_is_rejected =
    assert_match(/test_missing is not a value of fact \(column other\)/,
                 rejection(adding("conflicts_with(test_from1, test_missing).")))

  # README.md: an entry that conflicts with others is marked unverified.
  def test_a_conflict_on_a_fact_that_is_not_unverified_is_rejected =
    assert_violates("conflicted", adding("conflicts_with(test_pages, test_other)."))

  def test_a_derived_source_without_its_sources_is_rejected =
    assert_violates("derived_sources", without("derived_from(test_pages, test_from0)."),
                    without("derived_from(test_pages, test_from1)."))

  # Only a derived fact rests on the facts it derives from; any other
  # fact cites its own source.
  def test_an_uncited_fact_that_is_not_derived_is_rejected =
    assert_match(/constraint cited violated: I=test_from0/,
                 rejection(without(CITE), ["derived_from(test_pages, test_from1).",
                                           "derived_from(test_pages, test_from1).\nderived_from(test_from0, test_other)."]))

  # A derived fact whose only source is itself rests on no citation.
  def test_a_derivation_that_only_loops_is_rejected =
    assert_match(/constraint cited violated: I=test_pages/,
                 rejection(["derived_from(test_pages, test_from0).", "derived_from(test_pages, test_pages)."],
                           without("derived_from(test_pages, test_from1).")))
end
