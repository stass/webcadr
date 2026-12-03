# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/lisp_reader"

# The snippets below are invented; they exercise the release's syntax
# without quoting any release file.
class TestLispReader < Minitest::Test
  R = LM::LispReader

  def read(body, base: 8, header: nil) =
    R.read("#{header || ";-*- Mode:LISP; Base:#{base}; Readtable:ZL -*-"}\n#{body}", file: "t.lisp").forms

  def one(body, **) = read(body, **).then { assert_equal(1, _1.size) && _1.first }

  def value(body, **) = one(body, **).value

  def refuse(body, pattern, **)
    error = assert_raises(R::ReadError) { read(body, **) }
    assert_match pattern, error.message
    error
  end

  def sym(name, package: nil, line: 2) = R::Sym.new(package:, name:, line:)

  def test_attributes_come_from_the_first_line
    source = R.read(";-*- Mode:LISP; Package:FOO; Base:10. -*-\n", file: "t.lisp")
    assert_equal({ "MODE" => "LISP", "PACKAGE" => "FOO", "BASE" => "10." }, source.attributes)
    assert_empty source.forms
  end

  def test_traditional_readtable_names_are_accepted
    %w[ZL T Traditional Zetalisp].each { assert_empty read("", header: ";-*- Base:8; Readtable:#{_1} -*-") }
  end

  def test_other_readtables_and_missing_or_bad_base_are_refused
    refuse("", /Readtable CL is not supported/, header: ";-*- Base:8; Readtable:CL -*-")
    refuse("", /Syntax COMMON-LISP is not supported/, header: ";-*- Base:8; Syntax:Common-Lisp -*-")
    refuse("", /repeated attributes READTABLE/, header: ";-*- Base:8; Readtable:CL; Readtable:ZL -*-")
    refuse("", /t.lisp:1: no Base attribute/, header: ";-*- Mode:LISP -*-")
    refuse("", /bad Base attribute/, header: ";-*- Base:40 -*-")
    refuse("", /bad Base attribute/, header: ";-*- Base:eight -*-")
  end

  def test_comments_are_skipped_and_lines_counted
    forms = read("; a comment\nFOO #| one #| nested |# /|# still |#\n  BAR")
    assert_equal [sym("FOO", line: 3), sym("BAR", line: 4)], forms
  end

  def test_symbols_are_upcased_unless_escaped
    assert_equal sym("ABC"), one("abc")
    assert_equal sym("AbC"), one("A/bC")
    assert_equal sym("x y(z"), one("|x y/(z|")
    assert_equal sym("FOO#BAR"), one("foo#bar")
  end

  def test_escaped_tokens_are_symbols_even_when_numeric
    assert_equal sym("12"), one("/12")
    assert_equal sym("."), one("/.")
  end

  def test_package_prefixes_apply_to_the_next_form
    assert_equal sym("X", package: "SI"), one("si::x")
    assert_equal sym("FOO", package: "GLOBAL"), one("GLOBAL:FOO")
    assert_equal sym("KEY", package: "KEYWORD"), one(":key")
    list = one("GLOBAL:(A (B) SI:C)")
    assert_equal [sym("A", package: "GLOBAL"), sym("C", package: "SI")], list.items.values_at(0, 2)
    assert_equal sym("B", package: "GLOBAL"), list.items[1].items.first
  end

  def test_integers_read_in_the_file_base
    assert_equal 15, value("17")
    assert_equal 17, value("17", base: 10)
    assert_equal(-12, value("-14"))
    assert_equal 5, value("+5")
  end

  def test_trailing_point_makes_an_integer_decimal
    assert_equal 17, value("17.")
    assert_equal(-24, value("-24."))
  end

  def test_scale_suffixes_shift_or_multiply
    assert_equal 1 << 12, value("1_14")
    assert_equal 3 << 23, value("3_23.")
    assert_equal 2 * (8**3), value("2^3")
    assert_equal 1 << 4, value("1_+4")
  end

  # Digits 8 and 9 count in every base, accumulated as value*base+digit.
  def test_digit_beyond_base_accumulates_as_the_release_reader_does
    assert_equal 8, value("8")
    assert_equal 16, value("18")
  end

  def test_radix_prefixes
    assert_equal 15, value("#o17", base: 10)
    assert_equal 255, value("#xff")
    assert_equal 5, value("#B101")
    assert_equal 255, value("FF", base: 16)
    assert_equal 15, value("#x+F")
  end

  # Above base 10, letters below the base are digits, never exponent markers.
  def test_letters_that_mark_exponents_are_digits_above_base_ten
    assert_equal [0x1E5, 0x2D, 0x1F], read("#x1E5 #x2D #x1F").map(&:value)
    assert_equal 0x1E5, value("1E5", base: 16)
  end

  # The release reads any form in the radix: a symbol stays a symbol, and
  # a quoted list has its integers read in the radix.
  def test_radix_prefix_reads_any_following_form_in_its_base
    assert_equal sym("G1"), one("#xG1")
    quoted = one("#o'(17)", base: 10)
    assert_equal [:quote, 15], [quoted.kind, quoted.form.items.first.value]
  end

  def test_sharp_digits_r_reads_the_next_form_in_that_base
    assert_equal [5, 17, 255], read("#2r101 #10R 17 #16R ff").map(&:value)
    assert_equal [8, 9], one("#10r(8 9)").items.map(&:value)
    assert_equal sym("ZZ"), one("#36R/ZZ")
    refuse("#37R1", /unsupported syntax #37R/)
    refuse("#1R1", /unsupported syntax #1R/)
    refuse("#1000R1", /unsupported syntax #100/)
    refuse("#2x1", /unsupported syntax #2x/)
    refuse("#10", /end of file after #10/)
  end

  # The release reads the whole next form in the radix (XR-#O-MACRO in
  # sys/io/read.lisp), so a list after #o has its integers read in base 8.
  def test_radix_prefix_reads_a_following_list_in_its_base
    list = one("#o(10 (17 9.))", base: 10)
    assert_equal 8, list.items.first.value
    assert_equal [15, 9], list.items.last.items.map(&:value)
    assert_equal 10, value("10", base: 10)
  end

  def test_symbols_that_start_like_numbers_stay_symbols
    assert_equal [sym("1+"), sym("1-"), sym("+"), sym("-"), sym("..."), sym("1_"), sym("1D"), sym("2S")],
                 read("1+ 1- + - ... 1_ 1d 2s")
  end

  # Floats, ratios and complex numbers are kept as written: the reader
  # converts only integers.
  def test_other_numbers_are_kept_as_text
    assert_equal ["1.5", ".5", "-1E5", "2.5S0", "1F21", "3.0D-2", "1\\2", "2I", "0+0I", "1.5S0-2.0S0I"],
                 read("1.5 .5 -1e5 2.5s0 1f21 3.0d-2 1\\2 2i 0+0i 1.5s0-2.0s0i").map(&:text)
    assert_equal R::NumberText.new(text: "1.5", line: 2), one("1.5", base: 16)
  end

  def test_strings_use_slash_as_escape
    assert_equal "a\"b/c", value("\"a/\"b//c\"")
    assert_equal "two\nlines", value("\"two\nlines\"")
  end

  # A string is data: it may hold any byte of the Lisp Machine character
  # set, such as the key names the release's prompts print.
  def test_strings_hold_any_byte
    assert_equal "a\x7f\x14b".b, value("\"a\x7f\x14b\"").b
    refuse("\x7f", /byte 0x7f is outside the supported character set/)
  end

  def test_quote_backquote_and_commas
    forms = read("'a `(b ,c ,@d ,.f) #'e")
    assert_equal %i[quote backquote function], forms.map(&:kind)
    assert_equal %i[comma comma_at comma_dot], forms[1].form.items.drop(1).map(&:kind)
    assert_equal sym("F"), forms[1].form.items.last.form
    assert_equal sym("E"), forms[2].form
  end

  def test_dotted_pairs
    pair = one("(a . 1)")
    assert_equal [sym("A")], pair.items
    assert_equal R::Int.new(value: 1, line: 2), pair.tail
    assert_nil one("(a .b)").tail
  end

  def test_characters
    assert_equal ["x", "(", " ", "Q"], read("#/x #/( #/  #\\Q").map(&:char)
  end

  # The release's tables write control characters of the Lisp Machine
  # character set (such as ALTMODE, byte 0x1b) as "#/" then the byte itself.
  def test_a_character_literal_may_name_a_control_byte
    assert_equal ["\e", "\x04", "\x7f\b", "y"], read("#/\e #/\x04 #/\x7f\b #/y").map(&:char)
    refuse("#/", /end of file after #\//)
    refuse("#/\x7f", /end of file after #\/ and 0x7f/)
  end

  def test_sharp_control_z_skips_one_character_then_reads_a_character
    assert_equal [R::Char.new(char: "&", line: 2), R::CharName.new(name: "SPACE", line: 2)],
                 read("#\x1a/& #\x1a/space")
    refuse("#\x1a", /end of file after #\^Z/)
  end

  def test_named_characters_are_kept_as_names
    assert_equal [R::CharName.new(name: "SPACE", line: 2), R::Char.new(char: "x", line: 2)], read("#/space #/x")
    assert_equal R::List.new(items: [sym("F"), R::CharName.new(name: "C-Q", line: 2)], tail: nil, line: 2),
                 one("(f #/c-q)")
    refuse("#/a#{"b" * (R::MAX_TOKEN + 1)}", /token longer than/)
  end

  # A character name is a token: "/" escapes the next character.
  def test_character_names_honour_escapes
    assert_equal [R::CharName.new(name: "M-'", line: 2), R::CharName.new(name: "C-x", line: 2)], read("#/m-/' #\\c-/x")
    refuse("#/si:foo", /character name with a package prefix/)
  end

  def test_feature_conditionals_are_kept_as_nodes
    form = one("#+cadr 40")
    assert form.if_present
    assert_equal sym("CADR", package: "KEYWORD"), form.feature
    assert_equal 32, form.form.value
    refute one("#-(or lambda 10) x").if_present
    assert_equal 10, one("#-(or lambda 10) x").feature.items[2].value
  end

  # "#(" is a vector of the forms up to ")".
  def test_vectors_are_marked_lists
    vector = one("#(a 1)")
    assert_equal :vector, vector.kind
    assert_equal [sym("A"), R::Int.new(value: 1, line: 2)], vector.form.items
    refuse("#(a . b)", /dotted vector/)
  end

  # "#" 0x10 flavor forms... 0x11 is an instance, kept as its flavor and forms.
  def test_instances_keep_their_flavor_and_forms
    instance = one("#\x10fs:pathname \"a; b\"\n 1\x11")
    assert_equal R::Instance.new(flavor: sym("PATHNAME", package: "FS"),
                                 forms: [R::Str.new(value: "a; b", line: 2), R::Int.new(value: 1, line: 3)], line: 2),
                 instance
    assert_equal [sym("A"), sym("B")], one("(#\x10x a\x11 b)").then { [_1.items.first.forms.first, _1.items.last] }
    refuse("#\x10x a", /t.lisp:2: unterminated instance/)
    refuse("(a \x11)", /unmatched 0x11/)
    refuse("a\x11", /unmatched 0x11/)
  end

  # Control-bit characters between "#" and "/" or "\" add their bits
  # (0x02: 1, 0x03: 2, 0x06: 3, 0x07: 4) to the character.
  def test_bit_prefixes_mark_a_character
    meta = one("#\x03/)")
    assert_equal R::CharBits.new(bits: 2, char: R::Char.new(char: ")", line: 2), line: 2), meta
    assert_equal 5, one("#\x02\x07\\rubout").bits
    assert_equal R::CharName.new(name: "RUBOUT", line: 2), one("#\x07\x07\\rubout").char
    refuse("#\x02\x03x", /unsupported syntax #0x02 0x03 x/)
    refuse("#\x03", /end of file after #/)
    refuse("#\e", /unsupported syntax #0x1b/)
  end

  # Bit bytes are read in a loop, so a long run cannot exhaust the stack.
  def test_a_long_run_of_bit_prefixes_reads
    assert_equal 1, one("##{"\x02" * 20_000}/a").bits
  end

  def test_unsupported_sharp_syntax_is_refused
    refuse("#*101", /unsupported syntax #\*/)
    refuse("#n(foo)", /unsupported syntax #n/)
  end

  # "#." and "#," evaluate their form at read or load time; the reader
  # keeps the form instead.
  def test_evaluated_forms_are_kept_unevaluated
    assert_equal %i[read_eval load_eval], read("#.(foo 1) #,bar").map(&:kind)
    assert_equal sym("BAR"), read("#.(foo 1) #,bar").last.form
  end

  # The release reads the form after "#Q" and discards the one after "#M",
  # whatever the features.
  def test_sharp_q_keeps_its_form_and_sharp_m_drops_it
    assert_equal [sym("A"), sym("B"), sym("D")], one("(a #Q b #M (c 1) d)").items
    assert_equal [R::Int.new(value: 5, line: 3)], read("#m x\n5")
    assert_equal sym("Y"), one("'#M x y").form
    assert_equal sym("C"), one("(a . #M b c)").tail
    assert_empty read("#M x")
    refuse("(a #M)", /unmatched close parenthesis/)
  end

  # "PKG#:" is a package prefix like "PKG:"; an escaped "#" is part of the
  # name.
  def test_sharp_package_prefix_names_the_package_before_the_sharp
    assert_equal sym("BAR", package: "FOO"), one("foo#:bar")
    assert_equal [sym("A", package: "FOO")], one("FOO#:(A)").items
    assert_equal sym("BAR", package: "FOO#"), one("foo/#:bar")
  end

  def test_unterminated_forms_name_the_line_they_start_on
    refuse("\n\"abc", /t.lisp:3: unterminated string/)
    refuse("(a\n(b)", /t.lisp:2: unterminated list/)
    refuse("#| a #| b |#", /t.lisp:2: unterminated #\| comment/)
    refuse("|abc", /unterminated \|/)
    refuse("abc/", /end of file after \//)
    refuse("'", /end of file where a form was expected/)
  end

  def test_misplaced_dots_and_parentheses_are_refused
    refuse(")", /unmatched close parenthesis/)
    refuse(".", /dot outside a list/)
    refuse("( . a)", /dot at the start of a list/)
    refuse("(a . b c)", /more than one form after a dot/)
  end

  def test_nesting_is_bounded
    refuse("#{"(" * (R::MAX_DEPTH + 1)}#{")" * (R::MAX_DEPTH + 1)}", /nested deeper than #{R::MAX_DEPTH}/)
    refuse("#{"'" * (R::MAX_DEPTH + 1)}a", /nested deeper/)
    assert_kind_of R::List, one("#{"(" * (R::MAX_DEPTH - 1)}#{")" * (R::MAX_DEPTH - 1)}")
  end

  def test_tokens_and_scales_are_bounded
    refuse("a" * (R::MAX_TOKEN + 1), /token longer than/)
    refuse("1_#{(R::MAX_SCALE + 1).to_s(8)}", /exceeds #{R::MAX_SCALE}/)
  end

  def test_bytes_outside_the_character_set_are_refused_except_in_comments
    refuse("a\x16b", /byte 0x16 is outside the supported character set/)
    refuse("\"\xC3\xA9\"", /byte 0xc3/)
    assert_equal [sym("A", line: 3)], read("; caf\xC3\xA9 \x1b\nA")
  end

  # Graphics of the Lisp Machine character set (bytes below 0x20 other
  # than whitespace) are symbol constituents, as in the traditional
  # readtable.
  def test_graphic_characters_are_symbol_constituents
    assert_equal R::List.new(items: [sym("\x1d"), sym("X"), sym("\x1aY")], tail: nil, line: 2),
                 one("(\x1d x \x1ay)")
    assert_equal [sym("A\x1cB"), sym("\x00\x06\x10\x1b"), sym("Q\x0bR\x19")], read("a\x1cb \x00\x06\x10\x1b q\x0br\x19")
  end

  def test_a_given_base_reads_a_file_without_a_base_attribute
    assert_equal 8, R.read(";-*- Mode:Midas -*-\n10", file: "t.lisp", base: 8).forms.first.value
    assert_equal 10, R.read(";-*- Base:10. -*-\n10", file: "t.lisp", base: 10).forms.first.value
    error = assert_raises(R::ReadError) { R.read(";-*- Base:10. -*-\n", file: "t.lisp", base: 8) }
    assert_match(/Base attribute 10 differs from the given base 8/, error.message)
    error = assert_raises(R::ReadError) { R.read(";-*- Mode:Midas -*-\n", file: "t.lisp", base: 40) }
    assert_match(/given base 40 is not in 2..36/, error.message)
  end
end
