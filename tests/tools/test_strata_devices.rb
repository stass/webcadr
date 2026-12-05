# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/strata_devices"
require_relative "fact_text"

# The device table read both ways during the Strata trial
# (docs/strata-trial.md section 4, step 3): the awklog copy through
# LM::Devices and the Strata copy through LM::StrataDevices give equal
# models, every relation the two programs share has the same rows, and
# the two sets of rules have the same constraint labels. This test goes
# when one of the two copies does.
class TestStrataDevices < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  MODEL = LM::StrataDevices.database(PROFILE).check!
  # The relations the Strata rules declare that the awklog rules use
  # undeclared, so awklog does not export them.
  UNDECLARED_IN_AWKLOG = %i[used_field buffer indexed window].freeze
  # The relations of strata/rules/extracted.dl, which the device table's
  # Strata program does not load.
  EXTRACTED = %i[source_kind cited_file source cite_line conflicts_with].freeze
  BASE = { integer: Integer, symbol: Symbol, string: String }.freeze

  def test_the_table_loads_and_names_every_cited_entry
    model = LM::StrataDevices.build(MODEL)
    assert_equal 86, model.entries.size
    assert_equal %i[bus_interface chaosnet disk_controller iob tv], model.devices.map(&:name)
  end

  # Equal but for conflicts_with, a relation of extracted tables that the
  # device table's Strata program does not declare and the awklog model
  # holds empty.
  def test_both_loaders_give_equal_models
    awklog = LM::Devices.load(PROFILE)
    assert_equal [], awklog.metadata.fetch("conflicts_with")
    assert_equal awklog.with(metadata: awklog.metadata.except("conflicts_with")), LM::StrataDevices.build(MODEL)
  end

  # Every row, stated or derived, of every relation both run, so the two
  # copies of the facts agree beyond what the model holds (the device
  # record, a register's prose).
  def test_both_engines_hold_the_same_rows_in_every_relation
    shared = MODEL.program.relations.except(*UNDECLARED_IN_AWKLOG)
    columns = shared.to_h { |name, relation| [name.to_s, relation.columns.to_h { [_1.name, BASE.fetch(_1.base)] }] }
    awklog = LM::Datalog.load(facts: LM::Devices.facts(PROFILE), rules: LM::Devices.rules(PROFILE),
                              stated: LM::Devices::STATED, columns:)
    shared.each_key { |name| assert_equal awklog.fetch(name.to_s).sort_by(&:values), MODEL.rows(name).map(&:to_h), name }
  end

  def test_the_two_programs_declare_the_same_relations_but_the_helpers_and_the_extracted_ones
    awklog = FactText.columns(LM::Devices.rules(PROFILE)).keys.map(&:to_sym)
    strata = MODEL.program.relations.keys
    assert_equal [EXTRACTED.sort, UNDECLARED_IN_AWKLOG.sort], [(awklog - strata).sort, (strata - awklog).sort]
  end

  # Every constraint of the awklog rules has its Strata counterpart under
  # the same label, extracted.dl's included, and there is no other. No
  # table loads extracted.dl yet, so it is built here with the device
  # rules, which shows it is a well-formed program.
  def test_the_two_sets_of_rules_have_the_same_constraint_labels
    labels = ->(paths, pattern) { paths.flat_map { File.read(_1).scan(pattern).flatten }.sort }
    strata_rules = [*LM::StrataDevices.rules(PROFILE), File.join(PROFILE, "strata", "rules", "extracted.dl")]
    Strata.program(files: strata_rules)
    assert_equal labels.(LM::Devices.rules(PROFILE), /^(\w+) ::/), labels.(strata_rules, /^forbid (\w+)/) - %w[foreign_archive]
  end

  # The device table cannot state a relation only an extracted table
  # states: its program does not declare one.
  def test_the_device_facts_cannot_state_an_extracted_relation
    error = assert_raises(Strata::ProgramError) do
      MODEL.program.database(text: 'cited_file(file: "sys/x", sha256: "0").')
    end
    assert_match(/cited_file/, error.message)
  end

  # A cited relation the rules leave out of fact would escape cited and
  # every rule over fact; the loader refuses its rows.
  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::StrataDevices.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end
end
