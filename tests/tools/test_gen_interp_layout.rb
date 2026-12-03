# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/interp_layout"

# Invented miniature frame and ucode tables: the section names are the real
# ones, the entries and values are made up.
class TestGenInterpLayout < Minitest::Test
  CITATION = {file: "cold/mini.lisp", line: 1, sha256: "0" * 64}.freeze

  FRAME = {
    table: "frame",
    call_block: {list: "MINI-QS", citation: CITATION, entries: [
      {name: "%LP-FEF", code: 0, value: 0, citation: CITATION},
      {name: "%LP-ENTRY-STATE", code: -1, value: -1, citation: CITATION}
    ]},
    call_block_layout: {status: "derived", first_argument: 1, rule: "after the block", confirm: "E0"},
    state_fields: {list: "MINI-FIELDS", citation: CITATION, entries: [
      {name: "%%LP-ENS-ORIGIN", value: 8, position: 0, size: 8, word: "%LP-ENTRY-STATE", citation: CITATION}
    ]},
    m_flags_fields: {list: "MINI-FLAGS", citation: CITATION, entries: [
      {name: "%%M-FLAGS-CAR-SYM-MODE", value: 66, position: 1, size: 2, citation: CITATION}
    ]},
    specpdl_fields: {list: "MINI-SPECPDL", citation: CITATION, entries: [
      {name: "%%SPECPDL-CLOSURE-BINDING", value: 1985, position: 31, size: 1, citation: CITATION}
    ]},
    error_substatus_fields: {list: "MINI-ESUBS", citation: CITATION, entries: [
      {name: "%%M-ESUBS-TOO-MANY-ARGS", value: 65, position: 1, size: 1, citation: CITATION}
    ]},
    adi_fields: {list: "MINI-ADI-FIELDS", citation: CITATION, entries: [
      {name: "%%ADI-TYPE", value: 1283, position: 20, size: 3, citation: CITATION}
    ]},
    adi_kinds: {list: "MINI-ADI-KINDS", field: "%%ADI-TYPE", citation: CITATION, entries: [
      {name: "ADI-FEXPR-CALL", value: 3, citation: CITATION}
    ]},
    adi_storing_options: {list: "MINI-ADI-STORING-OPTIONS", field: "%%ADI-RET-STORING-OPTION", citation: CITATION,
                          entries: [{name: "ADI-ST-INDIRECT", value: 4, citation: CITATION}]}
  }.freeze

  UCODE = {
    table: "ucode",
    version: {microcode: 77, citation: CITATION},
    a_memory_variables: {list: "MINI-NAMES", citation: CITATION, status: "derived", rule: "base + a_memory",
                         confirm: "E9", entries: [
                           {name: "SELF", a_memory: 49, virtual_address: 1000},
                           {name: "%MINI-VAR", a_memory: 50, virtual_address: 1001}
                         ]},
    m_memory_variables: {list: "MINI-M-NAMES", citation: CITATION, status: "derived", rule: "base + a_memory",
                         confirm: "E9", entries: [
                           {name: "%MODE-FLAGS", a_memory: 22, virtual_address: 990}
                         ]},
    continuation_tokens: {entries: [
      {name: "QMDDR", value: 856},
      {name: "XUWR1+1", value: 1373}
    ]}
  }.freeze

  def generate(frame: FRAME, ucode: UCODE) = LM::Gen::InterpLayout.call(frame:, ucode:, profile: "mini")

  def assert_rejected(message, **tables)
    error = assert_raises(LM::Error) { generate(**tables) }
    assert_match message, error.message
  end

  def test_call_block_indexes_keep_their_sign
    out = generate
    assert_includes out, "#define LM_LP_FEF 0\n"
    assert_includes out, "#define LM_LP_ENTRY_STATE (-1)\n"
    assert_includes out, "#define LM_LP_FIRST_ARGUMENT 1\n"
  end

  def test_state_fields_give_position_size_and_mask
    assert_includes generate, "#define LM_LP_ENS_ORIGIN_POS 0\n#define LM_LP_ENS_ORIGIN_SIZE 8\n" \
                              "#define LM_LP_ENS_ORIGIN_MASK 0x000000ffu\n"
  end

  def test_a_memory_variables_give_their_virtual_addresses
    out = generate
    assert_includes out, "#define LM_AVAR_SELF 1000u\n"
    assert_includes out, "#define LM_AVAR_MINI_VAR 1001u\n"
    assert_includes out, "derived: base + a_memory; confirm: E9"
  end

  def test_continuation_tokens_give_their_values_and_closed_set
    out = generate
    assert_includes out, "#define LM_TOKEN_QMDDR 856u\n"
    assert_includes out, "#define LM_TOKEN_XUWR1_1 1373u\n"
    assert_includes out, "#define LM_CONTINUATION_TOKENS { LM_TOKEN_QMDDR, LM_TOKEN_XUWR1_1 }\n"
  end

  def test_continuation_token_past_14_bits_is_rejected
    bad = UCODE.merge(continuation_tokens: {entries: [{name: "QMDDR", value: 1 << 14}]})
    assert_rejected(/continuation_tokens: malformed entry "QMDDR"/, ucode: bad)
  end

  def test_mode_flags_fields_give_position_size_and_mask
    assert_includes generate, "#define LM_M_FLAGS_CAR_SYM_MODE_POS 1\n#define LM_M_FLAGS_CAR_SYM_MODE_SIZE 2\n" \
                              "#define LM_M_FLAGS_CAR_SYM_MODE_MASK 0x00000006u\n"
  end

  def test_specpdl_fields_give_position_size_and_mask
    assert_includes generate, "#define LM_SPECPDL_CLOSURE_BINDING_POS 31\n#define LM_SPECPDL_CLOSURE_BINDING_SIZE 1\n" \
                              "#define LM_SPECPDL_CLOSURE_BINDING_MASK 0x80000000u\n"
  end

  def test_error_substatus_fields_give_position_size_and_mask
    assert_includes generate, "#define LM_M_ESUBS_TOO_MANY_ARGS_POS 1\n#define LM_M_ESUBS_TOO_MANY_ARGS_SIZE 1\n" \
                              "#define LM_M_ESUBS_TOO_MANY_ARGS_MASK 0x00000002u\n"
  end

  def test_adi_fields_kinds_and_storing_options_give_masks_and_values
    out = generate
    assert_includes out, "#define LM_ADI_TYPE_MASK 0x00700000u\n"
    assert_includes out, "#define LM_ADI_FEXPR_CALL 3\n"
    assert_includes out, "#define LM_ADI_ST_INDIRECT 4\n"
  end

  def test_a_missing_specpdl_section_is_refused
    assert_rejected(/missing section specpdl_fields/, frame: FRAME.except(:specpdl_fields))
  end

  def test_m_memory_variables_give_their_virtual_addresses
    assert_includes generate, "#define LM_MVAR_MODE_FLAGS 990u\n"
  end

  def test_an_m_memory_address_past_the_pointer_is_refused
    bad = UCODE.merge(m_memory_variables: UCODE[:m_memory_variables].merge(
      entries: [{name: "%MODE-FLAGS", a_memory: 22, virtual_address: 1 << 25}]
    ))
    assert_rejected(/m_memory_variables: malformed/, ucode: bad)
  end

  def test_an_address_past_the_pointer_is_refused
    bad = UCODE.merge(a_memory_variables: UCODE[:a_memory_variables].merge(
      entries: [{name: "SELF", a_memory: 49, virtual_address: 1 << 25}]
    ))
    assert_rejected(/malformed entry "SELF"/, ucode: bad)
  end

  def test_colliding_names_are_refused
    bad = UCODE.merge(a_memory_variables: UCODE[:a_memory_variables].merge(
      entries: [{name: "SELF", virtual_address: 1}, {name: "%SELF", virtual_address: 2}]
    ))
    assert_rejected(/collide/, ucode: bad)
  end

  def test_a_missing_first_argument_is_refused
    assert_rejected(/first_argument/, frame: FRAME.merge(call_block_layout: {status: "derived"}))
  end

  def test_microcode_version_is_defined
    assert_includes generate, "#define LM_MICROCODE_VERSION 77u\n"
    assert_rejected(/no microcode version/, ucode: UCODE.merge(version: {microcode: 0x10000, citation: CITATION}))
  end

  def test_other_tables_are_refused
    assert_rejected(/not a frame table/, frame: FRAME.merge(table: "word"))
    assert_rejected(/not a ucode table/, ucode: UCODE.merge(table: "frame"))
  end
end
