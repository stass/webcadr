# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/word"
require_relative "../../tools/lib/lm/word"

# Runs the word extractor on an invented miniature of the constants file:
# the list names are the ones the extractor looks for, the contents are made
# up to exercise each rule.
class TestProfileWord < Minitest::Test
  P = LM::Profile
  Member = Data.define(:path, :bytes, :sha256)

  MINI = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFCONST Q-DATA-TYPES '(
      DTP-A
      DTP-B
      DTP-C))
    (DEFCONST Q-CDR-CODES '(CDR-X CDR-Y))
    (DEFCONST Q-FIELD-VALUES '(
      %%Q-TAG 1702
      %%Q-BOXED-SIGN-BIT 1601
      %%Q-POINTER 0017
      %Q-LIMIT 77))
    (DEFCONST HEADER-FIELD-VALUES '(%%HEADER-TYPE-FIELD 1003 %%HEADER-REST-FIELD 0010))
    (DEFCONST Q-HEADER-TYPES '(%HEADER-TYPE-A %HEADER-TYPE-B))
    (DEFCONST ARRAY-FIELD-VALUES '(%%ARRAY-TYPE-FIELD 1003))
    (DEFCONST ARRAY-LEADER-FIELD-VALUES '(%%ARRAY-LEADER-LENGTH 0010))
    (DEFCONST ARRAY-MISC-VALUES '(ARRAY-DIM-MULT 1_4 ARRAY-SHIFT -4))
    (DEFCONST ARRAY-TYPES '(ART-A ART-B))
    (DEFCONST ARRAY-ELEMENTS-PER-Q '((ART-A . 2) (ART-B . -2)))
    (DEFCONST ARRAY-BITS-PER-ELEMENT '((ART-A . 16.) (ART-B . NIL)))
    (DEFUN ASSIGN-THEM ()
      (SI::ASSIGN-VALUES Q-DATA-TYPES 0)
      (SI::ASSIGN-VALUES Q-CDR-CODES)
      (SI::ASSIGN-VALUES-INIT-DELTA Q-HEADER-TYPES 0 1 2)
      (SI::ASSIGN-VALUES ARRAY-TYPES 10.))
  LISP

  def file(text = MINI) =
    P.read(Member.new(path: "sys/cold/mini.lisp", bytes: text, sha256: Digest::SHA256.hexdigest(text)))

  def table(text = MINI) = P::Word.extract(file(text))

  def entries(section, text = MINI) = table(text).fetch(section).fetch("entries")

  def refuse(text, pattern)
    error = assert_raises(P::ExtractError) { table(text) }
    assert_match pattern, error.message
  end

  def test_byte_specifiers_decode_as_octal_position_and_size
    assert_equal P::ByteSpec.new(position: 30, size: 2), P.byte_spec(0o3602)
    assert_equal P::ByteSpec.new(position: 0, size: 25), P.byte_spec(0o0031)
    assert_raises(P::ExtractError) { P.byte_spec(0o10000) }
    assert_raises(P::ExtractError) { P.byte_spec(-1) }
  end

  def test_sections_come_in_a_fixed_order
    assert_equal P::Word::ORDER, table.keys
  end

  def test_enumerations_are_numbered_by_position_and_cite_each_symbol
    data_types = table.fetch("data_types")
    assert_equal %w[DTP-A DTP-B DTP-C], data_types.fetch("entries").map { _1.fetch("name") }
    assert_equal [0, 1, 2], data_types.fetch("entries").map { _1.fetch("code") }
    assert_equal [3, 4, 5], data_types.fetch("entries").map { _1.dig("citation", "line") }
    assert_equal 2, data_types.dig("citation", "line")
    assert_equal({ "shift" => 0, "init" => 0, "delta" => 1 }, data_types.fetch("assignment").except("citation"))
    assert_equal 21, data_types.dig("assignment", "citation", "line")
  end

  def test_assignment_init_delta_and_shift_give_code_and_value
    assert_equal [[1, 1], [3, 3]], entries("header_types").map { _1.values_at("code", "value") }
    assert_equal [[0, 0], [1, 1 << 10]], entries("array_types").map { _1.values_at("code", "value") }
    assert_equal [0, 1], entries("cdr_codes").map { _1.fetch("value") }
  end

  def test_citations_carry_the_file_and_its_digest
    citation = entries("data_types").first.fetch("citation")
    assert_equal({ "file" => "sys/cold/mini.lisp", "line" => 3, "sha256" => Digest::SHA256.hexdigest(MINI) }, citation)
  end

  def test_double_percent_names_are_decoded_as_byte_specifiers
    tag, sign, pointer, limit = entries("q_fields")
    assert_equal({ "name" => "%%Q-TAG", "value" => 0o1702, "position" => 15, "size" => 2 }, tag.except("citation"))
    assert_equal [14, 1], sign.values_at("position", "size")
    assert_equal [0, 15], pointer.values_at("position", "size")
    assert_equal({ "name" => "%Q-LIMIT", "value" => 0o77 }, limit.except("citation"))
  end

  def test_misc_values_keep_their_read_value
    assert_equal [16, -4], entries("array_misc").map { _1.fetch("value") }
  end

  def test_array_alists_map_types_to_values_or_null
    assert_equal [["ART-A", 2], ["ART-B", -2]], entries("array_elements_per_q").map { _1.values_at("name", "value") }
    assert_equal [["ART-A", 16], ["ART-B", nil]], entries("array_bits_per_element").map { _1.values_at("name", "value") }
  end

  def test_fixnum_range_is_derived_from_the_pointer_field
    fixnum = table.fetch("fixnum")
    assert_equal ["derived", 15, -(1 << 14), (1 << 14) - 1], fixnum.values_at("status", "bits", "min", "max")
    assert_equal [["%%Q-POINTER", 10], ["%%Q-BOXED-SIGN-BIT", 9]],
                 fixnum.fetch("derived_from").map { [_1.fetch("name"), _1.dig("citation", "line")] }
    assert_match(/\AE1: /, fixnum.fetch("confirm"))
  end

  def test_fixnum_needs_the_sign_bit_on_top_of_the_pointer
    refuse(MINI.sub("%%Q-BOXED-SIGN-BIT 1601", "%%Q-BOXED-SIGN-BIT 1501"), /not the top bit/)
    refuse(MINI.sub("%%Q-BOXED-SIGN-BIT 1601", "%%Q-OTHER 1601"), /%%Q-BOXED-SIGN-BIT is not defined/)
  end

  def test_missing_or_repeated_definitions_are_refused
    refuse(MINI.sub("Q-CDR-CODES '", "Q-CDR-KODES '"), /0 DEFCONST forms for Q-CDR-CODES/)
    refuse("#{MINI}(DEFCONST ARRAY-TYPES '(ART-C))\n", /2 DEFCONST forms for ARRAY-TYPES/)
    refuse(MINI.sub("(SI::ASSIGN-VALUES Q-CDR-CODES)", ""), /0 ASSIGN-VALUES forms for Q-CDR-CODES/)
  end

  def test_definitions_under_a_conditional_count_as_duplicates
    refuse("#{MINI}#+LAMBDA (SI::ASSIGN-VALUES Q-CDR-CODES 1)\n", /2 ASSIGN-VALUES forms for Q-CDR-CODES/)
    refuse("#{MINI}#+LAMBDA (DEFCONST Q-CDR-CODES '(CDR-Z))\n", /2 DEFCONST forms for Q-CDR-CODES/)
  end

  def test_a_lone_definition_that_is_conditional_or_data_is_refused
    without = MINI.sub("(DEFCONST Q-CDR-CODES '(CDR-X CDR-Y))", "")
    refuse("#{without}#-LAMBDA (DEFCONST Q-CDR-CODES '(CDR-X))\n", /DEFCONST for Q-CDR-CODES is conditional, quoted or nested/)
    refuse("#{without}(DEFCONST Z '((DEFCONST Q-CDR-CODES '(CDR-X))))\n", /is conditional, quoted or nested/)
    refuse("#{without}(PROGN (DEFCONST Q-CDR-CODES '(CDR-X)))\n", /is conditional, quoted or nested/)
    template = MINI.sub("(SI::ASSIGN-VALUES Q-CDR-CODES)", "`(SI::ASSIGN-VALUES Q-CDR-CODES)")
    refuse(template, /ASSIGN-VALUES for Q-CDR-CODES is conditional, quoted or nested/)
  end

  def test_enumeration_values_must_stay_fixnums
    refuse(MINI.sub("ARRAY-TYPES 10.)", "ARRAY-TYPES 14.)"), /ARRAY-TYPES: 1 shifted by 14 is not a fixnum/)
    refuse(MINI.sub("Q-HEADER-TYPES 0 1 2", "Q-HEADER-TYPES 1 -1 1"), /Q-HEADER-TYPES: -1 shifted by 1 is not a fixnum/)
  end

  def test_assign_values_init_delta_needs_all_three_arguments
    refuse(MINI.sub("Q-HEADER-TYPES 0 1 2", "Q-HEADER-TYPES 0 1"), /unexpected ASSIGN-VALUES arguments/)
  end

  def test_malformed_lists_are_refused
    refuse(MINI.sub("DTP-B", "7"), /Q-DATA-TYPES: expected a symbol/)
    refuse(MINI.sub(" %Q-LIMIT 77", " %Q-LIMIT"), /Q-FIELD-VALUES has an odd length/)
    refuse(MINI.sub("%%Q-TAG 1702", "%%Q-TAG FOO"), /Q-FIELD-VALUES: expected an integer/)
    refuse(MINI.sub("%%HEADER-REST-FIELD 0010", "%%HEADER-REST-FIELD 10000"), /byte specifier 4096 out of range/)
    refuse(MINI.sub("(ART-B . -2)", "(ART-Z . -2)"), /unknown array type ART-Z/)
    refuse(MINI.sub("(ART-B . -2)", "(ART-B -2)"), /entry is not \(name \. value\)/)
    refuse(MINI.sub("'(CDR-X CDR-Y)", "(LIST CDR-X)"), /Q-CDR-CODES is not a quoted proper list/)
    refuse(MINI.sub("ARRAY-TYPES 10.)", "ARRAY-TYPES 10. 0 1 2)"), /unexpected ASSIGN-VALUES arguments/)
  end

  # The text profiles/100/extract writes as strata/word.dl, from the
  # miniature, and its rows as Strata reads them.
  PROGRAM = LM::Word.program(File.expand_path("../../profiles/100", __dir__))

  def facts
    archive = Data.define(:name, :sha256).new(name: "a.tar.gz", sha256: "0" * 64)
    P::Facts.write(table: "word", archive:, files: { "sys/cold/mini.lisp" => Digest::SHA256.hexdigest(MINI) },
                   schema: LM::StrataTable.schema(PROGRAM), sections: P::Word.facts(table), about: LM::Word::ABOUT,
                   syntax: P::Facts::STRATA)
  end

  def rows(relation, text = facts) = PROGRAM.database(text:).rows(relation).map(&:to_h)

  def test_facts_name_the_archive_and_the_cited_file_and_write_deterministically
    text = facts
    assert_equal [{ name: "a.tar.gz", sha256: "0" * 64 }], rows(:extracted_from, text)
    assert_equal [{ file: "sys/cold/mini.lisp", sha256: Digest::SHA256.hexdigest(MINI) }], rows(:cited_file, text)
    assert_equal text, facts
    assert text.ascii_only?
  end

  def test_facts_give_each_list_a_section_in_order
    assert_equal P::Word::ORDER, facts.scan(/^# ([a-z_]+): /).flatten
  end

  def test_facts_state_codes_byte_specifiers_and_the_fixnum_with_their_citations
    text = facts
    assert_includes rows(:enumerated, text), { id: :word_code_dtp_b, list: :word_data_types, name: "DTP-B", code: 1 }
    assert_includes rows(:cite_line, text), { fact: :word_code_dtp_b, file: "sys/cold/mini.lisp", line: 4 }
    assert_includes rows(:named_value, text),
                    { id: :word_field_q_tag, list: :word_q_fields, ordinal: 0, name: "%%Q-TAG", value: 0o1702 }
    assert_includes text, %(name: "%%Q-TAG", value: 0o1702)
    assert_equal [{ id: :word_fixnum, bits: 15, min: -16_384, max: 16_383 }], rows(:fixnum, text)
    assert_equal [{ fact: :word_fixnum, status: :derived }], rows(:status, text)
  end

  # The layout is the project's own (LM::JsonText), not the json gem's
  # pretty printer, whose empty-container layout varies by version.
  def test_dump_writes_empty_containers_on_one_line
    assert_equal "{\n  \"a\": [],\n  \"b\": {},\n  \"c\": [\n    1\n  ]\n}\n", P.dump({ "a" => [], "b" => {}, "c" => [1] })
  end
end
