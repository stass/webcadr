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
    # citations name, then the sections in the order given. Each fact names
    # its arguments, keeps to WIDTH columns where it can, and an entity's
    # facts (a fact whose first column is id, and the facts directly after
    # it whose first value is that id, other than another entity) are
    # written as one block (format_lines). Every value is checked against
    # the table's schema and against what awklog and an ASCII source file
    # can hold, so a value the facts cannot carry fails here, at
    # extraction, and never reaches a run.
    #
    # The schema has the shape LM::Datalog.load's columns take, so a
    # table's loader reads the relations with the same column lists its
    # extractor writes. Only this module writes the syntax: format_lines,
    # format_fact and format_value the facts, header and section_lines the
    # comments; LM::Datalog::FactsText reads it back.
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

      # The columns a fact's lines keep to where they can: a longer fact
      # breaks between its arguments, a longer string into adjacent literals.
      WIDTH = 80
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
      # The language a facts file is written in: awklog's, or Strata's for
      # a table with a Strata copy (docs/strata-trial.md). The two differ in
      # the comment mark, a symbol's leading colon, how a block's inner fact
      # with no column but the head's is written (bare, or with empty
      # parentheses), and the relation the table's archive is stated in:
      # awklog states it in archive, beside documents.dl's row, and
      # collapses the two; Strata finds a row stated twice (LANGUAGE.md
      # R22), so its copy states extracted_from, which
      # strata/rules/extracted.dl compares with documents.dl's archive.
      Syntax = Data.define(:comment, :symbol_prefix, :no_arguments, :archive)
      AWKLOG = Syntax.new(comment: "%", symbol_prefix: "", no_arguments: "", archive: "archive")
      STRATA = Syntax.new(comment: "#", symbol_prefix: ":", no_arguments: "()", archive: "extracted_from")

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
      def write(table:, archive:, files:, schema:, sections:, about: extracted(table), syntax: AWKLOG)
        # A file that is not a String is left to format_fact to refuse.
        cited = sections.flat_map(&:facts).filter_map { _1.values[:file] if _1.relation == "cite_line" }
                        .grep(String).uniq.sort
        missing = cited.reject { files.key?(_1) }
        raise ExtractError, "#{table}: no digest for cited #{missing.map(&:inspect).join(', ')}" unless missing.empty?

        head = Section.new(comment: nil,
                           facts: [fact(syntax.archive, name: archive.name, sha256: archive.sha256),
                                   *cited.map { fact("cited_file", file: _1, sha256: files.fetch(_1)) }])
        body = [head, *sections].map { section_lines(_1, syntax:) }.inject { [*_1, "", *_2] }
        format_lines([*header(about, syntax:), "", *body], schema, syntax:)
      end

      def extracted(table) = ["The #{symbol(table.to_sym)} table, written by profiles/100/extract from the",
                              "System 100 release; do not edit. rules/#{table}.dl and rules/metadata.dl",
                              "say what must hold of these facts; docs/profile-datalog.md is the design."]

      def header(about, syntax:) = ["SPDX-License-Identifier: MIT",
                                   "Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>",
                                   "",
                                   *about.map { comment_text(_1) }].map { "#{syntax.comment} #{_1}".rstrip }

      def section_lines(section, syntax:) =
        [*section.comment&.then { "#{syntax.comment} #{comment_text(_1)}" }, *section.facts]

      def comment_text(text)
        return text if text.is_a?(String) && COMMENT.match?(text)

        raise ExtractError, "a facts comment is one line of printable ASCII: #{text.inspect}"
      end

      # The text of a facts file whose lines are lines: a String is written
      # as it is (a comment or a blank line), a Fact as format_fact writes
      # it, except that a fact whose relation's first column is id heads a
      # block of the facts directly after it whose first value is that id
      # and whose own first column is not id:
      #
      #   fef_code(id: fef_header_words_entries0, table: fef_header_words,
      #       index: 0, name: "%FEFHI-IPC", value: 0, code: 0o0) {
      #     cite_line(file: "sys/cold/qcom.lisp", line: 761).
      #   }
      #
      # Each fact inside is indented two columns and leaves out its first
      # argument, which the block gives. A block only regroups adjacent
      # lines, so the facts keep their order and the file states the same
      # rows in the same order as one fact per line would.
      def format_lines(lines, schema, syntax: AWKLOG) =
        blocks(lines, schema).flat_map { format_block(_1, schema, syntax:) }.join("\n") + "\n"

      # One fact as the lines of a facts file, every argument named.
      def format_fact(fact, schema, syntax: AWKLOG) =
        layout(fact.relation, arguments(fact, schema, syntax:), close: ".").join("\n")

      # A value as a facts file writes it in a column of type; where names
      # the column in an error. Public, so the rule tests edit facts as the
      # writer spells them.
      def format_value(value, type, where, syntax: AWKLOG)
        case value
        in Integer if type == Integer then integer(value, where).to_s
        in Integer if type == Datalog::Octal then "#{'-' if value.negative?}0o#{integer(value, where).abs.to_s(8)}"
        in String if type == String then %("#{string(value, where)}")
        in Symbol if type == Symbol then "#{syntax.symbol_prefix}#{symbol(value)}"
        else raise ExtractError, "#{where}: expected #{type.name}, got #{value.inspect}"
        end
      end

      # lines cut into blocks: a String alone, or a fact with the facts
      # that follow it inside its block.
      def blocks(lines, schema)
        lines.each_with_object([]) do |line, all|
          head = all.last&.first
          if line.is_a?(Fact) && head.is_a?(Fact) && inside?(line, head, schema)
            all.last << line
          else
            all << [line]
          end
        end
      end

      # Whether fact goes in the block head heads: head's first column is
      # id, fact's first value is that id, and fact is no entity (its first
      # column is not id) but one of head's.
      def inside?(fact, head, schema) =
        entity?(head, schema) && !entity?(fact, schema) &&
        fact.values[schema.fetch(fact.relation, {}).keys.first] == head.values[:id]

      def entity?(fact, schema) = schema.fetch(fact.relation, {}).keys.first == :id

      def format_block(block, schema, syntax:)
        case block
        in [String => text] then [text]
        in [Fact => fact] then layout(fact.relation, arguments(fact, schema, syntax:), close: ".")
        in [Fact => head, *inner]
          [*layout(head.relation, arguments(head, schema, syntax:), close: " {"),
           *inner.flat_map do
             layout(_1.relation, arguments(_1, schema, syntax:).drop(1), close: ".", indent: "  ",
                                                                         no_arguments: syntax.no_arguments)
           end,
           "}"]
        end
      end

      # A fact's arguments as "column: value", in the schema's column order.
      def arguments(fact, schema, syntax:)
        columns = schema.fetch(fact.relation) { raise ExtractError, "no relation #{fact.relation} in the schema" }
        unless fact.values.keys.sort == columns.keys.sort
          raise ExtractError, "#{fact.relation} has columns #{columns.keys.join(', ')}, " \
                              "the fact gives #{fact.values.keys.join(', ')}"
        end

        columns.map { |column, type| "#{column}: #{format_value(fact.values.fetch(column), type, "#{fact.relation}.#{column}", syntax:)}" }
      end

      # A fact's lines: one when it fits in WIDTH columns; else its
      # arguments filled into lines, each line after the first indented
      # four columns more than the fact. A fact without arguments is its
      # relation followed by no_arguments.
      def layout(relation, arguments, close:, indent: "", no_arguments: "")
        one = "#{indent}#{relation}#{arguments.empty? ? no_arguments : "(#{arguments.join(', ')})"}#{close}"
        return [one] if one.size <= WIDTH || arguments.empty?

        endings = [*Array.new(arguments.size - 1, ","), ")#{close}"]
        arguments.zip(endings).each_with_object(["#{indent}#{relation}("]) do |(argument, ending), lines|
          fill(lines, "#{argument}#{ending}", "#{indent}    ")
        end
      end

      # Adds text, an argument and its ending, to lines: on the last line
      # when it fits there and that line does not end a cut string, else on
      # a line of its own. A string argument too long for a line of its own
      # is cut into adjacent literals, the first on the opener's line when
      # it is the first argument, each later one on a line indented two
      # columns more.
      def fill(lines, text, indent)
        opener = lines.last.end_with?("(")
        after_cut = lines.last.start_with?("#{indent}  \"")
        joined = opener ? "#{lines.last}#{text}" : "#{lines.last} #{text}"
        return lines[-1] = joined if joined.size <= WIDTH && !after_cut

        literal = /\A(?<column>\w+: )"(?<body>.*)"(?<ending>[^"]*)\z/.match(text)
        return lines << "#{indent}#{text}" if !literal || "#{indent}#{text}".size <= WIDTH

        start = opener ? lines.pop : indent
        first = "#{start}#{literal[:column]}"
        rest = "#{indent}  "
        units = literal[:body].scan(/\\.|./)
        room = ->(prefix) { WIDTH - prefix.size - 2 - literal[:ending].size }
        chunks = [cut(units, room.call(first))]
        chunks << cut(units.drop(chunks.sum(&:size)), room.call(rest)) while chunks.sum(&:size) < units.size
        texts = chunks.map { %("#{_1.join}") }
        lines.push("#{first}#{texts.first}", *texts.drop(1).map { "#{rest}#{_1}" })
        lines[-1] += literal[:ending]
      end

      # The longest run of units from the start that fits in room columns,
      # ending after a space; a word longer than room is never cut, so it
      # runs on to the first space after it, or to the end.
      def cut(units, room)
        used = 0
        fits = units.take_while { (used += _1.size) <= room }
        return fits if fits.size == units.size

        space = fits.rindex(" ") || units.index(" ")
        space ? units.first(space + 1) : units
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

      private_class_method :extracted, :header, :section_lines, :comment_text, :blocks, :inside?,
                           :entity?, :format_block, :arguments, :layout, :fill, :cut, :integer,
                           :string, :symbol
    end
  end
end
