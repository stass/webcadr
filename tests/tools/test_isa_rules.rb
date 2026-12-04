# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/isa"
require_relative "../../tools/lib/lm/profile/isa_facts"

# The checks Datalog makes of the isa table: each constraint of
# rules/isa.dl, and each declaration that holds what a generator relies on
# check, has a broken copy of isa.dl that draws it (docs/profile-datalog.md
# section 7). The shared metadata constraints have theirs in
# test_device_rules.rb and test_metadata_rules.rb.
#
# A case edits facts by relation and column, never by their spelling in
# the file, so it does not depend on how a value is written or on the
# values of the rows it does not name: set changes the named columns of
# the rows a match selects, drop removes them, copy adds a changed copy of
# each, and add states a new fact. A match is a Hash of column names to
# patterns compared with ===, so a value, a Range or a Regexp selects.
# Every edit must select at least one row.
class TestIsaRules < Minitest::Test
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TEXT = File.read(File.join(PROFILE, "isa.dl")).freeze
  RULES = File.read(File.join(PROFILE, "rules/isa.dl")).freeze

  # One fact line of isa.dl: its relation and its values by column.
  Fact = Data.define(:relation, :values) do
    def to_s = "#{relation}(#{values.values.map { format(_1) }.join(", ")})."

    private def format(value)
      case value
      when Symbol, Integer then value.to_s
      when String then "\"#{value.gsub(/["\\]/) { "\\#{_1}" }.gsub("\n", "\\n").gsub("\t", "\\t")}\""
      else raise ArgumentError, "no fact value: #{value.inspect}"
      end
    end
  end

  FACT_LINE = /\A(\w+)\((.*)\)\.\z/
  TOKEN = /"(?:[^"\\]|\\.)*"|[^,\s]+/
  ESCAPES = { "n" => "\n", "t" => "\t", "r" => "\r" }.freeze

  def self.value_of(token)
    case token
    when /\A"(.*)"\z/m then Regexp.last_match(1).gsub(/\\(.)/) { ESCAPES.fetch(Regexp.last_match(1), Regexp.last_match(1)) }
    when /\A-?\d+\z/ then Integer(token, 10)
    else token.to_sym
    end
  end

  # The lines of isa.dl, each fact as a Fact and every other line as text.
  LINES = TEXT.lines(chomp: true).map do |line|
    match = FACT_LINE.match(line)
    next line unless match

    columns = LM::Isa::SCHEMA.fetch(match[1]).keys
    tokens = match[2].scan(TOKEN)
    raise "isa.dl: #{line} has #{tokens.size} values for #{columns.size} columns" unless tokens.size == columns.size

    Fact.new(relation: match[1], values: columns.zip(tokens.map { value_of(_1) }).to_h)
  end.freeze

  def test_the_table_loads
    assert_equal 16, LM::Isa.load(PROFILE).table.dig("instruction", "bits")
  end

  # The table the loader rebuilds is the extractor's record: the
  # extractor's mapping writes it back as isa.dl, every fact and citation.
  # Facts are a set, and the loader gives a list of bare citations sorted
  # (LM::Isa), so the lines are compared in sorted order. The table holds
  # plain values, as the record's JSON text would: the readers compare
  # them with Strings.
  def test_the_extractors_mapping_of_the_loaded_table_writes_isa_dl
    table = LM::Isa.load(PROFILE).table
    assert_equal TEXT.lines.sort, LM::Profile::IsaFacts.write(table).lines.sort
    assert_equal JSON.parse(JSON.generate(table)), table
  end

  def test_a_loaded_model_is_frozen_and_its_class_private
    model = LM::Isa.load(PROFILE)
    assert Ractor.shareable?(model)
    assert_raises(NameError) { LM::Isa::Model }
    assert_raises(NoMethodError) { model.with(table: {}) }
  end

  # The marks the extractor gives a destination field that is not
  # M-INST-DEST (profiles/100/README.md), written by the mapping, pass the
  # rules and come back as they were written.
  def test_a_destination_field_in_conflict_with_m_inst_dest_is_written_and_rebuilt
    table = JSON.parse(JSON.generate(LM::Isa.load(PROFILE).table))
    dest = table.dig("fields", "entries").find { _1["name"] == "M-INST-DEST" }
    table["destination_field"].merge!("status" => "unverified", "conflicts_with" => [dest.slice("name", "citation")],
                                      "confirm" => "E2")
    Dir.mktmpdir do |dir|
      path = File.join(dir, "isa.dl")
      File.write(path, LM::Profile::IsaFacts.write(table))
      assert_equal table, LM::Isa.load(PROFILE, isa: path).table
    end
  end

  def test_the_editor_writes_every_fact_back_as_it_reads
    assert_equal TEXT, "#{LINES.map(&:to_s).join("\n")}\n"
  end

  # ---- Facts and evidence ----

  def test_a_default_on_an_isa_fact_is_rejected =
    assert_violates("no_default", add("default", fact: :isa_instruction, text: "a guess"))

  def test_a_default_on_a_named_source_is_rejected =
    assert_violates("no_default_source", add("default", fact: :isa_opcodes, text: "a guess"))

  def test_an_oracle_only_isa_fact_is_rejected =
    assert_violates("no_oracle_only", set("status", { fact: :isa_instruction }, status: :oracle_only))

  def test_a_derivation_from_another_record_is_rejected =
    assert_violates("derived_target", add("derived_from", fact: :isa_instruction, source: :isa_long_branch))

  def test_a_conflict_with_a_record_not_a_source_is_rejected =
    assert_violates("conflict_target", add("status", fact: :isa_destination_field, status: :unverified),
                    add("confirm", fact: :isa_destination_field, text: "E2"),
                    add("conflicts_with", fact: :isa_destination_field, other: :isa_field_m_inst_dest))

  def test_a_derived_record_not_derived_from_a_part_is_rejected =
    assert_violates("derived_parts", drop("derived_from", { fact: :isa_register_7, source: :isa_register_7_handler }))

  # ---- Ordered lists and conditions ----

  def test_a_list_not_numbered_from_zero_is_rejected =
    assert_violates("ordinal_dense", drop("isa_test_block", { label: "QBRALW" }))

  def test_an_operand_argument_list_with_a_gap_is_rejected =
    assert_violates("arg_dense", drop("isa_operand_arg", { test: :isa_test_4, name: "Q-DATA-TYPE" }))

  def test_a_membership_list_with_a_gap_is_rejected =
    assert_violates("when_values_dense", drop("isa_when_values", { owner: :isa_op_8_index, element: 0 }))

  def test_a_value_without_its_condition_is_rejected =
    assert_violates("when_held", drop("isa_when", { owner: :isa_op_1 }))

  def test_values_without_their_condition_are_rejected =
    assert_violates("when_values_held", drop("isa_when", { owner: :isa_op_8_index }))

  def test_a_word_without_its_condition_is_rejected =
    assert_violates("when_word_held", drop("isa_when", { owner: :isa_length_0, variable: "DISP" }))

  def test_bits_without_their_condition_are_rejected =
    assert_violates("when_bits_held", drop("isa_when", { owner: :isa_extended_address, variable: "OP" }))

  def test_a_start_without_its_condition_is_rejected =
    assert_violates("when_from_held", drop("isa_when", { owner: :isa_op_6_cases1 }))

  def test_a_membership_test_without_values_is_rejected =
    assert_violates("when_in", drop("isa_when_values", { owner: :isa_op_8_index }))

  def test_a_membership_test_with_one_value_is_rejected =
    assert_violates("when_in_value", add("isa_when_value", owner: :isa_op_8_index, ordinal: 0, value: 2))

  def test_a_null_test_with_a_value_is_rejected =
    assert_violates("when_null", add("isa_when_value", owner: :isa_address_modes_mask, ordinal: 1, value: 0))

  def test_a_comparison_without_a_value_is_rejected =
    assert_violates("when_value", drop("isa_when_value", { owner: :isa_op_1 }))

  def test_a_comparison_with_values_is_rejected =
    assert_violates("when_values", add("isa_when_values", owner: :isa_op_1, ordinal: 0, element: 0, value: 9))

  # The long-branch marker is the largest value of the length clause's
  # DISP field, so no narrower field holds it.
  def test_a_value_wider_than_its_bit_field_is_rejected =
    assert_violates("when_in_field", set("isa_when_bits", { owner: :isa_length_0, ordinal: 1 }, size: :pred.to_proc))

  def test_a_tested_field_outside_its_variable_is_rejected =
    assert_violates("field_of_variable",
                    set("isa_when_bits", { owner: :isa_length_0, ordinal: 1 }, size: :succ.to_proc))

  def test_an_index_wider_than_its_variable_is_rejected =
    assert_violates("field_of_value", set("isa_index", { id: :isa_op_6_cases0_index }, variable: "DEST"))

  # ---- Instruction width and fields ----

  def test_a_field_beyond_the_instruction_width_is_rejected =
    assert_violates("instruction_wide", set("isa_instruction", { id: :isa_instruction }, bits: :pred.to_proc))

  def test_a_width_no_disassembler_field_ends_at_is_rejected =
    assert_violates("instruction_reached", set("isa_instruction", { id: :isa_instruction }, bits: :succ.to_proc))

  def test_an_instruction_not_sixteen_bits_wide_is_rejected =
    assert_violates("instruction_sixteen", set("isa_instruction", { id: :isa_instruction }, bits: ->(bits) { bits * 2 }))

  def test_a_destination_byte_not_its_position_and_size_is_rejected =
    assert_violates("destination_byte",
                    set("isa_destination_field", { id: :isa_destination_field }, value: :succ.to_proc))

  def test_a_destination_field_not_m_inst_dest_is_rejected =
    assert_violates("destination_field", set("isa_field", { name: "M-INST-DEST" }, size: :succ.to_proc))

  # The extractor's mark of that disagreement (README.md), citing the
  # field, admits it; one citing another line does not. The wider field
  # still breaks the rules that decode through it.
  def test_a_destination_field_naming_m_inst_dest_in_conflicts_with_is_admitted
    conflict = :isa_destination_field_conflict0
    marked = lambda do |cited|
      rejection(set("isa_field", { name: "M-INST-DEST" }, size: :succ.to_proc),
                add("status", fact: :isa_destination_field, status: :unverified),
                add("confirm", fact: :isa_destination_field, text: "E2"),
                add("source", id: conflict, kind: :name, name: "M-INST-DEST"),
                copy("cite_line", { fact: cited }, fact: conflict),
                add("conflicts_with", fact: :isa_destination_field, other: conflict))
    end
    refute_match(/constraint destination_field violated/, marked.(:isa_field_m_inst_dest))
    assert_match(/constraint destination_field violated/, marked.(:isa_destination_field))
  end

  def test_a_destination_field_not_the_disassemblers_dest_is_rejected =
    assert_violates("destination_ldb", set("isa_ldb", { variable: "DEST" }, size: :succ.to_proc))

  # ---- Dispatch ----

  def test_a_dispatch_field_that_is_no_field_is_rejected =
    assert_violates("dispatch_field", set("isa_dispatch_field", { section: :isa_opcodes }, field: "M-INST-OPCODE"))

  def test_a_dispatch_section_without_a_field_is_rejected =
    assert_violates("dispatch_section", drop("isa_dispatch_field", { section: :isa_branches }))

  def test_a_dispatch_value_beyond_its_field_is_rejected =
    assert_violates("dispatch_range", set("isa_field", { name: "M-INST-SUB-OPCODE" }, size: :pred.to_proc))

  def test_a_dispatch_missing_a_value_of_its_field_is_rejected =
    assert_violates("dispatch_count", set("isa_field", { name: "M-INST-SUB-OPCODE" }, size: :succ.to_proc))

  def test_a_dispatch_entry_without_a_label_is_rejected =
    assert_violates("dispatch_entry", drop("isa_entry", { owner: :isa_opcodes_0 }))

  # ---- Microcode tests ----

  def test_a_test_in_an_unlisted_block_is_rejected =
    assert_violates("test_block", set("isa_test", { id: :isa_test_0 }, label: "QNOWHERE"))

  def test_an_operand_of_two_kinds_is_rejected =
    assert_violates("operand_kind", add("isa_operand_name", test: :isa_test_0, ordinal: 0, name: "M-A"))

  # The register is 32 bits wide, so no operand past bit 0 spans it.
  def test_a_bit_operand_beyond_the_register_is_rejected =
    assert_violates("operand_bits", set("isa_operand_bits", { test: :isa_test_2 }, size: 32))

  def test_operand_arguments_without_a_form_are_rejected =
    assert_violates("operand_args", drop("isa_operand_form", { test: :isa_test_4 }))

  # ---- Clauses ----

  def test_an_unconditional_clause_before_the_last_is_rejected =
    assert_violates("clause_open_last",
                    drop("isa_when", { owner: :isa_op_0 }), drop("isa_when_value", { owner: :isa_op_0 }))

  def test_a_conditional_last_clause_is_rejected =
    assert_violates("clause_closed_end",
                    add("isa_when", owner: :isa_op_9, ordinal: 0, variable: "SECOND-WORD", test: "null"))

  def test_a_length_test_of_a_field_the_length_function_does_not_read_is_rejected =
    assert_violates("length_field", set("isa_ldb", { function: "FEF-INSTRUCTION-LENGTH", variable: "DISP" },
                                        function: "DISASSEMBLE-ADDRESS"))

  def test_a_dispatch_field_past_32_bits_is_rejected =
    assert_violates("field_word", set("isa_field", { name: value_at("isa_dispatch_field", { section: :isa_opcodes }, :field) },
                                      size: 32))

  def test_a_length_test_without_a_word_is_rejected =
    assert_violates("length_word", drop("isa_when_word", { owner: :isa_length_1 }))

  # FEF-INSTRUCTION-LENGTH reading OP or DISP wider than the decoder does,
  # its length clauses testing what it reads.
  def test_a_length_test_of_another_opcode_field_is_rejected =
    assert_violates("length_opcode", *widened_length_read("OP"))

  def test_a_length_test_of_another_displacement_field_is_rejected =
    assert_violates("length_displacement", *widened_length_read("DISP"))

  # ---- LAP symbols ----

  def test_a_lap_field_that_is_no_field_is_rejected =
    assert_violates("lap_field",
                    set("isa_lap_field", { symbol: :isa_lap_1, field: "M-INST-DELTA" }, field: "M-INST-NOWHERE"))

  def test_a_lap_field_beyond_the_instruction_width_is_rejected =
    assert_violates("lap_field_width", copy("isa_lap_field", { symbol: :isa_lap_1, field: "M-INST-DELTA" },
                                            ordinal: :succ.to_proc, field: "M-INST-ADR-*2+X"))

  def test_a_lap_symbol_missing_a_field_is_rejected =
    assert_violates("lap_fields_all", drop("isa_lap_field", { symbol: :isa_lap_1, field: "M-INST-DELTA" }))

  def test_a_lap_symbol_defined_twice_and_not_unverified_is_rejected =
    assert_violates("lap_repeated",
                    set("isa_lap_symbol", { id: :isa_lap_1 }, name: value_at("isa_lap_symbol", { id: :isa_lap_0 }, :name)))

  def test_a_lap_field_value_not_in_the_symbols_value_is_rejected =
    assert_violates("lap_field_value",
                    set("isa_lap_field", { symbol: :isa_lap_1, field: "M-INST-OP" }, value: :succ.to_proc))

  # ---- Branch conditions ----

  def test_a_condition_field_that_is_no_field_is_rejected =
    assert_violates("condition_field",
                    set("isa_condition_field", { condition: :isa_condition_1 }, field: "M-INST-NOWHERE"))

  def test_a_condition_value_not_its_sub_opcode_in_place_is_rejected =
    assert_violates("condition_value", set("isa_condition_field", { condition: :isa_condition_1 }, value: :succ.to_proc))

  def test_a_condition_without_its_field_is_rejected =
    assert_violates("condition_held", drop("isa_condition_field", { condition: :isa_condition_1 }))

  # ---- Sign extensions ----

  def test_a_sign_mask_not_the_negated_threshold_is_rejected =
    assert_violates("sign_mask", set("isa_sign_extension", { id: :isa_sign_1 }, or_mask: :succ.to_proc))

  def test_a_sign_extension_testing_less_than_is_rejected =
    assert_violates("sign_test", set("isa_sign_extension", { id: :isa_sign_1 }, test: "<"))

  # ---- Branch displacement ----

  def test_a_displacement_field_that_is_no_field_is_rejected =
    assert_violates("displacement_field",
                    set("isa_branch_displacement", { id: :isa_branch_displacement }, field: "M-INST-NOWHERE"))

# M-INST-REGISTER's top bit is buffer bit 8 too, so the recorded test
# still reads the record's bit 2 of it.
def test_a_displacement_field_other_than_disp_is_rejected =
  assert_violates("displacement_disp",
                  set("isa_branch_displacement", { id: :isa_branch_displacement }, field: "M-INST-REGISTER"),
                  set("isa_branch_microcode", { id: :isa_branch_displacement_microcode },
                      negative_from: 4, displacement_bit: 2))

  def test_a_microcode_bound_not_the_power_of_its_bit_is_rejected =
    assert_violates("micro_bound", set("isa_branch_microcode", { id: :isa_branch_displacement_microcode },
                                       displacement_bit: :pred.to_proc))

  # Two bits up the bound passes the top of the displacement.
  def test_a_microcode_bound_beyond_the_displacement_is_rejected =
    assert_violates("micro_in_displacement",
                    set("isa_branch_microcode", { id: :isa_branch_displacement_microcode },
                        displacement_bit: ->(bit) { bit + 2 }, negative_from: ->(bound) { bound * 4 }))

  def test_a_microcode_label_in_no_listed_block_is_rejected =
    assert_violates("micro_label",
                    set("isa_branch_microcode", { id: :isa_branch_displacement_microcode }, label: "QNOWHERE"))

  # A bound one bit down, consistent in itself, contradicts the bit the
  # recorded test reads.
  def test_a_microcode_bound_not_the_bit_its_test_reads_is_rejected =
    assert_violates("micro_tested", set("isa_branch_microcode", { id: :isa_branch_displacement_microcode },
                                        displacement_bit: :pred.to_proc, negative_from: ->(bound) { bound / 2 }))

# The first test at the label reads another bit; a later one reads the
# record's.
def test_a_microcode_bit_test_not_the_first_at_its_label_is_rejected =
  assert_violates("micro_test",
                  set("isa_operand_bits", { test: :isa_test_0, ordinal: 0 }, position: :pred.to_proc),
                  add("isa_test", id: :isa_test_late, ordinal: 8, label: "QBRALW", instruction: "CALL-IF-BIT-SET"),
                  add("isa_operand_bits", test: :isa_test_late, ordinal: 0, position: 9, size: 1),
                  add("isa_operand_name", test: :isa_test_late, ordinal: 1, name: "M-B"),
                  copy("cite_line", { fact: :isa_test_0 }, fact: :isa_test_late))

  # The test and the record moved one bit down together: the bit read is
  # no longer the displacement field's top.
  def test_a_microcode_bit_test_below_the_displacement_top_is_rejected =
    assert_violates("micro_top",
                    set("isa_branch_microcode", { id: :isa_branch_displacement_microcode },
                        bit: :pred.to_proc, displacement_bit: :pred.to_proc, negative_from: ->(bound) { bound / 2 }),
                    set("isa_operand_bits", { test: :isa_test_0, ordinal: 0 }, position: :pred.to_proc))

  def test_a_disassembler_bound_not_one_past_a_greater_than_threshold_is_rejected =
    assert_violates("disassembler_bound", set("isa_branch_disassembler", { id: :isa_branch_displacement_disassembler },
                                              negative_from: :succ.to_proc))

  def test_a_disassembler_bound_not_an_at_least_threshold_is_rejected =
    assert_violates("disassembler_bound_eq",
                    set("isa_branch_disassembler", { id: :isa_branch_displacement_disassembler }, test: ">="))

  def test_a_disassembler_bound_no_sign_extension_states_is_rejected =
    assert_violates("disassembler_sign",
                    set("isa_branch_disassembler", { id: :isa_branch_displacement_disassembler }, variable: "OP"))

  def test_disagreeing_displacement_bounds_not_unverified_are_rejected =
    assert_violates("displacement_agree", drop("status", { fact: :isa_branch_displacement }))

  # ---- Misc encoding ----

  def test_a_misc_encoding_without_its_tested_bit_is_rejected =
    assert_violates("misc_tested",
                    drop("derived_from", { fact: :isa_misc_encoding, source: :isa_misc_encoding_from4 }))

  def test_a_misc_extension_not_what_the_tested_bit_adds_is_rejected =
    assert_violates("misc_added", set("isa_source_test", { source: :isa_misc_encoding_from4 }, added: :succ.to_proc))

  def test_a_tested_mask_of_two_bits_is_rejected =
    assert_violates("misc_mask_bit",
                    set("isa_source_test", { source: :isa_misc_encoding_from4 }, mask: ->(mask) { mask * 3 }))

  def test_a_tested_variable_the_disassembler_does_not_read_is_rejected =
    assert_violates("misc_mask_field",
                    set("isa_source_test", { source: :isa_misc_encoding_from4 }, tested: "SUB-OPCODE"))

  def test_a_misc_extension_not_one_past_the_displacement_is_rejected =
    assert_violates("misc_extension", set("isa_misc_encoding", { id: :isa_misc_encoding }, extension: ->(e) { e * 2 }))

  def test_a_misc_word_no_cited_opcode_gives_is_rejected =
    assert_violates("misc_opcode", set("isa_misc_encoding", { id: :isa_misc_encoding }, misc: :succ.to_proc))

  def test_a_misc1_word_no_cited_opcode_gives_is_rejected =
    assert_violates("misc1_opcode", set("isa_misc_encoding", { id: :isa_misc_encoding }, misc1: :succ.to_proc))

  def test_a_misc_extension_on_another_sub_opcode_bit_is_rejected =
    assert_violates("misc_next", set("isa_source_test", { source: :isa_misc_encoding_from4 }, mask: ->(mask) { mask * 2 }))

# The symbol, its source and the dispatch entry renamed together.
def test_a_misc_base_not_the_lap_symbol_misc_is_rejected =
  assert_violates("misc_named", set("isa_lap_symbol", { name: "MISC" }, name: "QADD"),
                  set("source", { id: :isa_misc_encoding_from0 }, name: "QADD"),
                  set("isa_entry", { owner: :isa_opcodes_13, label: "MISC" }, label: "QADD"))

  def test_a_misc_opcode_dispatching_to_another_handler_is_rejected =
    assert_violates("misc_handler", set("isa_entry", { owner: :isa_opcodes_13, label: "MISC" }, label: "QADD"))

  # ---- Required destinations ----

  # The largest code the column admits lies past any destination field.
  def test_a_required_code_beyond_the_destination_field_is_rejected =
    assert_violates("required_code", set("isa_required_code", { required: :isa_required_3 }, code: 65_535))

  def test_a_required_code_no_destination_names_is_rejected =
    assert_violates("required_code_named", set("isa_required_code", { required: :isa_required_3 }, code: :pred.to_proc))

  def test_a_destination_code_not_listed_is_rejected =
    assert_violates("required_code_listed", drop("isa_required_code", { required: :isa_required_3 }))

  # D-NEXT still supplies D-PDL's code, so required_code_named holds and
  # only the name is wrong.
  def test_a_required_destination_that_is_no_lap_symbol_is_rejected =
    assert_violates("required_destination",
                    set("isa_required_destination", { required: :isa_required_0, name: "D-PDL" }, name: "D-NONEXISTENT"))

  # ---- Opcode and register ----

  def test_a_narrow_opcode_the_disassembler_does_not_read_is_rejected =
    assert_violates("opcode_narrow",
                    set("isa_operations_opcode", { id: :isa_operations_opcode }, narrow_size: :pred.to_proc))

  def test_a_wide_opcode_the_disassembler_does_not_read_is_rejected =
    assert_violates("opcode_wide", set("isa_operations_opcode", { id: :isa_operations_opcode }, wide_size: :succ.to_proc))

  def test_a_wide_opcode_at_another_position_is_rejected =
    assert_violates("opcode_widen",
                    set("isa_operations_opcode", { id: :isa_operations_opcode }, wide_position: :succ.to_proc))

  def test_a_wide_opcode_not_one_bit_wider_is_rejected =
    assert_violates("opcode_widen_bit",
                    set("isa_operations_opcode", { id: :isa_operations_opcode }, wide_size: :pred.to_proc))

  # The largest bound the column admits lies past any narrow opcode.
  def test_an_opcode_bound_beyond_the_narrow_field_is_rejected =
    assert_violates("opcode_below", set("isa_operations_opcode", { id: :isa_operations_opcode }, below: 65_535))

  def test_a_register_not_at_the_top_of_the_displacement_is_rejected =
    assert_violates("register_top", set("isa_ldb", { variable: "REG" }, position: :succ.to_proc))

  def test_a_register_not_above_the_displacement_is_rejected =
    assert_violates("register_above",
                    set("isa_ldb", { variable: "REG", word: "WD" }, position: disassembler_field("DISP", :position),
                                                                    size: disassembler_field("DISP", :size)))

  def test_a_field_the_disassembler_does_not_read_once_is_rejected =
    assert_violates("single_read", set("isa_ldb", { variable: "SUBOP" }, function: "FEF-INSTRUCTION-LENGTH"))

  def test_a_name_list_indexed_by_an_unread_variable_is_rejected =
    assert_violates("names_variable", set("isa_names", { id: :isa_op_1_names1 }, variable: "DESTINATION"))

  def test_a_name_list_not_two_to_its_size_long_is_rejected =
    assert_violates("names_count", set("isa_names_bits", { names: :isa_op_6_cases0_names0 }, size: :succ.to_proc))

  def test_a_name_list_without_names_is_rejected =
    assert_violates("names_held", drop("isa_name", { names: :isa_op_1_names1 }))

  def test_a_clause_setting_an_unread_variable_is_rejected =
    assert_violates("sets_variable", set("isa_sets", { owner: :isa_op_5 }, variable: "DISPLACEMENT"))

  def test_an_index_of_an_unread_variable_is_rejected =
    assert_violates("index_variable", set("isa_index", { id: :isa_op_8_index }, variable: "INDEX"))

  def test_an_index_with_two_conditions_is_rejected =
    assert_violates("index_when", copy("isa_when", { owner: :isa_op_6_cases0_index }, ordinal: :succ.to_proc))

  def test_an_offset_of_an_unread_variable_is_rejected =
    assert_violates("offset_variable", set("isa_offset", { owner: :isa_op_6_cases1 }, variable: "OFFSET"))

  # A cited, unconditional case of a case, which is otherwise well formed:
  # cases nest one level.
  def test_a_case_of_a_case_is_rejected =
    assert_violates("case_owner", add("isa_case", id: :isa_nested, operation: :isa_op_6_cases0, ordinal: 0),
                    copy("cite_line", { fact: :isa_op_6_cases0 }, fact: :isa_nested))

  # Past the rules, the loader stops at a case of a case before it
  # recurses into it.
  def test_the_loader_refuses_a_case_of_a_case =
    assert_match(/nest/, assert_raises(LM::Error) do
      reading do |relations|
        cite = relations.fetch("cite_line").find { _1[:fact] == :isa_op_6_cases0 }
        relations.merge("isa_case" => [*relations.fetch("isa_case"), { id: :isa_nested, operation: :isa_op_6_cases0, ordinal: 0 }],
                        "cite_line" => [*relations.fetch("cite_line"), cite.merge(fact: :isa_nested)])
      end
    end.message)

  def test_operations_not_ending_in_the_undefined_fallback_are_rejected =
    assert_violates("operations_fallback", drop("isa_undefined", { owner: :isa_op_9 }))

  # ---- Address modes ----

  def test_a_mask_not_the_offset_below_the_register_is_rejected =
    assert_violates("mask_offset", set("isa_address_mask", { id: :isa_address_modes_mask }, mask: :pred.to_proc))

  def test_a_mode_with_reversed_registers_is_rejected =
    assert_violates("mode_registers", set("isa_address_mode", { id: :isa_one_word_7 },
                                          registers_from: value_at("isa_address_mode", { id: :isa_one_word_7 },
                                                                   :registers_to) + 1))

  def test_a_mode_with_reversed_offsets_is_rejected =
    assert_violates("mode_offsets", set("isa_address_mode", { id: :isa_one_word_4 },
                                        offsets_from: value_at("isa_address_mode", { id: :isa_one_word_4 },
                                                               :offsets_to) + 1))

  def test_a_mode_past_the_last_register_is_rejected =
    assert_violates("mode_register_range", set("isa_address_mode", { id: :isa_one_word_7 }, registers_to: :succ.to_proc))

  def test_a_mode_past_its_lists_top_offset_is_rejected =
    assert_violates("mode_offset_range", set("isa_address_mode", { id: :isa_one_word_7 }, offsets_to: :succ.to_proc))

  def test_overlapping_modes_are_rejected =
    assert_violates("mode_overlap", set("isa_address_mode", { id: :isa_one_word_6 }, offsets_from: :pred.to_proc))

  def test_modes_leaving_a_cell_uncovered_are_rejected =
    assert_violates("mode_cover", set("isa_address_mode", { id: :isa_one_word_6 }, offsets_to: :pred.to_proc))

  def test_a_named_undefined_mode_is_rejected =
    assert_violates("mode_named_undefined", add("isa_address_mode_name", mode: :isa_one_word_6, name: "UNDEFINED"))

  def test_a_mode_index_below_its_first_offset_is_rejected =
    assert_violates("mode_index", set("isa_address_mode", { id: :isa_one_word_5 }, index_minus: :succ.to_proc))

  # ---- Register 7 ----

  def test_a_handler_entry_the_dispatch_does_not_list_is_rejected =
    assert_violates("reg7_handler", set("isa_entry", { owner: :isa_register_7_handler }, label: "QNOWHERE"))

  def test_a_dispatch_entry_the_handler_does_not_list_is_rejected =
    assert_violates("reg7_handler_all", drop("isa_entry", { owner: :isa_register_7_handler }))

  def test_bounds_mapped_after_undefined_are_rejected =
    assert_violates("reg7_order", swapped("isa_bounds", { id: :isa_register_7_microcode }, :mapped_from, :undefined_from))

  def test_bounds_undefined_after_pop_are_rejected =
    assert_violates("reg7_order_pop", swapped("isa_bounds", { id: :isa_register_7_microcode }, :pop, :undefined_from))

  def test_disagreeing_register_7_bounds_not_unverified_are_rejected =
    assert_violates("reg7_agree", set("isa_bounds", { id: :isa_register_7_microcode }, pop: :pred.to_proc))

  def test_a_mapped_bound_no_mode_starts_at_is_rejected =
    assert_violates("reg7_mapped", set("isa_bounds", { id: :isa_register_7_disassembler }, mapped_from: :succ.to_proc))

  def test_an_undefined_bound_no_undefined_mode_starts_at_is_rejected =
    assert_violates("reg7_undefined", drop("isa_undefined", { owner: :isa_one_word_6 }))

  def test_a_pop_bound_no_mode_starts_at_is_rejected =
    assert_violates("reg7_pop", set("isa_bounds", { id: :isa_register_7_disassembler }, pop: :pred.to_proc))

  # ---- Extended address ----

  def test_an_extended_register_not_the_second_words_reg_is_rejected =
    assert_violates("extended_register",
                    set("isa_extended_address", { id: :isa_extended_address }, register_position: :succ.to_proc))

  def test_offset_fields_not_filling_the_offset_bits_are_rejected =
    assert_violates("extended_offset_bits",
                    set("isa_extended_address", { id: :isa_extended_address }, offset_bits: :succ.to_proc))

  def test_an_offset_field_not_starting_where_another_ends_is_rejected =
    assert_violates("extended_offset_chain", set("isa_offset_field", { address: :isa_extended_address, ordinal: 1 },
                                                 offset_position: :succ.to_proc))

  def test_offset_fields_starting_together_are_rejected =
    assert_violates("extended_offset_overlap",
                    set("isa_offset_field", { address: :isa_extended_address, ordinal: 0 },
                        offset_position: value_at("isa_offset_field", { address: :isa_extended_address, ordinal: 1 },
                                                  :offset_position)))

  def test_an_offset_field_starting_inside_another_is_rejected =
    assert_violates("extended_offset_overlap_end", set("isa_offset_field", { address: :isa_extended_address, ordinal: 1 },
                                                       offset_position: :pred.to_proc))

  def test_an_offset_field_beyond_the_instruction_width_is_rejected =
    assert_violates("extended_offset_word",
                    set("isa_offset_field", { address: :isa_extended_address, ordinal: 1 },
                        position: value_at("isa_instruction", { id: :isa_instruction }, :bits)))

  def test_an_extended_address_advancing_two_is_rejected =
    assert_violates("extended_advance",
                    set("isa_extended_address", { id: :isa_extended_address }, pc_advance: :succ.to_proc))

  def test_an_extended_op_test_not_of_the_narrow_opcode_is_rejected =
    assert_violates("extended_op", set("isa_when_bits", { owner: :isa_extended_address }, size: :succ.to_proc))

  # ---- Long branch ----

  def test_a_long_marker_no_two_halfword_clause_tests_is_rejected =
    assert_violates("long_marker", set("isa_when_value", { owner: :isa_length_0, ordinal: 1 }, value: :pred.to_proc))

  def test_a_long_marker_not_sign_extended_over_the_displacement_is_rejected =
    assert_violates("long_sign",
                    set("isa_long_displacement", { id: :isa_long_branch_displacement }, sign_extended: :pred.to_proc))

  def test_a_second_word_not_the_instruction_width_is_rejected =
    assert_violates("long_second_word", set("isa_second_word", { id: :isa_long_branch_second_word }, bits: :succ.to_proc))

  def test_a_second_word_not_negative_from_its_top_bit_is_rejected =
    assert_violates("long_negative",
                    set("isa_second_word", { id: :isa_long_branch_second_word }, negative_from: :succ.to_proc))

  def test_a_second_word_bound_no_sign_extension_states_is_rejected =
    assert_violates("long_sign_extension", set("isa_sign_extension", { id: :isa_sign_1 }, test: ">"))

  def test_a_microcode_constant_not_the_shifted_marker_is_rejected =
    assert_violates("long_constant", set("isa_long_microcode", { id: :isa_long_branch_microcode }, constant: :succ.to_proc))

  def test_a_microcode_marker_disagreeing_with_the_displacement_is_rejected =
    assert_violates("long_from", set("isa_long_microcode", { id: :isa_long_branch_microcode }, long_from: :pred.to_proc))

  def test_a_microcode_label_of_the_long_branch_in_no_listed_block_is_rejected =
    assert_violates("long_label", set("isa_long_microcode", { id: :isa_long_branch_microcode }, label: "QNOWHERE"))

  def test_a_record_without_a_part_its_relation_lists_is_rejected =
    assert_violates("part_present", drop("isa_part", { owner: :isa_long_branch, key: :second_word }))

  def test_parts_under_each_others_keys_are_rejected =
    assert_violates("part_kind", *exchanged_parts.map { |key, part| set("isa_part", { owner: :isa_long_branch, key: }, part:) })

  # Past the rules, the loader reports a part of the wrong relation as a
  # profile error, not a failed lookup.
  def test_the_loader_refuses_parts_under_each_others_keys
    parts = exchanged_parts
    assert_match(/second_word/, assert_raises(LM::Error) do
      reading do |relations|
        swapped = relations.fetch("isa_part").map { _1[:owner] == :isa_long_branch ? _1.merge(part: parts.fetch(_1[:key], _1[:part])) : _1 }
        relations.merge("isa_part" => swapped)
      end
    end.message)
  end

  # ---- Declarations the generators rely on ----

  def test_a_string_where_an_integer_belongs_is_rejected =
    assert_match(/column below holds integers, not the string "16"/,
                 rejection(set("isa_operations_opcode", { id: :isa_operations_opcode }, below: "16")))

  def test_a_field_of_no_bits_is_rejected =
    assert_match(/0 is outside 1\.\.32 \(column size\)/,
                 rejection(set("isa_ldb", { function: "DISASSEMBLE-INSTRUCTION", variable: "DEST" }, size: 0)))

  def test_an_offset_field_placed_below_bit_zero_is_rejected =
    assert_match(/-1 is outside 0\.\.\d+ \(column offset_position\)/,
                 rejection(set("isa_offset_field", { address: :isa_extended_address, ordinal: 0 }, offset_position: -1)))

  def test_a_branch_target_addend_beyond_two_is_rejected =
    assert_match(/is outside -2\.\.2 \(column addend\)/,
                 rejection(set("isa_target", { id: :isa_long_branch_short_target }, addend: ->(addend) { addend + 100 })))

  def test_a_branch_target_pc_advance_beyond_two_is_rejected =
    assert_match(/is outside 0\.\.2 \(column pc_advance\)/,
                 rejection(set("isa_target", { id: :isa_long_branch_long_target }, pc_advance: ->(advance) { advance + 100 })))

  def test_two_dispatch_entries_of_one_value_are_rejected =
    assert_match(/isa_dispatch: 2 rows for section=isa_opcodes, value=1\b/,
                 rejection(copy("isa_dispatch", { id: :isa_opcodes_1 }, id: :isa_opcodes_1_again)))

  # ---- Coverage ----

  def test_every_constraint_has_a_case
    labels = RULES.scan(/^(\w+) ::/).flatten.sort
    cases = File.read(__FILE__).scan(/assert_violates\("(\w+)"/).flatten.sort
    assert_equal labels, cases.uniq, "a constraint without a case, or a case of no constraint"
    assert_equal cases.uniq, cases, "a constraint with two cases"
  end

  private

  def rejection(*edits)
    lines = edits.reduce(LINES) { |all, edit| edit.call(all) }
    Dir.mktmpdir do |dir|
      path = File.join(dir, "isa.dl")
      File.write(path, "#{lines.map(&:to_s).join("\n")}\n")
      assert_raises(LM::Datalog::Error) { LM::Isa.load(PROFILE, isa: path) }.message
    end
  end

  def assert_violates(label, *edits) = assert_match(/constraint #{label} violated/, rejection(*edits))

  # The table the loader rebuilds from the checked relations of isa.dl as
  # the block changes them, past the rules: the loader's own guards.
  def reading
    relations = LM::Datalog.load(facts: LM::Isa.facts(PROFILE), rules: LM::Isa.rules(PROFILE), stated: LM::Isa::STATED,
                                 columns: LM::Isa::SCHEMA)
    LM::Isa::Reader.new(yield(relations)).table
  end

  # The long branch's second_word and short_target parts, each under the
  # other's key.
  def exchanged_parts
    part = ->(key) { value_at("isa_part", { owner: :isa_long_branch, key: }, :part) }
    { second_word: part.(:short_target), short_target: part.(:second_word) }
  end

  def selects?(line, relation, match) =
    line.is_a?(Fact) && line.relation == relation && match.all? { |column, pattern| pattern === line.values.fetch(column) }

  # An edit that applies change to each line the match selects and fails
  # when it selects none.
  def editing(relation, match, &change)
    lambda do |lines|
      assert lines.any? { selects?(_1, relation, match) }, "no #{relation} row matches #{match}"
      lines.flat_map { selects?(_1, relation, match) ? change.call(_1) : [_1] }
    end
  end

  # The selected rows with the columns changed: a column to a value, or
  # to a Proc of its old value.
  def set(relation, match, **changes) =
    editing(relation, match) { [changed(_1, changes)] }

  # The selected rows removed.
  def drop(relation, match) = editing(relation, match) { [] }

  # Each selected row kept, followed by a copy changed as set changes it.
  def copy(relation, match, **changes) =
    editing(relation, match) { [_1, changed(_1, changes)] }

  def changed(fact, changes)
    values = changes.to_h { |column, change| [column, change.is_a?(Proc) ? change.call(fact.values.fetch(column)) : change] }
    fact.with(values: fact.values.merge(values))
  end

  # The selected rows with the values of two columns exchanged.
  def swapped(relation, match, column, other) =
    editing(relation, match) { [changed(_1, column => _1.values.fetch(other), other => _1.values.fetch(column))] }

  # The value of column in the first row of isa.dl the match selects.
  def value_at(relation, match, column)
    fact = LINES.find { selects?(_1, relation, match) }
    assert fact, "no #{relation} row matches #{match}"
    fact.values.fetch(column)
  end

  # A column of the field DISASSEMBLE-INSTRUCTION reads variable from in
  # the instruction word.
  def disassembler_field(variable, column) =
    value_at("isa_ldb", { function: "DISASSEMBLE-INSTRUCTION", variable:, word: "WD" }, column)

  # FEF-INSTRUCTION-LENGTH's read of variable and its length clauses'
  # tests of it, each one bit wider.
  def widened_length_read(variable)
    tests = LINES.select { selects?(_1, "isa_when", { owner: /\Aisa_length_/, variable: }) }
                 .map { _1.values.slice(:owner, :ordinal) }
    [set("isa_ldb", { function: "FEF-INSTRUCTION-LENGTH", variable: }, size: :succ.to_proc),
     *tests.map { set("isa_when_bits", _1, size: :succ.to_proc) }]
  end

  # A new fact of relation with every column given.
  def add(relation, **values)
    columns = LM::Isa::SCHEMA.fetch(relation).keys
    assert_equal columns, values.keys, "#{relation} takes #{columns}"
    ->(lines) { [*lines, Fact.new(relation:, values:)] }
  end
end
