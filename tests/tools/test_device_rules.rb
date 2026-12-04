# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/devices"
require_relative "../../tools/lib/lm/state_layout"
require_relative "fact_text"

# The checks Datalog makes of the device table: each constraint of
# rules/metadata.dl and rules/devices.dl, and each declaration that stands
# for a check, has a hand-broken copy of devices.dl or documents.dl that
# draws it (docs/profile-datalog.md section 7). The export of the
# two-table run state-image reads is the same under every awk at hand and
# both of awklog's evaluators.
class TestDeviceRules < Minitest::Test
  parallelize_me!

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TEXT = { devices: FactText.flatten(File.read(File.join(PROFILE, "devices.dl")), columns: FactText.profile_columns(PROFILE)).freeze,
           documents: FactText.flatten(File.read(File.join(PROFILE, "documents.dl")), columns: FactText.profile_columns(PROFILE)).freeze }.freeze
  USIM_CITES = ['cite_file(reg_tv_sync_address, usim, "tv.c", 282, 288).',
                'cite_file(reg_tv_sync_address, usim, "tv.c", 327, 332).'].freeze
  SAFETY = "safety(reg_tv_sync_address, \"usim returns an uninitialised host word; the model returns 0 so no host " \
           "residue reaches the guest.\")."
  BOUND = "devs_bound(tv, sync_pointer, sync_ram, 4095)."
  SYNC_POINTER = 'devs_field(tv, 1, sync_pointer, 1, 12, 0o7777, "Any value; it indexes sync_ram, whose 4096 ' \
                 'entries (decimal) the mask covers.").'
  PAD = 'devs_field(tv, 5, pad, 1, 32, 0o0, "Reserved: 0. Pads the block to an even number of u32 (devs statement).").'

  # file's text with each [from, to] edit made; every from must occur.
  def edited(file, edits) =
    edits.reduce(TEXT.fetch(file)) do |text, (from, to)|
      from.is_a?(Regexp) ? assert_match(from, text) : assert_includes(text, from)
      text.sub(from, to)
    end

  # The error loading the edited facts raises.
  def rejection(devices: [], documents: [])
    Dir.mktmpdir do |dir|
      files = { devices:, documents: }.to_h do |file, edits|
        path = File.join(dir, "#{file}.dl")
        File.write(path, edited(file, edits))
        [file, path]
      end
      assert_raises(LM::Datalog::Error) { LM::Devices.load(PROFILE, **files) }.message
    end
  end

  def assert_violates(*labels, **edits)
    message = rejection(**edits)
    labels.each { assert_match(/constraint #{_1} violated/, message) }
  end

  # An edit that removes line.
  def without(line) = [line + "\n", ""]

  # An edit that adds line after anchor.
  def adding(anchor, line) = [anchor, "#{anchor}\n#{line}"]

  def test_the_table_loads_and_names_every_cited_entry
    model = LM::Devices.load(PROFILE)
    assert_equal 86, model.entries.size
    assert_equal %i[bus_interface chaosnet disk_controller iob tv], model.devices.map(&:name)
  end

  # ---- Documents ----

  def test_a_document_with_a_release_file_and_a_commit_is_rejected =
    assert_violates("two_sources", documents: [adding('pin(usim, "reference/usim.pin").',
                                                      "release_file(usim, \"sys/usim\", \"#{'0' * 64}\").")])

  def test_a_document_with_no_source_is_rejected =
    assert_violates("no_source", documents: [without(TEXT[:documents][/^commit\(usim, "\h{40}"\)\.$/])])

  def test_a_release_file_outside_sys_is_rejected =
    assert_violates("release_path", documents: [['"sys/doc/disk.text"', '"doc/disk.text"']])

  def test_a_short_digest_is_rejected = assert_violates("digest_length", documents: [['"7e79abe9', '"7e79abe']])

  def test_a_digest_with_a_capital_digit_is_rejected =
    assert_violates("digest_hex", documents: [['"7e79abe9', '"7E79abe9']])

  def test_a_document_without_a_citation_form_is_rejected =
    assert_match(/no row for doc=disk/, rejection(documents: [without("cites_by(disk, lines).")]))

  # ---- Citations ----

  def test_an_uncited_entry_is_rejected =
    assert_violates("cited", devices: [adding(PAD, "behaviour(beh_tv_extra, tv, extra).")])

  def test_a_citation_in_another_form_than_its_documents_is_rejected =
    assert_violates("cites_form", devices: [[USIM_CITES[0], "cite_lines(reg_tv_sync_address, usim, 282, 288)."]])

  def test_a_citation_ending_before_it_starts_is_rejected =
    assert_violates("range_order", devices: [['"tv.c", 282, 288', '"tv.c", 288, 282']])

  def test_a_citation_of_line_zero_is_rejected =
    assert_match(/outside 1\.\.10000000/, rejection(devices: [['"tv.c", 282, 288', '"tv.c", 0, 288']]))

  def test_a_citation_of_an_unknown_document_is_rejected =
    assert_match(/nodoc/, rejection(devices: [[USIM_CITES[0], "cite_lines(reg_tv_sync_address, nodoc, 282, 288)."]]))

  # ---- Marks ----

  def test_an_unproven_entry_without_its_experiment_is_rejected =
    assert_violates("confirm_needed", devices: [without('confirm(reg_tv_sync_address, "H11: the TV control ' \
                                                        'schematic; H19 shows whether the guest reads it").')])

  def test_an_unproven_entry_without_its_default_is_rejected =
    assert_violates("default_needed", devices: [without('default(reg_tv_sync_address, "A read gives 0 with Xbus NXM.").')])

  def test_a_settled_entry_with_marks_is_rejected =
    assert_violates("settled_confirm", "settled_default", "settled_basis", "settled_discrepancy", "settled_safety",
                    "disputed", devices: [without("status(reg_tv_sync_address, unverified).")])

  def test_an_unknown_status_is_rejected =
    assert_match(/settled/, rejection(devices: [["status(reg_tv_sync_address, unverified).",
                                                 "status(reg_tv_sync_address, settled)."]]))

  def test_a_derived_entry_is_rejected_in_the_device_table =
    assert_violates("no_derived", "derived_rule", "derived_sources", "disputed",
                    devices: [["status(reg_tv_sync_address, unverified).", "status(reg_tv_sync_address, derived)."]])

  def test_an_unproven_entry_without_a_basis_is_rejected =
    assert_violates("basis_needed", "disputed_basis", "safety_reason",
                    devices: [without("default_basis(reg_tv_sync_address, safety).")])

  def test_the_safety_basis_without_a_reason_is_rejected = assert_violates("safety_basis", devices: [without(SAFETY)])

  def test_the_usim_basis_without_a_usim_citation_is_rejected =
    assert_violates("usim_basis", devices: [*cites_moved_off_usim, without(SAFETY), basis("usim")])

  def test_the_unused_basis_without_a_census_is_rejected =
    assert_violates("unused_basis", devices: [without(SAFETY), basis("unused")])

  def test_documents_agree_with_a_discrepancy_is_rejected =
    assert_violates("agree_basis", devices: [without(SAFETY), basis("documents_agree")])

  def test_a_deviation_without_usims_behaviour_is_rejected =
    assert_violates("deviation_basis", devices: [without(SAFETY), basis("deviation"), discrepancy_removed])

  def test_an_oracle_only_entry_without_a_usim_citation_is_rejected =
    assert_violates("oracle_usim", devices: [*cites_moved_off_usim, ["status(reg_tv_sync_address, unverified).",
                                                                     "status(reg_tv_sync_address, oracle_only)."]])

  def test_an_empty_text_is_rejected =
    assert_violates("blank", devices: [['default(reg_tv_sync_address, "A read gives 0 with Xbus NXM.")',
                                        'default(reg_tv_sync_address, "")']])

  def test_a_text_starting_with_a_blank_is_rejected =
    assert_violates("blank_start", devices: [['default(reg_tv_sync_address, "A read', 'default(reg_tv_sync_address, " A read']])

  def test_a_record_rule_ending_with_a_blank_is_rejected =
    assert_violates("blank_end", devices: [["the mask covers.\")", "the mask covers.\\t\")"]])

  # ---- Entries ----

  def test_two_entries_of_one_list_with_one_name_are_rejected =
    assert_match(/2 rows for \(device, name\)|2 rows for device=disk_controller, name=power_on/,
                 rejection(devices: [adding(PAD, "behaviour(beh_dup, disk_controller, power_on).")]))

  def test_one_id_in_two_relations_is_rejected =
    assert_match(/fact: 2 rows/, rejection(devices: [adding(PAD, "interrupt(beh_disk_controller_power_on, power_on).")]))

  def test_a_register_ending_before_it_starts_is_rejected =
    assert_violates("register_backwards", devices: [["register_last(reg_tv_memory, 0o17077777).",
                                                     "register_last(reg_tv_memory, 0o16777777)."]])

  def test_two_registers_sharing_an_address_are_rejected =
    assert_violates("register_overlap", devices: [["register(reg_tv_mode, tv, mode, 0o17377760,",
                                                   "register(reg_tv_mode, tv, mode, 0o17377762,"]])

  def test_a_unibus_register_at_an_odd_address_is_rejected =
    assert_violates("unibus_aligned", devices: [["chaosnet, csr, 0o764140,", "chaosnet, csr, 0o764141,"]])

  def test_a_unibus_register_ending_at_an_odd_address_is_rejected =
    assert_violates("unibus_aligned_last", devices: [adding("register_devs(reg_chaosnet_csr, flags).",
                                                            "register_last(reg_chaosnet_csr, 0o764141).")])

  # ---- The device record ----

  def test_a_device_without_a_block_is_rejected =
    assert_match(/no row for device=chaosnet/, rejection(devices: [without('devs_block(chaosnet, "CHAO", 4).')]))

  def test_a_gap_in_the_block_order_is_rejected =
    assert_violates("block_order", devices: [['devs_block(chaosnet, "CHAO", 4).', 'devs_block(chaosnet, "CHAO", 5).']])

  def test_a_five_letter_tag_is_rejected = assert_violates("tag_length", devices: [['"CHAO", 4', '"CHAOS", 4']])

  def test_a_tag_with_a_small_letter_is_rejected = assert_violates("tag_letter", devices: [['"CHAO", 4', '"ChAO", 4']])

  def test_a_gap_in_the_field_order_is_rejected =
    assert_violates("field_order", devices: [["devs_field(tv, 5, pad,", "devs_field(tv, 6, pad,"]])

  def test_an_odd_device_block_is_rejected =
    assert_violates("devs_even", devices: [without(PAD), without("devs_reserved(tv, pad).")])

  def test_a_mask_wider_than_its_field_is_rejected =
    assert_violates("devs_mask_fits", devices: [[SYNC_POINTER, SYNC_POINTER.sub("0o7777", "0o17777")]])

  def test_a_reserved_mark_without_its_field_is_rejected =
    assert_violates("reserved_field", devices: [adding(PAD, "devs_reserved(tv, nothing).")])

  def test_a_reserved_field_that_may_be_set_is_rejected = assert_violates("reserved_zero", devices: [[PAD, PAD.sub("0o0", "0o1")]])

  def test_a_reserved_buffer_is_rejected =
    assert_violates("reserved_single", devices: [[PAD, PAD.sub("pad, 1, 32", "pad, 2, 32")]])

  def test_a_flag_bit_without_its_field_is_rejected =
    assert_violates("bit_field", devices: [adding(PAD, "devs_bit(tv, nothing, 0, flag).")])

  def test_a_flag_bit_past_the_width_is_rejected =
    assert_violates("bit_width", devices: [["devs_bit(disk_controller, flags, 1, interrupt_request).",
                                            "devs_bit(disk_controller, flags, 9, interrupt_request)."]])

  def test_two_flag_bits_at_one_position_are_rejected =
    assert_match(/2 rows/, rejection(devices: [["devs_bit(disk_controller, flags, 1, interrupt_request).",
                                                "devs_bit(disk_controller, flags, 0, interrupt_request)."]]))

  def test_a_field_no_register_holds_is_rejected =
    assert_violates("field_unused", devices: [adding(PAD, 'devs_field(tv, 6, spare, 1, 32, 0o0, "Unused.").')])

  def test_a_register_naming_a_field_its_device_lacks_is_rejected =
    assert_violates("register_field", devices: [adding("register_devs(reg_tv_sync_address, sync_pointer).",
                                                       "register_devs(reg_tv_sync_address, nothing).")])

  def test_a_register_naming_a_reserved_field_is_rejected =
    assert_violates("register_reserved", devices: [adding("register_devs(reg_tv_sync_address, sync_pointer).",
                                                          "register_devs(reg_tv_sync_address, pad).")])

  def test_a_bound_without_its_field_is_rejected =
    assert_violates("bound_field", devices: [adding(PAD, "devs_bound(tv, nothing, sync_ram, 1).")])

  def test_a_bound_on_a_field_that_is_no_buffer_is_rejected =
    assert_violates("bound_buffer", devices: [[BOUND, "devs_bound(tv, sync_pointer, mode, 1)."]])

  def test_a_bound_past_the_buffer_is_rejected =
    assert_violates("bound_length", devices: [["devs_bound(chaosnet, receive_size, receive_buffer, 4096).",
                                               "devs_bound(chaosnet, receive_size, receive_buffer, 4097)."]])

  def test_a_bound_the_mask_cannot_reach_is_rejected =
    assert_violates("bound_mask", devices: [[SYNC_POINTER, SYNC_POINTER.sub("0o7777", "0o3777")]])

  def test_a_bound_its_rule_does_not_state_is_rejected =
    assert_violates("bound_rule", devices: [[SYNC_POINTER, SYNC_POINTER.sub(/"Any value; .*"/, '"Any value."')]])

  def test_a_buffer_without_a_checked_index_is_rejected = assert_violates("buffer_unreached", devices: [without(BOUND)])

  def test_two_blocks_with_one_tag_are_rejected =
    assert_match(/2 rows for tag=/, rejection(devices: [['"CHAO", 4', '"TVDS", 4']]))

  def test_a_record_version_other_than_one_is_rejected =
    assert_match(/outside 1\.\.1/, rejection(devices: [["devs_record(1, 1,", "devs_record(2, 1,"]]))

  def test_a_second_reserved_word_is_rejected =
    assert_match(/outside 1\.\.1/, rejection(devices: [["devs_record(1, 1,", "devs_record(1, 2,"]]))

  def test_a_field_wider_than_a_word_is_rejected =
    assert_match(/outside 1\.\.32/, rejection(devices: [[PAD, PAD.sub("pad, 1, 32", "pad, 1, 33")]]))

  def test_a_field_of_no_words_is_rejected =
    assert_match(/outside 1\.\.65536/, rejection(devices: [[PAD, PAD.sub("pad, 1, 32", "pad, 0, 32")]]))

  def test_two_flag_bits_with_one_name_are_rejected =
    assert_match(/2 rows/, rejection(devices: [["devs_bit(disk_controller, flags, 1, interrupt_request).",
                                                "devs_bit(disk_controller, flags, 1, reset_condition)."]]))

  # ---- The loader ----

  # A cited relation the rules leave out of fact would escape cited and
  # every rule over fact; the loader refuses its rows.
  def test_an_id_row_without_its_fact_row_is_rejected
    Dir.mktmpdir do |dir|
      facts, rules = %w[facts rules].map { File.join(dir, "#{_1}.dl") }
      File.write(facts, "thing(a).\n")
      File.write(rules, "#decl fact(name: symbol, relation: symbol).\n#decl thing(id: symbol).\n")
      error = assert_raises(LM::Datalog::Error) do
        LM::Datalog.load(facts: [facts], rules: [rules], stated: %w[thing], columns: {})
      end
      assert_match(/thing\(a, \.\.\.\) has no row fact\(a, thing\)/, error.message)
    end
  end

  # The export of the run state-image's loader makes, both tables in one
  # program, is a pure function of the files.
  def test_the_two_table_export_is_the_same_under_every_awk_and_evaluator
    files = [File.join(PROFILE, "state-image.dl"), *LM::Devices.facts(PROFILE),
             File.join(PROFILE, "rules", "state-image.dl"), *LM::Devices.rules(PROFILE)]
    awks = %w[awk mawk gawk].select { |awk| ENV.fetch("PATH").split(File::PATH_SEPARATOR).any? { File.executable?(File.join(_1, awk)) } }
    runs = awks.map { LM::Datalog.export(files, awk: _1) } +
           [%w[-D naive], %w[-I]].map { LM::Datalog.export(files, flags: _1) }
    assert_equal [runs.first], runs.uniq
    assert_match(/^devs_start\/3\t33$/, runs.first)
  end

  private

  def basis(name) = ["default_basis(reg_tv_sync_address, safety).", "default_basis(reg_tv_sync_address, #{name})."]

  def discrepancy_removed = [/^discrepancy\(reg_tv_sync_address, .*\n/, ""]

  def cites_moved_off_usim = USIM_CITES.map { [_1, "cite_lines(reg_tv_sync_address, disk, 1, 2)."] }
end
