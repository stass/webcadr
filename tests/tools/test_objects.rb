# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/objects"
require_relative "../../tools/lib/lm/objects_table"
require_relative "../../tools/lib/lm/word"

# Reads invented memory with the profile's objects (as LM::ObjectsTable
# loads it), word (as LM::Word loads it) and fef tables: every address,
# region number, length and character below is made up.
class TestObjects < Minitest::Test
  O = LM::Objects
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  TABLES = %w[fef].to_h { [_1, JSON.parse(File.read(File.join(PROFILE, "#{_1}.json")))] }.freeze
  OBJECTS = LM::ObjectsTable.load(PROFILE)
  WORD = LM::Word.load(PROFILE)
  LAYOUT = O::Layout.new(objects: OBJECTS, word: WORD, fef: TABLES["fef"])
  CODES = %i[word_data_types word_header_types word_array_types word_cdr_codes].map { WORD.codes(_1) }.reduce(:merge).freeze
  STRUCTURE = 1
  LIST = 0

  def code(name) = CODES.fetch(name)
  def word(type, pointer = 0, cdr: "CDR-NORMAL") = (code(cdr) << 30) | (code(type) << 25) | pointer
  def header(type, rest = 0) = word("DTP-HEADER", (code(type) << 19) | rest)

  # An array header word: type, dimensions, short length, flags.
  def array(type, length, dims: 1, long: false, displaced: false) =
    word("DTP-ARRAY-HEADER", (code(type) << 19) | (displaced ? 1 << 16 : 0) | (dims << 12) |
                             (long ? 1 << 11 : length))

  def memory(words) = ->(address) { words.fetch(address) { raise O::ObjectError, "no word at #{address}" } }

  def layout_at(base, words) = words.each_with_index.to_h { |w, i| [base + i, w] }

  # -- Region lists -------------------------------------------------------

  def chain(area_words, thread_words, area:, live:)
    mem = memory(layout_at(100, area_words).merge(layout_at(200, thread_words)))
    O.regions_of(mem, LAYOUT, area:, area_table: 100, thread_table: 200, regions: live)
  end

  def end_of(area) = word("DTP-FIX", (1 << 24) | area)

  def test_region_chain_follows_the_thread_until_the_end_bit
    areas = [end_of(0), word("DTP-FIX", 5)]
    threads = Array.new(8, 0).tap { _1[5] = word("DTP-FIX", 3) }.tap { _1[3] = end_of(1) }
    assert_equal [5, 3], chain(areas, threads, area: 1, live: [3, 5])
  end

  def test_area_whose_list_word_has_the_end_bit_has_no_region
    assert_equal [], chain([end_of(0)], [0], area: 0, live: [])
  end

  def test_region_chain_refuses_a_cycle
    error = assert_raises(O::ObjectError) { chain([word("DTP-FIX", 2)], [0, 0, word("DTP-FIX", 2)], area: 0, live: [2]) }
    assert_match(/repeats/, error.message)
  end

  def test_region_chain_refuses_a_region_that_is_not_live
    assert_raises(O::ObjectError) { chain([word("DTP-FIX", 2)], [0, 0, end_of(0)], area: 0, live: [1]) }
  end

  def test_region_chain_refuses_an_end_naming_another_area
    error = assert_raises(O::ObjectError) { chain([word("DTP-FIX", 1)], [0, end_of(6)], area: 0, live: [1]) }
    assert_match(/ends with area 6/, error.message)
  end

  # -- Structure regions --------------------------------------------------

  # One object of each kind, laid out from 1000, with an instance
  # descriptor at 5000 whose size word holds 3.
  def structure_words
    size_word = OBJECTS.table.dig("sizes", "entries").find { _1["kind"] == "instance" }.dig("size_word", "word")
    objects = [
      [word("DTP-SYMBOL-HEADER", 7000), 0, 0, 0, 0],
      [header("%HEADER-TYPE-FEF"), word("DTP-FIX", 4), 0, 0],
      [array("ART-Q", 3), 0, 0, 0],
      [array("ART-STRING", 5), 0, 0],
      [header("%HEADER-TYPE-ARRAY-LEADER", 3), 0, 0, array("ART-Q", 2), 0, 0],
      [header("%HEADER-TYPE-FLONUM"), 0],
      [header("%HEADER-TYPE-BIGNUM", 2), 0, 0],
      [header("%HEADER-TYPE-COMPLEX"), 0, 0],
      [word("DTP-INSTANCE-HEADER", 5000), 0, 0],
      [array("ART-Q", 3, displaced: true), 0, 0, 0],
      [array("ART-1B", 0, long: true), word("DTP-FIX", 70), 0, 0, 0],
      [array("ART-FLOAT", 2), 0, 0, 0, 0]
    ]
    words = layout_at(1000, objects.flatten)
    words.merge(5000 + size_word => word("DTP-FIX", 3))
  end

  def test_structure_walk_sizes_each_kind_of_first_word
    words = structure_words
    items = O.walk(memory(words), LAYOUT, origin: 1000, limit: 1000 + words.size - 1, representation: STRUCTURE)
    assert_equal [5, 4, 4, 3, 6, 2, 3, 3, 3, 4, 5, 5], items.map(&:size)
    assert_equal %w[symbol %HEADER-TYPE-FEF array array %HEADER-TYPE-ARRAY-LEADER %HEADER-TYPE-FLONUM
                    %HEADER-TYPE-BIGNUM %HEADER-TYPE-COMPLEX instance array array array], items.map(&:kind)
  end

  def test_forwarded_structures_include_their_body_forward_words
    words = layout_at(1000, [word("DTP-HEADER-FORWARD", 9000), word("DTP-BODY-FORWARD", 1000),
                             word("DTP-BODY-FORWARD", 1000), word("DTP-BODY-FORWARD", 1005),
                             word("DTP-BODY-FORWARD", 1005), word("DTP-HEADER-FORWARD", 9100),
                             word("DTP-BODY-FORWARD", 1005)])
    items = O.walk(memory(words), LAYOUT, origin: 1000, limit: 1007, representation: STRUCTURE)
    assert_equal [[1000, 3], [1003, 4]], items.map { [_1.address, _1.size] }
  end

  def test_body_forward_pointing_below_itself_is_refused
    words = layout_at(1000, [word("DTP-HEADER-FORWARD", 9000), word("DTP-BODY-FORWARD", 999)])
    assert_raises(O::ObjectError) do
      O.walk(memory(words.merge(1000 => word("DTP-BODY-FORWARD", 999))), LAYOUT, origin: 1000, limit: 1002,
                                                                                  representation: STRUCTURE)
    end
  end

  def test_object_running_past_the_used_words_is_refused
    words = layout_at(1000, [header("%HEADER-TYPE-FEF"), word("DTP-FIX", 40)])
    error = assert_raises(O::ObjectError) do
      O.walk(memory(words), LAYOUT, origin: 1000, limit: 1002, representation: STRUCTURE)
    end
    assert_match(/leaves its region/, error.message)
  end

  def test_first_word_no_object_starts_with_is_refused
    assert_raises(O::ObjectError) do
      O.walk(memory(1000 => word("DTP-FIX", 1)), LAYOUT, origin: 1000, limit: 1001, representation: STRUCTURE)
    end
  end

  def test_unused_header_type_is_refused
    fast = header("%HEADER-TYPE-FAST-FEF-FIXED-ARGS-NO-LOCALS")
    assert_raises(O::ObjectError) do
      O.walk(memory(1000 => fast), LAYOUT, origin: 1000, limit: 1001, representation: STRUCTURE)
    end
  end

  # -- List regions -------------------------------------------------------

  def test_list_walk_ends_objects_at_cdr_nil_and_cdr_error
    words = layout_at(1000, [word("DTP-FIX", 1, cdr: "CDR-NEXT"), word("DTP-FIX", 2, cdr: "CDR-NIL"),
                             word("DTP-FIX", 3, cdr: "CDR-NORMAL"), word("DTP-FIX", 4, cdr: "CDR-ERROR"),
                             word("DTP-HEADER-FORWARD", 9000), 0])
    items = O.walk(memory(words), LAYOUT, origin: 1000, limit: 1006, representation: LIST)
    assert_equal [2, 2, 2], items.map(&:size)
  end

  def test_list_without_an_end_is_refused
    words = layout_at(1000, [word("DTP-FIX", 1, cdr: "CDR-NEXT")])
    assert_raises(O::ObjectError) { O.walk(memory(words), LAYOUT, origin: 1000, limit: 1001, representation: LIST) }
  end

  # -- Symbols and names --------------------------------------------------

  # A symbol at 3000 whose print name, an ART-STRING at 3100, is name.
  def symbol_words(name, at: 3000, string: 3100)
    data = name.bytes.each_slice(4).map { |chars| chars.each_with_index.sum { |c, i| c << (8 * i) } }
    layout_at(at, [word("DTP-SYMBOL-HEADER", string), 0, 0, 0, 0]).merge(layout_at(string, [array("ART-STRING", name.size), *data]))
  end

  def test_print_name_unpacks_four_characters_per_word_from_the_low_byte
    assert_equal "BLORT-ZAP", O.print_name(memory(symbol_words("BLORT-ZAP")), LAYOUT, symbol: 3000)
  end

  def test_print_name_that_is_not_a_string_is_refused
    words = symbol_words("AB").merge(3100 => array("ART-Q", 2))
    assert_raises(O::ObjectError) { O.print_name(memory(words), LAYOUT, symbol: 3000) }
  end

  def test_print_name_longer_than_the_bound_is_refused
    words = symbol_words("AB").merge(3100 => array("ART-STRING", 0, long: true), 3101 => word("DTP-FIX", 1 << 20))
    assert_raises(O::ObjectError) { O.print_name(memory(words), LAYOUT, symbol: 3000) }
  end

  def test_function_name_prints_a_symbol_or_a_list_of_symbols
    name_word = LAYOUT.fef_name_word
    words = symbol_words("FROB").merge(symbol_words("GLUE", at: 3200, string: 3300))
    words[4000 + name_word] = word("DTP-SYMBOL", 3000)
    assert_equal "FROB", O.function_name(memory(words), LAYOUT, fef: 4000)
    words.merge!(layout_at(4500, [word("DTP-SYMBOL", 3200, cdr: "CDR-NORMAL"), word("DTP-LIST", 4600)]),
                 layout_at(4600, [word("DTP-SYMBOL", 3000, cdr: "CDR-NEXT"), word("DTP-FIX", 9, cdr: "CDR-NIL")]))
    words[4000 + name_word] = word("DTP-LIST", 4500)
    assert_equal "(GLUE FROB #<#{code("DTP-FIX")} 11>)", O.function_name(memory(words), LAYOUT, fef: 4000)
  end

  def build_layout(word: WORD) = O::Layout.new(objects: OBJECTS, word:, fef: TABLES["fef"])

  def test_a_word_table_without_the_pointer_field_is_refused
    fields = WORD.list(:word_q_fields)
    lists = WORD.lists.merge(word_q_fields: fields.with(entries: fields.entries.reject { _1.name == "%%Q-POINTER" }))
    error = assert_raises(O::ObjectError) { build_layout(word: WORD.with(lists:)) }
    assert_match(/word table lacks %%Q-POINTER/, error.message)
  end

  # The layout reads the dispatches the model names (rules/objects.dl's
  # objects_section); the table's checks are the rules' constraints
  # (tests/tools/test_objects_rules.rb).
  def test_the_layout_sizes_a_legal_value_of_every_dispatch
    OBJECTS.dispatches.each do |section|
      legal = OBJECTS.table.dig(section, "entries").find { _1["action"] != "illegal" }
      assert_equal legal["name"], LAYOUT.size_of(section, legal["value"])["name"], section
    end
  end
end
