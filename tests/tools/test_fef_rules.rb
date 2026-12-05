# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/fef"
require_relative "../../tools/lib/lm/profile/fef_facts"
require_relative "strata_findings"

# The checks Strata makes of the fef table: each constraint of
# strata/rules/fef.dl has an edit of the checked table that draws it, and
# each declaration check (an interval, a domain, a lone or one key) of
# every relation strata/fef.dl states has one too (docs/profile-datalog.md
# section 7). An edit is made in memory to the one database the facts
# files give, and the test names the complete list of findings the edited
# database has (StrataFindings says what that list cannot show). The
# shared metadata constraints have theirs in test_strata_device_rules.rb
# and test_strata_layout_rules.rb.
class TestFefRules < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Fef.program(PROFILE)
  TABLE = LM::Fef.database(PROFILE, program: PROGRAM)
  MODEL = TABLE.check!
  # How strata/fef.dl is written (profiles/100/extract).
  FORMAT = { schema: LM::StrataTable.schema(PROGRAM), about: LM::Fef::ABOUT, syntax: LM::Profile::Facts::STRATA }.freeze
  QCOM = "sys/cold/qcom.lisp"

  # The ADL dispatch's first table, on %%FEF-ARG-SYNTAX, its field's width,
  # and one of the two tables on %%FEF-INIT-OPTION, narrower than its field.
  SYNTAX_TABLE = :fef_adl_dispatch_tables0
  NARROW_TABLE = :fef_adl_dispatch_tables1
  # The first header-type dispatch of the fast-FEF evidence.
  HEADER_DISPATCH = :fef_fast_fef_header_type_dispatches0

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_with_its_citations
    model = LM::Fef.load(PROFILE, database: TABLE)
    assert_equal 6, model.table.dig("header_length", "words")
    assert_includes model.metadata.fetch("cite_line").map { _1[:fact] }, :fef_header_words
  end

  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::Fef.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end

  # The table the loader rebuilds is the extractor's record: the
  # extractor's mapping writes it back as strata/fef.dl, byte for byte.
  # The table holds plain values, as the record's JSON text would.
  def test_the_extractors_mapping_of_the_loaded_table_writes_the_facts
    table = LM::Fef.build(MODEL).table
    assert_equal File.read(File.join(PROFILE, "strata", "fef.dl")), write(table)
    assert_equal JSON.parse(JSON.generate(table)), table
  end

  # A model is deeply frozen and built only through load or build;
  # symbolized_table gives the generators an unfrozen copy.
  def test_a_loaded_model_is_frozen_and_its_class_private
    model = LM::Fef.build(MODEL)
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
    table = JSON.parse(JSON.generate(LM::Fef.build(MODEL).table))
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
    database = PROGRAM.database(files: [File.join(PROFILE, "strata", "documents.dl")], text: write(table))
    assert_equal table, LM::Fef.load(PROFILE, database:).table
  end

  # ---- Declarations: every check of every relation the facts state ----

  # A value just past either end of an interval column is a misfit.
  def test_every_interval_column_refuses_a_value_outside_it
    assert_each(stated_relations.flat_map do |relation|
      base, row = base_row(relation)
      relation.columns.select { _1.type.is_a?(Strata::Interval) }.flat_map do |column|
        [column.type.low - 1, column.type.high + 1].map do |value|
          [[[:misfit, relation.name, column.name]], base.replace(row, row.with(column.name => value)),
           "#{relation.name}.#{column.name} = #{value}"]
        end
      end
    end)
  end

  # A value of no entry in a column typed by a relation dangles; where the
  # column is one per itself and the row was the value's only one, the
  # value has none left.
  def test_every_domain_column_refuses_a_value_of_no_entry
    assert_each(stated_relations.flat_map do |relation|
      base, row = base_row(relation)
      relation.columns.select { _1.type.is_a?(Strata::Domain) }.map do |column|
        value = { symbol: :fef_nowhere, string: "NOWHERE" }.fetch(column.base)
        old = row.public_send(column.name)
        alone = base.rows(relation.name).one? { _1.public_send(column.name) == old }
        missing = relation.clauses.select { _1.word == :one && _1.key == [column.name] && alone }
                          .map { [:missing, relation.name, { column.name => old }] }
        [[*missing, [:dangling, relation.name, column.name]], base.replace(row, row.with(column.name => value)),
         "#{relation.name}.#{column.name}"]
      end
    end)
  end

  # A second row that agrees with a stated one on a lone or one key, and
  # differs elsewhere, duplicates that key and every other key some row
  # shares with it.
  def test_every_lone_key_refuses_a_second_row
    assert_each(stated_relations.flat_map do |relation|
      base, row = base_row(relation)
      keys = relation.clauses.select { [:lone, :one].include?(_1.word) }.map(&:key)
      keys.map do |key|
        second = second_row(base, relation, row, key)
        expected = keys.select { |other| base.rows(relation.name).any? { _1.to_h.slice(*other) == second.to_h.slice(*other) } }
                       .map { [:duplicate, relation.name, second.to_h.slice(*_1)] }
        [expected, base.with(second), "#{relation.name} per #{key.join(", ")}"]
      end
    end)
  end

  # Without its rows a relation declared one has none, and one declared
  # one per a column none for the value its rows held.
  def test_every_one_clause_refuses_a_missing_row
    assert_each(stated_relations.flat_map do |relation|
      relation.clauses.select { [:one, :some].include?(_1.word) }.map do |clause|
        row = TABLE.rows(relation.name).first
        key = row.to_h.slice(*clause.key)
        gone = TABLE.rows(relation.name).select { _1.to_h.slice(*clause.key) == key }
        [[[:missing, relation.name, key]], TABLE.without(*gone), "#{relation.name} #{clause.word} #{key}"]
      end
    end)
  end

  # Ids are program-wide: an id stated in two relations is two facts of
  # one name, a duplicate of fact and of fef_fact, each lone per name.
  def test_an_id_stated_in_two_relations_is_rejected =
    assert_finds [[:duplicate, :fact, {name: :fef_start_pc}], [:duplicate, :fef_fact, {name: :fef_start_pc}]],
                 TABLE.with(fresh(:fef_header_dispatched_at, id: :fef_start_pc, table: HEADER_DISPATCH))
                      .without(TABLE.fetch(:fef_header_dispatched_at, table: HEADER_DISPATCH))

  # ---- Headers and evidence ----

  def test_a_code_list_whose_header_is_no_list_is_rejected =
    assert_finds [:code_section_header], edited(set(:source, { id: :fef_adl_arg_syntax }, kind: :name))

  def test_a_field_list_whose_header_is_no_list_is_rejected =
    assert_finds [:field_section_header], edited(set(:source, { id: :fef_header_fields }, kind: :name))

  def test_a_dispatch_table_whose_header_is_no_dispatch_is_rejected =
    assert_finds [:dispatch_header], edited(set(:source, { id: SYNTAX_TABLE }, kind: :name))

  # The unused fast types rest on that dispatch, which is then not stated
  # (fast_none_dispatched).
  def test_a_header_type_dispatch_whose_header_is_no_dispatch_is_rejected =
    assert_finds %i[header_dispatch_header fast_none_dispatched],
                 edited(set(:source, { id: HEADER_DISPATCH }, kind: :name))

  def test_a_dispatch_from_something_other_than_a_label_is_rejected =
    assert_finds [:dispatched_at_label], edited(set(:source, { id: :"#{SYNTAX_TABLE}_dispatched_at0" }, kind: :name))

  def test_a_default_on_a_fef_fact_is_rejected =
    assert_finds [:no_default], edited(add(:default, fact: :fef_start_pc, text: "a guess"))

  # A cited fact, so still evidenced; the shared metadata rules refuse it
  # too, as it cites no usim file (oracle_usim).
  def test_an_oracle_only_fef_fact_is_rejected =
    assert_finds %i[oracle_usim no_oracle_only],
                 edited(add(:status, fact: :fef_header_words_entries0, status: :oracle_only),
                        add(:confirm, fact: :fef_header_words_entries0, text: "E2: an experiment"))

  # ---- Lists and enumerations ----

  def test_a_list_not_numbered_from_zero_is_rejected =
    assert_finds [:ordinal_dense], edited(drop_facts(:fef_reference, list: :microcode_references, ordinal: 0))

  # Every code of the list is then off it (code_assigned once per code).
  def test_a_code_off_the_assignment_is_rejected =
    assert_finds [:code_assigned] * code_count(:fef_adl_arg_syntax),
                 edited(set(:fef_assignment, { section: :fef_adl_arg_syntax }, init: 1))

  def test_a_value_not_the_code_in_place_is_rejected =
    assert_finds [:code_in_place], edited(set(:fef_code, { section: :fef_adl_arg_syntax, ordinal: 1 }, value: :succ.to_proc))

  def test_header_words_shifted_are_rejected =
    assert_finds [:header_words_shift], edited(set(:fef_assignment, { section: :fef_header_words }, shift: 1),
                                               *codes(:fef_header_words) { { value: _1.code << 1 } })

  # A word's code is its index, so the words keep their codes, which are
  # then off the assignment (code_assigned, once per word that moves).
  def test_header_words_from_one_are_rejected =
    assert_finds [:code_assigned] * code_count(:fef_header_words) + [:header_words_init],
                 edited(set(:fef_assignment, { section: :fef_header_words }, init: 1))

  # Every word but the first is then off the assignment (code_assigned).
  def test_header_words_by_two_are_rejected =
    assert_finds [:code_assigned] * (code_count(:fef_header_words) - 1) + [:header_words_step],
                 edited(set(:fef_assignment, { section: :fef_header_words }, delta: 2))

  def test_a_header_length_past_the_last_word_is_rejected =
    assert_finds [:header_length_last], edited(set(:fef_header_length, {}, words: :succ.to_proc))

  def test_a_header_length_short_of_the_last_word_is_rejected =
    assert_finds [:header_length_beyond], edited(set(:fef_header_length, {}, words: :pred.to_proc))

  def test_an_adl_list_without_its_field_is_rejected =
    assert_finds [:adl_list_field], edited(drop(:fef_list_field, section: :fef_adl_specialness))

  # The other field is a copy of the list's own, so its codes fit there.
  def test_an_adl_list_on_another_field_is_rejected =
    assert_finds [:list_field_name], edited(*copied_field("%%FEF-SPECIALNESS", as: "%%FEF-SPECIALNESS-COPY"),
                                            set(:fef_list_field, { section: :fef_adl_specialness },
                                                field: "%%FEF-SPECIALNESS-COPY"))

  # A list's field is named by its header (list_field_name), so a field no
  # list defines has a header the extractor does not look up (anchored,
  # anchor_stated).
  def test_an_adl_list_on_an_undefined_field_is_rejected
    assert_finds %i[list_field_defined anchored anchor_stated],
                 edited(set(:fef_list_field, { section: :fef_adl_specialness }, field: "%%FEF-NOWHERE"),
                        set(:source, { id: :fef_adl_specialness }, name: "FEF-NOWHERE"))
  end

  def test_a_code_wider_than_its_field_is_rejected
    shift = TABLE.fetch(:fef_assignment, section: :fef_adl_name_present).shift
    assert_finds [:code_fits], edited(set(:fef_assignment, { section: :fef_adl_name_present }, init: 1),
                                      *codes(:fef_adl_name_present) { { code: _1.code + 1, value: (_1.code + 1) << shift } },
                                      set(:fef_name_word, {}, code: :succ.to_proc))
  end

  def test_an_adl_list_shifted_off_its_field_is_rejected =
    assert_finds [:shift_off_field], edited(*shifted(:fef_adl_arg_syntax))

  def test_an_unverified_adl_list_on_its_field_is_rejected =
    assert_finds [:shift_on_field], edited(*unverified(:fef_adl_init_options),
                                           add(:conflicts_with, fact: :fef_adl_init_options,
                                                                other: :"#{NARROW_TABLE}_conflict0"))

  def test_an_unverified_adl_list_naming_no_conflict_is_rejected =
    assert_finds [:shift_conflict], edited(*shifted(:fef_adl_arg_syntax), *unverified(:fef_adl_arg_syntax))

  # ---- Constants ----

  def test_a_constant_outside_the_field_lists_is_rejected =
    assert_finds [:constant_list], edited(add(:fef_constant, id: :fef_start_pc_byte, list: :fef_start_pc, ordinal: 0,
                                                             name: "%%FEFH-ELSEWHERE", value: 65),
                                          add(:fef_byte, constant: :fef_start_pc_byte, position: 1, size: 1),
                                          add(:cite_line, fact: :fef_start_pc_byte, file: QCOM, line: 1))

  # field_once is drawn once for each order of the two definitions.
  def test_a_field_defined_in_two_lists_is_rejected =
    assert_finds %i[field_once field_once], edited(*copied_field("%%FEFH-PC", as: "%%FEFH-PC", list: :fef_adl_fields))

  # A mask whose value, 15, would also be a byte specifier's.
  def test_a_byte_on_a_mask_is_rejected =
    assert_finds [:byte_named], edited(add(:fef_byte, constant: constant_id("%FEF-INIT-OPTION"), position: 0, size: 15))

  def test_a_byte_specifier_without_its_byte_is_rejected =
    assert_finds [:byte_needed], edited(drop(:fef_byte, constant: constant_id("%%ARG-DESC-MAX-ARGS")))

  def test_a_byte_specifier_not_its_position_and_size_is_rejected =
    assert_finds [:byte_value], edited(set(:fef_constant, { name: "%%FEFH-PC" }, value: :succ.to_proc))

  # A field nothing else reads, moved so that it ends one bit past the word.
  def test_a_byte_past_the_word_is_rejected
    byte = TABLE.fetch(:fef_byte, constant: constant_id("%%ARG-DESC-MAX-ARGS"))
    position = 33 - byte.size
    assert_finds [:byte_fits], edited(set(:fef_byte, { constant: byte.constant }, position:),
                                      set(:fef_constant, { id: byte.constant }, value: (position * 64) + byte.size))
  end

  def test_a_mask_naming_another_field_is_rejected
    byte = TABLE.fetch(:fef_byte, constant: constant_id("%%FEFH-NO-ADL"))
    assert_finds [:mask_named], edited(set(:fef_mask_of, { constant: constant_id("%FEFH-PC") }, field: "%%FEFH-NO-ADL"),
                                       set(:fef_constant, { name: "%FEFH-PC" },
                                           value: ((1 << byte.size) - 1) << byte.position))
  end

  def test_a_mask_of_a_field_its_list_lacks_is_rejected
    assert_finds [:mask_field], edited(set(:fef_constant, { name: "%FEFH-PC" }, name: "%FEFH-NOWHERE"),
                                       set(:fef_mask_of, { constant: constant_id("%FEFH-PC") }, field: "%%FEFH-NOWHERE"))
  end

  def test_a_mask_not_its_fields_bits_is_rejected =
    assert_finds [:mask_value], edited(set(:fef_constant, { name: "%FEFH-PC" }, value: 1))

  # Unverified, so a plain value, and not the field's bits.
  def test_a_mask_naming_no_field_and_no_conflict_is_rejected =
    assert_finds [:mask_conflict], edited(drop(:fef_mask_of, constant: constant_id("%FEFH-PC")),
                                          *unverified(constant_id("%FEFH-PC")),
                                          set(:fef_constant, { name: "%FEFH-PC" }, value: 1))

  def test_an_unverified_mask_that_is_its_fields_bits_is_rejected =
    assert_finds [:mask_unverified], edited(*unverified(constant_id("%FEFH-PC")))

  def test_a_plain_value_that_is_no_mask_is_rejected
    assert_finds [:plain_value], edited(set(:fef_constant, { name: "%FEFH-PC" }, name: "%FEFH-OTHER"),
                                        drop(:fef_mask_of, constant: constant_id("%FEFH-PC")))
  end

  # ---- Named parts ----

  # Another word, at its own index, passes located_word: only the name the
  # extractor looks up tells it (anchored for the name stated,
  # anchor_stated for the one looked up).
  def test_a_fast_option_in_another_header_word_is_rejected =
    assert_finds %i[anchored anchor_stated],
                 edited(set(:fef_fast_option, {}, word: 2, word_name: "%FEFHI-FCTN-NAME"))

  def test_a_header_word_of_another_index_is_rejected =
    assert_finds [:located_word], edited(set(:fef_accessor, { name: "FEF-BIT-MAP" }, word: :succ.to_proc))

  def test_a_start_pc_its_accessor_does_not_read_is_rejected =
    assert_finds [:read_by_accessor],
                 edited(set(:fef_accessor, { name: "FEF-INITIAL-PC" }, word: 4, word_name: "%FEFHI-SV-BITMAP"))

  def test_a_role_missing_one_of_its_names_is_rejected =
    assert_finds [:anchor_stated], edited(drop(:fef_header_length_name, ordinal: 1))

  # The header length's role has two names (anchor_stated, once per name).
  def test_a_header_length_without_its_names_is_rejected =
    assert_finds %i[anchor_stated anchor_stated], edited(drop(:fef_header_length_name))

  # Each fact column that holds a name the extractor looks up, and the
  # findings another name there draws: anchored and anchor_stated, and
  # the checks of what the name locates (for the init word's fields, once
  # per option, init syntax or syntax a witness lists).
  NAMED = [[:source, { id: :fef_header_fields }, :name, %i[anchored anchor_stated]],
           [:source, { id: :fef_adl_arg_syntax }, :name, %i[list_field_name anchored anchor_stated]],
           [:fef_accessor_form, {}, :form, %i[anchored anchor_stated]],
           [:fef_header_length_name, { ordinal: 0 }, :name, %i[anchored anchor_stated]],
           [:fef_start_pc, {}, :in_words_field, %i[anchored anchor_stated start_in_words]],
           [:fef_instruction_fetch, {}, :function, %i[anchored anchor_stated]],
           [:fef_limit_pc, {}, :function, %i[anchored anchor_stated]],
           [:fef_fast_option, {}, :word_name, %i[anchored anchor_stated located_word]],
           [:fef_fast_option, {}, :flag, %i[anchored anchor_stated fast_option_flag]],
           [:fef_adl_location, {}, :word_name, %i[anchored anchor_stated adl_word]],
           [:fef_adl_bound, { bound: :origin }, :name, %i[anchored anchor_stated adl_bound_field]],
           [:fef_adl_bound, { bound: :length }, :name, %i[anchored anchor_stated adl_bound_field]],
           [:fef_name_word, {}, :field, %i[anchored anchor_stated name_word_value]],
           [:fef_init_word, {}, :field,
            %i[anchored anchor_stated init_field] + ([:init_option_code] * TABLE.rows(:fef_init_option).size)],
           [:fef_init_word, {}, :syntax_field,
            %i[anchored anchor_stated init_syntax_field] + ([:init_syntax_code] * TABLE.rows(:fef_init_syntax).size) +
              ([:init_witness_syntax] * TABLE.rows(:fef_source_syntax).map(&:syntax).uniq.size)],
           [:fef_boxed_layout, {}, :function, %i[anchored anchor_stated]],
           [:fef_fast_fef, {}, :field, %i[anchored anchor_stated]]].freeze

  def test_every_name_the_extractor_looks_up_is_held_to_it
    assert_each(NAMED.map do |relation, key, column, expected|
      [expected, edited(set(relation, key, column => "%%FEF-ELSEWHERE")), "#{relation}.#{column}"]
    end)
  end

  # A word moved under an accessor the start PC or the limit length names
  # also leaves that accessor reading elsewhere (read_by_accessor).
  def test_every_located_header_word_and_field_is_checked
    assert_each([*[:fef_accessor, :fef_start_pc, :fef_limit_length, :fef_fast_option].map do |relation|
      key = relation == :fef_accessor ? { name: "FEF-LENGTH" } : {}
      [relation == :fef_fast_option ? %i[located_word] : %i[located_word read_by_accessor],
       edited(set(relation, key, word: :succ.to_proc)), relation.to_s]
    end, [%i[read_by_accessor], edited(set(:fef_limit_length, {}, field: "%%FEFH-PC")), "fef_limit_length.field"]])
  end

  # ---- Header words, accessors and PCs ----

  def test_an_accessor_at_another_position_is_rejected =
    assert_finds [:accessor_position], edited(set(:fef_accessor_byte, { accessor: accessor_id("FEF-INITIAL-PC") }, position: 1))

  def test_an_accessor_of_another_size_is_rejected =
    assert_finds [:accessor_size], edited(set(:fef_accessor_byte, { accessor: accessor_id("FEF-INITIAL-PC") }, size: 14))

  def test_an_accessor_without_a_byte_that_is_not_unverified_is_rejected
    origin = accessor_id("FEF-ADL-ORIGIN")
    assert_finds [:accessor_undefined], edited(drop(:status, fact: origin), drop(:confirm, fact: origin))
  end

  def test_an_accessor_of_a_defined_field_without_its_byte_is_rejected =
    assert_finds [:accessor_defined], edited(drop(:fef_accessor_byte, accessor: accessor_id("FEF-INITIAL-PC")),
                                             *unverified(accessor_id("FEF-INITIAL-PC")))

  def test_an_accessor_past_the_word_is_rejected =
    assert_finds [:accessor_fits], edited(set(:fef_accessor_byte, { accessor: accessor_id("FEF-LENGTH") }, position: 31))

  def test_an_unverified_accessor_with_a_byte_is_rejected =
    assert_finds [:accessor_unverified], edited(*unverified(accessor_id("FEF-INITIAL-PC")))

  # The start PC in words is held to the start PC's byte too
  # (start_in_words_byte).
  def test_a_start_pc_not_its_fields_byte_is_rejected =
    assert_finds %i[start_field start_in_words_byte], edited(set(:fef_start_pc, {}, size: :pred.to_proc))

  def test_a_start_pc_in_words_not_the_start_field_less_its_low_bit_is_rejected
    in_words = constant_id("%%FEFH-PC-IN-WORDS")
    assert_finds [:start_in_words_byte], edited(set(:fef_byte, { constant: in_words }, size: :pred.to_proc),
                                                set(:fef_constant, { id: in_words }, value: :pred.to_proc))
  end

  def test_a_start_pc_in_words_on_an_undefined_field_is_rejected =
    assert_finds [:start_in_words], edited(set(:fef_constant, { name: "%%FEFH-PC-IN-WORDS" }, name: "%%FEFH-PC-IN-HALVES"))

  def test_an_even_half_above_bit_zero_is_rejected =
    assert_finds [:fetch_even], edited(set(:fef_fetch_half, { half: :even_pc }, position: 1))

  def test_an_odd_half_not_above_the_even_half_is_rejected =
    assert_finds [:fetch_odd], edited(set(:fef_fetch_half, { half: :odd_pc }, position: 15))

  # Four halves of 8 bits make the word, and the limit PC counts them.
  def test_four_halfwords_to_a_word_are_rejected =
    assert_finds [:fetch_halves], edited(set(:fef_instruction_fetch, {}, halfwords_per_word: 4),
                                         set(:fef_fetch_half, { half: :even_pc }, size: 8),
                                         set(:fef_fetch_half, { half: :odd_pc }, position: 8, size: 8),
                                         set(:fef_limit_pc, {}, halfwords_per_word: 4))

  # An odd half of 8 bits: two halves still, but together not the word.
  def test_halves_that_are_not_the_word_are_rejected
    assert_finds [:fetch_word], edited(set(:fef_fetch_half, { half: :odd_pc }, size: 8))
  end

  def test_a_limit_pc_counting_other_halfwords_is_rejected =
    assert_finds [:limit_halfwords], edited(set(:fef_limit_pc, {}, halfwords_per_word: 4))

  # The limit length read by FEF-ADL-ORIGIN, an unverified accessor without
  # a byte.
  def test_a_limit_length_accessor_without_a_byte_is_rejected
    origin = TABLE.fetch(:fef_accessor, name: "FEF-ADL-ORIGIN")
    assert_finds [:limit_accessor_byte],
                 edited(set(:fef_limit_length, {}, **origin.to_h.slice(:name, :word, :word_name, :field)))
  end

  def test_a_fast_option_in_another_format_is_rejected =
    assert_finds [:fast_option_format], edited(set(:fef_fast_option, {}, format: "OTHER-ARG-DESC-INFO"))

  # The flag is a name the extractor looks up, so another one is not its
  # anchor (anchored, anchor_stated); the anchor itself is a field.
  def test_a_fast_option_flag_that_is_no_field_is_rejected =
    assert_finds %i[anchored anchor_stated fast_option_flag], edited(set(:fef_fast_option, {}, flag: "%%FEFH-FAST"))

  # ---- The ADL ----

  # As for the fast option's flag, the word's name is looked up (anchored,
  # anchor_stated).
  def test_an_adl_in_no_header_word_is_rejected =
    assert_finds %i[anchored anchor_stated adl_word], edited(set(:fef_adl_location, {}, word_name: "%FEFHI-NOWHERE"))

  def test_an_adl_bound_not_its_fields_byte_is_rejected =
    assert_finds [:adl_bound_field], edited(set(:fef_adl_bound, { bound: :origin }, size: :pred.to_proc))

  def test_an_adl_origin_in_entries_is_rejected =
    assert_finds [:adl_origin_unit], edited(set(:fef_adl_bound, { bound: :origin }, unit: "entries"))

  def test_an_adl_length_in_words_is_rejected =
    assert_finds [:adl_length_unit], edited(set(:fef_adl_bound, { bound: :length }, unit: "words"))

  def test_a_name_word_code_not_its_lists_is_rejected =
    assert_finds [:name_word_value], edited(set(:fef_name_word, {}, code: :pred.to_proc))

  # The field's name is looked up (anchored, anchor_stated), and each
  # option is then a code of no list (init_option_code, once per option).
  def test_an_init_word_on_no_list_field_is_rejected =
    assert_finds %i[anchored anchor_stated init_field] + ([:init_option_code] * TABLE.rows(:fef_init_option).size),
                 edited(set(:fef_init_word, {}, field: "%%FEF-NOWHERE"))

  # As above, for each init syntax (init_syntax_code) and each syntax a
  # witness lists (init_witness_syntax).
  def test_an_init_syntax_on_no_list_field_is_rejected
    syntaxes = TABLE.rows(:fef_init_syntax).size
    listed = TABLE.rows(:fef_source_syntax).map(&:syntax).uniq.size
    assert_finds %i[anchored anchor_stated init_syntax_field] + ([:init_syntax_code] * syntaxes) +
                 ([:init_witness_syntax] * listed),
                 edited(set(:fef_init_word, {}, syntax_field: "%%FEF-NOWHERE"))
  end

  def test_an_init_syntax_code_not_its_lists_is_rejected =
    assert_finds [:init_syntax_code], edited(set(:fef_init_syntax, { ordinal: 0 }, code: :pred.to_proc))

  def test_an_init_option_code_not_its_lists_is_rejected =
    assert_finds [:init_option_code], edited(set(:fef_init_option, { ordinal: 0 }, code: :pred.to_proc))

  # The syntaxes both witnesses name go unselected (init_syntax_selected,
  # once per syntax).
  def test_an_init_word_without_syntaxes_is_rejected =
    assert_finds [:init_syntaxes] + ([:init_syntax_selected] * TABLE.rows(:fef_init_syntax).size),
                 edited(drop_facts(:fef_init_syntax))

  def test_an_init_word_without_options_is_rejected =
    assert_finds [:init_options], edited(drop(:fef_init_option), drop(:fef_init_option_holds))

  def test_an_init_syntax_a_witness_does_not_name_is_rejected
    count = TABLE.rows(:fef_init_syntax).size
    assert_finds [:init_syntax_witnessed],
                 edited(add(:fef_init_syntax, id: :fef_init_syntax_req, entry_words: :fef_adl_entry_words, ordinal: count,
                                              name: "FEF-ARG-REQ", code: 0),
                        add(:cite_line, fact: :fef_init_syntax_req, file: QCOM, line: 1))
  end

  # The other witness's list alone then witnesses the syntaxes only it
  # names, which no init syntax selects (init_syntax_selected).
  def test_a_witness_without_its_syntax_list_is_rejected =
    assert_finds %i[init_witness init_syntax_selected], edited(drop(:fef_source_syntax, source: witness("LAP-ARGP")))

  # The other source lists every syntax a witness lists, so what both
  # witnesses name is still witnessed.
  def test_a_syntax_list_of_another_source_is_rejected
    other = TABLE.rows(:derived_from, fact: :fef_adl_entry_words).map(&:source).find { !witness?(_1) }
    listed = TABLE.rows(:fef_source_syntax).map(&:syntax).uniq
    assert_finds [:init_witness_known],
                 edited(*listed.each_with_index.map { add(:fef_source_syntax, source: other, ordinal: _2, syntax: _1) })
  end

  def test_a_witness_syntax_of_no_known_name_is_rejected
    source = witness("LAP-ARGP")
    assert_finds [:init_witness_syntax],
                 edited(add(:fef_source_syntax, source:, ordinal: TABLE.rows(:fef_source_syntax, source:).size,
                                                syntax: "FEF-ARG-AUXX"))
  end

  def test_a_syntax_every_witness_names_left_out_is_rejected =
    assert_finds [:init_syntax_selected], edited(drop_facts(:fef_init_syntax, name: "FEF-ARG-AUX"))

  def test_unverified_entry_words_naming_no_conflict_are_rejected =
    assert_finds [:entry_words_conflict], edited(set(:status, { fact: :fef_adl_entry_words }, status: :unverified))

  # extracted.dl holds every fact in conflict to the same (conflicted).
  def test_entry_words_in_conflict_that_are_not_unverified_are_rejected
    assert_finds %i[conflicted entry_words_settled],
                 edited(add(:conflicts_with, fact: :fef_adl_entry_words, other: :"#{NARROW_TABLE}_conflict0"))
  end

  def test_a_dispatch_table_dispatched_from_nowhere_is_rejected =
    assert_finds [:dispatch_sites], edited(drop(:fef_dispatched_at, table: SYNTAX_TABLE))

  # Without its field's list, the table's values are named by none.
  def test_a_dispatch_on_no_list_field_is_rejected =
    assert_finds [:dispatch_field], edited(set(:fef_dispatch_table, { table: SYNTAX_TABLE }, field: "%%FEF-NOWHERE"),
                                           *TABLE.rows(:fef_dispatch_entry, table: SYNTAX_TABLE)
                                                 .map { drop(:fef_dispatch_value_name, entry: _1.id) })

  # The table then lacks an entry for its last value (entry_count).
  def test_a_dispatch_wider_than_its_field_is_rejected =
    assert_finds %i[dispatch_wide entry_count], edited(set(:fef_dispatch_table, { table: SYNTAX_TABLE }, bits: :succ.to_proc))

  def test_a_narrow_dispatch_that_is_not_unverified_is_rejected
    assert_finds [:dispatch_narrow], edited(drop(:status, fact: NARROW_TABLE), drop(:confirm, fact: NARROW_TABLE),
                                            drop(:conflicts_with, fact: NARROW_TABLE))
  end

  # No source names %%FEF-ARG-SYNTAX, so the table names no conflict with
  # it either (dispatch_conflict).
  def test_an_unverified_dispatch_of_its_fields_width_is_rejected =
    assert_finds %i[dispatch_full dispatch_conflict], edited(*unverified(SYNTAX_TABLE))

  def test_an_unverified_dispatch_naming_no_conflict_is_rejected =
    assert_finds [:dispatch_conflict], edited(drop(:conflicts_with, fact: NARROW_TABLE))

  def test_a_dispatch_flag_as_a_handler_is_rejected =
    assert_finds [:handler_flag], edited(set(:fef_dispatch_entry, { id: :"#{SYNTAX_TABLE}_entries0" }, handler: "P-BIT"))

  def test_a_dispatch_missing_a_flag_is_rejected
    assert_finds [:dispatch_flags], edited(drop(:fef_dispatch_flag, flag: "INHIBIT-XCT-NEXT-BIT"),
                                           drop(:fef_dispatch_default, flag: "INHIBIT-XCT-NEXT-BIT"))
  end

  # Two entries swapped, with their value names (entry_in_order, once per
  # entry).
  def test_dispatch_entries_out_of_order_are_rejected
    first, second = TABLE.rows(:fef_dispatch_entry, table: SYNTAX_TABLE).sort_by(&:ordinal).first(2).map(&:id)
    names = [first, second].map { TABLE.fetch(:fef_dispatch_value_name, entry: _1).name }
    assert_finds %i[entry_in_order entry_in_order],
                 edited(set(:fef_dispatch_entry, { id: first }, value: 1), set(:fef_dispatch_entry, { id: second }, value: 0),
                        set(:fef_dispatch_value_name, { entry: first }, name: names[1]),
                        set(:fef_dispatch_value_name, { entry: second }, name: names[0]))
  end

  def test_a_dispatch_entry_past_its_bits_is_rejected
    past = 1 << TABLE.fetch(:fef_dispatch_table, table: SYNTAX_TABLE).bits
    assert_finds [:entry_range],
                 edited(add(:fef_dispatch_entry, id: :fef_dispatch_entry_past, table: SYNTAX_TABLE, ordinal: past,
                                                 value: past, handler: "SOMEWHERE"),
                        add(:cite_line, fact: :fef_dispatch_entry_past, file: QCOM, line: 1))
  end

  def test_a_dispatch_missing_its_last_entry_is_rejected
    last = (1 << TABLE.fetch(:fef_dispatch_table, table: SYNTAX_TABLE).bits) - 1
    assert_finds [:entry_count], edited(drop_entry(TABLE.fetch(:fef_dispatch_entry, table: SYNTAX_TABLE, ordinal: last).id))
  end

  # Two tables dispatch on %%FEF-INIT-OPTION (dispatch_covers, once per
  # table).
  def test_a_dispatch_missing_a_value_of_its_field_is_rejected
    count = TABLE.rows(:fef_code, section: :fef_adl_init_options).size
    assert_finds %i[dispatch_covers dispatch_covers],
                 edited(add(:fef_code, id: :fef_adl_init_options_more, section: :fef_adl_init_options, ordinal: count,
                                       name: "FEF-INI-MORE", code: count, value: count),
                        add(:cite_line, fact: :fef_adl_init_options_more, file: QCOM, line: 1))
  end

  def test_a_dispatch_value_misnamed_is_rejected =
    assert_finds [:value_name], edited(set(:fef_dispatch_value_name, { entry: :"#{SYNTAX_TABLE}_entries0" }, name: "FEF-ARG-OPT"))

  def test_a_dispatch_value_unnamed_is_rejected =
    assert_finds [:value_name_needed], edited(drop(:fef_dispatch_value_name, entry: :"#{SYNTAX_TABLE}_entries0"))

  def test_an_entry_flag_the_dispatch_does_not_list_is_rejected =
    assert_finds [:entry_flag_known], edited(set(:fef_dispatch_entry_flag, { entry: first_flagged, flag: "P-BIT" }, flag: "Q-BIT"))

  def test_a_default_flag_the_dispatch_does_not_list_is_rejected =
    assert_finds [:default_flag_known], edited(set(:fef_dispatch_default, { table: NARROW_TABLE }, flag: "Q-BIT"))

  # ---- The boxed layout ----

  # Every known part then goes unplaced (boxed_complete, once per part).
  def test_a_boxed_layout_without_parts_is_rejected =
    assert_finds [:boxed_parts] + ([:boxed_complete] * TABLE.rows(:fef_boxed_part).size),
                 edited(drop(:fef_boxed_part_words), drop_facts(:fef_boxed_part))

  # The code swapped with the literals, which are always placed.
  def test_a_boxed_layout_not_ending_in_the_code_is_rejected
    code, literals = %w[instructions literals].map { TABLE.fetch(:fef_boxed_part, part: _1) }
    assert_finds [:boxed_code_last], edited(set(:fef_boxed_part, { id: code.id }, ordinal: literals.ordinal),
                                            set(:fef_boxed_part, { id: literals.id }, ordinal: code.ordinal))
  end

  def test_a_boxed_layout_ending_in_conditional_code_is_rejected =
    assert_finds [:boxed_code_always], edited(set(:fef_boxed_part, { part: "instructions" }, conditional: :true))

  def test_a_boxed_part_the_compiler_does_not_place_is_rejected =
    assert_finds [:boxed_known], edited(set(:fef_boxed_part, { part: "adl" }, pseudo_op: "OTHER-PSEUDO-OP"))

  def test_a_boxed_layout_missing_a_known_part_is_rejected
    adl = TABLE.fetch(:fef_boxed_part, part: "adl")
    later = TABLE.rows(:fef_boxed_part).select { _1.ordinal > adl.ordinal }
    assert_finds [:boxed_complete], edited(drop_facts(:fef_boxed_part, part: "adl"),
                                           *later.map { |row| set(:fef_boxed_part, { id: row.id }, ordinal: row.ordinal - 1) })
  end

  # ---- Fast FEFs ----

  # Each header dispatch's entries are then for no type
  # (fast_dispatch_types, once per value).
  def test_no_fast_types_is_rejected =
    assert_finds [:fast_types] + ([:fast_dispatch_types] * TABLE.rows(:fef_fast_type).size),
                 edited(drop_facts(:fef_fast_type))

  def test_a_fast_type_not_named_fast_fef_is_rejected =
    assert_finds [:fast_type_name], edited(set(:fef_fast_type, { ordinal: 0 }, name: "%HEADER-TYPE-SLOW-FEF"))

  def test_a_header_dispatch_missing_a_fast_type_is_rejected
    last = TABLE.rows(:fef_header_dispatch_entry, table: HEADER_DISPATCH).max_by(&:ordinal)
    assert_finds [:fast_dispatch_codes], edited(drop_facts(:fef_header_dispatch_entry, id: last.id))
  end

  def test_a_header_dispatch_entry_for_another_type_is_rejected
    assert_finds [:fast_dispatch_types], edited(*extra_header_dispatch_entry,
                                                add(:fef_header_dispatch_item, entry: :fef_header_dispatch_more, ordinal: 0,
                                                                               item: "ILLOP"))
  end

  def test_a_header_dispatch_entry_without_items_is_rejected =
    assert_finds [:fast_entry_items], edited(drop(:fef_header_dispatch_item, entry: first_item_entry))

  # Read by the call microcode, the fast types' use is unknown.
  def test_a_header_type_read_of_another_field_is_rejected =
    assert_finds [:fast_reads_field], edited(*header_type_read("%%Q-DATA-TYPE"), set(:fef_fast_fef, {}, use: :unknown),
                                             set(:status, { fact: :fef_fast_fef }, status: :unverified),
                                             drop(:rule, fact: :fef_fast_fef))

  def test_unused_fast_types_that_are_not_derived_are_rejected
    assert_finds [:fast_none_derived], edited(set(:status, { fact: :fef_fast_fef }, status: :unverified),
                                              drop(:rule, fact: :fef_fast_fef))
  end

  def test_fast_types_of_unknown_use_that_are_not_unverified_are_rejected =
    assert_finds [:fast_unknown_unverified], edited(set(:fef_fast_fef, {}, use: :unknown))

  def test_unused_fast_types_without_the_storage_dispatches_are_rejected =
    assert_finds [:fast_none_dispatched], edited(set(:source, { id: HEADER_DISPATCH }, name: "D-OTHER"))

  def test_unused_fast_types_without_the_compilers_header_types_are_rejected =
    assert_finds [:fast_none_compiled], edited(drop(:fef_compiler_header_type))

  def test_unused_fast_types_dispatched_past_illop_are_rejected =
    assert_finds [:fast_none_illop], edited(set(:fef_header_dispatch_item, { entry: first_item_entry, item: "ILLOP" }, item: "POPJ"))

  def test_unused_fast_types_the_call_microcode_reads_are_rejected =
    assert_finds [:fast_none_reads], edited(*header_type_read(TABLE.fetch(:fef_fast_fef).field))

  def test_unused_fast_types_the_compiler_emits_are_rejected
    type = TABLE.fetch(:fef_compiler_header_type, ordinal: 0).type
    assert_finds [:fast_none_emitted], edited(set(:source, { id: type }, name: "%HEADER-TYPE-FAST-FEF"))
  end

  # ---- Microcode references ----

  def test_a_reference_to_a_header_length_name_is_accepted
    database = edited(set(:fef_reference, { list: :microcode_references, ordinal: 0 }, name: "IFEFOFF"))
    assert_equal 6, LM::Fef.load(PROFILE, database:).table.dig("header_length", "words")
  end

  def test_a_reference_to_a_name_the_table_does_not_define_is_rejected
    assert_finds [:reference_defined],
                 edited(set(:fef_reference, { list: :microcode_references, ordinal: 0 }, name: "%%NOWHERE"))
  end

  # ---- Against the release's documents ----

  def test_a_table_of_another_release_is_rejected
    assert_finds [:foreign_archive],
                 edited(set(:extracted_from, {}, sha256: "449e5fc0ea25cdfcfd594c72ffc061b0c1f7ead65d567c4c57c743d1171b7a2d"))
  end

  # ---- Coverage ----

  # Every constraint of strata/rules/fef.dl, as the program built from it
  # holds them, is among the findings a case names: a word of an %i[...]
  # list or the label of a [:label] list, the two forms every expected
  # list here is written in; every such word or label in the code is a
  # constraint of the program. The declaration checks each have their
  # sweep above, which refuses to pass with no case.
  def test_every_constraint_has_a_case
    rules = File.join(PROFILE, "strata", "rules", "fef.dl")
    program = PROGRAM.constraints.map { _1.statement.label.to_s }
    labels = PROGRAM.constraints.select { _1.statement.at.file == rules }.map { _1.statement.label.to_s }
    refute_empty labels
    code = File.readlines(__FILE__).grep_v(/^\s*#/).join
    cases = [*code.scan(/%i\[([^\]]*)\]/).flatten.flat_map(&:split), *code.scan(/(?<![\w\])])\[:(\w+)\]/).flatten]
    assert_equal [], labels - cases, "a constraint without a case"
    assert_equal [], cases.uniq - program, "a case of no constraint"
  end

  private

  # Asserts each [expected, database, what] case, reporting every case
  # whose findings differ.
  def assert_each(cases)
    refute_empty cases
    wrong = cases.filter_map do |expected, database, what|
      found = database.check.findings.map { summary(_1) }
      "#{what}: expected #{expected.inspect}, found #{found.inspect}" unless found == expected
    end
    assert_empty wrong, wrong.join("\n")
  end

  def write(table) = LM::Profile::FefFacts.write(table, **FORMAT)

  # The relations of the table that strata/fef.dl states.
  def stated_relations = PROGRAM.relations.values.select { _1.name.start_with?("fef_") && !PROGRAM.fixed_relations.key?(_1.name) }

  # A database holding a row of relation, and that row: a stated row, or,
  # for a relation the release gives none, one added.
  def base_row(relation)
    row = TABLE.rows(relation.name).first
    return [TABLE, row] if row

    added = { fef_compiler_mention: { id: :fef_mention_extra, name_word: TABLE.fetch(:fef_name_word).id, ordinal: 0 },
              fef_conflict_option: { source: :fef_adl_arg_syntax, ordinal: 0, option: "FEF-INI-PNTR" } }
            .fetch(relation.name).then { fresh(relation.name, **_1) }
    [TABLE.with(added), added]
  end

  # A row agreeing with row on key and differing in every other column: a
  # string or symbol made new; the highest interval value and the first
  # domain value no row of the relation holds there, or, where every one
  # is held, the first other than row's.
  def second_row(database, relation, row, key)
    rows = database.rows(relation.name)
    relation.columns.reject { key.include?(_1.name) }.each_with_object(row.to_h) do |column, values|
      old = values[column.name]
      held = rows.map { _1.public_send(column.name) }
      choose = ->(candidates) { candidates.find { !held.include?(_1) } || candidates.find { _1 != old } || old }
      values[column.name] = case column.type
                            in Strata::Interval[low:, high:] then choose.(high.downto(low))
                            in Strata::Domain[relation: domain] then choose.(MODEL.rows(domain).map { _1.deconstruct.first })
                            in :string then "#{old} again"
                            in :symbol then :"#{old}_again"
                            end
    end.then { fresh(relation.name, **_1) }
  end

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = PROGRAM[relation].row.new(**values)

  def matching(database, relation, key) = database.rows(relation).select { |row| key.all? { row.public_send(_1) == _2 } }

  # The table with each edit made in turn; an edit is a callable from a
  # database to the edited database.
  def edited(*edits) = edits.reduce(TABLE) { |database, edit| edit.(database) }

  # The one row of relation with key's values, its columns set; a callable
  # value is applied to the column's old value.
  def set(relation, key, **columns)
    lambda do |database|
      row = database.fetch(relation, **key)
      database.replace(row, row.with(**columns.to_h { |name, value| [name, value.respond_to?(:call) ? value.(row.public_send(name)) : value] }))
    end
  end

  # The one row of relation with key's values, copied with columns set.
  def copy(relation, key, **columns) = ->(database) { database.with(database.fetch(relation, **key).with(**columns)) }

  def add(relation, **values) = ->(database) { database.with(fresh(relation, **values)) }

  def drop(relation, **key) = ->(database) { without(database, matching(database, relation, key)) }

  # database without rows, or as it is when there are none.
  def without(database, rows) = rows.empty? ? database : database.without(*rows)

  # The facts of relation with key's values removed, with every row the
  # facts state that names one first (its citation and marks) or as a
  # derivation's source.
  def drop_facts(relation, **key)
    lambda do |database|
      ids = matching(database, relation, key).map(&:id)
      named = stated_names.flat_map { |name| database.rows(name).select { ids.include?(_1.deconstruct.first) } }
      without(database, [*matching(database, relation, key), *named,
                         *database.rows(:derived_from).select { ids.include?(_1.source) }].uniq)
    end
  end

  def stated_names = PROGRAM.relations.each_key.reject { PROGRAM.fixed_relations.key?(_1) }

  # The dispatch entry removed, with its citation, value name and flags.
  def drop_entry(entry) =
    ->(database) { [drop(:fef_dispatch_value_name, entry:), drop(:fef_dispatch_entry_flag, entry:),
                    drop_facts(:fef_dispatch_entry, id: entry)].reduce(database) { _2.(_1) } }

  # An edit per code of section that the block's columns change.
  def codes(section)
    TABLE.rows(:fef_code, section:).filter_map do |row|
      columns = yield(row)
      set(:fef_code, { id: row.id }, **columns) unless row.with(**columns) == row
    end
  end

  # The number of codes of section.
  def code_count(section) = TABLE.rows(:fef_code, section:).size

  # The edits that move section's codes one bit up: its shift and each
  # code's value in place.
  def shifted(section) =
    [set(:fef_assignment, { section: }, shift: :succ.to_proc), *codes(section) { { value: _1.value << 1 } }]

  # The edits that add a copy of field name, named as and appended to list
  # (the field's own by default): its constant, its byte and a citation.
  def copied_field(name, as:, list: TABLE.fetch(:fef_constant, name:).list)
    id = :"#{list}_copy"
    [copy(:fef_constant, { name: }, id:, list:, name: as, ordinal: TABLE.rows(:fef_constant, list:).size),
     copy(:fef_byte, { constant: constant_id(name) }, constant: id),
     add(:cite_line, fact: id, file: QCOM, line: 1)]
  end

  def constant_id(name) = TABLE.fetch(:fef_constant, name:).id
  def accessor_id(name) = TABLE.fetch(:fef_accessor, name:).id

  # The record marked unverified, with the confirm the metadata asks of it.
  def unverified(id) = [add(:status, fact: id, status: :unverified), add(:confirm, fact: id, text: "E2: an experiment")]

  # The entry words' source of the witness named name.
  def witness(name) = TABLE.fetch(:source, kind: :name, name:).id
  def witness?(id) = TABLE.rows(:fef_source_syntax, source: id).any?

  # The first dispatch entry with the flag P-BIT.
  def first_flagged = TABLE.rows(:fef_dispatch_entry_flag, flag: "P-BIT").first.entry

  # The entry of the first header-type dispatch item.
  def first_item_entry = TABLE.rows(:fef_header_dispatch_item, item: "ILLOP").first.entry

  # A header-type dispatch entry for a code no fast type has, cited.
  def extra_header_dispatch_entry
    count = TABLE.rows(:fef_header_dispatch_entry, table: HEADER_DISPATCH).size
    [add(:fef_header_dispatch_entry, id: :fef_header_dispatch_more, table: HEADER_DISPATCH, ordinal: count, value: 20),
     add(:cite_line, fact: :fef_header_dispatch_more, file: QCOM, line: 1)]
  end

  # A call-microcode read of the header type, of field, cited.
  def header_type_read(field)
    [add(:fef_reference, id: :fef_header_type_read, list: :call_microcode_header_type_reads, ordinal: 0, name: field),
     add(:cite_line, fact: :fef_header_type_read, file: QCOM, line: 1)]
  end
end
