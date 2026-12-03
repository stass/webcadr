# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/fef_layout"

# Runs the FEF layout generator on the profile's fef table and on broken
# copies of it. Each test parses a fresh copy, so a test may edit its own.
class TestGenFefLayout < Minitest::Test
  TABLE = File.expand_path("../../profiles/100/fef.json", __dir__)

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

  def test_refuses_a_malformed_limit_length
    assert_refused(/limit_pc: malformed length/) { _1[:limit_pc].delete(:length) }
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

  def test_refuses_header_words_out_of_order_or_a_wrong_header_length
    assert_refused(/header_words: entry 1/) { _1[:header_words][:entries][1][:code] = 2 }
    assert_refused(/header_words: assignment/) { _1[:header_words][:assignment][:shift] = 1 }
    assert_refused(/header_length: 7 is not 6/) { _1[:header_length][:words] = 7 }
  end

  def test_refuses_masks_and_plain_values_that_are_not_their_fields
    assert_refused(/%FEFH-PC is not the mask of %%FEFH-PC/) { entry(_1, :header_fields, "%FEFH-PC")[:value] = 1 }
    assert_refused(/neither a field nor a mask/) { entry(_1, :header_fields, "%FEFH-PC").delete(:mask_of) }
    assert_refused(/value 1 is not position\*64\+size/) { entry(_1, :header_fields, "%%FEFH-PC")[:value] = 1 }
  end

  def test_refuses_facts_that_disagree_between_sections
    assert_refused(/start_pc: %%FEFH-PC is \(0, 15\), not \(0, 14\)/) { _1[:start_pc][:size] = 14 }
    assert_refused(/start_pc: word 1 is not %FEFHI-IPC/) { _1[:start_pc][:word] = 1 }
    assert_refused(/instruction_fetch: even_pc/) { _1[:instruction_fetch][:even_pc][:position] = 16 }
    assert_refused(/not two halfwords/) { _1[:limit_pc][:halfwords_per_word] = 4 }
    assert_refused(/limit_pc: no accessor/) { _1[:limit_pc][:length][:name] = "FEF-SIZE" }
    assert_refused(/limit_pc: accessor FEF-LENGTH does not read/) { _1[:limit_pc][:length][:word] = 2 }
    assert_refused(/fast_argument_option: format/) { _1[:fast_argument_option][:format] = "OTHER" }
    assert_refused(/defines no %%FEFH-FAST/) { _1[:fast_argument_option][:flag] = "%%FEFH-FAST" }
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

  def test_refuses_a_malformed_code
    codes = table[:adl_init_options].merge(entries: [{name: "FEF-INI-NONE", code: -1}])
    error = assert_raises(LM::Error) { generate(table.merge(adl_init_options: codes)) }
    assert_match(/adl_init_options: malformed entry/, error.message)
  end

  def test_refuses_an_adl_walk_the_reader_does_not_implement
    assert_refused(/adl_location: the rule/) { _1[:adl_location][:rule] += "." }
    assert_refused(/adl_location: the origin/) { _1[:adl_location][:length][:unit] = "words" }
    assert_refused(/adl_location: the origin/) { _1[:adl_location][:origin][:name] = "%%FEFHI-MS-LOCAL-BLOCK-LENGTH" }
    assert_refused(/adl_entry_words: the order/) { _1[:adl_entry_words][:order].reverse! }
    assert_refused(/adl_entry_words: the name and init words/) do
      _1[:adl_entry_words][:init_word][:field] = "%%FEF-DES-DT"
    end
    assert_refused(/adl_entry_words: options: "X" has no code below 32/) do
      _1[:adl_entry_words][:init_word][:options] << {name: "X", code: 32}
    end
  end

  def test_refuses_a_boxed_layout_not_ending_in_the_code
    assert_refused(/boxed_layout/) { _1[:boxed_layout][:parts].pop }
    assert_refused(/boxed_layout/) { _1[:boxed_layout][:parts].last[:conditional] = true }
  end

  private

  def table = JSON.parse(File.read(TABLE), symbolize_names: true)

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
