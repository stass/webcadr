# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "minitest/autorun"
require "open3"
require "rbconfig"
require "tmpdir"
require_relative "../../tools/lib/lm/isa"
require_relative "../../tools/lib/lm/decode_tables"
require_relative "../../tools/lib/lm/catalog/build"
require_relative "../../tools/lib/lm/profile/isa_facts"

# Transitional (docs/profile-datalog.md section 9, stages A1 to A3):
# isa.json and its facts form isa.dl say the same. The extractor's
# mapping (LM::Profile::IsaFacts) of isa.json writes the committed
# isa.dl; the table the loader rebuilds from the facts equals isa.json (a
# list of bare citations compared as a set); both generators that read
# the table write the same bytes from either, and the committed outputs
# are what they write from the facts, the catalog naming isa.dl and its
# digest as its input; every citation, named source and mark of the
# JSON, mapped here independently of the mapping, is a row of the export
# and the export holds no other; and every check of the table has its
# home.
class TestIsaConversion < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROFILE = File.join(ROOT, "profiles/100")
  JSON_TABLE = JSON.parse(File.read(File.join(PROFILE, "isa.json"))).freeze
  MODEL = LM::Isa.load(PROFILE)
  SOURCE_KINDS = %w[name list block dispatch label variable form].freeze
  CITATION_SETS = %w[citations instruction_length].freeze

  def test_the_extractor_mapping_writes_the_committed_facts
    assert_equal File.read(File.join(PROFILE, "isa.dl")), LM::Profile::IsaFacts.write(JSON_TABLE),
                 "isa.dl is not what isa.json maps to"
  end

  # The marks the extractor gives a destination field that is not
  # M-INST-DEST (README.md) map and rebuild; test_isa_rules has the
  # disagreement they admit.
  def test_a_destination_field_naming_m_inst_dest_in_conflicts_with_maps_and_rebuilds
    table = JSON.parse(JSON.generate(JSON_TABLE))
    dest = table.dig("fields", "entries").find { _1["name"] == "M-INST-DEST" }
    table["destination_field"].merge!("status" => "unverified", "conflicts_with" => [dest.slice("name", "citation")],
                                      "confirm" => "E2")
    Dir.mktmpdir do |dir|
      path = File.join(dir, "isa.dl")
      File.write(path, LM::Profile::IsaFacts.write(table))
      assert_equal citation_sets_sorted(table), LM::Isa.load(PROFILE, isa: path).table
    end
  end

  def test_a_key_no_mapping_names_is_refused
    table = JSON.parse(JSON.generate(JSON_TABLE))
    table.dig("register_7", "handler")["unit"] = "words"
    error = assert_raises(LM::Profile::ExtractError) { LM::Profile::IsaFacts.write(table) }
    assert_match(/isa register_7\.handler: no rule takes "unit"/, error.message)
  end

  def test_the_table_rebuilt_from_the_facts_equals_the_json
    assert_equal citation_sets_sorted(JSON_TABLE), MODEL.table
  end

  def test_the_decode_tables_are_the_same_from_either_form
    misc = read_json("misc.json", symbolize_names: true)
    from_json = LM::DecodeTables.call(isa: symbolized(JSON_TABLE), misc:, profile: "100")
    assert_equal from_json, LM::DecodeTables.call(isa: symbolized(MODEL.table), misc:, profile: "100")
  end

  def test_the_catalog_is_the_same_from_either_form
    inputs = { misc: read_json("misc.json"), contracts: read_json("catalog/contracts.json"),
               histogram: LM::Catalog::Histogram.parse(File.binread(File.join(PROFILE, "evidence/S0.11-histogram.txt"))),
               digests: { "isa.json" => "0" * 64 } }
    from_json = LM::JsonText.call(LM::Catalog::Build.call(isa: JSON_TABLE, **inputs))
    assert_equal from_json, LM::JsonText.call(LM::Catalog::Build.call(isa: MODEL.table, **inputs))
  end

  # The committed outputs are the generators' from isa.dl. The catalog
  # differs from the JSON form's (the test above) only in its isa input.
  def test_the_generators_write_the_committed_outputs_from_the_facts
    { %w[tools/gen-decode-tables] => "src/isa/decode_tables.h",
      %w[tools/gen-catalog] => "profiles/100/catalog/catalog.json",
      %w[tools/gen-catalog --frequency] => "profiles/100/catalog/frequency.txt" }.each do |tool, committed|
      out, err, status = Open3.capture3(RbConfig.ruby, File.join(ROOT, tool.first), *tool.drop(1), PROFILE)
      assert status.success?, err
      assert_equal File.read(File.join(ROOT, committed)), out, "#{committed} is not what #{tool.join(" ")} writes"
    end
    inputs = JSON.parse(File.read(File.join(PROFILE, "catalog/catalog.json"))).fetch("inputs")
    assert_equal({ "input" => "isa.dl", "sha256" => Digest::SHA256.file(File.join(PROFILE, "isa.dl")).hexdigest },
                 inputs.first)
  end

  def test_every_citation_source_and_mark_of_the_json_is_exported_and_no_other
    expected = json_metadata
    metadata = MODEL.metadata
    assert_equal [JSON_TABLE.fetch("archive").transform_keys(&:to_sym)], metadata.fetch("archive")
    assert_equal expected[:files].sort, metadata.fetch("cited_file").map { _1.values_at(:file, :sha256) }.sort
    assert_equal expected[:citations].sort, metadata.fetch("cite_line").map { _1.values_at(:file, :line) }.sort
    assert_equal expected[:sources].sort, metadata.fetch("source").map { [_1[:kind].to_s, _1[:name]] }.sort
    assert_equal expected[:statuses].sort, metadata.fetch("status").map { _1[:status].to_s }.sort
    %w[confirm rule].each { assert_equal expected[_1.to_sym].sort, metadata.fetch(_1).map { |row| row[:text] }.sort, _1 }
    assert_equal expected[:derived_from], metadata.fetch("derived_from").size
    %w[default default_basis safety census discrepancy statement note conflicts_with].each do
      assert_empty metadata.fetch(_1), _1
    end
  end

  # Each check of the isa data the generators (tools/lib/lm/decode_tables.rb,
  # tools/lib/lm/catalog/decoder.rb) and the extractor's tests
  # (tests/tools/test_profile_isa.rb) rely on, and each rule profiles/100/
  # README.md states of the table, with the constraints that hold it now;
  # the generators do not repeat them. tests/tools/test_isa_rules.rb has a
  # negative case for each. The checks that rest on the rules'
  # declarations (integer columns, fields of 1 to 32 bits from bit 0 to 31,
  # offset positions from 0, one dispatch entry per value, the branch
  # targets' pc_advance 0..2 and addend -2..2) have cases there too.
  #
  # The checks that stay in the generators are their recognition of the
  # disassembler's clause forms (the main, sub-opcode, branch, misc and
  # register-selected clauses decode_tables.rb matches, the operation
  # names, the misc ranges and their order, the mode names it maps to C,
  # the long form's opcode and marker in its length clause), the dispatch
  # tables' sizes against the disassembler's fields the C indexes them by,
  # the microcode's traps against the forms, the misc encoding's opcode
  # against the misc clause's, the fallback clause's shape, what they
  # emit, and misc.json. The address-mode mask's conditions (REG >= and
  # SECOND-WORD null) are checked nowhere: nothing reads them.
  HOMES = {
    "the instruction width is 16, the end of the highest field read from the word" =>
      %w[instruction_wide instruction_reached instruction_sixteen],
    "a field the disassembler reads lies inside the word it reads" =>
      %w[instruction_wide field_word field_of_variable field_of_value],
    "one OP and one REG of each word (expected one VAR of WORD)" => %w[opcode_narrow opcode_wide extended_register single_read],
    "the wide opcode extends the narrow one by one bit, the bound fits the narrow field" =>
      %w[opcode_widen opcode_widen_bit opcode_below],
    "the register is the top of the displacement" => %w[register_top register_above],
    "the destination constant is the microcode's M-INST-DEST and the disassembler's DEST" =>
      %w[destination_byte destination_field destination_ldb],
    "dispatch tables give each field value one entry (wrong size refused, malformed entry)" =>
      %w[dispatch_field dispatch_section dispatch_range dispatch_count dispatch_entry],
    "microcode tests are transfers of the named blocks, operands by kind" =>
      %w[test_block operand_kind operand_bits operand_args arg_dense],
    "lists keep their order" => %w[ordinal_dense],
    "conditions: a known test with the value, values or field it needs (unknown condition)" =>
      %w[when_held when_values_held when_word_held when_bits_held when_from_held when_in when_in_value when_null
         when_value when_values when_values_dense when_in_field],
    "clause lists end in one unconditional clause (the last clause is an undefined fallback)" =>
      %w[clause_open_last clause_closed_end operations_fallback case_owner],
    "instruction_length tests the fields FEF-INSTRUCTION-LENGTH reads (OP narrow, DISP), markers within DISP" =>
      %w[length_field length_word length_opcode length_displacement when_in_field],
    "LAP symbols split into the instruction's fields; a repeated one is unverified" =>
      %w[lap_field lap_field_width lap_fields_all lap_field_value lap_repeated],
    "branch conditions give their sub-opcode" => %w[condition_field condition_value condition_held],
    "sign extensions record the test, threshold and mask" => %w[sign_mask sign_test],
    "branch_displacement compares the microcode bit, the displacement top its recorded test reads, with the disassembler extension; unverified when they differ" =>
      %w[displacement_field displacement_disp micro_bound micro_in_displacement micro_label micro_test micro_tested micro_top
         disassembler_bound disassembler_bound_eq disassembler_sign displacement_agree],
    "misc_encoding: misc and misc1 + extension cited opcodes, misc1 + extension misc with the tested bit, extension one past DISP (no extension), the misc opcodes dispatch to MISC and MISC1" =>
      %w[misc_tested misc_added misc_mask_bit misc_mask_field misc_extension misc_opcode misc1_opcode
         misc_next misc_named misc_handler],
    "required destinations are LAP symbols, their codes the destinations' field values" =>
      %w[required_code required_code_named required_code_listed required_destination],
    "name lists: indexed by a variable read, 2^size names for a bit field (no name at index, unknown variable)" =>
      %w[names_variable names_count names_held sets_variable index_variable index_when offset_variable],
    "address modes: the mask is the one-word offset field; runs cover each register and offset once" =>
      %w[mask_offset mode_registers mode_offsets mode_register_range mode_offset_range mode_overlap mode_cover
         mode_named_undefined mode_index],
    "register 7's bounds are compared between microcode and disassembler, and its handler and modes" =>
      %w[reg7_handler reg7_handler_all reg7_order reg7_order_pop reg7_agree
         reg7_mapped reg7_undefined reg7_pop],
    "the extended address: register field, offset fields fill offset_bits, pc_advance 1, OP narrow" =>
      %w[extended_register extended_offset_bits extended_offset_chain extended_offset_overlap extended_offset_overlap_end
         extended_offset_word extended_advance extended_op],
    "the long branch against instruction_length and the microcode, its second word and sign" =>
      %w[long_marker long_sign long_second_word long_negative long_sign_extension long_constant long_from long_label],
    "a record has each part its relation lists, of the relation its key names" => %w[part_kind part_present],
    "an extracted table guesses no value" => %w[no_default no_default_source no_oracle_only derived_target derived_parts],
    "a conflicting entry lists each conflict as a cited name (README.md)" => %w[conflict_target]
  }.freeze

  def test_every_check_of_the_isa_data_has_its_home
    labels = File.read(File.join(PROFILE, "rules/isa.dl")).scan(/^(\w+) ::/).flatten
    homes = HOMES.values.flatten.uniq
    assert_empty homes - labels, "a home names no constraint"
    assert_empty labels - homes, "a constraint is home to no check"
  end

  private

  def read_json(name, **options) = JSON.parse(File.read(File.join(PROFILE, name)), **options)
  def symbolized(table) = JSON.parse(JSON.generate(table), symbolize_names: true)
  def citation?(value) = value.is_a?(Hash) && value.keys.sort == %w[file line sha256]

  def citation_sets_sorted(value)
    case value
    when Hash
      value.to_h do |key, inner|
        sorted = CITATION_SETS.include?(key) && inner.is_a?(Array) && inner.all? { citation?(_1) }
        [key, sorted ? inner.sort_by { _1.values_at("file", "line") } : citation_sets_sorted(inner)]
      end
    when Array then value.map { citation_sets_sorted(_1) }
    else value
    end
  end

  # The metadata the JSON states, found by walking it: every citation
  # (any key), the named sources (derived_from elements, cited section
  # headers, the branch microcode's loaded_from), the marks of records
  # with a status, and one derived_from per element, or per cited part of
  # a derived record that names none.
  def json_metadata
    out = Hash.new { |hash, key| hash[key] = [] }
    out[:derived_from] = 0
    walk(JSON_TABLE, out)
    %w[opcodes registers branches required_destinations].each do |name|
      section = JSON_TABLE.fetch(name)
      kind = SOURCE_KINDS.find { section[_1].is_a?(String) }
      out[:sources] << [kind, section.fetch(kind)]
    end
    out[:sources] << ["name", JSON_TABLE.dig("branch_displacement", "microcode", "loaded_from")]
    out[:files] = out.delete(:digests).uniq
    out
  end

  def walk(value, out)
    case value
    when Array then value.each { walk(_1, out) }
    when Hash
      if citation?(value)
        out[:citations] << value.values_at("file", "line")
        out[:digests] << value.values_at("file", "sha256")
        return
      end
      marks(value, out) if value.key?("status")
      value.each_value { walk(_1, out) }
    end
  end

  def marks(record, out)
    out[:statuses] << record.fetch("status")
    out[:confirm] << record.fetch("confirm")
    out[:rule] << record.fetch("rule")
    elements = record["derived_from"]
    if elements
      out[:derived_from] += elements.size
      elements.each do |element|
        kind = SOURCE_KINDS.find { element[_1].is_a?(String) }
        out[:sources] << [kind, element.fetch(kind)] if kind
      end
    elsif record.fetch("status") == "derived"
      out[:derived_from] += record.count { |key, part| part.is_a?(Array) || (part.is_a?(Hash) && key != "derived_from") }
    end
  end
end
