# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

module Strata
  # A place in a source: its file name ("(text)" for a source given as
  # text) and a line and column counted from 1 (LANGUAGE.md R3).
  Location = Data.define(:file, :line, :column) do
    def to_s = "#{file}:#{line}:#{column}"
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
      super(Strata.printable([at || file, text].compact.join(": ")))
    end
  end

  # A source that cannot be read, is too long, is not UTF-8 or holds NUL (R1).
  class SourceError < Error; end
  # Text outside the grammar (R2 to R9 and the rules that refer to them).
  class ParseError < Error; end
  # An ill-formed program: names, types, safety, stratification.
  class ProgramError < Error; end
  # A Ruby value that is not a Strata value (R56, R58).
  class ValueError < Error; end
  # An edit that changes nothing or names a relation it may not (R55, R57).
  class RowError < Error; end
  # check! on a database with findings (R54).
  class Rejected < Error; end
  # A parsing (R8, R59) or evaluation (R60) limit crossed.
  class LimitError < Error; end
end
