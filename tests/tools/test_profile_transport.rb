# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/transport"

# Runs the transport extractor on invented miniatures of its six release
# files. The list, field, label, table and modifier names are the ones the
# extractor looks for, and an I-ARG test has the one shape it reads; the
# data types, access kinds, I-ARG values, table contents and label order
# are made up, and every instruction the extractor does not inspect is an
# invented (FAKE symbol...) form.
class TestProfileTransport < Minitest::Test
  P = LM::Profile
  T = P::Transport
  Member = Data.define(:path, :bytes, :sha256)

  # Five invented data types: a trapping one, a pointer, an immediate, a
  # one-Q-forward and an external-value-cell pointer. 27 codes are unused.
  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8 -*-
    (DEFCONST Q-DATA-TYPES '(DTP-WILD DTP-POINTY DTP-PLAIN DTP-HOP DTP-LINK))
    (DEFUN ASSIGN-THEM ()
      (SI::ASSIGN-VALUES Q-DATA-TYPES 31))
  LISP

  # Each table lists its five data types (map bit clear, then set) and
  # fills the unused codes with REPEAT.
  PARAMETERS = <<~LISP
    (SETQ UC-PARAMETERS '(
    (DEF-DATA-FIELD Q-DATA-TYPE-PLUS-ONE-BIT 6 30)
    (DEF-DATA-FIELD Q-DATA-TYPE 5 31)
    (ASSIGN-EVAL NQZUSD (EVAL (- 32. (LENGTH Q-DATA-TYPES))))
    (ASSIGN STORE-CHECK (PLUS DISPATCH-ON-MAP-18 Q-DATA-TYPE-PLUS-ONE-BIT WRITE-MEMORY-DATA D-GC-WRITE-TEST))
    (ASSIGN TRANSPORT-HEAD (PLUS D-TRANSPORT DISPATCH-ON-MAP-19 Q-DATA-TYPE-PLUS-ONE-BIT (I-ARG 4)))
    (ASSIGN TRANSPORT-PEEK (PLUS (I-ARG 32) DISPATCH-ON-MAP-19 Q-DATA-TYPE-PLUS-ONE-BIT D-TRANSPORT))
    (ASSIGN TRANSPORT-BIND (PLUS (I-ARG 22) DISPATCH-ON-MAP-19 Q-DATA-TYPE-PLUS-ONE-BIT D-TRANSPORT-NO-EVCP))
    (ASSIGN TRANSPORT-LOOK (PLUS (I-ARG 3) Q-DATA-TYPE-PLUS-ONE-BIT DISPATCH-ON-MAP-19 D-TRANSPORT))
    (ASSIGN SOMETHING-ELSE (PLUS 3 4))
    (START-DISPATCH 6 P-BIT)
    D-GC-WRITE-TEST
      (R-BIT) (R-BIT)
      (INHIBIT-XCT-NEXT-BIT EXTRA-PDL-TRAP) (R-BIT)
      (R-BIT) (R-BIT)
      (STACK-CLOSURE-TRAP) (STACK-CLOSURE-TRAP)
      (R-BIT) (R-BIT)
      (REPEAT NQZUSD (R-BIT) (R-BIT))
    (END-DISPATCH)
    (START-DISPATCH 6 P-BIT)
    D-TRANSPORT-NO-EVCP
      (TRANS-TRAP) (TRANS-TRAP)
      (TRANS-OLD) (R-BIT)
      (R-BIT) (R-BIT)
      (TRANS-OLD0) (TRANS-OQF)
      (TRANS-OLD) (R-BIT)
      (REPEAT NQZUSD (TRANS-TRAP) (TRANS-TRAP))
    (END-DISPATCH)
    (START-DISPATCH 6 P-BIT)
    D-TRANSPORT
      (TRANS-TRAP) (TRANS-TRAP)
      (TRANS-OLD) (R-BIT)
      (R-BIT) (R-BIT)
      (TRANS-OLD0) (TRANS-OQF)
      (TRANS-OLDP-EVCP) (TRANS-EVCP)
      (REPEAT 66 (TRANS-TRAP))
    (END-DISPATCH)
    ))
  LISP

  TRANSPORTER = <<~LISP
    (SETQ UC-TRANSPORTER '(
    EXTRA-PDL-TRAP
      (JUMP-IF-BIT-SET-XCT-NEXT (BYTE-FIELD 1 0) READ-I-ARG EXTRA-PDL-TRAP-0)
    EXTRA-PDL-TRAP-0 (FAKE)
    EXTRA-PDL-TRAP-1
      (FAKE MD)
      (POPJ-IF-BIT-SET L2-MAP-EXTRA-PDL-META-BIT)
    TRANS-OQF
      (JUMP-IF-BIT-SET (BYTE-FIELD 1 3) READ-I-ARG TRANS-DROP-THROUGH)
      (CALL-IF-BIT-SET (BYTE-FIELD 1 2) READ-I-ARG ILLOP)
      (JUMP-XCT-NEXT TRANS-INVZ)
    TRANS-EVCP-1
      (JUMP-XCT-NEXT TRANS-DROP-THROUGH)
      (CALL-IF-BIT-SET (BYTE-FIELD 1 2) READ-I-ARG ILLOP)
    TRANS-TRAP
      (CALL-IF-BIT-CLEAR (BYTE-FIELD 1 4) READ-I-ARG TRANS-REALLY-TRAP)
    TRANS-DROP-THROUGH (FAKE)
    TRANS-SRP
      (JUMP-IF-BIT-SET (LISP-BYTE %%SELF-REF-MONITOR-FLAG) MD TRANS-MONITOR)
      (JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 0) READ-I-ARG TRANS-EVCP-1)
      (JUMP-IF-BIT-CLEAR (LISP-BYTE %%FAKE-FLAG) MD TRANS-FAKE)
    TRANS-FAKE (FAKE)
    TRANS-MONITOR
      (CALL-IF-BIT-SET READ-I-ARG (A-CONSTANT 40) TRANS-REALLY-TRAP)
      (FAKE VMA-START-READ ADD VMA)
    TRANS-EVCP
      (JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 0) READ-I-ARG TRANS-EVCP-1)
    TRANS-HFWD
    TRANS-INVZ (FAKE VMA-START-READ SELECTIVE-DEPOSIT VMA Q-ALL-BUT-POINTER)
    TRANS-BFWD
      (FAKE VMA-START-READ DPB READ-MEMORY-DATA Q-POINTER)
      (FAKE SUB VMA A-TRANS-VMA)
      (FAKE DTP-HEADER-FORWARD ILLOP)
      (FAKE SUB READ-MEMORY-DATA A-TEM1)
    TRANS-OLDP-EVCP
      (JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 1) READ-I-ARG TRANS-OLD0)
      (JUMP-IF-BIT-SET (BYTE-FIELD 1 0) READ-I-ARG TRANS-OLD0)
      (JUMP TRANS-EVCP-1)
    TRANS-REALLY-TRAP
      (ERROR-TABLE TRANS-TRAP)
      (FAKE MD)
    TRANS-OLD-HDR-FWD
      (FAKE)
      (DISPATCH L2-MAP-REPRESENTATION-TYPE D-TRANS-OLD-HDR-FWD)
    (START-DISPATCH 2 INHIBIT-XCT-NEXT-BIT)
    D-TRANS-OLD-HDR-FWD
      (TRANS-OLD-GC-FWD) (ILLOP) (TRANS-OLD-COPY) (P-BIT ILLOP)
    (END-DISPATCH)
    TRANS-OLD
      (JUMP-IF-BIT-SET (BYTE-FIELD 1 1) READ-I-ARG TRANS-DROP-THROUGH)
    TRANS-OLD0
      (POPJ-IF-BIT-SET-XCT-NEXT L2-MAP-OLDSPACE-META-BIT)
      (FAKE VMA)
      (DISPATCH Q-DATA-TYPE READ-MEMORY-DATA D-TRANS-OLD)
    (START-DISPATCH 5 INHIBIT-XCT-NEXT-BIT)
    D-TRANS-OLD
      (TRANS-OLD-COPY) (TRANS-OLD-GC-FWD) (TRANS-OLD-COPY) (TRANS-OLD-HDR-FWD) (TRANS-OLD-BODY-FWD)
      (REPEAT 33 (TRANS-OLD-COPY))
    (END-DISPATCH)
    TRANS-OLD-GC-FWD (FAKE)
    TRANS-OLD-COPY (FAKE)
    TRANS-OLD-BODY-FWD (FAKE)
    ))
  LISP

  PAGE_FAULT = <<~LISP
    (SETQ UC-PAGE-FAULT '(
    (DEF-DATA-FIELD MAP-OLDSPACE-META-BIT 1 19.)
    (DEF-DATA-FIELD MAP-EXTRA-PDL-META-BIT 1 18.)
    (DEF-DATA-FIELD MAP-ACCESS-STATUS-AND-META-BITS 10. 14.)
    GET-MAP-BITS
      (FAKE A-LOWEST-DIRECT-VIRTUAL-ADDRESS GET-MAP-BITS-1)
      (FAKE %%REGION-OLDSPACE-META-BIT %%REGION-EXTRA-PDL-META-BIT)
    GET-MAP-BITS-1 (FAKE MD-WRITE-MAP)
    PGF-L1A (FAKE VMA-WRITE-MAP MAP-WRITE-ENABLE-SECOND-LEVEL-WRITE)
    PGF-MAP-MISS (FAKE A-LOWEST-DIRECT-VIRTUAL-ADDRESS PGF-L2A)
    PGF-MM0
      ((FAKE) (A-CONSTANT 60))
      (FAKE VMA-WRITE-MAP MAP-ACCESS-STATUS-AND-META-BITS)
    PGF-L2A (FAKE)
    ))
  LISP

  STACK_CLOSURE = "(SETQ UC-STACK-CLOSURE '(\nSTACK-CLOSURE-TRAP (FAKE MD)\n))\n"
  HALT = "(SETQ UC-CADR '(\nILLOP (FAKE)\n))\n"

  TEXTS = { T::CONSTANTS => CONSTANTS, T::PARAMETERS => PARAMETERS, T::TRANSPORTER => TRANSPORTER,
            T::PAGE_FAULT => PAGE_FAULT, T::STACK_CLOSURE => STACK_CLOSURE, T::HALT => HALT }.freeze

  def files(changes = {})
    TEXTS.merge(changes).map do |path, text|
      P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **T::SOURCES.fetch(path))
    end
  end

  def table(changes = {}) = T.extract(*files(changes))

  def refuse(changes, pattern)
    error = assert_raises(P::ExtractError) { table(changes) }
    assert_match pattern, error.message
  end

  def edit(path, from, to)
    text = TEXTS.fetch(path)
    raise ArgumentError, "fixture has no #{from}" unless text.include?(from)

    { path => text.sub(from, to) }
  end

  def dispatch(label) = table.fetch("dispatches").find { _1.fetch("dispatch") == label }

  def kind(name) = table.fetch("access_kinds").fetch("entries").find { _1.fetch("name") == name }

  def actions(name, data_type)
    access = table.dig("actions", "entries").find { _1.fetch("access") == name }
    access.fetch("entries").find { _1.fetch("data_type") == data_type }
  end

  def action(name, data_type, map) = actions(name, data_type).fetch(map).except("handler")

  def test_sections_come_in_a_fixed_order
    assert_equal T::SECTIONS, table.keys
  end

  def test_dispatch_index_puts_the_map_bit_below_the_data_type
    index = table.fetch("dispatch_index")

    assert_equal "derived", index.fetch("status")
    assert_equal [25, 5], index.fetch("data_type_field").values_at("position", "size")
    assert_equal [24, 6], index.fetch("dispatch_field").values_at("position", "size")
  end

  def test_a_dispatch_field_that_is_not_the_data_type_and_one_bit_is_refused
    refuse(edit(T::PARAMETERS, "PLUS-ONE-BIT 6 30", "PLUS-ONE-BIT 6 27"), /not Q-DATA-TYPE and the bit below/)
  end

  def test_unused_data_types_are_the_codes_past_the_list
    unused = table.fetch("unused_data_types")

    assert_equal 27, unused.fetch("value")
    assert_equal "Q-DATA-TYPES", unused.dig("derived_from", 0, "name")
  end

  def test_an_unused_count_of_another_formula_is_refused
    refuse(edit(T::PARAMETERS, "(- 32. (LENGTH", "(- 31. (LENGTH"), /NQZUSD is not one/)
  end

  def test_repeat_fills_each_table_to_its_width
    entries = dispatch("D-TRANSPORT-NO-EVCP").fetch("entries")

    assert_equal 64, entries.size
    assert_equal [nil, 31, 1, "TRANS-TRAP"], entries.last.values_at("data_type", "code", "map_bit", "target")
  end

  def test_a_repeat_count_out_of_range_is_refused
    refuse(edit(T::PARAMETERS, "REPEAT 66", "REPEAT 1000"), /REPEAT count/)
  end

  def test_entries_are_keyed_by_data_type_and_map_bit
    entries = dispatch("D-TRANSPORT").fetch("entries")

    assert_equal ["DTP-POINTY", 1, 0, "TRANS-OLD"], entries[2].values_at("data_type", "code", "map_bit", "target")
    assert_equal ["DTP-POINTY", 1, 1, nil], entries[3].values_at("data_type", "code", "map_bit", "target")
    assert_equal 19, dispatch("D-TRANSPORT").fetch("map_bit")
  end

  def test_an_entry_with_a_target_and_r_bit_is_refused
    refuse(edit(T::PARAMETERS, "(R-BIT) (R-BIT)\n  (TRANS-OLD0) (TRANS-OQF)\n  (TRANS-OLDP-EVCP)",
                "(R-BIT FOO) (R-BIT)\n  (TRANS-OLD0) (TRANS-OQF)\n  (TRANS-OLDP-EVCP)"),
           /neither one target nor a drop-through/)
  end

  def test_access_kinds_record_i_arg_bits_map_bit_and_table
    assert_equal [26, [1, 3, 4], 19, "D-TRANSPORT", "read"],
                 kind("TRANSPORT-PEEK").values_at("i_arg", "i_arg_bits", "map_bit", "dispatch", "word")
    assert_equal ["D-GC-WRITE-TEST", 18, "written", 0],
                 kind("STORE-CHECK").values_at("dispatch", "map_bit", "word", "i_arg")
    assert_nil kind("SOMETHING-ELSE")
  end

  def test_an_access_kind_with_another_term_is_refused
    refuse(edit(T::PARAMETERS, "(I-ARG 4)", "(I-ARG 4) EXTRA"), /TRANSPORT-HEAD is not one dispatch/)
  end

  def test_an_i_arg_past_the_field_is_refused
    refuse(edit(T::PARAMETERS, "(I-ARG 4)", "(I-ARG 104)"), /TRANSPORT-HEAD is not one dispatch/)
  end

  def test_an_i_arg_bit_the_tables_handlers_do_not_read_is_refused
    refuse(edit(T::PARAMETERS, "WRITE-MEMORY-DATA D-GC-WRITE-TEST", "WRITE-MEMORY-DATA (I-ARG 2) D-GC-WRITE-TEST"),
           /STORE-CHECK sets I-ARG bits \[1\] no write_test handler reads/)
  end

  def test_an_access_kind_assigned_twice_is_refused
    refuse(edit(T::PARAMETERS, "ASSIGN TRANSPORT-HEAD", "ASSIGN TRANSPORT-PEEK"), /TRANSPORT-PEEK are assigned twice/)
  end

  def test_a_table_no_access_kind_names_is_refused
    refuse(edit(T::PARAMETERS, "WRITE-MEMORY-DATA D-GC-WRITE-TEST", "WRITE-MEMORY-DATA D-TRANSPORT"),
           /no access kind dispatches through D-GC-WRITE-TEST/)
  end

  def test_map_bits_come_from_the_page_fault_fields
    bits = table.fetch("map_bits").to_h { [_1.fetch("name"), _1.values_at("bit", "modifier")] }

    assert_equal({ "MAP-OLDSPACE-META-BIT" => [19, "DISPATCH-ON-MAP-19"],
                   "MAP-EXTRA-PDL-META-BIT" => [18, "DISPATCH-ON-MAP-18"] }, bits)
  end

  def test_handler_rules_are_the_i_arg_tests_of_their_blocks
    oqf = table.dig("handlers", "entries").find { _1.fetch("label") == "TRANS-OQF" }

    assert_equal [[3, "set", { "label" => "TRANS-DROP-THROUGH" }], [2, "set", { "label" => "ILLOP" }]],
                 oqf.fetch("rules").map { _1.values_at("i_arg_bit", "when", "then") }
    assert_equal [{ "action" => "forward", "forward" => "one_q" }, "TRANS-INVZ"],
                 oqf.values_at("otherwise", "continues_at")
  end

  def test_a_handler_whose_tests_differ_from_its_rules_is_refused
    refuse(edit(T::TRANSPORTER, "(BYTE-FIELD 1 3) READ-I-ARG", "(BYTE-FIELD 1 5) READ-I-ARG"),
           /tests at TRANS-OQF are not its rules/)
  end

  def test_a_handler_that_jumps_elsewhere_is_refused
    refuse(edit(T::TRANSPORTER, "(JUMP-XCT-NEXT TRANS-INVZ)", "(JUMP-XCT-NEXT TRANS-BFWD)"),
           /TRANS-OQF does not continue at TRANS-INVZ/)
  end

  def test_a_handler_that_falls_through_elsewhere_is_refused
    refuse(edit(T::TRANSPORTER, "TRANS-DROP-THROUGH (FAKE)", "TRANS-OTHER (FAKE)\nTRANS-DROP-THROUGH (FAKE)"),
           /TRANS-TRAP does not continue at TRANS-DROP-THROUGH/)
  end

  def test_another_instruction_reading_the_i_arg_is_refused
    refuse(edit(T::TRANSPORTER, "(FAKE VMA-START-READ ADD VMA)", "(FAKE READ-I-ARG ADD VMA)"), /not a test of one I-ARG bit/)
  end

  def test_a_trap_without_its_error_table_entry_is_refused
    refuse(edit(T::TRANSPORTER, "(ERROR-TABLE TRANS-TRAP)", "(ERROR-TABLE OTHER)"), /ERROR-TABLE TRANS-TRAP/)
  end

  def test_a_handler_jumping_to_the_trap_instead_of_calling_it_is_refused
    refuse(edit(T::TRANSPORTER, "(CALL-IF-BIT-CLEAR (BYTE-FIELD 1 4) READ-I-ARG TRANS-REALLY-TRAP)",
                "(JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 4) READ-I-ARG TRANS-REALLY-TRAP)"),
           /goes to TRANS-REALLY-TRAP without calling it/)
  end

  def test_a_handler_calling_the_trap_after_its_next_instruction_is_refused
    refuse(edit(T::TRANSPORTER, "(CALL-IF-BIT-CLEAR (BYTE-FIELD 1 4) READ-I-ARG TRANS-REALLY-TRAP)",
                "(CALL-IF-BIT-CLEAR-XCT-NEXT (BYTE-FIELD 1 4) READ-I-ARG TRANS-REALLY-TRAP)"),
           /goes to TRANS-REALLY-TRAP without calling it before the next instruction/)
  end

  def test_handlers_state_that_a_restarted_trap_continues_in_the_handler
    assert_match(/calls TRANS-REALLY-TRAP/, table.dig("handlers", "trap_restart"))
  end

  def test_i_arg_bits_name_the_handlers_testing_them_by_family
    bits = table.fetch("i_arg_bits").to_h { [[_1.fetch("family"), _1.fetch("bit")], _1] }

    assert_equal %w[TRANS-OLDP-EVCP TRANS-EVCP TRANS-SRP TRANS-MONITOR], bits.fetch(["transport", 0]).fetch("tested_by")
    assert_equal %w[EXTRA-PDL-TRAP], bits.fetch(["write_test", 0]).fetch("tested_by")
    assert_equal [], bits.fetch(["transport", 5]).fetch("tested_by")
  end

  def test_old_space_dispatches_name_each_targets_action
    old, header = table.dig("old_space", "dispatches")

    assert_equal %w[copy snap copy by_representation snap_through_header],
                 old.fetch("entries").first(5).map { _1.fetch("action") }
    assert_equal "DTP-POINTY", old.dig("entries", 1, "data_type")
    assert_equal %w[snap illegal copy illegal], header.fetch("entries").map { _1.fetch("action") }
    assert_equal "TRANS-OLD-HDR-FWD", header.dig("dispatched_at", "label")
  end

  def test_data_type_classes_follow_the_read_barrier
    classes = table.fetch("data_type_classes").to_h { [_1.fetch("data_type"), _1] }

    assert_equal ["pointer", { "D-TRANSPORT" => true, "D-TRANSPORT-NO-EVCP" => true }],
                 classes.fetch("DTP-POINTY").values_at("class", "read_barrier")
    assert_equal "returned", classes.fetch("DTP-PLAIN").fetch("class")
    assert_equal ["other", ["TRANS-TRAP"]], classes.fetch("DTP-WILD").values_at("class", "handlers")
  end

  def test_read_barrier_is_given_per_table
    change = edit(T::PARAMETERS, "(TRANS-OLD) (R-BIT)\n  (REPEAT NQZUSD", "(R-BIT) (R-BIT)\n  (REPEAT NQZUSD")
    link = table(change).fetch("data_type_classes").find { _1.fetch("data_type") == "DTP-LINK" }

    assert_equal({ "D-TRANSPORT" => true, "D-TRANSPORT-NO-EVCP" => false }, link.fetch("read_barrier"))
  end

  def test_a_plain_read_traps_on_a_trapping_type_and_transports_old_space
    assert_equal({ "action" => "trap", "error" => "TRANS-TRAP" }, action("TRANSPORT-HEAD", "DTP-WILD", "map_bit_set"))
    assert_equal({ "action" => "transport" }, action("TRANSPORT-HEAD", "DTP-POINTY", "map_bit_clear"))
    assert_equal({ "action" => "return" }, action("TRANSPORT-HEAD", "DTP-POINTY", "map_bit_set"))
    assert_equal "TRANS-OLD", actions("TRANSPORT-HEAD", "DTP-POINTY").dig("map_bit_clear", "handler")
  end

  def test_i_arg_bits_steer_the_handlers
    assert_equal({ "action" => "forward", "forward" => "external_value_cell" },
                 action("TRANSPORT-LOOK", "DTP-LINK", "map_bit_set"))
    assert_equal({ "action" => "illegal" }, action("TRANSPORT-HEAD", "DTP-LINK", "map_bit_set"))
    assert_equal({ "action" => "return" }, action("TRANSPORT-PEEK", "DTP-HOP", "map_bit_set"))
    assert_equal({ "action" => "return" }, action("TRANSPORT-PEEK", "DTP-POINTY", "map_bit_clear"))
    assert_equal({ "action" => "return" }, action("TRANSPORT-PEEK", "DTP-WILD", "map_bit_set"))
    assert_equal({ "action" => "transport" }, action("TRANSPORT-PEEK", "DTP-HOP", "map_bit_clear"))
    assert_equal({ "action" => "transport" }, action("TRANSPORT-LOOK", "DTP-LINK", "map_bit_clear"))
  end

  def test_word_dependent_handlers_are_unverified
    check = actions("STORE-CHECK", "DTP-POINTY").fetch("map_bit_clear")

    assert_equal %w[EXTRA-PDL-TRAP extra_pdl_check unverified], check.values_at("handler", "action", "status")
    assert_match(/13\.1/, check.fetch("confirm"))
  end

  SELF_REFERENCE = { "D-TRANSPORT\n  (TRANS-TRAP) (TRANS-TRAP)\n  (TRANS-OLD) (R-BIT)\n  (R-BIT) (R-BIT)\n  " \
                     "(TRANS-OLD0) (TRANS-OQF)" => "D-TRANSPORT\n  (TRANS-TRAP) (TRANS-TRAP)\n  (TRANS-OLD) (R-BIT)\n  " \
                                                   "(R-BIT) (R-BIT)\n  (TRANS-SRP) (TRANS-SRP)" }.freeze

  def test_a_self_reference_tests_the_word_before_the_i_arg
    change = edit(T::PARAMETERS, *SELF_REFERENCE.first)
    srp = table(change).dig("handlers", "entries").find { _1.fetch("label") == "TRANS-SRP" }

    assert_equal [["%%SELF-REF-MONITOR-FLAG", nil, "set"], [nil, 0, "clear"]],
                 srp.fetch("rules").map { _1.values_at("word_field", "i_arg_bit", "when") }
    access = table(change).dig("actions", "entries").find { _1.fetch("access") == "TRANSPORT-HEAD" }
    outcome = access.fetch("entries").find { _1.fetch("data_type") == "DTP-HOP" }.fetch("map_bit_set")
    assert_equal %w[TRANS-SRP self_reference unverified], outcome.values_at("handler", "action", "status")
  end

  def test_a_word_test_after_the_i_arg_test_is_refused
    refuse(edit(T::TRANSPORTER, "(JUMP-IF-BIT-SET (LISP-BYTE %%SELF-REF-MONITOR-FLAG) MD TRANS-MONITOR)\n  " \
                                "(JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 0) READ-I-ARG TRANS-EVCP-1)",
                "(JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 0) READ-I-ARG TRANS-EVCP-1)\n  " \
                "(JUMP-IF-BIT-SET (LISP-BYTE %%SELF-REF-MONITOR-FLAG) MD TRANS-MONITOR)"),
           /tests at TRANS-SRP are not its rules/)
  end

  def test_a_word_test_in_a_handler_not_marked_word_dependent_is_refused
    refuse(edit(T::TRANSPORTER, "READ-I-ARG ILLOP)\nTRANS-TRAP",
                "READ-I-ARG ILLOP)\n  (JUMP-IF-BIT-SET (LISP-BYTE %%X) MD ILLOP)\nTRANS-TRAP"),
           /TRANS-EVCP-1 tests the word but is not marked/)
  end

  def test_an_a_constant_i_arg_test_reads_as_a_test_of_bit_0
    monitor = table.dig("handlers", "entries").find { _1.fetch("label") == "TRANS-MONITOR" }

    assert_equal [[0, "set", { "label" => "TRANS-REALLY-TRAP" }, T::A_CONSTANT_TEST]],
                 monitor.fetch("rules").map { _1.values_at("i_arg_bit", "when", "then", "evidence") }
    assert_equal({ "action" => "forward", "forward" => "following_word" }, monitor.fetch("otherwise"))
  end

  def test_forward_addresses_cite_the_steps_that_compute_them
    entries = table.dig("forward_addresses", "entries").to_h { [_1.fetch("forward"), _1] }

    assert_equal [["TRANS-OQF"], "pointer", ["address"], ["TRANS-INVZ"]],
                 entries.fetch("one_q").values_at("handlers", "address", "steps").then { [*_1.first(2), *pairs(_1.last)] }
    body = entries.fetch("body")
    assert_equal [%w[header header_check offset address], ["TRANS-BFWD"] * 4], pairs(body.fetch("steps"))
    assert_match(/modulo 2\^25/, body.fetch("rule"))
    assert_equal %w[TRANS-MONITOR next], entries.fetch("following_word").values_at("handlers", "address").flatten
  end

  def pairs(steps) = [steps.map { _1.fetch("name") }, steps.map { _1.fetch("label") }]

  def test_a_body_forward_without_its_header_check_is_refused
    refuse(edit(T::TRANSPORTER, "(FAKE DTP-HEADER-FORWARD ILLOP)", "(FAKE ILLOP)"),
           /0 instruction naming DTP-HEADER-FORWARD ILLOP at TRANS-BFWD/)
  end

  def test_a_word_pointing_at_a_direct_address_takes_the_map_bit_set_outcome
    direct = table.fetch("direct_addresses")

    assert_equal %w[map_bit_set set], direct.values_at("outcome", "meta_bits")
    assert_equal %w[lowest meta_bits written fault fault_map invalid], pairs(direct.fetch("steps")).first
  end

  def test_a_fault_map_without_both_meta_bits_is_refused
    refuse(edit(T::PAGE_FAULT, "(A-CONSTANT 60)", "(A-CONSTANT 40)"), /PGF-MM0 does not set both map meta bits/)
  end

  def test_a_clear_entry_that_neither_matches_nor_validates_is_refused
    from, to = SELF_REFERENCE.first
    refuse(edit(T::PARAMETERS, from, to.sub("(R-BIT) (R-BIT)\n  (TRANS-SRP)", "(TRANS-TRAP) (R-BIT)\n  (TRANS-SRP)")),
           /TRANSPORT-HEAD DTP-PLAIN: the outcome for map bit clear neither matches/)
  end
end
