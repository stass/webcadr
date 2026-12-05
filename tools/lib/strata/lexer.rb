# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "strscan"
require_relative "errors"

module Strata
  # One token (LANGUAGE.md R3 to R9). kind is :name, :column, :integer,
  # :symbol, :string, :punct or :end; value is the name or column as a
  # Symbol, the integer, symbol or joined string, or the punctuation text.
  # base is an integer's written base (Syntax::BASES).
  Token = Data.define(:kind, :value, :at, :base) do
    def initialize(kind:, value:, at:, base: nil) = super
    def punct?(*texts) = kind == :punct && texts.include?(value)
    def name?(*names) = kind == :name && names.include?(value)
  end

  # Turns a source into tokens on demand, keeping a short lookahead, so a
  # large source never exists as a token list. Every character the
  # scanner passes goes through advance, which keeps the line and column
  # in time linear in the source.
  class Lexer
    TRIVIA = /(?:[ \t\r\n]+|#[^\n]*)+/
    NAME = /[a-z][a-z0-9_]*/
    # A numeral and whatever letters, digits and underscores touch it, so
    # 12a and 0x1g are one malformed literal (R6).
    NUMERAL = /[0-9][0-9A-Za-z_]*/
    PUNCT = Regexp.union(%w[.. != <= >= ( ) { } , . = < > + - * /])
    STRING_TEXT = /[^"\\\x00-\x08\x0A-\x0C\x0E-\x1F\x7F]+/
    ESCAPE = /\\["\\ntr]/
    UNESCAPE = { '\\"' => '"', "\\\\" => "\\", "\\n" => "\n", "\\t" => "\t", "\\r" => "\r" }.freeze
    INTEGER_FORMS = { /\A0x(\h+)\z/ => :hex, /\A0o([0-7]+)\z/ => :oct, /\A0b([01]+)\z/ => :bin,
                      /\A(0|[1-9][0-9]*)\z/ => :dec }.freeze
    INTEGER_LIMIT = 2**64
    STRING_LIMIT = 65_536
    # Trivia, then the quote of a string joined to the one before it. The
    # trivia is atomic, so a quote inside a comment never counts.
    JOINED = /(?>#{TRIVIA})?"/

    # The first LimitError met (an over-long string, R8). Parsing goes on
    # past it, since a ParseError anywhere wins (R46).
    attr_reader :limit_error

    def initialize(source)
      @file = source.name
      @scanner = StringScanner.new(source.text)
      @line = 1
      @column = 1
      @ahead = []
      @limit_error = nil
    end

    def peek(offset = 0)
      @ahead << scan_token while @ahead.size <= offset
      @ahead[offset]
    end

    def take = peek.then { @ahead.shift }

    private

    def location = Location.new(file: @file, line: @line, column: @column)

    def advance(text)
      newlines = text.count("\n")
      if newlines.zero?
        @column += text.length
      else
        @line += newlines
        @column = text.length - text.rindex("\n")
      end
      text
    end

    def scan(pattern) = @scanner.scan(pattern)&.then { advance(_1) }

    def scan_token
      scan(TRIVIA)
      at = location
      return Token.new(kind: :end, value: nil, at:) if @scanner.eos?

      if (name = scan(NAME))
        scan(/:/) ? Token.new(kind: :column, value: name.to_sym, at:) : Token.new(kind: :name, value: name.to_sym, at:)
      elsif (numeral = scan(NUMERAL)) then integer(numeral, at)
      elsif (symbol = scan(/:[a-z][a-z0-9_]*/)) then Token.new(kind: :symbol, value: symbol[1..].to_sym, at:)
      elsif scan(/"/) then string(at)
      elsif (punct = scan(PUNCT)) then Token.new(kind: :punct, value: punct, at:)
      else raise ParseError.new("character #{@scanner.peek(4).force_encoding(Encoding::UTF_8)[0].inspect} starts no token", at:)
      end
    end

    def integer(numeral, at)
      pattern, base = INTEGER_FORMS.find { |form, _| form.match?(numeral) }
      raise ParseError.new("malformed integer literal #{numeral[0, 24]}", at:) unless base

      digits = numeral[pattern, 1].sub(/\A0+(?=.)/, "")
      # 64 binary digits is the longest numeral below 2^64, so a longer one
      # is out of range without the cost of converting it.
      value = digits.size <= 64 ? digits.to_i(Syntax::BASES.fetch(base).last) : INTEGER_LIMIT
      raise ParseError.new("integer literal #{numeral[0, 24]} is 2^64 or more", at:) if value >= INTEGER_LIMIT

      Token.new(kind: :integer, value:, at:, base:)
    end

    # A string literal and those joined to it across whitespace and
    # comments (R8). The opening quote is already scanned.
    def string(at)
      text = +""
      loop do
        string_body(text, at)
        break unless @scanner.check(JOINED)

        scan(TRIVIA)
        scan(/"/)
      end
      if text.bytesize > STRING_LIMIT
        @limit_error ||= LimitError.new("string is longer than #{STRING_LIMIT} bytes", at:)
      end
      Token.new(kind: :string, value: text.freeze, at:)
    end

    # The rest of one literal up to its closing quote, appended to text.
    # Text past the limit is dropped, so the value stays bounded.
    def string_body(text, at)
      loop do
        part = scan(STRING_TEXT) || scan(ESCAPE)&.then { UNESCAPE.fetch(_1) }
        if part
          text << part if text.bytesize <= STRING_LIMIT
        elsif scan(/"/) then return
        elsif @scanner.eos? then raise ParseError.new("string has no closing quote", at:)
        else raise ParseError.new(string_fault, at: location)
        end
      end
    end

    def string_fault
      case @scanner.peek(1)
      when "\\" then "unknown escape in a string"
      when "\n" then "line feed in a string"
      else "control character in a string"
      end
    end
  end
end
