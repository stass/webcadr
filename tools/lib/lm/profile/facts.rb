# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../datalog"
require_relative "../profile"

module LM
  module Profile
    # Writes an extracted profile table as Datalog facts, T.dl
    # (docs/profile-datalog.md section 2, "Extracted tables"). An extractor
    # builds Fact values grouped in Sections, and write turns them into the
    # file: a fixed header, the archive and every release file the
    # citations name, then the sections in the order given, one fact per
    # line. Every value is checked against the table's schema and against
    # what awklog and an ASCII source file can hold, so a value the facts
    # cannot carry fails here, at extraction, and never reaches a run.
    #
    # The schema has the shape LM::Datalog.load's columns take, so a
    # table's loader reads the relations with the same column lists its
    # extractor writes. Only this module knows the syntax: format_fact and
    # format_value the facts, header and format_section the comments and
    # the layout.
    module Facts
      # One fact: its relation and its values by column name.
      Fact = Data.define(:relation, :values)
      # Facts headed by a one-line comment, or by none when comment is nil.
      Section = Data.define(:comment, :facts)

      # The shared relations an extracted table states (rules/metadata.dl):
      # the archive, the release files it cites with their digests, its
      # citations by line, its named sources, conflicts and marks.
      METADATA = {
        "archive" => { name: String, sha256: String },
        "cited_file" => { file: String, sha256: String },
        "cite_line" => { fact: Symbol, file: String, line: Integer },
        "source" => { id: Symbol, kind: Symbol, name: String },
        **Datalog::MARKS
      }.freeze

      # awklog's exact integer range.
      INTEGER_LIMIT = (2**53) - 1
      # awklog reads a word of at most 65536 bytes.
      SYMBOL = /\A[a-z][a-z0-9_]{0,65535}\z/
      # awklog spells not as a keyword everywhere, so it is no symbol.
      RESERVED = %i[not].freeze
      # The printable ASCII bytes and the three a string may hold escaped.
      STRING_BYTES = /\A[\x20-\x7e\t\n\r]*\z/
      STRING_ESCAPES = { "\\" => "\\\\", '"' => '\\"', "\n" => "\\n", "\t" => "\\t", "\r" => "\\r" }.freeze
      COMMENT = /\A[\x20-\x7e]*\z/

      module_function

      def fact(relation, **values) = Fact.new(relation:, values:)

      # The cite_line fact of id for a citation as LM::Profile::SourceFile#cite
      # gives it ({"file", "line", "sha256"}); write emits the file's
      # cited_file row from files.
      def cite(id, citation) = fact("cite_line", fact: id, file: citation.fetch("file"), line: citation.fetch("line"))

      # A fact id built from parts: each part lower-cased, every run of
      # bytes other than letters and digits made one underscore, and the
      # parts joined by underscores. The first part is the table's or
      # list's prefix, so the id starts with a letter; two names that
      # differ only in punctuation give one id, which the table's lone per
      # id refuses.
      def id(*parts)
        text = parts.map { _1.to_s.b.downcase.gsub(/[^a-z0-9]+/, "_").delete_prefix("_").delete_suffix("_") }
                    .reject(&:empty?).join("_")
        symbol(text.to_sym)
      end

      # The text of T.dl for table, extracted from archive (anything with
      # name and sha256). files maps every release path a cite_line names
      # to its SHA-256; schema maps every relation a fact states to its
      # columns and their types (Integer, Datalog::Octal, String, Symbol),
      # an integer column's type giving the base its values are written in;
      # sections are written in order, each fact in order. about is the
      # header's lines saying what the file is, an extracted table's by
      # default.
      def write(table:, archive:, files:, schema:, sections:, about: extracted(table))
        archived = fact("archive", name: archive.name, sha256: archive.sha256)
        # A file that is not a String is left to format_fact to refuse.
        cited = sections.flat_map(&:facts).filter_map { _1.values[:file] if _1.relation == "cite_line" }
                        .grep(String).uniq.sort
        missing = cited.reject { files.key?(_1) }
        raise ExtractError, "#{table}: no digest for cited #{missing.map(&:inspect).join(', ')}" unless missing.empty?

        head = Section.new(comment: nil,
                           facts: [archived, *cited.map { fact("cited_file", file: _1, sha256: files.fetch(_1)) }])
        body = [head, *sections].map { format_section(_1, schema) }
        "#{header(about)}\n#{body.join("\n")}"
      end

      def extracted(table) = ["The #{symbol(table.to_sym)} table, written by profiles/100/extract from the",
                              "System 100 release; do not edit. rules/#{table}.dl and rules/metadata.dl",
                              "say what must hold of these facts; docs/profile-datalog.md is the design."]

      def header(about) = <<~HEAD
        % SPDX-License-Identifier: MIT
        % Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
        %
        #{about.map { "% #{comment_text(_1)}".rstrip }.join("\n")}
      HEAD

      def format_section(section, schema)
        comment = section.comment&.then { "% #{comment_text(_1)}\n" }
        "#{comment}#{section.facts.map { "#{format_fact(_1, schema)}\n" }.join}"
      end

      def comment_text(text)
        return text if text.is_a?(String) && COMMENT.match?(text)

        raise ExtractError, "a facts comment is one line of printable ASCII: #{text.inspect}"
      end

      # One fact as its line of a facts file, its values formatted by the
      # schema's column types; the test cases' fact editor writes with it too.
      def format_fact(fact, schema)
        columns = schema.fetch(fact.relation) { raise ExtractError, "no relation #{fact.relation} in the schema" }
        unless fact.values.keys.sort == columns.keys.sort
          raise ExtractError, "#{fact.relation} has columns #{columns.keys.join(', ')}, " \
                              "the fact gives #{fact.values.keys.join(', ')}"
        end

        values = columns.map { |column, type| format_value(fact.values.fetch(column), type, "#{fact.relation}.#{column}") }
        "#{fact.relation}(#{values.join(', ')})."
      end

      # A value as a facts file writes it in a column of type; where names
      # the column in an error. Public, so the rule tests edit facts as the
      # writer spells them.
      def format_value(value, type, where)
        case value
        in Integer if type == Integer then integer(value, where).to_s
        in Integer if type == Datalog::Octal then "#{'-' if value.negative?}0o#{integer(value, where).abs.to_s(8)}"
        in String if type == String then %("#{string(value, where)}")
        in Symbol if type == Symbol then symbol(value).to_s
        else raise ExtractError, "#{where}: expected #{type.name}, got #{value.inspect}"
        end
      end

      def integer(value, where)
        return value if value.abs <= INTEGER_LIMIT

        raise ExtractError, "#{where}: #{value} is outside awklog's exact range +-(2^53 - 1)"
      end

      # A string's literal body: printable ASCII with tab, newline and
      # carriage return, the last three and quote and backslash escaped,
      # so the fact stays on one line.
      def string(value, where)
        unless value.encoding.ascii_compatible? && value.valid_encoding? && STRING_BYTES.match?(value.b)
          raise ExtractError, "#{where}: #{value.inspect} holds a byte that is not printable ASCII"
        end

        value.gsub(/[\\"\n\t\r]/, STRING_ESCAPES)
      end

      def symbol(value)
        return value if SYMBOL.match?(value) && !RESERVED.include?(value)

        raise ExtractError, "#{value.inspect} is not a symbol: a lowercase letter, then letters, digits and " \
                            "underscores, and not #{RESERVED.join(', ')}"
      end

      private_class_method :extracted, :header, :format_section, :comment_text, :integer,
                           :string, :symbol
    end
  end
end
