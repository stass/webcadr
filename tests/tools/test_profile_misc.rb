# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/misc"
require_relative "../../tools/lib/lm/profile/misc_facts"

# Runs the misc extractor on an invented miniature of the DEFMIC file: the
# form is the release's, the names and numbers are made up to exercise each
# rule.
class TestProfileMisc < Minitest::Test
  P = LM::Profile
  Member = Data.define(:path, :bytes, :sha256)

  MINI = <<~LISP
    ;-*- Mode:LISP; Base:8; Readtable:T -*-
    ;(DEFMIC COMMENTED 300 (X) T)
    (DEFMIC (FRONT . M-FRONT) 300 (X) T T)
    (DEFMIC PAIR-UP 301 (LEFT RIGHT) T)
    (DEFMIC NOTHING 302 NIL NIL T)
    (defmic gather 303 (head &rest tail) t t)
    (DEFMIC SPILL 304 (&REST STUFF COUNT) NIL T)
    (DEFMIC DECIMAL 200. () NIL)
    (DEFMIC SAME-OP 305 (X) T)
    (DEFMIC (OTHER-NAME . SAME-OP) 305 (X) T)
    (DEFPROP SAME-OP 305 QLVAL)
    (DEFMIC HIGH 1777 (X) T)
  LISP

  def file(text) =
    P.read(Member.new(path: "sys/cold/mini.lisp", bytes: text, sha256: Digest::SHA256.hexdigest(text)))

  def entries(text = MINI) = P::Misc.extract(file(text)).fetch("instructions").fetch("entries")

  def entry(name, text = MINI) = entries(text).find { _1.fetch("name") == name }

  def refuse(text, pattern)
    error = assert_raises(P::ExtractError) { entries(text) }
    assert_match pattern, error.message
  end

  def test_entries_follow_the_file_and_cite_their_form
    assert_equal %w[FRONT PAIR-UP NOTHING GATHER SPILL DECIMAL SAME-OP OTHER-NAME HIGH],
                 entries.map { _1.fetch("name") }
    assert_equal [3, 4, 5, 6, 7, 8, 9, 10, 12], entries.map { _1.dig("citation", "line") }
    assert_equal({ "file" => "sys/cold/mini.lisp", "line" => 3, "sha256" => Digest::SHA256.hexdigest(MINI) },
                 entries.first.fetch("citation"))
    assert_equal({ "form" => "DEFMIC" }, P::Misc.extract(file(MINI)).fetch("instructions").except("entries"))
  end

  # The facts give an entry with &REST a misc_rest row of its own and one
  # without none; a key no row maps fails rather than being dropped.
  def test_the_facts_give_rest_arguments_a_row_and_refuse_an_unmapped_key
    facts = P::MiscFacts.call(P::Misc.extract(file(MINI))).flat_map(&:facts)
    ids = facts.select { _1.relation == "misc_entry" }.to_h { [_1.values[:name], _1.values[:id]] }
    assert_equal [[ids.fetch("GATHER"), 1], [ids.fetch("SPILL"), 2]],
                 facts.select { _1.relation == "misc_rest" }.map { _1.values.values_at(:entry, :count) }
    section = P::Misc.extract(file(MINI))
    extra = { "instructions" => section.fetch("instructions").then { _1.merge("entries" => [_1.fetch("entries").first.merge("note" => "x")]) } }
    error = assert_raises(P::ExtractError) { P::MiscFacts.call(extra) }
    assert_match(/misc: a key or value the facts do not map/, error.message)
  end

  def test_numbers_are_read_in_the_file_base_unless_written_decimal
    assert_equal [0o300, 0o301, 0o302, 0o303, 0o304, 200, 0o305, 0o305, 0o1777], entries.map { _1.fetch("number") }
  end

  def test_a_dotted_name_separates_function_and_instruction
    assert_equal %w[FRONT M-FRONT], entry("FRONT").values_at("name", "instruction")
    assert_equal %w[PAIR-UP PAIR-UP], entry("PAIR-UP").values_at("name", "instruction")
  end

  def test_flags_read_lisp_function_p_and_the_optional_no_qintcmp
    assert_equal [true, false], entry("FRONT").values_at("lisp_function", "qintcmp")
    assert_equal [true, true], entry("PAIR-UP").values_at("lisp_function", "qintcmp")
    assert_equal [false, false], entry("NOTHING").values_at("lisp_function", "qintcmp")
    assert_equal [false, true], entry("DECIMAL").values_at("lisp_function", "qintcmp")
  end

  def test_arguments_are_counted_around_rest
    assert_equal [2, nil], entry("PAIR-UP").values_at("arguments", "rest_arguments")
    assert_equal [0, nil], entry("NOTHING").values_at("arguments", "rest_arguments")
    assert_equal [0, nil], entry("DECIMAL").values_at("arguments", "rest_arguments")
    assert_equal [1, 1], entry("GATHER").values_at("arguments", "rest_arguments")
    assert_equal [0, 2], entry("SPILL").values_at("arguments", "rest_arguments")
  end

  def test_entries_naming_one_instruction_are_aliases_not_conflicts
    assert_equal %w[SAME-OP SAME-OP], [entry("SAME-OP"), entry("OTHER-NAME")].map { _1.fetch("instruction") }
    assert(entries.none? { _1.key?("status") })
  end

  def test_shared_numbers_and_names_are_kept_and_marked_unverified
    text = "#{MINI}(DEFMIC STRANGER 301 (A B) T)\n(DEFMIC PAIR-UP 306 (A B) T)\n"
    pair, stranger, again = entries(text).values_at(1, -2, -1)
    assert_equal [["STRANGER", 13], ["PAIR-UP", 14]], pair.fetch("conflicts_with").map(&:values)
    assert_equal [["PAIR-UP", 4]], stranger.fetch("conflicts_with").map(&:values)
    assert_equal [["PAIR-UP", 4]], again.fetch("conflicts_with").map(&:values)
    assert_equal [[0o301, "unverified"], [0o301, "unverified"], [0o306, "unverified"]],
                 [pair, stranger, again].map { _1.values_at("number", "status") }
    assert_match(/\AE2: /, pair.fetch("confirm"))
    assert_nil entry("FRONT", text)["status"]
  end

  def test_an_alias_that_disagrees_conflicts
    text = MINI.sub("(OTHER-NAME . SAME-OP) 305 (X)", "(OTHER-NAME . SAME-OP) 305 (X Y)")
    assert_equal [["OTHER-NAME", 10]], entry("SAME-OP", text).fetch("conflicts_with").map(&:values)
    text = MINI.sub("(OTHER-NAME . SAME-OP) 305", "(OTHER-NAME . SAME-OP) 306")
    assert_equal "unverified", entry("OTHER-NAME", text).fetch("status")
    text = MINI.sub("(OTHER-NAME . SAME-OP) 305 (X) T", "(OTHER-NAME . SAME-OP) 305 (X) T T")
    assert_equal "unverified", entry("OTHER-NAME", text).fetch("status")
    text = MINI.sub("(OTHER-NAME . SAME-OP) 305 (X) T", "(OTHER-NAME . SAME-OP) 305 (X) NIL")
    assert_equal "unverified", entry("SAME-OP", text).fetch("status")
  end

  def test_a_name_used_as_another_instruction_conflicts
    text = "#{MINI}(DEFMIC (EXTRA . FRONT) 311 (X) T)\n"
    assert_equal [["EXTRA", 13]], entry("FRONT", text).fetch("conflicts_with").map(&:values)
    assert_equal [["FRONT", 3]], entry("EXTRA", text).fetch("conflicts_with").map(&:values)
  end

  def test_empty_list_reads_as_nil_and_zero_is_a_number
    empty = entry("EMPTY", "#{MINI}(DEFMIC EMPTY 0 () () ())\n")
    assert_equal [0, 0, nil, false, true], empty.values_at("number", "arguments", "rest_arguments", "lisp_function", "qintcmp")
  end

  def test_a_repeated_identical_form_conflicts
    text = "#{MINI}(DEFMIC HIGH 1777 (X) T)\n"
    assert_equal [["HIGH", 13]], entries(text)[-2].fetch("conflicts_with").map(&:values)
  end

  def test_lambda_list_keywords_follow_the_release_rules
    refuse(MINI.sub("(head &rest tail) t t", "(head &rest tail) t"), /only one &REST, with no-qintcmp/)
    refuse(MINI.sub("(LEFT RIGHT) T", "(LEFT &OPTIONAL RIGHT) T T"), /arglist has &OPTIONAL/)
    refuse(MINI.sub("(head &rest tail)", "(&rest a &rest b)"), /arglist has &REST &REST/)
    refuse(MINI.sub("(head &rest tail)", "(head &rest)"), /nothing follows &REST/)
    refuse(MINI.sub("(head &rest tail)", "(&rest a b)"), /&REST of a Lisp function/)
    refuse(MINI.sub("(&REST STUFF COUNT)", "(&REST)"), /nothing follows &REST/)
  end

  def test_package_qualified_symbols_are_refused
    refuse("#{MINI}(SI:DEFMIC LATER 310 (X) T)\n", /:13: DEFMIC is not \(DEFMIC name number/)
    refuse(MINI.sub("(head &rest tail)", "(head :&rest tail)"), /arglist is not a proper list of unqualified symbols/)
    refuse(MINI.sub("(LEFT RIGHT) T", "(LEFT RIGHT) SI:T"), /lisp-function-p is not T or NIL/)
  end

  def test_malformed_forms_are_refused
    refuse(MINI.sub("PAIR-UP 301 (LEFT RIGHT) T", "PAIR-UP 301 (LEFT RIGHT)"), /is not \(DEFMIC name number/)
    refuse(MINI.sub("PAIR-UP 301 (LEFT RIGHT) T", "PAIR-UP 301 (LEFT RIGHT) T T T"), /is not \(DEFMIC name number/)
    refuse(MINI.sub("(DEFMIC PAIR-UP 301 (LEFT RIGHT) T)", "(DEFMIC PAIR-UP 301 (LEFT RIGHT) T . T)"),
           /is not \(DEFMIC name number/)
    refuse("#{MINI}(DEFMIC . LATER)\n", /is not \(DEFMIC name number/)
    refuse(MINI.sub("(FRONT . M-FRONT)", "(FRONT M-FRONT)"), /name is not a symbol or \(function \. instruction\)/)
    refuse(MINI.sub("(FRONT . M-FRONT)", "\"FRONT\""), /name is not a symbol/)
    refuse(MINI.sub("(FRONT . M-FRONT)", "SI:FRONT"), /name is not a symbol/)
    refuse(MINI.sub("HIGH 1777", "HIGH 2000"), /number is not an integer in 0\.\.1777 octal/)
    refuse(MINI.sub("HIGH 1777", "HIGH -1"), /number is not an integer/)
    refuse(MINI.sub("HIGH 1777", "HIGH H"), /number is not an integer/)
    refuse(MINI.sub("(X) T T)", "(X) YES T)"), /lisp-function-p is not T or NIL/)
    refuse(MINI.sub("(X) T T)", "(X) T 1)"), /no-qintcmp is not T or NIL/)
    refuse(MINI.sub("(LEFT RIGHT)", "(LEFT . RIGHT)"), /arglist is not a proper list of unqualified symbols/)
    refuse(MINI.sub("(LEFT RIGHT)", "(LEFT 2)"), /arglist is not a proper list of unqualified symbols/)
    refuse(MINI.sub("(LEFT RIGHT)", "LEFT"), /arglist is not a proper list of unqualified symbols/)
  end

  # Forms the reader keeps without interpreting them are never taken as
  # the value they would produce.
  def test_opaque_reader_forms_are_refused_where_a_value_is_needed
    ["1.5", "#.(+ 1 2)", "#,X", "#(1)", "#/A", "#\x03/A", "#\x10F 1\x11"].each do |opaque|
      refuse(MINI.sub("HIGH 1777", "HIGH #{opaque}"), /number is not an integer/)
    end
  end

  def test_a_defmic_that_is_conditional_quoted_or_nested_is_refused
    refuse("#{MINI}#+LAMBDA (DEFMIC LATER 310 (X) T)\n", /:13: DEFMIC is conditional, quoted or nested/)
    refuse("#{MINI}(SETQ L '((DEFMIC LATER 310 (X) T)))\n", /DEFMIC is conditional, quoted or nested/)
    refuse("#{MINI}(PROGN (DEFMIC LATER 310 (X) T))\n", /DEFMIC is conditional, quoted or nested/)
    refuse("#{MINI}#\x10F (DEFMIC LATER 310 (X) T)\x11\n", /DEFMIC is conditional, quoted or nested/)
  end

  def test_a_file_without_defmic_forms_has_no_entries
    assert_empty entries(";-*- Base:8 -*-\n(DEFPROP X 1 QLVAL)\n")
  end
end
