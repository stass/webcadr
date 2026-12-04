# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/objects_table"
require_relative "../../tools/lib/lm/profile/objects_facts"
require_relative "fact_text"

# The checks Datalog makes of the objects table: each constraint of
# rules/objects.dl, and each declaration that stands for a check the Ruby
# readers made, has a hand-broken copy of objects.dl that draws it
# (docs/profile-datalog.md section 7). The shared metadata constraints
# have theirs in test_device_rules.rb and test_metadata_rules.rb.
class TestObjectsRules < Minitest::Test
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  LINES = FactText.flatten(File.read(File.join(PROFILE, "objects.dl")), columns: FactText.profile_columns(PROFILE)).lines(chomp: true).freeze
  RULES = File.read(File.join(PROFILE, "rules/objects.dl")).freeze
  SCHEMA = LM::ObjectsTable::SCHEMA

  # An edit of objects.dl: the line from becomes to; a nil from adds to,
  # a nil to deletes from.
  Edit = Data.define(:from, :to)

  # The fact editor. Facts are found by relation and column values and
  # written back by the facts writer, with the columns the loader's schema
  # names, so no case depends on how objects.dl spells a value.
  module Facts
    module_function

    def cells(line) = line[/\A\w+\((.*)\)\.\z/, 1].to_s.scan(/"(?:[^"\\]|\\.)*"|[^,\s]+/)

    # A fact line's columns by name, as written.
    def row(relation, line) = SCHEMA.fetch(relation).keys.zip(cells(line)).to_h

    # A value as the writer writes it in a column of relation.
    def cell(relation, column, value) =
      LM::Profile::Facts.format_value(value, SCHEMA.fetch(relation).fetch(column), "#{relation}.#{column}")

    # The lines of relation whose columns hold where's values.
    def lines(relation, where)
      LINES.select do |line|
        line.start_with?("#{relation}(") &&
          where.all? { |column, value| row(relation, line).fetch(column) == cell(relation, column, value) }
      end
    end

    # The one line of relation whose columns hold where's values.
    def line(relation, where)
      found = lines(relation, where)
      raise "#{relation} #{where}: #{found.size} lines" unless found.one?

      found.first
    end

    def written(relation, row) = "#{relation}(#{row.values.join(', ')})."
  end

  # An edit setting columns of the one fact of relation that where finds.
  def setting(relation, where, **values)
    from = Facts.line(relation, where)
    changed = values.to_h { |column, value| [column, Facts.cell(relation, column, value)] }
    Edit.new(from:, to: Facts.written(relation, Facts.row(relation, from).merge(changed)))
  end

  def deleting(relation, where) =Edit.new(from: Facts.line(relation, where), to: nil)

  # An edit adding a fact of relation, every column given.
  def adding(relation, **values)
    row = SCHEMA.fetch(relation).keys.to_h { [_1, Facts.cell(relation, _1, values.fetch(_1))] }
    Edit.new(from: nil, to: Facts.written(relation, row))
  end

  # Edits deleting every line that names one of ids in any column.
  def dropping(*ids)
    names = ids.map(&:to_s)
    LINES.select { |line| Facts.cells(line).intersect?(names) }.map { Edit.new(from: _1, to: nil) }
  end

  # The citation of fact like, given to fact id as well.
  def citing(id, like:)
    row = Facts.row("cite_line", Facts.line("cite_line", { fact: like }))
    Edit.new(from: nil, to: Facts.written("cite_line", row.merge(fact: Facts.cell("cite_line", :fact, id))))
  end

  # The ids of a dispatch's entries.
  def entries_of(dispatch) = Facts.lines("objects_entry", { dispatch: }).map { Facts.cells(_1).first.to_sym }

  def edited(edits)
    froms = edits.filter_map(&:from)
    raise "two edits of one line" unless froms.uniq == froms

    replaced = edits.select(&:from).to_h { [_1.from, _1.to] }
    missing = replaced.keys - LINES
    raise "edits of no line: #{missing}" unless missing.empty?

    [*LINES.filter_map { replaced.fetch(_1, _1) }, *edits.reject(&:from).map(&:to)].join("\n") << "\n"
  end

  # The error loading the edited facts raises.
  def rejection(*edits)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "objects.dl")
      File.write(path, edited(edits.flatten))
      assert_raises(LM::Datalog::Error) { LM::ObjectsTable.load(PROFILE, objects: path) }.message
    end
  end

  def assert_violates(label, *edits) = assert_match(/constraint #{label} violated/, rejection(*edits))
  def assert_declared(message, *edits) = assert_match(message, rejection(*edits))

  def test_the_table_loads_with_its_vocabularies_in_order
    model = LM::ObjectsTable.load(PROFILE)
    assert_equal %w[representation list_words first_word header_types array_types], model.dispatches
    assert_equal %w[list structure continue end symbol header header_forward body_forward array instance
                    fef leader constant bignum elements], model.kinds
  end

  # The table the loader rebuilds is the extractor's record: the
  # extractor's mapping writes it back as objects.dl, every fact and
  # citation in place. It holds plain values, as the record's JSON text
  # would: the readers compare them with Strings.
  def test_the_extractors_mapping_of_the_loaded_table_writes_objects_dl
    table = LM::ObjectsTable.load(PROFILE).table
    assert_equal File.read(File.join(PROFILE, "objects.dl")), LM::Profile::ObjectsFacts.write(table)
    assert_equal JSON.parse(JSON.generate(table)), table
  end

  def test_a_loaded_model_is_frozen_and_its_class_private
    model = LM::ObjectsTable.load(PROFILE)
    assert Ractor.shareable?(model)
    assert_raises(NameError) { LM::ObjectsTable::Model }
    assert_raises(NoMethodError) { model.with(table: {}) }
  end

  def test_the_editor_writes_back_every_unchanged_fact_as_it_was
    LINES.each do |line|
      relation = line[/\A(\w+)\(/, 1]
      assert_equal line, Facts.written(relation, Facts.row(relation, line)) if SCHEMA.key?(relation)
    end
    assert_equal Facts.line("objects_cell", { id: :objects_symbol_cells_package }),
                 setting("objects_cell", { id: :objects_symbol_cells_package }).to
    assert_equal LINES.join("\n") << "\n", edited([])
  end

  # ---- Declarations standing for the readers' checks ----

  def test_a_size_kind_no_walker_implements_is_rejected =
    assert_declared(/mystery is not a value of objects_kind/,
                    setting("objects_size", { id: :objects_sizes_d_sinf_sinfs }, kind: :mystery))

  def test_an_action_other_than_go_return_or_illegal_is_rejected =
    assert_declared(/jump is not a value of objects_action/,
                    setting("objects_entry", { id: :objects_representation_2 }, action: :jump))

  def test_a_dispatch_wider_than_eight_bits_is_rejected =
    assert_declared(/outside 1\.\.8 \(column bits\)/,
                    setting("objects_dispatch", { source: :objects_representation }, bits: 9))

  def test_two_entries_of_one_value_are_rejected =
    assert_declared(/objects_entry: 2 rows for dispatch=objects_representation, value=2/,
                    setting("objects_entry", { id: :objects_representation_3 }, value: 2))

  def test_array_words_neither_boxed_nor_unboxed_are_rejected =
    assert_declared(/tagged is not a value of objects_word_kind/,
                    setting("objects_array_entry", { entry: :objects_array_types_1 }, words: :tagged))

  def test_an_elements_per_q_past_a_word_of_bits_is_rejected =
    assert_declared(/outside -32\.\.32 \(column elements_per_q\)/,
                    setting("objects_array_entry", { entry: :objects_array_types_1 }, elements_per_q: 33))

  def test_a_symbol_of_no_words_is_rejected =
    assert_declared(/objects_size_words\(.*outside 1\.\.65535 \(column words\)/,
                    setting("objects_size_words", { size: :objects_sizes_d_sinfs_return }, words: 0))

  def test_a_list_of_no_forward_words_is_rejected =
    assert_declared(/objects_size_forward_words\(.*outside 1\.\.65535/,
                    setting("objects_size_forward_words", { size: :objects_sizes_d_sinf_sinfl }, words: 0))

  def test_a_bignum_adding_no_words_is_rejected =
    assert_declared(/objects_size_plus\(.*outside 1\.\.65535/,
                    setting("objects_size_plus", { size: :objects_sizes_d_sinfsh_sinf_big }, words: 0))

  def test_a_word_offset_at_the_header_is_rejected =
    assert_declared(/objects_word\(.*outside 1\.\.65535 \(column word\)/,
                    setting("objects_word", { id: :objects_sizes_d_sinfs_sinfsi_size_word }, word: 0))

  def test_an_empty_field_is_rejected =
    assert_declared(/objects_field\(.*outside 1\.\.32 \(column size\)/,
                    setting("objects_field", { id: :objects_region_lists_number }, size: 0))

  def test_an_empty_number_field_is_rejected =
    assert_declared(/objects_number_field\(.*outside 1\.\.32 \(column size\)/,
                    setting("objects_number_field", { id: :objects_numbers_bignum_header_sign }, size: 0))

  def test_a_negative_number_constant_is_rejected =
    assert_declared(/objects_number_constant\(.*outside 0\.\.4294967295 \(column value\)/,
                    setting("objects_number_constant", { id: :objects_numbers_flonum_exponent_excess }, value: -1))

  def test_an_area_number_past_the_area_numbers_is_rejected =
    assert_declared(/objects_area_table\(.*outside 0\.\.65535 \(column area\)/,
                    setting("objects_area_table", { id: :objects_region_lists_area_table }, area: 65_536))

  def test_strings_packing_more_than_four_characters_are_rejected =
    assert_declared(/objects_strings\(.*outside 1\.\.4 \(column elements_per_q\)/,
                    setting("objects_strings", { id: :objects_strings }, elements_per_q: 5))

  def test_a_table_without_strings_is_rejected =
    assert_declared(/objects_strings: no row \(one\)/, dropping(:objects_strings))

  def test_a_table_without_the_symbol_words_is_rejected =
    assert_declared(/objects_symbol_words: no row \(one\)/, dropping(:objects_symbol_words))

  def test_a_table_without_region_lists_is_rejected =
    assert_declared(/objects_region_lists: no row \(one\)/, deleting("objects_region_lists", {}))

  # ---- Lists and parts ----

  def test_a_gap_in_the_symbol_cells_is_rejected =
    assert_violates("ordinal_dense", setting("objects_cell", { id: :objects_symbol_cells_package }, ordinal: 7))

  def test_region_lists_without_a_key_are_rejected =
    assert_violates("region_key", dropping(:objects_region_lists_fixed_areas))

  def test_a_region_key_holding_another_relation_is_rejected =
    assert_violates("region_part",
                    setting("objects_region_part", { key: :area_table }, part: :objects_region_lists_end_bit),
                    setting("objects_region_part", { key: :end_bit }, part: :objects_region_lists_area_table))

  def test_a_record_with_two_citations_is_rejected =
    assert_violates("cited_once", citing(:objects_strings, like: :objects_symbol_builder))

  def test_a_section_without_its_confirm_is_rejected =
    assert_violates("confirmed", deleting("confirm", { fact: :objects_sizes }))

  def test_a_sub_object_no_key_holds_is_rejected =
    assert_violates("part_joined", adding("objects_word", id: :objects_stray, name: "STRAY", word: 1),
                    citing(:objects_stray, like: :objects_sizes_d_sinfs_sinfsi_size_word))

  def test_a_site_that_is_not_a_label_is_rejected =
    assert_violates("site_kind", setting("source", { id: :objects_region_lists_sites0 }, kind: :dispatch))

  def test_a_dispatch_that_is_not_a_dispatch_table_is_rejected =
    assert_violates("dispatch_kind", setting("source", { id: :objects_representation }, kind: :label))

  # ---- Fields and names ----

  def test_an_end_bit_of_two_bits_is_rejected =
    assert_violates("end_bit_width", setting("objects_field", { id: :objects_region_lists_end_bit }, size: 2))

  def test_a_field_past_the_word_is_rejected =
    assert_violates("field_in_word", setting("objects_field", { id: :objects_region_lists_number }, position: 8))

  def test_a_number_field_past_the_word_is_rejected =
    assert_violates("number_field_in_word",
                    setting("objects_number_field", { id: :objects_numbers_bignum_header_length }, position: 20))

  def test_a_number_name_too_long_for_a_macro_is_rejected =
    assert_violates("c_name_length",
                    setting("objects_number_constant", { id: :objects_numbers_flonum_exponent_excess }, name: "X" * 65))

  def test_a_number_name_with_a_byte_no_macro_takes_is_rejected =
    assert_violates("c_name_byte", setting("objects_number_constant", { id: :objects_numbers_flonum_exponent_excess },
                                           name: "FLONUM-EXPONENT-EXCESS); int x = (1"))

  # ---- Dispatches ----

  def test_a_table_without_a_dispatch_is_rejected =
    assert_violates("dispatch_held", dropping(:objects_list_words, *entries_of(:objects_list_words)))

  def test_an_entry_past_its_dispatch_width_is_rejected =
    assert_violates("entry_range", setting("objects_entry", { id: :objects_representation_3 }, value: 4))

  def test_a_dispatch_missing_an_entry_is_rejected =
    assert_violates("entry_count", dropping(:objects_representation_3))

  def test_two_entries_of_one_name_in_a_dispatch_are_rejected =
    assert_violates("entry_name", setting("objects_entry_name", { entry: :objects_representation_1 },
                                          name: "%REGION-REPRESENTATION-TYPE-LIST"))

  def test_a_go_entry_without_a_target_is_rejected =
    assert_violates("go_target", deleting("objects_entry_target", { entry: :objects_representation_0 }))

  def test_a_return_entry_with_a_target_is_rejected =
    assert_violates("target_go", adding("objects_entry_target", entry: :objects_list_words_1, target: "SINFL0"))

  def test_an_illegal_entry_executing_the_next_instruction_is_rejected =
    assert_violates("next_legal", adding("objects_executes_next", entry: :objects_representation_2))

  # ---- Size entries ----

  def test_a_legal_entry_reaching_no_size_entry_is_rejected =
    assert_violates("entry_sized", setting("objects_entry", { id: :objects_representation_2 }, action: :return))

  def test_a_size_entry_no_entry_reaches_is_rejected =
    assert_violates("size_reached", setting("objects_entry_target", { entry: :objects_representation_1 },
                                            target: "SINFL"))

  def test_a_size_entry_of_another_dispatchs_kind_is_rejected =
    assert_violates("size_section", setting("objects_size", { id: :objects_sizes_d_sinf_sinfs }, kind: :header))

  def test_two_size_entries_for_one_target_are_rejected =
    assert_violates("size_target_unique",
                    setting("objects_size_target", { size: :objects_sizes_d_sinfsa_sinfsa_2b }, target: "SINFSA-1B"))

  def test_two_size_entries_for_one_return_are_rejected =
    assert_violates("size_return_unique", deleting("objects_size_target", { size: :objects_sizes_d_sinfs_sinfsh }))

  def test_two_size_entries_of_a_kind_read_once_are_rejected =
    assert_violates("single_kind", setting("objects_size", { id: :objects_sizes_d_sinfsh_sinf_brat }, kind: :bignum))

  def test_a_value_of_another_kind_is_rejected =
    assert_violates("size_value", adding("objects_size_plus", size: :objects_sizes_d_sinf_sinfl, words: 1))

  def test_a_kind_without_a_value_it_needs_is_rejected =
    assert_violates("size_needs", deleting("objects_size_plus", { size: :objects_sizes_d_sinfsh_sinf_big }))

  def test_a_constant_without_words_is_rejected =
    assert_violates("constant_words", deleting("objects_size_boxed", { size: :objects_sizes_d_sinfsh_sinf_brat }))

  def test_a_constant_of_no_words_is_rejected =
    assert_violates("constant_range", setting("objects_size_boxed", { size: :objects_sizes_d_sinfsh_sinf_brat }, words: 0))

  def test_a_constant_past_the_word_count_is_rejected =
    assert_violates("constant_total", adding("objects_size_unboxed", size: :objects_sizes_d_sinfsh_sinf_brat,
                                                                     words: 65_535))

  def test_a_size_part_of_another_relation_is_rejected =
    assert_violates("size_part",
                    setting("objects_size_part", { size: :objects_sizes_d_sinfsh_sinf_fef, key: :length_word },
                            part: :objects_sizes_d_sinfsh_sinf_fef_pc_field),
                    setting("objects_size_part", { size: :objects_sizes_d_sinfsh_sinf_fef, key: :pc_field },
                            part: :objects_sizes_d_sinfsh_sinf_fef_length_word))

  # ---- Array types ----

  def test_a_legal_array_type_without_its_packing_is_rejected =
    assert_violates("array_needed", deleting("objects_array_entry", { entry: :objects_array_types_1 }))

  def test_an_illegal_array_type_with_a_packing_is_rejected =
    assert_violates("array_legal", adding("objects_array_entry", entry: :objects_array_types_0, words: :boxed,
                                                                 elements_per_q: 1))

  def test_a_packing_outside_the_array_types_is_rejected =
    assert_violates("array_section", adding("objects_array_entry", entry: :objects_header_types_1, words: :boxed,
                                                                   elements_per_q: 1))

  def test_an_array_type_packing_nothing_is_rejected =
    assert_violates("array_count", setting("objects_array_entry", { entry: :objects_array_types_1 }, elements_per_q: 0))

  # ART-8B (array type 4) shares its size entry with ART-STRING (9).
  def test_array_types_of_one_target_packing_differently_are_rejected =
    assert_violates("array_target_count",
                    setting("objects_array_entry", { entry: :objects_array_types_4 }, elements_per_q: 2))

  def test_array_types_of_one_target_boxed_differently_are_rejected =
    assert_violates("array_target_words", setting("objects_array_entry", { entry: :objects_array_types_4 }, words: :boxed))

  # ---- Symbol and strings ----

  def test_symbol_words_other_than_the_size_rules_are_rejected =
    assert_violates("symbol_words", setting("objects_symbol_words", { id: :objects_symbol_words }, words: 6))

  def test_a_symbol_without_a_print_name_is_rejected =
    assert_violates("print_name", setting("objects_cell", { id: :objects_symbol_cells_print_name }, name: :pname))

  def test_a_cell_past_the_symbol_is_rejected =
    assert_violates("cell_word", setting("objects_cell", { id: :objects_symbol_cells_package }, word: 5))

  def test_strings_of_no_array_type_are_rejected =
    assert_violates("string_type", setting("objects_strings", { id: :objects_strings }, array_type: "ART-NOTHING"))

  # ART-STRING (array type 9) and ART-8B (4) share a target, so a change
  # of the string packing changes both.
  def two_bytes_a_word = [setting("objects_array_entry", { entry: :objects_array_types_9 }, elements_per_q: 2),
                          setting("objects_array_entry", { entry: :objects_array_types_4 }, elements_per_q: 2)]

  def test_strings_packing_other_than_bytes_are_rejected =
    assert_violates("string_packing", setting("objects_strings", { id: :objects_strings }, elements_per_q: 2),
                    two_bytes_a_word)

  def test_strings_packing_other_than_their_array_type_are_rejected =
    assert_violates("string_count", two_bytes_a_word)

  # ---- Coverage ----

  def test_every_constraint_has_exactly_one_case
    labels = RULES.scan(/^(\w+) ::/).flatten.sort
    cases = File.read(__FILE__).scan(/assert_violates\("(\w+)"/).flatten.sort
    assert_equal labels, cases.uniq, "a constraint without a case, or a case of no constraint"
    assert_equal cases.uniq, cases, "a constraint with two cases"
  end
end
