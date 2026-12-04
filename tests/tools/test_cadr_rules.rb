# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/cadr"
require_relative "fact_text"

# The checks Datalog makes of the processor table: each constraint of
# rules/cadr.dl, each shared rule of rules/metadata.dl that holds for a
# hand-maintained table, and each declaration that stands for a check, has
# a hand-broken copy of cadr.dl that draws it (docs/profile-datalog.md
# section 7).
class TestCadrRules < Minitest::Test
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TEXT = FactText.flatten(File.read(File.join(PROFILE, "cadr.dl")), columns: FactText.profile_columns(PROFILE)).freeze

  # cadr.dl's text with each [from, to] edit made: a String once, a Regexp
  # everywhere it matches; every from must occur.
  def edited(edits) =
    edits.reduce(TEXT) do |text, (from, to)|
      if from.is_a?(Regexp)
        assert_match(from, text)
        text.gsub(from, to)
      else
        assert_includes(text, from)
        text.sub(from, to)
      end
    end

  # The error loading the edited facts raises.
  def rejection(*edits)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "cadr.dl")
      File.write(path, edited(edits))
      assert_raises(LM::Datalog::Error) { LM::Cadr.load(PROFILE, cadr: path) }.message
    end
  end

  def assert_violates(*labels, edits)
    message = rejection(*edits)
    labels.each { assert_match(/constraint #{_1} violated/, message) }
  end

  def assert_rejected(pattern, edits) = assert_match(pattern, rejection(*edits))

  # An edit that removes the line starting with head.
  def without(head) = [/^#{Regexp.escape(head)}.*\n/, ""]

  # An edit that adds line at the end.
  def adding(line) = [/\z/, "#{line}\n"]

  def test_every_constraint_of_the_table_has_a_case_here
    labels = File.read(File.join(PROFILE, "rules/cadr.dl")).scan(/^(\w+) ::/).flatten
    cases = File.read(__FILE__)
    assert_empty labels.reject { cases.include?(%("#{_1}")) }
  end

  def test_the_table_loads_and_names_every_cited_entry
    model = LM::Cadr.load(PROFILE)
    assert_equal 297, model.entries.size
    assert_equal 42, model.fields.size
  end

  # ---- The lists ----

  def test_a_list_with_a_missing_position_is_rejected =
    assert_violates("entry_dense", [['cadr_entry(cadr_sizes_prom, sizes, 8,', 'cadr_entry(cadr_sizes_prom, sizes, 20,']])

  def test_bit_fields_with_a_missing_position_are_rejected =
    assert_violates("bit_field_dense", [['cadr_bit_field(cadr_spy_registers_opc_control, 3,',
                                         'cadr_bit_field(cadr_spy_registers_opc_control, 5,']])

  def test_two_entries_of_one_name_in_a_section_are_rejected =
    assert_rejected(/cadr_entry: 2 rows for section=alu_functions, name="SETZ" \(lone per \(section, name\)\)/, [['alu_functions, 1, "AND"', 'alu_functions, 1, "SETZ"']])

  # ---- Each kind of row on its section's entries ----

  def test_a_field_row_of_another_section_is_rejected =
    assert_violates("field_section", [adding('cadr_field(cadr_classes_alu, 0, 0, 0, "x").')])

  def test_a_field_without_its_bits_is_rejected = assert_violates("field_geometry", [without("cadr_field(cadr_fields_popj,")])

  def test_a_field_of_no_class_is_rejected = assert_violates("field_classes", [without("cadr_in_class(cadr_fields_popj,")])

  def test_an_alu_formula_of_another_section_is_rejected =
    assert_violates("alu_section", [adding('cadr_alu_function(cadr_classes_alu, logical, "M").')])

  def test_an_alu_function_without_its_formula_is_rejected =
    assert_violates("alu_formula", [without("cadr_alu_function(cadr_alu_functions_setz,")])

  def test_byte_mode_bits_of_another_section_are_rejected =
    assert_violates("byte_mode_section", [adding("cadr_byte_mode_bits(cadr_classes_alu, 0, 0).")])

  def test_transfer_bits_of_another_section_are_rejected =
    assert_violates("transfer_section", [adding("cadr_transfer_bits(cadr_classes_alu, 0, 0).")])

  def test_a_class_of_an_entry_that_takes_none_is_rejected =
    assert_violates("class_section", [adding("cadr_in_class(cadr_alu_functions_setz, cadr_classes_alu).")])

  def test_a_memory_without_its_words_is_rejected =
    assert_violates("memory_section", [without("cadr_memory_words(cadr_sizes_m_memory,")])

  def test_a_spy_register_without_its_access_is_rejected =
    assert_violates("spy_access", [without("cadr_spy_access(cadr_spy_registers_opc,")])

  def test_an_access_of_another_section_is_rejected =
    assert_violates("spy_section", [adding("cadr_spy_access(cadr_classes_alu, read).")])

  def test_a_spy_register_without_its_address_is_rejected =
    assert_violates("spy_address", [without("cadr_register_address(cadr_spy_registers_pc,")])

  def test_a_bus_interface_register_without_its_address_is_rejected =
    assert_violates("bus_interface_address", [without("cadr_register_address(cadr_bus_interface_registers_error_status,")])

  def test_address_space_entries_without_a_range_are_rejected
    assert_violates("bus_space_ranges", [without("cadr_address_range(cadr_bus_address_space_unibus,")])
    assert_violates("xbus_ranges", [without("cadr_address_range(cadr_xbus_io_devices_tv_memory,")])
    assert_violates("unibus_ranges", [without("cadr_address_range(cadr_unibus_addresses_iob,")])
  end

  # ---- Instruction fields ----

  def test_a_field_written_low_high_is_rejected =
    assert_violates("cadr_field_order", [["cadr_field(cadr_fields_opcode, 44, 43,", "cadr_field(cadr_fields_opcode, 43, 44,"]])

  def test_a_field_outside_the_word_is_rejected =
    assert_violates("cadr_field_in_word", [["cadr_word(cadr_word, 48,", "cadr_word(cadr_word, 40,"]])

  def test_a_field_wider_than_16_bits_is_rejected =
    assert_violates("field_width", [["cadr_field(cadr_fields_unused_47, 47, 47,", "cadr_field(cadr_fields_unused_47, 47, 30,"]])

  def test_an_out_of_word_bit_is_rejected =
    assert_rejected(/cadr_field\(cadr_fields_unused_47, 48, 47, .*: 48 is outside 0\.\.47/,
                    [["cadr_field(cadr_fields_unused_47, 47, 47,", "cadr_field(cadr_fields_unused_47, 48, 47,"]])

  def test_fields_that_overlap_without_sharing_are_rejected =
    assert_violates("unshared_overlap", [without("cadr_field_shares(cadr_fields_m_source, cadr_fields_m_address)")])

  def test_a_share_named_on_one_side_is_rejected =
    assert_violates("shares_both_ways", [adding("cadr_field_shares(cadr_fields_opcode, cadr_fields_ilong).")])

  def test_a_share_of_an_unknown_field_is_rejected =
    assert_rejected(/cadr_fields_dest_unused_25 is not a value of cadr_field \(column other\)/, [["cadr_field_shares(cadr_fields_destination, cadr_fields_dest_unused_24)",
                                           "cadr_field_shares(cadr_fields_destination, cadr_fields_dest_unused_25)"]])

  def test_a_class_of_an_unknown_name_is_rejected =
    assert_rejected(/cadr_classes_alux is not a value of cadr_class \(column class\)/, [["cadr_in_class(cadr_fields_popj, cadr_classes_alu)",
                                       "cadr_in_class(cadr_fields_popj, cadr_classes_alux)"]])

  def test_a_default_that_does_not_fit_its_field_is_rejected =
    assert_violates("default_fits", [["cadr_field(cadr_fields_opcode, 44, 43, 0,", "cadr_field(cadr_fields_opcode, 44, 43, 4,"]])

  def test_a_class_default_for_a_class_the_field_is_not_in_is_rejected =
    assert_violates("class_default_class",
                    [adding("cadr_field_class_default(cadr_fields_dest_unused_24, cadr_classes_jump, 0).")])

  def test_overlapping_fields_that_disagree_on_their_defaults_are_rejected =
    assert_violates("defaults_agree", [["cadr_field(cadr_fields_byte_mr, 13, 13, 0,", "cadr_field(cadr_fields_byte_mr, 13, 13, 1,"]])

  # ---- Code tables ----

  def test_a_field_coded_by_a_table_without_codes_is_rejected =
    assert_violates("field_codes_table", [adding("cadr_field_codes(cadr_fields_ilong, byte_mask).")])

  def test_a_code_table_whose_codes_do_not_fit_the_field_is_rejected =
    assert_violates("code_fits_field", [["cadr_field_codes(cadr_fields_opcode, classes)", "cadr_field_codes(cadr_fields_opcode, m_sources)"]])

  def test_a_selector_of_a_table_the_field_is_not_coded_by_is_rejected =
    assert_violates("selector_link", [adding("cadr_field_codes_when(cadr_fields_opcode, m_sources, cadr_fields_ilong, 0).")])

  def test_a_selector_missing_from_a_class_of_the_field_is_rejected =
    assert_violates("selector_classes", [["m_sources, cadr_fields_m_functional, 1)", "m_sources, cadr_fields_dest_unused_24, 1)"]])

  def test_a_selector_value_that_does_not_fit_the_selector_is_rejected =
    assert_violates("selector_value_fits", [["m_sources, cadr_fields_m_functional, 1)", "m_sources, cadr_fields_m_functional, 2)"]])

  def test_a_code_given_twice_in_one_class_is_rejected =
    assert_violates("code_once", [["cadr_code(cadr_transfer_types_call, 1).", "cadr_code(cadr_transfer_types_call, 0)."]])

  def test_code_names_that_are_not_symbols_are_rejected
    assert_violates("code_name_start", [['alu_functions, 0, "SETZ"', 'alu_functions, 0, "1SETZ"']])
    assert_violates("code_name_byte", [['alu_functions, 0, "SETZ"', 'alu_functions, 0, "SE.TZ"']])
    assert_violates("code_name_length", [['alu_functions, 0, "SETZ"', %(alu_functions, 0, "#{'S' * 65}")]])
  end

  def test_a_class_without_a_code_is_rejected =
    assert_violates("class_coded", "class_codes", [without("cadr_code(cadr_classes_byte,")])

  def test_a_class_code_outside_two_bits_is_rejected =
    assert_violates("class_code_range", "class_codes", [["cadr_code(cadr_classes_byte, 3)", "cadr_code(cadr_classes_byte, 7)"]])

  def test_an_alu_code_left_out_is_rejected =
    assert_violates("alu_codes", [["cadr_code(cadr_alu_functions_and, 1)", "cadr_code(cadr_alu_functions_and, 0)"]])

  def test_alu_functions_out_of_code_order_are_rejected =
    assert_violates("alu_order", [['alu_functions, 0, "SETZ"', 'alu_functions, 1, "SETZ"'],
                                  ['alu_functions, 1, "AND"', 'alu_functions, 0, "AND"']])

  def test_an_alu_function_without_a_code_is_rejected =
    assert_violates("alu_coded", [without("cadr_code(cadr_alu_functions_and,")])

  def test_a_byte_mode_or_transfer_type_without_its_bits_is_rejected
    assert_violates("byte_mode_bits", [without("cadr_byte_mode_bits(cadr_byte_modes_ldb,")])
    assert_violates("transfer_bits", [without("cadr_transfer_bits(cadr_transfer_types_call,")])
  end

  def test_an_alu_kind_outside_the_vocabulary_is_rejected =
    assert_rejected(/bitwise is not a value of cadr_alu_kind \(column kind\)/, [["cadr_alu_function(cadr_alu_functions_setz, logical,",
                                           "cadr_alu_function(cadr_alu_functions_setz, bitwise,"]])

  def test_a_byte_mode_code_that_is_not_its_bits_is_rejected
    assert_violates("byte_mode_code", [["cadr_byte_mode_bits(cadr_byte_modes_ldb, 0, 1)", "cadr_byte_mode_bits(cadr_byte_modes_ldb, 1, 0)"]])
    assert_violates("byte_mode_coded", [without("cadr_code(cadr_byte_modes_ldb,")])
  end

  def test_a_transfer_code_that_is_not_its_bits_is_rejected
    assert_violates("transfer_code", [["cadr_transfer_bits(cadr_transfer_types_call, 0, 1)", "cadr_transfer_bits(cadr_transfer_types_call, 1, 1)"]])
    assert_violates("transfer_coded", [without("cadr_code(cadr_transfer_types_call,")])
  end

  # ---- Memories ----

  def test_an_unknown_memory_in_place_of_a_known_one_is_rejected =
    assert_violates("memory_known", "memory_sized", [['sizes, 3, "m_memory"', 'sizes, 3, "q_memory"']])

  def test_a_memory_of_other_than_a_power_of_two_words_is_rejected =
    assert_violates("memory_power", [["cadr_memory_words(cadr_sizes_m_memory, 32,", "cadr_memory_words(cadr_sizes_m_memory, 33,"]])

  def test_a_control_store_of_another_word_or_size_is_rejected
    assert_violates("control_store_word", [["cadr_memory_words(cadr_sizes_control_store, 16384, 48)", "cadr_memory_words(cadr_sizes_control_store, 16384, 40)"]])
    assert_violates("control_store_words", [["cadr_memory_words(cadr_sizes_control_store, 16384, 48)", "cadr_memory_words(cadr_sizes_control_store, 8192, 48)"]])
  end

  def test_a_dispatch_memory_of_other_than_its_entries_is_rejected =
    assert_violates("dispatch_memory_entries", [["cadr_dispatch_memory(cadr_dispatch_memory, 2048)", "cadr_dispatch_memory(cadr_dispatch_memory, 1024)"]])

  def test_a_prom_geometry_missing_is_rejected
    assert_violates("prom_geometry_words", [without("cadr_memory_words(cadr_reset_and_boot_prom_geometry,")])
    assert_violates("prom_geometry", [['reset_and_boot, 8, "prom_geometry"', 'reset_and_boot, 8, "prom_shape"']])
  end

  def test_a_prom_size_that_is_not_its_geometry_is_rejected
    assert_violates("prom_words", [["cadr_memory_words(cadr_sizes_prom, 512, 48)", "cadr_memory_words(cadr_sizes_prom, 1024, 48)"]])
    assert_violates("prom_word_bits", [["cadr_memory_words(cadr_sizes_prom, 512, 48)", "cadr_memory_words(cadr_sizes_prom, 512, 40)"]])
  end

  # ---- Bit fields ----

  # A bit field of the OPC control register as cadr.dl states it.
  def opc(position:, name:, high:, low:) =
    %[cadr_bit_field(cadr_spy_registers_opc_control, #{position}, "#{name}", #{high}, #{low})]

  OPC_CONTROL = "cadr_bit_field(cadr_spy_registers_opc_control,"

  def test_a_bit_field_written_low_high_is_rejected =
    assert_violates("bit_field_order", [[opc(position: 0, name: "unused", high: 15, low: 3), opc(position: 0, name: "unused", high: 3, low: 15)]])

  def test_overlapping_bit_fields_are_rejected =
    assert_violates("bit_field_overlap", [[opc(position: 1, name: "OPCINH", high: 2, low: 2), opc(position: 1, name: "OPCINH", high: 3, low: 2)]])

  def test_bit_fields_of_an_entry_without_a_width_are_rejected =
    assert_violates("bit_field_width", [adding('cadr_bit_field(cadr_classes_alu, 0, "x", 0, 0).')])

  def test_bit_fields_that_do_not_tile_the_width_are_rejected
    assert_violates("bit_field_start", [without(%(#{OPC_CONTROL} 3, "LPC.HOLD"))])
    assert_violates("bit_field_gap", [without(%(#{OPC_CONTROL} 2, "OPCCLK"))])
    assert_violates("bit_field_fills", [[opc(position: 0, name: "unused", high: 15, low: 3), opc(position: 0, name: "unused", high: 14, low: 3)]])
  end

  def test_a_bit_field_beyond_31_is_rejected =
    assert_rejected(/: 32 is outside 0\.\.31/, [[opc(position: 0, name: "unused", high: 15, low: 3), opc(position: 0, name: "unused", high: 32, low: 3)]])

  def test_a_meaning_of_no_bit_field_is_rejected =
    assert_violates("bit_field_meaning", [adding('cadr_bit_field_meaning(cadr_spy_registers_opc_control, "nothing", "x").')])

  def test_a_dispatch_parity_that_is_not_its_field_is_rejected
    parity = "cadr_dispatch_parity(cadr_dispatch_memory_parity, 17, 16, 0, odd)"
    assert_violates("parity_field", [[parity, "cadr_dispatch_parity(cadr_dispatch_memory_parity, 16, 15, 0, odd)"]])
    assert_violates("parity_covers_below", [[parity, "cadr_dispatch_parity(cadr_dispatch_memory_parity, 17, 15, 0, odd)"]])
    assert_violates("parity_covers_from_zero", [[parity, "cadr_dispatch_parity(cadr_dispatch_memory_parity, 17, 16, 1, odd)"]])
    assert_rejected(/even is not a value of cadr_parity_sense \(column sense\)/, [[parity, "cadr_dispatch_parity(cadr_dispatch_memory_parity, 17, 16, 0, even)"]])
  end

  # ---- Addresses ----

  def test_a_range_that_ends_before_it_starts_is_rejected =
    assert_violates("address_order", [["0o764000, 0o764176", "0o764176, 0o764000"]])

  def test_a_bus_address_space_that_does_not_tile_22_bits_is_rejected
    assert_violates("bus_space_start", [["(cadr_bus_address_space_xbus_memory, 0o0,", "(cadr_bus_address_space_xbus_memory, 0o1,"]])
    assert_violates("bus_space_gap", [["(cadr_bus_address_space_xbus_memory_top, 0o16774000,", "(cadr_bus_address_space_xbus_memory_top, 0o16774001,"]])
    assert_violates("bus_space_fills", [["0o17400000, 0o17777777", "0o17400000, 0o17777776"]])
  end

  def test_a_bus_address_space_listed_out_of_address_order_is_rejected =
    assert_violates("bus_space_order", [["(cadr_bus_address_space_xbus_memory, bus_address_space, 0,",
                                         "(cadr_bus_address_space_xbus_memory, bus_address_space, 1,"],
                                        ["(cadr_bus_address_space_xbus_memory_top, bus_address_space, 1,",
                                         "(cadr_bus_address_space_xbus_memory_top, bus_address_space, 0,"]])

  def test_overlapping_ranges_of_a_section_are_rejected =
    assert_violates("range_overlap", [["0o764000, 0o764176", "0o766000, 0o766010"]])

  def test_an_xbus_device_outside_the_xbus_io_window_is_rejected
    assert_violates("xbus_window_first", [["(cadr_xbus_io_devices_tv_memory, 0o17000000,", "(cadr_xbus_io_devices_tv_memory, 0o16777777,"]])
    assert_violates("xbus_window_last", [["(cadr_xbus_io_devices_disk_controller, 0o17377774, 0o17377777)", "(cadr_xbus_io_devices_disk_controller, 0o17377774, 0o17400000)"]])
    assert_violates("xbus_window", [['bus_address_space, 2, "xbus_io"', 'bus_address_space, 2, "xbus_in_out"']])
  end

  def test_a_unibus_address_beyond_18_bits_is_rejected =
    assert_violates("unibus_space", [["0o772520, 0o772532", "0o772520, 0o1000000"]])

  def test_two_spy_registers_of_one_address_and_access_are_rejected =
    assert_violates("spy_once", [["cadr_spy_access(cadr_spy_registers_opc_control, write)", "cadr_spy_access(cadr_spy_registers_opc_control, read)"]])

  def test_a_spy_register_outside_the_diagnostic_interface_is_rejected
    assert_violates("spy_below", [["(cadr_spy_registers_ir_15_0, 0o766000)", "(cadr_spy_registers_ir_15_0, 0o765776)"]])
    assert_violates("spy_above", [["(cadr_spy_registers_st_31_16, 0o766036)", "(cadr_spy_registers_st_31_16, 0o766040)"]])
    assert_violates("diagnostic_interface", [['unibus_addresses, 2, "diagnostic_interface"', 'unibus_addresses, 2, "diagnostics"']])
  end

  def test_a_spy_access_outside_the_vocabulary_is_rejected =
    assert_rejected(/peek is not a value of cadr_access \(column access\)/, [["cadr_spy_access(cadr_spy_registers_opc, read)", "cadr_spy_access(cadr_spy_registers_opc, peek)"]])

  def test_two_bus_interface_registers_of_one_address_are_rejected =
    assert_violates("bus_interface_once", [["(cadr_bus_interface_registers_error_status, 0o766044)", "(cadr_bus_interface_registers_error_status, 0o766040)"]])

  def test_a_bus_interface_register_outside_the_bus_interface_is_rejected
    status = "(cadr_bus_interface_registers_interrupt_status, 0o766040)"
    assert_violates("bus_interface_below", [[status, "(cadr_bus_interface_registers_interrupt_status, 0o766036)"]])
    assert_violates("bus_interface_above", [[status, "(cadr_bus_interface_registers_interrupt_status, 0o766140)"]])
    assert_violates("bus_interface", [['unibus_addresses, 3, "bus_interface"', 'unibus_addresses, 3, "bus_adaptor"']])
  end

  def test_a_register_at_an_odd_address_is_rejected =
    assert_violates("register_even", [["(cadr_bus_interface_registers_interrupt_status, 0o766040)", "(cadr_bus_interface_registers_interrupt_status, 0o766041)"]])

  # ---- The shared rules on cadr's facts ----

  def test_an_uncited_entry_is_rejected = assert_violates("cited", [[/^cite_\w+\(cadr_sizes_m_memory,.*\n/, ""]])

  def test_a_derived_entry_is_rejected =
    assert_violates("no_derived", [["status(cadr_conditional_alu_carry, oracle_only)", "status(cadr_conditional_alu_carry, derived)"]])

  def test_an_unproven_entry_without_a_default_is_rejected =
    assert_violates("default_needed", [without("default(cadr_fields_dest_unused_24,")])

  def test_a_settled_entry_that_names_an_experiment_is_rejected =
    assert_violates("settled_confirm", [adding('confirm(cadr_sizes_m_memory, "x").')])

  def test_a_discrepancy_on_an_entry_that_is_not_unverified_is_rejected =
    assert_violates("disputed", [["status(cadr_fields_dest_unused_24, unverified)", "status(cadr_fields_dest_unused_24, oracle_only)"]])

  def test_a_status_or_basis_outside_the_vocabulary_is_rejected
    assert_rejected(/oracle is not a value of status_kind \(column status\)/, [["status(cadr_conditional_alu_carry, oracle_only)", "status(cadr_conditional_alu_carry, oracle)"]])
    assert_rejected(/nobody is not a value of basis \(column basis\)/, [["default_basis(cadr_fields_dest_unused_24, unused)", "default_basis(cadr_fields_dest_unused_24, nobody)"]])
  end

  def test_a_blank_default_note_is_rejected =
    assert_violates("blank_end", [[/^(cadr_default_note\(cadr_fields_ilong, ".*)"\)\./, '\1 ").']])
end
