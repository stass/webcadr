# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "errors"
require_relative "lexer"
require_relative "parser"
require_relative "program"

module Strata
  # Reads facts sources (R2) straight to the Statings Facts checks, with
  # no tokens and no syntax tree between: a table of thousands of facts
  # is most of what a database reads, and the general lexer and parser
  # spend most of their time building objects a fact does not keep.
  #
  # It reads only what a plain fact or block is made of: names, columns,
  # symbol, integer and string literals, an integer's touching minus,
  # punctuation and trivia; every valid facts source is made of nothing
  # else. Anything else, or anything malformed among those, makes read
  # give nil, and the caller parses the sources with Parser instead,
  # which raises the error the language asks for. So it is a fast parser
  # for valid sources and Parser the one source of errors: the reader
  # must read exactly what Parser reads, never a source Parser refuses,
  # which test/test_strata_fact_reader.rb checks on random sources. A
  # change to the facts grammar, the tokens or the reserved words
  # changes both.
  #
  # It is a Lexer for its literals, trivia and locations, so both read
  # those by the same code, on the Lexer's terms: skip_trivia is the one
  # way across a line feed, the scanner only moves forward, and
  # start_token marks a literal's start before integer or string reads
  # it.
  class FactReader < Lexer
    COLUMN = /([a-z][a-z0-9_]*):/
    OPEN_PAREN = "(".ord
    CLOSE_PAREN = ")".ord
    OPEN_BRACE = "{".ord
    CLOSE_BRACE = "}".ord
    COMMA = ",".ord
    DOT = ".".ord
    MINUS = "-".ord
    COLON_BYTE = ":".ord

    # The Statings of the sources in order, or nil if one of them holds
    # anything but plain facts and blocks.
    def self.read(sources)
      sources.each_with_object([]) do |source, statings|
        found = new(source).statings
        return nil unless found

        statings.concat(found)
      end
    end

    private_class_method :new

    # The Statings of the source, or nil when it is to go to Parser, which
    # is so three ways: the reader meets what it does not read and throws
    # :unread, a literal is malformed and the Lexer's helper raises
    # ParseError, or a string is too long and the helper records a
    # LimitError.
    def statings
      found = catch(:unread) { statements }
      found unless limit_error
    rescue ParseError
      nil
    end

    private

    def unread = throw(:unread, nil)

    def statements
      found = []
      skip_trivia
      until @scanner.eos?
        head = atom
        found << (accept(DOT) ? head : head.with(inner: block))
        skip_trivia
      end
      found
    end

    # `{`, then atoms each ended by `.`, then `}`.
    def block
      expect(OPEN_BRACE)
      inner = []
      inner << atom.tap { expect(DOT) } until accept(CLOSE_BRACE)
      inner
    end

    def atom
      skip_trivia
      start_token
      relation = @scanner.scan(NAME)&.to_sym
      unread if relation.nil? || Parser::RESERVED.include?(relation)
      at = token_at
      expect(OPEN_PAREN)
      pairs = []
      unless accept(CLOSE_PAREN)
        pairs << pair
        pairs << pair while accept(COMMA)
        expect(CLOSE_PAREN)
      end
      Facts::Stating.new(relation:, pairs:, at:, inner: [])
    end

    def pair
      skip_trivia
      unread unless @scanner.skip(COLUMN)
      column = @scanner[1].to_sym
      unread if Parser::RESERVED.include?(column)
      [column, value]
    end

    # A constant (R6 to R8): a minus counts only touching an integer.
    def value
      skip_trivia
      start_token
      case @text.getbyte(@scanner.pos)
      when COLON_BYTE then @scanner.scan(SYMBOL)&.then { _1[1..].to_sym } || unread
      when DIGIT then integer(@scanner.scan(NUMERAL)).first
      when QUOTE_BYTE then string
      when MINUS then negative
      else unread
      end
    end

    def negative
      @scanner.pos += 1
      unread unless DIGIT.cover?(@text.getbyte(@scanner.pos))
      -integer(@scanner.scan(NUMERAL)).first
    end

    # Takes the punctuation of this byte if it is next, and says whether
    # it did. A dot followed by a dot is the Lexer's token `..`, never `.`.
    def accept(byte)
      skip_trivia
      return false unless @text.getbyte(@scanner.pos) == byte
      return false if byte == DOT && @text.getbyte(@scanner.pos + 1) == DOT

      @scanner.pos += 1
      true
    end

    def expect(byte) = accept(byte) || unread
  end
end
