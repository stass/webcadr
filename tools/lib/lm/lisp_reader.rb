# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # A reader for the traditional (ZL) source syntax of the System 100
  # release, enough to pull constant definitions out of its files. It returns
  # syntax trees whose every node carries the line it starts on and never
  # evaluates anything. Syntax it does not implement raises ReadError naming
  # the file and line, so a profile table is never built from a misread form.
  #
  # The rules follow the release's readtable and reader (sys/io/rdtbl.lisp,
  # sys/io/read.lisp):
  # * "/" escapes the next character in symbols, strings and #| |# comments,
  #   and "|...|" escapes a run of characters in a symbol. Unescaped symbol
  #   characters are upcased. An escaped token is always a symbol.
  # * "PKG:" or "PKG::" reads the next form, list or symbol, in package PKG.
  #   The empty name is the keyword package (sys/sys/clpack.lisp).
  # * An integer is an optional sign, digits, an optional "." that makes the
  #   digits decimal, then optionally "_" n (shift left n bits) or "^" n
  #   (multiply by base**n), n being unsigned digits with their own optional
  #   ".". Every digit 0-9 is a digit in every base and is accumulated as
  #   value*base+digit, so "8" in base 8 is eight. Above base 10 the letters
  #   below the base are digits too.
  # * "#o", "#x", "#b" read the next integer, or the next list with every
  #   integer in it, in base 8, 16, 2 (the release reads any form, XR-#O-MACRO
  #   in sys/io/read.lisp; other forms are refused). "#/c" and
  #   "#\c" are the character c; a letter followed by more token characters
  #   is a character name, returned as the name. "#" then byte 0x1a (the
  #   release's #^Z, XR-#^Z-MACRO in sys/io/read.lisp) skips the next
  #   character, usually "/", and reads a character the same way; the
  #   release makes a character object of it rather than a number, which
  #   these nodes do not distinguish. "#'" marks a function.
  #   "#+" and "#-" are feature conditionals, returned as nodes rather
  #   than decided.
  #   "#|...|#" is a nestable comment.
  #
  # Strings may hold any 7-bit byte. Outside comments and strings only
  # printable ASCII, space, tab, newline, page and
  # return, and three characters of the Lisp Machine character set are
  # accepted: not-equal, less-or-equal and greater-or-equal (bytes 0x1a,
  # 0x1c, 0x1d), which name the comparison functions. They are not in the
  # traditional readtable's break set (sys/io/rdtbl.lisp), so they read as
  # symbol constituents. The rest of the release's own character set is
  # rejected rather than guessed at.
  #
  # A file without a Base attribute is read in the base the caller gives,
  # as the microcode assembler reads its Midas-mode files in base 8
  # (sys/sys/cadrlp.lisp); a given base that differs from the file's Base
  # attribute is refused.
  module LispReader
    class ReadError < Error; end

    # package is the package prefix in effect (nil: the file's own package).
    Sym = Data.define(:package, :name, :line) do
      def named?(text) = name == text
    end
    Int = Data.define(:value, :line)
    Str = Data.define(:value, :line)
    # char is the one-character string written after "#/".
    Char = Data.define(:char, :line)
    # name is the upcased name after "#/" (as SPACE in "#/space"), kept as
    # written: the reader does not resolve it to a character code.
    CharName = Data.define(:name, :line)
    # tail is nil for a proper list and the form after the dot otherwise.
    List = Data.define(:items, :tail, :line)
    # kind is :quote, :backquote, :comma, :comma_at, :comma_dot or :function.
    Prefixed = Data.define(:kind, :form, :line)
    # if_present: true for "#+", false for "#-".
    Conditional = Data.define(:if_present, :feature, :form, :line)
    # attributes: the "-*-" line's keys, upcased, mapped to their text.
    Source = Data.define(:attributes, :forms)

    # Nesting bound: far beyond any release file, small enough that hostile
    # input cannot exhaust the Ruby stack.
    MAX_DEPTH = 200
    MAX_TOKEN = 4096
    # The byte that, written after "#/", quotes the byte after it.
    QUOTING_BYTE = "\x7f"
    # Bound on the n of "_n" and "^n", so a token cannot ask for a huge number.
    MAX_SCALE = 1024
    BASES = (2..36)
    # Names of the traditional readtable (sys/io/rdtbl.lisp).
    TRADITIONAL = ["ZL", "T", "TRADITIONAL", "ZETALISP", "STANDARD TRADITIONAL SYNTAX"].freeze
    # Both attributes select the readtable a file is read with.
    READTABLE_KEYS = %w[READTABLE SYNTAX].freeze

    module_function

    # Reads every form of text, the contents of file (used in messages).
    # base is the base for a file without a Base attribute.
    def read(text, file:, base: nil)
      attributes = attributes(text, file:)
      base = base(attributes, file:, given: base)
      READTABLE_KEYS.each do |key|
        name = attributes[key]&.upcase
        next if name.nil? || TRADITIONAL.include?(name)

        raise ReadError, "#{file}:1: #{key.capitalize} #{name} is not supported"
      end

      Source.new(attributes:, forms: Parser.new(text, file:, base:).forms)
    end

    # The "-*- key:value; ... -*-" attributes of the first line. A key given
    # twice is refused rather than resolved.
    def attributes(text, file:)
      body = text.b.each_line.first.to_s[/-\*-(.*)-\*-/, 1].to_s
      pairs = body.split(";").filter_map do |pair|
        key, value = pair.split(":", 2)
        [key.strip.upcase, value.strip] if value
      end
      repeated = pairs.map(&:first).tally.select { |_, n| n > 1 }.keys
      raise ReadError, "#{file}:1: repeated attributes #{repeated.join(", ")}" unless repeated.empty?

      pairs.to_h
    end

    private_class_method def base(attributes, file:, given:)
      raise ReadError, "#{file}:1: given base #{given.inspect} is not in 2..36" unless given.nil? || BASES.cover?(given)

      text = attributes["BASE"]
      return given || raise(ReadError, "#{file}:1: no Base attribute") unless text

      value = text[/\A(\d+)\.?\z/, 1]&.to_i
      raise ReadError, "#{file}:1: bad Base attribute #{text.inspect}" unless value && BASES.cover?(value)
      raise ReadError, "#{file}:1: Base attribute #{value} differs from the given base #{given}" unless [nil, value].include?(given)

      value
    end

    # The two number patterns of a base, matched against upcased tokens:
    # integer captures the parts of an integer token; other matches the
    # floats, ratios and complex numbers this reader does not implement, so
    # that they are refused rather than read as symbols. A token is tried as
    # an integer first: above base 10 the letters below the base are digits,
    # so "1E5" in base 16 is an integer, as in the release.
    NumberSyntax = Data.define(:integer, :other)

    private_class_method def number_syntax(base)
      digit = base > 10 ? "0-9A-#{(65 + base - 11).chr}" : "0-9"
      # The token kinds of sys/io/rdtbl.lisp, by name.
      float_no_exponent = /\d*\.\d+/
      decimal = /\d+\.?/
      flonum = /#{float_no_exponent}(?:E[+-]?\d+)?|#{decimal}E[+-]?\d+/
      short_or_single_flonum = /(?:#{float_no_exponent}|#{decimal})[SDLF][+-]?\d+/
      rational = /[#{digit}]+\\[#{digit}]+/
      real = /#{flonum}|#{short_or_single_flonum}|#{rational}/
      complex_part = /#{real}|[#{digit}]+\.?/
      complex = /(?:#{complex_part}[+-])?#{complex_part}I/
      NumberSyntax.new(
        integer: /\A(?<sign>[+-]?)(?<digits>[#{digit}]+)(?<decimal>\.?)
                  (?:(?<scale>[_^])\+?(?<scale_digits>[0-9]+)(?<scale_decimal>\.?))?\z/x,
        other: /\A[+-]?(?:#{real}|#{complex})\z/
      )
    end

    NUMBER_SYNTAX = (2..36).to_h { [_1, number_syntax(_1)] }.freeze

    # One pass over a file's bytes. Holds the cursor and the base and package
    # in effect; everything else is in the call stack.
    class Parser
      WHITESPACE = [" ", "\t", "\n", "\f", "\r"].freeze
      # Characters that end a token (besides whitespace and end of file).
      TERMINATORS = ["(", ")", "'", "`", ",", "\"", ";"].freeze
      # Characters that start a form other than a token.
      MACROS = ["(", ")", "'", "`", ",", "\"", "#"].freeze
      PRINTABLE = (0x20..0x7e)
      # Not-equal, less-or-equal, greater-or-equal (see the module comment).
      COMPARISONS = ["\x1a", "\x1c", "\x1d"].freeze

      def initialize(text, file:, base:)
        @text = text.b
        @file = file
        @base = base
        @package = nil
        @pos = 0
        @line = 1
        @depth = 0
      end

      def forms
        # skip_blank answers :eof at the end and nil when a form follows.
        Enumerator.produce { skip_blank || read_form }.take_while { _1 != :eof }
      end

      private

      # Reads one form. Every nested read comes through here, which bounds
      # the depth.
      def read_form
        @depth += 1
        fail_at(@line, "forms nested deeper than #{MAX_DEPTH}") if @depth > MAX_DEPTH
        skip_blank
        line = @line
        fail_at(line, "end of file where a form was expected") if peek.nil?
        return read_token_form(line) unless MACROS.include?(peek)

        read_macro(take, line)
      ensure
        @depth -= 1
      end

      # The form introduced by char, which has just been consumed.
      def read_macro(char, line)
        case char
        when ")" then fail_at(line, "unmatched close parenthesis")
        when "(" then read_list(line)
        when "'" then prefixed(:quote, line)
        when "`" then prefixed(:backquote, line)
        when "," then prefixed(comma_kind, line)
        when "\"" then Str.new(value: read_string(line), line:)
        when "#" then read_sharp(line)
        end
      end

      def prefixed(kind, line) = Prefixed.new(kind:, form: read_form, line:)

      # ",@" and ",." are variants of "," (the character after it decides).
      def comma_kind
        if take_if("@") then :comma_at
        elsif take_if(".") then :comma_dot
        else :comma
        end
      end

      def read_list(line)
        items = []
        loop do
          skip_blank
          fail_at(line, "unterminated list") if peek.nil?
          return List.new(items:, tail: nil, line:) if take_if(")")
          return read_dotted_tail(items, line) if consing_dot?

          items << read_form
        end
      end

      def read_dotted_tail(items, line)
        fail_at(@line, "dot at the start of a list") if items.empty?
        take
        tail = read_form
        skip_blank
        fail_at(line, "unterminated list") if peek.nil?
        fail_at(@line, "more than one form after a dot") unless take_if(")")
        List.new(items:, tail:, line:)
      end

      def consing_dot? = peek == "." && token_end?(peek(1))

      # A string is data: it may hold any 7-bit byte, as the release's
      # prompts hold graphics of the Lisp Machine character set.
      def read_string(line)
        out = +""
        loop do
          char = string_take(line)
          return out if char == "\""

          out << (char == "/" ? string_take(line) : char)
        end
      end

      def string_take(line)
        char = raw_take || fail_at(line, "unterminated string")
        return char if char.ord < 0x80

        fail_at(@line, format("byte 0x%02x is outside the supported character set", char.ord))
      end

      def read_sharp(line)
        char = take_or_fail(line, "end of file after #")
        case char
        when "'" then Prefixed.new(kind: :function, form: read_form, line:)
        when "/", "\\" then read_character(line)
        when "\x1a"
          take_or_fail(line, "end of file after #^Z")
          read_character(line)
        when "o", "O" then read_radix(8, line)
        when "x", "X" then read_radix(16, line)
        when "b", "B" then read_radix(2, line)
        when "+" then read_conditional(if_present: true, line:)
        when "-" then read_conditional(if_present: false, line:)
        else fail_at(line, "unsupported syntax ##{char}")
        end
      end

      # "#/c": c itself, unless c is a letter that starts a longer token,
      # which is then a character name. c may be any byte: the release
      # writes control characters of its character set this way. A byte
      # 0x7f there is followed by one more byte, which it quotes (the
      # release's keyboard tables, sys/window/cold.lisp, write characters
      # above 0x7f so); the character is kept as the two bytes written.
      def read_character(line)
        char = raw_take || fail_at(line, "end of file after #/")
        if char == QUOTING_BYTE
          return Char.new(char: char + (raw_take || fail_at(line, "end of file after #/ and 0x7f")), line:)
        end
        return Char.new(char:, line:) unless char.match?(/[A-Za-z]/) && !token_end?(peek)

        name = char.upcase
        until token_end?(peek)
          name << take.upcase
          fail_at(line, "character name longer than #{MAX_TOKEN} characters") if name.bytesize > MAX_TOKEN
        end
        CharName.new(name:, line:)
      end

      def read_radix(base, line)
        form = with(base:) { read_form }
        fail_at(line, "#-radix prefix not followed by an integer or a list") unless form.is_a?(Int) || form.is_a?(List)

        form
      end

      # The feature expression is read in the keyword package and base 10.
      def read_conditional(if_present:, line:)
        feature = with(base: 10, package: "KEYWORD") { read_form }
        Conditional.new(if_present:, feature:, form: read_form, line:)
      end

      def read_token_form(line)
        token = read_token(line)
        if token.package_prefix
          take_if(":")
          return with(package: token.text.empty? ? "KEYWORD" : token.text) { read_form }
        end
        symbol = Sym.new(package: @package, name: token.text, line:)
        return symbol if token.escaped

        fail_at(line, "dot outside a list") if token.text == "."
        find_integer(token.text, line) || symbol
      end

      # A token's characters (escaped ones as written, others upcased),
      # whether any were escaped, and whether it ended at an unescaped colon,
      # making text a package name.
      Token = Data.define(:text, :escaped, :package_prefix)

      def read_token(line)
        text = +""
        escaped = false
        until token_end?(peek)
          case (char = take)
          when "/" then text << take_or_fail(line, "end of file after /")
          when "|" then text << read_multiple_escape(line)
          when ":" then return Token.new(text:, escaped:, package_prefix: true)
          else text << char.upcase
          end
          fail_at(line, "token longer than #{MAX_TOKEN} characters") if text.bytesize > MAX_TOKEN
          escaped ||= ["/", "|"].include?(char)
        end
        Token.new(text:, escaped:, package_prefix: false)
      end

      # The characters up to the closing "|", which has just been opened.
      def read_multiple_escape(line)
        out = +""
        loop do
          char = take_or_fail(line, "unterminated |")
          return out if char == "|"

          out << (char == "/" ? take_or_fail(line, "unterminated |") : char)
          fail_at(line, "token longer than #{MAX_TOKEN} characters") if out.bytesize > MAX_TOKEN
        end
      end

      def token_end?(char) = char.nil? || WHITESPACE.include?(char) || TERMINATORS.include?(char)

      # The integer text spells in the current base, or nil if it is no
      # number at all. Other numbers are refused.
      def find_integer(text, line)
        syntax = NUMBER_SYNTAX.fetch(@base)
        match = syntax.integer.match(text)
        unless match
          fail_at(line, "unsupported number syntax #{text}") if syntax.other.match?(text)
          return nil
        end

        value = digits_value(match[:digits], match[:decimal]) * (match[:sign] == "-" ? -1 : 1)
        return Int.new(value:, line:) unless match[:scale]

        scale = digits_value(match[:scale_digits], match[:scale_decimal])
        fail_at(line, "scale #{scale} in #{text} exceeds #{MAX_SCALE}") if scale > MAX_SCALE
        Int.new(value: match[:scale] == "_" ? value << scale : value * (@base**scale), line:)
      end

      def digits_value(digits, decimal) =
        digits.each_char.reduce(0) { |acc, digit| (acc * (decimal.empty? ? @base : 10)) + digit.to_i(36) }

      # Skips whitespace and comments. Returns :eof at the end of the text.
      def skip_blank
        loop do
          char = peek
          return :eof if char.nil?

          if WHITESPACE.include?(char) then take
          elsif char == ";" then skip_line_comment
          elsif char == "#" && peek(1) == "|" then skip_block_comment
          else return nil
          end
        end
      end

      def skip_line_comment
        raw_take until [nil, "\n"].include?(peek(raw: true))
      end

      # "#|" opens and "|#" closes, nesting; "/" escapes the next character.
      def skip_block_comment
        line = @line
        raw_take
        raw_take
        nesting = 1
        until nesting.zero?
          case raw_take
          when nil then fail_at(line, "unterminated #| comment")
          when "/" then raw_take
          when "|" then nesting -= 1 if raw_take_if("#")
          when "#" then nesting += 1 if raw_take_if("|")
          end
        end
      end

      def with(base: @base, package: @package)
        saved = [@base, @package]
        @base = base
        @package = package
        yield
      ensure
        @base, @package = saved
      end

      # The character offset characters ahead, or nil at the end. Unless
      # raw, a character outside the accepted set is an error.
      def peek(offset = 0, raw: false)
        char = @text[@pos + offset]
        return char if raw || char.nil? || accepted?(char)

        fail_at(@line, format("byte 0x%02x is outside the supported character set", char.ord))
      end

      def accepted?(char) = PRINTABLE.cover?(char.ord) || WHITESPACE.include?(char) || COMPARISONS.include?(char)

      def take = peek&.then { raw_take }

      def take_if(char) = peek == char && take

      def take_or_fail(line, message) = take || fail_at(line, message)

      # Consumes and returns the next character, without the character-set
      # check (comments may hold anything); nil at the end.
      def raw_take
        return nil if @pos >= @text.bytesize

        char = @text[@pos]
        @pos += 1
        @line += 1 if char == "\n"
        char
      end

      def raw_take_if(char) = peek(raw: true) == char && raw_take

      def fail_at(line, message) = raise(ReadError, "#{@file}:#{line}: #{message}")
    end
  end
end
