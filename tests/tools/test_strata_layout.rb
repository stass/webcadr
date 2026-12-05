# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/strata_layout"
require_relative "fact_text"

# The transitional test of the Strata trial's layout port
# (docs/strata-trial.md section 4, step 3): the table read with Strata
# from strata/layout.dl and with awklog from layout.dl gives the same
# model, and the two programs agree on every relation they share, so the
# two extracted copies and the two copies of the rules cannot drift apart
# unseen. It is deleted with the awklog path of the table.
class TestStrataLayout < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  MODEL = LM::StrataLayout.database(PROFILE).check!
  BASE = { integer: Integer, symbol: Symbol, string: String }.freeze
  # The relation the Strata copy states the table's archive in, which the
  # awklog copy states as a second archive row, and its constraint.
  STRATA_ONLY = %i[extracted_from].freeze
  STRATA_ONLY_LABELS = %w[foreign_archive].freeze

  def test_the_table_loads
    model = LM::StrataLayout.build(MODEL)
    assert_equal 256, model.address_space.page_size
    assert_equal 42, model.areas.entries.size
    assert_equal 294_912, model.area_layout.dynamic_origin
  end

  def test_both_loaders_give_equal_models = assert_equal LM::Layout.load(PROFILE), LM::StrataLayout.build(MODEL)

  def test_both_engines_hold_the_same_rows_in_every_relation
    shared = MODEL.program.relations.except(*STRATA_ONLY)
    columns = shared.to_h { |name, relation| [name.to_s, relation.columns.to_h { [_1.name, BASE.fetch(_1.base)] }] }
    awklog = LM::Datalog.load(facts: LM::Layout.facts(PROFILE), rules: LM::Layout.rules(PROFILE),
                              stated: LM::Layout::STATED, columns:)
    shared.each_key { |name| assert_equal awklog.fetch(name.to_s).sort_by(&:values), MODEL.rows(name).map(&:to_h), name }
  end

  # The writer takes each column's order and base from the Strata
  # declarations; they are the awklog copy's, so the two facts files print
  # every value alike.
  def test_the_strata_declarations_give_the_awklog_schema =
    assert_equal LM::Layout::SCHEMA, LM::StrataTable.schema(MODEL.program).slice(*LM::Layout::SCHEMA.keys)

  def test_the_two_programs_declare_the_same_relations
    awklog = FactText.columns(LM::Layout.rules(PROFILE)).keys.map(&:to_sym)
    assert_equal [], awklog - MODEL.program.relations.keys
    assert_equal STRATA_ONLY, MODEL.program.relations.keys - awklog
  end

  def test_the_two_sets_of_rules_have_the_same_constraint_labels
    labels = ->(paths, pattern) { paths.flat_map { File.read(_1).scan(pattern).flatten }.sort }
    assert_equal labels.(LM::Layout.rules(PROFILE), /^(\w+) ::/),
                 labels.(LM::StrataLayout.rules(PROFILE), /^forbid (\w+)/) - STRATA_ONLY_LABELS
  end

  # The extractor writes both copies from one set of facts; the Strata
  # copy states the archive it was read from as extracted_from, the
  # awklog copy as a second archive row.
  def test_the_strata_facts_state_their_archive_as_extracted_from
    assert_equal [], MODEL.program.database(files: [File.join(PROFILE, "strata", "layout.dl")]).rows(:archive).to_a
    assert_equal MODEL.rows(:archive).map(&:to_h), MODEL.rows(:extracted_from).map(&:to_h)
  end

  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::StrataLayout.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end
end
