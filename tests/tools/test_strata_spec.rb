# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# The Strata spec suite (tools/lib/strata/LANGUAGE.md, "Testing"). The
# cases in tests/tools/strata/ are written by hand from the reference;
# this file checks that every rule of the reference has a case, that every
# case names a rule, and that every case has the shape case.rb describes,
# and runs the cases against the engine: a case expecting an error at the
# program stage raises it, and every other case's rules build a program.

require "minitest/autorun"
require_relative "../../tools/lib/strata"

CASE_FILES = Dir[File.join(__dir__, "strata", "cases_*.rb")].sort.freeze
CASE_FILES.each { require _1 }

# Shape checks of one case: each function returns a list of problems,
# empty when the part is well formed.
module StrataSpecShape
  module_function

  def problem(ok, message) = ok ? [] : [message]

  def symbol_keys?(value) = value.is_a?(Hash) && value.keys.all?(Symbol)

  def location?(value)
    case value
    in [Integer => line, Integer => column] then line.positive? && column.positive?
    else false
    end
  end

  def problems(kase) =
    [*header(kase), *edits(kase.edits), *query(kase.query), *limits(kase.limits),
     *expect(kase)]

  def header(kase) = [
    *problem(kase.rule.is_a?(Symbol) && kase.rule.match?(/\AR\d+\z/), "rule is not a Symbol R<n>"),
    *problem(kase.title.is_a?(String) && !kase.title.empty?, "title is empty"),
    *problem(kase.rules.is_a?(String), "rules is not a String"),
    *problem(kase.facts.is_a?(Array) && kase.facts.all?(String), "facts is not a list of Strings")
  ]

  def edits(list) = list.is_a?(Array) ? list.flat_map { edit(_1) } : ["edits is not an Array"]

  def edit(step)
    case step
    in [:with | :without, *rows] unless rows.empty? then rows.flat_map { row(_1) }
    in [:replace, old, new] then row(old) + row(new)
    else ["bad edit #{step.inspect[0, 60]}"]
    end
  end

  def row(value)
    case value
    in [Symbol, Hash => columns] then problem(symbol_keys?(columns), "row keys are not Symbols")
    else ["bad row #{value.inspect[0, 60]}"]
    end
  end

  def query(value)
    case value
    in nil then []
    in { text: String, bindings: } if value.size == 2
      problem(symbol_keys?(bindings), "bad bindings")
    else ["bad query #{value.inspect[0, 60]}"]
    end
  end

  def limits(value)
    problem(value.is_a?(Hash) && (value.keys - %i[cells steps]).empty? &&
              value.values.all? { _1.is_a?(Integer) && _1.positive? },
            "bad limits #{value.inspect}")
  end

  def expect(kase)
    return ["expect is not a Hash"] unless kase.expect.is_a?(Hash)

    outcome = StrataSpec::OUTCOMES & kase.expect.keys
    return ["expect names #{outcome.size} outcomes, not one"] unless outcome.size == 1

    outcome = outcome.first
    extra = kase.expect.keys - [outcome] - StrataSpec::EXTRAS.fetch(outcome)
    return ["expect has unknown keys #{extra}"] unless extra.empty?

    query_used = outcome == :answers || kase.expect[:stage] == :query
    [*problem(kase.query.nil? || query_used, "a query is given but not asserted"),
     *outcome_problems(outcome, kase)]
  end

  def outcome_problems(outcome, kase)
    expect = kase.expect
    case outcome
    in :rows then rows_problems(expect[:rows])
    in :findings then findings_problems(expect)
    in :error then error_problems(expect, kase)
    in :answers
      answers = expect[:answers]
      problem(kase.query && answers.is_a?(Array) && answers.all? { symbol_keys?(_1) },
              "answers need a query and a list of Hashes")
    in :dump
      case expect[:dump]
      in { relation: Symbol, text: String } then []
      else ["bad dump"]
      end
    end
  end

  def rows_problems(rows)
    ok = rows.is_a?(Hash) && rows.all? do |relation, list|
      relation.is_a?(Symbol) && list.is_a?(Array) && list.all? { symbol_keys?(_1) }
    end
    problem(ok, "bad rows")
  end

  def findings_problems(expect)
    findings = expect[:findings]
    skipped = expect.fetch(:skipped, [])
    [*(findings.is_a?(Array) ? findings.flat_map { finding(_1) } : ["findings is not an Array"]),
     *problem(skipped.is_a?(Array) && skipped.all?(Symbol), "skipped is not a list of Symbols"),
     *problem(expect.fetch(:printable, true) == true, "printable is not true")]
  end

  def finding(value)
    return ["finding is not a Hash"] unless value.is_a?(Hash) && !value.empty?

    kind = value.keys.first
    members = StrataSpec::KINDS[kind]
    return ["unknown finding kind #{kind.inspect}"] unless members

    extra = value.keys - [kind, *members, :at]
    missing = members - value.keys
    [*problem(extra.empty?, "#{kind} has unknown members #{extra}"),
     *problem(missing.empty?, "#{kind} lacks #{missing}"),
     *problem(!value.key?(:at) || location?(value[:at]), "#{kind} has a bad location"),
     *finding_members(value)]
  end

  def finding_members(value)
    case value
    in { violation: Symbol, bindings: Hash => bindings, rows: Array => rows }
      problem(symbol_keys?(bindings), "binding names are not Symbols") + rows.flat_map { row(_1) }
    in { misfit: subject, column: Symbol } then row(subject)
    in { dangling: subject, column: Symbol } then row(subject)
    in { duplicate: Symbol, key: Hash => key, rows: Array => rows }
      problem(symbol_keys?(key), "key columns are not Symbols") + rows.flat_map { row(_1) }
    in { missing: Symbol, key: Hash => key }
      problem(symbol_keys?(key), "key columns are not Symbols")
    in { restated: subject, first: } if location?(first) then row(subject)
    in { failure: Symbol, operands: Array } then []
    else ["bad members in #{value.inspect[0, 80]}"]
    end
  end

  def error_problems(expect, kase)
    error = expect[:error]
    stage = expect[:stage]
    [*problem(StrataSpec::ERRORS.include?(error), "unknown error #{error.inspect}"),
     *problem(StrataSpec::STAGES.include?(stage), "unknown or missing stage #{stage.inspect}"),
     *problem(stage != :query || kase.query, "stage query without a query"),
     *problem(stage != :edit || !kase.edits.empty?, "stage edit without edits"),
     *problem(error != :Rejected || stage == :check, "Rejected comes only from check!"),
     *problem(!expect.key?(:at) || location?(expect[:at]), "bad error location")]
  end

  # The rules of the reference that no case tests.
  def uncovered(rules, cases) = rules - cases.map(&:rule)
end

# Runs one case against the engine: each function returns nil when the
# engine meets the expectation, otherwise what went wrong.
module StrataSpecRun
  module_function

  def program_problem(kase)
    expected = Strata.const_get(kase.expect[:error])
    Strata.program(text: kase.rules)
    "built a program, expected #{expected}"
  rescue Strata::Error => e
    error_problem(e, expected, kase.expect[:at])
  end

  def error_problem(error, expected, at)
    return "raised #{error.class}: #{error.message}, expected #{expected}" unless error.instance_of?(expected)
    return nil if at.nil? || [error.location&.line, error.location&.column] == at

    "raised at #{error.location}, expected #{at.join(':')}: #{error.message}"
  end
end

class TestStrataSpec < Minitest::Test
  REFERENCE = File.expand_path("../../tools/lib/strata/LANGUAGE.md", __dir__)
  RULES = File.read(REFERENCE).scan(/^\*\*(R\d+)\.\s/).flatten.map(&:to_sym).freeze
  GROUPS = StrataSpec.constants.grep(/_CASES\z/).sort.freeze
  CASES = GROUPS.flat_map { StrataSpec.const_get(_1) }.freeze

  def test_the_reference_numbers_its_rules_once_and_in_order
    refute_empty RULES
    assert_equal (1..RULES.size).map { :"R#{_1}" }, RULES
  end

  def test_every_case_file_defines_one_group_of_cases
    assert_equal CASE_FILES.size, GROUPS.size
    assert(GROUPS.all? { StrataSpec.const_get(_1).frozen? })
  end

  def test_every_rule_has_a_case
    assert_empty StrataSpecShape.uncovered(RULES, CASES)
  end

  def test_a_rule_without_a_case_is_reported
    assert_equal %i[R9999], StrataSpecShape.uncovered([*RULES, :R9999], CASES)
  end

  def test_every_case_names_a_rule_of_the_reference
    assert_empty CASES.map(&:rule).uniq - RULES
  end

  def test_every_case_is_a_case_with_a_unique_title
    assert CASES.all?(StrataSpec::Case)
    assert_empty CASES.map(&:title).tally.select { _2 > 1 }.keys
  end

  def test_every_case_has_a_valid_shape
    problems = CASES.flat_map do |kase|
      StrataSpecShape.problems(kase).map { "#{kase.rule} #{kase.title}: #{_1}" }
    end
    assert_empty problems, problems.join("\n")
  end

  def test_the_shape_check_rejects_malformed_cases
    base = { rule: :R1, title: "bad", rules: "" }
    [
      { expect: { rows: {}, findings: [] } },
      { expect: { findings: [{ misfit: [:a, {}] }] } },
      { expect: { findings: [{ misfit: [:a, {}], column: :x, at: [0, 1] }] } },
      { expect: { findings: [{ missing: :a, key: { "d" => 1 } }] } },
      { expect: { error: :ParseError } },
      { expect: { error: :Rejected, stage: :program } },
      { expect: { rows: {} }, query: { text: "a()", bindings: {} } },
      { expect: { rows: {} }, edits: [[:with]] },
      { expect: { rows: {} }, limits: { cells: 0 } },
      { expect: [] }
    ].each do |fields|
      refute_empty StrataSpecShape.problems(StrataSpec::Case.new(**base, **fields)), fields.inspect
    end
  end

  # Building the program is the front end's whole job: a case expecting an
  # error at the program stage raises it, with its location when the case
  # asserts one.
  def test_program_stage_errors_are_raised_as_the_cases_expect
    problems = CASES.select { _1.expect[:stage] == :program }.filter_map do |kase|
      StrataSpecRun.program_problem(kase)&.then { "#{kase.rule} #{kase.title}: #{_1}" }
    end
    assert_empty problems, problems.join("\n")
  end

  # Every other case's rules source is a valid program: its error, if any,
  # comes from a later stage.
  def test_every_other_case_builds_its_program
    problems = CASES.reject { _1.expect[:stage] == :program }.filter_map do |kase|
      Strata.program(text: kase.rules)
      nil
    rescue Strata::Error => e
      "#{kase.rule} #{kase.title}: #{e.class}: #{e.message}"
    end
    assert_empty problems, problems.join("\n")
  end

  def test_cases_beyond_the_program_stage_run_against_the_engine
    skip "running a database, check, edit or query needs the Strata evaluator (docs/ruby-datalog.md section 7)"
  end
end
