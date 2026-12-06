# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "stringio"
require "minitest/autorun"
require_relative "../../tools/lib/lm/catalog/build"
require_relative "../../tools/lib/lm/isa"
require_relative "../../tools/lib/lm/misc"
require_relative "../../tools/lib/lm/trace_histogram"

# The catalog decoder and builder, run on the committed System 100 isa and
# misc tables. Words are built from the tables' own field positions: the
# opcode in bits 9-13, the sub-opcode in 13-15, the destination in 14-15,
# the register in 6-8 and the displacement in 0-8.
module CatalogFixture
  module_function

  PROFILE = File.expand_path("../../profiles/100", __dir__)

  def table(name) = JSON.parse(File.read(File.join(PROFILE, "#{name}.json")))

  ISA = LM::Isa.load(PROFILE).table
  MISC = LM::Misc.load(PROFILE)
  DECODER = LM::Catalog::Decoder.new(ISA)

  def word(op:, sub: 0, reg: 0, disp: 0) = (sub << 13) | (op << 9) | (reg << 6) | disp

  def misc_word(number) = (13 << 9) + (number >= 512 ? (1 << 13) + number - 512 : number)

  def histogram(lines, boot:, listener:) =
    LM::Catalog::Histogram.parse(
      "# trace-histogram 1\n# last digest: D 5 0000000000000000\n# listener phase from count 3\n" \
      "# instructions: boot #{boot} listener #{listener}\n# word boot listener\n#{lines.join("\n")}\n"
    )

  def build(contracts: {}, histogram: histogram(["000000 0 0"], boot: 0, listener: 0)) =
    LM::Catalog::Build.call(isa: ISA, misc: MISC, contracts: {"table" => "catalog-contracts", "rows" => contracts},
                            histogram:, digests: {"strata/isa.dl" => "0" * 64})
end

class TestCatalogDecoder < Minitest::Test
  include CatalogFixture

  def test_move_decodes_with_address_and_destination
    form = DECODER.decode(word(op: 2, sub: 2, reg: 1, disp: 1))
    assert_equal ["QIMOVE", "MOVE", nil], [form.group, form.name, form.misc]
    assert_equal({"opcode" => 2}, form.encoding)
    assert_equal %w[address destination], form.operands
  end

  def test_non_destination_group_selects_its_name_by_sub_opcode
    # Sub-opcode 7 sets bit 13 too: the microcode's opcode is 27, still QIND3.
    form = DECODER.decode(word(op: 11, sub: 7))
    assert_equal %w[QIND3 POP], [form.group, form.name]
    assert_equal [{"variable" => "SUBOP", "value" => 7}], form.encoding.fetch("index")
  end

  def test_branch_carries_a_displacement
    form = DECODER.decode(word(op: 12, sub: 1, disp: 5))
    assert_equal %w[QIBRN BR-NIL], [form.group, form.name]
    assert_equal ["displacement"], form.operands
  end

  def test_misc_number_is_disp_below_the_extension
    form = DECODER.decode(misc_word(162))
    assert_equal ["MISC", 162], [form.group, form.misc]
    assert_equal({"opcode" => 13, "misc" => 162}, form.encoding)
  end

  def test_misc_extension_adds_512_when_the_sub_opcode_bit_is_set
    form = DECODER.decode(misc_word(590))
    assert_equal ["MISC1", 590], [form.group, form.misc]
  end

  def test_misc_below_128_is_named_by_the_array_reference_case
    form = DECODER.decode(misc_word(0o3))
    assert_equal ["AR-1", 0o3], [form.name, form.misc]
    assert_includes form.operands, "index"
  end

  def reason(word) = DECODER.decode(word).then { _1.is_a?(LM::Catalog::Undefined) ? _1.reason : flunk("#{word} decoded") }

  def test_opcode_fifteen_and_trapped_wide_opcodes_are_undefined
    assert_match(/TRAP/, reason(word(op: 15)))
    assert_match(/TRAP/, reason(word(op: 17))) # narrow 1 widened to 17
  end

  def test_unnamed_zero_word_is_undefined_and_says_what_the_microcode_does
    assert_equal "the disassembler names nothing (microcode dispatch: QICALL)", reason(0)
  end

  def test_undefined_nested_case_is_undefined
    assert_equal "the disassembler marks it undefined (microcode dispatch: QIND4)", reason(word(op: 14, sub: 7))
  end

  def test_nested_case_and_register_name_their_forms
    assert_equal %w[QIND4 PUSH-NUMBER], DECODER.decode(word(op: 14, sub: 3)).then { [_1.group, _1.name] }
    form = DECODER.decode(word(op: 16 & 15, sub: 1, reg: 4)) # wide opcode 16: bit 13 set
    assert_equal %w[AREFI-NEW SET-AR-1], [form.group, form.name]
  end

  def test_misc_case_naming_variants_by_destination_records_them
    form = DECODER.decode(misc_word(304))
    assert_nil form.name
    assert_equal %w[FLOOR CEILING TRUNCATE ROUND], form.encoding.fetch("variants")
    assert_empty form.operands
  end

  def test_unknown_condition_test_is_refused
    isa = JSON.parse(JSON.generate(ISA))
    isa["operations"]["entries"][1]["when"] = [{"variable" => "OP", "test" => "~", "value" => 9}]
    assert_raises(LM::Catalog::TableError) { LM::Catalog::Decoder.new(isa).decode(word(op: 2)) }
  end

end

class TestCatalogBuild < Minitest::Test
  include CatalogFixture

  def rows_by_id(catalog) = catalog.fetch("rows").to_h { [_1.fetch("id"), _1] }

  def test_every_misc_number_has_one_row
    rows = rows_by_id(build)
    numbers = MISC.entries.map(&:number).uniq
    assert(numbers.all? { rows.key?("MISC #{_1}") })
    assert_equal rows.size, build.fetch("rows").size
  end

  def test_aliases_share_a_row_and_lisp_functions_are_call_entries
    row = rows_by_id(build).fetch("MISC 226")
    assert_equal %w[NOT NULL], row.fetch("names").sort
    assert row.fetch("call_entry")
  end

  def test_rows_default_to_unverified_with_null_contract_fields
    row = rows_by_id(build).fetch("QIMOVE MOVE")
    assert_equal "unverified", row.fetch("status")
    assert_nil row.fetch("stack_effect")
    refute_empty row.fetch("evidence")
  end

  def test_contracts_are_merged_into_their_row
    row = rows_by_id(build(contracts: {"QIMOVE MOVE" => {"status" => "specified", "allocates" => false}}))
           .fetch("QIMOVE MOVE")
    assert_equal ["specified", false], [row.fetch("status"), row.fetch("allocates")]
  end

  def test_contracts_for_unknown_rows_fields_or_statuses_are_refused
    [{"NO SUCH" => {}}, {"QIMOVE MOVE" => {"encoding" => 1}}, {"QIMOVE MOVE" => {"status" => "done"}},
     {"QIMOVE MOVE" => []}].each do |c|
      assert_raises(LM::Catalog::TableError) { build(contracts: c) }
    end
  end

  def test_counts_sum_over_the_words_of_a_row_and_undecoded_words_are_reported
    move1 = format("%06o", word(op: 2, reg: 1))
    move2 = format("%06o", word(op: 2, sub: 2))
    trap = format("%06o", word(op: 15))
    reason_of_trap = DECODER.decode(word(op: 15)).reason
    catalog = build(histogram: histogram(["#{move1} 1 2", "#{move2} 3 4", "#{trap} 0 1"].sort, boot: 4, listener: 7))
    assert_equal({"boot" => 4, "listener" => 6}, rows_by_id(catalog).fetch("QIMOVE MOVE").fetch("counts"))
    assert_equal [{"word" => trap, "reason" => reason_of_trap, "boot" => 0, "listener" => 1}],
                 catalog.fetch("counts").fetch("undecoded")
  end

  def test_frequency_list_orders_by_total_and_leaves_unexecuted_rows_unranked
    car = format("%06o", word(op: 3))
    move = format("%06o", word(op: 2))
    text = LM::Catalog::Frequency.call(build(histogram: histogram([move, car].sort.zip([" 1 0", " 5 0"]).map(&:join),
                                                                  boot: 6, listener: 0)))
    lines = text.lines.grep_v(/\A#/)
    assert_match(/\A  1 +5 +5 +0 +unverified +QICAR CAR/, lines[0])
    assert_match(/\A  2 +1 /, lines[1])
    assert_match(/\A  - +0 /, lines[2])
  end

  # The committed catalog names its inputs, the isa table first as
  # strata/isa.dl, each with the digest of the committed file: check-generated
  # compares only bytes, which a regeneration from a wrong input would
  # still match.
  def test_the_committed_catalog_names_each_input_with_its_digest
    inputs = table("catalog/catalog").fetch("inputs")
    assert_equal %w[strata/isa.dl strata/misc.dl catalog/contracts.json evidence/S0.11-histogram.txt], inputs.map { _1.fetch("input") }
    inputs.each do |input|
      assert_equal Digest::SHA256.file(File.join(PROFILE, input.fetch("input"))).hexdigest, input.fetch("sha256"),
                   input.fetch("input")
    end
  end
end

class TestCatalogHistogram < Minitest::Test
  include CatalogFixture

  def test_totals_that_disagree_with_the_words_are_refused
    assert_raises(LM::Error) { histogram(["000001 1 0"], boot: 2, listener: 0) }
  end

  def test_words_out_of_order_are_refused
    assert_raises(LM::Error) { histogram(["000002 1 0", "000001 1 0"], boot: 2, listener: 0) }
  end

  def test_trace_histogram_splits_phases_at_the_listener_count
    trace = "# h\nI 1 166 0 42401 0 0 0\nI 2 166 0 42401 0 0 0\nI 3 166 0 1 0 0 0\nD 3 00000000000000ff\n"
    text = LM::TraceHistogram.call(StringIO.new(trace), listener_from: 3)
    assert_equal ["000001 0 1", "042401 2 0"], text.lines.grep_v(/\A#/).map(&:chomp)
    parsed = LM::Catalog::Histogram.parse(text)
    assert_equal [3, "D 3 00000000000000ff"], [parsed.listener_from, parsed.digest]
  end

  def test_trace_histogram_skips_event_lines
    trace = "# h\nX 0 tick\nI 1 166 0 1 0 0 0\nX 1 disk\nI 2 166 0 1 0 0 0\nD 2 00000000000000ff\n"
    text = LM::TraceHistogram.call(StringIO.new(trace), listener_from: 3)
    assert_equal ["000001 2 0"], text.lines.grep_v(/\A#/).map(&:chomp)
  end

  def test_malformed_event_line_is_refused
    refused?("I 1 166 0 1 0 0 0\nX 1 DISK\nD 1 0000000000000000\n")
    refused?("I 1 166 0 1 0 0 0\nX 1 paging\nD 1 0000000000000000\n")
  end

  def refused?(trace) =
    assert_raises(LM::TraceHistogram::FormatError) { LM::TraceHistogram.call(StringIO.new(trace), listener_from: 2) }

  def test_trace_with_a_gap_is_refused
    refused?("I 1 166 0 1 0 0 0\nI 3 166 0 1 0 0 0\nD 3 0000000000000000\n")
  end

  def test_trace_cut_short_or_with_partial_records_is_refused
    refused?("I 1 166 0 1 0 0 0\n")
    refused?("I 1 166 0 1 0 0 0\nD 2 0000000000000000\n")
  end

  def test_trace_with_bad_instruction_fields_is_refused
    ["-1", "200000", "0o17", "x"].each { refused?("I 1 166 0 #{_1} 0 0 0\nD 1 0000000000000000\n") }
    refused?("Q 1\n")
    refused?("I 1 166 0 1 0 0 0 #{"0" * 300}\n")
  end

  def test_histogram_without_its_header_or_with_a_bad_line_is_refused
    assert_raises(LM::Error) { LM::Catalog::Histogram.parse("000001 1 0\n") }
    assert_raises(LM::Error) { histogram(["000001 1"], boot: 1, listener: 0) }
  end

  def test_json_text_writes_empty_containers_on_one_line
    assert_equal "{\n  \"a\": [],\n  \"b\": {},\n  \"c\": [\n    1\n  ]\n}", LM::JsonText.call({"a" => [], "b" => {}, "c" => [1]})
  end
end
