# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/objects_table"
require_relative "../../tools/lib/lm/profile/objects_facts"
require_relative "strata_findings"

# The checks Strata makes of the objects table: each constraint of
# strata/rules/objects.dl has an edit of the checked table that draws it,
# and so does each declaration (docs/profile-datalog.md section 7). An
# edit is made in memory to the one database the facts files give, by
# relation and column, and the test names the complete list of findings
# the edited database has (StrataFindings says what that list cannot
# show). The shared metadata constraints have theirs in
# test_strata_device_rules.rb and test_strata_layout_rules.rb.
class TestObjectsRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::ObjectsTable.program(PROFILE)
  TABLE = LM::ObjectsTable.database(PROFILE, program: PROGRAM)
  # How the extractor writes the table (profiles/100/extract).
  FORMAT = { schema: LM::StrataTable.schema(PROGRAM), about: LM::ObjectsTable::ABOUT,
             syntax: LM::Profile::Facts::STRATA }.freeze

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_with_its_vocabularies_in_order
    model = LM::ObjectsTable.load(PROFILE, database: TABLE)
    assert_equal %w[representation list_words first_word header_types array_types], model.dispatches
    assert_equal %w[list structure continue end symbol header header_forward body_forward array instance
                    fef leader constant bignum elements], model.kinds
  end

  # The table the loader rebuilds is the extractor's record: the
  # extractor's mapping writes it back as strata/objects.dl, every fact
  # and citation in place. It holds plain values, as the record's JSON
  # text would: the readers compare them with Strings.
  def test_the_extractors_mapping_of_the_loaded_table_writes_strata_objects_dl
    table = LM::ObjectsTable.load(PROFILE, database: TABLE).table
    assert_equal File.read(File.join(PROFILE, "strata", "objects.dl")), LM::Profile::ObjectsFacts.write(table, **FORMAT)
    assert_equal JSON.parse(JSON.generate(table)), table
  end

  def test_a_loaded_model_is_frozen_and_its_class_private
    model = LM::ObjectsTable.load(PROFILE, database: TABLE)
    assert Ractor.shareable?(model)
    assert_raises(NameError) { LM::ObjectsTable::Model }
    assert_raises(NoMethodError) { model.with(table: {}) }
  end

  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::ObjectsTable.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end

  # ---- Declarations standing for the readers' checks ----

  def test_a_size_kind_no_walker_implements_is_rejected =
    assert_violates([[:dangling, :objects_size, :kind]], set("objects_size", { id: :objects_sizes_d_sinf_sinfs }, kind: :mystery))

  def test_an_action_other_than_go_return_or_illegal_is_rejected =
    assert_violates([[:dangling, :objects_entry, :action]], set("objects_entry", { id: :objects_representation_2 }, action: :jump))

  def test_a_dispatch_wider_than_eight_bits_is_rejected =
    assert_violates([[:misfit, :objects_dispatch, :bits]], set("objects_dispatch", { source: :objects_representation }, bits: 9))

  def test_two_entries_of_one_value_are_rejected =
    assert_violates([[:duplicate, :objects_entry, { dispatch: :objects_representation, value: 2 }]],
                    set("objects_entry", { id: :objects_representation_3 }, value: 2))

  def test_array_words_neither_boxed_nor_unboxed_are_rejected =
    assert_violates([[:dangling, :objects_array_entry, :words]],
                    set("objects_array_entry", { entry: :objects_array_types_1 }, words: :tagged))

  def test_an_elements_per_q_past_a_word_of_bits_is_rejected =
    assert_violates([[:misfit, :objects_array_entry, :elements_per_q]],
                    set("objects_array_entry", { entry: :objects_array_types_1 }, elements_per_q: 33))

  def test_a_symbol_of_no_words_is_rejected =
    assert_violates([[:misfit, :objects_size_words, :words]],
                    set("objects_size_words", { size: :objects_sizes_d_sinfs_return }, words: 0))

  def test_a_list_of_no_forward_words_is_rejected =
    assert_violates([[:misfit, :objects_size_forward_words, :words]],
                    set("objects_size_forward_words", { size: :objects_sizes_d_sinf_sinfl }, words: 0))

  def test_a_bignum_adding_no_words_is_rejected =
    assert_violates([[:misfit, :objects_size_plus, :words]],
                    set("objects_size_plus", { size: :objects_sizes_d_sinfsh_sinf_big }, words: 0))

  def test_a_word_offset_at_the_header_is_rejected =
    assert_violates([[:misfit, :objects_word, :word]],
                    set("objects_word", { id: :objects_sizes_d_sinfs_sinfsi_size_word }, word: 0))

  def test_an_empty_field_is_rejected =
    assert_violates([[:misfit, :objects_field, :size]], set("objects_field", { id: :objects_region_lists_number }, size: 0))

  def test_an_empty_number_field_is_rejected =
    assert_violates([[:misfit, :objects_number_field, :size]],
                    set("objects_number_field", { id: :objects_numbers_bignum_header_sign }, size: 0))

  def test_a_negative_number_constant_is_rejected =
    assert_violates([[:misfit, :objects_number_constant, :value]],
                    set("objects_number_constant", { id: :objects_numbers_flonum_exponent_excess }, value: -1))

  def test_an_area_number_past_the_area_numbers_is_rejected =
    assert_violates([[:misfit, :objects_area_table, :area]],
                    set("objects_area_table", { id: :objects_region_lists_area_table }, area: 65_536))

  def test_strings_packing_more_than_four_characters_are_rejected =
    assert_violates([[:misfit, :objects_strings, :elements_per_q]],
                    set("objects_strings", { id: :objects_strings }, elements_per_q: 5))

  def test_a_table_without_strings_is_rejected =
    assert_violates([[:missing, :objects_strings, {}]], dropping(:objects_strings))

  def test_a_table_without_the_symbol_words_is_rejected =
    assert_violates([[:missing, :objects_symbol_words, {}]], dropping(:objects_symbol_words))

  def test_a_table_without_region_lists_is_rejected =
    assert_violates([[:missing, :objects_region_lists, {}]], drop("objects_region_lists", {}))

  # ---- Lists and parts ----

  def test_a_gap_in_the_symbol_cells_is_rejected =
    assert_violates(:ordinal_dense, set("objects_cell", { id: :objects_symbol_cells_package }, ordinal: 7))

  def test_region_lists_without_a_key_are_rejected =
    assert_violates(:region_key, dropping(:objects_region_lists_fixed_areas))

  # Two keys exchange their parts, so each holds the other's relation.
  def test_a_region_key_holding_another_relation_is_rejected =
    assert_violates(%i[region_part region_part],
                    set("objects_region_part", { key: :area_table }, part: :objects_region_lists_end_bit),
                    set("objects_region_part", { key: :end_bit }, part: :objects_region_lists_area_table))

  def test_a_record_with_two_citations_is_rejected =
    assert_violates(:cited_once, citing(:objects_strings, like: :objects_symbol_builder))

  def test_a_section_without_its_confirm_is_rejected =
    assert_violates(:confirmed, drop("confirm", { fact: :objects_sizes }))

  def test_a_sub_object_no_key_holds_is_rejected =
    assert_violates(:part_joined, add("objects_word", id: :objects_stray, name: "STRAY", word: 1),
                    citing(:objects_stray, like: :objects_sizes_d_sinfs_sinfsi_size_word))

  def test_a_site_that_is_not_a_label_is_rejected =
    assert_violates(:site_kind, set("source", { id: :objects_region_lists_sites0 }, kind: :dispatch))

  def test_a_dispatch_that_is_not_a_dispatch_table_is_rejected =
    assert_violates(:dispatch_kind, set("source", { id: :objects_representation }, kind: :label))

  # ---- Fields and names ----

  def test_an_end_bit_of_two_bits_is_rejected =
    assert_violates(:end_bit_width, set("objects_field", { id: :objects_region_lists_end_bit }, size: 2))

  def test_a_field_past_the_word_is_rejected =
    assert_violates(:field_in_word, set("objects_field", { id: :objects_region_lists_number }, position: 8))

  def test_a_number_field_past_the_word_is_rejected =
    assert_violates(:number_field_in_word,
                    set("objects_number_field", { id: :objects_numbers_bignum_header_length }, position: 20))

  def test_a_number_name_too_long_for_a_macro_is_rejected =
    assert_violates(:c_name_length, set("objects_number_constant", { id: :objects_numbers_flonum_exponent_excess },
                                        name: "X" * 65))

  def test_a_number_name_with_a_byte_no_macro_takes_is_rejected =
    assert_violates(:c_name_byte, set("objects_number_constant", { id: :objects_numbers_flonum_exponent_excess },
                                      name: "FLONUM-EXPONENT-EXCESS)"))

  # ---- Dispatches ----

  # The two size entries only list_words' entries reach go unreached.
  def test_a_table_without_a_dispatch_is_rejected =
    assert_violates(%i[dispatch_held size_reached size_reached], dropping(:objects_list_words, *entries_of(:objects_list_words)))

  def test_an_entry_past_its_dispatch_width_is_rejected =
    assert_violates(:entry_range, set("objects_entry", { id: :objects_representation_3 }, value: 4))

  def test_a_dispatch_missing_an_entry_is_rejected =
    assert_violates(:entry_count, dropping(:objects_representation_3))

  # Two entries of one name clash both ways.
  def test_two_entries_of_one_name_in_a_dispatch_are_rejected =
    assert_violates(%i[entry_name entry_name],
                    set("objects_entry_name", { entry: :objects_representation_1 }, name: "%REGION-REPRESENTATION-TYPE-LIST"))

  # An entry without its target reaches no size entry; ART-STRING (array
  # type 9) still reaches ART-8B's.
  def test_a_go_entry_without_a_target_is_rejected =
    assert_violates(%i[go_target entry_sized], drop("objects_entry_target", { entry: :objects_array_types_4 }))

  def test_a_return_entry_with_a_target_is_rejected =
    assert_violates(:target_go, add("objects_entry_target", entry: :objects_list_words_1, target: "SINFL0"))

  def test_an_illegal_entry_executing_the_next_instruction_is_rejected =
    assert_violates(:next_legal, add("objects_executes_next", entry: :objects_representation_2))

  # ---- Size entries ----

  def test_a_legal_entry_reaching_no_size_entry_is_rejected =
    assert_violates(:entry_sized, set("objects_entry", { id: :objects_representation_2 }, action: :return))

  def test_a_size_entry_no_entry_reaches_is_rejected =
    assert_violates(:size_reached, set("objects_entry_target", { entry: :objects_representation_1 }, target: "SINFL"))

  def test_a_size_entry_of_another_dispatchs_kind_is_rejected =
    assert_violates(:size_section, set("objects_size", { id: :objects_sizes_d_sinf_sinfs }, kind: :header))

  # The two entries clash both ways, and SINFSA-2B's dispatch entry reaches
  # no size entry (made to target SINFSA-1B, it would clash with ART-1B's
  # packing instead).
  def test_two_size_entries_for_one_target_are_rejected =
    assert_violates(%i[entry_sized size_target_unique size_target_unique],
                    set("objects_size_target", { size: :objects_sizes_d_sinfsa_sinfsa_2b }, target: "SINFSA-1B"))

  # SINFSH's size entry made a second return of D-SINFS, its one dispatch
  # entry a return with it; the two returns clash both ways.
  def test_two_size_entries_for_one_return_are_rejected =
    assert_violates(%i[size_return_unique size_return_unique],
                    drop("objects_size_target", { size: :objects_sizes_d_sinfs_sinfsh }),
                    drop("objects_entry_target", { entry: :objects_first_word_7 }),
                    set("objects_entry", { id: :objects_first_word_7 }, action: :return))

  # A header entry made a second symbol, with the symbol's words.
  def test_two_size_entries_of_a_kind_read_once_are_rejected =
    assert_violates(:single_kind, set("objects_size", { id: :objects_sizes_d_sinfs_sinfsh }, kind: :symbol),
                    add("objects_size_words", size: :objects_sizes_d_sinfs_sinfsh,
                                              words: words_of(:objects_sizes_d_sinfs_return)))

  def test_a_value_of_another_kind_is_rejected =
    assert_violates(:size_value, add("objects_size_plus", size: :objects_sizes_d_sinf_sinfl, words: 1))

  def test_a_kind_without_a_value_it_needs_is_rejected =
    assert_violates(:size_needs, drop("objects_size_plus", { size: :objects_sizes_d_sinfsh_sinf_big }))

  def test_a_constant_without_words_is_rejected =
    assert_violates(:constant_words, drop("objects_size_boxed", { size: :objects_sizes_d_sinfsh_sinf_brat }))

  def test_a_constant_of_no_words_is_rejected =
    assert_violates(:constant_range, set("objects_size_boxed", { size: :objects_sizes_d_sinfsh_sinf_brat }, words: 0))

  def test_a_constant_past_the_word_count_is_rejected =
    assert_violates(:constant_total, add("objects_size_unboxed", size: :objects_sizes_d_sinfsh_sinf_brat, words: 65_535))

  # Two keys exchange their parts, so each holds the other's relation.
  def test_a_size_part_of_another_relation_is_rejected =
    assert_violates(%i[size_part size_part],
                    set("objects_size_part", { size: :objects_sizes_d_sinfsh_sinf_fef, key: :length_word },
                        part: :objects_sizes_d_sinfsh_sinf_fef_pc_field),
                    set("objects_size_part", { size: :objects_sizes_d_sinfsh_sinf_fef, key: :pc_field },
                        part: :objects_sizes_d_sinfsh_sinf_fef_length_word))

  # ---- Array types ----

  def test_a_legal_array_type_without_its_packing_is_rejected =
    assert_violates(:array_needed, drop("objects_array_entry", { entry: :objects_array_types_1 }))

  def test_an_illegal_array_type_with_a_packing_is_rejected =
    assert_violates(:array_legal, add("objects_array_entry", entry: :objects_array_types_0, words: :boxed, elements_per_q: 1))

  def test_a_packing_outside_the_array_types_is_rejected =
    assert_violates(:array_section, add("objects_array_entry", entry: :objects_header_types_1, words: :boxed,
                                                               elements_per_q: 1))

  def test_an_array_type_packing_nothing_is_rejected =
    assert_violates(:array_count, set("objects_array_entry", { entry: :objects_array_types_1 }, elements_per_q: 0))

  # ART-8B (array type 4) shares its size entry with ART-STRING (9); the
  # two clash both ways.
  def test_array_types_of_one_target_packing_differently_are_rejected =
    assert_violates(%i[array_target_count array_target_count], set("objects_array_entry", { entry: :objects_array_types_4 }, elements_per_q: 2))

  def test_array_types_of_one_target_boxed_differently_are_rejected =
    assert_violates(%i[array_target_words array_target_words], set("objects_array_entry", { entry: :objects_array_types_4 }, words: :boxed))

  # ---- Symbol and strings ----

  def test_symbol_words_other_than_the_size_rules_are_rejected =
    assert_violates(:symbol_words, set("objects_symbol_words", { id: :objects_symbol_words }, words: 6))

  def test_a_symbol_without_a_print_name_is_rejected =
    assert_violates(:print_name, set("objects_cell", { id: :objects_symbol_cells_print_name }, name: :pname))

  def test_a_cell_past_the_symbol_is_rejected =
    assert_violates(:cell_word, set("objects_cell", { id: :objects_symbol_cells_package }, word: 5))

  def test_strings_of_no_array_type_are_rejected =
    assert_violates(:string_type, set("objects_strings", { id: :objects_strings }, array_type: "ART-NOTHING"))

  # ART-STRING (array type 9) and ART-8B (4) share a target, so a change
  # of the string packing changes both.
  def two_bytes_a_word = [set("objects_array_entry", { entry: :objects_array_types_9 }, elements_per_q: 2),
                          set("objects_array_entry", { entry: :objects_array_types_4 }, elements_per_q: 2)]

  def test_strings_packing_other_than_bytes_are_rejected =
    assert_violates(:string_packing, set("objects_strings", { id: :objects_strings }, elements_per_q: 2), *two_bytes_a_word)

  def test_strings_packing_other_than_their_array_type_are_rejected =
    assert_violates(:string_count, *two_bytes_a_word)

  # ---- Declarations ----

  # The declarations of strata/rules/objects.dl hold checks of their own: a
  # column's interval or domain, a relation's lone keys and its one row.
  # Each check of a relation the facts state has an edit here, made of the
  # relation's first stated rows, that draws exactly the check's finding.
  # The relation's finding skips the constraints that read it (StrataFindings).
  # Each sweep's expected list is keyed by the edits it made, which
  # stated_relations makes complete: it fails for a relation without a row.

  # A value one past either end of each interval.
  def test_every_interval_refuses_a_value_outside_it
    found = declared_columns(Strata::Interval).flat_map do |relation, column|
      row = TABLE.rows(relation).first
      [column.type.low - 1, column.type.high + 1].map do |value|
        [[relation, column.name, value], summaries(TABLE.replace(row, row.with(column.name => value)))]
      end
    end
    assert_equal(found.to_h { |(relation, name, value), _| [[relation, name, value], [[:misfit, relation, name]]] },
                 found.to_h)
  end

  # A value of no row of the domain.
  def test_every_domain_column_refuses_a_value_outside_its_domain
    found = declared_columns(Strata::Domain).map do |relation, column|
      row = TABLE.rows(relation).first
      nothing = column.root == :symbol ? :objects_nothing : "nothing"
      [[relation, column.name], summaries(TABLE.replace(row, row.with(column.name => nothing)))]
    end
    assert_equal found.to_h { |(relation, name), _| [[relation, name], [[:dangling, relation, name]]] }, found.to_h
  end

  # The second stated row given the first's values in the key's columns.
  def test_every_lone_key_refuses_a_second_row
    found = declared_clauses(:lone).map do |relation, key|
      [[relation, key], summaries(second_row(relation, key))]
    end
    assert_equal(found.to_h { |(relation, key), _| [[relation, key], [[:duplicate, relation, key_of(relation, key)]]] },
                 found.to_h)
  end

  # A relation that holds one row, without it and with a second one that
  # differs in its first column.
  def test_every_one_relation_refuses_no_row_and_two_rows
    found = declared_clauses(:one).flat_map do |relation, _|
      row = TABLE.rows(relation).first
      column = PROGRAM[relation].columns.first
      [[[relation, :none], summaries(TABLE.without(row))],
       [[relation, :two], summaries(TABLE.with(row.with(column.name => other_value(column, row.public_send(column.name)))))]]
    end
    expected = found.to_h do |(relation, edit), _|
      [[relation, edit], [edit == :none ? [:missing, relation, {}] : [:duplicate, relation, {}]]]
    end
    assert_equal expected, found.to_h
  end

  # ---- Coverage ----

  # Every constraint of strata/rules/objects.dl is among the findings a
  # case names, and every label a case names is a constraint of the
  # program.
  def test_every_constraint_has_a_case
    rules = File.join(PROFILE, "strata", "rules", "objects.dl")
    program = PROGRAM.constraints.map { _1.statement.label.to_s }
    labels = PROGRAM.constraints.select { _1.statement.at.file == rules }.map { _1.statement.label.to_s }
    refute_empty labels
    cases = File.read(__FILE__).scan(/assert_violates\((?::(\w+)|%i\[([^\]]*)\])/).flatten.compact.flat_map(&:split)
    assert_equal [], labels - cases, "a constraint without a case"
    assert_equal [], cases - program, "a case of no constraint"
  end

  private

  # Asserts that the edits, applied in order to the table, draw exactly
  # expected: a constraint's label, or a list of findings as StrataFindings
  # summarises them.
  def assert_violates(expected, *edits) = assert_finds Array(expected), edited(*edits)

  def summaries(database) = database.check.findings.map { summary(_1) }

  def edited(*edits) = edits.reduce(TABLE) { |database, edit| edit.call(database) }

  def selects?(row, match) = match.all? { |column, pattern| pattern === row.public_send(column) }

  # An edit that replaces each stated row of relation the match selects
  # with the rows change gives for it, and fails when it selects none.
  def editing(relation, match, &change)
    lambda do |database|
      old = database.rows(relation.to_sym).select { selects?(_1, match) }
      assert old.any?, "no #{relation} row matches #{match}"
      new = old.flat_map(&change)
      new.empty? ? database.without(*old) : database.without(*old).with(*new)
    end
  end

  def set(relation, match, **changes) = editing(relation, match) { [_1.with(**changes)] }
  def drop(relation, match) = editing(relation, match) { [] }
  def add(relation, **values) = ->(database) { database.with(PROGRAM[relation.to_sym].row.new(**values)) }

  # An edit removing every stated row that names one of ids in any column.
  def dropping(*ids)
    lambda do |database|
      rows = PROGRAM.relations.each_key.reject { PROGRAM.fixed_relations.key?(_1) }
                    .flat_map { |name| database.rows(name).select { _1.to_h.values.intersect?(ids) } }
      assert rows.any?, "no row names #{ids}"
      database.without(*rows)
    end
  end

  # The citation of fact like, given to fact id as well.
  def citing(id, like:) = ->(database) { database.with(database.rows(:cite_line).find { _1.fact == like }.with(fact: id)) }

  # The words of size's objects_size_words row.
  def words_of(size) = TABLE.rows(:objects_size_words).find { _1.size == size }.words

  # The ids of a dispatch's entries.
  def entries_of(dispatch) = TABLE.rows(:objects_entry).select { _1.dispatch == dispatch }.map(&:id)

  # The relations strata/rules/objects.dl declares whose rows the facts
  # state, each of which holds a row the declaration cases edit: a
  # relation the table leaves empty fails here rather than lose its cases
  # in silence.
  def stated_relations
    stated = PROGRAM.relations.select { |name, _| name.start_with?("objects_") && !PROGRAM.fixed_relations.key?(name) }
    refute_empty stated
    assert_equal [], stated.keys.select { TABLE.rows(_1).none? }, "a stated relation without a row to edit"
    stated
  end

  # Each column of those relations whose type is a kind (an interval or a
  # domain), with its relation.
  def declared_columns(kind) =
    stated_relations.flat_map { |name, relation| relation.columns.select { _1.type.is_a?(kind) }.map { [name, _1] } }

  # Each clause of a word (lone, one) of those relations, by its key.
  def declared_clauses(word) =
    stated_relations.flat_map { |name, relation| relation.clauses.select { _1.word == word }.map { [name, _1.key] } }

  # The table with a second row of relation that has the first's values in
  # the key's columns: another stated row so changed, or where none differs
  # outside the key a copy of the first with another value in a column
  # outside the key (a string or an integer).
  def second_row(relation, key)
    first, *rest = TABLE.rows(relation).to_a
    second = rest.find { _1.to_h.except(*key) != first.to_h.except(*key) }
    return TABLE.replace(second, second.with(**first.to_h.slice(*key))) if second

    column = PROGRAM[relation].columns.find { !key.include?(_1.name) && %i[string integer].include?(_1.base) }
    TABLE.with(first.with(column.name => other_value(column, first.public_send(column.name))))
  end

  # A value of column's base type, in its interval, that is not value.
  def other_value(column, value)
    return :"#{value}_again" if value.is_a?(Symbol)
    return "#{value} again" if value.is_a?(String)

    low = column.type.is_a?(Strata::Interval) ? column.type.low : 0
    value == low ? low + 1 : low
  end

  # A duplicate finding's key: the key's columns with the first row's values.
  def key_of(relation, key) = TABLE.rows(relation).first.to_h.slice(*key)
end
