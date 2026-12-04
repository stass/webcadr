# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/cadr_tables"

# The processor-table generator (tools/lib/lm/gen/cadr_tables.rb): the
# header's sizes, fields and codes, the ALU rows and their check against the
# formulas, and the rejection of malformed tables.
class TestGenCadrTables < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TABLE = JSON.parse(File.read(File.join(PROFILE, "cadr.json"))).freeze
  GEN = LM::Gen::CadrTables

  def header = @header ||= GEN.header(TABLE, profile: "100")

  def defined(name) = Integer(header[/^#define #{name} (\d+)$/, 1] || flunk("no #{name}"), 10)

  def with_alu(code, result:, kind: nil)
    functions = TABLE["alu_functions"].map { _1["code"] == code ? _1.merge("result" => result, "kind" => kind || _1["kind"]) : _1 }
    TABLE.merge("alu_functions" => functions)
  end

  def test_every_field_is_defined_at_its_cadr_json_position_and_width
    TABLE["fields"].each do |field|
      high, low = field["bits"]
      name = GEN.c_ident(field["name"])

      assert_equal low, defined("LM_CADR_F_#{name}_POS"), field["name"]
      assert_equal high - low + 1, defined("LM_CADR_F_#{name}_SIZE"), field["name"]
      assert_includes header, "\tf.#{field["name"]} = (uint32_t)(word >> #{low}) & 0x#{((1 << (high - low + 1)) - 1).to_s(16)}u;"
    end
  end

  def test_sizes_give_words_and_index_width
    assert_equal 16_384, defined("LM_CADR_CONTROL_STORE_WORDS")
    assert_equal 14, defined("LM_CADR_CONTROL_STORE_INDEX_BITS")
    assert_equal 5, defined("LM_CADR_SPC_STACK_INDEX_BITS")
    assert_equal 19, defined("LM_CADR_SPC_STACK_WORD_BITS")
  end

  def test_code_tables_become_named_constants
    assert_equal 20, defined("LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP")
    assert_equal 27, defined("LM_CADR_DEST_MD_WRITE_MAP")
    assert_equal 31, defined("LM_CADR_ALU_M_PLUS_M")
    assert_equal 9, defined("LM_CADR_CALU_DIVIDE_FIRST_STEP")
    assert_equal 3, defined("LM_CADR_XFER_WRITE_I_MEM")
    assert_equal 5, defined("LM_CADR_MODE_PROMDISABLE_POS")
    assert_equal 28, defined("LM_CADR_IC_BUS_RESET_POS")
    assert_equal 17, defined("LM_CADR_DMEM_PARITY_POS")
  end

  def test_c_ident_spells_plus_and_joins_other_runs_with_underscores
    assert_equal "M_PLUS_M", GEN.c_ident("M+M")
    assert_equal "M_A_1", GEN.c_ident("M-A-1")
    assert_equal "PROG_BOOT", GEN.c_ident("PROG.BOOT")
  end

  def test_alu_rows_decompose_the_arithmetic_formulas_into_terms
    rows = GEN.alu_rows(TABLE)

    assert_equal (0..31).to_a, rows.map(&:code)
    # M - A - 1 + c: M plus the negated A, constant -1.
    assert_equal [:arithmetic, [0xc, 0xa], [0, 1], -1], rows[22].to_h.values_at(:kind, :terms, :negates, :constant)
    # (M | ~A) + (M & A) + c.
    assert_equal [[0xd, 0x8], [0, 0], 0], rows[21].to_h.values_at(:terms, :negates, :constant)
    assert_equal [:logical, [0x9, 0]], rows[9].to_h.values_at(:kind, :terms)
  end

  def test_formula_sign_is_bit_32_of_the_exact_sum_or_bit_31_of_a_logical_result
    assert_equal [0x8000_0000, 0], GEN.evaluate_formula("M + A + c", m: 0x7fff_ffff, a: 0, c: 1, kind: :arithmetic)
    assert_equal [0, 1], GEN.evaluate_formula("M + A + c", m: 0x8000_0000, a: 0x8000_0000, c: 0, kind: :arithmetic)
    assert_equal [0xffff_ffff, 1], GEN.evaluate_formula("all ones", m: 0, a: 0, c: 0, kind: :logical)
  end

  def test_alu_vectors_cover_every_function_and_carry
    text = GEN.alu_vectors(TABLE, profile: "100")

    assert_includes text, "cadr_alu_vectors[#{32 * 2 * GEN::EDGES.size**2}]"
    assert_includes text, "\t{25, 1, 0x7fffffffu, 0x00000000u, 0x80000000u, 0},"
  end

  def test_mixed_bitwise_operators_without_parentheses_are_rejected
    error = assert_raises(LM::Error) { GEN.alu_rows(with_alu(1, result: "M & A | M")) }
    assert_match(/mixed bitwise/, error.message)
  end

  def test_a_bitwise_operator_in_a_sum_without_parentheses_is_rejected
    assert_raises(LM::Error) { GEN.alu_rows(with_alu(29, result: "M + M & A + c")) }
  end

  def test_a_bit_field_outside_its_register_is_rejected
    map = TABLE["map"].map do |entry|
      next entry unless entry["name"] == "level_2_entry"

      entry.merge("bit_fields" => entry["bit_fields"].map { _1["name"] == "physical_page" ? _1.merge("bits" => [0, 13]) : _1 })
    end
    assert_raises(LM::Error) { GEN.header(TABLE.merge("map" => map), profile: "100") }
  end

  def test_address_ranges_become_octal_first_and_last_constants
    assert_includes header, "#define LM_CADR_XBUS_DISK_CONTROLLER_FIRST 017377774u"
    assert_includes header, "#define LM_CADR_XBUS_DISK_CONTROLLER_LAST 017377777u"
    assert_includes header, "#define LM_CADR_UNIBUS_TAPE_CONTROLLER_FIRST 0772520u"
    assert_includes header, "#define LM_CADR_ADDR_XBUS_MEMORY_FIRST 00u"
  end

  def test_an_address_range_that_is_not_octal_or_is_empty_is_rejected
    [%w[17377774 17377779], %w[17377777 17377774], [17_377_774, "17377777"], %w[17377774]].each do |pair|
      devices = TABLE["xbus_io_devices"].map { _1["name"] == "disk_controller" ? _1.merge("octal" => pair) : _1 }
      assert_raises(LM::Error, pair.inspect) { GEN.header(TABLE.merge("xbus_io_devices" => devices), profile: "100") }
    end
  end

  def test_a_logical_function_with_the_carry_is_rejected
    assert_raises(LM::Error) { GEN.alu_rows(with_alu(1, result: "M & A + c")) }
  end

  def test_an_arithmetic_function_without_the_carry_is_rejected
    assert_raises(LM::Error) { GEN.alu_rows(with_alu(25, result: "M + A")) }
  end

  def test_an_unknown_formula_token_is_rejected
    assert_raises(LM::Error) { GEN.alu_rows(with_alu(3, result: "M * 2")) }
  end

  def test_a_size_that_is_not_a_power_of_two_is_rejected
    sizes = TABLE["sizes"].map { _1["name"] == "a_memory" ? _1.merge("words" => 1000) : _1 }
    assert_raises(LM::Error) { GEN.header(TABLE.merge("sizes" => sizes), profile: "100") }
  end

  def test_a_field_outside_the_word_is_rejected
    fields = TABLE["fields"].map { _1["name"] == "unused_47" ? _1.merge("bits" => [48, 48]) : _1 }
    assert_raises(LM::Error) { GEN.header(TABLE.merge("fields" => fields), profile: "100") }
  end
end
