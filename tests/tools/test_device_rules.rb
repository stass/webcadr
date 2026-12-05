# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/devices"
require_relative "strata_declarations"

# The checks Strata makes of the device table: each constraint of
# strata/rules/metadata.dl and strata/rules/devices.dl has an edit of the
# checked table that draws it, and each declaration check (an interval, a
# domain, a lone, one or some key) of every relation devices.dl and
# documents.dl state has one too (StrataDeclarations;
# docs/profile-datalog.md section 7). An edit is made in memory to the one
# database the facts files give, and the test names the complete list of
# findings the edited database has (StrataFindings says what that list
# cannot show). The constraints of strata/rules/extracted.dl have theirs
# in test_layout_rules.rb.
class TestDeviceRules < Minitest::Test
  include StrataDeclarations

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::Devices.program(PROFILE)
  TABLE = LM::Devices.database(PROFILE, program: PROGRAM)
  RULES = %w[metadata.dl devices.dl].map { File.read(File.join(PROFILE, "strata", "rules", _1)) }.join.freeze
  SYNC = :reg_tv_sync_address

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_table_loads_and_names_every_cited_entry
    model = LM::Devices.load(PROFILE, database: TABLE)
    assert_equal 86, model.entries.size
    assert_equal %i[bus_interface chaosnet disk_controller iob tv], model.devices.map(&:name)
  end

  # The device table cannot state a relation only an extracted table
  # states: its program does not declare one.
  def test_the_device_facts_cannot_state_an_extracted_relation
    error = assert_raises(Strata::ProgramError) { PROGRAM.database(text: 'cited_file(file: "sys/x", sha256: "0").') }
    assert_match(/cited_file/, error.message)
  end

  # A cited relation the rules leave out of fact would escape cited and
  # every rule over fact; the loader refuses its rows.
  def test_an_id_row_without_its_fact_row_is_rejected
    model = Strata.program(text: "relation fact(name: symbol, relation: symbol).\nrelation thing(id: symbol).\n")
                  .database(text: "thing(id: :a).\n").check!
    error = assert_raises(LM::StrataTable::Error) { LM::Devices.build(model) }
    assert_equal "thing(id: :a) has no row fact(name: :a)", error.message
  end

  # ---- Documents ----

  def test_a_document_with_a_release_file_and_a_commit_is_rejected =
    assert_finds [:two_sources], TABLE.with(fresh(:release_file, doc: :usim, file: "sys/usim", sha256: "0" * 64))

  def test_a_document_with_no_source_is_rejected = assert_finds [:no_source], TABLE.without(stated(:commit, doc: :usim))

  def test_a_release_file_outside_sys_is_rejected =
    assert_finds [:release_path], changed(stated(:release_file, doc: :disk), file: "doc/disk.text")

  # Longer, not shorter: a short digest also fails digest_hex, since
  # position 64 holds no hex digit.
  def test_a_long_digest_is_rejected = assert_finds [:digest_length], changed(disk_file, sha256: "#{disk_file.sha256}0")

  def test_a_short_digest_is_rejected =
    assert_finds %i[digest_length digest_hex], changed(disk_file, sha256: disk_file.sha256.chop)

  def test_a_digest_with_a_capital_digit_is_rejected =
    assert_finds [:digest_hex], changed(disk_file, sha256: disk_file.sha256.sub("e", "E"))

  def test_a_document_without_a_citation_form_is_rejected =
    assert_finds [[:missing, :cites_by, { doc: :disk }]], TABLE.without(stated(:cites_by, doc: :disk))

  # ---- Citations ----

  def test_an_uncited_entry_is_rejected =
    assert_finds [:cited], TABLE.with(fresh(:behaviour, id: :beh_tv_extra, device: :tv, name: :extra))

  def test_a_citation_in_another_form_than_its_documents_is_rejected =
    assert_finds [:cites_form], TABLE.replace(usim_cites.first, fresh(:cite_lines, fact: SYNC, doc: :usim, first: 282, last: 288))

  def test_a_citation_ending_before_it_starts_is_rejected =
    assert_finds [:range_order], changed(usim_cites.first, first: 288, last: 282)

  def test_a_citation_of_line_zero_is_rejected =
    assert_finds [[:misfit, :cite_file, :first]], changed(usim_cites.first, first: 0)

  def test_a_citation_of_an_unknown_document_is_rejected =
    assert_finds [[:dangling, :cite_lines, :doc]],
                 TABLE.replace(usim_cites.first, fresh(:cite_lines, fact: SYNC, doc: :nodoc, first: 282, last: 288))

  # ---- Marks ----

  def test_an_unproven_entry_without_its_experiment_is_rejected =
    assert_finds [:confirm_needed], TABLE.without(stated(:confirm, fact: SYNC))

  def test_an_unproven_entry_without_its_default_is_rejected =
    assert_finds [:default_needed], TABLE.without(stated(:default, fact: SYNC))

  def test_a_settled_entry_with_marks_is_rejected =
    assert_finds %i[settled_confirm settled_default settled_basis settled_discrepancy settled_safety disputed],
                 TABLE.without(stated(:status, fact: SYNC))

  def test_an_unknown_status_is_rejected =
    assert_finds [[:dangling, :status, :status]], changed(stated(:status, fact: SYNC), status: :settled)

  def test_a_derived_entry_is_rejected_in_the_device_table =
    assert_finds %i[no_derived derived_rule derived_sources disputed], changed(stated(:status, fact: SYNC), status: :derived)

  def test_an_unproven_entry_without_a_basis_is_rejected =
    assert_finds %i[disputed_basis safety_reason basis_needed], TABLE.without(stated(:default_basis, fact: SYNC))

  def test_the_safety_basis_without_a_reason_is_rejected = assert_finds [:safety_basis], without_safety

  def test_the_usim_basis_without_a_usim_citation_is_rejected =
    assert_finds [:usim_basis], cites_moved_off_usim(with_basis(:usim, without_safety))

  def test_the_unused_basis_without_a_census_is_rejected =
    assert_finds [:unused_basis], with_basis(:unused, without_safety)

  def test_documents_agree_with_a_discrepancy_is_rejected =
    assert_finds [:agree_basis], with_basis(:documents_agree, without_safety)

  def test_a_deviation_without_usims_behaviour_is_rejected =
    assert_finds [:deviation_basis], with_basis(:deviation, without_safety).without(stated(:discrepancy, fact: SYNC))

  # The discrepancy goes too, which is allowed only on an unverified entry.
  def test_an_oracle_only_entry_without_a_usim_citation_is_rejected =
    changed(stated(:status, fact: SYNC), status: :oracle_only)
      .without(stated(:discrepancy, fact: SYNC))
      .then { assert_finds [:oracle_usim], cites_moved_off_usim(_1) }

  def test_an_empty_text_is_rejected = assert_finds [:blank], changed(stated(:default, fact: SYNC), text: "")

  def test_a_text_starting_with_a_blank_is_rejected =
    assert_finds [:blank_start], changed(stated(:default, fact: SYNC), text: " A read gives 0 with Xbus NXM.")

  def test_a_record_rule_ending_with_a_blank_is_rejected =
    assert_finds [:blank_end], changed(sync_pointer, rule: "#{sync_pointer.rule}\t")

  # ---- Entries ----

  def test_two_entries_of_one_list_with_one_name_are_rejected =
    assert_finds [[:duplicate, :behaviour, { device: :disk_controller, name: :power_on }]],
                 TABLE.with(fresh(:behaviour, id: :beh_dup, device: :disk_controller, name: :power_on))

  def test_one_id_in_two_relations_is_rejected =
    assert_finds [[:duplicate, :devices_fact, { name: :beh_disk_controller_power_on }]],
                 TABLE.with(fresh(:interrupt, id: :beh_disk_controller_power_on, name: :power_on))

  # A register that holds no buffer: shortening reg_tv_memory would also
  # leave its buffer unreached.
  def test_a_register_ending_before_it_starts_is_rejected =
    assert_finds [:register_backwards], changed(stated(:register_last, register: :reg_tv_undecoded), last: 0o17377763)

  def test_two_registers_sharing_an_address_are_rejected =
    assert_finds %i[register_overlap register_overlap], changed(stated(:register, id: :reg_tv_mode), address: 0o17377762)

  # A register with a last address of its own: one without ends where it
  # starts, so its last address would be odd too.
  def test_a_unibus_register_at_an_odd_address_is_rejected =
    assert_finds [:unibus_aligned], changed(stated(:register, id: :reg_iob_serial), address: 0o764161)

  def test_a_unibus_register_ending_at_an_odd_address_is_rejected =
    assert_finds [:unibus_aligned_last], TABLE.with(fresh(:register_last, register: :reg_chaosnet_csr, last: 0o764141))

  # ---- The device record ----

  def test_a_device_without_a_block_is_rejected =
    assert_finds [[:missing, :devs_block, { device: :chaosnet }]], TABLE.without(chaosnet_block)

  def test_a_gap_in_the_block_order_is_rejected = assert_finds [:block_order], changed(chaosnet_block, ordinal: 5)

  def test_a_five_letter_tag_is_rejected = assert_finds [:tag_length], changed(chaosnet_block, tag: "CHAOS")

  def test_a_tag_with_a_small_letter_is_rejected = assert_finds [:tag_letter], changed(chaosnet_block, tag: "ChAO")

  def test_a_gap_in_the_field_order_is_rejected = assert_finds [:field_order], changed(pad, ordinal: 6)

  def test_an_odd_device_block_is_rejected =
    assert_finds [:devs_even], TABLE.without(pad, stated(:devs_reserved, device: :tv, field: :pad))

  def test_a_mask_wider_than_its_field_is_rejected = assert_finds [:devs_mask_fits], changed(sync_pointer, mask: 0o17777)

  def test_a_reserved_mark_without_its_field_is_rejected =
    assert_finds [:reserved_field], TABLE.with(fresh(:devs_reserved, device: :tv, field: :nothing))

  def test_a_reserved_field_that_may_be_set_is_rejected = assert_finds [:reserved_zero], changed(pad, mask: 1)

  # Three words keep the block even (two would also fail devs_even); a
  # field of several words is a buffer, which nothing indexes.
  def test_a_reserved_buffer_is_rejected = assert_finds %i[reserved_single buffer_unreached], changed(pad, count: 3)

  def test_a_flag_bit_without_its_field_is_rejected =
    assert_finds [:bit_field], TABLE.with(fresh(:devs_bit, device: :tv, field: :nothing, bit: 0, name: :flag))

  def test_a_flag_bit_past_the_width_is_rejected = assert_finds [:bit_width], changed(interrupt_request, bit: 9)

  def test_two_flag_bits_at_one_position_are_rejected =
    assert_finds [[:duplicate, :devs_bit, { device: :disk_controller, field: :flags, bit: 0 }]],
                 changed(interrupt_request, bit: 0)

  # The reserved pad becomes an ordinary field, so the block stays even.
  def test_a_field_no_register_holds_is_rejected =
    assert_finds [:field_unused], changed(pad, name: :spare, rule: "Unused.")
                                    .without(stated(:devs_reserved, device: :tv, field: :pad))

  def test_a_register_naming_a_field_its_device_lacks_is_rejected =
    assert_finds [:register_field], TABLE.with(fresh(:register_devs, register: SYNC, field: :nothing))

  def test_a_register_naming_a_reserved_field_is_rejected =
    assert_finds [:register_reserved], TABLE.with(fresh(:register_devs, register: SYNC, field: :pad))

  def test_a_bound_without_its_field_is_rejected =
    assert_finds [:bound_field], TABLE.with(fresh(:devs_bound, device: :tv, field: :nothing, buffer: :sync_ram, max: 1))

  def test_a_bound_on_a_field_that_is_no_buffer_is_rejected =
    assert_finds %i[bound_buffer buffer_unreached], changed(sync_bound, buffer: :mode, max: 1)

  def test_a_bound_past_the_buffer_is_rejected =
    assert_finds [:bound_length], changed(stated(:devs_bound, device: :chaosnet, field: :receive_size), max: 4097)

  def test_a_bound_the_mask_cannot_reach_is_rejected = assert_finds [:bound_mask], changed(sync_pointer, mask: 0o3777)

  def test_a_bound_its_rule_does_not_state_is_rejected =
    assert_finds [:bound_rule], changed(sync_pointer, rule: "Any value.")

  def test_a_buffer_without_a_checked_index_is_rejected = assert_finds [:buffer_unreached], TABLE.without(sync_bound)

  def test_two_blocks_with_one_tag_are_rejected =
    assert_finds [[:duplicate, :devs_block, { tag: "TVDS" }]], changed(chaosnet_block, tag: "TVDS")

  def test_a_record_version_other_than_one_is_rejected =
    assert_finds [[:misfit, :devs_record, :version]], changed(TABLE.fetch(:devs_record), version: 2)

  def test_a_second_reserved_word_is_rejected =
    assert_finds [[:misfit, :devs_record, :reserved_words]], changed(TABLE.fetch(:devs_record), reserved_words: 2)

  def test_a_field_wider_than_a_word_is_rejected = assert_finds [[:misfit, :devs_field, :width]], changed(pad, width: 33)

  def test_a_field_of_no_words_is_rejected = assert_finds [[:misfit, :devs_field, :count]], changed(pad, count: 0)

  def test_two_flag_bits_with_one_name_are_rejected =
    assert_finds [[:duplicate, :devs_bit, { device: :disk_controller, field: :flags, name: :reset_condition }]],
                 changed(interrupt_request, name: :reset_condition)

  # ---- Coverage ----

  # Every constraint is named in the expected findings of some case: the
  # first argument of an assert_finds, which is written on its line.
  def test_every_constraint_has_a_case
    code = File.read(__FILE__)
    named = [*code.scan(/%i\[([^\]]*)\]/).flatten.flat_map(&:split), *code.scan(/assert_finds \[:(\w+)\]/).flatten]
    labels = RULES.scan(/^forbid (\w+)/).flatten
    refute_empty labels
    assert_equal [], labels - named, "a constraint without a case"
  end

  private

  # The one stated row of relation with the key's values.
  def stated(relation, **key) = TABLE.fetch(relation, **key)

  # A database holding a row of relation, and that row: a stated row, or,
  # for a relation the table leaves empty, one added with what it needs
  # to draw no finding (a citation by bytes needs a document cited so).
  def base_row(relation)
    row = TABLE.rows(relation.name).first
    return [TABLE, row] if row

    added, *needed = {
      cite_bytes: [fresh(:cite_bytes, fact: SYNC, doc: :bytes_doc, first: 0, last: 1),
                   fresh(:document, doc: :bytes_doc, title: "A document cited by bytes"),
                   fresh(:commit, doc: :bytes_doc, commit: "0" * 40), fresh(:cites_by, doc: :bytes_doc, form: :bytes)],
      census: [fresh(:census, fact: SYNC, text: "No program reads it.")],
      rule: [fresh(:rule, fact: SYNC, text: "It follows from the register map.")],
      derived_from: [fresh(:derived_from, fact: SYNC, source: :reg_tv_sync_data)],
      note: [fresh(:note, fact: SYNC, text: "A note.")]
    }.fetch(relation.name)
    [TABLE.with(added, *needed), added]
  end

  # The table with row's columns changed.
  def changed(row, **columns) = TABLE.replace(row, row.with(**columns))

  def disk_file = stated(:release_file, doc: :disk)
  def usim_cites = TABLE.rows(:cite_file, fact: SYNC, doc: :usim).to_a
  def without_safety = TABLE.without(stated(:safety, fact: SYNC))
  def sync_pointer = stated(:devs_field, device: :tv, name: :sync_pointer)
  def sync_bound = stated(:devs_bound, device: :tv, field: :sync_pointer)
  def pad = stated(:devs_field, device: :tv, name: :pad)
  def chaosnet_block = stated(:devs_block, device: :chaosnet)
  def interrupt_request = stated(:devs_bit, device: :disk_controller, field: :flags, name: :interrupt_request)

  # database with the entry's default basis replaced by basis.
  def with_basis(basis, database) =
    database.fetch(:default_basis, fact: SYNC).then { database.replace(_1, _1.with(basis:)) }

  # database with the entry's usim citations replaced by one of the disk
  # document.
  def cites_moved_off_usim(database) =
    database.without(*usim_cites).with(fresh(:cite_lines, fact: SYNC, doc: :disk, first: 1, last: 2))
end
