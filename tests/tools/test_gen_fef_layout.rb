# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/fef"
require_relative "../../tools/lib/lm/gen/fef_layout"

# Runs the FEF layout generator on the profile's fef table and on copies of
# it that are not the table src/isa/fef.c implements. Each test takes a
# fresh copy, so a test may edit its own. What strata/rules/fef.dl checks of the
# table has its cases in test_fef_rules.rb.
class TestGenFefLayout < Minitest::Test
  MODEL = LM::Fef.load(File.expand_path("../../profiles/100", __dir__))

  def test_generates_the_layout_the_reader_uses
    out = generate(table)
    assert_includes out, "#define LM_FEFHI_FCTN_NAME 2\n"
    assert_includes out, "#define LM_FEF_HEADER_LENGTH 6\n"
    assert_includes out, "#define LM_FEF_START_PC_MASK 0x00007fffu\n"
    assert_includes out, "#define LM_FEF_LENGTH_MASK 0x01ffffffu\n"
    assert_includes out, "#define LM_FEFHI_MS_ARG_DESC_ORG_POS 7\n"
    assert_includes out, "#define LM_FEF_ADL_WORD 5\n"
    assert_includes out, "\t[2] = \"%FEFHI-FCTN-NAME\",\n"
    assert_match(%r{/\* derived: the number of FEFHI-INDEXES less one; confirm: E2}, out)
    assert_match(%r{/\* UNVERIFIED; confirm: .*\*/\n#define LM_FEF_ADL_BOUNDS_UNVERIFIED 1\n}, out)
    assert out.ascii_only?
  end

  def test_adl_bounds_are_verified_once_both_accessors_read_the_microcode_fields
    t = table
    verify_adl_accessors(t, origin: [7, 8], length: [15, 8])
    assert_includes generate(t), "#define LM_FEF_ADL_BOUNDS_UNVERIFIED 0\n"
  end

  def test_refuses_a_verified_adl_accessor_reading_another_field
    assert_refused(/accessors: FEF-ADL-LENGTH: %%FEFHI-MS-BIND-DESC-LENGTH is \(15, 8\), not \(16, 8\)/) do
      verify_adl_accessors(_1, origin: [7, 8], length: [16, 8])
    end
  end

  def test_refuses_another_table_and_a_bad_profile_name
    assert_refused(/not a fef table/) { _1[:table] = "word" }
    assert_raises(LM::Error) { LM::Gen::FefLayout.call(table, profile: "../x y") }
  end

  def test_refuses_fast_option_fields_that_are_not_the_descriptor_fields
    assert_refused(/fast_argument_option: %%FEFHI-FSO-MIN-ARGS is \(6, 6\), not \(7, 6\)/) do
      entry(_1, :argument_descriptor, "%%ARG-DESC-MIN-ARGS").merge!(position: 7, value: 7 * 64 + 6)
    end
  end

  def test_refuses_a_rule_the_reader_does_not_implement
    %i[start_pc instruction_fetch limit_pc header_length fast_argument_option].each do |key|
      assert_refused(/#{key}: the rule is not the one/) { _1[key][:rule] += " and more" }
    end
  end

  def test_refuses_a_byte_specifier_that_is_not_its_position_and_size
    assert_refused(/value 1 is not position\*64\+size/) { entry(_1, :header_fields, "%%FEFH-PC")[:value] = 1 }
  end

  def test_refuses_a_number_that_is_not_a_non_negative_integer
    assert_refused(/"1\\n#define X" is not a non-negative integer/) { _1[:start_pc][:word] = "1\n#define X" }
    assert_refused(/-1 is not a non-negative integer/) { _1[:adl_arg_syntax][:entries][0][:code] = -1 }
  end

  def test_refuses_fetch_halves_the_reader_does_not_implement
    assert_refused(/instruction_fetch: even_pc/) { _1[:instruction_fetch][:even_pc][:position] = 16 }
  end

  def test_refuses_adl_bounds_the_microcode_does_not_read
    assert_refused(/no label reads %FEFHI-MISC/) do |t|
      t[:microcode_references][:entries].reject! { _1[:name] == "%%FEFHI-MS-BIND-DESC-LENGTH" }
    end
    assert_refused(/accessors: FEF-ADL-ORIGIN does not read %FEFHI-MISC/) do |t|
      t[:accessors][:entries].find { _1[:name] == "FEF-ADL-ORIGIN" }[:word] = 4
    end
  end

  def test_generates_the_adl_walk_codes_and_entry_fields
    out = generate(table)
    assert_includes out, "#define LM_FEF_NAME_PRESENT_POS 16\n"
    assert_includes out, "#define LM_FEF_ARG_SYNTAX_MASK 0x00000070u\n"
    assert_includes out, "#define LM_FEF_ADL_NAME_PRESENT_CODE 1\n"
    assert_includes out, "#define LM_FEF_ADL_INIT_SYNTAXES 0x0000000au\n"
    assert_includes out, "#define LM_FEF_ADL_INIT_OPTIONS 0x0000005cu\n"
  end

  def test_generates_the_adl_syntax_and_init_option_codes
    out = generate(table)
    assert_includes out, "#define LM_FEF_ARG_REQ 0\n"
    assert_includes out, "#define LM_FEF_ARG_INTERNAL_AUX 6\n"
    assert_includes out, "#define LM_FEF_INI_EFF_ADR 6\n"
  end

  def test_refuses_an_adl_walk_the_reader_does_not_implement
    assert_refused(/adl_location: the rule/) { _1[:adl_location][:rule] += "." }
    assert_refused(/adl_location: the origin/) { _1[:adl_location][:origin][:from] = "the ADL's first word" }
    assert_refused(/adl_location: the origin/) { _1[:adl_location][:origin][:name] = "%%FEFHI-MS-LOCAL-BLOCK-LENGTH" }
    assert_refused(/adl_entry_words: the order/) { _1[:adl_entry_words][:order].reverse! }
    assert_refused(/adl_entry_words: the name and init words/) do
      _1[:adl_entry_words][:init_word][:field] = "%%FEF-DES-DT"
    end
    assert_refused(/adl_entry_words: options: "X" has no code below 32/) do
      _1[:adl_entry_words][:init_word][:options] << {name: "X", code: 32}
    end
  end

  private

  def table = MODEL.symbolized_table

  def generate(t) = LM::Gen::FefLayout.call(t, profile: "100")

  def entry(t, key, name) = t[key][:entries].find { _1[:name] == name }

  # Marks the two ADL accessors verified, reading (position, size).
  def verify_adl_accessors(t, origin:, length:)
    {"FEF-ADL-ORIGIN" => origin, "FEF-ADL-LENGTH" => length}.each do |name, (position, size)|
      accessor = entry(t, :accessors, name)
      accessor.delete(:status)
      accessor.merge!(position:, size:)
    end
  end

  def assert_refused(message)
    t = table
    yield t
    error = assert_raises(LM::Error) { generate(t) }
    assert_match(message, error.message)
  end
end
