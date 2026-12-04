# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/fef"
require_relative "../../tools/lib/lm/profile/fef_facts"
require_relative "fact_editor"

# The checks Datalog makes of the fef table: each constraint of
# rules/fef.dl, and each declaration that holds a check the generator
# relies on, has a broken copy of fef.dl that draws it (docs/profile-datalog.md section 7). The cases edit facts by relation
# and column (FactEditor). The shared metadata constraints have theirs in
# test_device_rules.rb and test_metadata_rules.rb.
class TestFefRules < Minitest::Test
  include FactEditor
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TEXT = File.read(File.join(PROFILE, "fef.dl")).freeze
  RULES = File.read(File.join(PROFILE, "rules/fef.dl")).freeze
  LINES = FactEditor.parse(TEXT, schema: LM::Fef::SCHEMA)

  # The ADL dispatch's first table, on %%FEF-ARG-SYNTAX, its field's width,
  # and one of the two tables on %%FEF-INIT-OPTION, narrower than its field.
  SYNTAX_TABLE = :fef_adl_dispatch_tables0
  NARROW_TABLE = :fef_adl_dispatch_tables1
  # The first header-type dispatch of the fast-FEF evidence.
  HEADER_DISPATCH = :fef_fast_fef_header_type_dispatches0

  def test_the_table_loads
    assert_equal 6, LM::Fef.load(PROFILE).table.dig("header_length", "words")
  end

  # The table the loader rebuilds is the extractor's record: the
  # extractor's mapping writes it back as fef.dl, byte for byte. The table
  # holds plain values, as the record's JSON text would.
  def test_the_extractors_mapping_of_the_loaded_table_writes_fef_dl
    table = LM::Fef.load(PROFILE).table
    assert_equal TEXT, LM::Profile::FefFacts.write(table)
    assert_equal JSON.parse(JSON.generate(table)), table
  end

  # A loaded model is deeply frozen and built only through load;
  # symbolized_table gives the generators an unfrozen copy.
  def test_a_loaded_model_is_frozen_and_its_class_private
    model = LM::Fef.load(PROFILE)
    assert Ractor.shareable?(model)
    assert_raises(NameError) { LM::Fef::Model }
    assert_raises(NoMethodError) { model.with(table: {}) }
    refute_predicate model.symbolized_table.dig(:limit_pc, :rule), :frozen?
  end

  # Shapes the release does not produce, as the extractor would write them,
  # pass the rules and come back as written: a compiler mention of the name
  # field, a call-microcode header-type read before the first label, and
  # walkers that disagree.
  def test_the_optional_shapes_are_written_and_rebuilt
    table = JSON.parse(JSON.generate(LM::Fef.load(PROFILE).table))
    describe = table.dig("adl_entry_words", "derived_from", 1)
    table["adl_entry_words"].merge!("status" => "unverified", "conflicts_with" => [
                                      { "name" => describe.fetch("name"), "options" => %w[FEF-INI-PNTR],
                                        "line" => describe.dig("citation", "line") }
                                    ])
    table.dig("adl_entry_words", "name_word")["compiler_mentions"] = [describe.fetch("citation")]
    table["fast_fef"].merge!("status" => "unverified", "use" => "unknown",
                             "call_microcode_header_type_reads" => [
                               { "name" => table.dig("fast_fef", "field"), "label" => nil,
                                 "citation" => table.dig("microcode_references", "entries", 0, "citation") }
                             ])
    Dir.mktmpdir do |dir|
      path = File.join(dir, "fef.dl")
      File.write(path, LM::Profile::FefFacts.write(table))
      assert_equal table, LM::Fef.load(PROFILE, fef: path).table
    end
  end

  def test_the_editor_writes_every_fact_back_as_it_reads
    assert_equal TEXT, FactEditor.write(LINES, schema: LM::Fef::SCHEMA)
  end

  def test_the_editor_reads_back_every_escape_it_writes
    rule = %(a "quoted" \\ rule,\ton\nlines\r)
    text = edited(set("fef_limit_pc", {}, rule:))
    lines = FactEditor.parse(text, schema: LM::Fef::SCHEMA)
    assert_equal rule, lines.find { _1.is_a?(FactEditor::Fact) && _1.relation == "fef_limit_pc" }.values.fetch(:rule)
    assert_equal text, FactEditor.write(lines, schema: LM::Fef::SCHEMA)
  end

  # ---- Headers and evidence ----

  def test_a_code_list_whose_header_is_no_list_is_rejected =
    assert_violates("code_section_header", set("source", { id: :fef_adl_arg_syntax }, kind: :name))

  def test_a_field_list_whose_header_is_no_list_is_rejected =
    assert_violates("field_section_header", set("source", { id: :fef_header_fields }, kind: :name))

  def test_a_dispatch_table_whose_header_is_no_dispatch_is_rejected =
    assert_violates("dispatch_header", set("source", { id: SYNTAX_TABLE }, kind: :name))

  def test_a_header_type_dispatch_whose_header_is_no_dispatch_is_rejected =
    assert_violates("header_dispatch_header", set("source", { id: HEADER_DISPATCH }, kind: :name))

  def test_a_dispatch_from_something_other_than_a_label_is_rejected =
    assert_violates("dispatched_at_label", set("source", { id: :"#{SYNTAX_TABLE}_dispatched_at0" }, kind: :name))

  def test_a_default_on_a_fef_fact_is_rejected =
    assert_violates("no_default", add("default", fact: :fef_start_pc, text: "a guess"))

  def test_an_oracle_only_fef_fact_is_rejected =
    assert_violates("no_oracle_only", set("status", { fact: :fef_start_pc }, status: :oracle_only))

  # ---- Lists and enumerations ----

  def test_a_list_not_numbered_from_zero_is_rejected =
    assert_violates("ordinal_dense", drop("fef_header_length_name", { ordinal: 0 }))

  def test_a_code_off_the_assignment_is_rejected =
    assert_violates("code_assigned", set("fef_assignment", { section: :fef_adl_arg_syntax }, init: 1))

  def test_a_value_not_the_code_in_place_is_rejected =
    assert_violates("code_in_place", set("fef_code", { section: :fef_adl_arg_syntax, ordinal: 1 }, value: :succ.to_proc))

  def test_header_words_shifted_are_rejected =
    assert_violates("header_words_shift", set("fef_assignment", { section: :fef_header_words }, shift: 1))

  def test_header_words_from_one_are_rejected =
    assert_violates("header_words_init", set("fef_assignment", { section: :fef_header_words }, init: 1))

  def test_header_words_by_two_are_rejected =
    assert_violates("header_words_step", set("fef_assignment", { section: :fef_header_words }, delta: 2))

  def test_a_header_length_past_the_last_word_is_rejected =
    assert_violates("header_length_last", set("fef_header_length", {}, words: :succ.to_proc))

  def test_a_header_length_short_of_the_last_word_is_rejected =
    assert_violates("header_length_beyond", set("fef_header_length", {}, words: :pred.to_proc))

  def test_an_adl_list_without_its_field_is_rejected =
    assert_violates("adl_list_field", drop("fef_list_field", { section: :fef_adl_specialness }))

  def test_an_adl_list_on_another_field_is_rejected =
    assert_violates("list_field_name", set("fef_list_field", { section: :fef_adl_specialness }, field: "%%FEF-FUNCTIONAL"))

  def test_an_adl_list_on_an_undefined_field_is_rejected
    assert_violates("list_field_defined", set("fef_list_field", { section: :fef_adl_specialness }, field: "%%FEF-NOWHERE"),
                    set("source", { id: :fef_adl_specialness }, name: "FEF-NOWHERE"))
  end

  def test_a_code_wider_than_its_field_is_rejected
    assert_violates("code_fits", set("fef_assignment", { section: :fef_adl_name_present }, init: 1),
                    set("fef_code", { section: :fef_adl_name_present }, code: :succ.to_proc))
  end

  def test_an_adl_list_shifted_off_its_field_is_rejected =
    assert_violates("shift_off_field", set("fef_assignment", { section: :fef_adl_arg_syntax }, shift: :succ.to_proc))

  def test_an_unverified_adl_list_on_its_field_is_rejected =
    assert_violates("shift_on_field", *unverified(:fef_adl_arg_syntax))

  def test_an_unverified_adl_list_naming_no_conflict_is_rejected
    assert_violates("shift_conflict", set("fef_assignment", { section: :fef_adl_arg_syntax }, shift: :succ.to_proc),
                    *unverified(:fef_adl_arg_syntax))
  end

  # ---- Constants ----

  def test_a_constant_outside_the_field_lists_is_rejected =
    assert_violates("constant_list", set("fef_constant", { name: "%%FEFH-PC" }, list: :fef_start_pc))

  def test_a_field_defined_in_two_lists_is_rejected
    count = fact_lines.count { selects?(_1, "fef_constant", { list: :fef_adl_fields }) }
    assert_violates("field_once", copy("fef_constant", { name: "%%FEFH-PC" }, id: :fef_adl_fields_again,
                                                                             list: :fef_adl_fields, ordinal: count),
                    copy("fef_byte", { constant: constant_id("%%FEFH-PC") }, constant: :fef_adl_fields_again))
  end

  def test_a_byte_on_a_mask_is_rejected =
    assert_violates("byte_named", add("fef_byte", constant: constant_id("%FEFH-PC"), position: 0, size: 15))

  def test_a_byte_specifier_without_its_byte_is_rejected =
    assert_violates("byte_needed", drop("fef_byte", { constant: constant_id("%%FEFH-PC") }))

  def test_a_byte_specifier_not_its_position_and_size_is_rejected =
    assert_violates("byte_value", set("fef_constant", { name: "%%FEFH-PC" }, value: :succ.to_proc))

  def test_a_byte_past_the_word_is_rejected
    assert_violates("byte_fits", set("fef_byte", { constant: constant_id("%%FEFH-PC") }, position: 20),
                    set("fef_constant", { name: "%%FEFH-PC" }, value: 20 * 64 + 15))
  end

  def test_a_mask_naming_another_field_is_rejected =
    assert_violates("mask_named", set("fef_mask_of", { constant: constant_id("%FEFH-PC") }, field: "%%FEFH-NO-ADL"))

  def test_a_mask_of_a_field_its_list_lacks_is_rejected
    assert_violates("mask_field", set("fef_constant", { name: "%FEFH-PC" }, name: "%FEFH-NOWHERE"),
                    set("fef_mask_of", { constant: constant_id("%FEFH-PC") }, field: "%%FEFH-NOWHERE"))
  end

  def test_a_mask_not_its_fields_bits_is_rejected =
    assert_violates("mask_value", set("fef_constant", { name: "%FEFH-PC" }, value: 1))

  def test_a_mask_naming_no_field_and_no_conflict_is_rejected =
    assert_violates("mask_conflict", drop("fef_mask_of", { constant: constant_id("%FEFH-PC") }))

  def test_an_unverified_mask_that_is_its_fields_bits_is_rejected =
    assert_violates("mask_unverified", *unverified(constant_id("%FEFH-PC")))

  def test_a_plain_value_that_is_no_mask_is_rejected
    assert_violates("plain_value", set("fef_constant", { name: "%FEFH-PC" }, name: "%FEFH-OTHER"),
                    drop("fef_mask_of", { constant: constant_id("%FEFH-PC") }))
  end

  # ---- Named parts ----

  def test_a_fast_option_in_another_header_word_is_rejected =
    assert_violates("anchored", set("fef_fast_option", {}, word: 2, word_name: "%FEFHI-FCTN-NAME"))

  def test_a_header_word_of_another_index_is_rejected =
    assert_violates("located_word", set("fef_accessor", { name: "FEF-LENGTH" }, word: :succ.to_proc))

  def test_a_field_its_accessor_does_not_read_is_rejected =
    assert_violates("read_by_accessor", set("fef_start_pc", {}, word: 4, word_name: "%FEFHI-SV-BITMAP",
                                                                  field: "%%FEFHI-SVM-BITS"))

  def test_a_role_missing_one_of_its_names_is_rejected =
    assert_violates("anchor_stated", drop("fef_header_length_name", { ordinal: 1 }))

  def test_a_header_length_without_its_names_is_rejected =
    assert_rejected(/constraint anchor_stated violated/, drop("fef_header_length_name", {}))

  # Each fact column that holds a name the extractor looks up. These and
  # the loop below use assert_match: each constraint has its one
  # assert_violates case above.
  NAMED = [["source", { id: :fef_header_fields, kind: :list }, :name],
           ["source", { id: :fef_adl_arg_syntax, kind: :list }, :name], ["fef_accessor_form", {}, :form],
           ["fef_header_length_name", { ordinal: 0 }, :name], ["fef_start_pc", {}, :in_words_field],
           ["fef_instruction_fetch", {}, :function], ["fef_limit_pc", {}, :function],
           ["fef_fast_option", {}, :word_name], ["fef_fast_option", {}, :flag], ["fef_adl_location", {}, :word_name],
           ["fef_adl_bound", { bound: :origin }, :name], ["fef_adl_bound", { bound: :length }, :name],
           ["fef_name_word", {}, :field], ["fef_init_word", {}, :field], ["fef_init_word", {}, :syntax_field],
           ["fef_boxed_layout", {}, :function], ["fef_fast_fef", {}, :field]].freeze

  def test_every_name_the_extractor_looks_up_is_held_to_it
    NAMED.each do |relation, match, column|
      assert_match(/constraint anchored violated/, rejection(set(relation, match, column => "%%FEF-ELSEWHERE")),
                   "#{relation}.#{column}")
    end
  end

  def test_every_located_header_word_and_field_is_checked
    %w[fef_accessor fef_start_pc fef_limit_length fef_fast_option].each do |relation|
      assert_match(/constraint located_word violated/, rejection(set(relation, {}, word: :succ.to_proc)), relation)
    end
    assert_rejected(/constraint read_by_accessor violated/, set("fef_limit_length", {}, field: "%%FEFH-PC"))
  end

  # ---- Header words, accessors and PCs ----

  def test_an_accessor_at_another_position_is_rejected =
    assert_violates("accessor_position", set("fef_accessor_byte", { accessor: accessor_id("FEF-INITIAL-PC") }, position: 1))

  def test_an_accessor_of_another_size_is_rejected =
    assert_violates("accessor_size", set("fef_accessor_byte", { accessor: accessor_id("FEF-INITIAL-PC") }, size: 14))

  def test_an_accessor_without_a_byte_that_is_not_unverified_is_rejected
    origin = accessor_id("FEF-ADL-ORIGIN")
    assert_violates("accessor_undefined", drop("status", { fact: origin }), drop("confirm", { fact: origin }))
  end

  def test_an_accessor_of_a_defined_field_without_its_byte_is_rejected =
    assert_violates("accessor_defined", drop("fef_accessor_byte", { accessor: accessor_id("FEF-INITIAL-PC") }))

  def test_an_accessor_past_the_word_is_rejected =
    assert_violates("accessor_fits", set("fef_accessor_byte", { accessor: accessor_id("FEF-LENGTH") }, position: 31))

  def test_an_unverified_accessor_with_a_byte_is_rejected =
    assert_violates("accessor_unverified", *unverified(accessor_id("FEF-INITIAL-PC")))

  def test_a_start_pc_not_its_fields_byte_is_rejected =
    assert_violates("start_field", set("fef_start_pc", {}, size: :pred.to_proc))

  def test_a_start_pc_in_words_not_the_start_field_less_its_low_bit_is_rejected
    in_words = constant_id("%%FEFH-PC-IN-WORDS")
    assert_violates("start_in_words_byte", set("fef_byte", { constant: in_words }, size: :pred.to_proc),
                    set("fef_constant", { id: in_words }, value: :pred.to_proc))
  end

  def test_a_start_pc_in_words_on_an_undefined_field_is_rejected =
    assert_violates("start_in_words", set("fef_start_pc", {}, in_words_field: "%%FEFH-NOWHERE"))

  def test_an_even_half_above_bit_zero_is_rejected =
    assert_violates("fetch_even", set("fef_fetch_half", { half: :even_pc }, position: 1))

  def test_an_odd_half_not_above_the_even_half_is_rejected =
    assert_violates("fetch_odd", set("fef_fetch_half", { half: :odd_pc }, position: 15))

  def test_four_halfwords_to_a_word_are_rejected =
    assert_violates("fetch_halves", set("fef_instruction_fetch", {}, halfwords_per_word: 4))

  def test_halves_that_are_not_the_word_are_rejected =
    assert_violates("fetch_word", set("fef_instruction_fetch", {}, halfwords_per_word: 4))

  def test_a_limit_pc_counting_other_halfwords_is_rejected =
    assert_violates("limit_halfwords", set("fef_limit_pc", {}, halfwords_per_word: 4))

  def test_a_limit_length_accessor_without_a_byte_is_rejected =
    assert_violates("limit_accessor_byte", drop("fef_accessor_byte", { accessor: accessor_id("FEF-LENGTH") }))

  def test_a_fast_option_in_another_format_is_rejected =
    assert_violates("fast_option_format", set("fef_fast_option", {}, format: "OTHER-ARG-DESC-INFO"))

  def test_a_fast_option_flag_that_is_no_field_is_rejected =
    assert_violates("fast_option_flag", set("fef_fast_option", {}, flag: "%%FEFH-FAST"))

  # ---- The ADL ----

  def test_an_adl_in_no_header_word_is_rejected =
    assert_violates("adl_word", set("fef_adl_location", {}, word_name: "%FEFHI-NOWHERE"))

  def test_an_adl_bound_not_its_fields_byte_is_rejected =
    assert_violates("adl_bound_field", set("fef_adl_bound", { bound: :origin }, size: :pred.to_proc))

  def test_an_adl_origin_in_entries_is_rejected =
    assert_violates("adl_origin_unit", set("fef_adl_bound", { bound: :origin }, unit: "entries"))

  def test_an_adl_length_in_words_is_rejected =
    assert_violates("adl_length_unit", set("fef_adl_bound", { bound: :length }, unit: "words"))

  def test_a_name_word_code_not_its_lists_is_rejected =
    assert_violates("name_word_value", set("fef_name_word", {}, code: :pred.to_proc))

  def test_an_init_word_on_no_list_field_is_rejected =
    assert_violates("init_field", set("fef_init_word", {}, field: "%%FEF-NOWHERE"))

  def test_an_init_syntax_on_no_list_field_is_rejected =
    assert_violates("init_syntax_field", set("fef_init_word", {}, syntax_field: "%%FEF-NOWHERE"))

  def test_an_init_syntax_code_not_its_lists_is_rejected =
    assert_violates("init_syntax_code", set("fef_init_syntax", { ordinal: 0 }, code: :pred.to_proc))

  def test_an_init_option_code_not_its_lists_is_rejected =
    assert_violates("init_option_code", set("fef_init_option", { ordinal: 0 }, code: :pred.to_proc))

  def test_an_init_word_without_syntaxes_is_rejected =
    assert_violates("init_syntaxes", *drop_facts("fef_init_syntax", {}))

  def test_an_init_word_without_options_is_rejected =
    assert_violates("init_options", drop("fef_init_option", {}), drop("fef_init_option_holds", {}))

  def test_an_init_syntax_a_witness_does_not_name_is_rejected
    assert_violates("init_syntax_witnessed",
                    set("fef_init_syntax", { name: "FEF-ARG-OPT" }, name: "FEF-ARG-REQ", code: :pred.to_proc))
  end

  def test_a_witness_without_its_syntax_list_is_rejected =
    assert_violates("init_witness", drop("fef_source_syntax", { source: witness("LAP-ARGP") }))

  def test_a_syntax_list_of_another_source_is_rejected
    other = value_at("derived_from", { fact: :fef_adl_entry_words }, :source)
    assert_violates("init_witness_known", add("fef_source_syntax", source: other, ordinal: 0, syntax: "FEF-ARG-OPT"))
  end

  def test_a_witness_syntax_of_no_known_name_is_rejected
    assert_violates("init_witness_syntax",
                    set("fef_source_syntax", { source: witness("LAP-ARGP"), syntax: "FEF-ARG-AUX" }, syntax: "FEF-ARG-AUXX"))
  end

  def test_a_syntax_every_witness_names_left_out_is_rejected =
    assert_violates("init_syntax_selected", *drop_facts("fef_init_syntax", { name: "FEF-ARG-AUX" }))

  def test_unverified_entry_words_naming_no_conflict_are_rejected =
    assert_violates("entry_words_conflict", set("status", { fact: :fef_adl_entry_words }, status: :unverified))

  def test_entry_words_in_conflict_that_are_not_unverified_are_rejected
    assert_violates("entry_words_settled",
                    add("conflicts_with", fact: :fef_adl_entry_words, other: :"#{NARROW_TABLE}_conflict0"))
  end

  def test_a_dispatch_table_dispatched_from_nowhere_is_rejected =
    assert_violates("dispatch_sites", drop("fef_dispatched_at", { table: SYNTAX_TABLE }))

  def test_a_dispatch_on_no_list_field_is_rejected =
    assert_violates("dispatch_field", set("fef_dispatch_table", { table: SYNTAX_TABLE }, field: "%%FEFH-PC"))

  def test_a_dispatch_wider_than_its_field_is_rejected =
    assert_violates("dispatch_wide", set("fef_dispatch_table", { table: SYNTAX_TABLE }, bits: :succ.to_proc))

  def test_a_narrow_dispatch_that_is_not_unverified_is_rejected
    assert_violates("dispatch_narrow", drop("status", { fact: NARROW_TABLE }), drop("confirm", { fact: NARROW_TABLE }))
  end

  def test_an_unverified_dispatch_of_its_fields_width_is_rejected =
    assert_violates("dispatch_full", *unverified(SYNTAX_TABLE))

  def test_an_unverified_dispatch_naming_no_conflict_is_rejected =
    assert_violates("dispatch_conflict", drop("conflicts_with", { fact: NARROW_TABLE }))

  def test_a_dispatch_flag_as_a_handler_is_rejected =
    assert_violates("handler_flag", set("fef_dispatch_entry", { id: :"#{SYNTAX_TABLE}_entries0" }, handler: "P-BIT"))

  def test_a_dispatch_missing_a_flag_is_rejected
    assert_violates("dispatch_flags", drop("fef_dispatch_flag", { flag: "INHIBIT-XCT-NEXT-BIT" }),
                    drop("fef_dispatch_default", { flag: "INHIBIT-XCT-NEXT-BIT" }))
  end

  def test_a_dispatch_flag_of_no_known_name_is_rejected
    count = fact_lines.count { selects?(_1, "fef_dispatch_flag", {}) }
    assert_rejected(/"Q-BIT" is not a value of fef_flag_name/,
                    add("fef_dispatch_flag", adl_dispatch: :fef_adl_dispatch, ordinal: count, flag: "Q-BIT"))
  end

  def test_dispatch_entries_out_of_order_are_rejected
    assert_violates("entry_in_order", set("fef_dispatch_entry", { table: SYNTAX_TABLE, ordinal: 0 }, value: 1),
                    set("fef_dispatch_entry", { table: SYNTAX_TABLE, ordinal: 1 }, value: 0))
  end

  def test_a_dispatch_entry_past_its_bits_is_rejected
    last = value_at("fef_dispatch_table", { table: SYNTAX_TABLE }, :bits).then { (1 << _1) - 1 }
    assert_violates("entry_range", set("fef_dispatch_entry", { table: SYNTAX_TABLE, ordinal: last }, value: last + 1))
  end

  def test_a_dispatch_missing_its_last_entry_is_rejected
    last = value_at("fef_dispatch_table", { table: SYNTAX_TABLE }, :bits).then { (1 << _1) - 1 }
    assert_violates("entry_count", *drop_entry(value_at("fef_dispatch_entry", { table: SYNTAX_TABLE, ordinal: last }, :id)))
  end

  def test_a_dispatch_missing_a_value_of_its_field_is_rejected
    count = fact_lines.count { selects?(_1, "fef_code", { section: :fef_adl_init_options }) }
    assert_violates("dispatch_covers", add("fef_code", id: :fef_adl_init_options_more, section: :fef_adl_init_options,
                                                       ordinal: count, name: "FEF-INI-MORE", code: count, value: count))
  end

  def test_a_dispatch_value_misnamed_is_rejected =
    assert_violates("value_name", set("fef_dispatch_value_name", { entry: :"#{SYNTAX_TABLE}_entries0" }, name: "FEF-ARG-OPT"))

  def test_a_dispatch_value_unnamed_is_rejected =
    assert_violates("value_name_needed", drop("fef_dispatch_value_name", { entry: :"#{SYNTAX_TABLE}_entries0" }))

  def test_an_entry_flag_the_dispatch_does_not_list_is_rejected =
    assert_violates("entry_flag_known", set("fef_dispatch_entry_flag", { flag: "P-BIT" }, flag: "Q-BIT"))

  def test_a_default_flag_the_dispatch_does_not_list_is_rejected =
    assert_violates("default_flag_known", set("fef_dispatch_default", { table: NARROW_TABLE }, flag: "Q-BIT"))

  # ---- The boxed layout ----

  def test_a_boxed_layout_without_parts_is_rejected =
    assert_violates("boxed_parts", drop("fef_boxed_part_words", {}), *drop_facts("fef_boxed_part", {}))

  def test_a_boxed_layout_not_ending_in_the_code_is_rejected =
    assert_violates("boxed_code_last", set("fef_boxed_part", { part: "instructions" }, part: "constants"))

  def test_a_boxed_layout_ending_in_conditional_code_is_rejected =
    assert_violates("boxed_code_always", set("fef_boxed_part", { part: "instructions" }, conditional: :true))

  def test_a_boxed_part_the_compiler_does_not_place_is_rejected =
    assert_violates("boxed_known", set("fef_boxed_part", { part: "adl" }, pseudo_op: "OTHER-PSEUDO-OP"))

  def test_a_boxed_layout_missing_a_known_part_is_rejected =
    assert_violates("boxed_complete", *drop_facts("fef_boxed_part", { part: "adl" }))

  # ---- Fast FEFs ----

  def test_no_fast_types_is_rejected =
    assert_violates("fast_types", *drop_facts("fef_fast_type", {}))

  def test_a_fast_type_not_named_fast_fef_is_rejected =
    assert_violates("fast_type_name", set("fef_fast_type", { ordinal: 0 }, name: "%HEADER-TYPE-SLOW-FEF"))

  def test_a_header_dispatch_missing_a_fast_type_is_rejected =
    assert_violates("fast_dispatch_codes", set("fef_header_dispatch_entry", { table: HEADER_DISPATCH, ordinal: 0 }, value: 20))

  def test_a_header_dispatch_entry_for_another_type_is_rejected
    count = fact_lines.count { selects?(_1, "fef_header_dispatch_entry", { table: HEADER_DISPATCH }) }
    assert_violates("fast_dispatch_types",
                    add("fef_header_dispatch_entry", id: :fef_header_dispatch_more, table: HEADER_DISPATCH,
                                                     ordinal: count, value: 20),
                    add("fef_header_dispatch_item", entry: :fef_header_dispatch_more, ordinal: 0, item: "ILLOP"))
  end

  def test_a_header_dispatch_entry_without_items_is_rejected
    count = fact_lines.count { selects?(_1, "fef_header_dispatch_entry", { table: HEADER_DISPATCH }) }
    assert_violates("fast_entry_items",
                    add("fef_header_dispatch_entry", id: :fef_header_dispatch_more, table: HEADER_DISPATCH,
                                                     ordinal: count, value: 20))
  end

  def test_a_header_type_read_of_another_field_is_rejected =
    assert_violates("fast_reads_field", header_type_read("%%Q-DATA-TYPE"))

  def test_unused_fast_types_that_are_not_derived_are_rejected =
    assert_violates("fast_none_derived", set("status", { fact: :fef_fast_fef }, status: :unverified))

  def test_fast_types_of_unknown_use_that_are_not_unverified_are_rejected =
    assert_violates("fast_unknown_unverified", set("fef_fast_fef", {}, use: :unknown))

  def test_unused_fast_types_without_the_storage_dispatches_are_rejected =
    assert_violates("fast_none_dispatched", set("source", { id: HEADER_DISPATCH }, name: "D-OTHER"))

  def test_unused_fast_types_without_the_compilers_header_types_are_rejected =
    assert_violates("fast_none_compiled", drop("fef_compiler_header_type", {}))

  def test_unused_fast_types_dispatched_past_illop_are_rejected =
    assert_violates("fast_none_illop", set("fef_header_dispatch_item", { item: "ILLOP" }, item: "POPJ"))

  def test_unused_fast_types_the_call_microcode_reads_are_rejected =
    assert_violates("fast_none_reads", header_type_read(value_at("fef_fast_fef", {}, :field)))

  def test_unused_fast_types_the_compiler_emits_are_rejected
    type = value_at("fef_compiler_header_type", { ordinal: 0 }, :type)
    assert_violates("fast_none_emitted", set("source", { id: type }, name: "%HEADER-TYPE-FAST-FEF"))
  end

  # ---- Microcode references ----

  def test_a_reference_to_a_header_length_name_is_accepted
    edit = set("fef_reference", { list: :microcode_references, ordinal: 0 }, name: "IFEFOFF")
    Dir.mktmpdir do |dir|
      path = File.join(dir, "fef.dl")
      File.write(path, edited(edit))
      assert_equal 6, LM::Fef.load(PROFILE, fef: path).table.dig("header_length", "words")
    end
  end

  def test_a_reference_to_a_name_the_table_does_not_define_is_rejected =
    assert_violates("reference_defined", set("fef_reference", { list: :microcode_references, ordinal: 0 }, name: "%%NOWHERE"))

  # ---- Declarations that hold what the generator relies on ----

  def test_a_missing_section_is_rejected =
    assert_rejected(/fef_limit_length: no row \(one\)/, drop("fef_limit_length", {}))

  def test_a_header_word_index_listed_twice_is_rejected
    assert_rejected(/fef_code: 2 rows for section=fef_header_words, code=0 /,
                    set("fef_code", { section: :fef_header_words, ordinal: 1 }, code: 0))
  end

  # The generator's bit set of init options would lose a repeated code.
  def test_an_init_option_code_listed_twice_is_rejected
    first = value_at("fef_init_option", { ordinal: 0 }, :code)
    assert_rejected(/fef_init_option: 2 rows for code=#{first} \(lone per code\)/,
                    set("fef_init_option", { ordinal: 1 }, code: first))
  end

  def test_a_fetch_half_missing_is_rejected =
    assert_rejected(/fef_fetch_half: no row for half=odd_pc \(one per half\)/, drop("fef_fetch_half", { half: :odd_pc }))

  # A code the generator writes into C is a small non-negative integer.
  def test_a_negative_code_is_rejected
    assert_rejected(/-1 is outside 0\.\.65535 \(column code\)/,
                    set("fef_code", { section: :fef_adl_init_options, ordinal: 0 }, code: -1))
  end

  # ---- Coverage ----

  def test_every_constraint_has_exactly_one_case
    labels = RULES.scan(/^(\w+) ::/).flatten.sort
    cases = File.read(__FILE__).scan(/assert_violates\("(\w+)"/).flatten.sort
    assert_equal labels, cases.uniq, "a constraint without a case, or a case of no constraint"
    assert_equal cases.uniq, cases, "a constraint with two cases"
  end

  private

  def fact_lines = LINES
  def fact_schema = LM::Fef::SCHEMA

  def rejection(*edits)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "fef.dl")
      File.write(path, edited(*edits))
      assert_raises(LM::Datalog::Error) { LM::Fef.load(PROFILE, fef: path) }.message
    end
  end

  def assert_violates(label, *edits) = assert_match(/constraint #{label} violated/, rejection(*edits))
  def assert_rejected(pattern, *edits) = assert_match(pattern, rejection(*edits))

  def constant_id(name) = value_at("fef_constant", { name: }, :id)
  def accessor_id(name) = value_at("fef_accessor", { name: }, :id)

  # The record marked unverified, with the confirm the metadata asks of it.
  def unverified(id)
    [add("status", fact: id, status: :unverified), add("confirm", fact: id, text: "E2: an experiment")]
  end

  # The facts of relation the match selects removed, with their citations
  # and the derivations that name them as a source.
  def drop_facts(relation, match)
    ids = fact_lines.select { selects?(_1, relation, match) }.map { _1.values.fetch(:id) }
    references = ids.flat_map { |id| [["cite_line", { fact: id }], ["derived_from", { source: id }]] }
                    .select { |name, by| fact_lines.any? { selects?(_1, name, by) } }
    [drop(relation, match), *references.map { |name, by| drop(name, by) }]
  end

  # The dispatch entry removed, with its citations, value name and flags.
  def drop_entry(entry)
    annotations = %w[fef_dispatch_value_name fef_dispatch_entry_flag]
                  .select { |relation| fact_lines.any? { selects?(_1, relation, { entry: }) } }
    [*drop_facts("fef_dispatch_entry", { id: entry }), *annotations.map { drop(_1, { entry: }) }]
  end

  # The entry words' source of the witness named name.
  def witness(name) = value_at("source", { kind: :name, name: }, :id)

  # A call-microcode read of the header type, of field.
  def header_type_read(field)
    add("fef_reference", id: :fef_header_type_read, list: :call_microcode_header_type_reads, ordinal: 0, name: field)
  end
end
