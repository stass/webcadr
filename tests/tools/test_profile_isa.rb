# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/isa"
require_relative "../../tools/lib/lm/profile/isa_facts"
require_relative "../../tools/lib/lm/isa"

# Runs the isa extractor on invented miniatures of its six source files:
# the forms have the shapes the extractor reads, while the layout, values
# and most names are made up to exercise each rule (only the names the
# extractor looks for are the release's).
class TestProfileIsa < Minitest::Test
  P = LM::Profile
  I = LM::Profile::Isa
  Member = Data.define(:path, :bytes, :sha256)
  ARCHIVE = Data.define(:name, :sha256).new(name: "a.tar.gz", sha256: "0" * 64)

  # The layout is invented: a 4-bit opcode at bit 8, an 8-bit address, a
  # 2-bit register at bit 6, a 2-bit destination at bit 12 and a 2-bit
  # sub-opcode at bit 14. MISC sits at opcode 5 and MISC1 at opcode 7.
  DEFMIC = <<~LISP
    ;-*- Mode:LISP; Base:8; Readtable:T -*-
    (DEFPROP GO 0 QLVAL)
    (DEFPROP STEP 400 QLVAL)
    (DEFPROP TWIDDLE 41400 QLVAL)
    (DEFPROP MISC 2400 QLVAL)
    (DEFPROP MISC1 3000 QLVAL)
    (DEFPROP D-NOWHERE 0 QLVAL)
    (DEFPROP D-STACK 10000 QLVAL)
    (DEFPROP D-BACK 20000 QLVAL)
    (DEFPROP NOT-AN-INSTRUCTION 5 OTHER)
    (DEFCONST %%MACRO-DEST-FIELD 1402)
    (DEFVAR MISC-INSTRUCTION-REQUIRED-DESTINATION-ALIST
      '((FROB D-STACK D-BACK)
        (QUUX D-NOWHERE)))
  LISP

  PARAMETERS = <<~LISP
    ;-*- Mode:MIDAS; Base:8; Readtable:ZL -*-
    (SETQ UC-FAKE '(
    M-INST-BUFFER (0)
    #-cadr (begin-comment)
     (DEF-BIT-FIELD-IN-REG M-INST-DEST 2 14 (PLUS M-INST-BUFFER SOMETHING))
     (DEF-BIT-FIELD-IN-REG M-INST-SUB-OPCODE 2 16 M-INST-BUFFER)
     (DEF-BIT-FIELD-IN-REG M-INST-OP 4 10 M-INST-BUFFER)
     (DEF-BIT-FIELD-IN-REG M-INST-ADR 10 0 M-INST-BUFFER)
     (DEF-BIT-FIELD-IN-REG M-INST-REGISTER 2 6 M-INST-BUFFER)
     (DEF-BIT-FIELD-IN-REG M-INST-WIDE 7 36 M-INST-BUFFER)
     (DEF-BIT-FIELD-IN-REG M-INST-TWICE 11 37 M-INST-BUFFER)
    #-cadr (end-comment)
    #-lambda (begin-comment)
     (DEF-BIT-FIELD-IN-REG M-INST-OP 3 10 M-INST-BUFFER)
    #-lambda (end-comment)
     (DEF-BIT-FIELD-IN-REG M-ELSEWHERE 3 0 M-OTHER)
    #+lambda (DEF-BIT-FIELD-IN-REG M-INST-GONE 1 0 M-INST-BUFFER)
    ))
  LISP

  OPCODE_ENTRIES = (0...16).map { { 5 => "(MISC)", 7 => "(MISC1)" }.fetch(_1, "(OP-#{_1.to_s(8)})") }.join(" ")

  MACROCODE = <<~LISP
    ;-*- Mode:Midas -*-
    (SETQ UC-FAKE-LOOP '(
    (LOCALITY D-MEM)
    (START-DISPATCH 4 0)
    OPDTB #{OPCODE_ENTRIES}
    (END-DISPATCH)
    (START-DISPATCH 2 0)
    QADCM1 (RA) (RB) (RC) #+cadr (QADPDL) #+lambda (RX)
    (END-DISPATCH)
    (START-DISPATCH 2 0)
    BRDTAB (B0) (B1) (B2) (P-BIT TRAP)
    (END-DISPATCH)
    JUMPER (DISPATCH-XCT-NEXT M-INST-KIND BRDTAB)
     ((M-JOT) M-INST-TWICE)
    QBRALW (CALL-IF-BIT-SET (BYTE-FIELD 1 10) M-JOT QBRLZ1)
     ((M-JOT) ADD M-JOT A-TITTLE)
    QBRLZ1 (POPJ-LESS-THAN M-JOT (A-CONSTANT 776))
     (POPJ-AFTER-NEXT POPJ-IF-BIT-CLEAR (BYTE-FIELD 1 20) M-JOT)
    QADPDL1 (CALL-NOT-EQUAL M-DOT (A-CONSTANT 75) QADPDLT)
    QADPDLT (JUMP-IF-BIT-SET (BYTE-FIELD 1 4) M-DOT QADPDLT-MAPPED)
    QADPDLT-MAPPED (CALL-GREATER-OR-EQUAL M-DOT (A-CONSTANT 50) TRAP)
    ELSEWHERE (JUMP-EQUAL M-DOT (A-CONSTANT 3) QADPDLT)
    (BEGIN-COMMENT)
    OPDTB
    (END-COMMENT)
    ))
  LISP

  # An invented disassembler: a 5-bit opcode below 2, a jump with a far
  # form, a misc-like opcode 5 with ranges, a CASE on opcode 6 and an
  # opcode 20 with an index rule; register 3 is the stack register. Only
  # the shapes and variable names the extractor reads follow the release.
  DISASSEMBLER = <<~LISP
    ;-*- Mode:LISP; Package:COMPILER; Base:8; Readtable:T -*-
    (DEFUN DISASSEMBLE-INSTRUCTION (W PC &AUX WD OP KIND DISP TOP REG ILEN SECOND-WORD)
      (SETQ WD (FETCH W PC))
      (SETQ ILEN (SIZE W PC) DISP (LDB 0010 WD) OP (LDB #o1004 WD))
      (SETQ REG (LDB 0602 WD) KIND (LDB 1602 WD) TOP (LDB 1402 WD))
      (COND ((= ILEN 2)
             (SETQ SECOND-WORD (FETCH W (1+ PC)))
             (UNLESS (= OP 7)
               (SETQ REG (LDB 0602 SECOND-WORD)
                     DISP (DPB (LDB 1003 SECOND-WORD) 0603 (LDB 0006 SECOND-WORD))))
             (INCF PC 1)))
      (IF (< OP 2) (SETQ OP (LDB 1005 WD)))
      (COND ((= OP 20)
             (PRINC (NTH REG '(LEFT RIGHT UP DOWN)))
             (PRINC (+ (LDB 0006 DISP) (IF (MEMQ REG '(1 3)) 1 0))))
            ((= OP 6)
             (CASE KIND
               (0 (FORMAT T "SPIN-UP by ~D" DISP))
               (1 (PRINC 'SPIN-DOWN) (DISASSEMBLE-ADDRESS W REG DISP SECOND-WORD))
               (T (FORMAT T "spin ~D is undefined" KIND))))
            ((= OP 5)
             (IF (BIT-TEST 2 KIND) (SETQ DISP (+ DISP 400)))
             (COND ((< DISP 20)
                    (PRINC (NTH (LDB 0302 DISP) '(PEEK POKE PROD NUDGE)))
                    (PRINC (+ (LDB 0003 DISP) (IF (= (LDB 0302 DISP) 3) 2 0))))
                   ((< DISP 40) (PRINC 'DROP) (PRINC (- DISP 13)))
                   (T (PRINC (NAME-OF (- DISP 40))))))
            ((= OP 7)
             (PRINC (NTH KIND '(JUMP JUMP-IF JUMP-UNLESS NEVER)))
             (IF (> DISP 200) (SETQ DISP (LOGIOR -200 DISP)))
             (IF (NEQ DISP -1)
                 (PRINC (+ PC DISP 2))
               (SETQ DISP SECOND-WORD)
               (IF (\x1d DISP 100000) (SETQ DISP (LOGIOR -100000 DISP)))
               (PRINC 'FAR)
               (PRINC (+ PC DISP 3))))
            ((ZEROP WD) (SHOW 0))
            ((< OP 2)
             (DISASSEMBLE-ADDRESS W REG DISP SECOND-WORD)
             (SHOW (NTH TOP '(D-NOWHERE D-STACK D-BACK D-FOURTH)) (NTH OP '(GRAB TOSS))))
            (T (FORMAT T "<undefined ~O>" OP))))
    (DEFUN DISASSEMBLE-ADDRESS (W REG DISP &OPTIONAL SECOND-WORD &AUX TEM)
      (IF (AND (NOT SECOND-WORD) (\x1d REG 2)) (SETQ DISP (LOGAND 77 DISP)))
      (COND ((= REG 2) (SHOW (CONSTANT-OF W DISP)))
            ((< REG 2) (PRINC 'WORD) (LOOK-UP W DISP))
            ((AND (= DISP 75) (NOT SECOND-WORD)) (PRINC 'PDL-POP))
            ((< DISP 20) (PRINC HERE) (PRINC DISP))
            ((< DISP 50) (SETQ TEM (OUTER-NAME W (- DISP 20))) (PRINC 'OUTER))
            (T (FORMAT T "~D: undefined" DISP))))
  LISP

  ASSEMBLER = <<~LISP
    ;-*- Mode:LISP; Package:COMPILER; Base:8; Readtable:T -*-
    (DEFUN QB2 (WHICH)
      (CDR (ASSOC-EQUAL WHICH '(((SOMETIMES NIL NIL) . 0)
                                ((NILIND TRUE NIL) . 40000)
                                ((ATOMIND FALSE T) . 140000)))))
  LISP

  LOADER = <<~LISP
    ;-*- Mode:LISP; Base:8; Readtable:T -*-
    (DEFUN FEF-INSTRUCTION-LENGTH (WD &AUX OP DISP)
      (SETQ OP (LDB 1004 WD) DISP (LDB 0010 WD))
      (COND ((AND (= OP 7) (= DISP 377)) 2)
            ((AND (< OP 6) (\x1c DISP 376)) 2)
            (T 1)))
  LISP

  TEXTS = { I::DEFMIC => DEFMIC, I::PARAMETERS => PARAMETERS, I::MACROCODE => MACROCODE,
            I::DISASSEMBLER => DISASSEMBLER, I::ASSEMBLER => ASSEMBLER, I::LOADER => LOADER }.freeze

  def file(path, text) =
    P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **I::SOURCES.fetch(path))

  def table(**overrides) = I.extract(*TEXTS.merge(overrides).map { file(_1, _2) })

  def entries(section, **) = table(**).fetch(section).fetch("entries")

  def refuse(pattern, **overrides)
    error = assert_raises(P::ExtractError) { table(**overrides) }
    assert_match pattern, error.message
  end

  def edit(path, from, to) = { path => TEXTS.fetch(path).sub(from, to).tap { refute_equal TEXTS.fetch(path), _1 } }

  def test_fields_are_the_cadr_definitions_of_the_instruction_buffer
    fields = entries("fields")
    assert_equal [["M-INST-DEST", 12, 2], ["M-INST-SUB-OPCODE", 14, 2], ["M-INST-OP", 8, 4], ["M-INST-ADR", 0, 8],
                  ["M-INST-REGISTER", 6, 2], ["M-INST-WIDE", 30, 7], ["M-INST-TWICE", 31, 9]],
                 fields.map { _1.values_at("name", "position", "size") }
    assert_equal({ "file" => I::PARAMETERS, "line" => 5, "sha256" => Digest::SHA256.hexdigest(PARAMETERS) },
                 fields.first.fetch("citation"))
  end

  def test_the_instruction_width_is_the_end_of_the_highest_field_read_from_the_word
    instruction = table.fetch("instruction")
    assert_equal ["derived", 16], instruction.values_at("status", "bits")
    assert_equal %w[KIND], instruction.fetch("derived_from").map { _1.fetch("variable") }
  end

  def test_disassembler_reads_are_listed_with_their_word_in_the_order_found
    reads = entries("disassembler_fields")
    assert_equal [%w[DISP WD 0 8], %w[OP WD 8 4], %w[REG WD 6 2], %w[KIND WD 14 2], %w[TOP WD 12 2],
                  %w[REG SECOND-WORD 6 2], %w[OP WD 8 5], %w[OP WD 8 4], %w[DISP WD 0 8]],
                 reads.map { _1.values_at("variable", "word", "position", "size").map(&:to_s) }
    assert_equal [I::DISASSEMBLE] * 7 + [I::LENGTH] * 2, reads.map { _1.fetch("function") }
  end

  def test_dispatch_tables_give_each_field_value_its_entry
    opcodes = table.fetch("opcodes")
    assert_equal %w[OPDTB M-INST-OP], opcodes.values_at("dispatch", "field")
    assert_equal 16, opcodes.fetch("entries").size
    assert_equal [%w[MISC], %w[MISC1], %w[OP-6]], opcodes.fetch("entries").values_at(5, 7, 6).map { _1.fetch("entry") }
    assert_equal %w[RA RB RC QADPDL], entries("registers").map { _1.fetch("entry").first }
    assert_equal [%w[B0], %w[P-BIT TRAP]], entries("branches").values_at(0, 3).map { _1.fetch("entry") }
  end

  def test_lap_symbols_are_the_qlval_properties_split_into_instruction_fields
    lap = entries("lap_symbols")
    assert_equal %w[GO STEP TWIDDLE MISC MISC1 D-NOWHERE D-STACK D-BACK], lap.map { _1.fetch("name") }
    twiddle = lap.find { _1.fetch("name") == "TWIDDLE" }
    assert_equal({ "M-INST-DEST" => 0, "M-INST-SUB-OPCODE" => 1, "M-INST-OP" => 3, "M-INST-ADR" => 0,
                   "M-INST-REGISTER" => 0 }, twiddle.fetch("fields"))
    assert_equal 4, twiddle.dig("citation", "line")
  end

  def test_a_repeated_lap_symbol_is_kept_and_marked_unverified
    lap = entries("lap_symbols", **edit(I::DEFMIC, "(DEFPROP STEP 400", "(DEFPROP GO 400"))
    gos = lap.select { _1.fetch("name") == "GO" }
    assert_equal [[{ "name" => "GO", "line" => 3 }], [{ "name" => "GO", "line" => 2 }]],
                 gos.map { _1.fetch("conflicts_with") }
    assert(gos.all? { _1.fetch("status") == "unverified" })
  end

  def test_the_destination_constant_is_checked_against_the_microcode_field
    dest = table.fetch("destination_field")
    assert_equal [0o1402, 12, 2, nil], dest.values_at("value", "position", "size", "status")
    conflict = table(**edit(I::DEFMIC, "1402)", "1302)")).fetch("destination_field")
    assert_equal "unverified", conflict.fetch("status")
    assert_equal ["M-INST-DEST"], conflict.fetch("conflicts_with").map { _1.fetch("name") }
  end

  def test_branch_conditions_give_their_sub_opcode
    assert_equal [["SOMETIMES", "NIL", "NIL", 0], ["NILIND", "TRUE", "NIL", 1], ["ATOMIND", "FALSE", "T", 3]],
                 entries("branch_conditions").map { _1.values_at("condition", "state", "pop", "M-INST-SUB-OPCODE") }
  end

  def test_instruction_length_clauses_read_as_comparisons
    clauses = entries("instruction_length")
    code = { "variable" => "OP", "word" => "WD", "position" => 8, "size" => 4 }
    offset = { "variable" => "DISP", "word" => "WD", "position" => 0, "size" => 8 }
    assert_equal [[code.merge("test" => "=", "value" => 7), offset.merge("test" => "=", "value" => 0o377)],
                  [code.merge("test" => "<", "value" => 6), offset.merge("test" => "<=", "value" => 0o376)], []],
                 clauses.map { _1.fetch("when") }
    assert_equal [2, 2, 1], clauses.map { _1.fetch("halfwords") }
  end

  def test_sign_extensions_record_the_test_threshold_and_mask
    assert_equal [["DISP", ">", 0o200, -0o200], ["DISP", ">=", 0o100000, -0o100000]],
                 entries("sign_extensions").map { _1.values_at("variable", "test", "threshold", "or_mask") }
  end

  def test_microcode_tests_are_the_conditional_transfers_of_the_named_blocks
    tests = entries("microcode_tests")
    assert_equal [["QBRALW", "CALL-IF-BIT-SET", [{ "position" => 8, "size" => 1 }, "M-JOT", "QBRLZ1"]],
                  ["QBRLZ1", "POPJ-LESS-THAN", ["M-JOT", { "constant" => 0o776 }]],
                  ["QBRLZ1", "POPJ-IF-BIT-CLEAR", [{ "position" => 16, "size" => 1 }, "M-JOT"]],
                  ["QADPDL1", "CALL-NOT-EQUAL", ["M-DOT", { "constant" => 0o75 }, "QADPDLT"]],
                  ["QADPDLT", "JUMP-IF-BIT-SET", [{ "position" => 4, "size" => 1 }, "M-DOT", "QADPDLT-MAPPED"]],
                  ["QADPDLT-MAPPED", "CALL-GREATER-OR-EQUAL", ["M-DOT", { "constant" => 0o50 }, "TRAP"]]],
                 tests.map { _1.values_at("label", "instruction", "operands") }
    refuse(/0 labels QADPDLT-MAPPED, expected 1/, **edit(I::MACROCODE, "QADPDLT-MAPPED (CALL", "(CALL"))
    refuse(/BYTE-FIELD is not \(BYTE-FIELD size position\)/, **edit(I::MACROCODE, "(BYTE-FIELD 1 4)", "(BYTE-FIELD 1 40)"))
  end

  def test_branch_displacement_compares_the_microcode_bit_with_the_disassembler_extension
    branch = table.fetch("branch_displacement")
    assert_equal ["unverified", 128, 129],
                 [branch.fetch("status"), *branch.values_at("microcode", "disassembler").map { _1.fetch("negative_from") }]
    assert_equal [7, 8, "M-JOT", "M-INST-TWICE"],
                 branch.fetch("microcode").values_at("displacement_bit", "bit", "register", "loaded_from")
    agreed = table(**edit(I::DISASSEMBLER, "(> DISP 200)", "(\x1d DISP 200)")).fetch("branch_displacement")
    assert_equal ["derived", 128], [agreed.fetch("status"), agreed.dig("disassembler", "negative_from")]
  end

  def test_branch_displacement_is_refused_unless_the_microcode_tests_the_top_bit
    refuse(/QBRALW tests bit 7 of M-INST-TWICE, not the top bit of M-INST-ADR/,
           **edit(I::MACROCODE, "(BYTE-FIELD 1 10) M-JOT QBRLZ1", "(BYTE-FIELD 1 7) M-JOT QBRLZ1"))
    refuse(/first test in QBRALW is not a bit test of M-JOT within M-INST-TWICE/,
           **edit(I::MACROCODE, "M-JOT QBRLZ1", "M-OTHER QBRLZ1"))
    refuse(/first test in QBRALW is not a bit test of M-JOT within M-INST-TWICE/,
           **edit(I::MACROCODE, "(BYTE-FIELD 1 10) M-JOT QBRLZ1", "(BYTE-FIELD 1 11) M-JOT QBRLZ1"))
    refuse(/2 dispatches on BRDTAB, expected 1/,
           **edit(I::MACROCODE, "ELSEWHERE", "(DISPATCH-XCT-NEXT M-INST-KIND BRDTAB) ELSEWHERE"))
    refuse(/0 sign extensions by -128, expected 1/, **edit(I::DISASSEMBLER, "(LOGIOR -200 DISP)", "(LOGIOR -100 DISP)"))
  end

  def test_misc_encoding_is_derived_from_the_bases_their_opcodes_and_the_extension
    misc = table.fetch("misc_encoding")
    assert_equal ["derived", 0o2400, 0o3000, 0o400], misc.values_at("status", "misc", "misc1", "extension")
    assert_equal ["MISC", "MISC1", 5, 7, "KIND"],
                 misc.fetch("derived_from").map { _1["name"] || _1["opcode"] || _1["tested"] }
  end

  def test_misc_encoding_is_refused_when_a_base_reaches_another_handler
    refuse(/misc opcodes do not dispatch to MISC and MISC1/, **edit(I::DEFMIC, "MISC1 3000", "MISC1 3400"))
    refuse(/misc extension 128 is not 2\*\*8/, **edit(I::DISASSEMBLER, "(+ DISP 400)", "(+ DISP 200)"))
  end

  def test_required_destinations_name_lap_symbols_and_give_their_codes
    assert_equal [["FROB", %w[D-STACK D-BACK], [1, 2]], ["QUUX", %w[D-NOWHERE], [0]]],
                 entries("required_destinations").map { _1.values_at("instruction", "destinations", "codes") }
    refuse(/D-SOMEWHERE not a LAP symbol/, **edit(I::DEFMIC, "(QUUX D-NOWHERE)", "(QUUX D-SOMEWHERE)"))
  end

  def test_microcode_conditionals_on_other_features_are_refused
    refuse(/feature is not one of CADR, LAMBDA/, **edit(I::PARAMETERS, "#+lambda", "#+mit"))
  end

  def test_an_unclosed_begin_comment_is_refused
    refuse(/ends inside a \(BEGIN-COMMENT\)/, **edit(I::MACROCODE, "(END-COMMENT)", ""))
  end

  def test_dispatch_tables_of_the_wrong_size_are_refused
    refuse(/QADCM1 is not 4 entries closed by \(END-DISPATCH\)/, **edit(I::MACROCODE, "#+cadr (QADPDL)", ""))
    refuse(/BRDTAB dispatches on 1 bits, M-INST-SUB-OPCODE has 2/,
           **edit(I::MACROCODE, "(START-DISPATCH 2 0)\nBRDTAB (B0) (B1)", "(START-DISPATCH 1 0)\nBRDTAB"))
    refuse(/2 labels OPDTB, expected 1/, **edit(I::MACROCODE, "(BEGIN-COMMENT)", ""))
  end

  def test_qlval_properties_must_be_top_level_instruction_words
    refuse(/DEFPROP QLVAL is conditional, quoted or nested/,
           **edit(I::DEFMIC, "(DEFPROP GO 0 QLVAL)", "#+cadr (DEFPROP GO 0 QLVAL)"))
    refuse(/DEFPROP QLVAL value is not an instruction word/, **edit(I::DEFMIC, "STEP 400", "STEP 200000"))
  end

  def test_shapes_the_extractor_does_not_know_are_refused
    refuse(/is not one \(SETQ name '\(...\)\) form/, **edit(I::PARAMETERS, "(SETQ UC-FAKE '(", "(SETQ UC-FAKE (LIST "))
    refuse(/DEF-BIT-FIELD-IN-REG is not \(name size position register\)/,
           **edit(I::PARAMETERS, "M-INST-ADR 10 0", "M-INST-ADR 10 40"))
    refuse(/0 quoted ASSOC-EQUAL alists in QB2, expected 1/, **edit(I::ASSEMBLER, "ASSOC-EQUAL", "ASSOC"))
    refuse(/FEF-INSTRUCTION-LENGTH clause is not \(test halfwords\)/, **edit(I::LOADER, "(T 1)", "(T NIL)"))
    refuse(/not a comparison of a variable with an integer/, **edit(I::LOADER, "(= OP 7)", "(EQ OP 7)"))
  end

  def operations = table.fetch("operations")

  def operation(value) = operations.fetch("entries").find { _1.dig("when", 0).to_h.values_at("variable", "value") == ["OP", value] }

  def test_the_opcode_is_read_wider_below_the_tested_value
    assert_equal [{ "position" => 8, "size" => 4 }, { "position" => 8, "size" => 5 }, 2],
                 operations.fetch("opcode").values_at("narrow", "wide", "below")
  end

  def test_operations_are_the_opcode_clauses_with_their_name_lists
    clauses = operations.fetch("entries")
    assert_equal [["OP", "=", 16], ["OP", "=", 6], ["OP", "=", 5], ["OP", "=", 7], ["WD", "=", 0], ["OP", "<", 2], nil],
                 clauses.map { _1.fetch("when").first&.values_at("variable", "test", "value") }
    assert_equal [["TOP", %w[D-NOWHERE D-STACK D-BACK D-FOURTH]], ["OP", %w[GRAB TOSS]]],
                 operation(2).fetch("names").map { _1.values_at("index", "names") }
    assert_equal [true, nil, true], [operation(2), operation(7), clauses.last].map { _1["address"] || _1["undefined"] }
    assert_equal [%w[DISP], %w[DISP]], [operation(7), operation(5)].map { _1.fetch("sets") }
    assert_equal({ "field" => { "variable" => "DISP", "position" => 0, "size" => 6 }, "add" => 1,
                   "when" => { "variable" => "REG", "test" => "in", "values" => [1, 3] } },
                 operation(0o20).fetch("index").except("citation"))
  end

  def test_nested_conds_give_ranges_names_count_bases_and_index_rules
    cases = operation(5).fetch("cases")
    assert_equal [[{ "variable" => "DISP", "test" => "<", "value" => 0o20 }],
                  [{ "variable" => "DISP", "test" => "<", "value" => 0o40, "from" => 0o20 }], []],
                 cases.map { _1.fetch("when") }
    assert_equal [{ "variable" => "DISP", "position" => 3, "size" => 2 }, %w[PEEK POKE PROD NUDGE]],
                 cases[0].fetch("names").first.values_at("index", "names")
    assert_equal [{ "variable" => "DISP", "position" => 0, "size" => 3 }, 2,
                  { "variable" => "DISP", "position" => 3, "size" => 2, "test" => "=", "value" => 3 }],
                 cases[0].fetch("index").values_at("field", "add", "when")
    assert_equal ["DROP", { "variable" => "DISP", "minus" => 0o13 }], cases[1].values_at("name", "offset")
    assert_equal [nil, 0o40], [cases[2]["name"], cases[2].dig("offset", "minus")]
  end

  def test_case_clauses_name_operations_by_quoted_symbol_or_control_string
    cases = operation(6).fetch("cases")
    assert_equal [[0, "SPIN-UP", nil, nil], [1, "SPIN-DOWN", true, nil], [nil, nil, nil, true]],
                 cases.map { [_1.dig("when", 0, "value"), *_1.values_at("name", "address", "undefined")] }
  end

  def modes(kind) =
    table.dig("address_modes", kind).map do
      [_1.dig("registers", "from"), _1.dig("registers", "to"), _1.dig("offsets", "from"), _1.dig("offsets", "to"),
       _1.dig("index", "of"), _1.dig("index", "minus"), _1["name"] || (_1["undefined"] && :undefined)]
    end

  def test_one_word_address_modes_are_keyed_by_register_and_offset
    assert_equal [[0, 1, 0, 63, "displacement", 0, "WORD"], [2, 2, 0, 63, "offset", 0, nil],
                  [3, 3, 0, 15, "offset", 0, "HERE"], [3, 3, 16, 39, "offset", 16, "OUTER"],
                  [3, 3, 40, 60, "offset", 0, :undefined], [3, 3, 61, 61, "offset", 0, "PDL-POP"],
                  [3, 3, 62, 63, "offset", 0, :undefined]],
                 modes("one_word")
    assert_equal({ "when" => [{ "variable" => "SECOND-WORD", "test" => "null" },
                              { "variable" => "REG", "test" => ">=", "value" => 2 }], "mask" => 63 },
                 table.dig("address_modes", "mask").except("citation"))
  end

  def test_extended_address_modes_cover_the_extended_offset_without_the_pop
    assert_equal [[0, 1, 0, 511, "offset", 0, "WORD"], [2, 2, 0, 511, "offset", 0, nil],
                  [3, 3, 0, 15, "offset", 0, "HERE"], [3, 3, 16, 39, "offset", 16, "OUTER"],
                  [3, 3, 40, 511, "offset", 0, :undefined]],
                 modes("extended")
  end

  def test_address_modes_refuse_a_value_no_clause_takes
    refuse(/no DISASSEMBLE-ADDRESS clause takes register 3 offset 40/,
           **edit(I::DISASSEMBLER, %((T (FORMAT T "~D: undefined" DISP))), ""))
    refuse(/SECOND-WORD is compared with an integer/, **edit(I::DISASSEMBLER, "(= DISP 75)", "(= SECOND-WORD 75)"))
    refuse(/test is not T, AND, NOT, NULL, ZEROP or a comparison/, **edit(I::DISASSEMBLER, "(= REG 2)", "(EQ REG 2)"))
    refuse(/DISASSEMBLE-ADDRESS is not forms without REG or DISP, its mask and its COND/,
           **edit(I::DISASSEMBLER, "(IF (AND (NOT SECOND-WORD)", "(INCF DISP 30) (IF (AND (NOT SECOND-WORD)"))
    refuse(/the form before DISASSEMBLE-ADDRESS.s COND is not/,
           **edit(I::DISASSEMBLER, "(SETQ DISP (LOGAND 77 DISP))", "(SHOW 1)"))
    refuse(/an address is wider than the 16-bit instruction or 16 bits/,
           **edit(I::DISASSEMBLER, "(LDB 1003 SECOND-WORD) 0603 (LDB 0006", "(LDB 1010 SECOND-WORD) 1010 (LDB 0010"))
    refuse(/SECOND-WORD field passes the 16-bit halfword/, **edit(I::DISASSEMBLER, "(LDB 1003 SECOND-WORD)", "(LDB 1606 SECOND-WORD)"))
  end

  def test_register_7_bounds_are_compared_between_microcode_and_disassembler
    check = table.fetch("register_7")
    assert_equal ["derived", 3], check.values_at("status", "register")
    assert_equal [61, 16, 40], check.fetch("microcode").values_at("pop", "mapped_from", "undefined_from")
    assert_equal [61, 16, 40], check.fetch("disassembler").values_at("pop", "mapped_from", "undefined_from")
    moved = table(**edit(I::MACROCODE, "(A-CONSTANT 50) TRAP", "(A-CONSTANT 60) TRAP")).fetch("register_7")
    assert_equal ["unverified", 48], [moved.fetch("status"), moved.dig("microcode", "undefined_from")]
    refuse(/do not test one register against a pop offset/, **edit(I::MACROCODE, "(BYTE-FIELD 1 4) M-DOT", "(BYTE-FIELD 2 4) M-DOT"))
  end

  def test_the_extended_address_layout_lists_its_fields_and_when_it_applies
    extended = table.fetch("extended_address")
    assert_equal [{ "variable" => "ILEN", "test" => "=", "value" => 2 },
                  { "variable" => "OP", "test" => "/=", "value" => 7, "position" => 8, "size" => 4 }],
                 extended.fetch("when")
    assert_equal [{ "position" => 6, "size" => 2 }, 9, 1], extended.values_at("register", "offset_bits", "pc_advance")
    assert_equal [{ "position" => 0, "size" => 6, "offset_position" => 0 }, { "position" => 8, "size" => 3, "offset_position" => 6 }],
                 extended.fetch("offset")
    refuse(/extended offset's fields overlap/, **edit(I::DISASSEMBLER, "SECOND-WORD) 0603 (LDB", "SECOND-WORD) 0503 (LDB"))
    refuse(/0 extended-address forms/, **edit(I::DISASSEMBLER, "(UNLESS (= OP 7)", "(WHEN (= OP 7)"))
  end

  def test_the_long_branch_takes_the_second_halfword_and_is_checked_against_length_and_microcode
    long = table.fetch("long_branch")
    assert_equal "derived", long.fetch("status")
    assert_equal [0o377, -1], long.fetch("displacement").values_at("value", "sign_extended")
    assert_equal [16, 0o100000], long.fetch("second_word").values_at("bits", "negative_from")
    assert_equal [[0, 2], [1, 3]], long.values_at("short_target", "long_target").map { _1.values_at("pc_advance", "addend") }
    assert_equal [1, 0o377], long.fetch("microcode").values_at("shift", "long_from")
    assert_equal [4], long.fetch("instruction_length").map { _1.fetch("line") }
    moved = table(**edit(I::MACROCODE, "(A-CONSTANT 776)", "(A-CONSTANT 774)")).fetch("long_branch")
    assert_equal ["unverified", 0o376], [moved.fetch("status"), moved.dig("microcode", "long_from")]
    refuse(/0 long-branch tests/, **edit(I::DISASSEMBLER, "(NEQ DISP -1)", "(NEQ DISP SOMETHING)"))
    refuse(/compares M-JOT with 509, which sets bits below M-INST-ADR/, **edit(I::MACROCODE, "(A-CONSTANT 776)", "(A-CONSTANT 775)"))
    refuse(/0 sign extensions of a 16-bit DISP, expected 1/, **edit(I::DISASSEMBLER, "(LOGIOR -100000 DISP)", "(LOGIOR -40000 DISP)"))
  end

  def test_every_source_must_be_read
    error = assert_raises(P::ExtractError) { I.extract(*TEXTS.except(I::LOADER).map { file(_1, _2) }) }
    assert_match(/#{I::LOADER} was not read/, error.message)
  end

  # ---- The record written as facts ----

  # The extractor writes its record as the facts strata/isa.dl
  # (profiles/100/extract, LM::Profile::IsaFacts), reading the record as
  # its JSON text holds it: plain values.
  def written_record(**) = JSON.parse(P.dump(P.document(table: "isa", archive: ARCHIVE, sections: table(**))))

  # The program of the table's rules, which declares the columns the facts
  # are written with and reads them back.
  PROGRAM = LM::Isa.program(File.expand_path("../../profiles/100", __dir__))
  FORMAT = { schema: LM::StrataTable.schema(PROGRAM), about: LM::Isa::ABOUT, syntax: P::Facts::STRATA }.freeze

  # The facts written for record, read back as an unchecked database.
  def write(record) = PROGRAM.database(text: LM::Profile::IsaFacts.write(record, **FORMAT))

  def test_the_record_is_written_as_facts
    facts = write(written_record)
    assert_equal 16, facts.fetch(:isa_instruction).bits
    assert_equal({ id: :isa_destination_field, name: "%%MACRO-DEST-FIELD", value: 770, position: 12, size: 2 },
                 facts.fetch(:isa_destination_field).to_h)
  end

  # A destination field that is not M-INST-DEST is written with the
  # conflict as a cited name (docs/profile-datalog.md section 2).
  def test_a_destination_field_in_conflict_is_written_with_its_conflict_as_a_cited_name
    facts = write(written_record(**edit(I::DEFMIC, "1402)", "1302)")))
    assert_equal :unverified, facts.fetch(:status, fact: :isa_destination_field).status
    assert_equal "M-INST-DEST", facts.fetch(:source, id: :isa_destination_field_conflict0, kind: :name).name
    assert_equal :isa_destination_field_conflict0, facts.fetch(:conflicts_with, fact: :isa_destination_field).other
  end

  def test_a_key_no_rule_takes_fails_the_write
    record = written_record.tap { _1.dig("register_7", "handler")["unit"] = "words" }
    error = assert_raises(P::ExtractError) { write(record) }
    assert_match(/isa register_7\.handler: no rule takes "unit"/, error.message)
  end

  def test_a_table_not_named_isa_fails_the_write
    error = assert_raises(P::ExtractError) { write(written_record.merge("table" => "misc")) }
    assert_match(/isa: the table is "misc"/, error.message)
  end
end
