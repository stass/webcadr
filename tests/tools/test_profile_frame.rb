# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/frame"

# Runs the frame extractor on invented miniatures of its five source files:
# the list, constant, macro, register and label names are the ones the
# extractor looks for; the contents, values and order are made up to
# exercise each rule.
class TestProfileFrame < Minitest::Test
  P = LM::Profile
  F = LM::Profile::Frame
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFCONST SPECPDL-FIELD-VALUES '(%%SPECPDL-CLOSURE-BINDING 2201 %%SPECPDL-BLOCK-START-FLAG 2101))
    (DEFCONST LINEAR-PDL-QS '(%LP-ENTRY-STATE %LP-CALL-STATE %LP-FEF %LP-EXIT-STATE %LP-SPARE))
    (SI::ASSIGN-VALUES-INIT-DELTA LINEAR-PDL-QS 0 2 -1)
    (DEFCONST %LP-CALL-BLOCK-LENGTH (LENGTH LINEAR-PDL-QS))
    (DEFCONST LLPFRM 5)
    (DEFCONST %LP-INITIAL-LOCAL-BLOCK-OFFSET 3)
    (DEFCONST LINEAR-PDL-FIELDS-VALUES '(
      %%LP-EXS-SPOT 0012
      %%LP-ENS-NUM-ARGS-AND-UNSAFE-FLAG 0306
      %%LP-ENS-UNSAFE-REST-ARG-1 0401
      %%LP-CLS-HOP 1203
      %%LP-CLS-ADI-PRESENT 1501
      %%LP-EXS-MICRO-STACK-SAVED 1301))
    (DEFCONST ADI-FIELD-VALUES '(%%ADI-RET-STORING-OPTION 0402 %%ADI-PREVIOUS-ADI-FLAG 1701 %%ADI-TYPE 0002))
    (DEFCONST ADI-STORING-OPTIONS '(ADI-ST-P ADI-ST-Q ADI-ST-R))
    (DEFCONST ADI-KINDS '(ADI-K0 ADI-K1))
    (DEFCONST MICRO-STACK-FIELDS-VALUES '(%%US-ALPHA 0401 %%US-BETA 0002 %%US-GAMMA 0000))
    (DEFCONST M-FLAGS-FIELDS-VALUES '(%%M-FLAGS-ONE 0002 %%M-FLAGS-TWO 0201 %%M-FLAGS-THREE 0501))
    (DEFCONST M-ERROR-SUBSTATUS-FIELDS-VALUES '(%%M-ESUBS-X 0101 %%M-ESUBS-Y 0001))
    (DEFCONST SG-STATE-FIELD-VALUES '(%%SG-ST-IN-SWAPPED-STATE 1101))
    (DEFUN ASSIGN-MINI ()
      (SI::ASSIGN-VALUES ADI-STORING-OPTIONS 0 1)
      (SI::ASSIGN-VALUES ADI-KINDS))
  LISP

  ACCESSORS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFSUBST RP-W-ONE (PDL AT) (AREF PDL (+ AT %LP-CALL-STATE)))
    (DEFSUBST RP-W-TWO (PDL AT) (AREF PDL (+ AT %LP-EXIT-STATE)))
    (DEFINE-RP-MACROS ((RP-SPOT %%LP-EXS-SPOT) (RP-ODD %%LP-CLS-HOP)) RP-W-TWO)
    (DEFINE-RP-MACROS ((RP-HOP %%LP-CLS-HOP) (RP-GONE %%LP-CLS-NOWHERE)) RP-W-ONE)
  LISP

  PARAMETERS = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ MINI-PARAMETERS '(
    (DEF-DATA-FIELD %%-PPBXA 1 4)
    #+CADR (DEF-DATA-FIELD %%-PPBXB 2 0)
    #+LAMBDA (DEF-DATA-FIELD %%-PPBXC 3 0)
    (DEF-DATA-FIELD M-OTHER 1 0)
    M-FLAGS (0)
      (DEF-NEXT-FIELD M-A1 2 M-FLAGS)
      (DEF-NEXT-BIT M-A2 M-FLAGS)
      (DEF-NEXT-BIT M-A3 M-ERROR-SUBSTATUS)
      (DEF-NEXT-FIELD M-A4 2 M-FLAGS)
      (DEF-NEXT-BIT M-A5 M-ERROR-SUBSTATUS)
    ))
  LISP

  CALLS = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ MINI-CALLS '(
    QMMPOP (JUMP MVR)
    MVR (JUMP QRAD1R)
    MLLV (JUMP SBPL-ADI)
    QRAD1R (JUMP BBLKP3)
    SBPL-ADI (JUMP MLLV)
    BBLKP3 (JUMP QMMPOP)
    ))
  LISP

  MACROCODE = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ MINI-MACRO '(
    (NO-OP)
    QBND4 (NO-OP)
    QBND4-CLOSURE (NO-OP)
    ))
  LISP

  STACK_GROUPS = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ MINI-SG '(
    SGENT5 (NO-OP)
    SGVSP (NO-OP)
    SGLV3 (NO-OP)
    ))
  LISP

  TEXTS = { F::CONSTANTS => CONSTANTS, F::ACCESSORS => ACCESSORS, F::PARAMETERS => PARAMETERS,
            F::CALL_MICROCODE => CALLS, F::MACROCODE => MACROCODE, F::STACK_GROUPS => STACK_GROUPS }.freeze

  def files(changes = {})
    TEXTS.merge(changes).map do |path, text|
      P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **F::SOURCES.fetch(path))
    end
  end

  def table(changes = {}) = F.extract(*files(changes))

  def entries(section, changes = {}) = table(changes).fetch(section).fetch("entries")

  def named(section, name, changes = {}) = entries(section, changes).find { _1.fetch("name") == name }

  def refuse(changes, pattern)
    error = assert_raises(P::ExtractError) { table(changes) }
    assert_match pattern, error.message
  end

  def constants(from, to) = { F::CONSTANTS => CONSTANTS.sub(from, to) }

  def test_sections_come_in_a_fixed_order
    assert_equal F::ORDER, table.keys
  end

  def test_call_block_words_are_indexed_from_the_frame_pointer
    assert_equal [["%LP-ENTRY-STATE", 2], ["%LP-CALL-STATE", 1], ["%LP-FEF", 0], ["%LP-EXIT-STATE", -1],
                  ["%LP-SPARE", -2]],
                 entries("call_block").map { _1.values_at("name", "value") }
  end

  def test_call_block_layout_derives_length_frame_pointer_and_first_argument
    layout = table.fetch("call_block_layout")
    assert_equal ["derived", 5, "%LP-FEF", -2, 3],
                 layout.values_at("status", "words", "frame_pointer", "lowest_index", "first_argument")
    assert_equal [["%LP-CALL-BLOCK-LENGTH", 5], ["LLPFRM", 6], ["%LP-INITIAL-LOCAL-BLOCK-OFFSET", 7],
                  ["LINEAR-PDL-QS", 3]],
                 layout.fetch("derived_from").map { [_1.fetch("name"), _1.dig("citation", "line")] }
    refute layout.key?("conflicts_with")
  end

  def test_call_block_layout_disagreements_are_unverified
    layout = table(constants("LLPFRM 5", "LLPFRM 4")).fetch("call_block_layout")
    assert_equal ["unverified", [{ "name" => "LLPFRM", "line" => 6 }]], layout.values_at("status", "conflicts_with")
    layout = table(constants("OFFSET 3)", "OFFSET 1)")).fetch("call_block_layout")
    assert_equal [{ "name" => "%LP-INITIAL-LOCAL-BLOCK-OFFSET", "line" => 7 }], layout.fetch("conflicts_with")
  end

  def test_call_block_numbering_must_give_a_run_of_indexes_with_a_frame_pointer
    refuse(constants("LINEAR-PDL-QS 0 2 -1", "LINEAR-PDL-QS 1 2 -1"), /not numbered with shift 0/)
    refuse(constants("LINEAR-PDL-QS 0 2 -1", "LINEAR-PDL-QS 0 2 -2"), /run of distinct indexes/)
    refuse(constants("LINEAR-PDL-QS 0 2 -1", "LINEAR-PDL-QS 0 5 -1"), /no LINEAR-PDL-QS word has index 0/)
    refuse(constants("(LENGTH LINEAR-PDL-QS)", "5"), /is not \(LENGTH LINEAR-PDL-QS\)/)
    refuse(constants("LLPFRM 5", "LLPFRM FIVE"), /LLPFRM is not an integer constant/)
  end

  def test_state_fields_name_their_word_by_prefix
    assert_equal [["%%LP-EXS-SPOT", "%LP-EXIT-STATE", 0, 10], ["%%LP-CLS-HOP", "%LP-CALL-STATE", 10, 3]],
                 entries("state_fields").values_at(0, 3).map { _1.values_at("name", "word", "position", "size") }
    refuse(constants("%%LP-EXS-SPOT", "%%LP-XYZ-SPOT"), /%%LP-XYZ-SPOT is not a field of a LINEAR-PDL-QS word/)
    refuse(constants("%%LP-EXS-SPOT 0012", "%LP-EXS-SPOT 12"), /%LP-EXS-SPOT is not a field/)
  end

  def test_a_relative_field_is_placed_within_its_outer_field
    inner = named("state_fields", "%%LP-ENS-UNSAFE-REST-ARG-1")
    assert_equal ["%%LP-ENS-NUM-ARGS-AND-UNSAFE-FLAG", 7], inner.values_at("within", "word_position")
    refuse(constants("UNSAFE-REST-ARG-1 0401", "UNSAFE-REST-ARG-1 0601"), /does not lie within/)
    refuse(constants("NUM-ARGS-AND-UNSAFE-FLAG", "NUM-ARGS-OTHER"), /does not lie within/)
  end

  def test_a_name_defined_twice_is_refused
    refuse(constants("%%LP-CLS-HOP 1203", "%%LP-CLS-HOP 1203 %%LP-CLS-HOP 1103"), /%%LP-CLS-HOP is defined twice/)
    refuse(constants("%%SPECPDL-BLOCK-START-FLAG 2101", "%%ADI-TYPE 2101"), /%%ADI-TYPE is defined twice/)
    refuse({ F::ACCESSORS => ACCESSORS.sub("(RP-GONE", "(RP-SPOT") }, /RP-SPOT is defined twice/)
  end

  def test_accessors_read_the_word_of_their_word_macro
    spot, odd, hop, gone = entries("accessors")
    assert_equal ["RP-SPOT", "%LP-EXIT-STATE", "RP-W-TWO", 0, 10, 4],
                 spot.values_at("name", "word", "word_macro", "position", "size").push(spot.dig("citation", "line"))
    assert_equal [["%LP-CALL-STATE", nil]], [hop.values_at("word", "status")]
    assert_equal ["unverified", [{ "name" => "%%LP-CLS-HOP", "line" => 12 }]], odd.values_at("status", "conflicts_with")
    assert_equal "unverified", gone.fetch("status")
    assert_match(/%%LP-CLS-NOWHERE is not defined/, gone.fetch("confirm"))
  end

  def test_malformed_accessors_are_refused
    refuse({ F::ACCESSORS => ACCESSORS.sub("(+ AT %LP-CALL-STATE)", "(- AT %LP-CALL-STATE)") },
           /RP-W-ONE does not read a LINEAR-PDL-QS word/)
    refuse({ F::ACCESSORS => ACCESSORS.sub("%LP-EXIT-STATE)))", "%LP-OTHER)))") }, /RP-W-TWO does not read/)
    refuse({ F::ACCESSORS => ACCESSORS.sub("(RP-SPOT %%LP-EXS-SPOT)", "(RP-SPOT)") }, /entry is not \(name field\)/)
    refuse({ F::ACCESSORS => "#{ACCESSORS}(PROGN (DEFINE-RP-MACROS () RP-W-ONE))\n" }, /conditional, quoted or nested/)
    refuse({ F::ACCESSORS => ACCESSORS.gsub(/^\(DEFINE-RP-MACROS.*\n/, "") }, /no DEFINE-RP-MACROS form/)
    refuse({ F::ACCESSORS => ACCESSORS.sub("DEFSUBST RP-W-ONE", "DEFSUBST RP-W-UNO") }, /0 DEFSUBST forms for RP-W-ONE/)
  end

  def test_adi_values_are_codes_of_their_field
    kinds = table.fetch("adi_kinds")
    assert_equal ["ADI-KINDS", "%%ADI-TYPE"], kinds.values_at("list", "field")
    assert_equal [1, 2, 3], entries("adi_storing_options").map { _1.fetch("code") }
    refuse(constants("ADI-ST-R)", "ADI-ST-R ADI-ST-S)"),
           /ADI-STORING-OPTIONS: codes are not distinct values of the 2-bit field/)
    refuse(constants("(SI::ASSIGN-VALUES ADI-KINDS)", "(SI::ASSIGN-VALUES ADI-KINDS 1)"), /ADI-KINDS: codes are not/)
    refuse(constants("(SI::ASSIGN-VALUES ADI-KINDS)", "(SI::ASSIGN-VALUES-INIT-DELTA ADI-KINDS 0 1 0)"),
           /ADI-KINDS: codes are not distinct/)
    refuse(constants("%%ADI-TYPE 0002", "%%ADI-KIND 0002"), /ADI-KINDS has no field in ADI-FIELD-VALUES/)
  end

  def test_adi_layout_lies_below_the_call_block_and_cites_its_labels
    layout = table.fetch("adi_layout")
    assert_equal ["unverified", -3, 2], layout.values_at("status", "highest_word", "words_per_entry")
    assert_equal [["SBPL-ADI", 7], ["MVR", 4], ["QRAD1R", 6]],
                 layout.fetch("citations").map { [_1.fetch("label"), _1.dig("citation", "line")] }
    assert_equal F::CALL_MICROCODE, layout.dig("citations", 0, "citation", "file")
  end

  def test_prose_needs_its_labels_and_fields
    refuse({ F::CALL_MICROCODE => CALLS.sub("MVR (JUMP", "MVX (JUMP") }, /0 labels MVR, expected 1/)
    refuse({ F::MACROCODE => MACROCODE.sub("(NO-OP)\n", "QBND4\n") }, /2 labels QBND4, expected 1/)
    refuse(constants("%%ADI-PREVIOUS-ADI-FLAG", "%%ADI-PRIOR-FLAG"), /%%ADI-PREVIOUS-ADI-FLAG not defined/)
  end

  def test_special_pdl_records_name_defined_fields_and_cite_their_microcode
    section = table.fetch("special_pdl_records")
    assert_equal [[F::STACK_GROUPS, 5], [F::STACK_GROUPS, 4]],
                 section.fetch("citations").map { _1.fetch("citation").values_at("file", "line") }
    binding, saved = section.fetch("records")
    assert_equal [2, %w[%%SPECPDL-BLOCK-START-FLAG %%SPECPDL-CLOSURE-BINDING %%SG-ST-IN-SWAPPED-STATE]],
                 binding.values_at("words", "fields")
    assert_equal [[F::MACROCODE, 5], [F::MACROCODE, 4], [F::CALL_MICROCODE, 8], [F::STACK_GROUPS, 5],
                  [F::STACK_GROUPS, 3]],
                 binding.fetch("citations").map { _1.fetch("citation").values_at("file", "line") }
    assert_nil saved.fetch("words")
    refuse(constants("%%SPECPDL-CLOSURE-BINDING 2201 ", ""), /%%SPECPDL-CLOSURE-BINDING not defined/)
    refuse(constants("%%SG-ST-IN-SWAPPED-STATE", "%%SG-ST-OTHER"), /%%SG-ST-IN-SWAPPED-STATE not defined/)
    refuse({ F::STACK_GROUPS => STACK_GROUPS.sub("SGVSP", "SGVSQ") }, /0 labels SGVSP, expected 1/)
  end

  def test_micro_stack_fields_are_matched_with_the_cadr_microcode_bits
    alpha, beta, gamma = entries("micro_stack_fields")
    assert_equal [["%%-PPBXA"], nil], alpha.values_at("microcode", "status")
    assert_equal ["%%-PPBXB"], beta.fetch("microcode")
    assert_equal [[], "unverified"], gamma.values_at("microcode", "status")
    assert_empty table.fetch("micro_stack_fields").fetch("microcode_only")
    only = table({ F::PARAMETERS => PARAMETERS.sub("%%-PPBXA 1 4", "%%-PPBXA 1 5") }).fetch("micro_stack_fields")
    assert_equal [["%%-PPBXA", 5, 1, 3]],
                 only.fetch("microcode_only").map { _1.values_at("name", "position", "size").push(_1.dig("citation", "line")) }
  end

  def test_register_fields_are_placed_one_after_another
    one, two, three = entries("m_flags_fields")
    assert_equal [["M-A1"], ["M-A2"]], [one, two].map { _1.fetch("microcode") }
    assert_equal "unverified", three.fetch("status")
    assert_equal [["M-A4", 3, 2]], table.dig("m_flags_fields", "microcode_only").map { _1.values_at("name", "position", "size") }
    assert_equal [["%%M-ESUBS-X", ["M-A5"]], ["%%M-ESUBS-Y", ["M-A3"]]],
                 entries("error_substatus_fields").map { _1.values_at("name", "microcode") }
  end

  def test_malformed_microcode_fields_are_refused
    refuse({ F::PARAMETERS => PARAMETERS.sub("M-A4 2 M-FLAGS", "M-A4 37 M-FLAGS") }, /M-FLAGS has more than 32 bits/)
    refuse({ F::PARAMETERS => PARAMETERS.sub("M-A4 2 M-FLAGS", "M-A4 X M-FLAGS") }, /malformed field of M-FLAGS/)
    refuse({ F::PARAMETERS => PARAMETERS.gsub(/M-(A3|A5) M-ERROR-SUBSTATUS/, 'M-\1 M-OTHER') },
           /no DEF-NEXT-BIT or DEF-NEXT-FIELD of M-ERROR-SUBSTATUS/)
    refuse({ F::PARAMETERS => PARAMETERS.sub("%%-PPBXA 1 4", "%%-PPBXA 1 40") }, /%%-PPBXA is not \(DEF-DATA-FIELD/)
    refuse({ F::PARAMETERS => PARAMETERS.sub("#+CADR", "#+OTHER") }, /feature is not one of/)
    refuse({ F::PARAMETERS => PARAMETERS.gsub("%%-PPBX", "%%-QQX") }, /no DEF-DATA-FIELD %%-PPB/)
    refuse({ F::PARAMETERS => PARAMETERS.sub("  (DEF-NEXT-BIT M-A2", "  (RESET-BIT-POINTER M-FLAGS)\n  (DEF-NEXT-BIT M-A2") },
           /M-FLAGS's bit pointer is reset among its fields/)
    refuse(constants("%%M-FLAGS-TWO 0201", "%M-FLAGS-TWO 4"), /%M-FLAGS-TWO is not a byte specifier/)
  end

  def test_a_bit_pointer_reset_after_the_fields_is_accepted
    after = PARAMETERS.sub("    ))\n", "  (RESET-BIT-POINTER M-FLAGS)\n    ))\n")
    assert_equal [["M-A1"], ["M-A2"]], entries("m_flags_fields", { F::PARAMETERS => after }).first(2).map { _1.fetch("microcode") }
  end

  def test_document_dumps_deterministically_as_ascii
    archive = Data.define(:name, :sha256).new(name: "a.tar.gz", sha256: "0" * 64)
    dumped = P.dump(P.document(table: "frame", archive:, sections: table))
    assert_equal dumped, P.dump(P.document(table: "frame", archive:, sections: table))
    assert dumped.ascii_only?
  end
end
