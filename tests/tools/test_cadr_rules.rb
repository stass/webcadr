# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/cadr"
require_relative "strata_findings"

# The checks Strata makes of the processor table: each constraint of
# strata/rules/cadr.dl, each shared rule of strata/rules/metadata.dl that
# holds for a hand-maintained table, and each declaration that stands for
# a check, has an edit of the checked table that draws it
# (docs/profile-datalog.md section 7). An edit is made in memory to the
# one database the facts files give, and the test names the complete list
# of findings the edited database has, so an edit that also breaks
# something else fails.
class TestCadrRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Cadr.program(PROFILE)
  TABLE = LM::Cadr.database(PROFILE, program: PROGRAM)
  RULES = File.read(File.join(PROFILE, "strata", "rules", "cadr.dl")).freeze
  OPC_CONTROL = :cadr_spy_registers_opc_control
  UNUSED = :cadr_fields_dest_unused_24

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_and_names_every_cited_entry
    model = LM::Cadr.load(PROFILE, database: TABLE)
    assert_equal 297, model.entries.size
    assert_equal 42, model.fields.size
  end

  # ---- The lists ----

  def test_a_list_with_a_missing_position_is_rejected = assert_finds [:entry_dense], changed(entry(:cadr_sizes_physical_memory), position: 20)

  def test_bit_fields_with_a_missing_position_are_rejected =
    assert_finds [:bit_field_dense], changed(opc(3), position: 5)

  def test_two_entries_of_one_name_in_a_section_are_rejected =
    assert_finds [[:duplicate, :cadr_entry, { section: :alu_functions, name: "SETZ" }]], changed(entry_at(:alu_functions, 1), name: "SETZ")

  # ---- Each kind of row on its section's entries ----

  def test_a_field_row_of_another_section_is_rejected =
    assert_finds [:field_section],
                 TABLE.with(fresh(:cadr_field, entry: :cadr_classes_alu, high: 0, low: 0, default_value: 0, meaning: "x"))

  def test_a_field_without_its_bits_is_rejected = assert_finds [:field_geometry], without(:cadr_field, entry: :cadr_fields_popj)

  def test_a_field_of_no_class_is_rejected = assert_finds [:field_classes], TABLE.without(*TABLE.rows(:cadr_in_class, entry: :cadr_fields_popj))

  def test_an_alu_formula_of_another_section_is_rejected =
    assert_finds [:alu_section], TABLE.with(fresh(:cadr_alu_function, entry: :cadr_classes_alu, kind: :logical, result: "M"))

  def test_an_alu_function_without_its_formula_is_rejected =
    assert_finds [:alu_formula], without(:cadr_alu_function, entry: :cadr_alu_functions_setz)

  def test_byte_mode_bits_of_another_section_are_rejected =
    assert_finds [:byte_mode_section], TABLE.with(fresh(:cadr_byte_mode_bits, entry: :cadr_classes_alu, mr: 0, sr: 0))

  def test_transfer_bits_of_another_section_are_rejected =
    assert_finds [:transfer_section], TABLE.with(fresh(:cadr_transfer_bits, entry: :cadr_classes_alu, r: 0, p: 0))

  def test_a_class_of_an_entry_that_takes_none_is_rejected =
    assert_finds [:class_section],
                 TABLE.with(fresh(:cadr_in_class, entry: :cadr_alu_functions_setz, instruction_class: :cadr_classes_alu))

  def test_a_memory_without_its_words_is_rejected =
    assert_finds %i[memory_section memory_sized], without(:cadr_memory_words, entry: :cadr_sizes_m_memory)

  def test_a_spy_register_without_its_access_is_rejected =
    assert_finds [:spy_access], without(:cadr_spy_access, entry: :cadr_spy_registers_opc)

  def test_an_access_of_another_section_is_rejected =
    assert_finds [:spy_section], TABLE.with(fresh(:cadr_spy_access, entry: :cadr_classes_alu, access: :read))

  def test_a_spy_register_without_its_address_is_rejected =
    assert_finds [:spy_address], without(:cadr_register_address, entry: :cadr_spy_registers_pc)

  def test_a_bus_interface_register_without_its_address_is_rejected =
    assert_finds [:bus_interface_address], without(:cadr_register_address, entry: :cadr_bus_interface_registers_error_status)

  # The Unibus is the last range of the space, so the space has a gap and
  # ends short.
  def test_a_bus_address_space_entry_without_a_range_is_rejected =
    assert_finds %i[bus_space_ranges bus_space_gap bus_space_fills], without(:cadr_address_range, entry: :cadr_bus_address_space_unibus)

  def test_an_xbus_device_without_a_range_is_rejected =
    assert_finds [:xbus_ranges], without(:cadr_address_range, entry: :cadr_xbus_io_devices_tv_memory)

  def test_a_unibus_address_entry_without_a_range_is_rejected =
    assert_finds [:unibus_ranges], without(:cadr_address_range, entry: :cadr_unibus_addresses_iob)

  # ---- Instruction fields ----

  def test_a_field_written_low_high_is_rejected = assert_finds [:cadr_field_order], changed(field(:opcode), high: 43, low: 44)

  # The control store's words shrink with the word, which control_store_word
  # requires.
  def test_a_field_outside_the_word_is_rejected =
    assert_finds [:cadr_field_in_word],
                 edited([TABLE.fetch(:cadr_word), { width: 47 }], [words(:cadr_sizes_control_store), { word_bits: 47 }])

  # A 64-bit word would make include/lm/cadr.h's word mask shift by 64.
  def test_a_word_wider_than_53_bits_is_rejected =
    assert_finds [[:misfit, :cadr_word, :width]],
                 edited([TABLE.fetch(:cadr_word), { width: 64 }], [words(:cadr_sizes_control_store), { word_bits: 64 }])

  # Bits 47 to 30 overlap other fields in all four classes: each overlap is
  # unshared, and four of them disagree on the defaults there.
  def test_a_field_wider_than_16_bits_is_rejected =
    assert_finds [:field_width, *[:unshared_overlap] * 18, *[:defaults_agree] * 4], changed(field(:unused_47), low: 30)

  def test_an_out_of_word_bit_is_rejected = assert_finds [[:misfit, :cadr_field, :high]], changed(field(:unused_47), high: 48)

  def test_fields_that_overlap_without_sharing_are_rejected =
    assert_finds %i[unshared_overlap unshared_overlap],
                 TABLE.without(stated(:cadr_field_shares, field: :cadr_fields_m_source, other: :cadr_fields_m_address),
                               stated(:cadr_field_shares, field: :cadr_fields_m_address, other: :cadr_fields_m_source))

  def test_a_share_named_on_one_side_is_rejected =
    assert_finds [:shares_both_ways],
                 TABLE.with(fresh(:cadr_field_shares, field: :cadr_fields_opcode, other: :cadr_fields_ilong))

  def test_a_share_of_an_unknown_field_is_rejected =
    assert_finds [[:dangling, :cadr_field_shares, :other]],
                 changed(TABLE.fetch(:cadr_field_shares, field: :cadr_fields_destination, other: UNUSED),
                         other: :cadr_fields_dest_unused_25)

  def test_a_class_of_an_unknown_name_is_rejected =
    assert_finds [[:dangling, :cadr_in_class, :instruction_class]],
                 changed(TABLE.fetch(:cadr_in_class, entry: :cadr_fields_popj, instruction_class: :cadr_classes_alu),
                         instruction_class: :cadr_classes_alux)

  def test_a_default_that_does_not_fit_its_field_is_rejected =
    assert_finds [:default_fits], changed(field(:opcode), default_value: 4)

  def test_a_class_default_for_a_class_the_field_is_not_in_is_rejected =
    assert_finds [:class_default_class],
                 TABLE.with(fresh(:cadr_field_class_default, field: UNUSED, instruction_class: :cadr_classes_jump, value: 0))

  def test_overlapping_fields_that_disagree_on_their_defaults_are_rejected =
    assert_finds %i[defaults_agree defaults_agree], changed(field(:byte_mr), default_value: 1)

  # ---- Code tables ----

  def test_a_field_coded_by_a_table_without_codes_is_rejected =
    assert_finds [:field_codes_table], TABLE.with(fresh(:cadr_field_codes, field: :cadr_fields_ilong, table: :byte_mask))

  # One finding for each of the 13 M-source codes from 4 up.
  def test_a_code_table_whose_codes_do_not_fit_the_field_is_rejected =
    assert_finds [:code_fits_field] * 13,
                 changed(TABLE.fetch(:cadr_field_codes, field: :cadr_fields_opcode, table: :classes), table: :m_sources)

  def test_a_selector_of_a_table_the_field_is_not_coded_by_is_rejected =
    assert_finds [:selector_link],
                 TABLE.with(fresh(:cadr_field_codes_when, field: :cadr_fields_opcode, table: :m_sources,
                                                          selector: :cadr_fields_ilong, value: 0))

  def test_a_selector_missing_from_a_class_of_the_field_is_rejected =
    assert_finds %i[selector_classes selector_classes], changed(functional_selector, selector: UNUSED)

  def test_a_selector_value_that_does_not_fit_the_selector_is_rejected =
    assert_finds [:selector_value_fits], changed(functional_selector, value: 2)

  # CALL takes the code and the bits of BRANCH; neither is limited to a
  # class, so the two clash in each of the four classes, once each way.
  def test_a_code_given_twice_in_one_class_is_rejected =
    assert_finds [:code_once] * 8, edited([code(:cadr_transfer_types_call), { code: 0 }],
                                          [stated(:cadr_transfer_bits, entry: :cadr_transfer_types_call), { r: 0, p: 0 }])

  def test_a_code_name_starting_with_a_digit_is_rejected =
    assert_finds [:code_name_start], changed(entry_at(:alu_functions, 0), name: "1SETZ")

  def test_a_code_name_with_a_dot_is_rejected =
    assert_finds [:code_name_byte], changed(entry_at(:alu_functions, 0), name: "SE.TZ")

  def test_a_code_name_longer_than_64_bytes_is_rejected =
    assert_finds [:code_name_length], changed(entry_at(:alu_functions, 0), name: "S" * 65)

  def test_a_class_without_a_code_is_rejected =
    assert_finds %i[class_coded class_codes], without(:cadr_code, entry: :cadr_classes_byte)

  def test_a_class_code_outside_two_bits_is_rejected =
    assert_finds %i[code_fits_field class_codes class_code_range], changed(code(:cadr_classes_byte), code: 7)

  def test_alu_functions_out_of_code_order_are_rejected =
    assert_finds %i[alu_order alu_order], edited([entry_at(:alu_functions, 0), { position: 1 }], [entry_at(:alu_functions, 1), { position: 0 }])

  def test_an_alu_code_left_out_is_rejected =
    assert_finds [:alu_codes], TABLE.without(*entry_rows(:cadr_alu_functions_m_plus_m))

  def test_an_alu_function_without_a_code_is_rejected =
    assert_finds %i[alu_codes alu_coded], without(:cadr_code, entry: :cadr_alu_functions_and)

  def test_a_byte_mode_without_its_bits_is_rejected =
    assert_finds [:byte_mode_bits], without(:cadr_byte_mode_bits, entry: :cadr_byte_modes_ldb)

  def test_a_transfer_type_without_its_bits_is_rejected =
    assert_finds [:transfer_bits], without(:cadr_transfer_bits, entry: :cadr_transfer_types_call)

  def test_an_alu_kind_outside_the_vocabulary_is_rejected =
    assert_finds [[:dangling, :cadr_alu_function, :kind]],
                 changed(TABLE.fetch(:cadr_alu_function, entry: :cadr_alu_functions_setz), kind: :bitwise)

  def test_a_byte_mode_code_that_is_not_its_bits_is_rejected =
    assert_finds [:byte_mode_code], changed(TABLE.fetch(:cadr_byte_mode_bits, entry: :cadr_byte_modes_ldb), mr: 1, sr: 0)

  def test_a_byte_mode_without_a_code_is_rejected =
    assert_finds [:byte_mode_coded], without(:cadr_code, entry: :cadr_byte_modes_ldb)

  def test_a_transfer_code_that_is_not_its_bits_is_rejected =
    assert_finds [:transfer_code], changed(TABLE.fetch(:cadr_transfer_bits, entry: :cadr_transfer_types_call), r: 1, p: 1)

  def test_a_transfer_type_without_a_code_is_rejected =
    assert_finds [:transfer_coded], without(:cadr_code, entry: :cadr_transfer_types_call)

  # ---- Memories ----

  def test_an_unknown_memory_in_place_of_a_known_one_is_rejected =
    assert_finds %i[memory_known memory_sized], changed(entry_at(:sizes, 3), name: "q_memory")

  def test_a_memory_of_other_than_a_power_of_two_words_is_rejected =
    assert_finds [:memory_power], changed(words(:cadr_sizes_m_memory), words: 33)

  def test_a_control_store_of_another_word_is_rejected =
    assert_finds [:control_store_word], changed(words(:cadr_sizes_control_store), word_bits: 40)

  def test_a_control_store_of_another_size_is_rejected =
    assert_finds [:control_store_words], changed(words(:cadr_sizes_control_store), words: 8192)

  def test_a_dispatch_memory_of_other_than_its_entries_is_rejected =
    assert_finds [:dispatch_memory_entries], changed(TABLE.fetch(:cadr_dispatch_memory), entries: 1024)

  def test_a_prom_geometry_without_its_words_is_rejected =
    assert_finds [:prom_geometry_words], without(:cadr_memory_words, entry: :cadr_reset_and_boot_prom_geometry)

  def test_a_missing_prom_geometry_is_rejected =
    assert_finds [:prom_geometry], changed(entry_at(:reset_and_boot, 8), name: "prom_shape")

  def test_a_prom_size_that_is_not_its_geometry_is_rejected =
    assert_finds [:prom_words], changed(words(:cadr_sizes_prom), words: 1024)

  def test_a_prom_word_that_is_not_its_geometry_is_rejected =
    assert_finds [:prom_word_bits], changed(words(:cadr_sizes_prom), word_bits: 40)

  # ---- Bit fields ----

  # The field then ends at bit 4, where none starts, and OPCINH ends at 3,
  # where none starts any more; the layout ends at 4.
  def test_a_bit_field_written_low_high_is_rejected =
    assert_finds %i[bit_field_order bit_field_gap bit_field_gap bit_field_fills], changed(opc(0), high: 3, low: 15)

  def test_overlapping_bit_fields_are_rejected = assert_finds %i[bit_field_overlap bit_field_gap], changed(opc(1), high: 3)

  def test_bit_fields_of_an_entry_without_a_width_are_rejected =
    assert_finds [:bit_field_width],
                 TABLE.with(fresh(:cadr_bit_field, owner: :cadr_classes_alu, position: 0, name: "x", high: 0, low: 0))

  def test_bit_fields_that_do_not_start_at_bit_0_are_rejected =
    assert_finds [:bit_field_start], TABLE.without(opc(3), meaning("LPC.HOLD"))

  def test_bit_fields_with_a_gap_are_rejected =
    assert_finds [:bit_field_gap], edited([opc(3), { position: 2 }], database: TABLE.without(opc(2), meaning("OPCCLK")))

  # Past the width: a layout that ends short also has a gap where it ends.
  def test_bit_fields_that_do_not_fill_the_width_are_rejected = assert_finds [:bit_field_fills], changed(opc(0), high: 16)

  def test_a_bit_field_beyond_31_is_rejected = assert_finds [[:misfit, :cadr_bit_field, :high]], changed(opc(0), high: 32)

  def test_a_meaning_of_no_bit_field_is_rejected =
    assert_finds [:bit_field_meaning],
                 TABLE.with(fresh(:cadr_bit_field_meaning, owner: OPC_CONTROL, name: "nothing", meaning: "x"))

  def test_a_dispatch_parity_that_is_not_its_field_is_rejected =
    assert_finds [:parity_field], changed(parity, bit: 16, covers_high: 15)

  def test_a_dispatch_parity_over_other_than_the_bits_below_is_rejected =
    assert_finds [:parity_covers_below], changed(parity, covers_high: 15)

  def test_a_dispatch_parity_not_from_bit_0_is_rejected = assert_finds [:parity_covers_from_zero], changed(parity, covers_low: 1)

  def test_a_parity_sense_outside_the_vocabulary_is_rejected =
    assert_finds [[:dangling, :cadr_dispatch_parity, :sense]], changed(parity, sense: :even)

  # ---- Addresses ----

  def test_a_range_that_ends_before_it_starts_is_rejected =
    assert_finds [:address_order], changed(range(0o764000), first: 0o764176, last: 0o764000)

  def test_a_bus_address_space_that_does_not_start_at_0_is_rejected =
    assert_finds [:bus_space_start], changed(range_of(:cadr_bus_address_space_xbus_memory), first: 0o1)

  def test_a_bus_address_space_with_a_gap_is_rejected =
    assert_finds [:bus_space_gap], changed(range_of(:cadr_bus_address_space_xbus_memory_top), first: 0o16774001)

  # Past 22 bits: a space that ends short also has a gap where it ends.
  def test_a_bus_address_space_that_does_not_fill_22_bits_is_rejected =
    assert_finds [:bus_space_fills], changed(range(0o17400000), last: 0o20000000)

  def test_a_bus_address_space_listed_out_of_address_order_is_rejected =
    assert_finds [:bus_space_order], edited([entry(:cadr_bus_address_space_xbus_memory), { position: 1 }],
                                            [entry(:cadr_bus_address_space_xbus_memory_top), { position: 0 }])

  def test_overlapping_ranges_of_a_section_are_rejected =
    assert_finds %i[range_overlap range_overlap], changed(range(0o764000), first: 0o766000, last: 0o766010)

  def test_an_xbus_device_below_the_xbus_io_window_is_rejected =
    assert_finds [:xbus_window_first], changed(range_of(:cadr_xbus_io_devices_tv_memory), first: 0o16777777)

  def test_an_xbus_device_above_the_xbus_io_window_is_rejected =
    assert_finds [:xbus_window_last], changed(range_of(:cadr_xbus_io_devices_disk_controller), last: 0o17400000)

  def test_xbus_devices_without_an_xbus_io_window_are_rejected =
    assert_finds [:xbus_window], changed(entry_at(:bus_address_space, 2), name: "xbus_in_out")

  def test_a_unibus_address_beyond_18_bits_is_rejected = assert_finds [:unibus_space], changed(range(0o772520), last: 0o1000000)

  def test_two_spy_registers_of_one_address_and_access_are_rejected =
    assert_finds %i[spy_once spy_once], changed(TABLE.fetch(:cadr_spy_access, entry: OPC_CONTROL), access: :read)

  def test_a_spy_register_below_the_diagnostic_interface_is_rejected =
    assert_finds [:spy_below], changed(address(:cadr_spy_registers_ir_15_0), address: 0o765776)

  def test_a_spy_register_above_the_diagnostic_interface_is_rejected =
    assert_finds [:spy_above], changed(address(:cadr_spy_registers_st_31_16), address: 0o766040)

  def test_spy_registers_without_a_diagnostic_interface_are_rejected =
    assert_finds [:diagnostic_interface], changed(entry_at(:unibus_addresses, 2), name: "diagnostics")

  def test_a_spy_access_outside_the_vocabulary_is_rejected =
    assert_finds [[:dangling, :cadr_spy_access, :access]],
                 changed(TABLE.fetch(:cadr_spy_access, entry: :cadr_spy_registers_opc), access: :peek)

  def test_two_bus_interface_registers_of_one_address_are_rejected =
    assert_finds %i[bus_interface_once bus_interface_once], changed(address(:cadr_bus_interface_registers_error_status), address: 0o766040)

  def test_a_bus_interface_register_below_the_bus_interface_is_rejected =
    assert_finds [:bus_interface_below], changed(interrupt_status, address: 0o766036)

  def test_a_bus_interface_register_above_the_bus_interface_is_rejected =
    assert_finds [:bus_interface_above], changed(interrupt_status, address: 0o766140)

  def test_bus_interface_registers_without_a_bus_interface_are_rejected =
    assert_finds [:bus_interface], changed(entry_at(:unibus_addresses, 3), name: "bus_adaptor")

  def test_a_register_at_an_odd_address_is_rejected = assert_finds [:register_even], changed(interrupt_status, address: 0o766041)

  # ---- The shared rules on cadr's facts ----

  def test_an_uncited_entry_is_rejected =
    assert_finds [:cited],
                 TABLE.without(*%i[cite_lines cite_section cite_file cite_bytes].flat_map { TABLE.rows(_1, fact: :cadr_sizes_m_memory).to_a })

  def test_a_derived_entry_is_rejected =
    assert_finds %i[no_derived derived_rule derived_sources], changed(status(:cadr_conditional_alu_carry), status: :derived)

  def test_an_unproven_entry_without_a_default_is_rejected = assert_finds [:default_needed], without(:default, fact: UNUSED)

  def test_a_settled_entry_that_names_an_experiment_is_rejected =
    assert_finds [:settled_confirm], TABLE.with(fresh(:confirm, fact: :cadr_sizes_m_memory, text: "x"))

  def test_a_discrepancy_on_an_entry_that_is_not_unverified_is_rejected =
    assert_finds [:disputed], changed(status(UNUSED), status: :oracle_only)

  def test_a_status_outside_the_vocabulary_is_rejected =
    assert_finds [[:dangling, :status, :status]], changed(status(:cadr_conditional_alu_carry), status: :oracle)

  def test_a_basis_outside_the_vocabulary_is_rejected =
    assert_finds [[:dangling, :default_basis, :basis]], changed(TABLE.fetch(:default_basis, fact: UNUSED), basis: :nobody)

  def test_a_default_note_ending_in_a_blank_is_rejected =
    assert_finds [:blank_end], stated(:cadr_default_note, entry: :cadr_fields_ilong).then { changed(_1, text: "#{_1.text} ") }

  # Every constraint is named in the expected findings of some case: the
  # first argument of an assert_finds, which is written on its line.
  def test_every_constraint_has_a_case
    expected = File.read(__FILE__).scan(/assert_finds (\S.*)$/).flatten.map { first_argument(_1) }
    named = expected.flat_map { [*_1.scan(/(?<![\w:]):(\w+)/).flatten, *_1.scan(/%i\[([^\]]*)\]/).flatten.flat_map(&:split)] }
    assert_equal [], RULES.scan(/^forbid (\w+)/).flatten - named, "a constraint without a case"
  end

  private

  # The text of a call's first argument: text up to its first comma
  # outside brackets.
  def first_argument(text)
    depth = 0
    text.each_char.take_while do |char|
      depth += { "[" => 1, "]" => -1 }.fetch(char, 0)
      char != "," || depth.positive?
    end.join
  end

  # The one stated row of relation with the key's values.
  def stated(relation, **key) = TABLE.fetch(relation, **key)

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = PROGRAM[relation].row.new(**values)

  # The table without the one stated row of relation with the key's values.
  def without(relation, **key) = TABLE.without(stated(relation, **key))

  # The table with each [row, columns] edit made: row's columns changed.
  def edited(*edits, database: TABLE) = edits.reduce(database) { |db, (row, columns)| db.replace(row, row.with(**columns)) }

  def changed(row, **columns) = edited([row, columns])

  def entry(id) = stated(:cadr_entry, id:)
  def entry_at(section, position) = stated(:cadr_entry, section:, position:)
  def field(name) = stated(:cadr_field, entry: :"cadr_fields_#{name}")
  def code(id) = stated(:cadr_code, entry: id)
  def words(id) = stated(:cadr_memory_words, entry: id)
  def opc(position) = stated(:cadr_bit_field, owner: OPC_CONTROL, position:)
  def meaning(name) = stated(:cadr_bit_field_meaning, owner: OPC_CONTROL, name:)
  def parity = TABLE.fetch(:cadr_dispatch_parity)
  def range(first) = stated(:cadr_address_range, first:)
  def range_of(id) = stated(:cadr_address_range, entry: id)
  def address(id) = stated(:cadr_register_address, entry: id)
  def interrupt_status = address(:cadr_bus_interface_registers_interrupt_status)
  def status(id) = stated(:status, fact: id)

  # An ALU function's entry with every row that names it.
  def entry_rows(id) =
    [entry(id), code(id), stated(:cadr_alu_function, entry: id),
     *%i[cite_lines cite_section cite_file cite_bytes note].flat_map { TABLE.rows(_1, fact: id).to_a }]
  def functional_selector = stated(:cadr_field_codes_when, table: :m_sources, selector: :cadr_fields_m_functional)
end
