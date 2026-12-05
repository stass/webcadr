# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "strscan"
require_relative "errors"

module Strata
  # One token (LANGUAGE.md R3 to R9). kind is :name, :column, :integer,
  # :symbol, :string, :punct or :end; value is the name or column as a
  # Symbol, the integer, symbol or joined string, or the punctuation text.
  # base is an integer's written base (Syntax::BASES). line and column
  # are where the token starts, and at is that place as a Location.
  #
  # A plain frozen object rather than Data, with its Location built only
  # when asked for: the lexer makes one for every token of a source, the
  # parser asks few of them where they are, and building a Data costs
  # several times as much as this object.
  class Token
    attr_reader :kind, :value, :base, :line, :column

    def initialize(kind:, value:, source:, line:, column:, base: nil)
      @kind = kind
      @value = value
      @base = base
      @source = source
      @line = line
      @column = column
      freeze
    end

    def at = Location.new(file: @source.name, line: @line, column: @column, source: @source.order)
    def punct?(*texts) = @kind == :punct && texts.include?(@value)
    def name?(*names) = @kind == :name && names.include?(@value)
  end

  # Turns a source into tokens on demand, keeping a short lookahead, so a
  # large source never exists as a token list. The scanner works on
  # bytes; the line advances only across trivia, the one token part that
  # holds line feeds, and a column is counted in characters from where
  # the last count stopped, so locating every token costs time linear in
  # the source. A token is told by its first byte, so each one costs one
  # anchored scan.
  class Lexer
    NAME = /[a-z][a-z0-9_]*/
    # A numeral and whatever letters, digits and underscores touch it, so
    # 12a and 0x1g are one malformed literal (R6).
    NUMERAL = /[0-9][0-9A-Za-z_]*/
    PUNCT = Regexp.union(%w[.. != <= >= ( ) { } , . = < > + - * /])
    STRING_TEXT = /[^"\\\x00-\x08\x0A-\x0C\x0E-\x1F\x7F]+/
    ESCAPE = /\\["\\ntr]/
    UNESCAPE = { '\\"' => '"', "\\\\" => "\\", "\\n" => "\n", "\\t" => "\t", "\\r" => "\r" }.freeze
    # An integer's base by the first two characters of its numeral, and
    # the digits each base allows after its prefix (R6).
    INTEGER_PREFIXES = { "0x" => :hex, "0o" => :oct, "0b" => :bin }.freeze
    INTEGER_DIGITS = { dec: /\A(?:0|[1-9][0-9]*)\z/, hex: /\A\h+\z/, oct: /\A[0-7]+\z/, bin: /\A[01]+\z/ }.freeze
    LEADING_ZEROS = /\A0+(?=.)/
    INTEGER_LIMIT = 2**64
    STRING_LIMIT = 65_536
    # Trivia on one line, the line feed that ends it, and trivia of any
    # number of lines.
    BLANKS = /(?:[ \t\r]+|#[^\n]*)+/
    FEED = /\n/
    TRIVIA = /(?:#{BLANKS}|#{FEED})+/
    # Trivia, then the quote of a string joined to the one before it. The
    # trivia is atomic, so a quote inside a comment never counts.
    JOINED = /(?>#{TRIVIA})?"/
    SYMBOL = /:[a-z][a-z0-9_]*/
    COLON = /:/
    QUOTE = /"/
    # The bytes that start a name or column, a numeral and a string; and
    # the punctuation one byte long that begins no longer punctuation, so
    # its byte alone is the token.
    LOWERCASE = ("a".ord.."z".ord)
    DIGIT = ("0".ord.."9".ord)
    QUOTE_BYTE = '"'.ord
    SINGLE_PUNCT = %w[( ) { } , + - * /].to_h { [_1.ord, _1] }.freeze

    # The first LimitError met (an over-long string, R8). Parsing goes on
    # past it, since a ParseError anywhere wins (R46).
    attr_reader :limit_error

    def initialize(source)
      @source = source
      @text = source.text
      @scanner = StringScanner.new(source.text)
      @ascii = source.text.ascii_only?
      @line = 1
      # The byte offset up to which the current line's characters are
      # counted, and their count.
      @counted = 0
      @chars = 0
      @token_line = 1
      @token_column = 1
      @ahead = []
      @limit_error = nil
    end

    def peek(offset = 0)
      @ahead << scan_token while @ahead.size <= offset
      @ahead[offset]
    end

    def take = @ahead.empty? ? scan_token : @ahead.shift

    private

    # Where the scanner is, and where the token being scanned starts.
    def location = Location.new(file: @source.name, line: @line, column: count_column(@scanner.pos), source: @source.order)
    def token_at = Location.new(file: @source.name, line: @token_line, column: @token_column, source: @source.order)

    def token(kind, value, base: nil) =
      Token.new(kind:, value:, base:, source: @source, line: @token_line, column: @token_column)

    # The column of the byte at offset pos of the current line, counting
    # the characters from where the last count stopped. pos never moves
    # back within a line, so each character is counted once; in an ASCII
    # source a character is a byte.
    def count_column(pos)
      @chars += @ascii ? pos - @counted : @text.byteslice(@counted, pos - @counted).length
      @counted = pos
      @chars + 1
    end

    def skip_trivia
      @scanner.skip(BLANKS)
      while @scanner.skip(FEED)
        @line += 1
        @counted = @scanner.pos
        @chars = 0
        @scanner.skip(BLANKS)
      end
    end

    # Marks the scanner's position as where the token being scanned
    # starts, which integer and string locate their errors at.
    def start_token
      @token_line = @line
      @token_column = count_column(@scanner.pos)
    end

    def scan_token
      skip_trivia
      start_token
      byte = @text.getbyte(@scanner.pos)
      case byte
      when nil then token(:end, nil)
      when LOWERCASE then name_or_column(@scanner.scan(NAME).to_sym)
      when DIGIT then integer(@scanner.scan(NUMERAL)).then { |value, base| token(:integer, value, base:) }
      when QUOTE_BYTE then token(:string, string)
      else other(byte)
      end
    end

    def name_or_column(name) = @scanner.skip(COLON) ? token(:column, name) : token(:name, name)

    # Punctuation or a symbol, or the character no token starts with.
    def other(byte)
      if (punct = SINGLE_PUNCT[byte])
        @scanner.pos += 1
        token(:punct, punct)
      elsif (symbol = @scanner.scan(SYMBOL)) then token(:symbol, symbol[1..].to_sym)
      elsif (punct = @scanner.scan(PUNCT)) then token(:punct, punct)
      else raise ParseError.new("character #{@scanner.peek(4).force_encoding(Encoding::UTF_8)[0].inspect} starts no token", at: token_at)
      end
    end

    # The value and base of a numeral (R6), or a ParseError at the token's
    # start.
    def integer(numeral)
      base = INTEGER_PREFIXES.fetch(numeral[0, 2], :dec)
      digits = base == :dec ? numeral : numeral[2..]
      raise ParseError.new("malformed integer literal #{numeral[0, 24]}", at: token_at) unless INTEGER_DIGITS.fetch(base).match?(digits)

      digits = digits.sub(LEADING_ZEROS, "") if digits.size > 64
      # 64 binary digits is the longest numeral below 2^64, so a longer one
      # is out of range without the cost of converting it.
      value = digits.size <= 64 ? digits.to_i(Syntax::BASES.fetch(base).last) : INTEGER_LIMIT
      raise ParseError.new("integer literal #{numeral[0, 24]} is 2^64 or more", at: token_at) if value >= INTEGER_LIMIT

      [value, base]
    end

    # The text of a string literal, from its opening quote, and of those
    # joined to it across whitespace and comments (R8). A fault raises
    # ParseError; a string too long records a LimitError at the token's
    # start.
    def string
      @scanner.skip(QUOTE)
      text = +""
      loop do
        string_body(text)
        break unless @scanner.check(JOINED)

        skip_trivia
        @scanner.skip(QUOTE)
      end
      if text.bytesize > STRING_LIMIT
        @limit_error ||= LimitError.new("string is longer than #{STRING_LIMIT} bytes", at: token_at)
      end
      text.freeze
    end

    # The rest of one literal up to its closing quote, appended to text.
    # Text past the limit is dropped, so the value stays bounded.
    def string_body(text)
      loop do
        part = @scanner.scan(STRING_TEXT) || @scanner.scan(ESCAPE)&.then { UNESCAPE.fetch(_1) }
        if part
          text << part if text.bytesize <= STRING_LIMIT
        elsif @scanner.skip(QUOTE) then return
        elsif @scanner.eos? then raise ParseError.new("string has no closing quote", at: token_at)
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
