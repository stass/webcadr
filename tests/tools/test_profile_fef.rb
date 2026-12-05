# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/fef"
require_relative "../../tools/lib/lm/profile/fef_facts"

# Runs the fef extractor on invented miniatures of the files it reads:
# the list, function and label names are the ones the extractor looks for or
# made up, the contents are made up to exercise each rule.
class TestProfileFef < Minitest::Test
  P = LM::Profile
  F = LM::Profile::Fef
  Member = Data.define(:path, :bytes, :sha256)
  ARCHIVE = Data.define(:name, :sha256).new(name: "a.tar.gz", sha256: "0" * 64)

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
    (DEFCONST FEFHI-VALUES '(%%FEFHI-FSO-MIN-ARGS 0505 %%FEFHI-FSO-MAX-ARGS 0005 %%FEFHI-MS-OTHER 0010
      %%FEFHI-MS-ARG-DESC-ORG 1006 %%FEFHI-MS-BIND-DESC-LENGTH 1606))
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
      %%FEF-INIT-OPTION 0002))
    (DEFCONST FEF-NAME-PRESENT '(NAME-ABSENT NAME-HERE))
    (DEFCONST FEF-SPECIALNESS '(SP-A SP-B SP-C))
    (DEFCONST FEF-FUNCTIONAL '(FN-A FN-B))
    (DEFCONST FEF-DES-DT '(DT-A DT-B))
    (DEFCONST FEF-QUOTE-STATUS '(QS-A QS-B))
    (DEFCONST FEF-ARG-SYNTAX '(SYN-A SYN-B SYN-C))
    (DEFCONST FEF-INIT-OPTION '(INI-A FEF-INI-OPT-SA INI-C))
    (DEFCONST Q-HEADER-TYPES '(HT-NONE HT-FEF %HT-FAST-FEF-ONE %HT-FAST-FEF-TWO))
    (DEFCONST FAST-FEFH-CONSTANT-VALUES '(%%FEFH-FAST-A 2002 %%FEFH-FAST-B 2201))
    (DEFUN NUMBER-THEM ()
      (SI::ASSIGN-VALUES FEFHI-INDEXES 0)
      (SI::ASSIGN-VALUES Q-HEADER-TYPES 0)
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
    ENTRY-THREE
    	(DISPATCH (LISP-BYTE %%FEF-INIT-OPTION) M-6 QBOPTT)
    	(DISPATCH-XCT-NEXT (LISP-BYTE %%FEF-ARG-SYNTAX) MD QBDT2)
    ENTRY-FOUR
    	(DISPATCH-XCT-NEXT (LISP-BYTE %%FEF-ARG-SYNTAX) M-6 QBDT2)
    	(DISPATCH (LISP-BYTE %%FEF-INIT-OPTION) M-7 QBOPNP)
    	(DISPATCH (LISP-BYTE %%FEF-ARG-SYNTAX) MD QREDT1)
    ENTRY-FIVE
    	((VMA-START-READ) ADD M-3 (A-CONSTANT (EVAL %FEFHI-MISC)))
    	((M-1) (LISP-BYTE %%FEFHI-MS-ARG-DESC-ORG) MD)
    	((M-2) ADD M-3 M-1)
    	((M-4) (LISP-BYTE %%FEFHI-MS-BIND-DESC-LENGTH) MD)
    ENTRY-SIX
    	((VMA-START-READ) M-2)
    	(CHECK-PAGE-READ)
    	((M-4) SUB M-4 (A-CONSTANT 1))
    	(JUMP ENTRY-SIX)
    ))
  LISP

  PARAMETERS = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ UC-MINI-TABLES '(
    (START-DISPATCH 2 INHIBIT-XCT-NEXT-BIT)
    QBOPTT	(LATER-A) (LATER-B R-BIT) (LATER-C) (P-BIT ILLOP)
    (END-DISPATCH)
    (START-DISPATCH 3)
    QREDT1	(GOT-A) (GOT-B) (GOT-C) (GOT-D) (GOT-D) (GOT-D) (GOT-D) (GOT-D)
    (END-DISPATCH)
    (START-DISPATCH 2 0)
    QBOPNP	(SKIP-A) (SKIP-B) (SKIP-A) (SKIP-A)
    (END-DISPATCH)
    (START-DISPATCH 3 0)
    QBDT2	(MISS-A) (MISS-B) (MISS-C) (P-BIT MISS-D) (MISS-D) (MISS-D) (MISS-D) (P-BIT ILLOP)
    (END-DISPATCH)
    ))
  LISP

  ASSEMBLER = <<~LISP
    ;;; -*- Mode:LISP; Package:COMPILER; Base:8 -*-
    (DEFUN LAP-ARGP (HOME)
      (MEMQ (VAR-KIND HOME) '(SYN-C SYN-A)))
    (DEFUN QLP-A-D-L (WHERE)
      (DOLIST (V WHERE) (SETQ TALLY (1+ TALLY)) (PRINT (LAP-ARGP V))))
    (DEFUN LAP-MFEF (WD)
      (PRINT (LIST 'HEADER-TYPE-FEF WD))
      (DPB HOW-MANY %%FEFHI-MS-BIND-DESC-LENGTH (DPB (QLEVAL 'WHERE-IT-STARTS 'T) %%FEFHI-MS-ARG-DESC-ORG 0)))
    (DEFUN QLP2-Q (WD)
      (CASE (CAR WD) (QTAG (DEFINE-IT (CADR WD) (TRUNCATE SPOT 2)))))
    (DEFUN START-PASS ()
      (SETQ HOW-MANY (OR TALLY 0)))
  LISP

  COMPILER = <<~LISP
    ;;; -*- Mode:LISP; Package:COMPILER; Base:8 -*-
    (DEFUN QCOMPILE0 (X Y)
      (OUTF `(MFEF ,X))
      (OUTF `(QTAG WHERE-IT-STARTS)) (OUTF `(PARAM FOO 3))
      (OUTF `(A-D-L))
      (IF X (OUTF `(SELF-FLAVOR . ,X)))
      (LET ((Z 1))
        (OUTF `(S-V-BLOCK))
        (OUTF `(QTAG QUOTE-BASE)))
      (AND Y (OUTF `(DEBUG-INFO ,Y)))
      (UNLESS Y (OUTF `(VARIABLES-USED-IN-LEXICAL-CLOSURES . ,X)))
      (OUTF `PROGSA)
      (OUTF `(ENDLIST)))
    (DEFUN VAR-COMPUTE-INIT (K J)
      (IF (MEMQ J '(SOMETHING ELSE)) (PRINT K))
      (OR (MEMQ K '(SYN-B SYN-A)) (PRINT J)))
  LISP

  DISASSEMBLER = <<~LISP
    ;;; -*- Mode:LISP; Package:COMPILER; Base:8 -*-
    (DEFUN DISASSEMBLE-ARG-NAME (OBJ K)
      (LET ((W (CAR OBJ)))
        (WHEN (= 1 (LDB %%FEF-NAME-PRESENT W)) (SETQ OBJ (CDR OBJ)))
        (SELECT (MASK-FIELD %%FEF-INIT-OPTION W)
          ((INI-C FEF-INI-OPT-SA) (SETQ OBJ (CDR OBJ))))
        (LIST K OBJ)))
  LISP

  DESCRIBER = <<~LISP
    ;;; -*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8 -*-
    (DEFUN DESCRIBE-FEF-ADL (OBJ)
      (PRINT (LOGAND (CAR OBJ) %FEF-NAME-PRESENT))
      (CASE (CAR OBJ)
        (INI-C (POP OBJ))
        ((INI-A) (PRINT 1))
        (FEF-INI-OPT-SA (PRINT 2) (POP OBJ))))
    (DEFUN DESCRIBE-FEF (THING)
      (PRINT (%P-CONTENTS-OFFSET THING (1- (%P-LDB-OFFSET %%FEFHI-MS-ARG-DESC-ORG THING %FEFHI-MISC)))))
  LISP

  STORAGE = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ UC-MINI-STORAGE '(
    SIZE-IT
    	(DISPATCH (LISP-BYTE %%HEADER-TYPE-FIELD) MD D-FSHSH)
    INFO-IT
    	(DISPATCH-XCT-NEXT (LISP-BYTE %%HEADER-TYPE-FIELD) MD D-SINFSH)
    (START-DISPATCH 2 INHIBIT-XCT-NEXT-BIT)
    D-FSHSH	(P-BIT ILLOP) (SIZE-FEF) (P-BIT ILLOP) (P-BIT ILLOP)
    (END-DISPATCH)
    (START-DISPATCH 2)
    D-SINFSH (P-BIT ILLOP) (INFO-FEF) (P-BIT ILLOP) (P-BIT ILLOP)
    (END-DISPATCH)
    ))
  LISP

  def member(path, text) = Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text))

  def table(constants: CONSTANTS, accessors: ACCESSORS, loader: LOADER, microcode: MICROCODE, parameters: PARAMETERS,
            assembler: ASSEMBLER, compiler: COMPILER, disassembler: DISASSEMBLER, describer: DESCRIBER, storage: STORAGE)
    texts = { F::CONSTANTS => constants, F::ACCESSORS => accessors, F::LOADER => loader, F::MICROCODE => microcode,
              F::PARAMETERS => parameters, F::ASSEMBLER => assembler, F::COMPILER => compiler,
              F::DISASSEMBLER => disassembler, F::DESCRIBER => describer, F::STORAGE => storage }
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
    assert_equal [{ "name" => "%%FEF-ARG-SYNTAX", "line" => 33 }], wrong.fetch("conflicts_with")
    refute wrong.key?("mask_of")
  end

  def test_adl_values_name_their_field_and_are_codes_in_place
    syntax = table.fetch("adl_arg_syntax")
    assert_equal %w[FEF-ARG-SYNTAX %%FEF-ARG-SYNTAX], syntax.values_at("list", "field")
    assert_equal [[0, 0], [1, 8], [2, 16]], syntax.fetch("entries").map { _1.values_at("code", "value") }
    refute syntax.key?("status")
    assert_equal [[0, 0], [1, 1], [2, 2]], entries("adl_init_options").map { _1.values_at("code", "value") }
    assert_equal [1 << 13, 2 << 13], entries("adl_specialness").drop(1).map { _1.fetch("value") }
  end

  def test_adl_values_shifted_off_their_field_are_unverified
    shifted = table(constants: CONSTANTS.sub("FEF-DES-DT 10)", "FEF-DES-DT 11)")).fetch("adl_data_types")
    assert_equal "unverified", shifted.fetch("status")
    assert_equal [{ "name" => "%%FEF-DES-DT", "line" => 31 }], shifted.fetch("conflicts_with")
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
                  ["SYN-B", "ENTRY-TWO", 13]], rows.first(8)
    assert_equal [["%%FEF-INIT-OPTION", "ENTRY-THREE", 15], ["%%FEF-ARG-SYNTAX", "ENTRY-THREE", 16]], rows[8, 2]
  end

  def test_adl_entry_words_are_a_name_word_then_an_init_word_for_the_walkers_options
    words = table.fetch("adl_entry_words")
    assert_equal ["derived", %w[entry name init]], words.values_at("status", "order")
    assert_equal ["%%FEF-NAME-PRESENT", 1, "NAME-HERE", []],
                 words.fetch("name_word").values_at("field", "code", "value_name", "compiler_mentions")
    init = words.fetch("init_word")
    assert_equal [["SYN-A", 0, 3]],
                 init.fetch("syntaxes").map { [*_1.values_at("name", "code"), _1.dig("citation", "line")] }
    assert_equal [["FEF-INI-OPT-SA", 1], ["INI-C", 2]], init.fetch("options").map { _1.values_at("name", "code") }
    assert_match(/a PC, in halfwords/, init.fetch("options").first.fetch("holds"))
    refute init.fetch("options").last.key?("holds")
    assert_equal [["DISASSEMBLE-ARG-NAME", nil, 5], ["DESCRIBE-FEF-ADL", nil, 4], ["QLP-A-D-L", nil, 4],
                  ["LAP-ARGP", %w[SYN-C SYN-A], 3], ["VAR-COMPUTE-INIT", %w[SYN-B SYN-A], 16]],
                 words.fetch("derived_from").map { [_1.fetch("name"), _1["syntaxes"], _1.dig("citation", "line")] }
  end

  def test_walker_tests_in_quoted_or_conditional_forms_are_not_read
    quoted = DISASSEMBLER.sub("(WHEN (= 1 (LDB %%FEF-NAME-PRESENT W))", "(WHEN '(= 1 (LDB %%FEF-NAME-PRESENT W))")
    refuse(/does not compare %%FEF-NAME-PRESENT with one code/, disassembler: quoted)
    hidden = DESCRIBER.sub("(INI-C (POP OBJ))", "(INI-C #+LAMBDA (POP OBJ))")
    assert_equal "unverified", table(describer: hidden).dig("adl_entry_words", "status")
  end

  def test_adl_entry_words_are_unverified_when_the_walkers_disagree
    words = table(describer: DESCRIBER.sub("(INI-C (POP OBJ))", "(INI-C (PRINT 3))")).fetch("adl_entry_words")
    assert_equal "unverified", words.fetch("status")
    assert_equal [{ "name" => "DESCRIBE-FEF-ADL", "options" => ["FEF-INI-OPT-SA"], "line" => 4 }],
                 words.fetch("conflicts_with")
  end

  def test_a_compiler_naming_the_name_field_is_listed
    mentions = table(compiler: COMPILER.sub("(OUTF `(A-D-L))", "(OUTF `(A-D-L NAME-HERE))"))
               .dig("adl_entry_words", "name_word", "compiler_mentions")
    assert_equal [[F::COMPILER, 5]], mentions.map { _1.values_at("file", "line") }
  end

  def test_unreadable_adl_walkers_and_emitters_are_refused
    refuse(/INI-Z is not an init option/, disassembler: DISASSEMBLER.sub("(INI-C FEF-INI-OPT-SA)", "(INI-Z FEF-INI-OPT-SA)"))
    refuse(/no single one-clause SELECT on %%FEF-INIT-OPTION/,
           disassembler: DISASSEMBLER.sub("(SETQ OBJ (CDR OBJ))))", "(SETQ OBJ (CDR OBJ))) (OTHERWISE NIL))"))
    refuse(/does not compare %%FEF-NAME-PRESENT with one code/, disassembler: DISASSEMBLER.sub("(= 1 ", "(= W "))
    refuse(/NAME-PRESENT code 2 is not in FEF-NAME-PRESENT/, disassembler: DISASSEMBLER.sub("(= 1 ", "(= 2 "))
    refuse(/DESCRIBE-FEF-ADL does not read %%FEF-NAME-PRESENT/, describer: DESCRIBER.sub("%FEF-NAME-PRESENT", "7"))
    refuse(/DESCRIBE-FEF-ADL has no single CASE on init options/, describer: DESCRIBER.sub("(INI-C (POP", "(INI-Q (POP"))
    refuse(/LAP-ARGP is not \(MEMQ \(VAR-KIND var\) '\(...\)\)/, assembler: ASSEMBLER.sub("(VAR-KIND HOME)", "(VAR-KIND X)"))
    refuse(/LAP-ARGP names something not an argument syntax/, assembler: ASSEMBLER.sub("'(SYN-C SYN-A)", "'(SYN-C SYN-Q)"))
    refuse(/QLP-A-D-L does not test LAP-ARGP/, assembler: ASSEMBLER.sub("(LAP-ARGP V)", "'(LAP-ARGP V)"))
    refuse(/VAR-COMPUTE-INIT has no single \(MEMQ var '\(syntax...\)\)/,
           compiler: COMPILER.sub("'(SOMETHING ELSE)", "'(SYN-C)"))
    refuse(/VAR-COMPUTE-INIT has no single \(MEMQ var '\(syntax...\)\)/,
           compiler: COMPILER.sub("'(SYN-B SYN-A)", "'(SYN-B SYN-Q)"))
  end

  def test_adl_dispatch_tables_give_each_field_value_its_handler
    dispatch = table.fetch("adl_dispatch")
    assert_equal %w[P-BIT R-BIT INHIBIT-XCT-NEXT-BIT], dispatch.fetch("flags")
    tables = dispatch.fetch("tables")
    assert_equal [%w[QREDT1 %%FEF-ARG-SYNTAX], %w[QBOPNP %%FEF-INIT-OPTION], %w[QBDT2 %%FEF-ARG-SYNTAX],
                  %w[QBOPTT %%FEF-INIT-OPTION]], tables.map { _1.values_at("dispatch", "field") }
    assert_equal [[], [], [], ["INHIBIT-XCT-NEXT-BIT"]], tables.map { _1.fetch("default") }
    assert_equal [["ENTRY-FOUR", 20]], tables.first.fetch("dispatched_at").map { [_1.fetch("label"), _1.dig("citation", "line")] }
    assert_equal %w[ENTRY-THREE ENTRY-FOUR], tables[2].fetch("dispatched_at").map { _1.fetch("label") }
    rows = tables.last.fetch("entries").map { _1.values_at("value", "value_name", "handler", "flags") }
    assert_equal [[0, "INI-A", "LATER-A", []], [1, "FEF-INI-OPT-SA", "LATER-B", ["R-BIT"]], [2, "INI-C", "LATER-C", []],
                  [3, nil, "ILLOP", ["P-BIT"]]], rows
    assert_equal [4, 4], tables.last.fetch("entries").values_at(0, 3).map { _1.dig("citation", "line") }
    refute tables.any? { _1.key?("status") }
  end

  def test_an_adl_dispatch_table_narrower_than_its_field_is_unverified_if_it_covers_the_values
    wide = CONSTANTS.sub("%%FEF-INIT-OPTION 0002", "%%FEF-INIT-OPTION 0003")
    narrow = table(constants: wide).dig("adl_dispatch", "tables", 1)
    assert_equal ["unverified", [{ "name" => "%%FEF-INIT-OPTION", "line" => 34 }]], narrow.values_at("status", "conflicts_with")
    assert_match(/QBOPNP has 4 entries for the 3-bit field %%FEF-INIT-OPTION/, narrow.fetch("confirm"))
    refuse(/QBOPNP has 4 entries, which do not cover the values of %%FEF-INIT-OPTION/,
           constants: wide.sub("'(INI-A FEF-INI-OPT-SA INI-C)", "'(INI-A FEF-INI-OPT-SA INI-C INI-D INI-E)"))
    refuse(/QREDT1 has 8 entries, which do not cover the values of %%FEF-ARG-SYNTAX/,
           constants: CONSTANTS.sub("%%FEF-ARG-SYNTAX 0303", "%%FEF-ARG-SYNTAX 0302").sub("%FEF-ARG-SYNTAX 70", "%FEF-ARG-SYNTAX 30"))
  end

  def test_malformed_adl_dispatches_are_refused
    refuse(/QBDT2 is dispatched on 2 fields, expected 1/,
           microcode: MICROCODE.sub("(LISP-BYTE %%FEF-ARG-SYNTAX) MD QBDT2", "(LISP-BYTE %%FEF-INIT-OPTION) MD QBDT2"))
    refuse(/QREDT1 is dispatched on 0 fields, expected 1/, microcode: MICROCODE.sub(" MD QREDT1)", " MD OTHER)"))
    refuse(/an ADL dispatch table is named outside/, microcode: MICROCODE.sub("M-7 QBOPNP)", "M-7 QBOPNP 1)"))
    refuse(/dispatch entry has no single target/, parameters: PARAMETERS.sub("(LATER-C)", "(LATER-C LATER-D)"))
    refuse(/QBOPNP does not follow \(START-DISPATCH bits \[default\]\)/,
           parameters: PARAMETERS.sub("(START-DISPATCH 2 0)", "(START-DISPATCH 2 (FOO))"))
    refuse(/QBOPNP's default is not a dispatch flag/, parameters: PARAMETERS.sub("(START-DISPATCH 2 0)", "(START-DISPATCH 2 SKIP-A)"))
  end

  def test_boxed_layout_lists_the_word_placing_parts_in_emitted_order
    layout = table.fetch("boxed_layout")
    rows = layout.fetch("parts").map { [*_1.values_at("pseudo_op", "part", "conditional"), _1.dig("citation", "line")] }
    assert_equal [["A-D-L", "adl", false, 5], ["SELF-FLAVOR", "self_flavor_name", true, 6],
                  ["S-V-BLOCK", "value_cell_pointers", false, 8], ["QTAG QUOTE-BASE", "literals", false, 9],
                  ["DEBUG-INFO", "debugging_info", true, 10],
                  ["VARIABLES-USED-IN-LEXICAL-CLOSURES", "lexical_closure_codes", true, 11],
                  ["PROGSA", "instructions", false, 12]], rows
    assert_equal [1, nil], layout.fetch("parts").values_at(1, 2).map { _1["words"] }
    assert_equal "derived", layout.fetch("status")
  end

  def test_an_outf_in_a_loop_quote_or_reader_conditional_is_refused
    refuse(/qcp1.lisp:8: an OUTF is in a loop, quote or reader conditional/,
           compiler: COMPILER.sub("(LET ((Z 1))", "(DOLIST (Z Y)"))
    refuse(/qcp1.lisp:8: an OUTF is in a loop, quote or reader conditional/,
           compiler: COMPILER.sub("(LET ((Z 1))", "(PROG ((Z 1))"))
    refuse(/qcp1.lisp:2: an OUTF is in a loop, quote or reader conditional/,
           compiler: COMPILER.sub("(OUTF `(A-D-L))", "#+CADR (OUTF `(A-D-L))"))
  end

  def test_malformed_boxed_layouts_are_refused
    refuse(/FROB is not a known LAP pseudo-op/,
           compiler: COMPILER.sub("(OUTF `(ENDLIST))", "(OUTF `(FROB))"))
    refuse(/does not emit each of S-V-BLOCK, .* once/, compiler: COMPILER.sub("(OUTF `PROGSA)", "(OUTF `(ENDLIST))"))
    refuse(/does not emit each of S-V-BLOCK, .* once/, compiler: COMPILER.sub("(OUTF `PROGSA)", "(OUTF `PROGSA) (OUTF `PROGSA)"))
    refuse(/PROGSA last/, compiler: COMPILER.sub("(OUTF `PROGSA)", "").sub("(OUTF `(MFEF ,X))", "(OUTF `(MFEF ,X)) (OUTF `PROGSA)"))
    refuse(/QCOMPILE0 does not start with MFEF/, compiler: COMPILER.sub("(OUTF `(MFEF ,X))", "(WHEN X (OUTF `(MFEF ,X)))"))
    refuse(/OUTF is not given a backquoted pseudo-op/, compiler: COMPILER.sub("(OUTF `(A-D-L))", "(OUTF '(A-D-L))"))
  end

  def test_a_microcode_reference_under_a_quote_or_inner_conditional_is_refused
    refuse(/%%FEFH-PC is under a conditional or quote/,
           microcode: MICROCODE.sub("((M-1) (LISP-BYTE %%FEFH-PC) M-2)", "((M-1) '(LISP-BYTE %%FEFH-PC) M-2)"))
    refuse(/%%FEFH-PC is under a conditional or quote/,
           microcode: MICROCODE.sub("((M-1) (LISP-BYTE %%FEFH-PC) M-2)", "((M-1) #+CADR (LISP-BYTE %%FEFH-PC) M-2)"))
  end

  def test_adl_origin_counts_words_from_the_fef_and_length_counts_entries
    location = table.fetch("adl_location")
    assert_equal "derived", location.fetch("status")
    assert_equal [["%%FEFHI-MS-ARG-DESC-ORG", 8, 6, "words"], ["%%FEFHI-MS-BIND-DESC-LENGTH", 14, 6, "entries"]],
                 location.values_at("origin", "length").map { _1.values_at("name", "position", "size", "unit") }
    rows = location.fetch("derived_from").map { [*_1.values_at("name", "label"), _1.dig("citation", "line")] }
    assert_equal [["%%FEFHI-MS-ARG-DESC-ORG", "ENTRY-FIVE", 24], ["%%FEFHI-MS-BIND-DESC-LENGTH", "ENTRY-FIVE", 25],
                  ["M-4", "ENTRY-SIX", 29], ["LAP-MFEF", nil, 8], ["QCOMPILE0", nil, 4], ["QLP2-Q", nil, 10],
                  ["LAP-MFEF", nil, 8],
                  ["QLP-A-D-L", nil, 5], ["DESCRIBE-FEF", nil, 9]], rows
  end

  def test_an_adl_count_changed_other_than_once_per_entry_read_is_refused
    refuse(/M-4 changes other than by one after an entry read/,
           microcode: MICROCODE.sub("((M-4) SUB M-4 (A-CONSTANT 1))", "((M-4) SUB M-4 (A-CONSTANT 2))"))
    refuse(/M-4 changes other than by one after an entry read/,
           microcode: MICROCODE.sub("((VMA-START-READ) M-2)", "((VMA-START-READ) M-3)"))
    refuse(/M-4 is never counted down/, microcode: MICROCODE.sub("((M-4) SUB M-4 (A-CONSTANT 1))", "(NO-OP)"))
    refuse(/2 reads of %%FEFHI-MS-BIND-DESC-LENGTH/,
           microcode: MICROCODE.sub("(JUMP ENTRY-SIX)", "((M-4) (LISP-BYTE %%FEFHI-MS-BIND-DESC-LENGTH) MD)"))
  end

  def test_an_adl_origin_not_added_to_the_fef_address_is_refused
    refuse(/ENTRY-FIVE does not add %%FEFHI-MS-ARG-DESC-ORG to the address it reads %FEFHI-MISC relative to/,
           microcode: MICROCODE.sub("((M-2) ADD M-3 M-1)", "((M-2) ADD M-5 M-1)"))
    refuse(/ENTRY-FIVE reads %%FEFHI-MS-BIND-DESC-LENGTH but not %%FEFHI-MS-ARG-DESC-ORG/,
           microcode: MICROCODE.sub("((M-1) (LISP-BYTE %%FEFHI-MS-ARG-DESC-ORG) MD)", "(NO-OP)"))
  end

  def test_missing_compiler_and_guest_adl_witnesses_are_refused
    refuse(/LAP-MFEF does not store a tag's value/, assembler: ASSEMBLER.sub("(QLEVAL 'WHERE-IT-STARTS 'T)", "SOMEWHERE"))
    refuse(/QLP2-Q's QTAG clause does not define its tag as its address halved/,
           assembler: ASSEMBLER.sub("(TRUNCATE SPOT 2)", "SPOT"))
    refuse(/QLP2-Q's QTAG clause does not define its tag as its address halved/,
           assembler: ASSEMBLER.sub("(QTAG (DEFINE-IT", "(PARAM (DEFINE-IT"))
    misplaced = /QCOMPILE0 does not emit \(QTAG WHERE-IT-STARTS\) unconditionally with no word placed before \(A-D-L\)/
    refuse(misplaced, compiler: COMPILER.sub("(QTAG WHERE-IT-STARTS)", "(QTAG ELSEWHERE)"))
    refuse(misplaced, compiler: COMPILER.sub("(OUTF `(QTAG WHERE-IT-STARTS)) (OUTF `(PARAM FOO 3))\n  (OUTF `(A-D-L))",
                                             "(OUTF `(A-D-L)) (OUTF `(QTAG WHERE-IT-STARTS))"))
    refuse(misplaced, compiler: COMPILER.sub("(OUTF `(PARAM FOO 3))", "(OUTF `(S-V-BLOCK))"))
    refuse(misplaced, compiler: COMPILER.sub("(OUTF `(QTAG WHERE-IT-STARTS))", "(WHEN X (OUTF `(QTAG WHERE-IT-STARTS)))"))
    refuse(/HOW-MANY is not set once from a counter/, assembler: ASSEMBLER.sub("(OR TALLY 0)", "TALLY"))
    refuse(/QLP-A-D-L does not step TALLY/, assembler: ASSEMBLER.sub("(SETQ TALLY (1+ TALLY))", ""))
    refuse(/DESCRIBE-FEF does not read the word before the ADL/, describer: DESCRIBER.sub("(1- ", "(1+ "))
  end

  def test_fast_fef_types_are_unused_when_the_microcode_stops_on_them_and_the_compiler_makes_none
    fast = table.fetch("fast_fef")
    assert_equal %w[derived none], fast.values_at("status", "use")
    assert_equal [["%HT-FAST-FEF-ONE", 2], ["%HT-FAST-FEF-TWO", 3]], fast.fetch("types").map { _1.values_at("name", "code") }
    assert_equal [["%%FEFH-FAST-A", 16, 2], ["%%FEFH-FAST-B", 18, 1]],
                 fast.fetch("fields").map { _1.values_at("name", "position", "size") }
    rows = fast.fetch("header_type_dispatches").map do |table|
      [table.fetch("dispatch"), table.dig("dispatched_at", "line"), table.fetch("entries").map { _1.values_at("value", "entry") }]
    end
    illegal = [[2, %w[P-BIT ILLOP]], [3, %w[P-BIT ILLOP]]]
    assert_equal [["D-FSHSH", 4, illegal], ["D-SINFSH", 6, illegal]], rows
    assert_empty fast.fetch("call_microcode_header_type_reads")
    assert_equal [["HEADER-TYPE-FEF", 7]],
                 fast.fetch("compiler_header_types").map { [_1.fetch("name"), _1.dig("citation", "line")] }
  end

  def test_fast_fef_types_are_unverified_when_a_source_could_make_or_enter_one
    handled = STORAGE.sub("(INFO-FEF) (P-BIT ILLOP)", "(INFO-FEF) (INFO-FAST)")
    read = MICROCODE.sub("(JUMP ENTRY-SIX)", "((M-7) (LISP-BYTE %%HEADER-TYPE-FIELD) MD)")
    made = ASSEMBLER.sub("(LIST 'HEADER-TYPE-FEF WD)", "(LIST 'HEADER-TYPE-FEF 'HEADER-TYPE-FAST WD)")
    [{ storage: handled }, { microcode: read }, { assembler: made }].each do
      assert_equal %w[unverified unknown], table(**_1).fetch("fast_fef").values_at("status", "use")
    end
  end

  def test_malformed_header_type_dispatches_are_refused
    refuse(/D-FSHSH does not follow a START-DISPATCH/, storage: STORAGE.sub("(START-DISPATCH 2 INHIBIT-XCT-NEXT-BIT)", ""))
    refuse(/D-SINFSH does not list an entry per header type up to 3/,
           storage: STORAGE.sub("(INFO-FEF) (P-BIT ILLOP) (P-BIT ILLOP)", "(INFO-FEF) (REPEAT 2 (P-BIT ILLOP))"))
    refuse(/nothing dispatches on %%HEADER-TYPE-FIELD to D-SINFSH/, storage: STORAGE.sub("MD D-SINFSH)", "MD D-OTHER)"))
    refuse(/Q-HEADER-TYPES names no FAST-FEF type/, constants: CONSTANTS.gsub("%HT-FAST-FEF-", "%HT-SLOW-"))
  end

  # ---- The record written as facts ----

  # The extractor writes its record as facts strata/fef.dl (profiles/100/extract,
  # LM::Profile::FefFacts), reading the record as its JSON text holds it:
  # plain values.
  def written_record(**) = JSON.parse(P.dump(P.document(table: "fef", archive: ARCHIVE, sections: table(**))))

  # The Strata program the written facts are read by, and the columns it
  # declares, which the writer takes (profiles/100/extract).
  PROGRAM = LM::Fef.program(File.expand_path("../../profiles/100", __dir__))
  SCHEMA = LM::StrataTable.schema(PROGRAM)
  FORMAT = { schema: SCHEMA, about: LM::Fef::ABOUT, syntax: LM::Profile::Facts::STRATA }.freeze

  def write(record) = LM::Profile::FefFacts.write(record, **FORMAT)

  def test_the_record_is_written_as_facts
    facts = PROGRAM.database(text: write(written_record))
    assert_equal [{ name: "a.tar.gz", sha256: "0" * 64 }], facts.rows(:extracted_from).map(&:to_h)
    assert_equal [:fef_header_length], facts.rows(:fef_header_length).map(&:id)
  end

  def test_a_key_no_mapping_names_fails_the_write
    record = written_record.tap { _1.dig("limit_pc", "length")["unit"] = "words" }
    error = assert_raises(P::ExtractError) { write(record) }
    assert_match(/fef: limit_pc\.length: unmapped unit\z/, error.message)
  end

  def test_a_record_missing_a_section_fails_the_write
    error = assert_raises(P::ExtractError) { write(written_record.except("boxed_layout")) }
    assert_match(/fef: record: missing boxed_layout\z/, error.message)
  end

  def test_a_table_not_named_fef_fails_the_write
    error = assert_raises(P::ExtractError) { write(written_record.merge("table" => "isa")) }
    assert_match(/fef: the record is the "isa" table/, error.message)
  end
end
