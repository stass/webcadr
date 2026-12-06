# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/ucode"
require_relative "strata_findings"

# The checks Strata makes of the ucode table: each constraint of
# strata/rules/ucode.dl has an edit of the checked tables that draws it
# (docs/profile-datalog.md section 7). An edit is made in memory to the
# one database the facts files give (the ucode and cadr tables), and the
# test names the complete list of findings the edited database has
# (StrataFindings says what that list cannot show). The shared metadata
# constraints have theirs in test_device_rules.rb and
# test_layout_rules.rb.
class TestUcodeRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Ucode.program(PROFILE)
  TABLE = LM::Ucode.database(PROFILE, program: PROGRAM)

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_its_symbols_and_microload_record
    model = LM::Ucode.load(PROFILE)
    record = model.microloads.fetch(0)
    assert_equal ["MCR1", "tests/fixtures/100/microload/mcr1.imem", 0o2300], [record.name, record.contents, record.boundary.value]
    assert_equal %w[A-PDL-BUFFER-HEAD A-PDL-BUFFER-VIRTUAL-ADDRESS M-AP M-INST-BUFFER], record.registers.map(&:name)
    assert_equal %w[fp sp], record.registers.first.gives
    assert_includes model.symbols, LM::Ucode::MicrocodeSymbol.new(name: "QMLP", memory: "I-MEM", value: 0o164)
    assert_equal "sys-100-0.tar.gz", model.archive.fetch(:name)
  end

  # The key is checked against sources.lock by the loader, not by a rule.
  def test_a_key_the_lock_does_not_record_is_refused
    edited = changed(microload, sha256: "0" * 64)
    assert_finds [], edited
    error = assert_raises(LM::Error) { LM::Ucode.load(PROFILE, database: edited) }
    assert_match(/MCR1: key 0+ is not the lock's SHA-256 of tests\/fixtures/, error.message)
  end

  # ---- Versions and addresses ----

  def test_versions_that_disagree_unmarked_are_rejected =
    assert_finds [:version_disagrees], changed(TABLE.fetch(:ucode_version), error_table: 324)

  def test_a_base_other_than_the_literal_is_rejected
    base = TABLE.fetch(:ucode_a_memory_base)
    assert_finds [:base_not_literal], changed(base, literal: base.literal + 1)
  end

  def test_a_variable_off_the_window_is_rejected
    variable = TABLE.rows(:ucode_variable).first
    assert_finds [:variable_address], changed(variable, virtual_address: variable.virtual_address + 1)
  end

  def test_a_forwarded_name_off_its_word_is_rejected
    forwarded = TABLE.rows(:ucode_forwarded).first
    assert_finds [:forwarded_address], changed(forwarded, index: forwarded.index + 1)
  end

  def test_a_name_forwarded_twice_is_rejected =
    assert_finds [:forwarded_twice],
                 changed(TABLE.rows(:ucode_forwarded).first, name: TABLE.rows(:ucode_variable).first.name)

  # ---- Symbols and continuation tokens ----

  def test_a_symbol_without_a_use_is_rejected =
    assert_finds [:symbol_unused], TABLE.without(*uses(symbol("QMLP")))

  def test_a_token_whose_label_is_not_named_is_rejected =
    assert_finds [:continuation_unlabelled], changed(token("M-T-TO-STACK"), label: "NOWHERE")

  # Without its continuation use, the label is still a named symbol (a
  # trace or error-table one), but not a token's.
  def test_a_token_label_named_for_another_use_only_is_rejected
    label = symbol("QMDDR")
    edited = TABLE.replace(uses(label).first, uses(label).first.with(use: :trace))
    assert_finds [:continuation_unlabelled], edited
  end

  def test_a_token_off_its_label_is_rejected
    row = token("M-T-TO-STACK")
    assert_finds [:continuation_address], changed(row, address: row.address + 1)
  end

  # ---- Microload records ----

  def test_a_record_without_a_boundary_is_rejected =
    assert_finds [:boundary_missing], TABLE.without(boundary, *TABLE.rows(:cite_line).select { _1.fact == boundary.id })

  def test_a_record_with_two_boundaries_is_rejected
    second = TABLE.fetch(:ucode_microload_symbol, name: "M-AP")
    edited = TABLE.replace(second, second.with(role: :boundary, memory: "D-MEM")).without(*gives(second))
    assert_finds %i[boundary_twice boundary_twice], edited
  end

  def test_a_boundary_outside_d_memory_is_rejected =
    assert_finds [:boundary_memory], changed(boundary, memory: "A-MEM")

  def test_a_register_giving_nothing_is_rejected =
    assert_finds [:register_gives_nothing], TABLE.without(*gives(TABLE.fetch(:ucode_microload_symbol, name: "M-AP")))

  def test_a_boundary_that_gives_a_value_is_rejected
    given = TABLE.rows(:ucode_register_gives).first
    assert_finds [:gives_not_register], TABLE.with(given.with(register: boundary.id))
  end

  # ---- Microinstruction fields: the cadr table ----

  def test_a_field_off_the_cadr_table_is_rejected =
    assert_finds [:field_position], changed(TABLE.fetch(:ucode_field, name: "opcode"), low: 42)

  def test_a_field_the_cadr_table_lacks_is_rejected =
    assert_finds [:field_position], changed(TABLE.fetch(:ucode_field, name: "misc"), name: "miscellaneous")

  def test_a_top_bit_off_its_field_is_rejected =
    assert_finds [:top_bit_position], changed(TABLE.fetch(:ucode_top_bit), bit: 3)

  def test_another_dispatch_class_code_is_rejected =
    assert_finds [:dispatch_class], changed(TABLE.fetch(:ucode_dispatch_class), code: 1)

  # ---- Error table ----

  def test_an_annotation_without_its_name_is_rejected =
    assert_finds [:annotation_unnamed], changed(error("CALLS-SUB"), name: "CALLS-SOMETHING")

  def test_an_annotation_name_kept_as_an_error_is_rejected =
    assert_finds [:annotation_as_error], changed(error("CALLS-SUB"), kind: :error)

  def test_a_restart_without_its_address_is_rejected =
    assert_finds [:restart_missing], TABLE.without(restart)

  def test_a_restart_off_the_next_address_is_rejected =
    assert_finds [:restart_address], changed(restart, address: restart.address + 1)

  def test_a_restart_address_on_another_entry_is_rejected
    other = error("ARGTYP")
    assert_finds [:restart_not_restart], TABLE.with(restart.with(error: other.id, address: other.address + 1))
  end

  private

  def changed(row, **columns) = TABLE.replace(row, row.with(**columns))

  def microload = TABLE.fetch(:ucode_microload, name: "MCR1")
  def boundary = TABLE.fetch(:ucode_microload_symbol, role: :boundary)
  def gives(register) = TABLE.rows(:ucode_register_gives).select { _1.register == register.id }
  def symbol(name) = TABLE.fetch(:ucode_symbol, name:, memory: "I-MEM")
  def uses(symbol) = TABLE.rows(:ucode_symbol_use).select { _1.symbol == symbol.id }
  def token(name) = TABLE.fetch(:ucode_continuation, name:)
  def error(name) = TABLE.rows(:ucode_error).find { _1.name == name }
  def restart = TABLE.rows(:ucode_restart).first
end
