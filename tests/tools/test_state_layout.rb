# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/gen/state_layout"
require_relative "fact_text"

# The layout facts of state image version 3 and their generator: every
# byte of a layout in exactly one field, the contract's tables in
# agreement, and the C tables the readers take. Each constraint of
# rules/state-image.dl has a hand-broken copy of the facts that draws its
# label (docs/profile-datalog.md section 7), and the export is the same
# under every awk at hand and both of awklog's evaluators.
class TestStateLayout < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  FACTS = File.join(PROFILE, "state-image.dl")
  RULES = File.join(PROFILE, "rules", "state-image.dl")
  # The facts one per line (FactText), as the cases edit them.
  COLUMNS = FactText.profile_columns(PROFILE)
  TEXT = FactText.flatten(File.read(FACTS), columns: COLUMNS).freeze
  CONTRACT = File.read(File.expand_path("../../docs/state-contract.md", __dir__)).freeze
  MODEL = LM::StateLayout.load(PROFILE)

  # The facts with each [from, to] edit made; every from must occur.
  def edited(*edits) =
    edits.reduce(TEXT) do |text, (from, to)|
      assert_includes text, from
      text.sub(from, to)
    end

  # The error loading the edited facts raises.
  def rejection(*edits)
    Dir.mktmpdir do |dir|
      facts = File.join(dir, "state-image.dl")
      File.write(facts, edited(*edits))
      assert_raises(LM::Datalog::Error) { LM::StateLayout.load(PROFILE, facts:) }.message
    end
  end

  def assert_violates(label, detail, *edits) =
    assert_match(/constraint #{label} violated: #{Regexp.escape(detail)}/, rejection(*edits))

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

  def test_a_cpu_byte_in_no_field_is_rejected
    assert_violates "no_gap", "L=cpu, E=111, S=384", ["field(cpu, reserved, 111, u8, 1).\nreserved(cpu, reserved).\n", ""]
  end

  def test_two_overlapping_cpu_fields_are_rejected
    assert_violates "no_overlap", "L=cpu, A=md_due, OA=109, BA=2, B=mode, OB=110",
                    ["field(cpu, md_due, 109, u8, 1).", "field(cpu, md_due, 109, u16, 1)."]
  end

  def test_a_field_past_the_records_is_rejected
    assert_violates "fills", "L=pmem, S=16, M=20", ["field(pmem, reserved, 12, u32, 1).", "field(pmem, reserved, 12, u32, 2)."]
  end

  def test_a_layout_that_does_not_start_at_byte_zero_is_rejected
    assert_violates "starts_at_zero", "L=end", ["field(end, sha256, 0, bytes, 1).", "field(end, sha256, 4, bytes, 1)."]
  end

  def test_a_misaligned_field_is_rejected
    assert_violates "aligned", 'L=cpu, N="md_due", O=109',
                    ["field(cpu, md_due, 109, u8, 1).", "field(cpu, md_due, 109, u16, 1)."],
                    ["field(cpu, mode, 110, u8, 1).\nvalue(cpu, mode, 0o377).\n", ""]
  end

  def test_a_mask_wider_than_its_field_is_rejected
    assert_violates "mask_fits", 'L=cpu, N=upc, M=131071, S=2, MO="377777"', ["value(cpu, upc, 0o37777).", "value(cpu, upc, 0o377777)."]
  end

  def test_a_mask_on_a_byte_string_is_rejected
    assert_violates "value_integer", "L=idnt, N=disk_sha256", ["any(idnt, disk_sha256).", "value(idnt, disk_sha256, 0o1)."]
  end

  def test_a_layout_that_contains_itself_is_rejected
    assert_violates "no_cycle", "L=partition", ["sha256, 16, bytes, 1).", "sha256, 16, bytes, 1).\nnested(partition, again, 48, partition)."]
  end

  def test_a_nested_layout_that_is_not_declared_is_rejected
    assert_match(/partitio is not a value of layout \(column sub\)/,
                 rejection(["nested(idnt, band, 64, partition).", "nested(idnt, band, 64, partitio)."]))
  end

  def test_a_layout_without_fields_is_rejected
    assert_match(/lsize: no row for layout=empty \(one per layout\)/, rejection(["layout(end, 14).", "layout(end, 14).\nlayout(empty, 15)."]))
  end

  def test_a_field_without_a_kind_is_rejected
    assert_violates "one_kind", "L=idnt, N=disk_sha256, K=0", ["any(idnt, disk_sha256).\n", ""]
  end

  def test_a_field_with_two_kinds_is_rejected
    assert_violates "one_kind", "L=cpu, N=flags, K=2", ["value(cpu, flags, 0o1).", "value(cpu, flags, 0o1).\nreserved(cpu, flags)."]
  end

  def test_a_kind_without_a_field_is_rejected
    assert_violates "kind_field", "L=cpu, N=nothing", ["value(cpu, flags, 0o1).", "value(cpu, flags, 0o1).\nany(cpu, nothing)."]
  end

  def test_an_unknown_kind_is_rejected
    assert_match(/holds only facts of .* and comments: "anything\(idnt/, rejection(["any(idnt, disk_sha256).", "anything(idnt, disk_sha256)."]))
  end

  # With another extent the two members would already be two top rows
  # for one name, which top's declaration refuses.
  def test_a_name_both_field_and_nested_layout_is_rejected
    assert_violates "one_member", "L=idnt, N=band",
                    ["nested(idnt, band, 64, partition).",
                     "nested(idnt, band, 64, partition).\nfield(idnt, band, 64, bytes, 1).\nbyte_string(idnt, band, 48).\nany(idnt, band)."]
  end

  def test_a_byte_string_without_a_byte_count_is_rejected
    assert_violates "string_bytes", "L=header, N=magic", ["byte_string(header, magic, 8).\n", ""]
  end

  def test_a_byte_count_on_an_integer_field_is_rejected
    assert_violates "bytes_string", "L=cpu, N=flags",
                    ["value(cpu, flags, 0o1).", "value(cpu, flags, 0o1).\nbyte_string(cpu, flags, 4)."]
  end

  def test_a_gap_in_the_section_order_is_rejected
    assert_violates "section_order", "I=11", ['section("END", 10).', 'section("END", 11).']
  end

  def test_a_gap_in_the_layout_order_is_rejected
    assert_violates "layout_order", "I=15", ["layout(end, 14).", "layout(end, 15)."]
  end

  def test_a_section_without_a_body_is_rejected
    assert_violates "section_empty", 'T="DEVS"', ["devs_section(\"DEVS\").\n", ""]
  end

  def test_a_section_with_a_layout_and_the_device_record_is_rejected
    assert_violates "section_both", 'T="DEVS"', ['devs_section("DEVS").', "devs_section(\"DEVS\").\nsection_layout(\"DEVS\", end)."]
  end

  def test_two_expanded_fields_with_one_name_are_rejected
    assert_match(/flat: 2 rows for layout=idnt, name="band_name" \(lone per \(layout, name\)\)/,
                 rejection(["nested(idnt, band, 64, partition).", "nested(idnt, band, 64, partition).\nfield(idnt, band_name, 256, u32, 1).\nany(idnt, band_name)."]))
  end

  def test_an_unknown_field_type_is_rejected
    assert_match(/u128 is not a value of field_type \(column type\)/,
                 rejection(["field(cpu, oa, 48, u64, 1).", "field(cpu, oa, 48, u128, 1)."]))
  end

  def test_a_missing_image_version_is_rejected
    assert_match(/image_version: no row \(one\)/, rejection(["image_version(3).\n", ""]))
  end

  def test_a_value_without_its_mask_is_rejected
    assert_match(%r{value/2 has no declaration, and -T requires one},
                 rejection(["value(cpu, flags, 0o1).", "value(cpu, flags)."]))
  end

  # A rule in the facts file could add rows to a relation the rules
  # negate (here every section would have a body), so the loader refuses
  # anything in it but facts and comments.
  def test_a_rule_in_the_facts_file_is_rejected
    assert_match(/a facts file holds only facts of .* and comments/,
                 rejection(['devs_section("DEVS").', "section_body(T) :- section(T, _)."]))
  end

  # A row of a derived relation stated as a fact would let the members
  # (top) cover byte 111 while the expansion (flat) leaves it out.
  def test_a_derived_row_in_the_facts_file_is_rejected
    assert_match(/a facts file holds only facts of .* and comments: "top\(cpu, reserved, 111, 1\)\."/,
                 rejection(["field(cpu, reserved, 111, u8, 1).\nreserved(cpu, reserved).", "top(cpu, reserved, 111, 1)."]))
  end

  # The device record is read in the same run: an odd block in
  # devices.dl fails the state-image load (rules/devices.dl devs_even).
  def test_an_odd_device_block_is_rejected
    Dir.mktmpdir do |dir|
      devices = File.join(dir, "devices.dl")
      File.write(devices, FactText.flatten(File.read(File.join(PROFILE, "devices.dl")), columns: COLUMNS)
                                .sub(/^devs_field\(disk_controller, 5, pad, .*\n/, "").sub("devs_reserved(disk_controller, pad).\n", ""))
      error = assert_raises(LM::Datalog::Error) { LM::StateLayout.load(PROFILE, devices:) }
      assert_match(/constraint devs_even violated: D=disk_controller/, error.message)
    end
  end

  def test_a_contract_offset_the_facts_do_not_hold_is_rejected
    moved = CONTRACT.sub("| 102 | u16 dispatch constant |", "| 104 | u16 dispatch constant |")
    error = assert_raises(LM::StateLayout::LayoutError) { LM::StateLayout.check_contract(MODEL, moved) }
    assert_match(/layout cpu/, error.message)
  end

  def test_a_contract_width_the_facts_do_not_hold_is_rejected
    wider = CONTRACT.sub("| 8 | u32 version, 3 |", "| 8 | u64 version, 3 |")
    assert_raises(LM::StateLayout::LayoutError) { LM::StateLayout.check_contract(MODEL, wider) }
  end

  # The export is a pure function of the files: the same under every awk
  # found on PATH and under awklog's reference evaluator and unindexed
  # joins.
  def test_the_export_is_the_same_under_every_awk_and_evaluator
    awks = %w[awk mawk gawk].select { |awk| ENV.fetch("PATH").split(File::PATH_SEPARATOR).any? { File.executable?(File.join(_1, awk)) } }
    runs = awks.map { LM::Datalog.export([FACTS, RULES], awk: _1) } +
           [%w[-D naive], %w[-I]].map { LM::Datalog.export([FACTS, RULES], flags: _1) }
    assert_equal [runs.first], runs.uniq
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
end
