# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/decode_tables"

# The generator over invented tables of the profile's shape: invented names,
# a few misc entries, the field layout the decoder's C structure expects.
class TestDecodeTables < Minitest::Test
  def self.field(variable, word, position, size) =
    {function: "DISASSEMBLE-INSTRUCTION", variable:, word:, position:, size:}

  def self.op(test, value) = {variable: "OP", test:, value:}

  def self.names(index, prefix, count = 8) = {index:, names: Array.new(count) { "#{prefix}#{_1}" }}

  def self.mode_run(registers, offsets, name: nil, minus: 0, of: "offset", undefined: false) =
    {registers: {from: registers.min, to: registers.max}, offsets: {from: offsets.min, to: offsets.max},
     index: {of:, minus:}, name:, undefined:}.compact.reject { _2 == false }

  def self.modes(top) = [
    mode_run(0..3, 0..top, name: "FEF", of: top == 63 ? "displacement" : "offset"), mode_run(4..4, 0..top),
    mode_run(5..5, 0..top, name: "LOCAL"), mode_run(6..6, 0..top, name: "ARG"), mode_run(7..7, 0..31, name: "SELF"),
    mode_run(7..7, 32..62, name: "SELF-MAP", minus: 32), mode_run(7..7, 63..top, undefined: true)
  ]

  DEST = {index: "DEST", names: %w[DI DP DR DL]}.freeze
  FORMS = [9, 10, 11, 12, 13, 14, 16].freeze
  NARROW = {position: 9, size: 4}.freeze
  DISP = {position: 0, size: 9}.freeze

  ISA = {
    table: "isa",
    instruction: {bits: 16, citation: {file: "x", line: 1}},
    disassembler_fields: {entries: [field("SUBOP", "WD", 13, 3), field("DEST", "WD", 14, 2), field("DISP", "WD", 0, 9),
                                    field("REG", "WD", 6, 3), field("REG", "SECOND-WORD", 6, 3)]},
    opcodes: {entries: Array.new(32) do |wide|
      op = wide & 15 < 9 ? wide : wide & 15
      {value: wide, entry: op < 9 || FORMS.include?(op) ? ["GO"] : %w[P-BIT TRAP]}
    end},
    registers: {entries: Array.new(8) { {value: _1, entry: [_1 == 4 ? "QAQT" : "R#{_1}"]} }},
    branches: {entries: Array.new(8) { {value: _1, entry: [_1 == 7 ? "ILLOP" : "B#{_1}"]} }},
    instruction_length: {entries: [
      {when: [op("=", 12).merge(word: "WD", **NARROW), {variable: "DISP", test: "=", value: 511, word: "WD", **DISP}], halfwords: 2},
      {when: [op("<", 12).merge(word: "WD", **NARROW), {variable: "DISP", test: "=", value: 510, word: "WD", **DISP}], halfwords: 2},
      {when: [], halfwords: 1}
    ]},
    branch_displacement: {status: "unverified", microcode: {negative_from: 256}, disassembler: {negative_from: 257}},
    long_branch: {status: "derived", displacement: {value: 511, sign_extended: -1}, second_word: {bits: 16, negative_from: 32_768},
                  short_target: {pc_advance: 0, addend: 1}, long_target: {pc_advance: 1, addend: 1}},
    misc_encoding: {misc: 13 << 9, misc1: (29 << 9) - 512, extension: 512,
                    derived_from: [{opcode: 13}, {tested: "SUBOP", mask: 1, variable: "DISP", added: 512}]},
    operations: {
      opcode: {variable: "OP", narrow: NARROW, wide: {position: 9, size: 5}, below: 9},
      entries: [
        {when: [{variable: "WD", test: "=", value: 0}]},
        {when: [op("<", 9)], names: [names("OP", "M", 9), DEST], address: true},
        {when: [op("=", 9)], names: [names("SUBOP", "A")], address: true},
        {when: [op("=", 10)], names: [names("SUBOP", "B")], address: true},
        {when: [op("=", 11)], names: [names("SUBOP", "WHAT?")], address: true},
        {when: [op("=", 12)], names: [names("SUBOP", "J")], sets: ["DISP"]},
        {when: [op("=", 13)], names: [DEST], sets: ["DISP"], cases: [
          {when: [{variable: "DISP", test: "<", value: 128}],
           names: [{index: {variable: "DISP", position: 4, size: 3}, names: Array.new(8) { "R#{_1}" }}],
           index: {field: {variable: "DISP", position: 0, size: 4}, add: 1,
                   when: {variable: "DISP", position: 4, size: 2, test: "=", value: 2}}},
          {when: [{variable: "DISP", test: "<", value: 140, from: 128}], name: "UNB", offset: {variable: "DISP", minus: 127}},
          {when: [{variable: "DISP", test: "=", value: 300}], names: [{index: "DEST", names: %w[F C T R]}], sets: ["DEST"]},
          {when: [], offset: {variable: "DISP", minus: 128}}
        ]},
        {when: [op("=", 14)], cases: [
          {when: [{variable: "SUBOP", test: "=", value: 0}], name: "N0"},
          {when: [{variable: "SUBOP", test: "=", value: 1}], name: "N1", address: true},
          {when: [], undefined: true}
        ]},
        {when: [op("=", 16)], names: [names("REG", "AR"), DEST],
         index: {field: {variable: "DISP", position: 0, size: 6}, add: 1, when: {variable: "REG", test: "in", values: [2]}}},
        {when: [], undefined: true}
      ]
    },
    address_modes: {mask: {when: [{variable: "REG", test: ">=", value: 4}, {variable: "SECOND-WORD", test: "null"}], mask: 63},
                    one_word: modes(63), extended: modes(1023)},
    register_7: {status: "derived", register: 7},
    extended_address: {when: [{variable: "ILEN", test: "=", value: 2}, op("/=", 12).merge(**NARROW)],
                       register: {position: 6, size: 3}, offset_bits: 10, pc_advance: 1,
                       offset: [{position: 0, size: 6, offset_position: 0}, {position: 9, size: 4, offset_position: 6}]}
  }.freeze

  def self.misc(number, name, instruction: name, arguments: 1, rest: nil, unverified: false) =
    {number:, name:, instruction:, arguments:, rest_arguments: rest, lisp_function: true, qintcmp: true}
      .merge(unverified ? {status: "unverified"} : {})

  MISC = {table: "misc", instructions: {entries: [
    misc(200, "FOO"), misc(200, "FOO-ALIAS", instruction: "FOO"), misc(202, "LISTY", arguments: 0, rest: 1),
    misc(300, "ONE", unverified: true), misc(300, "TWO", unverified: true), misc(600, "HIGH")
  ]}}.freeze

  def generate(isa: ISA, misc: MISC) = LM::DecodeTables.call(isa:, misc:, profile: "t")

  # A deep copy of the fixture, changed by the block.
  def changed(table = ISA) = Marshal.load(Marshal.dump(table)).tap { yield _1 }

  def assert_refused(pattern, isa: ISA, misc: MISC)
    error = assert_raises(LM::DecodeTables::Error) { generate(isa:, misc:) }
    assert_match pattern, error.message
  end

  def test_generates_field_and_opcode_constants
    out = generate
    ["#define LM_ISA_OP_POS 9\n", "#define LM_ISA_OP_WIDE_BITS 5\n", "\tLM_FORM_MISC,\n\tLM_FORM_ND4,\n\tLM_FORM_NONE,\n\tLM_FORM_AREFI,\n",
     "#define LM_ISA_TRAP_OPCODES 0x81fe8000u\n",
     "#define LM_ISA_ILLOP_BRANCHES 0x80u\n", "#define LM_ISA_EXTENDED_DISP 510\n"].each { assert_includes out, _1 }
  end

  def test_unverified_branch_sign_becomes_a_range
    out = generate
    assert_includes out, "#define LM_ISA_BRANCH_NEGATIVE_FROM 256\n"
    assert_includes out, "#define LM_ISA_BRANCH_UNVERIFIED_FROM 256\n#define LM_ISA_BRANCH_UNVERIFIED_BELOW 257\n"
    agreed = changed { _1[:branch_displacement][:status] = "derived" }
    assert_includes generate(isa: agreed), "#define LM_ISA_BRANCH_UNVERIFIED_FROM 256\n#define LM_ISA_BRANCH_UNVERIFIED_BELOW 256\n"
  end

  def test_misc_rows_merge_aliases_and_join_conflicts
    out = generate
    assert_includes out, "#define LM_ISA_MISC_FIRST 200\n#define LM_ISA_MISC_LAST 600\n"
    assert_includes out, "\t{\"FOO\", 1, -1, false},\n\t{0, 0, 0, false},\n\t{\"LISTY\", 0, 1, false},\n"
    assert_includes out, "\t{\"ONE/TWO\", 1, -1, true},\n"
  end

  def test_mode_runs_mark_rebased_register_7_modes_unverified
    out = generate
    assert_includes out, "\t{0, 3, 0, 63, LM_AMODE_FEF, true, 0, false},\n"
    assert_includes out, "\t{4, 4, 0, 63, LM_AMODE_QAQT, false, 0, false},\n"
    assert_includes out, "\t{7, 7, 32, 62, LM_AMODE_SELF_MAP, false, 32, true},\n"
    assert_includes out, "\t{7, 7, 63, 1023, LM_AMODE_UNDEFINED, false, 0, false},\n"
  end

  def test_names_are_escaped_for_c
    assert_includes generate, "\"WHAT\\?0\""
    quoted = changed { _1[:operations][:entries][2][:names][0][:names][0] = "A\"B\\" }
    assert_includes generate(isa: quoted), "\"A\\\"B\\\\\""
  end

  def test_misc_forms_become_tables
    out = generate
    assert_includes out, "\t{128, 140, 127, \"UNB\"},\n"
    assert_includes out, "\t{300, {\"F\", \"C\", \"T\", \"R\"}},\n"
    assert_includes out, "\t{\"N1\", true},\n\t{0, false},\n"
  end

  def test_rejects_a_missing_or_reordered_clause
    assert_refused(/expected 10 clauses/, isa: changed { _1[:operations][:entries].delete_at(3) })
    swapped = changed { |isa| isa[:operations][:entries][5, 2] = isa[:operations][:entries].values_at(6, 5) }
    assert_refused(/branch form/, isa: swapped)
  end

  def test_rejects_a_trap_on_a_decoded_opcode
    assert_refused(/opcode 25: microcode/, isa: changed { _1[:opcodes][:entries][25][:entry] = ["TRAP"] })
    assert_refused(/opcode 15: microcode/, isa: changed { _1[:opcodes][:entries][15][:entry] = ["GO"] })
  end

  def test_rejects_mode_runs_that_overlap_or_leave_gaps
    assert_refused(/cover each register/, isa: changed { _1[:address_modes][:one_word][0][:offsets][:to] = 62 })
    assert_refused(/cover each register/, isa: changed { _1[:address_modes][:extended][4][:registers][:from] = 6 })
    assert_refused(/unknown mode/, isa: changed { _1[:address_modes][:one_word][2][:name] = "HEAP" })
    assert_refused(/malformed run/, isa: changed { _1[:address_modes][:extended][0][:index][:of] = "displacement" })
    assert_refused(/malformed run/, isa: changed { _1[:address_modes][:one_word][5][:index][:minus] = 33 })
  end

  def test_rejects_unmarked_conflicts_and_disagreeing_aliases
    unmarked = changed(MISC) { _1[:instructions][:entries][4].delete(:status) }
    assert_refused(/not marked unverified/, misc: unmarked)
    disagree = changed(MISC) { _1[:instructions][:entries][1][:arguments] = 2 }
    assert_refused(/disagree on arguments/, misc: disagree)
    assert_refused(/outside/, misc: changed(MISC) { _1[:instructions][:entries][0][:number] = 1024 })
    assert_refused(/outside/, misc: changed(MISC) { _1[:instructions][:entries][0][:number] = 5 })
  end

  def test_rejects_inconsistent_layouts
    assert_refused(/malformed field/, isa: changed { _1[:disassembler_fields][:entries][1][:size] = 3 })
    assert_refused(/misc_encoding/, isa: changed { _1[:misc_encoding][:misc1] += 1 })
    assert_refused(/marker differs/, isa: changed { _1[:long_branch][:displacement][:value] = 510 })
    assert_refused(/do not fill/, isa: changed { _1[:extended_address][:offset][1][:size] = 3 })
    assert_refused(/malformed field/, isa: changed { _1[:extended_address][:offset][1][:position] = 15 })
    assert_refused(/two forms share/, isa: changed { _1[:operations][:entries][3][:when][0][:value] = 9 })
    assert_refused(/no entries/, misc: changed(MISC) { _1[:instructions][:entries].clear })
    assert_refused(/missing instruction_length/, isa: changed { _1.delete(:instruction_length) })
  end

  def test_rejects_branch_arithmetic_outside_its_bounds
    assert_refused(/long_branch: short_target addend/, isa: changed { _1[:long_branch][:short_target][:addend] = 2_147_483_647 })
    assert_refused(/long_branch: long_target pc_advance/, isa: changed { _1[:long_branch][:long_target][:pc_advance] = -40_000 })
    assert_refused(/long_branch: negative_from/, isa: changed { _1[:long_branch][:second_word][:negative_from] = 70_000 })
  end

  def test_rejects_bad_names
    assert_refused(/bad name/, isa: changed { _1[:operations][:entries][2][:names][0][:names][0] = "A B" })
    assert_refused(/bad name/, misc: changed(MISC) { _1[:instructions][:entries][5][:instruction] = "caf\u00e9" })
  end
end
