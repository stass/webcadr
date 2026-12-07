# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/function_names"
require_relative "../../tools/lib/lm/fef"
require_relative "../../tools/lib/lm/objects_table"
require_relative "../../tools/lib/lm/word"

# FEF names as the Inside view's reading gives them (src/observe/observe.c),
# read from a hand-built world of symbols, lists and FEF name words, and the
# area names read from a hand-built AREA-NAME table.
class TestFunctionNames < Minitest::Test
  N = LM::FunctionNames
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  WORD = LM::Word.load(PROFILE)
  LAYOUT = LM::Objects::Layout.new(objects: LM::ObjectsTable.load(PROFILE), word: WORD, fef: LM::Fef.load(PROFILE).table)
  CODES = %i[word_data_types word_header_types word_array_types word_cdr_codes].map { WORD.codes(_1) }.reduce(:merge).freeze
  NAME_WORD = LAYOUT.fef_name_word

  def word(type, pointer = 0, cdr: "CDR-NORMAL") = (CODES.fetch(cdr) << 30) | (CODES.fetch(type) << 25) | pointer
  def at(base, words) = words.each_with_index.to_h { |w, i| [base + i, w] }
  def memory(words) = ->(address) { words.fetch(address) { raise LM::Objects::ObjectError, "no word at #{address}" } }

  # A symbol at `symbol` whose print name, a short ART-STRING, is at symbol + 10.
  def symbol(symbol, name)
    string = symbol + 10
    data = name.b.bytes.each_slice(4).map { |chars| chars.each_with_index.sum { |c, i| c << (8 * i) } }
    header = word("DTP-ARRAY-HEADER", (CODES.fetch("ART-STRING") << 19) | (1 << 12) | name.bytesize)
    at(symbol, [word("DTP-SYMBOL-HEADER", string)]).merge(at(string, [header, *data]))
  end

  SYMBOLS = { "FROB" => 1000, "METHOD" => 1100, "WINDOW" => 1200, "NIL" => 1300 }.freeze
  def sym(name, cdr: "CDR-NEXT") = word("DTP-SYMBOL", SYMBOLS.fetch(name), cdr:)
  def world = SYMBOLS.map { |name, address| symbol(address, name) }.reduce(:merge)

  # The name of a FEF at 5000 whose name word is `name`, in world plus `extra`.
  def name_of(name, extra = {}) = N.name(memory(world.merge(extra).merge(5000 + NAME_WORD => name)), LAYOUT, fef: 5000)

  def test_a_symbol_names_the_fef_by_its_print_name
    assert_equal "FROB", name_of(sym("FROB"))
  end

  def test_a_list_name_reads_through_cdr_next_to_cdr_nil
    list = at(6000, [sym("METHOD"), sym("WINDOW"), sym("FROB", cdr: "CDR-NIL")])
    assert_equal "(METHOD WINDOW FROB)", name_of(word("DTP-LIST", 6000), list)
  end

  def test_cdr_normal_follows_a_list_ends_at_nil_and_shows_any_other_cdr_as_a_dotted_tail
    list = at(6000, [sym("METHOD", cdr: "CDR-NORMAL"), word("DTP-LIST", 6100)])
           .merge(at(6100, [sym("FROB", cdr: "CDR-NORMAL"), sym("NIL")]))
    assert_equal "(METHOD FROB)", name_of(word("DTP-LIST", 6000), list)
    dotted = at(6000, [sym("METHOD", cdr: "CDR-NORMAL"), word("DTP-FIX", 7)])
    assert_equal "(METHOD . ...)", name_of(word("DTP-LIST", 6000), dotted)
  end

  def test_a_list_past_eight_elements_ends_in_dots_with_no_space
    list = at(6000, Array.new(9) { sym("FROB") } + [sym("FROB", cdr: "CDR-NIL")])
    assert_equal "(#{Array.new(8, "FROB").join(" ")}...)", name_of(word("DTP-LIST", 6000), list)
  end

  def test_an_element_that_is_no_name_or_a_list_too_deep_shows_as_dots
    inner = at(6100, [word("DTP-LIST", 6200, cdr: "CDR-NIL")]).merge(at(6200, [word("DTP-LIST", 6300, cdr: "CDR-NIL")]))
                                                             .merge(at(6300, [sym("FROB", cdr: "CDR-NIL")]))
    list = at(6000, [word("DTP-FIX", 3, cdr: "CDR-NEXT"), word("DTP-LIST", 6100, cdr: "CDR-NIL")]).merge(inner)
    assert_equal "(... ((...)))", name_of(word("DTP-LIST", 6000), list)
  end

  def test_a_cdr_or_element_no_page_holds_ends_the_list_with_dots
    assert_equal "(FROB ...)", name_of(word("DTP-LIST", 6000), at(6000, [sym("FROB")]))
  end

  def test_unprintable_characters_show_as_question_marks_and_the_name_is_cut_to_64_bytes
    long = symbol(1400, "A\eB#{"C" * 80}")
    assert_equal "A?B#{"C" * 61}", name_of(word("DTP-SYMBOL", 1400), long)
  end

  def test_a_fef_whose_name_is_no_symbol_or_list_or_unreadable_has_no_name
    assert_nil name_of(word("DTP-FIX", 5))
    assert_nil name_of(word("DTP-SYMBOL", 9000))
    assert_nil N.name(memory(world), LAYOUT, fef: 5000)
  end

  def test_the_table_holds_the_named_fefs_by_address
    words = world.merge(7000 + NAME_WORD => sym("WINDOW"), 5000 + NAME_WORD => sym("FROB"), 8000 + NAME_WORD => word("DTP-FIX"))
    entries = N.table(memory(words), LAYOUT, addresses: [7000, 8000, 5000])
    assert_equal [[5000, "FROB"], [7000, "WINDOW"]], entries.map { [_1.address, _1.name] }
  end

  # An AREA-NAME table at 2000 whose entries are `entries` by area number, NIL for the rest.
  def area_names(entries, extra = {})
    table = at(2000, Array.new(N::AREAS) { entries.fetch(_1) { sym("NIL") } })
    N.area_names(memory(world.merge(extra).merge(table)), LAYOUT, table: 2000)
  end

  def test_the_area_names_are_the_in_use_areas_by_number_with_nil_entries_skipped
    entries = { 0 => sym("FROB", cdr: "CDR-NIL"), 1 => sym("NIL"), 2 => sym("WINDOW"), 0377 => sym("METHOD") }
    assert_equal [[0, "FROB"], [2, "WINDOW"], [0377, "METHOD"]], area_names(entries)
  end

  def test_an_area_name_shows_unprintable_characters_as_question_marks_cut_to_64_bytes
    assert_equal [[3, "A?B#{"C" * 61}"]], area_names({ 3 => word("DTP-SYMBOL", 1400) }, symbol(1400, "A\eB#{"C" * 80}"))
  end

  def test_an_area_entry_that_is_no_symbol_or_whose_name_cannot_be_read_refuses_the_table
    assert_raises(LM::Objects::ObjectError) { area_names({ 5 => word("DTP-FIX", 5) }) }
    assert_raises(LM::Objects::ObjectError) { area_names({ 5 => word("DTP-SYMBOL", 9000) }) }
    assert_raises(LM::Objects::ObjectError) { area_names({ 5 => word("DTP-SYMBOL", 1400) }, symbol(1400, "")) }
  end

  def test_an_area_table_entry_no_page_holds_refuses_the_table
    words = world.merge(at(2000, Array.new(N::AREAS - 1) { sym("NIL") }))
    assert_raises(LM::Objects::ObjectError) { N.area_names(memory(words), LAYOUT, table: 2000) }
  end
end
