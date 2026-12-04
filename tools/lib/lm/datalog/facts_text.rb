# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "strscan"
require_relative "../error"

module LM
  module Datalog
    # Reads the text of a facts file (docs/profile-datalog.md section 2) as
    # the facts it states, in order, without the declarations: each fact's
    # relation and its arguments as written. It reads what a facts file
    # may hold and refuses everything else, so a rule, a constraint, a
    # query or a declaration never passes for a fact:
    #
    #   fact      := atom "." | atom "{" inner* "}"
    #   inner     := atom "."
    #   atom      := name [ "(" argument { "," argument } ")" ]
    #   argument  := [ column ":" ] value
    #   value     := symbol | integer | string { string }
    #
    # with comments (% to the end of the line) and blank lines anywhere
    # between tokens. A block's inner fact is returned as the fact it
    # states, the block's id first; adjacent string literals as the one
    # literal they make. A line holding no token is returned as text, so a
    # caller can keep the comments in place; one inside a fact or a block
    # is skipped.
    module FactsText
      # A text that is not facts; line is the line the reader stopped at.
      class Error < LM::Error
        attr_reader :line

        def initialize(line, message)
          @line = line
          super("line #{line}: #{message}")
        end
      end

      # A line outside every fact: blank or a comment, as written.
      Line = Data.define(:text)
      # A stated fact: its relation, its Arguments and the line it starts on.
      Stated = Data.define(:relation, :arguments, :line)
      # An argument: its column name, or nil when positional, and its
      # value's text (a string as one quoted literal, escapes as written).
      Argument = Data.define(:name, :text)
      Token = Data.define(:kind, :text, :line)

      TOKENS = [
        [:space, /[ \t\r]+/],
        [:comment, /%.*/],
        [:string, /"(?:[^"\\\n]|\\.)*"/],
        [:integer, /-?(?:0o[0-7]+|0x\h+|0b[01]+|\d+)\b/],
        [:name, /[a-z]\w*/],
        [:punct, /[(),:.{}]/]
      ].freeze

      module_function

      # The facts and the token-free lines of text, in order; a fact that
      # is not one the grammar above reads raises Error naming its line.
      def read(text) = Parser.new(tokens(text)).items

      # The tokens of text, a line that holds none as a :line token.
      def tokens(text)
        text.lines(chomp: true).each.with_index(1).flat_map do |line, number|
          found = line_tokens(line, number)
          found.empty? ? [Token.new(kind: :line, text: line, line: number)] : found
        end
      end

      def line_tokens(line, number)
        scanner = StringScanner.new(line)
        found = []
        until scanner.eos?
          kind, = TOKENS.find { |_, pattern| scanner.scan(pattern) }
          raise Error.new(number, "unexpected #{scanner.peek(1).inspect}") unless kind

          found << Token.new(kind:, text: scanner.matched, line: number) unless %i[space comment].include?(kind)
        end
        found
      end

      # A recursive-descent reader over the tokens; items is its result.
      class Parser
        attr_reader :items

        def initialize(tokens)
          @tokens = tokens
          @at = 0
          @items = []
          statement while peek
        end

        private

        def peek = @tokens[@at]
        def last_line = @tokens.last&.line || 1
        def found(token) = token ? token.text.inspect : "the end of the file"
        def advance = @tokens[@at].tap { @at += 1 }

        def statement
          return @items << Line.new(text: advance.text) if peek.kind == :line

          head = atom
          @items << head
          return if accept(".")

          expect("{")
          raise Error.new(head.line, "a block's head needs an argument to share") if head.arguments.empty?

          id = Argument.new(name: nil, text: head.arguments.first.text)
          until accept("}")
            fact = atom
            expect(".")
            @items << fact.with(arguments: [id, *fact.arguments])
          end
        end

        def atom
          skip_lines
          name = expect_kind(:name)
          arguments = accept("(") ? argument_list : []
          Stated.new(relation: name.text, arguments:, line: name.line)
        end

        def argument_list
          list = [argument]
          list << argument while accept(",")
          expect(")")
          list
        end

        def argument
          skip_lines
          named = peek&.kind == :name && @tokens[@at + 1]&.text == ":" && @tokens[@at + 1].kind == :punct
          column = named ? advance.text.tap { advance } : nil
          Argument.new(name: column, text: value)
        end

        def value
          skip_lines
          token = peek ? advance : raise(Error.new(last_line, "a fact runs to the end of the file"))
          return token.text if %i[name integer].include?(token.kind)
          raise Error.new(token.line, "expected a value, found #{token.text.inspect}") unless token.kind == :string

          parts = [token.text]
          parts << advance.text while skip_lines.then { peek&.kind == :string }
          %("#{parts.map { _1[1...-1] }.join}")
        end

        # Token-free lines inside a fact are comments or blank: skipped.
        def skip_lines = (@at += 1 while peek&.kind == :line)

        def accept(punct)
          skip_lines
          return false unless peek&.kind == :punct && peek.text == punct

          advance
          true
        end

        def expect(punct)
          return if accept(punct)

          raise Error.new(peek&.line || last_line, "expected #{punct.inspect}, found #{found(peek)}")
        end

        def expect_kind(kind)
          token = peek
          return advance if token&.kind == kind

          raise Error.new(token&.line || last_line, "expected a fact, found #{found(token)}")
        end
      end
      private_constant :Token, :TOKENS, :Parser
      private_class_method :tokens, :line_tokens
    end
  end
end
