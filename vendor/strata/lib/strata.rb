# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Strata, a stratified Datalog with typed, named columns, run in the Ruby
# process that uses it. The language is LANGUAGE.md and the design
# docs/design.md, paths from the repository root. The library uses the
# Ruby standard library only.

require_relative "strata/version"
require_relative "strata/errors"
require_relative "strata/source"
require_relative "strata/syntax"
require_relative "strata/lexer"
require_relative "strata/parser"
require_relative "strata/declarations"
require_relative "strata/checker"
require_relative "strata/statements"
require_relative "strata/program"
require_relative "strata/fact_reader"
require_relative "strata/findings"
require_relative "strata/database"

module Strata
  module_function

  # The Program of the given rules sources: files, read from disk, then
  # text, one String or a list of them, each named "(text)", then
  # statements, Syntax nodes built in Ruby or by Strata.parse, printed as
  # one source named "(statements)" (docs/design.md section 5.7).
  # Building stops at the first error, of the first stage that has one
  # (R46): every source is read and the statements printed, then every
  # source is parsed to its end and the statements checked against their
  # text, then the program is checked.
  def program(files: [], text: [], statements: [])
    statements = Array(statements)
    read = [*files.map { Source.from_file(_1) }, *Array(text).map { Source.from_text(_1) }]
    sources = Source.numbered([*read, *Statements.source(statements)])
    Program.build(Statements.parse(sources, statements), sources: sources.map(&:name))
  end

  # The Database of a program and its facts sources: files, then text, as
  # for a program (R2, R23).
  def database(program, files: [], text: []) = Database.build(program, files:, text:)

  # The statements of one source text, in the role given (R2): :rules or
  # :facts; or the one Syntax::Query of a query's text (R58), for :query;
  # or the one Syntax::Const of a constant's, for :constant (docs/design.md
  # section 10.1).
  def parse(text, role: :rules, name: Source::TEXT_NAME) =
    Parser.parse([Source.from_text(text, name:)], role:)

  # The rows as facts text (R61): one fact a line, the relations in name
  # order and each relation's rows in R11's order, every integer in the
  # base of its column's interval. Each row is taken through R56 again,
  # as an edit's is, so the text holds only values R56 passed, whatever
  # built the row, and parsing it gives the rows back. Anything but a row
  # of a program's relation raises ValueError. Rows are grouped by their
  # relation itself, so two programs' relations of one name stay apart.
  def dump(rows) =
    rows.map { checked_row(_1) }.group_by(&:class).sort_by { |row_class, _| row_class.relation.name }
        .flat_map { |_, group| group.sort_by { Order.row_key(_1.to_h.values) } }
        .map { "#{Finding.row_text(_1)}.\n" }.join

  # The row rebuilt by its relation's row class, which checks its values.
  def checked_row(row)
    relation = row.class.respond_to?(:relation) && row.class.relation
    raise ValueError.new("a #{row.class} is not a row", value: row) unless relation.is_a?(Relation) && relation.row == row.class

    relation.row.new(**row.to_h)
  end
  private_class_method :checked_row
end
