# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/state_layout"
require_relative "strata_findings"

# The layout facts of state image version 3 and their generator: every
# byte of a layout in exactly one field, the contract's tables in
# agreement, and the C tables the readers take. Each constraint of
# strata/rules/state-image.dl, and each declaration that stands for a
# check, has an edit of the checked table that draws it
# (docs/profile-datalog.md): the edit is made in memory to the one database
# the facts files give, and the case names the complete list of findings
# it draws, so an edit that also breaks something else fails. A
# declaration's finding skips the constraints that depend on its relation
# (LANGUAGE.md R50), so such a case cannot show that its edit breaks no
# constraint. width and field_type are stated in the rules file, which no
# edit reaches.
class TestStateLayout < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  PROGRAM = LM::StateLayout.program(PROFILE)
  TABLE = LM::StateLayout.database(PROFILE, program: PROGRAM)
  RULES = File.read(File.join(PROFILE, "strata", "rules", "state-image.dl")).freeze
  CONTRACT = File.read(File.expand_path("../../docs/state-contract.md", __dir__)).freeze
  MODEL = LM::StateLayout.load(PROFILE, database: TABLE)

  def test_the_table_has_no_findings = assert_finds [], TABLE

  def test_the_layout_facts_agree_with_the_contract_tables
    LM::StateLayout.check_contract(MODEL, CONTRACT)
    assert_equal 384, MODEL.layout("cpu").bytes
    assert_equal 180_368, MODEL.devs.bytes
  end

  def test_a_nested_layout_expands_into_prefixed_fields_at_its_offset
    band = MODEL.layout("idnt").fields.find { _1.name == "band_sha256" }
    assert_equal [80, 32, "any"], [band.offset, band.size, band.kind]
    member = MODEL.layout("idnt").top.find { _1.name == "band" }
    assert_equal ["layout", 64, 48], [member.type, member.offset, member.size]
  end

  def test_a_table_with_findings_is_not_loaded
    rejected = assert_raises(Strata::Rejected) { LM::StateLayout.load(PROFILE, database: TABLE.without(cpu_upc_mask)) }
    assert_equal [:one_kind], rejected.findings.map { summary(_1) }
  end

  # ---- Declarations ----

  def test_a_missing_image_version_is_rejected =
    assert_finds [[:missing, :image_version, {}]], TABLE.without(TABLE.fetch(:image_version))

  def test_a_second_image_version_is_rejected =
    assert_finds [[:duplicate, :image_version, {}]], TABLE.with(fresh(:image_version, version: 4))

  def test_an_image_version_of_zero_is_rejected =
    assert_finds [[:misfit, :image_version, :version]], changed(TABLE.fetch(:image_version), version: 0)

  def test_two_sections_of_one_tag_are_rejected =
    assert_finds [[:duplicate, :section, { tag: "END" }]], TABLE.with(fresh(:section, tag: "END", ordinal: 11))

  def test_two_sections_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :section, { ordinal: 10 }]], changed(section("DEVS"), ordinal: 10)

  def test_a_section_ordinal_past_its_range_is_rejected =
    assert_finds [[:misfit, :section, :ordinal]], changed(section("END"), ordinal: 256)

  def test_a_section_with_two_layouts_is_rejected =
    assert_finds [[:duplicate, :section_layout, { tag: "END" }]], TABLE.with(fresh(:section_layout, tag: "END", layout: :cpu))

  def test_a_layout_of_an_undeclared_section_is_rejected =
    assert_finds [[:dangling, :section_layout, :tag]], changed(section_layout("END"), tag: "FIN")

  def test_a_section_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :section_layout, :layout]], changed(section_layout("END"), layout: :fin)

  def test_an_optional_section_that_is_not_declared_is_rejected =
    assert_finds [[:dangling, :optional_section, :tag]], changed(TABLE.fetch(:optional_section, tag: "IMEM"), tag: "IMEX")

  def test_a_device_section_that_is_not_declared_is_rejected =
    assert_finds [[:dangling, :devs_section, :tag]], changed(TABLE.fetch(:devs_section), tag: "DEVX")

  def test_two_layouts_of_one_name_are_rejected =
    assert_finds [[:duplicate, :layout, { name: :end }]], TABLE.with(fresh(:layout, name: :end, ordinal: 15))

  def test_two_layouts_at_one_ordinal_are_rejected =
    assert_finds [[:duplicate, :layout, { ordinal: 13 }]], changed(layout(:end), ordinal: 13)

  def test_a_layout_ordinal_past_its_range_is_rejected =
    assert_finds [[:misfit, :layout, :ordinal]], changed(layout(:end), ordinal: 256)

  def test_a_layout_with_two_contract_tables_is_rejected =
    assert_finds [[:duplicate, :contract_table, { layout: :header }]],
                 TABLE.with(fresh(:contract_table, layout: :header, table: 99))

  def test_two_layouts_of_one_contract_table_are_rejected =
    assert_finds [[:duplicate, :contract_table, { table: 1 }]], changed(contract_table(:section), table: 1)

  def test_a_contract_table_of_zero_is_rejected =
    assert_finds [[:misfit, :contract_table, :table]], changed(contract_table(:header), table: 0)

  def test_a_contract_table_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :contract_table, :layout]], changed(contract_table(:header), layout: :heading)

  def test_a_layout_with_two_record_lists_is_rejected =
    assert_finds [[:duplicate, :records, { layout: :pmem }]], TABLE.with(fresh(:records, layout: :pmem, offset: 16, record: :block))

  def test_a_record_layout_that_is_not_declared_is_rejected =
    assert_finds [[:dangling, :records, :record]], changed(TABLE.fetch(:records, layout: :pmem), record: :frames)

  def test_two_fields_of_one_name_are_rejected =
    assert_finds [[:duplicate, :field, { layout: :cpu, name: :mode }]], changed(field(:cpu, :md_due), name: :mode)

  def test_an_unknown_field_type_is_rejected =
    assert_finds [[:dangling, :field, :type]], changed(field(:cpu, :oa), type: :u128)

  def test_a_field_of_no_elements_is_rejected =
    assert_finds [[:misfit, :field, :count]], changed(field(:cpu, :upc), count: 0)

  def test_a_field_past_the_largest_offset_is_rejected =
    assert_finds [[:misfit, :field, :offset]], changed(field(:end, :sha256), offset: 16_777_216)

  def test_a_byte_string_of_two_byte_counts_is_rejected =
    assert_finds [[:duplicate, :byte_string, { layout: :end, name: :sha256 }]],
                 TABLE.with(fresh(:byte_string, layout: :end, name: :sha256, bytes: 16))

  def test_a_byte_string_of_no_bytes_is_rejected =
    assert_finds [[:misfit, :byte_string, :bytes]], changed(TABLE.fetch(:byte_string, layout: :end, name: :sha256), bytes: 0)

  def test_a_nested_layout_that_is_not_declared_is_rejected =
    assert_finds [[:dangling, :nested, :sub]], changed(nested(:idnt, :band), sub: :partitio)

  def test_two_nested_layouts_of_one_name_are_rejected =
    assert_finds [[:duplicate, :nested, { layout: :idnt, name: :band }]], changed(nested(:idnt, :microload), name: :band)

  def test_a_field_with_two_masks_is_rejected =
    assert_finds [[:duplicate, :value, { layout: :cpu, name: :upc }]], TABLE.with(cpu_upc_mask.with(mask: 0o7777))

  def test_a_mask_past_53_bits_is_rejected =
    assert_finds [[:misfit, :value, :mask]], changed(cpu_upc_mask, mask: 1 << 53)

  def test_a_field_with_two_rules_is_rejected =
    assert_finds [[:duplicate, :checked, { layout: :end, name: :sha256 }]],
                 TABLE.with(fresh(:checked, layout: :end, name: :sha256, rule: "D2"))

  def test_a_reserved_field_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :reserved, :layout]], changed(TABLE.fetch(:reserved, layout: :idnt), layout: :ident)

  def test_an_any_field_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :any, :layout]], changed(TABLE.fetch(:any, layout: :idnt), layout: :ident)

  def test_a_record_list_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :records, :layout]], changed(TABLE.fetch(:records, layout: :pmem), layout: :pmen)

  def test_a_record_list_past_the_largest_offset_is_rejected =
    assert_finds [[:misfit, :records, :offset]], changed(TABLE.fetch(:records, layout: :pmem), offset: 16_777_216)

  def test_a_field_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :field, :layout]], changed(field(:end, :sha256), layout: :ending)

  def test_a_byte_count_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :byte_string, :layout]],
                 changed(TABLE.fetch(:byte_string, layout: :end, name: :sha256), layout: :ending)

  def test_a_nested_layout_in_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :nested, :layout]], changed(nested(:idnt, :band), layout: :ident)

  def test_a_nested_layout_past_the_largest_offset_is_rejected =
    assert_finds [[:misfit, :nested, :offset]], changed(nested(:idnt, :band), offset: 16_777_216)

  def test_a_mask_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :value, :layout]], changed(cpu_upc_mask, layout: :cpo)

  def test_a_rule_of_an_undeclared_layout_is_rejected =
    assert_finds [[:dangling, :checked, :layout]], changed(TABLE.fetch(:checked, layout: :end, name: :sha256), layout: :ending)

  # The nested partition's last field, at 16, lies past the largest offset
  # once expanded.
  def test_an_expanded_field_past_the_largest_offset_is_rejected =
    assert_finds [[:misfit, :flat, :offset]], changed(nested(:idnt, :microload), offset: 16_777_200)

  # A field before the record list, whose offset fixes the size.
  def test_a_member_larger_than_a_member_may_be_is_rejected =
    assert_finds [[:misfit, :top, :bytes]], changed(field(:pmem, :reserved), count: 5_000_000)

  def test_a_layout_without_fields_is_rejected =
    assert_finds [[:missing, :lsize, { layout: :empty }]], TABLE.with(fresh(:layout, name: :empty, ordinal: 15))

  def test_two_expanded_fields_with_one_name_are_rejected =
    assert_finds [[:duplicate, :flat, { layout: :idnt, name: "band_name" }]],
                 TABLE.with(fresh(:field, layout: :idnt, name: :band_name, offset: 256, type: :u32, count: 1),
                            fresh(:any, layout: :idnt, name: :band_name))

  # An integer field given a byte count other than its width's has two
  # sizes; bytes_string, which does not read sizes, reports it too.
  def test_a_field_with_two_sizes_is_rejected =
    assert_finds [[:duplicate, :size, { layout: :cpu, name: :flags }], :bytes_string],
                 TABLE.with(fresh(:byte_string, layout: :cpu, name: :flags, bytes: 8))

  # A field and a nested layout of one name and of two extents are two
  # members of one name; one_member, which does not read members,
  # reports it too.
  def test_two_members_of_one_name_are_rejected =
    assert_finds [[:duplicate, :top, { layout: :idnt, name: :band }], :one_member],
                 TABLE.with(fresh(:field, layout: :idnt, name: :band, offset: 64, type: :bytes, count: 1),
                            fresh(:byte_string, layout: :idnt, name: :band, bytes: 8), fresh(:any, layout: :idnt, name: :band))

  # The layout's size is the first relation past its range; the members
  # (top), derived from it, are skipped.
  def test_a_layout_larger_than_a_size_may_be_is_rejected =
    assert_finds [[:misfit, :lsize, :bytes]], changed(field(:block, :bytes), type: :u64, count: 16_777_215)

  # ---- Constraints ----

  def test_a_gap_in_the_section_order_is_rejected =
    assert_finds [:section_order], changed(section("END"), ordinal: 11)

  def test_a_gap_in_the_layout_order_is_rejected =
    assert_finds [:layout_order], changed(layout(:end), ordinal: 15)

  def test_a_section_without_a_body_is_rejected =
    assert_finds [:section_empty], TABLE.without(TABLE.fetch(:devs_section))

  def test_a_section_tag_with_a_character_other_than_a_capital_letter_is_rejected =
    assert_finds [:section_tag_letter], with_device_section("E'ND")

  def test_a_section_tag_of_five_letters_is_rejected =
    assert_finds [:section_tag_length], with_device_section("ENDXY")

  def test_an_empty_section_tag_is_rejected =
    assert_finds [:section_tag_length], with_device_section("")

  def test_a_section_with_a_layout_and_the_device_record_is_rejected =
    assert_finds [:section_both], TABLE.with(fresh(:section_layout, tag: "DEVS", layout: :end))

  # With another extent the two members would already be two top rows
  # for one name, which top's declaration refuses.
  def test_a_name_both_field_and_nested_layout_is_rejected =
    assert_finds [:one_member],
                 TABLE.with(fresh(:field, layout: :idnt, name: :band, offset: 64, type: :bytes, count: 1),
                            fresh(:byte_string, layout: :idnt, name: :band, bytes: 48), fresh(:any, layout: :idnt, name: :band))

  def test_a_field_without_a_kind_is_rejected =
    assert_finds [:one_kind], TABLE.without(TABLE.fetch(:any, layout: :idnt, name: :disk_sha256))

  def test_a_field_with_two_kinds_is_rejected =
    assert_finds [:one_kind], TABLE.with(fresh(:reserved, layout: :cpu, name: :flags))

  def test_a_kind_without_a_field_is_rejected =
    assert_finds [:kind_field], TABLE.with(fresh(:any, layout: :cpu, name: :nothing))

  # The last field of its layout, so that without its size it leaves no
  # gap: the layout ends where the field starts.
  def test_a_byte_string_without_a_byte_count_is_rejected =
    assert_finds [:string_bytes], TABLE.without(TABLE.fetch(:byte_string, layout: :idnt, name: :dmem_sha256))

  def test_a_byte_count_on_an_integer_field_is_rejected =
    assert_finds [:bytes_string], TABLE.with(fresh(:byte_string, layout: :cpu, name: :flags, bytes: 4))

  def test_a_mask_on_a_byte_string_is_rejected =
    assert_finds [:value_integer],
                 TABLE.replace(TABLE.fetch(:any, layout: :idnt, name: :disk_sha256),
                               fresh(:value, layout: :idnt, name: :disk_sha256, mask: 1))

  def test_a_mask_wider_than_its_field_is_rejected =
    assert_finds [:mask_fits], changed(cpu_upc_mask, mask: 0o377777)

  # The member that holds the layout extends it past the size its fields
  # give, so the members cannot fill it.
  def test_a_layout_that_contains_itself_is_rejected =
    assert_finds %i[no_cycle fills], TABLE.with(fresh(:nested, layout: :partition, name: :again, offset: 48, sub: :partition))

  def test_a_misaligned_field_is_rejected =
    assert_finds [:aligned],
                 changed(field(:cpu, :md_due), type: :u16).without(field(:cpu, :mode), TABLE.fetch(:value, layout: :cpu, name: :mode))

  def test_two_overlapping_cpu_fields_are_rejected =
    assert_finds [:no_overlap], changed(field(:cpu, :md_due), count: 2)

  def test_a_layout_that_does_not_start_at_byte_zero_is_rejected =
    assert_finds [:starts_at_zero], changed(field(:end, :sha256), offset: 4)

  def test_a_cpu_byte_in_no_field_is_rejected =
    assert_finds [:no_gap], TABLE.without(field(:cpu, :reserved), TABLE.fetch(:reserved, layout: :cpu, name: :reserved))

  def test_a_field_past_the_records_is_rejected =
    assert_finds [:fills], changed(field(:pmem, :reserved), count: 2)

  # The device record is read in the same program: an odd block in the
  # device table fails the state-image load (strata/rules/devices.dl
  # devs_even).
  def test_an_odd_device_block_is_rejected =
    assert_finds [:devs_even],
                 TABLE.without(TABLE.fetch(:devs_field, device: :disk_controller, name: :pad),
                               TABLE.fetch(:devs_reserved, device: :disk_controller, field: :pad))

  def test_every_constraint_has_a_case
    named = File.read(__FILE__).scan(/assert_finds (?:\[:(\w+)\]|%i\[([^\]]*)\])/).flatten.compact.flat_map(&:split)
    assert_equal [], RULES.scan(/^forbid (\w+)/).flatten - named, "a constraint without a case"
  end

  # ---- What a facts file may hold ----

  def test_an_unknown_kind_is_rejected =
    assert_raises(Strata::ProgramError) { PROGRAM.database(text: "anything(layout: :idnt, name: :disk_sha256).") }

  def test_a_value_without_its_mask_is_rejected =
    assert_raises(Strata::ProgramError) { PROGRAM.database(text: "value(layout: :cpu, name: :flags).") }

  # A rule in the facts file could add rows to a relation the rules
  # negate (here every section would have a body).
  def test_a_rule_in_the_facts_file_is_rejected =
    assert_raises(Strata::ParseError) { PROGRAM.database(text: "section_body(tag:) if section(tag:).") }

  # A row of a derived relation stated as a fact would let the members
  # (top) cover byte 111 while the expansion (flat) leaves it out.
  def test_a_derived_row_in_the_facts_file_is_rejected =
    assert_raises(Strata::ProgramError) { PROGRAM.database(text: "top(layout: :cpu, name: :reserved, offset: 111, bytes: 1).") }

  # ---- The contract and the header ----

  def test_a_contract_offset_the_facts_do_not_hold_is_rejected
    moved = CONTRACT.sub("| 102 | u16 dispatch constant |", "| 104 | u16 dispatch constant |")
    error = assert_raises(LM::StateLayout::LayoutError) { LM::StateLayout.check_contract(MODEL, moved) }
    assert_match(/layout cpu/, error.message)
  end

  def test_a_contract_width_the_facts_do_not_hold_is_rejected
    wider = CONTRACT.sub("| 8 | u32 version, 3 |", "| 8 | u64 version, 3 |")
    assert_raises(LM::StateLayout::LayoutError) { LM::StateLayout.check_contract(MODEL, wider) }
  end

  def test_the_generated_header_holds_offsets_tables_and_device_words
    header = LM::Gen::StateLayout.call(model: MODEL)
    assert_includes header, "#define LM_STATE_CPU_UPC_AT 96u\n"
    assert_includes header, "#define LM_STATE_CPU_OPC_COUNT 8u\n"
    assert_includes header, "#define LM_STATE_CPU_INTCTL_MASK UINT64_C(0x3c000000)\n"
    assert_includes header, "#define LM_STATE_DEVS_CHAO_RECEIVE_POINTER 3u\n"
    assert_includes header, "\t{ \"reserved\", 111u, 1u, 1u, LM_STATE_RESERVED, UINT64_C(0x0) },\n"
    assert header.ascii_only?
  end

  private

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = PROGRAM[relation].row.new(**values)

  # The table with row's columns changed.
  def changed(row, **columns) = TABLE.replace(row, row.with(**columns))

  # A section at the next free ordinal, holding the device record so that
  # it has a body: the edit draws only what its tag draws.
  def with_device_section(tag) =
    TABLE.with(fresh(:section, tag:, ordinal: 11), fresh(:devs_section, tag:))

  def section(tag) = TABLE.fetch(:section, tag:)
  def section_layout(tag) = TABLE.fetch(:section_layout, tag:)
  def layout(name) = TABLE.fetch(:layout, name:)
  def contract_table(layout) = TABLE.fetch(:contract_table, layout:)
  def field(layout, name) = TABLE.fetch(:field, layout:, name:)
  def nested(layout, name) = TABLE.fetch(:nested, layout:, name:)
  def cpu_upc_mask = TABLE.fetch(:value, layout: :cpu, name: :upc)
end
