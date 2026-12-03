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
  #   The empty name is the keyword package (sys/sys/clpack.lisp). "PKG#:"
  #   does the same (SHARP-PACKAGE-PREFIX in sys/io/read.lisp).
  # * An integer is an optional sign, digits, an optional "." that makes the
  #   digits decimal, then optionally "_" n (shift left n bits) or "^" n
  #   (multiply by base**n), n being unsigned digits with their own optional
  #   ".". Every digit 0-9 is a digit in every base and is accumulated as
  #   value*base+digit, so "8" in base 8 is eight. Above base 10 the letters
  #   below the base are digits too.
  # * A float, ratio or complex number is kept as its text (NumberText),
  #   never converted.
  # * "#o", "#x", "#b" and "#nR" (n from 2 to 36) read the next form in
  #   base 8, 16, 2 and n (XR-#O-MACRO, XR-#R-MACRO in sys/io/read.lisp).
  # * "#." and "#," evaluate the next form at read and at load time; the
  #   form is kept, marked, and not evaluated. "#Q" reads the next form and
  #   "#M" reads and discards it, whatever the features (XR-#Q-MACRO,
  #   XR-#M-MACRO), so "#M form" is skipped like a comment. "#(" starts a
  #   vector. "#" 0x10 flavor forms 0x11 is an instance of the flavor
  #   (XR-#^P-MACRO; the forms are read as the release does when it
  #   suppresses the read, READ-DELIMITED-LIST up to 0x11).
  # * "#/c" and
  #   "#\c" are the character c; a letter followed by more token characters
  #   is a character name, read as a token and returned as the name. Bytes
  #   0x02, 0x03, 0x06, 0x07 between "#" and "/" or "\" OR the values 1, 2,
  #   3, 4 into the character's control-meta bits (the release's table in
  #   XR-DISPATCH-MACRO-DRIVER; CharBits). "#" then
  #   byte 0x1a (the
  #   release's #^Z, XR-#^Z-MACRO in sys/io/read.lisp) skips the next
  #   character, usually "/", and reads a character the same way; the
  #   release makes a character object of it rather than a number, which
  #   these nodes do not distinguish. "#'" marks a function.
  #   "#+" and "#-" are feature conditionals, returned as nodes rather
  #   than decided.
  #   "#|...|#" is a nestable comment.
  #
  # Strings may hold any 7-bit byte. Outside comments and strings the
  # accepted bytes are printable ASCII, the whitespace (space, tab,
  # newline, page, return) and the graphics of the Lisp Machine character
  # set, bytes 0x00-0x1f (such as not-equal, 0x1a, which names a comparison
  # function). The traditional readtable (sys/io/rdtbl.lisp) gives every
  # character outside its break, macro and whitespace sets alphabetic
  # syntax, so the graphics read as symbol constituents, except 0x11, a
  # break character that closes an instance, and 0x16, the character-code
  # escape, which this reader does not implement and refuses.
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
    # text is a float, ratio or complex number as written, upcased (as
    # "2.5S0"); it is not converted.
    NumberText = Data.define(:text, :line)
    Str = Data.define(:value, :line)
    # char is the one-character string written after "#/".
    Char = Data.define(:char, :line)
    # name is the upcased name after "#/" (as SPACE in "#/space"), kept as
    # written: the reader does not resolve it to a character code.
    CharName = Data.define(:name, :line)
    # bits is the OR of the bit prefixes' values; char is the Char or
    # CharName.
    CharBits = Data.define(:bits, :char, :line)
    # tail is nil for a proper list and the form after the dot otherwise.
    List = Data.define(:items, :tail, :line)
    # kind is :quote, :backquote, :comma, :comma_at, :comma_dot, :function,
    # :read_eval and :load_eval for "#." and "#," (form not evaluated), or
    # :vector for "#(" (form is the proper list of its elements).
    Prefixed = Data.define(:kind, :form, :line)
    # if_present: true for "#+", false for "#-".
    Conditional = Data.define(:if_present, :feature, :form, :line)
    # An instance written "#" 0x10 flavor forms 0x11; nothing is built.
    Instance = Data.define(:flavor, :forms, :line)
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
    # floats, ratios and complex numbers, kept as text, so a token other
    # matches wrongly would hide a symbol: it must follow the token kinds of
    # sys/io/rdtbl.lisp exactly. A token is tried as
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
      TERMINATORS = ["(", ")", "'", "`", ",", "\"", ";", "\x11"].freeze
      # Characters that start a form other than a token.
      MACROS = ["(", ")", "'", "`", ",", "\"", "#", "\x11"].freeze
      # The byte that closes an instance.
      INSTANCE_END = "\x11"
      # The bits a byte between "#" and "/" or "\" adds to the character.
      CHARACTER_BITS = { "\x02" => 1, "\x03" => 2, "\x06" => 3, "\x07" => 4 }.freeze
      # Printable ASCII, whitespace and the graphics 0x00-0x1f, less the
      # character-code escape, which this reader does not implement.
      ACCEPTED = (0x00..0x7e)
      CHARACTER_CODE_ESCAPE = "\x16"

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
        when INSTANCE_END then fail_at(line, "unmatched 0x11")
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
        when /\A[0-9]\z/ then read_radix(sharp_base(char, line), line)
        when "+" then read_conditional(if_present: true, line:)
        when "-" then read_conditional(if_present: false, line:)
        when "." then Prefixed.new(kind: :read_eval, form: read_form, line:)
        when "," then Prefixed.new(kind: :load_eval, form: read_form, line:)
        when "q", "Q" then read_form
        when "(" then read_vector(line)
        when "\x10" then read_instance(line)
        when *CHARACTER_BITS.keys then read_character_bits(char, line)
        else fail_at(line, "unsupported syntax ##{shown(char)}")
        end
      end

      # The n of "#nR", whose first digit has been read: decimal digits,
      # then R, n in 2..36. At most three digits are read, one more than any
      # legal base has, so a longer number is refused rather than read on.
      def sharp_base(first, line)
        digits = first.dup
        digits << take while digits.size < 3 && peek&.match?(/[0-9]/)
        letter = take_or_fail(line, "end of file after ##{digits}")
        fail_at(line, "unsupported syntax ##{digits}#{shown(letter)}") unless letter.casecmp?("R") && BASES.cover?(digits.to_i)

        digits.to_i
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

        token = read_token(line)
        fail_at(line, "character name with a package prefix") if token.package_prefix
        CharName.new(name: char.upcase + token.text, line:)
      end

      # The bit bytes after "#", of which first has been read, then "/" or
      # "\" and the character.
      def read_character_bits(first, line)
        prefixes = [first]
        prefixes << take while CHARACTER_BITS.key?(peek)
        char = take_or_fail(line, "end of file after #")
        unless ["/", "\\"].include?(char)
          fail_at(line, "unsupported syntax ##{(prefixes.uniq << char).map { shown(_1) }.join(" ")}")
        end

        bits = prefixes.map { CHARACTER_BITS.fetch(_1) }.reduce(:|)
        CharBits.new(bits:, char: read_character(line), line:)
      end

      # char for an error message: a control byte is shown by its code.
      def shown(char) = char.ord < 0x20 ? format("0x%02x", char.ord) : char

      def read_vector(line)
        list = read_list(line)
        fail_at(line, "dotted vector") if list.tail

        Prefixed.new(kind: :vector, form: list, line:)
      end

      def read_instance(line)
        flavor = read_form
        forms = []
        loop do
          skip_blank
          fail_at(line, "unterminated instance") if peek.nil?
          return Instance.new(flavor:, forms:, line:) if take_if(INSTANCE_END)

          forms << read_form
        end
      end

      def read_radix(base, line) = with(base:) { read_form }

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
        find_number(token.text, line) || symbol
      end

      # A token's characters (escaped ones as written, others upcased),
      # whether any were escaped, and whether it ended at an unescaped colon,
      # making text a package name (without the "#" of "PKG#:").
      Token = Data.define(:text, :escaped, :package_prefix)

      def read_token(line)
        text = +""
        escaped = false
        previous = nil
        until token_end?(peek)
          case (char = take)
          when "/" then text << take_or_fail(line, "end of file after /")
          when "|" then text << read_multiple_escape(line)
          when ":" then return Token.new(text: package_name(text, previous), escaped:, package_prefix: true)
          else text << char.upcase
          end
          fail_at(line, "token longer than #{MAX_TOKEN} characters") if text.bytesize > MAX_TOKEN
          escaped ||= ["/", "|"].include?(char)
          previous = char
        end
        Token.new(text:, escaped:, package_prefix: false)
      end

      # The package named by a token's text before its colon: "PKG#:" names
      # PKG, unless the "#" was escaped (previous is the last raw character).
      def package_name(text, previous) = previous == "#" ? text.chop : text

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

      # The number text spells in the current base, or nil if it is no
      # number at all.
      def find_number(text, line)
        syntax = NUMBER_SYNTAX.fetch(@base)
        match = syntax.integer.match(text)
        unless match
          return syntax.other.match?(text) ? NumberText.new(text:, line:) : nil
        end

        value = digits_value(match[:digits], match[:decimal]) * (match[:sign] == "-" ? -1 : 1)
        return Int.new(value:, line:) unless match[:scale]

        scale = digits_value(match[:scale_digits], match[:scale_decimal])
        fail_at(line, "scale #{scale} in #{text} exceeds #{MAX_SCALE}") if scale > MAX_SCALE
        Int.new(value: match[:scale] == "_" ? value << scale : value * (@base**scale), line:)
      end

      def digits_value(digits, decimal) =
        digits.each_char.reduce(0) { |acc, digit| (acc * (decimal.empty? ? @base : 10)) + digit.to_i(36) }

      # Skips whitespace, comments and "#M" forms. Returns :eof at the end
      # of the text.
      def skip_blank
        loop do
          char = peek
          return :eof if char.nil?

          if WHITESPACE.include?(char) then take
          elsif char == ";" then skip_line_comment
          elsif char == "#" && peek(1) == "|" then skip_block_comment
          elsif char == "#" && ["M", "m"].include?(peek(1)) then skip_maclisp_form
          else return nil
          end
        end
      end

      # "#M form": the form is read, so it must be well formed, and dropped.
      def skip_maclisp_form
        take
        take
        read_form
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

      def accepted?(char) = ACCEPTED.cover?(char.ord) && char != CHARACTER_CODE_ESCAPE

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
