# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/state_layout"
require_relative "test_profile_state"

# Generates the header from the invented miniature state table of
# test_profile_state.rb, round-tripped through JSON as the generator reads
# it, and from copies of it broken one way each.
class TestGenStateLayout < Minitest::Test
  STATE = JSON.parse(JSON.generate(LM::Profile.document(table: "state", archive: Data.define(:name, :sha256)
                                                                                     .new(name: "mini.tar", sha256: "0"),
                                                        sections: TestProfileState.table)),
                     symbolize_names: true).freeze

  def generate(state = STATE) = LM::Gen::StateLayout.call(state:, profile: "mini")

  def assert_rejected(message, state)
    error = assert_raises(LM::Error) { generate(state) }
    assert_match message, error.message
  end

  # STATE with memory_exclusions holding entries.
  def with_exclusions(entries) = STATE.merge(memory_exclusions: STATE[:memory_exclusions].merge(entries:))

  # STATE with the a_memory (or m_memory) entry at address changed.
  def with_word(address, memory: :a_memory, **changes)
    entries = STATE[memory][:entries].map { _1[:address] == address ? _1.merge(changes) : _1 }
    STATE.merge(memory => STATE[memory].merge(entries:))
  end

  def test_registers_are_the_m_ap_index_and_the_pdl_buffer_size
    out = generate
    assert_includes out, "#define LM_M_MEM_AP 02\n"
    assert_includes out, "#define LM_PDL_BUFFER_WORDS 1024u\n"
  end

  def test_every_name_of_a_word_defines_its_index
    out = generate
    assert_includes out, "#define LM_AM_M_FLAGS 03\n"
    assert_includes out, "#define LM_AM_A_DEV 013\n#define LM_AM_A_DEV_TOO 013\n"
  end

  def test_a_name_without_a_c_form_is_rejected
    assert_rejected(/does not make a C identifier/, with_word(8, names: [{name: "a var"}]))
  end

  def test_x1_is_a_word_and_a_mask_and_x3_a_physical_range
    out = generate
    assert_includes out, "#define LM_STATE_X1_WORD 03\n#define LM_STATE_X1_MASK 0x00002000u\n"
    assert_includes out, "#define LM_STATE_X3_FIRST 0440\n#define LM_STATE_X3_LAST 0477\n"
  end

  def test_rejects_a_second_x3_range
    x3 = STATE[:memory_exclusions][:entries].first
    assert_rejected(/more than one X3 range/, with_exclusions([x3, x3.merge(first: 0o700, last: 0o777)]))
  end

  def test_rejects_a_missing_or_malformed_x3
    x3 = STATE[:memory_exclusions][:entries].first
    assert_rejected(/no well-formed X3/, with_exclusions([x3.merge(exclusion: "X9")]))
    assert_rejected(/no well-formed X3/, with_exclusions([x3.merge(last: 1 << 24)]))
  end

  def test_window_holds_lisp_visible_and_lisp_named_words
    out = generate
    assert_includes out, "#define LM_STATE_WINDOW_A_RANGES 4\n"
    assert_includes out, "\t[0] = {03, 03},\n\t/* M-SB */\n\t[1] = {05, 05},\n\t/* A-VAR to A-TEM1 */\n\t[2] = {010, 012},\n" \
                         "\t/* MOUSE-CURSOR-PATTERN */\n\t[3] = {020, 023},\n};\n"
  end

  def test_compared_set_joins_lisp_visible_and_device_words_and_x2_lists_its_words
    out = generate
    assert_includes out, "/* A-VAR to A-METER */\n\t[2] = {010, 011},\n\t/* A-DEV */\n\t[3] = {013, 013},\n"
    assert_includes out, "/* MOUSE-CURSOR-PATTERN */\n\t[4] = {020, 023},\n"
    assert_includes out, "lm_state_x2_words[LM_STATE_X2_COUNT] = {\n\t/* A-METER */\n\t[0] = 011,\n\t/* A-TEM1 */\n\t[1] = 012,\n"
  end

  def test_rejects_a_table_that_misses_a_word
    entries = STATE[:a_memory][:entries].reject { _1[:address] == 0o13 }
    assert_rejected(/words are not 0 to 63 once each/, STATE.merge(a_memory: STATE[:a_memory].merge(entries:)))
  end

  def test_rejects_an_unknown_set_or_exclusion
    assert_rejected(/A-VAR: set "visible"/, with_word(0o10, set: "visible"))
    assert_rejected(/A-VAR: exclusion "X4"/, with_word(0o10, exclusion: "X4"))
  end

  def test_rejects_x5_on_a_compared_word_and_none_on_another
    assert_rejected(/A-VAR: X5 on a compared word/, with_word(0o10, exclusion: "X5"))
    assert_rejected(/M-T: X5 on a compared word, or none on another/, with_word(1, memory: :m_memory, exclusion: nil))
  end

  def test_rejects_x1_outside_a_lisp_visible_word
    registers = STATE[:registers].merge(x1: STATE[:registers][:x1].merge(word: { name: "M-T", value: 1 }))
    assert_rejected(/x1: not a bit of a Lisp-visible word/, STATE.merge(registers:))
  end

  def test_rejects_a_negative_x1_word_that_would_index_from_the_end
    registers = STATE[:registers].merge(x1: STATE[:registers][:x1].merge(word: { name: "M-FLAGS", value: -48 }))
    assert_rejected(/x1: not a bit of a Lisp-visible word/, STATE.merge(registers:))
  end

  def test_rejects_a_pdl_buffer_size_beyond_an_index_range
    registers = STATE[:registers].merge(pdl_buffer_words: STATE[:registers][:pdl_buffer_words].merge(value: 1 << 70))
    assert_rejected(/pdl_buffer_words/, STATE.merge(registers:))
  end

  def test_rejects_another_table
    assert_rejected(/not a state table/, STATE.merge(table: "ucode"))
  end
end
