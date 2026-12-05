# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"
require_relative "profile/facts"

module LM
  # The FEF table, read with the vendored Strata from the facts
  # profiles/100/strata/fef.dl, which profiles/100/extract writes, and the
  # documents its archive is checked against, strata/documents.dl.
  # strata/rules/metadata.dl, extracted.dl and fef.dl check them: the
  # citations and marks and the table's structure (header word indexes,
  # byte specifiers and their masks, codes in place, the accessors, start
  # and limit PC, the ADL location, entry words and dispatches, the boxed
  # layout and the fast-FEF evidence), so the readers take the table as
  # checked. A table with findings raises Strata::Rejected, which carries
  # them. Strata reads the files with its own parser and never evaluates
  # their text as Ruby. The rows reach the reader as each row's to_h, so
  # no column is listed here: the declarations of strata/rules/fef.dl are
  # the table's one list of columns, and the extractor writes the facts by
  # them (StrataTable.schema).
  #
  # The model's table is the table as one nested Hash with String keys:
  # the record the extractor (LM::Profile::Fef) builds from the release and
  # LM::Profile::FefFacts writes as the facts. tools/gen-fef-layout and
  # tools/gen-address-layout read it whole, citations and marks included
  # (a section's heading names its list and citation, an entry's comment
  # its status and confirm), and LM::Objects reads the header words. Each
  # list comes back in its ordinal order. metadata holds the exported
  # metadata relations, as every loaded table's model does.
  #
  # Callers build a model through load or build: Model and Reader are
  # private and Model has no public with. A model is deeply frozen, so no
  # reader changes the table the rules checked.
  module Fef
    Model = Data.define(:table, :metadata) do
      private :with

      # A fresh, unfrozen copy of the table with Symbol keys, the shape the
      # C generators read (LM::Gen::FefLayout, LM::Gen::AddressLayout).
      def symbolized_table = symbolized(table)

      private def symbolized(value)
        case value
        when Hash then value.to_h { |key, inner| [key.to_sym, symbolized(inner)] }
        when Array then value.map { symbolized(_1) }
        when String then value.dup
        else value
        end
      end
    end
    private_constant :Model

    # The ADL fields' enumerations, in the extractor's order.
    ADL_CODE_LISTS = %w[adl_name_present adl_specialness adl_functional adl_data_types adl_quote_status
                        adl_arg_syntax adl_init_options].freeze
    # The keys of fast_fef whose cited elements it derives from, naming
    # no derived_from of its own (docs/profile-datalog.md section 2).
    FAST_FEF_PARTS = %w[types fields header_type_dispatches call_microcode_header_type_reads
                        compiler_header_types].freeze
    # The alternating lists of constants.
    FIELD_LISTS = %w[header_fields header_word_fields argument_descriptor adl_fields].freeze

    # The header of strata/fef.dl.
    ABOUT = ["The fef table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/fef.dl, extracted.dl and metadata.dl",
             "say what must hold of these facts; docs/profile-datalog.md is the design."].freeze

    module_function

    def rules(profile_dir) = %w[metadata.dl extracted.dl fef.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl fef.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a test passes an edited database.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    # The model of a checked table. The reader takes every relation as a
    # list of rows by column, keyed by the relation's name.
    def build(model)
      StrataTable.check_ids_are_facts(model)
      relations = model.program.relations.keys.to_h { [_1.to_s, model.rows(_1).map(&:to_h)] }
      Ractor.make_shareable(
        Model.new(table: Reader.new(relations).table,
                  metadata: Profile::Facts::METADATA.keys.to_h { [_1, relations.fetch(_1)] })
      )
    end

    # Rebuilds the table's Hash from the checked relations. Every lookup
    # is by id or owner; the rules guarantee each row a lookup needs.
    class Reader
      def initialize(relations)
        @relations = relations
        @digests = rows("cited_file").to_h { [_1[:file], _1[:sha256]] }
        @citations = rows("cite_line").group_by { _1[:fact] }
        @sources = by("source", :id)
        @marks = %w[status rule confirm].to_h { |name| [name, rows(name).to_h { [_1[:fact], _1.values.last] }] }
        @derived = rows("derived_from").group_by { _1[:fact] }.transform_values { |all| all.map { _1[:source] } }
        @conflicts = rows("conflicts_with").group_by { _1[:fact] }.transform_values { |all| all.map { _1[:other] } }
      end

      def table = {
        "table" => "fef", "archive" => strings(one("archive")),
        "header_words" => code_list(:fef_header_words),
        "header_length" => header_length,
        **FIELD_LISTS.first(2).to_h { [_1, field_list(_1)] },
        "accessors" => accessors,
        "start_pc" => start_pc,
        "instruction_fetch" => instruction_fetch,
        "limit_pc" => limit_pc,
        "argument_descriptor" => field_list("argument_descriptor"),
        "fast_argument_option" => fast_argument_option,
        "adl_fields" => field_list("adl_fields"),
        **ADL_CODE_LISTS.to_h { [_1, code_list(:"fef_#{_1}")] },
        "adl_location" => adl_location,
        "adl_entry_words" => adl_entry_words,
        "adl_dispatch" => adl_dispatch,
        "boxed_layout" => boxed_layout,
        "fast_fef" => fast_fef,
        "microcode_references" => { "entries" => references(:microcode_references) }
      }

      private

      def rows(name) = @relations.fetch(name)
      def by(name, key) = rows(name).to_h { [_1.fetch(key), _1] }
      def where(name, column, value) = rows(name).select { _1[column] == value }.sort_by { _1[:ordinal].to_i }
      def find(name, column, value) = where(name, column, value).first

      def one(name)
        found = rows(name)
        raise Error, "fef: #{name} holds #{found.size} rows, not one" unless found.one?

        found.first
      end

      def citation(id)
        found = @citations.fetch(id, [])
        raise Error, "fef: #{id} has #{found.size} citations, not one" unless found.one?

        cited(found.first)
      end

      def cited(row) = { "file" => row[:file], "line" => row[:line], "sha256" => @digests.fetch(row[:file]) }

      def strings(hash) = hash.to_h { |key, value| [key.to_s, value.is_a?(Symbol) ? value.to_s : value] }

      # The values of row but those named, with String keys.
      def data(row, *dropped) = strings(row.except(:id, :ordinal, *dropped))

      def cited_data(row, *dropped) = data(row, *dropped).merge("citation" => citation(row[:id]))

      # A record's marks: status, rule (a derivation's), confirm, and the
      # derived_from and conflicts_with elements it states, in order. Its
      # other derived_from rows must be exactly its parts.
      def marks(id)
        status, rule, confirm = %w[status rule confirm].map { @marks.fetch(_1)[id] }
        named = elements(@derived, id, "from")
        unless (@derived.fetch(id, []) - named).sort == parts(id).sort
          raise Error, "fef: #{id} derives from other than its derived_from elements and parts"
        end

        from = named.map { from_element(_1) }
        conflicts = elements(@conflicts, id, "conflict").map { conflict(_1) }
        { **(status ? { "status" => status.to_s } : {}), **(rule ? { "rule" => rule } : {}),
          **(confirm ? { "confirm" => confirm } : {}), **(from.empty? ? {} : { "derived_from" => from }),
          **(conflicts.empty? ? {} : { "conflicts_with" => conflicts }) }
      end

      # The ids of id's elements under key, in order (id_key<k>); a
      # derivation from the record's own parts is not one.
      def elements(joined, id, key)
        pattern = /\A#{Regexp.escape(id.to_s)}_#{key}(\d+)\z/
        joined.fetch(id, []).filter_map { [_1, Integer(_1.to_s[pattern, 1], 10)] if _1.to_s.match?(pattern) }
              .sort_by(&:last).map(&:first)
      end

      # The cited parts a record derives from without naming them: fast_fef's
      # (FAST_FEF_PARTS), found through the relations that hold them.
      def parts(id)
        return [] unless id == :fef_fast_fef

        [*rows("fef_fast_type").map { _1[:id] }, *where("fef_constant", :list, id).map { _1[:id] },
         *rows("fef_header_dispatch").map { _1[:table] },
         *where("fef_reference", :list, :call_microcode_header_type_reads).map { _1[:id] },
         *rows("fef_compiler_header_type").map { _1[:type] }]
      end

      def from_element(id)
        source = @sources.fetch(id)
        label = find("fef_source_label", :source, id)
        role = find("fef_source_role", :source, id)
        syntaxes = where("fef_source_syntax", :source, id).map { _1[:syntax] }
        { source[:kind].to_s => source[:name], **(label ? { "label" => label[:label] } : {}),
          **(role ? { "role" => role[:role] } : {}), **(syntaxes.empty? ? {} : { "syntaxes" => syntaxes }),
          "citation" => citation(id) }
      end

      def conflict(id)
        options = where("fef_conflict_option", :source, id).map { _1[:option] }
        { "name" => @sources.fetch(id)[:name], **(options.empty? ? {} : { "options" => options }),
          "line" => @citations.fetch(id).first[:line] }
      end

      def header(id)
        source = @sources.fetch(id)
        { source[:kind].to_s => source[:name], "citation" => citation(id) }
      end

      def code_list(id)
        field = find("fef_list_field", :section, id)
        assignment = find("fef_assignment", :section, id)
        { **header(id), **(field ? { "field" => field[:field] } : {}),
          "assignment" => cited_data(assignment, :section),
          "entries" => where("fef_code", :section, id).map { cited_data(_1, :section) },
          **marks(id) }
      end

      def field_list(key)
        id = :"fef_#{key}"
        { **header(id), "entries" => constants(id) }
      end

      def constants(list) =
        where("fef_constant", :list, list).map do |row|
          byte = find("fef_byte", :constant, row[:id])
          mask = find("fef_mask_of", :constant, row[:id])
          { **cited_data(row, :list), **(byte ? data(byte, :constant) : {}),
            **(mask ? { "mask_of" => mask[:field] } : {}), **marks(row[:id]) }
        end

      def accessors = {
        "form" => one("fef_accessor_form")[:form],
        "entries" => rows("fef_accessor").sort_by { _1[:ordinal] }.map do |row|
          byte = find("fef_accessor_byte", :accessor, row[:id])
          { **cited_data(row), **(byte ? data(byte, :accessor) : {}), **marks(row[:id]) }
        end
      }

      def header_length
        row = one("fef_header_length")
        { "words" => row[:words], "names" => where("fef_header_length_name", :header_length, row[:id]).map { _1[:name] },
          **marks(row[:id]) }
      end

      def start_pc = one("fef_start_pc").then { { **data(_1), **marks(_1[:id]) } }

      def instruction_fetch
        row = one("fef_instruction_fetch")
        halves = where("fef_fetch_half", :fetch, row[:id]).to_h { [_1[:half].to_s, data(_1, :fetch, :half)] }
        { **cited_data(row), **halves }
      end

      def limit_pc
        row = one("fef_limit_pc")
        { **cited_data(row), "length" => data(find("fef_limit_length", :limit, row[:id]), :limit) }
      end

      def fast_argument_option = one("fef_fast_option").then { { **data(_1), **marks(_1[:id]) } }

      def adl_location
        row = one("fef_adl_location")
        bounds = where("fef_adl_bound", :location, row[:id]).to_h { [_1[:bound].to_s, data(_1, :location, :bound)] }
        bounds["origin"] = bounds.fetch("origin").merge("from" => find("fef_adl_origin_from", :location, row[:id])[:from])
        { **data(row), **bounds, **marks(row[:id]) }
      end

      def adl_entry_words
        id = one("fef_adl_entry_words")[:id]
        { "order" => where("fef_entry_order", :entry_words, id).map { _1[:word] },
          "name_word" => name_word(id), "init_word" => init_word(id), **marks(id) }
      end

      def name_word(owner)
        row = find("fef_name_word", :entry_words, owner)
        { **data(row, :entry_words),
          "compiler_mentions" => where("fef_compiler_mention", :name_word, row[:id]).map { citation(_1[:id]) },
          **marks(row[:id]) }
      end

      def init_word(owner)
        holds = where("fef_init_option_holds", :entry_words, owner).to_h { [_1[:ordinal], _1[:holds]] }
        { **data(find("fef_init_word", :entry_words, owner), :entry_words),
          "syntaxes" => where("fef_init_syntax", :entry_words, owner).map { cited_data(_1, :entry_words) },
          "options" => where("fef_init_option", :entry_words, owner).map do |row|
            { **data(row, :entry_words), **(holds.key?(row[:ordinal]) ? { "holds" => holds[row[:ordinal]] } : {}) }
          end }
      end

      def adl_dispatch
        id = one("fef_adl_dispatch")[:id]
        { "flags" => where("fef_dispatch_flag", :adl_dispatch, id).map { _1[:flag] },
          "tables" => where("fef_dispatch_table", :adl_dispatch, id).map { dispatch_table(_1) }, **marks(id) }
      end

      def dispatch_table(row)
        id = row[:table]
        { **header(id), **data(row, :table, :adl_dispatch),
          "default" => where("fef_dispatch_default", :table, id).map { _1[:flag] },
          "dispatched_at" => where("fef_dispatched_at", :table, id).map { header(_1[:at]) },
          "entries" => where("fef_dispatch_entry", :table, id).map { dispatch_entry(_1) }, **marks(id) }
      end

      def dispatch_entry(row)
        { **cited_data(row, :table), "value_name" => find("fef_dispatch_value_name", :entry, row[:id])&.dig(:name),
          "flags" => where("fef_dispatch_entry_flag", :entry, row[:id]).map { _1[:flag] } }
      end

      def boxed_layout
        row = one("fef_boxed_layout")
        parts = rows("fef_boxed_part").sort_by { _1[:ordinal] }.map do |part|
          words = find("fef_boxed_part_words", :part, part[:id])
          { **cited_data(part), "conditional" => part[:conditional] == :true, **(words ? { "words" => words[:words] } : {}) }
        end
        { **data(row), "parts" => parts, **marks(row[:id]) }
      end

      def fast_fef
        row = one("fef_fast_fef")
        id = row[:id]
        { **data(row),
          "types" => rows("fef_fast_type").sort_by { _1[:ordinal] }.map { cited_data(_1) },
          "fields" => constants(id),
          "header_type_dispatches" => header_dispatches,
          "call_microcode_header_type_reads" => references(:call_microcode_header_type_reads),
          "compiler_header_types" => rows("fef_compiler_header_type").sort_by { _1[:ordinal] }.map { header(_1[:type]) },
          **marks(id) }
      end

      def header_dispatches =
        rows("fef_header_dispatch").sort_by { _1[:ordinal] }.map do |row|
          id = row[:table]
          { **header(id), "dispatched_at" => citation(find("fef_header_dispatched_at", :table, id)[:id]),
            "entries" => where("fef_header_dispatch_entry", :table, id).map do |entry|
              { **cited_data(entry, :table),
                "entry" => where("fef_header_dispatch_item", :entry, entry[:id]).map { _1[:item] } }
            end }
        end

      def references(list) =
        where("fef_reference", :list, list).map do |row|
          { **cited_data(row, :list), "label" => find("fef_reference_label", :reference, row[:id])&.dig(:label) }
        end
    end
    private_constant :Reader
  end
end
