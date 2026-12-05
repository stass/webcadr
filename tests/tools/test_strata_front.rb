# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "json"
require "rbconfig"
require "tmpdir"
require_relative "../../tools/lib/strata"
CASE_FILES = Dir[File.join(__dir__, "strata", "cases_*.rb")].sort.freeze unless defined?(CASE_FILES)
CASE_FILES.each { require _1 }

# The front end of Strata (docs/ruby-datalog.md section 7.1): source text
# to a checked, stratified Program. The spec cases test the language; this
# file tests the front end's own properties: the tree prints back to text
# that parses to it, refused column names build no class, hostile input
# raises a Strata error within the limits, and the library names nothing
# outside itself.
class TestStrataFront < Minitest::Test
  LIB = File.expand_path("../../tools/lib", __dir__)
  CASES = StrataSpec.constants.grep(/_CASES\z/).flat_map { StrataSpec.const_get(_1) }.freeze
  PRINT = ->(tree) { Strata::Syntax.print(tree) }

  # The round trip of one source: nil when parsing the printed tree gives
  # the tree back and printing is a fixed point, otherwise the difference.
  def round_trip_problem(text, printer: PRINT)
    tree = Strata.parse(text)
    printed = printer.call(tree)
    again = Strata.parse(printed)
    return nil if again == tree && PRINT.call(again) == PRINT.call(tree)

    "printed as #{printed[0, 200].inspect}"
  rescue Strata::Error => e
    "printed text does not parse: #{e.message}"
  end

  def parses?(text)
    Strata.parse(text)
    true
  rescue Strata::SourceError, Strata::ParseError, Strata::LimitError
    false
  end

  def test_every_case_rules_source_prints_back_to_its_tree
    sources = CASES.map(&:rules).uniq.select { parses?(_1) }
    assert_operator sources.size, :>, 150
    problems = sources.filter_map { |text| round_trip_problem(text)&.then { "#{text[0, 80].inspect}: #{_1}" } }
    assert_empty problems, problems.join("\n")
  end

  def test_the_round_trip_check_catches_a_printer_that_loses_a_base
    text = "relation a(x: 0x0..0xff).\na(x: 0x1f).\n"
    assert_nil round_trip_problem(text)
    decimal = ->(tree) { PRINT.call(tree).gsub(/0x(\h+)/) { Regexp.last_match(1).to_i(16).to_s } }
    refute_nil round_trip_problem(text, printer: decimal)
  end

  def test_trees_compare_without_their_locations
    assert_equal Strata.parse("a(x: 1).\n"), Strata.parse("\n\n   a( x:  1 ) .")
    refute_equal Strata.parse("a(x: 1).\n"), Strata.parse("a(x: 0x1).\n")
  end

  def test_the_printer_parenthesises_a_tree_built_in_ruby
    s = Strata::Syntax
    minus = ->(l, r) { s::Binary.new(op: :-, left: l, right: r) }
    tree = minus.call(s::Var.new(name: :a), minus.call(s::Var.new(name: :b), s::Var.new(name: :c)))
    assert_equal "a - (b - c)", tree.to_s
  end

  def test_a_refused_column_name_builds_no_class
    with_gc_off do
      before = Data.subclasses.size
      error = assert_raises(Strata::ProgramError) do
        Strata.program(text: "relation ok(x: integer).\nrelation r(id: symbol, hash: integer).\n")
      end
      assert_match(/hash/, error.message)
      assert_equal before, Data.subclasses.size
    end
  end

  def test_a_declaration_refused_after_its_columns_builds_no_class
    with_gc_off do
      before = Data.subclasses.size
      assert_raises(Strata::ProgramError) do
        Strata.program(text: "relation ok(x: integer).\nrelation r(id: symbol) lone per nothing.\n")
      end
      assert_equal before, Data.subclasses.size
    end
  end

  def test_nodes_come_after_the_nodes_they_depend_on
    program = Strata.program(text: <<~'DL')
      relation d(x: integer).
      relation a(x: integer).
      relation b(x: integer).
      relation c(x: integer).
      d(x:) if a(x:), a(x:).
      a(x:) if b(x:), b(x:).
      b(x:) if a(x:), c(x:).
    DL
    assert_equal [%i[c], %i[a b], %i[d]], program.nodes.map(&:sort)
  end

  def test_a_quote_in_a_comment_after_a_string_joins_nothing
    text = "relation r(a: string, b: integer).\nr(a: \"y\" # the \"b\" column\n  , b: 2).\n"
    fact = Strata.parse(text).last
    assert_equal ["y", 2], fact.atom.args.map { _1.value.value }
    assert_equal ["xy"], Strata.parse("r(a: \"x\" # \"\n \"y\").\n").map { _1.atom.args.first.value.value }
  end

  def test_a_string_open_at_the_end_of_the_source_is_a_parse_error
    error = assert_raises(Strata::ParseError) { Strata.parse("r(a: \"abc") }
    assert_equal [1, 6], [error.location.line, error.location.column]
  end

  def test_an_error_message_quoting_much_source_is_cut
    args = (["\"x\""] * 1000).join(", ")
    error = assert_raises(Strata::ProgramError) do
      Strata.program(text: "relation s(x: integer).\nforbid f if s(x:), x = cat(#{args}).\n")
    end
    assert_operator error.message.size, :<, 300
  end

  def test_a_valid_program_builds_one_row_class_per_relation
    with_gc_off do
      before = Data.subclasses.size
      program = Strata.program(text: "relation a(x: integer).\nrelation b(y: a, z: string).\n")
      assert_equal before + 2, Data.subclasses.size
      assert_equal %i[y z], program[:b].row.members
    end
  end

  def test_column_names_refused_and_accepted_by_their_definer
    %w[class hash with to_h then inspect freeze initialize initialize_copy initializer].each do |name|
      assert_raises(Strata::ProgramError, name) { Strata.program(text: "relation r(#{name}: integer).\n") }
    end
    # json defines to_json in a library file, so it is a column like any other.
    assert_respond_to Object.new, :to_json
    %w[to_json relation width].each { Strata.program(text: "relation r(#{_1}: integer).\n") }
  end

  def test_hostile_nesting_raises_a_limit_error_not_a_stack_error
    head = "relation s(x: integer).\nforbid f if s(x: y), y = "
    ["(" * 30_000 + "1" + ")" * 30_000, "-" * 30_000 + "1",
     "1" + " + 1" * 30_000, "band(" * 30_000 + "1" + ", 1)" * 30_000].each do |expression|
      assert_raises(Strata::LimitError) { Strata.program(text: "#{head}#{expression}.\n") }
    end
  end

  def test_a_parse_error_past_too_deep_nesting_still_wins
    head = "relation s(x: integer).\nforbid f if s(x: y), y = "
    ["(" * 30_000 + "1 +" + ")" * 30_000, "(" * 30_000 + "1" + ")" * 29_999,
     "f(" * 30_000 + "1" + ",)" * 30_000].each do |expression|
      assert_raises(Strata::ParseError) { Strata.program(text: "#{head}#{expression}.\n") }
    end
  end

  def test_hostile_sizes_raise_strata_errors
    long_body = "relation a(x: integer).\nforbid f if #{(['a(x: 1)'] * 30_000).join(', ')}.\n"
    assert_raises(Strata::LimitError) { Strata.program(text: long_body) }
    assert_raises(Strata::ParseError) { Strata.program(text: "relation a(x: 0..#{'9' * 1_000_000}).\n") }
    assert_raises(Strata::LimitError) { Strata.program(text: "relation a(x: string).\na(x: #{'"xxxx" ' * 20_000}).\n") }
    assert_raises(Strata::SourceError) { Strata.program(text: " " * 16_777_217) }
  end

  # Each chain is declared from its far end, so the first relation reached
  # leads through every other one before anything is known about it.
  def test_long_chains_of_relations_build_without_recursion
    n = 20_000
    domains = (1...n).reverse_each.map { "relation r#{_1}(x: r#{_1 - 1})." }.join("\n")
    program = Strata.program(text: "#{domains}\nrelation r0(x: integer).\n")
    assert_equal :integer, program[:"r#{n - 1}"].columns.first.base
    decls = (0...n).reverse_each.map { "relation d#{_1}(x: integer)." }.join("\n")
    rules = (1...n).map { "d#{_1}(x:) if d#{_1 - 1}(x:), d#{_1 - 1}(x:)." }.join("\n")
    assert_equal n, Strata.program(text: "#{decls}\n#{rules}\n").nodes.size
    cycle = "#{rules}\nd0(x:) if d#{n - 1}(x:), d#{n - 1}(x:).\n"
    assert_equal [n], Strata.program(text: "#{decls}\n#{cycle}").nodes.map(&:size)
    domain_cycle = "relation c0(x: c#{n - 1}).\n" + (1...n).map { "relation c#{_1}(x: c#{_1 - 1})." }.join("\n")
    assert_raises(Strata::ProgramError) { Strata.program(text: domain_cycle) }
  end

  def test_a_program_is_immutable_all_through
    program = Strata.program(text: "relation a(x: integer) lone.\na(x: 1).\nforbid f if a(x:), x > 1, n = count { a(x: y) }.\n")
    relation = program[:a]
    checked = program.constraints.first
    statement = checked.statement
    [program.relations, program.facts, program.nodes, relation.columns, relation.clauses, relation.by_name,
     statement.body, statement.body.first.args, statement.body.last.body, program.facts.first.values,
     checked.types, *checked.types.keys, Strata.parse("a(x: 1).\n").first.atom.args].each { assert_predicate _1, :frozen? }
  end

  def test_error_messages_are_printable_ascii_with_their_location
    error = assert_raises(Strata::ParseError) { Strata.program(text: "relation a(x: integer).\n\u00e9\e") }
    assert_equal "(text):2:1: character \"\\xC3\\xA9\" starts no token", error.message
    assert error.message.bytes.all? { (0x20..0x7E).cover?(_1) }
  end

  def test_a_source_error_names_the_file
    Dir.mktmpdir do |dir|
      path = File.join(dir, "bad.dl")
      File.binwrite(path, "relation a(x: integer).\n\0")
      error = assert_raises(Strata::SourceError) { Strata.program(files: [path]) }
      assert_equal [path, 2, 1], [error.location.file, error.location.line, error.location.column]
      missing = assert_raises(Strata::SourceError) { Strata.program(files: [File.join(dir, "none.dl")]) }
      assert_match(/none\.dl/, missing.message)
    end
  end

  def test_a_facts_source_holds_only_facts_and_blocks
    assert_equal 2, Strata.parse("a(x: 1).\nb(x: 2) { c(y: 3). }\n", role: :facts).size
    ["relation b(y: integer).\n", "a(x: 1) if b(x: 1).\n", "forbid f if a(x: 1).\n"].each do |text|
      assert_raises(Strata::ParseError, text) { Strata.parse(text, role: :facts) }
    end
  end

  def test_the_library_names_nothing_outside_itself
    files = [File.join(LIB, "strata.rb"), *Dir[File.join(LIB, "strata", "**", "*.rb")]]
    assert_operator files.size, :>, 2
    files.each do |file|
      text = File.read(file)
      refute_match(/\bLM\b/, text, file)
      text.scan(/^\s*(require|require_relative)\s+["']([^"']+)["']/).each do |kind, path|
        assert(kind == "require" ? path == "strscan" : !path.include?(".."), "#{file}: #{kind} #{path}")
      end
    end
    script = "require #{File.join(LIB, 'strata').inspect}; print defined?(LM).inspect"
    output = IO.popen([RbConfig.ruby, "--disable-gems", "-e", script], &:read)
    assert_equal "nil", output
  end

  private

  def with_gc_off
    GC.disable
    yield
  ensure
    GC.enable
  end
end
