# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/isa"

# Runs the isa extractor on invented miniatures of its six source files:
# the forms have the shapes the extractor reads, while the layout, values
# and most names are made up to exercise each rule (only the names the
# extractor looks for are the release's).
class TestProfileIsa < Minitest::Test
  P = LM::Profile
  I = LM::Profile::Isa
  Member = Data.define(:path, :bytes, :sha256)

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
    QADCM1 (RA) (RB) (RC) #+cadr (RE) #+lambda (RX)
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
    QADPDL1 (CALL-EQUAL M-DOT (A-CONSTANT (BYTE-VALUE Q-FAKE 7)) QADPDLT)
    QADPDLT (JUMP-IF-BIT-SET (BYTE-FIELD 1 2) M-DOT QADPDLT-MAPPED)
    QADPDLT-MAPPED (NO-OP)
    ELSEWHERE (JUMP-EQUAL M-DOT (A-CONSTANT 3) QADPDLT)
    (BEGIN-COMMENT)
    OPDTB
    (END-COMMENT)
    ))
  LISP

  DISASSEMBLER = <<~LISP
    ;-*- Mode:LISP; Package:COMPILER; Base:8; Readtable:T -*-
    (DEFUN DISASSEMBLE-INSTRUCTION (W &AUX WD CODE KIND OFFSET TOP EXTRA)
      (SETQ WD (FETCH W) CODE (LDB #o1004 WD) KIND (LDB 1602 WD) OFFSET (LDB 0010 WD))
      (SETQ TOP (LDB 1402 WD) EXTRA (LDB 0602 NEXT))
      (IF (> OFFSET 200) (SETQ OFFSET (LOGIOR -200 OFFSET)))
      (IF (\x1d OFFSET 40000) (SETQ OFFSET (LOGIOR -40000 OFFSET)))
      (IF (BIT-TEST 2 KIND) (SETQ OFFSET (+ OFFSET 400)))
      (SHOW #/tab))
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
    (DEFUN FEF-INSTRUCTION-LENGTH (WD &AUX CODE OFFSET)
      (SETQ CODE (LDB 1004 WD) OFFSET (LDB 0010 WD))
      (COND ((AND (= CODE 7) (= OFFSET 377)) 2)
            ((AND (< CODE 6) (\x1c OFFSET 376)) 2)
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
    assert_equal [%w[CODE WD 8 4], %w[KIND WD 14 2], %w[OFFSET WD 0 8], %w[TOP WD 12 2], %w[EXTRA NEXT 6 2],
                  %w[CODE WD 8 4], %w[OFFSET WD 0 8]],
                 reads.map { _1.values_at("variable", "word", "position", "size").map(&:to_s) }
    assert_equal [I::DISASSEMBLE] * 5 + [I::LENGTH] * 2, reads.map { _1.fetch("function") }
  end

  def test_dispatch_tables_give_each_field_value_its_entry
    opcodes = table.fetch("opcodes")
    assert_equal %w[OPDTB M-INST-OP], opcodes.values_at("dispatch", "field")
    assert_equal 16, opcodes.fetch("entries").size
    assert_equal [%w[MISC], %w[MISC1], %w[OP-6]], opcodes.fetch("entries").values_at(5, 7, 6).map { _1.fetch("entry") }
    assert_equal %w[RA RB RC RE], entries("registers").map { _1.fetch("entry").first }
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
    code = { "variable" => "CODE", "word" => "WD", "position" => 8, "size" => 4 }
    offset = { "variable" => "OFFSET", "word" => "WD", "position" => 0, "size" => 8 }
    assert_equal [[code.merge("test" => "=", "value" => 7), offset.merge("test" => "=", "value" => 0o377)],
                  [code.merge("test" => "<", "value" => 6), offset.merge("test" => "<=", "value" => 0o376)], []],
                 clauses.map { _1.fetch("when") }
    assert_equal [2, 2, 1], clauses.map { _1.fetch("halfwords") }
  end

  def test_sign_extensions_record_the_test_threshold_and_mask
    assert_equal [["OFFSET", ">", 0o200, -0o200], ["OFFSET", ">=", 0o40000, -0o40000]],
                 entries("sign_extensions").map { _1.values_at("variable", "test", "threshold", "or_mask") }
  end

  def test_microcode_tests_are_the_conditional_transfers_of_the_named_blocks
    tests = entries("microcode_tests")
    assert_equal [["QBRALW", "CALL-IF-BIT-SET", [{ "position" => 8, "size" => 1 }, "M-JOT", "QBRLZ1"]],
                  ["QBRLZ1", "POPJ-LESS-THAN", ["M-JOT", { "constant" => 0o776 }]],
                  ["QBRLZ1", "POPJ-IF-BIT-CLEAR", [{ "position" => 16, "size" => 1 }, "M-JOT"]],
                  ["QADPDL1", "CALL-EQUAL", ["M-DOT", { "constant" => { "form" => "BYTE-VALUE", "args" => ["Q-FAKE", 7] } },
                                             "QADPDLT"]],
                  ["QADPDLT", "JUMP-IF-BIT-SET", [{ "position" => 2, "size" => 1 }, "M-DOT", "QADPDLT-MAPPED"]]],
                 tests.map { _1.values_at("label", "instruction", "operands") }
    refuse(/0 labels QADPDLT-MAPPED, expected 1/, **edit(I::MACROCODE, "QADPDLT-MAPPED (NO-OP)", ""))
    refuse(/BYTE-FIELD is not \(BYTE-FIELD size position\)/, **edit(I::MACROCODE, "(BYTE-FIELD 1 2)", "(BYTE-FIELD 1 40)"))
  end

  def test_branch_displacement_compares_the_microcode_bit_with_the_disassembler_extension
    branch = table.fetch("branch_displacement")
    assert_equal ["unverified", 128, 129],
                 [branch.fetch("status"), *branch.values_at("microcode", "disassembler").map { _1.fetch("negative_from") }]
    assert_equal [7, 8, "M-JOT", "M-INST-TWICE"],
                 branch.fetch("microcode").values_at("displacement_bit", "bit", "register", "loaded_from")
    agreed = table(**edit(I::DISASSEMBLER, "(> OFFSET 200)", "(\x1d OFFSET 200)")).fetch("branch_displacement")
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
    refuse(/0 sign extensions by -128, expected 1/, **edit(I::DISASSEMBLER, "(LOGIOR -200 OFFSET)", "(LOGIOR -100 OFFSET)"))
  end

  def test_misc_encoding_is_derived_from_the_bases_their_opcodes_and_the_extension
    misc = table.fetch("misc_encoding")
    assert_equal ["derived", 0o2400, 0o3000, 0o400], misc.values_at("status", "misc", "misc1", "extension")
    assert_equal ["MISC", "MISC1", 5, 7, "KIND"],
                 misc.fetch("derived_from").map { _1["name"] || _1["opcode"] || _1["tested"] }
  end

  def test_misc_encoding_is_refused_when_a_base_reaches_another_handler
    refuse(/misc opcodes do not dispatch to MISC and MISC1/, **edit(I::DEFMIC, "MISC1 3000", "MISC1 3400"))
    refuse(/misc extension 128 is not 2\*\*8/, **edit(I::DISASSEMBLER, "(+ OFFSET 400)", "(+ OFFSET 200)"))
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
    refuse(/QADCM1 is not 4 entries closed by \(END-DISPATCH\)/, **edit(I::MACROCODE, "#+cadr (RE)", ""))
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
    refuse(/not a comparison of a variable with an integer/, **edit(I::LOADER, "(= CODE 7)", "(EQ CODE 7)"))
  end

  def test_every_source_must_be_read
    error = assert_raises(P::ExtractError) { I.extract(*TEXTS.except(I::LOADER).map { file(_1, _2) }) }
    assert_match(/#{I::LOADER} was not read/, error.message)
  end
end
