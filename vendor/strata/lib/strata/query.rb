# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "source"
require_relative "syntax"
require_relative "parser"
require_relative "declarations"
require_relative "checker"
require_relative "plan"
require_relative "store"
require_relative "findings"
require_relative "value"

module Strata
  # A query on a model (LANGUAGE.md R58, docs/design.md section 5.4), in
  # the stages of R46: the keyword values are checked (ValueError); the
  # text is read and parsed as one body in a source named "(query)"
  # (SourceError, ParseError, the LimitError of R59); the body is checked
  # like a constraint's, its keywords binding variables outside braces
  # (ProgramError); then it runs once over the rows of the relations it
  # reads, counting its steps in a Budget of its own under the limits of
  # the check that made the model (LimitError, R60). A value enters only
  # as a keyword, never as text, so it cannot change what the query means.
  module Query
    SOURCE = "(query)"

    module_function

    # The answers of the query text with its keywords bound to bindings'
    # values, on rows, a Hash from each relation's name to its rows as
    # value arrays: an Enumerator of Data whose members are the query's
    # other variables outside braces in order of first appearance, one
    # for each distinct combination of their values, in R11's order. A
    # failing binding gives no answer. classes is the Memo of the model's
    # answer classes, one Data class for each list of members, so the
    # answers of two queries with the same members compare equal.
    def answers(program, rows, text, bindings, limits:, classes:)
      given = bindings.transform_values { Value.copy(_1) }
      query = Parser.parse([Source.from_text(text, name: SOURCE)], role: :query).first
      checked = Checker.query(query, program.relations, keywords: given.transform_values { Value.base(_1) })
      names = answer_names(query, given)
      plan = Plan.new(checked, relations: program.relations)
      slots = names.map { plan.slot(_1) }
      found = {}
      leaf = ->(b, failed) { found[slots.map { b[_1] }] = true unless failed }
      context = Plan::Context.of(tables(program, rows, query), Budget.new(limits))
      plan.run(plan.chain(given: given.keys), context:, leaf:, given:)
      answer = classes.fetch(names) { Data.define(*names) }
      Order.sort_rows(found.keys).map { answer.new(*_1) }.freeze.each
    end

    # The members of an answer: the variables outside braces no keyword
    # binds, in order of first appearance. One named as R14 refuses a
    # column would break its answers as it would a row. The strata
    # command's TSV header asks for them too, since a query without
    # answers has no answer to take them from.
    def answer_names(query, given)
      names = Syntax.outer_variables(query.body) - given.keys
      refused = names.find { Declarations.refused_column?(_1) }
      raise ProgramError.new("variable #{refused} is refused: every answer answers to #{refused}", at: query.at) if refused

      names.freeze
    end

    # A Table of each relation the query reads, holding the model's rows.
    def tables(program, rows, query)
      Syntax.relations(query.body).uniq.to_h do |name|
        table = Table.new(program[name])
        rows.fetch(name).each { table.add(_1) }
        [name, table]
      end
    end
    private_class_method :tables
  end
end
