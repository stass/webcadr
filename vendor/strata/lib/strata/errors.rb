# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

module Strata
  # A place in a source: its file name ("(text)" for a source given as
  # text), a line and column counted from 1 (LANGUAGE.md R3), and the
  # source's position in statement order (R22), which tells apart sources
  # of one name when findings are sorted (R52). to_s writes the file name
  # printable (R53), so a message quoting a location is ASCII there
  # whatever bytes or encoding the name came in.
  Location = Data.define(:file, :line, :column, :source) do
    def initialize(file:, line:, column:, source: 0) = super
    def to_s = "#{Strata.printable(file.to_s)}:#{line}:#{column}"
  end

  # Text made safe for a terminal (R53): every byte outside printable
  # ASCII is written \xHH.
  def self.printable(text) =
    text.b.gsub(/[^\x20-\x7E]/n) { format("\\x%02X", _1.ord) }.force_encoding(Encoding::US_ASCII)

  # The root of every error Strata raises (LANGUAGE.md "Errors"). Its
  # message is one printable line, "file:line:column: text", or "file:
  # text" when the error concerns a whole file. The text, which may quote
  # the source, is cut to TEXT_LIMIT characters.
  class Error < StandardError
    TEXT_LIMIT = 240

    attr_reader :location, :file

    def initialize(text, at: nil, file: at&.file)
      @location = at
      @file = file
      text = "#{text[0, TEXT_LIMIT]}..." if text.length > TEXT_LIMIT
      place = at ? at.to_s : file&.then { Strata.printable(_1.to_s) }
      super(Strata.printable([place, text].compact.join(": ")))
    end
  end

  # A source that cannot be read, is too long, is not UTF-8 or holds NUL (R1).
  class SourceError < Error; end
  # Text outside the grammar (R2 to R9 and the rules that refer to them).
  class ParseError < Error; end
  # An ill-formed program: names, types, safety, stratification.
  class ProgramError < Error; end
  # A Ruby value the interface cannot take: not a Strata value (R56, R58),
  # a row's column missing or unknown (R56), anything but a row of its
  # program given to an edit (docs/design.md section 5.6), or a limit
  # that is not a positive Integer (R60). value is that value, or the
  # column's name.
  class ValueError < Error
    attr_reader :value

    def initialize(text, value:)
      @value = value
      super(text)
    end
  end

  # A read finding no row or several where it wants one (docs/design.md
  # section 5.3), or an edit that changes nothing or names a relation it
  # may not (R55, R57). relation is the relation's name and pattern the
  # column values the read or edit gave.
  class RowError < Error
    attr_reader :relation, :pattern

    def initialize(text, relation:, pattern: {})
      @relation = relation
      @pattern = pattern
      super(text)
    end
  end
  # A parsing (R8, R59) or evaluation (R60) limit crossed.
  class LimitError < Error; end
end
