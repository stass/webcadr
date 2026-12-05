# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "facts"
require_relative "../fef"

module LM
  module Profile
    # The fef table as Strata facts, strata/fef.dl: the record
    # LM::Profile::Fef extracts, mapped to the relations of
    # strata/rules/fef.dl by
    # docs/profile-datalog.md section 2 ("Extracted tables") and written by
    # LM::Profile::Facts. Every key of every record is named by one mapping
    # below, as required or optional; a key none names fails the write, so
    # nothing is dropped in silence.
    #
    # Ids: a section's header is the source fef_<section>; element k of a
    # list under key J of a fact F is F_J<k>; a cited sub-object under key
    # J is F_J; derived_from and conflicts_with elements are F_from<k> and
    # F_conflict<k>. A conflict names a source by name and line only, so
    # its file is the one file where the table cites that name at that line.
    module FefFacts
      Archive = Data.define(:name, :sha256)

      # The sections in the extractor's order, each with its mapping.
      SECTIONS = {
        "header_words" => :code_list, "header_length" => :header_length, "header_fields" => :field_list,
        "header_word_fields" => :field_list, "accessors" => :accessors, "start_pc" => :start_pc,
        "instruction_fetch" => :instruction_fetch, "limit_pc" => :limit_pc, "argument_descriptor" => :field_list,
        "fast_argument_option" => :fast_argument_option, "adl_fields" => :field_list,
        **LM::Fef::ADL_CODE_LISTS.to_h { [_1, :code_list] },
        "adl_location" => :adl_location, "adl_entry_words" => :adl_entry_words, "adl_dispatch" => :adl_dispatch,
        "boxed_layout" => :boxed_layout, "fast_fef" => :fast_fef, "microcode_references" => :microcode_references
      }.freeze

      # The keys of a derived_from element that name its source, in the
      # order section 2 takes the first of, and the keys that annotate it.
      SOURCE_KINDS = %w[name list block dispatch label variable form].freeze
      MARK_KEYS = %w[status confirm derived_from conflicts_with].freeze

      module_function

      # The text of strata/fef.dl for document, the record as plain values,
      # with the columns schema gives, under the header about, in the
      # language syntax names (Facts.write).
      def write(document, schema:, about:, syntax:) =
        Mapping.new(document, format: { schema:, about:, syntax: }).call

      # One walk of one document: the facts in section order and the digest
      # of every file a citation names.
      class Mapping
        def initialize(document, format:)
          @document = document
          @format = format
          @files = {}
          # A conflict names its source by name and line only, so its file is
          # found here: the one file where the table cites that name at that
          # line ((name, line) => files, from every {name, citation} record).
          @lines = cited_names(document).group_by(&:first).transform_values { |all| all.map(&:last).uniq }
        end

        def call
          keys!(@document, %w[table archive] + SECTIONS.keys, [], "record")
          raise ExtractError, "fef: the record is the #{@document['table'].inspect} table" unless @document["table"] == "fef"

          archive = @document["archive"].then { Archive.new(name: _1.fetch("name"), sha256: _1.fetch("sha256")) }
          sections = SECTIONS.map do |key, mapping|
            Facts::Section.new(comment: key, facts: send(mapping, key, @document.fetch(key)))
          end
          Facts.write(table: "fef", archive:, files: @files, sections:, **@format)
        end

        private

        def fact(relation, **values) = Facts.fact(relation, **values)

        # Refuses a record missing a required key or holding a key neither
        # list names.
        def keys!(hash, required, optional, where)
          raise ExtractError, "fef: #{where} is not an object" unless hash.is_a?(Hash)

          missing = required - hash.keys
          extra = hash.keys - required - optional
          return if missing.empty? && extra.empty?

          problems = [("missing #{missing.join(', ')}" if missing.any?), ("unmapped #{extra.join(', ')}" if extra.any?)]
          raise ExtractError, "fef: #{where}: #{problems.compact.join('; ')}"
        end

        def cite(id, citation)
          keys!(citation, %w[file line sha256], [], "#{id} citation")
          file, sha256 = citation.values_at("file", "sha256")
          @files.merge!(file => sha256) { |_, a, b| a == b ? a : raise(ExtractError, "fef: #{file} has two digests") }
          Facts.cite(id, citation)
        end

        def element(id, key, index) = Facts.id(id, "#{key}#{index}")

        # The marks a record carries. rule is a mark only on a record with a
        # status (a derivation); on one without (instruction_fetch,
        # limit_pc) it is the reader's rule, a column of the record's own
        # relation, which its mapping writes.
        def marks(id, record)
          [*(record["status"] && [fact("status", fact: id, status: symbol(record["status"], "#{id}.status"))]),
           *(record["status"] && record["rule"] && [fact("rule", fact: id, text: record["rule"])]),
           *(record["confirm"] && [fact("confirm", fact: id, text: record["confirm"])]),
           *Array(record["derived_from"]).each_with_index.flat_map { from_element(id, _1, _2) },
           *Array(record["conflicts_with"]).each_with_index.flat_map { conflict(id, _1, _2) }]
        end

        def from_element(owner, from, index)
          id = element(owner, "from", index)
          kind = SOURCE_KINDS.find { from.key?(_1) } || raise(ExtractError, "fef: #{id} names no source")
          keys!(from, [kind, "citation"], SOURCE_KINDS + %w[role syntaxes] - [kind], id.to_s)
          [fact("source", id:, kind: kind.to_sym, name: from.fetch(kind)), cite(id, from.fetch("citation")),
           fact("derived_from", fact: owner, source: id),
           *annotations(id, from.except(kind, "citation"))]
        end

        def annotations(id, keys)
          keys.flat_map do |key, value|
            case [key, value]
            in ["label", String] then [fact("fef_source_label", source: id, label: value)]
            in ["role", String] then [fact("fef_source_role", source: id, role: value)]
            in ["syntaxes", [_, *]]
              value.each_with_index.map { fact("fef_source_syntax", source: id, ordinal: _2, syntax: _1) }
            else raise ExtractError, "fef: #{id}: #{key} is no annotation of a source"
            end
          end
        end

        # A conflict {name, line[, options]}: the source the table cites by
        # that name at that line.
        def conflict(owner, other, index)
          id = element(owner, "conflict", index)
          keys!(other, %w[name line], %w[options], id.to_s)
          name, line = other.values_at("name", "line")
          files = @lines.fetch([name, line], [])
          raise ExtractError, "fef: #{id}: the table cites #{name} at line #{line} in #{files.size} files" unless files.one?

          raise ExtractError, "fef: #{id}: options is not a non-empty list" if other.key?("options") && !(other["options"] in [_, *])

          [fact("source", id:, kind: :name, name:), Facts.fact("cite_line", fact: id, file: files.first, line:),
           fact("conflicts_with", fact: owner, other: id),
           *Array(other["options"]).each_with_index.map { fact("fef_conflict_option", source: id, ordinal: _2, option: _1) }]
        end

        # Every (name, line) a record cites, with its file.
        def cited_names(value)
          case value
          in Hash
            own = value["citation"].is_a?(Hash) && value["name"].is_a?(String) ? [cited_name(value)] : []
            own + value.values.flat_map { cited_names(_1) }
          in Array then value.flat_map { cited_names(_1) }
          else []
          end
        end

        def cited_name(record) = [[record["name"], record.dig("citation", "line")], record.dig("citation", "file")]

        def header(id, section, kind)
          [fact("source", id:, kind:, name: section.fetch(kind.to_s)), cite(id, section.fetch("citation"))]
        end

        # An enumeration: ASSIGN-VALUES codes, each with its value in place.
        def code_list(key, section)
          id = :"fef_#{key}"
          keys!(section, %w[list citation assignment entries], %w[field] + MARK_KEYS, key)
          assignment = section.fetch("assignment")
          keys!(assignment, %w[shift init delta citation], [], "#{key}.assignment")
          assigned = Facts.id(id, "assignment")
          [*header(id, section, :list),
           *(section["field"] && [fact("fef_list_field", section: id, field: section["field"])]),
           fact("fef_assignment", id: assigned, section: id, **assignment.slice("shift", "init", "delta").transform_keys(&:to_sym)),
           cite(assigned, assignment.fetch("citation")),
           *section.fetch("entries").each_with_index.flat_map { code_entry(id, _1, _2) },
           *marks(id, section)]
        end

        def code_entry(section, entry, index)
          id = element(section, "entries", index)
          keys!(entry, %w[name code value citation], [], id.to_s)
          [fact("fef_code", id:, section:, ordinal: index, name: entry["name"], code: entry["code"], value: entry["value"]),
           cite(id, entry.fetch("citation"))]
        end

        # An alternating list of constants: byte specifiers and masks.
        def field_list(key, section)
          id = :"fef_#{key}"
          keys!(section, %w[list citation entries], [], key)
          [*header(id, section, :list), *constants(id, section.fetch("entries"), prefix: id)]
        end

        def constants(list, entries, prefix:, key: "entries") =
          entries.each_with_index.flat_map do |entry, index|
            id = element(prefix, key, index)
            keys!(entry, %w[name value citation], %w[position size mask_of] + MARK_KEYS, id.to_s)
            [fact("fef_constant", id:, list:, ordinal: index, name: entry["name"], value: entry["value"]),
             *byte(:fef_byte, :constant, id, entry),
             *(entry["mask_of"] && [fact("fef_mask_of", constant: id, field: entry["mask_of"])]),
             cite(id, entry.fetch("citation")), *marks(id, entry)]
          end

        # position and size together, or neither.
        def byte(relation, column, id, entry)
          return [] unless entry.key?("position") || entry.key?("size")

          [fact(relation.to_s, column => id, position: entry.fetch("position"), size: entry.fetch("size"))]
        end

        def accessors(key, section)
          keys!(section, %w[form entries], [], key)
          [fact("fef_accessor_form", form: section["form"]),
           *section.fetch("entries").each_with_index.flat_map do |entry, index|
             id = element(:fef_accessors, "entries", index)
             keys!(entry, %w[name word word_name field citation], %w[position size status confirm], id.to_s)
             [fact("fef_accessor", id:, ordinal: index, **slice(entry, "name", "word", "word_name", "field")),
              *byte(:fef_accessor_byte, :accessor, id, entry), cite(id, entry.fetch("citation")), *marks(id, entry)]
           end]
        end

        def slice(hash, *keys) = keys.to_h { [_1.to_sym, hash.fetch(_1)] }

        def header_length(key, record)
          id = :fef_header_length
          keys!(record, %w[status names words rule derived_from confirm], [], key)
          [fact("fef_header_length", id:, words: record["words"]),
           *record.fetch("names").each_with_index.map { fact("fef_header_length_name", header_length: id, ordinal: _2, name: _1) },
           *marks(id, record)]
        end

        def start_pc(key, record)
          columns = %w[word word_name field position size in_words_field]
          keys!(record, %w[status rule derived_from confirm] + columns, [], key)
          [fact("fef_start_pc", id: :fef_start_pc, **slice(record, *columns)), *marks(:fef_start_pc, record)]
        end

        def instruction_fetch(key, record)
          id = :fef_instruction_fetch
          keys!(record, %w[function halfwords_per_word even_pc odd_pc rule citation], [], key)
          [fact("fef_instruction_fetch", id:, **slice(record, "function", "halfwords_per_word", "rule")),
           *%w[even_pc odd_pc].map do |half|
             keys!(record[half], %w[name position size], [], "#{key}.#{half}")
             fact("fef_fetch_half", fetch: id, half: half.to_sym, **slice(record[half], "name", "position", "size"))
           end,
           cite(id, record.fetch("citation"))]
        end

        def limit_pc(key, record)
          id = :fef_limit_pc
          keys!(record, %w[function length halfwords_per_word rule citation], [], key)
          length = record.fetch("length")
          keys!(length, %w[name word word_name field], [], "#{key}.length")
          [fact("fef_limit_pc", id:, **slice(record, "function", "halfwords_per_word", "rule")),
           fact("fef_limit_length", limit: id, **slice(length, "name", "word", "word_name", "field")),
           cite(id, record.fetch("citation"))]
        end

        def fast_argument_option(key, record)
          id = :fef_fast_argument_option
          columns = %w[word word_name format flag]
          keys!(record, %w[status rule derived_from confirm] + columns, [], key)
          [fact("fef_fast_option", id:, **slice(record, *columns)), *marks(id, record)]
        end

        def adl_location(key, record)
          id = :fef_adl_location
          keys!(record, %w[status word_name origin length rule derived_from confirm], [], key)
          keys!(record["origin"], %w[name position size unit from], [], "#{key}.origin")
          keys!(record["length"], %w[name position size unit], [], "#{key}.length")
          [fact("fef_adl_location", id:, word_name: record["word_name"]),
           *%w[origin length].map do |bound|
             fact("fef_adl_bound", location: id, bound: bound.to_sym, **slice(record[bound], "name", "position", "size", "unit"))
           end,
           fact("fef_adl_origin_from", location: id, from: record.dig("origin", "from")),
           *marks(id, record)]
        end

        def adl_entry_words(key, record)
          id = :fef_adl_entry_words
          keys!(record, %w[status order name_word init_word rule derived_from confirm], %w[conflicts_with], key)
          [fact("fef_adl_entry_words", id:),
           *record.fetch("order").each_with_index.map { fact("fef_entry_order", entry_words: id, ordinal: _2, word: _1) },
           *name_word(id, record.fetch("name_word")), *init_word(id, record.fetch("init_word")), *marks(id, record)]
        end

        # The name word is a fact of its own: its derived_from cites the
        # walkers that read it.
        def name_word(owner, record)
          id = Facts.id(owner, "name_word")
          keys!(record, %w[field code value_name compiler_mentions derived_from], [], id.to_s)
          [fact("fef_name_word", id:, entry_words: owner, **slice(record, "field", "code", "value_name")),
           *record.fetch("compiler_mentions").each_with_index.flat_map do |citation, index|
             mention = element(id, "compiler_mentions", index)
             [fact("fef_compiler_mention", id: mention, name_word: id, ordinal: index), cite(mention, citation)]
           end,
           *marks(id, record)]
        end

        def init_word(owner, record)
          keys!(record, %w[field syntax_field syntaxes options], [], "#{owner}.init_word")
          prefix = Facts.id(owner, "init_word")
          [fact("fef_init_word", entry_words: owner, **slice(record, "field", "syntax_field")),
           *record.fetch("syntaxes").each_with_index.flat_map do |syntax, index|
             id = element(prefix, "syntaxes", index)
             keys!(syntax, %w[name code citation], [], id.to_s)
             [fact("fef_init_syntax", id:, entry_words: owner, ordinal: index, **slice(syntax, "name", "code")),
              cite(id, syntax.fetch("citation"))]
           end,
           *record.fetch("options").each_with_index.flat_map do |option, index|
             keys!(option, %w[name code], %w[holds], "#{prefix}.options#{index}")
             [fact("fef_init_option", entry_words: owner, ordinal: index, **slice(option, "name", "code")),
              *(option["holds"] && [fact("fef_init_option_holds", entry_words: owner, ordinal: index, holds: option["holds"])])]
           end]
        end

        # A header-less section with a mark: a fact, evidenced by its tables.
        def adl_dispatch(key, record)
          id = :fef_adl_dispatch
          keys!(record, %w[flags tables confirm], [], key)
          [fact("fef_adl_dispatch", id:),
           *record.fetch("flags").each_with_index.map { fact("fef_dispatch_flag", adl_dispatch: id, ordinal: _2, flag: _1) },
           *record.fetch("tables").each_with_index.flat_map { dispatch_table(id, _1, _2) },
           *marks(id, record)]
        end

        def dispatch_table(owner, table, index)
          id = element(owner, "tables", index)
          keys!(table, %w[dispatch field when bits default citation dispatched_at entries], MARK_KEYS, id.to_s)
          [*header(id, table, :dispatch),
           fact("fef_dispatch_table", table: id, adl_dispatch: owner, ordinal: index, **slice(table, "field", "when", "bits")),
           *table.fetch("default").each_with_index.map { fact("fef_dispatch_default", table: id, ordinal: _2, flag: _1) },
           *table.fetch("dispatched_at").each_with_index.flat_map do |at, k|
             at_id = element(id, "dispatched_at", k)
             keys!(at, %w[label citation], [], at_id.to_s)
             [*header(at_id, at, :label), fact("fef_dispatched_at", table: id, ordinal: k, at: at_id)]
           end,
           *table.fetch("entries").each_with_index.flat_map { dispatch_entry(id, _1, _2) },
           *marks(id, table)]
        end

        def dispatch_entry(table, entry, index)
          id = element(table, "entries", index)
          keys!(entry, %w[value value_name handler flags citation], [], id.to_s)
          [fact("fef_dispatch_entry", id:, table:, ordinal: index, **slice(entry, "value", "handler")),
           *(entry["value_name"] && [fact("fef_dispatch_value_name", entry: id, name: entry["value_name"])]),
           *entry.fetch("flags").each_with_index.map { fact("fef_dispatch_entry_flag", entry: id, ordinal: _2, flag: _1) },
           cite(id, entry.fetch("citation"))]
        end

        def boxed_layout(key, record)
          id = :fef_boxed_layout
          keys!(record, %w[status function derived_from rule parts confirm], [], key)
          [fact("fef_boxed_layout", id:, function: record["function"]),
           *record.fetch("parts").each_with_index.flat_map do |part, index|
             part_id = element(id, "parts", index)
             keys!(part, %w[pseudo_op part contents conditional citation], %w[words], part_id.to_s)
             [fact("fef_boxed_part", id: part_id, ordinal: index, **slice(part, "pseudo_op", "part", "contents"),
                                     conditional: boolean(part.fetch("conditional"), part_id)),
              *(part["words"] && [fact("fef_boxed_part_words", part: part_id, words: part["words"])]),
              cite(part_id, part.fetch("citation"))]
           end,
           *marks(id, record)]
        end

        # A project symbol the record spells as a string (a status, a use).
        def symbol(value, where)
          return value.to_sym if value.is_a?(String)

          raise ExtractError, "fef: #{where} is #{value.inspect}, not a string"
        end

        def boolean(value, where)
          return value.to_s.to_sym if [true, false].include?(value)

          raise ExtractError, "fef: #{where}: conditional is #{value.inspect}, not a boolean"
        end

        # fast_fef names no derived_from: it derives from its cited parts,
        # the ids Fef::FAST_FEF_PARTS gives them (which the loader reads back).
        def fast_fef(key, record)
          id = :fef_fast_fef
          keys!(record, %w[status use field rule confirm] + LM::Fef::FAST_FEF_PARTS, [], key)
          [fact("fef_fast_fef", id:, use: symbol(record["use"], "#{key}.use"), field: record["field"]),
           *fast_types(id, record.fetch("types")),
           *constants(id, record.fetch("fields"), prefix: id, key: "fields"),
           *record.fetch("header_type_dispatches").each_with_index.flat_map { header_dispatch(id, _1, _2) },
           *references(:call_microcode_header_type_reads, record.fetch("call_microcode_header_type_reads"), owner: id),
           *record.fetch("compiler_header_types").each_with_index.flat_map do |type, index|
             type_id = element(id, "compiler_header_types", index)
             keys!(type, %w[name citation], [], type_id.to_s)
             [*header(type_id, type, :name), fact("fef_compiler_header_type", fast_fef: id, ordinal: index, type: type_id)]
           end,
           *marks(id, record),
           *LM::Fef::FAST_FEF_PARTS.flat_map do |part|
             record.fetch(part).each_index.map { fact("derived_from", fact: id, source: element(id, part, _1)) }
           end]
        end

        def fast_types(owner, types) =
          types.each_with_index.flat_map do |type, index|
            id = element(owner, "types", index)
            keys!(type, %w[name code citation], [], id.to_s)
            [fact("fef_fast_type", id:, ordinal: index, **slice(type, "name", "code")), cite(id, type.fetch("citation"))]
          end

        def header_dispatch(owner, table, index)
          id = element(owner, "header_type_dispatches", index)
          keys!(table, %w[dispatch citation dispatched_at entries], [], id.to_s)
          at = Facts.id(id, "dispatched_at")
          [*header(id, table, :dispatch), fact("fef_header_dispatch", table: id, ordinal: index),
           fact("fef_header_dispatched_at", id: at, table: id), cite(at, table.fetch("dispatched_at")),
           *table.fetch("entries").each_with_index.flat_map do |entry, k|
             entry_id = element(id, "entries", k)
             keys!(entry, %w[value entry citation], [], entry_id.to_s)
             [fact("fef_header_dispatch_entry", id: entry_id, table: id, ordinal: k, value: entry["value"]),
              *entry.fetch("entry").each_with_index.map { fact("fef_header_dispatch_item", entry: entry_id, ordinal: _2, item: _1) },
              cite(entry_id, entry.fetch("citation"))]
           end]
        end

        def microcode_references(key, section)
          keys!(section, %w[entries], [], key)
          references(:microcode_references, section.fetch("entries"), owner: :fef_microcode_references, key: "entries")
        end

        # References {name, label, citation}; a null label (a reference
        # before the file's first label) is a missing label row.
        def references(list, entries, owner:, key: list.to_s) =
          entries.each_with_index.flat_map do |entry, index|
            id = element(owner, key, index)
            keys!(entry, %w[name label citation], [], id.to_s)
            [fact("fef_reference", id:, list:, ordinal: index, name: entry["name"]),
             *(entry["label"] && [fact("fef_reference_label", reference: id, label: entry["label"])]),
             cite(id, entry.fetch("citation"))]
          end
      end
    end
  end
end
