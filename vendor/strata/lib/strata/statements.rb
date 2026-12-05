# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "source"
require_relative "syntax"
require_relative "parser"

module Strata
  # Statements built in Ruby (docs/design.md section 5.7): Syntax nodes
  # given to Strata.program as statements:. They enter a program as the
  # text they print to, one more rules source named (statements), so the
  # parser is the one way a statement reaches a program and its errors
  # are located in that text (R51). A tree the parser builds prints back
  # to itself; one built in Ruby must print to text of its own meaning,
  # which verify checks after the parse: a name holding text of its own,
  # or a member of the wrong kind, prints to text the parser refuses or
  # reads as other statements, never silently.
  module Statements
    NAME = "(statements)"
    KINDS = [Syntax::Declaration, Syntax::Fact, Syntax::Block, Syntax::Rule, Syntax::Forbid].freeze

    module_function

    # The rules source the statements print to; nil when there are none.
    # Raises ProgramError for anything but a statement node, ValueError
    # for a constant holding no Strata value.
    def source(statements)
      return nil if statements.empty?

      stray = statements.find_index { !KINDS.include?(_1.class) }
      raise ProgramError, "statements: holds a #{statements[stray].class}, not a statement" if stray

      Source.from_text(Syntax.print(statements), name: NAME)
    end

    # The statements of the rules sources, parsed, when the source the
    # given statements print to is the last of them (none when there are
    # no statements). Raises ProgramError, at the first statement parsed
    # from that text that differs in meaning from the one given in its
    # place, unless every one is the same.
    def parse(sources, given)
      parsed = Parser.parse_each(sources, role: :rules)
      verify(given, parsed.last) unless given.empty?
      parsed.flatten(1)
    end

    def verify(given, parsed)
      index = (0...[given.size, parsed.size].max).find { Syntax.bare(given[_1]) != Syntax.bare(parsed[_1]) }
      return unless index

      raise ProgramError.new("statement #{index + 1} of statements: prints to text of another meaning",
                             at: parsed[index]&.at, file: NAME)
    end
    private_class_method :verify
    private_constant :KINDS
  end
end
