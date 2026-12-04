# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "tmpdir"
require "minitest/autorun"
require_relative "../../tools/lib/lm/fef"
require_relative "../../tools/lib/lm/profile/fef_facts"
require_relative "../../tools/lib/lm/gen/fef_layout"
require_relative "../../tools/lib/lm/gen/address_layout"
require_relative "../../tools/lib/lm/layout"
require_relative "../../tools/lib/lm/objects"
require_relative "../../tools/lib/lm/objects_table"
require_relative "../../tools/lib/lm/word"

# Transitional (docs/profile-datalog.md section 9, step A1): fef.json and
# its facts form fef.dl say the same. The extractor's mapping
# (LM::Profile::FefFacts) of fef.json writes the committed fef.dl; the
# table the loader rebuilds from the facts equals fef.json; every reader
# of the table writes or builds the same from either; every citation,
# named source and mark of the JSON, found here independently of the
# mapping, is a row of the export and the export holds no other; and
# every check of the table has its home.
class TestFefConversion < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROFILE = File.join(ROOT, "profiles/100")
  JSON_TABLE = JSON.parse(File.read(File.join(PROFILE, "fef.json"))).freeze
  MODEL = LM::Fef.load(PROFILE)
  SOURCE_KINDS = %w[name list block dispatch label variable form].freeze

  def test_the_extractor_mapping_writes_the_committed_facts
    assert_equal File.read(File.join(PROFILE, "fef.dl")), LM::Profile::FefFacts.write(JSON_TABLE),
                 "fef.dl is not what fef.json maps to"
  end

  def test_the_table_rebuilt_from_the_facts_equals_the_json
    assert_equal JSON_TABLE, MODEL.table
  end

  def test_the_fef_layout_header_is_the_same_from_either_form
    from_json = LM::Gen::FefLayout.call(symbolized(JSON_TABLE), profile: "100")
    assert_equal from_json, LM::Gen::FefLayout.call(symbolized(MODEL.table), profile: "100")
  end

  def test_the_address_layout_header_is_the_same_from_either_form
    inputs = { layout: LM::Layout.load(PROFILE), io: read_json("io.json", symbolize_names: true), profile: "100" }
    from_json = LM::Gen::AddressLayout.call(fef: symbolized(JSON_TABLE), **inputs)
    assert_equal from_json, LM::Gen::AddressLayout.call(fef: symbolized(MODEL.table), **inputs)
  end

  def test_the_object_layout_reads_the_same_name_word_from_either_form
    inputs = { objects: LM::ObjectsTable.load(PROFILE), word: LM::Word.load(PROFILE) }
    from_json = LM::Objects::Layout.new(fef: JSON_TABLE, **inputs)
    assert_equal from_json.fef_name_word, LM::Objects::Layout.new(fef: MODEL.table, **inputs).fef_name_word
  end

  # A shape the release does not produce today still maps and comes back:
  # a compiler mention of the name field, a call-microcode header-type
  # read before the first label, and walkers that disagree.
  def test_the_optional_shapes_map_and_rebuild
    table = JSON.parse(JSON.generate(JSON_TABLE))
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

  def test_a_key_no_mapping_names_is_refused
    table = JSON.parse(JSON.generate(JSON_TABLE))
    table.dig("limit_pc", "length")["unit"] = "words"
    error = assert_raises(LM::Profile::ExtractError) { LM::Profile::FefFacts.write(table) }
    assert_match(/limit_pc\.length: missing ; unmapped unit/, error.message)
  end

  def test_every_citation_source_and_mark_of_the_json_is_exported_and_no_other
    expected = json_metadata
    metadata = MODEL.metadata
    assert_equal [JSON_TABLE.fetch("archive").transform_keys(&:to_sym)], metadata.fetch("archive")
    assert_equal expected[:files].sort, metadata.fetch("cited_file").map { _1.values_at(:file, :sha256) }.sort
    sources = metadata.fetch("source").to_h { [_1[:id], _1] }
    conflict, cited = metadata.fetch("cite_line").partition { _1[:fact].to_s.match?(/_conflict\d+\z/) }
    assert_equal expected[:citations].sort, cited.map { _1.values_at(:file, :line) }.sort
    assert_equal expected[:conflicts].sort, conflict.map { [sources.fetch(_1[:fact])[:name], _1[:line]] }.sort
    assert_equal expected[:sources].sort, sources.values.map { [_1[:kind].to_s, _1[:name]] }.sort
    assert_equal expected[:statuses].sort, metadata.fetch("status").map { _1[:status].to_s }.sort
    %i[confirm rule].each do |mark|
      assert_equal expected[mark].sort, metadata.fetch(mark.to_s).map { _1[:text] }.sort, mark
    end
    assert_equal expected[:derived_from], metadata.fetch("derived_from").size
    assert_equal expected[:conflicts].size, metadata.fetch("conflicts_with").size
    %w[default default_basis safety census discrepancy statement note].each { assert_empty metadata.fetch(_1), _1 }
  end

  # Each check the Ruby code makes of the table's data, and the
  # constraints of rules/fef.dl that are its home. The generator's checks
  # that bind the table to what src/isa/fef.c implements (RULES, the
  # fetch halves' exact bits, the entry-word order, the ADL and fast-option
  # field names, the ADL label reads, codes below 32 for the bit sets) and
  # its C-name and C-string checks stay in tools/lib/lm/gen/fef_layout.rb.
  HOMES = {
    "every list header is a cited source of its kind (missing section)" =>
      %w[code_section_header field_section_header dispatch_header header_dispatch_header dispatched_at_label],
    "lists keep their order" => %w[ordinal_dense],
    "an extracted table guesses no value" => %w[no_default no_oracle_only],
    "an enumeration's codes are ASSIGN-VALUES codes, values in place" => %w[code_assigned code_in_place],
    "header_words: entries are codes 0, 1, 2... from shift 0, init 0, delta 1" =>
      %w[header_words_shift header_words_init header_words_step],
    "header_length is the number of header words less one" => %w[header_length_last header_length_beyond],
    "an ADL list FEF-X names its field %%FEF-X in adl_fields; codes distinct values of the field" =>
      %w[adl_list_field list_field_name list_field_defined code_fits],
    "an ADL list shifted off its field is unverified, in conflict with it" =>
      %w[shift_off_field shift_on_field shift_conflict],
    "a byte specifier is position*64+size and fits a 32-bit word" =>
      %w[byte_named byte_needed byte_value byte_fits accessor_fits],
    "fields agree between sections (one definition per name)" => %w[constant_list field_once],
    "a mask entry must equal its field's mask; plain values are fields or masks" =>
      %w[mask_named mask_field mask_value mask_conflict mask_unverified plain_value],
    "an accessor, start_pc, limit_pc and fast_argument_option name their header word's index; start_pc and " \
    "limit_pc the field their accessor reads; every part the name the extractor looks up" =>
      %w[located_word read_by_accessor anchored anchor_stated],
    "an accessor of a defined field has its byte; an undefined field's accessor is unverified" =>
      %w[accessor_position accessor_size accessor_undefined accessor_defined accessor_unverified],
    "start_pc: a defined field; %%FEFH-PC-IN-WORDS a defined field" =>
      %w[start_field start_in_words],
    "start_pc: %%FEFH-PC-IN-WORDS is the start field less its low bit" => %w[start_in_words_byte],
    "instruction_fetch: two halfwords to a word, even PC low" => %w[fetch_halves fetch_even fetch_odd fetch_word],
    "limit_pc: two halfwords to a word; the length accessor has its byte" =>
      %w[limit_halfwords limit_accessor_byte],
    "fast_argument_option: argument descriptor format, defined flag" =>
      %w[fast_option_format fast_option_flag],
    "adl_location: origin and length are the defined fields, in words and entries" =>
      %w[adl_word adl_bound_field adl_origin_unit adl_length_unit],
    "adl_entry_words: name and init words read with defined fields and codes" =>
      %w[name_word_value init_field init_syntax_field init_syntax_code init_option_code init_syntaxes init_options],
    "init_word syntaxes: those both the assembler's and the compiler's lists name" =>
      %w[init_witness init_witness_known init_witness_syntax init_syntax_witnessed init_syntax_selected],
    "adl_entry_words is unverified when the walkers disagree" => %w[entry_words_conflict entry_words_settled],
    "adl_dispatch: each field value has its handler; a narrower table is unverified if it covers the values" =>
      %w[dispatch_sites dispatch_field dispatch_wide dispatch_narrow dispatch_full dispatch_conflict entry_in_order
         entry_range entry_count dispatch_covers value_name value_name_needed entry_flag_known default_flag_known],
    "boxed_layout: the last part is the unconditional instructions" =>
      %w[boxed_parts boxed_code_last boxed_code_always],
    "boxed_layout: every known part once, by its pseudo-op" => %w[boxed_known boxed_complete],
    "a dispatch entry has one target besides its flags, P-BIT, R-BIT and INHIBIT-XCT-NEXT-BIT" =>
      %w[handler_flag dispatch_flags],
    "fast_fef: unused only when the dispatches stop, nothing reads or emits the types" =>
      %w[fast_types fast_type_name fast_dispatch_codes fast_dispatch_types fast_entry_items fast_reads_field fast_none_derived
         fast_unknown_unverified fast_none_dispatched fast_none_compiled fast_none_illop fast_none_reads
         fast_none_emitted],
    "microcode_references name what the table defines" => %w[reference_defined]
  }.freeze

  def test_every_check_of_the_fef_data_has_its_home
    labels = File.read(File.join(PROFILE, "rules/fef.dl")).scan(/^(\w+) ::/).flatten
    homes = HOMES.values.flatten
    assert_equal homes.uniq, homes, "a constraint is home to two checks"
    assert_empty homes - labels, "a home names no constraint"
    assert_empty labels - homes, "a constraint is home to no check"
  end

  private

  def read_json(name, **options) = JSON.parse(File.read(File.join(PROFILE, name)), **options)
  def symbolized(table) = JSON.parse(JSON.generate(table), symbolize_names: true)
  def citation?(value) = value.is_a?(Hash) && value.keys.sort == %w[file line sha256]

  # The metadata the JSON states, found by walking it: every citation
  # (any key), every conflict by name and line, the named sources (list
  # headers, dispatch tables, the labels dispatching to them, the
  # compiler's header types, derived_from and conflict elements), the
  # marks of records with a status (and the dispatch section's confirm),
  # and one derived_from per element, or per cited part of fast_fef,
  # which names none.
  def json_metadata
    out = Hash.new { |hash, key| hash[key] = [] }
    out[:derived_from] = 0
    walk(JSON_TABLE, out)
    JSON_TABLE.each_value { out[:sources] << ["list", _1["list"]] if _1.is_a?(Hash) && _1["list"] }
    JSON_TABLE.dig("adl_dispatch", "tables").each do |table|
      out[:sources] << ["dispatch", table["dispatch"]]
      table["dispatched_at"].each { out[:sources] << ["label", _1["label"]] }
    end
    fast = JSON_TABLE.fetch("fast_fef")
    fast["header_type_dispatches"].each { out[:sources] << ["dispatch", _1["dispatch"]] }
    fast["compiler_header_types"].each { out[:sources] << ["name", _1["name"]] }
    out[:confirm] << JSON_TABLE.dig("adl_dispatch", "confirm")
    out[:derived_from] += %w[types fields header_type_dispatches call_microcode_header_type_reads
                             compiler_header_types].sum { fast[_1].size }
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
      marks(value, out)
      value.each_value { walk(_1, out) }
    end
  end

  def marks(record, out)
    if record.key?("status")
      out[:statuses] << record.fetch("status")
      out[:confirm] << record.fetch("confirm")
      out[:rule] << record.fetch("rule") if record.key?("rule")
    end
    Array(record["derived_from"]).each do |element|
      out[:derived_from] += 1
      kind = SOURCE_KINDS.find { element[_1].is_a?(String) }
      out[:sources] << [kind, element.fetch(kind)]
    end
    Array(record["conflicts_with"]).each do |conflict|
      out[:conflicts] << conflict.values_at("name", "line")
      out[:sources] << ["name", conflict.fetch("name")]
    end
  end
end
