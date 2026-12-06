# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/io"

# Runs the io extractor on invented miniatures of its five files: the names
# are the ones the extractor looks for, the values, layouts and form orders
# are made up to exercise each rule.
class TestProfileIo < Minitest::Test
  P = LM::Profile
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8 -*-
    (DEFCONST Q-FIELD-VALUES '(%%Q-POINTER 0031 %%KBD-ALPHA 0004 %%KBD-BETA 0401))
    (DEFCONST UNIBUS-CHANNEL-QS '(%UNIBUS-CHANNEL-LINK %UNIBUS-CHANNEL-VECTOR-ADDRESS))
    (SI::ASSIGN-VALUES-INIT-DELTA UNIBUS-CHANNEL-QS 2 3 2)
    (DEFCONST UNIBUS-CSR-BIT-VALUES '(%%UNIBUS-CSR-QUICK 2101))
    (DEFCONST CHAOS-HARDWARE-VALUES '(%%CHAOS-CSR-GO 0001 %CHAOS-THING-OFFSET 3))
    (DEFCONST CHAOS-BUFFER-LEADER-QS '(%CHAOS-LEADER-ONE %CHAOS-LEADER-TWO))
    (SI::ASSIGN-VALUES CHAOS-BUFFER-LEADER-QS 1 4)
    (DEFCONST UNIBUS-VIRTUAL-ADDRESS (%P-LDB-OFFSET 0022 171000000 3))
    (DEFCONST IO-SPACE-VIRTUAL-ADDRESS (%P-LDB-OFFSET 0022 170000000 3))
  LISP

  DEVICES = <<~LISP
    (ASSIGN UNIBUS-MAP-VIRTUAL-BASE-ADDRESS 71000400)
    (ASSIGN TV-REGS-ADDRESS-BASE 70000100)
    (ASSIGN DISK-REGS-ADDRESS-BASE 70000200)
    (ASSIGN DISK-RUN-LIGHT-VIRTUAL-ADDRESS 70000300)
    (ASSIGN CHAOS-CSR-ADDRESS 71000010)
    (ASSIGN MICROSECOND-CLOCK-HARDWARE-VIRTUAL-ADDRESS 71000020)
    (ASSIGN MICROSECOND-CLOCK-PHYSICAL-ADDRESS 71000020)
    (ASSIGN MOUSE-HARDWARE-VIRTUAL-ADDRESS 71000030)
    (ASSIGN BEEP-HARDWARE-VIRTUAL-ADDRESS 71000040)
    (ASSIGN INTERRUPT-STATUS-HARDWARE-VIRTUAL-ADDRESS 71000050)
    (ASSIGN CLEAR-INTERRUPT-HARDWARE-VIRTUAL-ADDRESS 71000051)
    (ASSIGN INTERRUPT-CONTROL-HARDWARE-VIRTUAL-ADDRESS 71000050)
  LISP

  CADR = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ UC-MINI '(
    (ASSIGN INTERNAL-LOWEST-UNIBUS-VIRTUAL-ADDRESS 71000000)
    (ASSIGN INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS 70000000)
    (ASSIGN LOWEST-UNIBUS-VIRTUAL-ADDRESS 171000000)
    (ASSIGN LOWEST-IO-SPACE-VIRTUAL-ADDRESS 170000000)
    #+LAMBDA (ASSIGN MICROSECOND-CLOCK-UNIBUS-ADDRESS 1)
    #{DEVICES}
    ))
  LISP

  INTERRUPT = <<~LISP
    ;-*-Mode:MIDAS-*-
    (SETQ UC-MINI-INTR '(
    (ASSIGN INTERVAL-TIMER-UNIBUS-ADDRESS 40)
    (ASSIGN MICROSECOND-CLOCK-UNIBUS-ADDRESS 20)
    (ASSIGN INTERVAL-TIMER-VECTOR 314)
    INTR (FOO)
      ((VMA-START-READ) (A-CONSTANT 71000050))
      ((A-INTR-LOCAL-UNIBUS-MODE) (BYTE-FIELD 1 6) MD)
      (JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 13.) MD INTRX0)
      ((M-B) SELECTIVE-DEPOSIT MD (BYTE-FIELD 7 1) A-SOMETHING)
      (JUMP-EQUAL M-B (A-CONSTANT INTERVAL-TIMER-VECTOR) INTR-INTERVAL-TIMER)
      (JUMP-EQUAL M-B (A-CONSTANT 300) CHAOS-INTR)
    INTR-0 (BAR)
    INTRX0 (QUUX)
      (JUMP-IF-BIT-CLEAR (BYTE-FIELD 1 2) READ-MEMORY-DATA INTRX1)
      (CALL TRACK-MOUSE)
    SOMEWHERE
      (CALL-XCT-NEXT POKE-NET)
    INTRX1 (CALL-IF-BIT-SET (BYTE-FIELD 1 7) READ-MEMORY-DATA DISK-DONE)
    INTRX2 (BAZ)
    ))
  LISP

  COLD_WINDOW = <<~LISP
    ;-*- Mode:LISP; Package:SI; Base:8 -*-
    (DEFCONST KEYS '(#/\e #/\x7f\b))
    (DEFUN VIRTUAL-UNIBUS-ADDRESS (ADR)
      (SELECT PROCESSOR-TYPE-CODE
        (OTHER-TYPE-CODE NIL)
        (CADR-TYPE-CODE (%MAKE-POINTER-OFFSET DTP-Q (LSH 71 18.) (LSH A -1)))))
    (DEFUN INITIALIZE-WIRED-KBD-BUFFER ()
      (CLEAR-ALL)
      (%P-DPB 330 %%Q-POINTER (+ 600 %UNIBUS-CHANNEL-VECTOR-ADDRESS))
      (%P-DPB (VIRTUAL-UNIBUS-ADDRESS 70) %%Q-POINTER (+ 600 %UNIBUS-CHANNEL-CSR-ADDRESS))
      (SETF (SYSTEM-COMMUNICATION-AREA %SYS-COM-UNIBUS-INTERRUPT-LIST) 600))
    (DEFUN SET-MOUSE-MODE (MODE)
      (SELECT PROCESSOR-TYPE-CODE
        (CADR-TYPE-CODE (SELECTQ MODE (NEAR (%UNIBUS-WRITE 70 2)) (OTHERWISE (ERROR))))))
  LISP

  TV_DEFS = <<~LISP
    ;-*- Mode:LISP; Package:TV; Base:8 -*-
    (DEFFLAVOR SCREEN (BUFFER (BITS-PER-PIXEL 4)) ())
  LISP

  SOURCES = { "sys/cold/qcom.lisp" => [CONSTANTS, {}], "sys/ucadr/uc-cadr.lisp" => [CADR, { base: 8 }],
              "sys/ucadr/uc-interrupt.lisp" => [INTERRUPT, { base: 8 }],
              "sys/window/cold.lisp" => [COLD_WINDOW, {}], "sys/window/tvdefs.lisp" => [TV_DEFS, {}] }.freeze

  def table(**replace)
    files = SOURCES.map do |path, (text, options)|
      text = replace.fetch(path, text)
      P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **options)
    end
    P::Io.extract(*files)
  end

  def refuse(pattern, **replace)
    error = assert_raises(P::ExtractError) { table(**replace) }
    assert_match pattern, error.message
  end

  def test_sections_come_in_a_fixed_order
    assert_equal P::Io::ORDER, table.keys
  end

  # The facts map every key of every section; a key no row maps fails
  # rather than being dropped.
  def test_the_facts_map_every_section_and_refuse_an_unmapped_key
    facts = P::Io.facts(table)
    assert_equal P::Io::ORDER, facts.map(&:comment)
    extra = table.merge("keyboard_modes" => table.fetch("keyboard_modes").merge("note" => "x"))
    error = assert_raises(P::ExtractError) { P::Io.facts(extra) }
    assert_match(/io keyboard_modes: a key or value the facts do not map/, error.message)
  end

  def test_assigns_hold_each_value_with_every_place_it_is_given
    clock = table.fetch("assigns").fetch("entries").find { _1.fetch("name") == "MICROSECOND-CLOCK-UNIBUS-ADDRESS" }
    assert_equal 0o20, clock.fetch("value")
    assert_equal ["sys/ucadr/uc-interrupt.lisp"], clock.fetch("citations").map { _1.fetch("file") }
  end

  def test_windows_run_from_the_internal_bases_to_the_top_of_the_map
    windows = table.fetch("windows")
    assert_equal({ "first" => 0o70000000, "limit" => 0o71000000, "alias_bit" => 24 }, windows.fetch("xbus_io"))
    assert_equal [0o71000000, 1 << 24], windows.fetch("unibus").values_at("first", "limit")
    assert_equal [["IO-SPACE-VIRTUAL-ADDRESS", 0o170000000], ["UNIBUS-VIRTUAL-ADDRESS", 0o171000000],
                  ["VIRTUAL-UNIBUS-ADDRESS", 0o71000000]],
                 windows.fetch("lisp").map { [_1.fetch("name"), _1["address"] || _1["first"]] }
  end

  def test_devices_get_an_xbus_offset_or_a_unibus_byte_address
    devices = table.fetch("devices").fetch("entries").to_h { [_1.fetch("name"), _1] }
    assert_equal({ "window" => "xbus_io", "offset" => 0o100 },
                 devices.fetch("TV-REGS-ADDRESS-BASE").slice("window", "offset"))
    assert_equal({ "window" => "unibus", "unibus_address" => 0o60 },
                 devices.fetch("MOUSE-HARDWARE-VIRTUAL-ADDRESS").slice("window", "unibus_address"))
  end

  def test_the_keyboard_channel_lists_its_stores_and_list_head
    channel = table.fetch("keyboard_channel")
    assert_equal 0o600, channel.fetch("channel")
    assert_equal "%SYS-COM-UNIBUS-INTERRUPT-LIST", channel.dig("list_head", "word")
    assert_equal [{ "word" => "%UNIBUS-CHANNEL-VECTOR-ADDRESS", "field" => "%%Q-POINTER", "value" => 0o330 },
                  { "word" => "%UNIBUS-CHANNEL-CSR-ADDRESS", "field" => "%%Q-POINTER", "unibus_address" => 0o70 }],
                 channel.fetch("entries").map { _1.except("citation") }
    assert_equal [["NEAR", 0o70, 2]],
                 table.dig("keyboard_modes", "entries").map { _1.values_at("mode", "unibus_address", "value") }
  end

  def test_keyboard_fields_refer_to_the_word_table
    assert_equal %w[%%KBD-ALPHA %%KBD-BETA], table.dig("keyboard_fields", "names")
    assert_equal({ "table" => "word", "list" => "word_q_fields" }, table.fetch("keyboard_fields").except("names"))
  end

  def test_interrupts_give_status_fields_vectors_and_xbus_sources
    interrupts = table.fetch("interrupts")
    assert_equal [["local_unibus_mode", 6, 1], ["unibus_interrupt", 13, 1], ["vector", 1, 7]],
                 interrupts.fetch("status_fields").map { _1.values_at("name", "position", "size") }
    assert_equal [[0o314, "INTR-INTERVAL-TIMER"], [0o300, "CHAOS-INTR"]],
                 interrupts.fetch("unibus_vectors").map { _1.values_at("vector", "handler") }
    assert_equal 2, interrupts.dig("tv_flag", "position")
    assert_equal %w[TRACK-MOUSE POKE-NET], interrupts.fetch("tv_calls").map { _1.fetch("routine") }
    assert_equal [7, "DISK-DONE"], interrupts.fetch("disk_request").values_at("position", "target")
  end

  def test_display_reads_the_default_depth_and_leaves_geometry_unverified
    display = table.fetch("display")
    assert_equal 4, display.dig("bits_per_pixel", "value")
    assert_equal ["unverified", nil], display.fetch("width").values_at("status", "value")
  end

  def test_e12_classifies_each_device
    assert_equal [%w[keyboard microcode_buffer], %w[chaosnet microcode_buffer], %w[mouse microcode_polled],
                  %w[clock registers], %w[tv memory]],
                 table.fetch("e12").map { _1.values_at("device", "path") }
  end

  def test_conflicting_assigns_are_refused
    refuse(/assigned different values/,
           "sys/ucadr/uc-cadr.lisp" => CADR.sub("#+LAMBDA (ASSIGN MICROSECOND-CLOCK-UNIBUS-ADDRESS 1)",
                                                "(ASSIGN MICROSECOND-CLOCK-UNIBUS-ADDRESS 1)"))
  end

  def test_an_alias_base_without_the_sign_bit_is_refused
    refuse(/not its INTERNAL- base/,
           "sys/ucadr/uc-cadr.lisp" => CADR.sub("LOWEST-UNIBUS-VIRTUAL-ADDRESS 171000000",
                                                "LOWEST-UNIBUS-VIRTUAL-ADDRESS 172000000"))
  end

  def test_a_lisp_window_base_that_disagrees_is_refused
    refuse(/IO-SPACE-VIRTUAL-ADDRESS disagrees/,
           "sys/cold/qcom.lisp" => CONSTANTS.sub("0022 170000000", "0022 170000001"))
    refuse(/VIRTUAL-UNIBUS-ADDRESS disagrees/, "sys/window/cold.lisp" => COLD_WINDOW.sub("LSH 71 18.", "LSH 72 18."))
  end

  def test_a_device_outside_both_windows_is_refused
    refuse(/in neither window/, "sys/ucadr/uc-cadr.lisp" => CADR.sub("BEEP-HARDWARE-VIRTUAL-ADDRESS 71000040",
                                                                     "BEEP-HARDWARE-VIRTUAL-ADDRESS 60000000"))
  end

  def test_a_keyboard_vector_with_its_own_handler_is_refused
    refuse(/keyboard vector has its own handler/,
           "sys/ucadr/uc-interrupt.lisp" => INTERRUPT.sub("(A-CONSTANT 300)", "(A-CONSTANT 330)"))
  end

  def test_a_keyboard_vector_that_is_not_a_number_is_refused
    refuse(/does not store one numeric vector/,
           "sys/window/cold.lisp" => COLD_WINDOW.sub("(%P-DPB 330", "(%P-DPB (VIRTUAL-UNIBUS-ADDRESS 330)"))
  end

  def test_a_negative_window_base_is_refused
    refuse(/window bases are out of order/,
           "sys/ucadr/uc-cadr.lisp" => CADR.sub("INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS 70000000",
                                                "INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS -5")
                                           .sub("LOWEST-IO-SPACE-VIRTUAL-ADDRESS 170000000",
                                                "LOWEST-IO-SPACE-VIRTUAL-ADDRESS -5"),
           "sys/cold/qcom.lisp" => CONSTANTS.sub("0022 170000000", "0022 -5"))
  end

  def test_a_missing_or_doubled_interrupt_form_is_refused
    refuse(/0 forms for the vector field/,
           "sys/ucadr/uc-interrupt.lisp" => INTERRUPT.sub("SELECTIVE-DEPOSIT", "ADD"))
    refuse(/byte field passes bit 31/,
           "sys/ucadr/uc-interrupt.lisp" => INTERRUPT.sub("(BYTE-FIELD 7 1)", "(BYTE-FIELD 7 30.)"))
  end
end
