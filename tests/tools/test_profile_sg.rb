# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/sg"

# Runs the sg extractor on invented miniatures of its five release files.
# The list, structure, label and register names are the ones the extractor
# looks for; the layouts are made up, and every microcode instruction is an
# invented (FAKE symbol...) form, since the extractor only looks at which
# symbols an instruction holds.
class TestProfileSg < Minitest::Test
  P = LM::Profile
  S = P::Sg
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8 -*-
    (DEFCONST STACK-GROUP-HEAD-LEADER-QS '(
      SG-ALPHA
      SG-STATE
      SG-PDL-PHASE
      SG-AC-X
      SG-TRAP-MICRO-PC
      SG-SAVED-M-FLAGS
      SG-AP
      SG-SAVED-QLARYL
      SG-PREVIOUS-STACK-GROUP
      SG-AC-1
      SG-REGULAR-PDL-POINTER
      SG-CALLING-ARGS-NUMBER
      SG-SAVED-VMA
      SG-IPMARK
      SG-CALLING-ARGS-POINTER
      SG-AC-2
      SG-SPECIAL-PDL-POINTER
      SG-SAVED-QLARYH
      SG-TRAP-AP-LEVEL
      SG-VMA-M1-M2-TAGS
      SG-OMEGA))
    (DEFCONST SG-STATE-FIELD-VALUES '(%%SG-ST-CURRENT-STATE 0003 %%SG-ST-INST-DISP 0301 %%SG-ST-LONELY 0401))
    (DEFCONST SG-STATES '(SG-STATE-IDLE SG-STATE-BUSY))
    (DEFCONST SG-INST-DISPATCHES '(SG-PLAIN-DISPATCH SG-ODD-DISPATCH))
    (DEFCONST SPECIAL-PDL-LEADER-QS '(SPECIAL-PDL-OWNER))
    (DEFCONST REG-PDL-LEADER-QS '(REG-PDL-OWNER))
    (DEFCONST M-FLAGS-FIELDS-VALUES '(%%M-FLAGS-QUUX 0201))
    (DEFUN ASSIGN-THEM ()
      (SI::ASSIGN-VALUES STACK-GROUP-HEAD-LEADER-QS 0)
      (SI::ASSIGN-VALUES SG-STATES 0)
      (SI::ASSIGN-VALUES SG-INST-DISPATCHES 0)
      (SI::ASSIGN-VALUES SPECIAL-PDL-LEADER-QS 0)
      (SI::ASSIGN-VALUES REG-PDL-LEADER-QS 0))
  LISP

  STRUCTURES = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8 -*-
    (DEFSTRUCT (STACK-GROUP :ARRAY-LEADER (:CONC-NAME SG-) (:CONSTRUCTOR NIL))
      (ALPHA NIL :DOCUMENTATION "first")
      ((STATE)
       (CURRENT-STATE (BYTE 3 0) 0)
       (DISPATCH (BYTE 1 3))
       (STRAY (BYTE 1 10.)))
      PDL-PHASE AC-X TRAP-MICRO-PC
      ((SAVED-M-FLAGS) (QUUX %%M-FLAGS-QUUX))
      AP SAVED-QLARYL PREVIOUS-STACK-GROUP AC-1 REGULAR-PDL-POINTER CALLING-ARGS-NUMBER
      SAVED-VMA IPMARK CALLING-ARGS-POINTER AC-2 SPECIAL-PDL-POINTER SAVED-QLARYH
      TRAP-AP-LEVEL VMA-M1-M2-TAGS
      ZETA)
    (DEFSTRUCT (REGULAR-PDL :ARRAY-LEADER) REG-PDL-OWNER)
    (DEFSTRUCT (SPECIAL-PDL :ARRAY-LEADER (:ALTERANT NIL)) SPECIAL-PDL-HOLDER)
    (DEFCONST SG-ACCUMULATORS '(SG-AC-X))
  LISP

  MICROCODE = <<~LISP
    ;-*-MIDAS-*-
    (SETQ UC-MINI '(
    SGLV	(FAKE M-4 C-PDL-BUFFER-POINTER-PUSH)
    	(FAKE DTP-LOCATIVE VMA C-PDL-BUFFER-POINTER-PUSH)
    SGLV0	(FAKE M-GARBAGE C-PDL-BUFFER-POINTER-PUSH)
    	(FAKE M-FLAGS C-PDL-BUFFER-POINTER-PUSH)
    SGLV2	(FAKE A-QLARYH C-PDL-BUFFER-POINTER-PUSH)
    	(FAKE A-TRAP-MICRO-PC C-PDL-BUFFER-POINTER-PUSH)
    	(FAKE MLLV)
    	(FAKE A-IPMARK M-K)
    	(FAKE A-SG-STATE C-PDL-BUFFER-POINTER-PUSH)
    	(FAKE VMA (PLUS 2 (EVAL SG-STATE)))
    	(FAKE M-B (DIFFERENCE (EVAL SG-VMA-M1-M2-TAGS) (EVAL SG-STATE)))
    SGENT	(FAKE M-B (DIFFERENCE (EVAL SG-VMA-M1-M2-TAGS) (EVAL SG-STATE)))
    	(FAKE READ-MEMORY-DATA PDL-BUFFER-POINTER)
    	(FAKE C-PDL-BUFFER-POINTER-POP A-SG-STATE)
    	(FAKE M-K A-IPMARK)
    SGENT1	(FAKE %%SG-ST-INST-DISP)
    	(FAKE A-MAIN-DISPATCH)
    	(FAKE QMMPOP %%LP-EXS-MICRO-STACK-SAVED)
    	(FAKE C-PDL-BUFFER-POINTER-POP A-TRAP-MICRO-PC)
    	(FAKE C-PDL-BUFFER-POINTER-POP A-QLARYH)
    	(FAKE C-PDL-BUFFER-POINTER-POP M-FLAGS)
    	(FAKE SGENT2 (EVAL SG-STATE-BUSY))
    SGENT2	(FAKE M-ZERO)
    SGENT0	(FAKE C-PDL-BUFFER-POINTER-POP M-GARBAGE)
    	(FAKE C-PDL-BUFFER-POINTER-POP M-1)
    ))
  LISP

  TRAP = <<~LISP
    (SETQ UC-MINI-TRAP '(
    TRAP	(FAKE MICRO-STACK-DATA-POP M-T)
    	(FAKE A-TRAP-MICRO-PC M-T)
    	(FAKE %%SG-ST-INST-DISP)
    ))
  LISP

  LEAVE = <<~LISP
    (SETQ UC-MINI-LEAVE '(
    MLLV	(FAKE MICRO-STACK-POINTER)
    MLLV1	(FAKE %%LP-EXS-MICRO-STACK-SAVED M-C)
    QMEX1A	(FAKE %%LP-EXS-MICRO-STACK-SAVED QMMPOP)
    XTHRW1B	(FAKE QMMPOP %%LP-EXS-MICRO-STACK-SAVED)
    MMCAL4	(FAKE MLLV)
    ))
  LISP

  TEXTS = { S::CONSTANTS => CONSTANTS, S::STRUCTURES => STRUCTURES, S::MICROCODE => MICROCODE, S::TRAP => TRAP,
            S::LEAVE => LEAVE }.freeze

  def files(changes = {}) =
    TEXTS.merge(changes).map do |path, text|
      P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **S::SOURCES.fetch(path))
    end

  def table(changes = {}) = S.extract(*files(changes))

  def entries(section, changes = {}) = table(changes).fetch(section).fetch("entries")

  def named(section, name) = entries(section).find { _1.fetch("name") == name }

  def edit(path, from, to) = { path => TEXTS.fetch(path).sub(from) { to } }

  def refuse(changes, pattern)
    error = assert_raises(P::ExtractError) { table(changes) }
    assert_match pattern, error.message
  end

  def test_sections_come_in_a_fixed_order
    assert_equal S::ORDER, table.keys
  end

  def test_leader_words_are_numbered_from_zero
    leader = entries("leader")
    assert_equal %w[SG-ALPHA SG-STATE], leader.first(2).map { _1.fetch("name") }
    assert_equal (0..20).to_a, leader.map { _1.fetch("code") }
    assert_equal 3, leader.first.dig("citation", "line")
  end

  def test_structure_slots_are_leader_words_named_by_accessor
    structure = table.fetch("structure")
    assert_equal "SG-", structure.fetch("conc_name")
    assert_equal [["SG-ALPHA", 0], ["SG-STATE", 1], ["SG-PDL-PHASE", 2]],
                 structure.fetch("entries").first(3).map { _1.values_at("name", "index") }
    assert_equal 3, structure.fetch("entries").first.dig("citation", "line")
  end

  def test_agreeing_words_carry_no_status
    assert_nil named("leader", "SG-STATE")["status"]
    assert_nil named("structure", "SG-ALPHA")["status"]
  end

  def test_a_name_disagreement_keeps_both_sides_unverified
    omega = named("leader", "SG-OMEGA")
    zeta = named("structure", "SG-ZETA")
    assert_equal ["unverified", "unverified"], [omega, zeta].map { _1.fetch("status") }
    assert_equal ["SG-ZETA", "sys/sys2/sgdefs.lisp"], omega.fetch("conflicts_with").first
                                                         .then { [_1.fetch("name"), _1.dig("citation", "file")] }
    assert_equal "SG-OMEGA", zeta.dig("conflicts_with", 0, "name")
    assert_match(/\AE7: /, omega.fetch("confirm"))
  end

  def test_a_word_one_side_lacks_points_at_the_other_list
    longer = edit(S::STRUCTURES, "ZETA)", "ZETA EXTRA)")
    extra = entries("structure", longer).last
    assert_equal ["SG-EXTRA", 21, "unverified"], extra.values_at("name", "index", "status")
    assert_equal "STACK-GROUP-HEAD-LEADER-QS", extra.dig("conflicts_with", 0, "name")
  end

  def test_byte_fields_read_byte_forms_and_byte_specifier_symbols
    state = named("structure", "SG-STATE").fetch("fields")
    assert_equal [["SG-CURRENT-STATE", 0, 3], ["SG-DISPATCH", 3, 1], ["SG-STRAY", 10, 1]],
                 state.map { _1.values_at("name", "position", "size") }
    quux = named("structure", "SG-SAVED-M-FLAGS").fetch("fields").first
    assert_equal ["SG-QUUX", 2, 1, "%%M-FLAGS-QUUX"], [*quux.values_at("name", "position", "size"),
                                                       quux.dig("byte_specifier", "name")]
    assert_equal 29, quux.dig("byte_specifier", "citation", "line")
  end

  def test_state_fields_pair_with_the_state_word_by_position_and_size
    fields = entries("state_fields")
    assert_equal [["%%SG-ST-CURRENT-STATE", "SG-CURRENT-STATE"], ["%%SG-ST-INST-DISP", "SG-DISPATCH"]],
                 fields.first(2).map { _1.values_at("name", "accessor") }
    lonely = fields.last
    assert_equal ["unverified", "SG-STATE"], [lonely.fetch("status"), lonely.dig("conflicts_with", 0, "name")]
    stray = named("structure", "SG-STATE").fetch("fields").last
    assert_equal ["unverified", "SG-STATE-FIELD-VALUES"], [stray.fetch("status"), stray.dig("conflicts_with", 0, "name")]
    assert_equal "%%SG-ST-CURRENT-STATE", named("structure", "SG-STATE").fetch("fields").first.fetch("field")
  end

  def test_pdl_structures_without_conc_name_use_slot_names
    assert_equal "", table.dig("regular_pdl_structure", "conc_name")
    assert_nil entries("regular_pdl_structure").first["status"]
    holder = entries("special_pdl_structure").first
    assert_equal ["SPECIAL-PDL-HOLDER", "unverified", "SPECIAL-PDL-OWNER"],
                 [holder.fetch("name"), holder.fetch("status"), holder.dig("conflicts_with", 0, "name")]
  end

  def test_coded_lists_name_their_field_and_must_fit_it
    assert_equal "%%SG-ST-CURRENT-STATE", table.dig("states", "field")
    assert_equal [0, 1], entries("inst_dispatches").map { _1.fetch("value") }
    refuse(edit(S::CONSTANTS, "SG-ODD-DISPATCH)", "SG-ODD-DISPATCH SG-THIRD-DISPATCH)"),
           /SG-INST-DISPATCHES: 2 does not fit %%SG-ST-INST-DISP/)
    refuse(edit(S::CONSTANTS, "%%SG-ST-CURRENT-STATE 0003 ", ""), /%%SG-ST-CURRENT-STATE is not defined/)
  end

  def test_saved_block_is_derived_from_the_block_counts_and_addresses
    block = table.fetch("saved_block")
    assert_equal ["derived", 1, 19, 19, 2],
                 [block.fetch("status"), block.dig("first", "index"), block.dig("last", "index"),
                  block.fetch("words"), block.fetch("leader_offset")]
    assert_equal [["SGLV2", 13], ["SGENT", 14], ["SGLV2", 12]],
                 block.fetch("derived_from").map { [_1.fetch("label"), _1.dig("citation", "line")] }
    assert_match(/\AE7: /, block.fetch("confirm"))
  end

  def test_saved_block_forms_must_agree_and_name_leader_words
    refuse(edit(S::MICROCODE, "SGENT\t(FAKE M-B (DIFFERENCE (EVAL SG-VMA-M1-M2-TAGS)",
                "SGENT\t(FAKE M-B (DIFFERENCE (EVAL SG-SAVED-VMA)"), /2 block extents, expected 1/)
    refuse(edit(S::MICROCODE, "(PLUS 2 (EVAL SG-STATE))", "(PLUS 2 (EVAL SG-NOWHERE))"),
           /SG-NOWHERE is not a stack-group leader word/)
    refuse(edit(S::MICROCODE, "SGENT2\t(FAKE M-ZERO)", "SGENT2\t(FAKE M-ZERO (PLUS 3 (EVAL SG-ALPHA)))"),
           /2 leader offsets/)
    refuse(edit(S::MICROCODE, "(PLUS 2 ", "(PLUS 0 "), /leader offset 0 is not positive/)
    refuse({ S::MICROCODE => MICROCODE.gsub("(EVAL SG-VMA-M1-M2-TAGS)", "(EVAL SG-ALPHA)") },
           /block ends before it starts/)
  end

  def test_saved_state_finds_each_site
    state = entries("saved_state")
    assert_equal S::SAVED_STATE.map(&:name), state.map { _1.fetch("name") }
    trap = named("saved_state", "trap_micro_pc")
    assert_equal [["SG-TRAP-MICRO-PC"], true], trap.values_at("leader_words", "microcode")
    assert_equal [["set", 2], ["set", 3], ["saved", 8], ["restored", 21]],
                 trap.fetch("sites").map { [_1.fetch("role"), _1.dig("citation", "line")] }
    assert_equal "sys/ucadr/uc-interrupt.lisp", trap.dig("sites", 0, "citation", "file")
    assert_equal [["SG-AC-X"], "SG-ACCUMULATORS"], named("saved_state", "accumulators").values_at("leader_words", "list")
    assert_equal false, named("saved_state", "linkage").fetch("microcode")
  end

  def test_saved_state_covers_the_saved_block_once
    refuse(edit(S::STRUCTURES, "'(SG-AC-X)", "'(SG-ALPHA)"), /missing SG-AC-X; outside or repeated SG-ALPHA/)
    refuse(edit(S::STRUCTURES, "'(SG-AC-X)", "'(SG-AC-X SG-AC-1)"), /once: outside or repeated SG-AC-1\z/)
    refuse(edit(S::STRUCTURES, "'(SG-AC-X)", "'(SG-AC-X 7)"), /SG-ACCUMULATORS: expected a symbol/)
  end

  def test_a_missing_or_ambiguous_site_is_refused
    refuse(edit(S::MICROCODE, "(FAKE MLLV)", "(FAKE ELSEWHERE)"), /0 instructions under SGLV2 with MLLV/)
    refuse(edit(S::MICROCODE, "(FAKE MLLV)", "(FAKE MLLV)\n\t(FAKE MLLV)"), /2 instructions under SGLV2 with MLLV/)
    refuse(edit(S::LEAVE, "MLLV1\t", "#+LAMBDA MLLV1\t"), /0 instructions under MLLV1/)
  end

  def test_microcode_references_list_defined_names_under_their_labels
    references = entries("microcode_references").map { _1.values_at("name", "label", "citation") }
                                                 .map { |name, label, citation| [name, label, citation.fetch("file")] }
    assert_includes references, ["SG-STATE", "SGLV2", S::MICROCODE]
    assert_includes references, ["SG-STATE-BUSY", "SGENT1", S::MICROCODE]
    assert_includes references, ["%%SG-ST-INST-DISP", "TRAP", S::TRAP]
    refute(references.any? { _1.first == "A-TRAP-MICRO-PC" })
    refuse(edit(S::MICROCODE, "(EVAL SG-STATE-BUSY)", "'(EVAL SG-STATE-BUSY)"),
           /SG-STATE-BUSY is under a conditional or quote/)
  end

  def test_structure_options_that_could_move_slots_are_refused
    refuse(edit(S::STRUCTURES, "(REGULAR-PDL :ARRAY-LEADER)", "(REGULAR-PDL :ARRAY-LEADER :NAMED)"),
           /REGULAR-PDL: option the table does not read/)
    refuse(edit(S::STRUCTURES, "(REGULAR-PDL :ARRAY-LEADER)", "(REGULAR-PDL :ARRAY-LEADER (:INCLUDE X))"),
           /option the table does not read/)
    refuse(edit(S::STRUCTURES, "(:CONC-NAME SG-)", "(:CONC-NAME NIL)"), /STACK-GROUP: option the table does not read/)
    refuse(edit(S::STRUCTURES, "(REGULAR-PDL :ARRAY-LEADER)", "(REGULAR-PDL :ARRAY)"), /not one :ARRAY-LEADER structure/)
    refuse(edit(S::STRUCTURES, "(:CONSTRUCTOR NIL)", "(:CONC-NAME X-)"), /more than one :CONC-NAME/)
  end

  def test_byte_fields_must_lie_within_a_word
    refuse(edit(S::STRUCTURES, "(BYTE 1 10.)", "(BYTE 1 32.)"), /\(BYTE 1 32\) is not within a 32-bit word/)
    refuse(edit(S::STRUCTURES, "(BYTE 1 10.)", "(BYTE 0 1)"), /\(BYTE 0 1\) is not within a 32-bit word/)
    refuse(edit(S::CONSTANTS, "%%M-FLAGS-QUUX 0201", "%%M-FLAGS-QUUX 3702"), /%%M-FLAGS-QUUX is not within a 32-bit word/)
    refuse(edit(S::CONSTANTS, "%%SG-ST-LONELY 0401", "%%SG-ST-LONELY 4001"), /%%SG-ST-LONELY is not within a 32-bit word/)
  end

  def test_malformed_structures_are_refused
    refuse(edit(S::STRUCTURES, "%%M-FLAGS-QUUX", "%%M-FLAGS-NONE"), /%%M-FLAGS-NONE is not a byte specifier/)
    refuse(edit(S::STRUCTURES, "(QUUX %%M-FLAGS-QUUX)", "(QUUX 7)"), /byte field is not/)
    refuse(edit(S::STRUCTURES, "ZETA)", "\"ZETA\")"), /slot is not a symbol/)
    refuse(edit(S::STRUCTURES, "((STATE)", "((STATUS)"), /no byte-field word SG-STATE/)
  end

  def test_repeated_or_conditional_structures_are_refused
    refuse({ S::STRUCTURES => "#{STRUCTURES}(DEFSTRUCT (REGULAR-PDL :ARRAY-LEADER) X)\n" },
           /2 DEFSTRUCT forms for REGULAR-PDL/)
    refuse({ S::STRUCTURES => "#{STRUCTURES}#+LAMBDA (DEFSTRUCT (REGULAR-PDL :ARRAY-LEADER) X)\n" },
           /DEFSTRUCT REGULAR-PDL is conditional, quoted or nested/)
  end

  def test_a_leader_list_not_numbered_from_zero_is_refused
    refuse(edit(S::CONSTANTS, "REG-PDL-LEADER-QS 0)", "REG-PDL-LEADER-QS 0 1)"), /REG-PDL-LEADER-QS is not numbered/)
  end

  def test_a_leader_list_naming_a_word_twice_is_refused
    refuse(edit(S::CONSTANTS, "SG-OMEGA))", "SG-STATE))"), /STACK-GROUP-HEAD-LEADER-QS names SG-STATE twice/)
  end

  def test_document_dumps_deterministically_as_ascii
    archive = Data.define(:name, :sha256).new(name: "a.tar.gz", sha256: "0" * 64)
    dumped = P.dump(P.document(table: "sg", archive:, sections: table))
    assert_equal dumped, P.dump(P.document(table: "sg", archive:, sections: table))
    assert dumped.ascii_only?
  end
end
