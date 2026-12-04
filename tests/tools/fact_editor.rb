# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest"
require_relative "../../tools/lib/lm/profile/facts"
require_relative "fact_text"

# Edits a table's facts file by relation and column, for the negative cases
# of its rules (docs/profile-datalog.md section 7). A case never edits a
# fact by its spelling in the file, so it does not depend on how a value is
# written (an octal column's 0o, a string's escapes) or on the values of
# the rows it does not name.
#
# FactEditor.parse reads a facts file into lines: each fact (a block's
# facts written out, as FactText.flatten does) a LM::Profile::Facts::Fact
# with its values typed by the table's schema, every comment and blank
# line as text. FactEditor.write writes them back through the extractor's
# own writer, LM::Profile::Facts.format_lines, blocks and all, so an
# unedited file comes back byte for byte.
#
# Included in a test, the edits are lambdas from lines to lines, applied in
# order by edited: set changes the named columns of the rows a match
# selects (to a value, or to a Proc of the old value), drop removes them,
# copy adds a changed copy of each, and add states a new fact with every
# column. A match is a Hash of column names to patterns compared with ===,
# so a value, a Range or a Regexp selects; every edit must select at least
# one row. A fact the schema does not declare, or whose values its
# columns do not read, fails the parse, so no fact hides from an edit. The including test defines fact_lines (its parsed file) and
# fact_schema (its loader's SCHEMA).
module FactEditor
  Fact = LM::Profile::Facts::Fact
  FACT_LINE = /\A(\w+)\((.*)\)\.\z/
  TOKEN = /"(?:[^"\\]|\\.)*"|[^,\s]+/

  def self.parse(text, schema:) =
    FactText.flatten(text, columns: schema.transform_values { _1.keys.map(&:to_s) })
            .lines(chomp: true).map { parse_line(_1, schema) }.freeze

  def self.write(lines, schema:) = LM::Profile::Facts.format_lines(lines, schema)

  def self.parse_line(line, schema)
    match = FACT_LINE.match(line)
    return line if line.empty? || line.start_with?("%")
    raise ArgumentError, "not a fact line the editor reads: #{line}" unless match

    columns = schema.fetch(match[1]) { raise ArgumentError, "no relation #{match[1]} in the schema: #{line}" }
    tokens = match[2].scan(TOKEN)
    raise ArgumentError, "#{line} has #{tokens.size} values for #{columns.size} columns" unless tokens.size == columns.size

    Fact.new(relation: match[1], values: columns.zip(tokens).to_h { |(name, type), token| [name, value(type, token)] })
  end

  # The token read as its column's type.
  def self.value(type, token)
    pattern, read = VALUES.fetch(type)
    match = pattern.match(token) || raise(ArgumentError, "#{token} is no #{type} value")
    read.call(match)
  end

  # A string literal's text with its escapes decoded: the inverse of those
  # format_fact writes.
  def self.unescape(text) =
    text.gsub(/\\./) { UNESCAPES.fetch(_1) { |bad| raise ArgumentError, "bad escape #{bad} in #{text}" } }

  UNESCAPES = LM::Profile::Facts::STRING_ESCAPES.invert.freeze
  VALUES = {
    Integer => [/\A-?\d+\z/, ->(match) { Integer(match[0], 10) }],
    LM::Datalog::Octal => [/\A-?0o[0-7]+\z/, ->(match) { Integer(match[0]) }],
    String => [/\A"(.*)"\z/m, ->(match) { unescape(match[1]) }],
    Symbol => [/\A[a-z]\w*\z/, ->(match) { match[0].to_sym }]
  }.freeze
  private_class_method :parse_line, :value, :unescape

  private

  # The facts file with the edits applied in order.
  def edited(*edits) = FactEditor.write(edits.reduce(fact_lines) { |all, edit| edit.call(all) }, schema: fact_schema)

  def selects?(line, relation, match) =
    line.is_a?(Fact) && line.relation == relation && match.all? { |column, pattern| pattern === line.values.fetch(column) }

  # An edit that applies change to each line the match selects and fails
  # when it selects none.
  def editing(relation, match, &change)
    lambda do |lines|
      assert lines.any? { selects?(_1, relation, match) }, "no #{relation} row matches #{match}"
      lines.flat_map { selects?(_1, relation, match) ? change.call(_1) : [_1] }
    end
  end

  def set(relation, match, **changes) = editing(relation, match) { [changed(_1, changes)] }
  def drop(relation, match) = editing(relation, match) { [] }
  def copy(relation, match, **changes) = editing(relation, match) { [_1, changed(_1, changes)] }

  def changed(fact, changes)
    values = changes.to_h { |column, change| [column, change.is_a?(Proc) ? change.call(fact.values.fetch(column)) : change] }
    fact.with(values: fact.values.merge(values))
  end

  # The value of column in the first row the match selects.
  def value_at(relation, match, column)
    fact = fact_lines.find { selects?(_1, relation, match) }
    assert fact, "no #{relation} row matches #{match}"
    fact.values.fetch(column)
  end

  def add(relation, **values)
    columns = fact_schema.fetch(relation).keys
    assert_equal columns, values.keys, "#{relation} takes #{columns}"
    ->(lines) { [*lines, Fact.new(relation:, values:)] }
  end
end
