# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/fef"

# Runs the fef extractor on invented miniatures of the four files it reads:
# the list, function and label names are the ones the extractor looks for or
# made up, the contents are made up to exercise each rule.
class TestProfileFef < Minitest::Test
  P = LM::Profile
  F = LM::Profile::Fef
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFCONST Q-FIELD-VALUES '(%%Q-POINTER 0024 %%Q-LO 0012 %%Q-HI 1212 %Q-ODD 5))
    (DEFCONST FEFH-CONSTANT-VALUES '(
      %FEFH-PC 7777
      %FEFH-FLAG 1_13.
      %%FEFH-PC 0014
      %%FEFH-PC-IN-WORDS 0113
      %%FEFH-FLAG 1501
      %%FEFH-FAST-ARG 1401))
    (DEFCONST UNRELATED-VALUES '(%%FEFH-QUICK 2002))
    (DEFCONST FEFHI-INDEXES '(
      %FEFHI-IPC
      %FEFHI-STORAGE-LENGTH
      %FEFHI-FAST-ARG-OPT
      %FEFHI-MISC
      %FEFHI-TAIL))
    (DEFCONST IFEFOFF (1- (LENGTH FEFHI-INDEXES)))
    (DEFCONST %FEF-HEADER-LENGTH IFEFOFF)
    (DEFCONST FEFHI-VALUES '(%%FEFHI-FSO-MIN-ARGS 0505 %%FEFHI-FSO-MAX-ARGS 0005 %%FEFHI-MS-OTHER 0010))
    (DEFCONST NUMERIC-ARG-DESC-INFO '(
      %ARG-DESC-SOME-BIT 4000
      %%ARG-DESC-SOME-BIT 1301
      %%ARG-DESC-MIN-ARGS 0505
      %%ARG-DESC-MAX-ARGS 0005))
    (DEFCONST ARG-DESC-FIELD-VALUES '(
      %FEF-ARG-SYNTAX 70
      %%FEF-NAME-PRESENT 1701
      %%FEF-SPECIALNESS 1502
      %%FEF-FUNCTIONAL 1401
      %%FEF-DES-DT 1003
      %%FEF-QUOTE-STATUS 0602
      %%FEF-ARG-SYNTAX 0303
      %%FEF-INIT-OPTION 0003))
    (DEFCONST FEF-NAME-PRESENT '(NAME-ABSENT NAME-HERE))
    (DEFCONST FEF-SPECIALNESS '(SP-A SP-B SP-C))
    (DEFCONST FEF-FUNCTIONAL '(FN-A FN-B))
    (DEFCONST FEF-DES-DT '(DT-A DT-B))
    (DEFCONST FEF-QUOTE-STATUS '(QS-A QS-B))
    (DEFCONST FEF-ARG-SYNTAX '(SYN-A SYN-B SYN-C))
    (DEFCONST FEF-INIT-OPTION '(INI-A INI-B))
    (DEFUN NUMBER-THEM ()
      (SI::ASSIGN-VALUES FEFHI-INDEXES 0)
      (SI::ASSIGN-VALUES FEF-NAME-PRESENT 17)
      (SI::ASSIGN-VALUES FEF-SPECIALNESS 15)
      (SI::ASSIGN-VALUES FEF-FUNCTIONAL 14)
      (SI::ASSIGN-VALUES FEF-DES-DT 10)
      (SI::ASSIGN-VALUES FEF-QUOTE-STATUS 6)
      (SI::ASSIGN-VALUES FEF-ARG-SYNTAX 3)
      (SI::ASSIGN-VALUES FEF-INIT-OPTION))
  LISP

  ACCESSORS = <<~LISP
    ;;; -*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFMACRO DEFINE-OFFSET-BYTE-MACROS (BASE &REST LISTS) (LIST BASE LISTS))
    (DEFINE-OFFSET-BYTE-MACROS FEF
     ((FEF-INITIAL-PC %%FEFH-PC) (FEF-FLAG-P %%FEFH-FLAG))
     ((FEF-LENGTH %%Q-POINTER))
     ()
     ((FEF-OTHER %%FEFHI-MS-OTHER) (FEF-MISSING %%FEFHI-NOWHERE)))
  LISP

  LOADER = <<~LISP
    ;;; -*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFSUBST FEF-INSTRUCTION (F HW)
      "Made up."
      (%P-LDB-OFFSET (IF (ZEROP (LOGAND 1 HW)) %%Q-LO %%Q-HI) F (TRUNCATE HW 2)))
    (DEFUN FEF-LIMIT-PC (OBJ &AUX END)
      (SETQ END (* 2 (FEF-LENGTH OBJ)))
      (IF (ZEROP (FEF-INSTRUCTION OBJ (1- END))) (1- END) END))
  LISP

  MICROCODE = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ UC-MINI '(
    	((M-9) (LISP-BYTE %%FEFH-FLAG) M-8)
    ENTRY-ONE
    	((M-1) (LISP-BYTE %%FEFH-PC) M-2)
    	(JUMP-IF-BIT-SET (LISP-BYTE %%FEFH-FAST-ARG) M-2 ENTRY-TWO)
    	((VMA) ADD M-3 (A-CONSTANT (EVAL %FEFHI-FAST-ARG-OPT)))
    	(JUMP-IF-BIT-SET (LISP-BYTE %%ARG-DESC-SOME-BIT) MD ENTRY-TWO)
    ENTRY-TWO
    	((M-4) (LISP-BYTE %%NOT-OURS) M-5)
    #+LAMBDA ((M-4) (LISP-BYTE %%FEF-DES-DT) M-5)
    	((M-6) (BYTE-MASK %%FEF-ARG-SYNTAX))
    	((M-7) (A-CONSTANT (BYTE-VALUE %%FEF-ARG-SYNTAX SYN-B)))
    ))
  LISP

  def member(path, text) = Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text))

  def table(constants: CONSTANTS, accessors: ACCESSORS, loader: LOADER, microcode: MICROCODE)
    texts = { F::CONSTANTS => constants, F::ACCESSORS => accessors, F::LOADER => loader, F::MICROCODE => microcode }
    F.extract(*F::SOURCES.map { |path, options| P.read(member(path, texts.fetch(path)), **options) })
  end

  def entries(section, **texts) = table(**texts).fetch(section).fetch("entries")

  def named(section, name, **texts) = entries(section, **texts).find { _1.fetch("name") == name }

  def refuse(pattern, **texts)
    error = assert_raises(P::ExtractError) { table(**texts) }
    assert_match pattern, error.message
  end

  def test_sections_come_in_a_fixed_order
    assert_equal F::ORDER, table.keys
  end

  def test_header_words_are_numbered_and_the_header_length_is_their_count_less_one
    words = entries("header_words")
    assert_equal %w[%FEFHI-IPC %FEFHI-STORAGE-LENGTH %FEFHI-FAST-ARG-OPT %FEFHI-MISC %FEFHI-TAIL],
                 words.map { _1.fetch("name") }
    assert_equal [0, 1, 2, 3, 4], words.map { _1.fetch("code") }
    length = table.fetch("header_length")
    assert_equal ["derived", 4], length.values_at("status", "words")
    assert_equal [17, 18, 11], length.fetch("derived_from").map { _1.dig("citation", "line") }
  end

  def test_header_words_numbered_other_than_by_position_are_refused
    refuse(/FEFHI-INDEXES is not numbered 0, 1, 2, .../,
           constants: CONSTANTS.sub("ASSIGN-VALUES FEFHI-INDEXES 0)", "ASSIGN-VALUES FEFHI-INDEXES 2)"))
    refuse(/FEFHI-INDEXES is not numbered 0, 1, 2, .../,
           constants: CONSTANTS.sub("ASSIGN-VALUES FEFHI-INDEXES 0)", "ASSIGN-VALUES FEFHI-INDEXES 0 1)"))
  end

  def test_other_header_length_forms_are_refused
    refuse(/IFEFOFF is not \(1- \(LENGTH FEFHI-INDEXES\)\)/,
           constants: CONSTANTS.sub("(1- (LENGTH FEFHI-INDEXES))", "(LENGTH FEFHI-INDEXES)"))
    refuse(/%FEF-HEADER-LENGTH is not IFEFOFF/, constants: CONSTANTS.sub("%FEF-HEADER-LENGTH IFEFOFF", "%FEF-HEADER-LENGTH 6"))
  end

  def test_a_mask_beside_its_byte_specifier_is_checked_against_the_field
    assert_equal "%%FEFH-PC", named("header_fields", "%FEFH-PC").fetch("mask_of")
    assert_equal "%%FEFH-FLAG", named("header_fields", "%FEFH-FLAG").fetch("mask_of")
    assert_equal "%%ARG-DESC-SOME-BIT", named("argument_descriptor", "%ARG-DESC-SOME-BIT").fetch("mask_of")
    assert_equal %w[name value position size citation], named("header_fields", "%%FEFH-PC").keys
    wrong = named("adl_fields", "%FEF-ARG-SYNTAX", constants: CONSTANTS.sub("%FEF-ARG-SYNTAX 70", "%FEF-ARG-SYNTAX 60"))
    assert_equal "unverified", wrong.fetch("status")
    assert_equal [{ "name" => "%%FEF-ARG-SYNTAX", "line" => 32 }], wrong.fetch("conflicts_with")
    refute wrong.key?("mask_of")
  end

  def test_adl_values_name_their_field_and_are_codes_in_place
    syntax = table.fetch("adl_arg_syntax")
    assert_equal %w[FEF-ARG-SYNTAX %%FEF-ARG-SYNTAX], syntax.values_at("list", "field")
    assert_equal [[0, 0], [1, 8], [2, 16]], syntax.fetch("entries").map { _1.values_at("code", "value") }
    refute syntax.key?("status")
    assert_equal [[0, 0], [1, 1]], entries("adl_init_options").map { _1.values_at("code", "value") }
    assert_equal [1 << 13, 2 << 13], entries("adl_specialness").drop(1).map { _1.fetch("value") }
  end

  def test_adl_values_shifted_off_their_field_are_unverified
    shifted = table(constants: CONSTANTS.sub("FEF-DES-DT 10)", "FEF-DES-DT 11)")).fetch("adl_data_types")
    assert_equal "unverified", shifted.fetch("status")
    assert_equal [{ "name" => "%%FEF-DES-DT", "line" => 30 }], shifted.fetch("conflicts_with")
  end

  def test_adl_values_that_do_not_fit_their_field_or_lack_one_are_refused
    refuse(/FEF-FUNCTIONAL: codes are not distinct values of the 1-bit field %%FEF-FUNCTIONAL/,
           constants: CONSTANTS.sub("'(FN-A FN-B)", "'(FN-A FN-B FN-C)"))
    refuse(/%%FEF-QUOTE-STATUS is not in ARG-DESC-FIELD-VALUES/,
           constants: CONSTANTS.sub("%%FEF-QUOTE-STATUS 0602", "%%FEF-QUOTED 0602"))
    refuse(/FEF-INIT-OPTION: shift 32 is outside 0..31/,
           constants: CONSTANTS.sub("(SI::ASSIGN-VALUES FEF-INIT-OPTION)", "(SI::ASSIGN-VALUES FEF-INIT-OPTION 40)"))
    refuse(/FEF-INIT-OPTION: shift -1 is outside 0..31/,
           constants: CONSTANTS.sub("(SI::ASSIGN-VALUES FEF-INIT-OPTION)", "(SI::ASSIGN-VALUES FEF-INIT-OPTION -1)"))
  end

  def test_accessors_give_the_header_word_and_field_layout
    rows = entries("accessors").map { _1.values_at("name", "word", "word_name", "field", "position", "size") }
    assert_equal [["FEF-INITIAL-PC", 0, "%FEFHI-IPC", "%%FEFH-PC", 0, 12],
                  ["FEF-FLAG-P", 0, "%FEFHI-IPC", "%%FEFH-FLAG", 13, 1],
                  ["FEF-LENGTH", 1, "%FEFHI-STORAGE-LENGTH", "%%Q-POINTER", 0, 20],
                  ["FEF-OTHER", 3, "%FEFHI-MISC", "%%FEFHI-MS-OTHER", 0, 8],
                  ["FEF-MISSING", 3, "%FEFHI-MISC", "%%FEFHI-NOWHERE", nil, nil]], rows
    assert_equal [4, 4, 5, 7, 7], entries("accessors").map { _1.dig("citation", "line") }
  end

  def test_an_accessor_of_an_undefined_field_is_unverified
    missing = named("accessors", "FEF-MISSING")
    assert_equal "unverified", missing.fetch("status")
    assert_match(/%%FEFHI-NOWHERE is not defined in sys\/cold\/qcom.lisp/, missing.fetch("confirm"))
  end

  def test_malformed_accessor_forms_are_refused
    refuse(/FEF word 5 is not in FEFHI-INDEXES/, accessors: ACCESSORS.sub("%%FEFHI-NOWHERE)))", "%%FEFHI-NOWHERE)) () ())"))
    refuse(/entry is not \(name field\)/, accessors: ACCESSORS.sub("(FEF-LENGTH %%Q-POINTER)", "(FEF-LENGTH)"))
    refuse(/word is not a list/, accessors: ACCESSORS.sub("\n ()\n", "\n FOO\n"))
    refuse(/0 DEFMACRO forms for DEFINE-OFFSET-BYTE-MACROS/, accessors: ACCESSORS.sub("(DEFMACRO", "(DEFUN"))
    refuse(/DEFINE-OFFSET-BYTE-MACROS FEF is a dotted list/,
           accessors: ACCESSORS.sub("%%FEFHI-NOWHERE)))", "%%FEFHI-NOWHERE)) . FOO)"))
    refuse(/DEFINE-OFFSET-BYTE-MACROS FEF defines FEF-LENGTH twice/,
           accessors: ACCESSORS.sub("(FEF-OTHER %%FEFHI-MS-OTHER)", "(FEF-LENGTH %%FEFHI-MS-OTHER)"))
  end

  def test_start_pc_is_the_initial_pc_field_with_its_word_form
    start = table.fetch("start_pc")
    assert_equal ["derived", 0, "%FEFHI-IPC", "%%FEFH-PC", 0, 12, "%%FEFH-PC-IN-WORDS"],
                 start.values_at("status", "word", "word_name", "field", "position", "size", "in_words_field")
    assert_equal [%w[FEF-INITIAL-PC sys/sys2/sgdefs.lisp], %w[%%FEFH-PC-IN-WORDS sys/cold/qcom.lisp],
                  %w[%%FEFH-PC sys/ucadr/uc-call-return.lisp]],
                 start.fetch("derived_from").map { [_1.fetch("name"), _1.dig("citation", "file")] }
  end

  def test_start_pc_without_its_accessor_or_word_form_is_refused
    refuse(/no accessor FEF-INITIAL-PC/, accessors: ACCESSORS.sub("FEF-INITIAL-PC", "FEF-START"))
    refuse(/%%FEFH-PC-IN-WORDS is not %%FEFH-PC without its low bit/,
           constants: CONSTANTS.sub("%%FEFH-PC-IN-WORDS 0113", "%%FEFH-PC-IN-WORDS 0114"))
  end

  def test_instruction_fetch_names_the_halfword_fields
    fetch = table.fetch("instruction_fetch")
    assert_equal({ "name" => "%%Q-LO", "position" => 0, "size" => 10 }, fetch.fetch("even_pc"))
    assert_equal({ "name" => "%%Q-HI", "position" => 10, "size" => 10 }, fetch.fetch("odd_pc"))
    assert_equal [2, 2], [fetch.fetch("halfwords_per_word"), fetch.dig("citation", "line")]
  end

  def test_other_fetch_forms_are_refused
    refuse(/FEF-INSTRUCTION is not the expected halfword fetch/, loader: LOADER.sub("(LOGAND 1 HW)", "(LOGAND 1 F)"))
    refuse(/FEF-INSTRUCTION is not the expected halfword fetch/, loader: LOADER.sub("(TRUNCATE HW 2)", "(TRUNCATE HW 4)"))
    refuse(/%Q-ODD is not a field of Q-FIELD-VALUES/, loader: LOADER.sub("%%Q-HI) F", "%Q-ODD) F"))
  end

  def test_limit_pc_names_the_length_accessor
    limit = table.fetch("limit_pc")
    assert_equal({ "name" => "FEF-LENGTH", "word" => 1, "word_name" => "%FEFHI-STORAGE-LENGTH", "field" => "%%Q-POINTER" },
                 limit.fetch("length"))
    assert_equal [2, 5], [limit.fetch("halfwords_per_word"), limit.dig("citation", "line")]
  end

  def test_other_limit_forms_are_refused
    refuse(/FEF-LIMIT-PC is not the expected limit rule/, loader: LOADER.sub("(1- END))) (1- END) END)", "END)) END END)"))
    refuse(/FEF-LIMIT-PC is not the expected limit rule/, loader: LOADER.sub("(OBJ &AUX END)", "(OBJ END)"))
    refuse(/FEF-LIMIT-PC is not the expected limit rule/, loader: LOADER.sub("(* 2 (FEF-LENGTH", "(* 7 (FEF-LENGTH"))
    refuse(/FEF-SIZE is not a FEF accessor/, loader: LOADER.sub("(FEF-LENGTH OBJ)", "(FEF-SIZE OBJ)"))
  end

  def test_fast_argument_option_is_an_argument_descriptor_when_the_fields_agree
    fast = table.fetch("fast_argument_option")
    assert_equal ["derived", 2, "%FEFHI-FAST-ARG-OPT", "NUMERIC-ARG-DESC-INFO", "%%FEFH-FAST-ARG"],
                 fast.values_at("status", "word", "word_name", "format", "flag")
    assert_equal [%w[%%FEFH-FAST-ARG ENTRY-ONE], %w[%FEFHI-FAST-ARG-OPT ENTRY-ONE], %w[%%ARG-DESC-SOME-BIT ENTRY-ONE]],
                 fast.fetch("derived_from").last(3).map { _1.values_at("name", "label") }
    disagree = table(constants: CONSTANTS.sub("%%ARG-DESC-MIN-ARGS 0505", "%%ARG-DESC-MIN-ARGS 0605"))
    assert_equal "unverified", disagree.dig("fast_argument_option", "status")
  end

  def test_fast_argument_option_needs_its_microcode_reads
    refuse(/%%FEFH-FAST-ARG is never used/, microcode: MICROCODE.sub("(LISP-BYTE %%FEFH-FAST-ARG)", "(LISP-BYTE %%ELSE)"))
  end

  def test_microcode_references_carry_their_label_and_skip_dropped_items_and_foreign_names
    rows = entries("microcode_references").map { [*_1.values_at("name", "label"), _1.dig("citation", "line")] }
    assert_equal [["%%FEFH-FLAG", nil, 3], ["%%FEFH-PC", "ENTRY-ONE", 5], ["%%FEFH-FAST-ARG", "ENTRY-ONE", 6],
                  ["%FEFHI-FAST-ARG-OPT", "ENTRY-ONE", 7], ["%%ARG-DESC-SOME-BIT", "ENTRY-ONE", 8],
                  ["%%FEF-ARG-SYNTAX", "ENTRY-TWO", 12], ["%%FEF-ARG-SYNTAX", "ENTRY-TWO", 13],
                  ["SYN-B", "ENTRY-TWO", 13]], rows
  end

  def test_a_microcode_reference_under_a_quote_or_inner_conditional_is_refused
    refuse(/%%FEFH-PC is under a conditional or quote/,
           microcode: MICROCODE.sub("((M-1) (LISP-BYTE %%FEFH-PC) M-2)", "((M-1) '(LISP-BYTE %%FEFH-PC) M-2)"))
    refuse(/%%FEFH-PC is under a conditional or quote/,
           microcode: MICROCODE.sub("((M-1) (LISP-BYTE %%FEFH-PC) M-2)", "((M-1) #+CADR (LISP-BYTE %%FEFH-PC) M-2)"))
  end
end
