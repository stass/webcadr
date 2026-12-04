# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "open3"
require "set"
require_relative "error"
require_relative "datalog/facts_text"

module LM
  # Runs the vendored awklog (vendor/awklog) on profile tables written as
  # Datalog and reads back the relations it exports (docs/profile-datalog.md
  # section 4). One run checks every declaration and constraint of the
  # files and exports every declared relation, or exports nothing; a run
  # that fails raises Error with awklog's report.
  module Datalog
    class Error < LM::Error; end

    VENDOR = File.expand_path("../../../vendor/awklog", __dir__)
    # Always the vendored wrapper, by its own path, never an ambient AWKLOG
    # or a PATH lookup: tests/tools/test_awklog.rb checks these files.
    AWKLOG = File.join(VENDOR, "awklog")
    AWKLOG_AWK = File.join(VENDOR, "awklog.awk")
    STANDARD = %w[-T -W -E -F tsv].freeze
    # The wrapper sets every other AWKLOG_ variable itself; these it would
    # take from the caller (AWKLOG_DUMP turns the export into a debug dump).
    CLEARED = %w[AWKLOG_LIBEXEC AWKLOG_STDERR AWKLOG_DUMP].to_h { [_1, nil] }.freeze
    ESCAPES = { "\\" => "\\", "t" => "\t", "n" => "\n", "r" => "\r", "e" => "" }.freeze
    # The column type of an integer the facts write in octal: an address,
    # a mask, a byte specifier or another bit pattern (docs/profile-datalog.md
    # section 2, "Values"). awklog exports every integer in decimal, so it
    # reads as an Integer.
    Octal = Class.new
    INTEGER = ->(cell) { cell.match?(/\A-?\d+\z/) ? Integer(cell, 10) : raise(Error, "not an integer: #{cell}") }
    CELL = {
      Integer => INTEGER,
      Octal => INTEGER,
      String => ->(cell) { unescape(cell) },
      Symbol => ->(cell) { unescape(cell).to_sym }
    }.freeze

    # The mark relations of rules/metadata.dl, joined by fact id, with the
    # columns a loader reads them by: every cited table, hand-written or
    # extracted, states them in this form.
    MARKS = {
      "status" => { fact: Symbol, status: Symbol },
      **%w[confirm default safety census discrepancy rule statement note].to_h { [_1, { fact: Symbol, text: String }] },
      "default_basis" => { fact: Symbol, basis: Symbol },
      "derived_from" => { fact: Symbol, source: Symbol },
      "conflicts_with" => { fact: Symbol, other: Symbol }
    }.freeze

    # One exported relation: its column names and its rows as cell strings
    # (a relation without columns has one empty row when true).
    Relation = Data.define(:columns, :rows)

    module_function

    # The relations columns names, from one run over the facts files and
    # the rules files: for each name, its rows as hashes from column to
    # value. columns gives each relation's columns in order with their Ruby
    # type (Integer, Octal, String or Symbol); a relation the export lacks, or
    # whose columns differ, fails. stated names the relations the facts
    # files may state; a facts file holding anything else (a rule, or a
    # row of a relation the rules derive and negate) fails, so no facts
    # file can switch a constraint off.
    def load(facts:, rules:, stated:, columns:, awk: ENV.fetch("AWK", "awk"))
      facts.each { check_facts_only(_1, stated) }
      relations = parse(export(facts + rules, awk:))
      check_ids_are_facts(relations)
      columns.to_h { |name, types| [name, typed(name, relations, types)] }
    end

    # The tsv export of files under the standard invocation and flags (such
    # as -D naive), run by awk. The environment is set here, so the ambient
    # one cannot substitute an unpinned engine.
    def export(files, awk: ENV.fetch("AWK", "awk"), flags: [])
      environment = { "AWK" => awk, "AWKLOG_AWK" => AWKLOG_AWK }.merge(CLEARED)
      paths = files.map { File.expand_path(_1) } # absolute, so none reads as an option
      out, err, status = Open3.capture3(environment, [AWKLOG, AWKLOG], *STANDARD, *flags, *paths)
      raise Error, "awklog rejected #{files.map(&:inspect).join(' ')}:\n#{err}" unless status.success?

      out
    end

    # Every row of a relation whose first column is named id is a fact: its
    # id has the row fact(id, relation) (docs/profile-datalog.md section 2),
    # so a cited relation a rules file leaves out of fact, which would
    # escape every constraint over fact, fails here.
    def check_ids_are_facts(relations)
      named = relations.fetch("fact", Relation.new(columns: [], rows: [])).rows.to_set
      relations.each do |name, relation|
        next unless relation.columns.first == "id"

        missing = relation.rows.find { !named.include?([_1.first, name]) }
        raise Error, "#{name}(#{missing.first}, ...) has no row fact(#{missing.first}, #{name})" if missing
      end
    end

    # A facts file holds only facts (FactsText's grammar: no rule,
    # constraint, query or declaration) and only of the stated relations.
    # The error quotes the line the first offence starts on.
    def check_facts_only(path, stated)
      text = File.read(path)
      line, reason = begin
        FactsText.read(text).grep(FactsText::Stated).reject { stated.include?(_1.relation) }
                 .first&.then { [_1.line, "#{_1.relation} is not a stated relation"] }
      rescue FactsText::Error => e
        [e.line, e.message]
      end
      return unless line

      raise Error, "#{path.inspect}:#{line}: a facts file holds only facts of #{stated.join(', ')} and comments: " \
                   "#{text.lines.fetch(line - 1, '').chomp.inspect} (#{reason})"
    end

    # The export's blocks: a line "name/arity<TAB>count", the column names
    # (absent for a relation without columns, whose one row is true or
    # false), then count rows. No row is an empty line; blank lines only
    # separate blocks.
    def parse(text)
      lines = text.lines(chomp: true).reject(&:empty?)
      relations = {}
      until lines.empty?
        name, arity, count = block_head(lines.shift)
        block = lines.shift(arity.zero? ? 1 : count + 1)
        raise Error, "the export ends inside #{name}" unless block.size == (arity.zero? ? 1 : count + 1)

        relations[name] = arity.zero? ? truth(name, count, block.first) : relation(name, arity, block)
      end
      relations
    end

    def block_head(line)
      match = line.match(%r{\A([a-z]\w*)/(\d+)\t(\d+)\z}) or raise Error, "not a relation's first line: #{line.inspect}"
      [match[1], Integer(match[2], 10), Integer(match[3], 10)]
    end

    def truth(name, count, line)
      case [count, line]
      in [1, "true"] then Relation.new(columns: [], rows: [[]])
      in [0, "false"] then Relation.new(columns: [], rows: [])
      else raise Error, "#{name}/0 has count #{count} and the row #{line.inspect}"
      end
    end

    def relation(name, arity, block)
      columns, *rows = block.map { _1.split("\t", -1) }
      bad = [columns, *rows].find { _1.size != arity }
      raise Error, "#{name}/#{arity} has a row of #{bad.size} cells" if bad

      Relation.new(columns:, rows:)
    end

    def typed(name, relations, types)
      relation = relations.fetch(name) { raise Error, "the export has no relation #{name}" }
      expected = types.keys.map(&:to_s)
      unless relation.columns == expected
        raise Error, "#{name} has columns #{relation.columns.join(', ')}, the loader expects #{expected.join(', ')}"
      end

      converters = types.values.map { CELL.fetch(_1) }
      relation.rows.map { |row| types.keys.zip(converters, row).to_h { |key, convert, cell| [key, convert.(cell)] } }
    end

    def unescape(cell) =
      cell.gsub(/\\(.?)/) { ESCAPES.fetch(Regexp.last_match(1)) { raise Error, "bad escape in #{cell.inspect}" } }

    private_class_method :check_ids_are_facts, :check_facts_only, :parse, :block_head, :truth, :relation, :typed, :unescape
  end
end
