# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"
require_relative "profile/facts"

module LM
  # The objects table, read with the vendored Strata from the facts
  # profiles/100/strata/objects.dl, which profiles/100/extract writes, and
  # the documents its archive is checked against, strata/documents.dl.
  # strata/rules/metadata.dl, extracted.dl and objects.dl check them: the
  # citations and marks and the table's structure (the region-list fields,
  # each size dispatch's dense entries and the size kind every entry
  # reaches, the values each kind needs, the symbol's words and cells, the
  # string packing, the number fields), so the readers take the table as
  # checked. A table with findings raises Strata::Rejected, which carries
  # them. Strata reads the files with its own parser and never evaluates
  # their text as Ruby. The rows reach the reader as each row's to_h, so
  # no column is listed here: the declarations of strata/rules/objects.dl
  # are the table's one list of columns, and the extractor writes the
  # facts by them (StrataTable.schema).
  #
  # The model's table is the table as one String-keyed Hash, the shape of
  # the record the extractor (LM::Profile::Objects) reads from the release
  # and LM::Profile::ObjectsFacts writes as the facts:
  # tools/gen-objects-table (LM::Gen::ObjectsTable) and LM::Objects::Layout
  # (tools/object-walk) read the dispatches, sizes and values by key, so
  # the loader rebuilds that shape, citations included, rather than a model
  # of each section that both readers would have to be rewritten for.
  # dispatches and kinds are the rules' closed vocabularies, so the readers
  # keep no lists of their own: the size dispatches in the table's order,
  # and the size kinds in the order of the header's lm_obj_kind_t.
  # metadata holds the exported metadata relations.
  #
  # The tree builds a model only through load: Model is private and has
  # no public with, so no caller names a table of its own. A loaded model
  # is deeply frozen, so no reader changes the table the rules checked.
  #
  # Named ObjectsTable since LM::Objects is the object walker that reads
  # this table.
  module ObjectsTable
    Model = Data.define(:table, :dispatches, :kinds, :metadata) do
      private :with
    end
    private_constant :Model

    # The header of strata/objects.dl.
    ABOUT = ["The objects table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/objects.dl, extracted.dl and metadata.dl",
             "say what must hold of these facts; docs/profile-datalog.md is the design."].freeze

    # A size entry's optional counts, each a relation of its own.
    SIZE_COUNTS = { "forward_words" => "objects_size_forward_words", "words" => "objects_size_words",
                    "boxed" => "objects_size_boxed", "unboxed" => "objects_size_unboxed",
                    "plus" => "objects_size_plus" }.freeze
    # A size entry's cited sub-objects: a word offset or a field.
    SIZE_PARTS = { "size_word" => "objects_word", "length_word" => "objects_word",
                   "pc_field" => "objects_field", "length_field" => "objects_field" }.freeze
    # region_lists' cited sub-objects.
    REGION_PARTS = { "area_table" => "objects_area_table", "thread_table" => "objects_area_table",
                     "end_bit" => "objects_field", "number" => "objects_field",
                     "fixed_areas" => "objects_fixed_areas" }.freeze

    # The columns of a cited record's relation that the record does not
    # hold as keys: the id and the ordinal, which the facts add.
    ADDED = %i[id ordinal].freeze

    module_function

    def rules(profile_dir) =
      %w[metadata.dl extracted.dl objects.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl objects.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a test passes an edited database.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    # The model of a checked Strata model: the reader takes every
    # relation's rows by name, each row as its to_h.
    def build(model)
      StrataTable.check_ids_are_facts(model)
      relations = model.program.relations.keys.to_h { [_1.to_s, model.rows(_1).map(&:to_h)] }
      dispatches = names(relations.fetch("objects_section"))
      Ractor.make_shareable(
        Model.new(table: Reader.new(relations, dispatches:).table, dispatches:,
                  kinds: names(relations.fetch("objects_kind")),
                  metadata: Profile::Facts::METADATA.keys.to_h { [_1, relations.fetch(_1)] })
      )
    end

    # The names of a vocabulary's rows, in ordinal order.
    def names(rows) = rows.sort_by { _1[:ordinal] }.map { _1[:name].to_s }.freeze
    private_class_method :names

    # Rebuilds the table's Hash from the checked relations. Every lookup is
    # by id or owner; the rules guarantee each row a lookup needs (one row
    # of each one-row relation, a part for every key, a citation for every
    # cited fact).
    class Reader
      def initialize(relations, dispatches:)
        @relations = relations
        @dispatches = dispatches
        @digests = rows("cited_file").to_h { [_1[:file], _1[:sha256]] }
        @citations = rows("cite_line").group_by { _1[:fact] }
        @sources = by("source", :id)
        @facts = Hash.new { |cache, name| cache[name] = by(name, :id) }
        @owned = Hash.new { |cache, (name, key)| cache[[name, key]] = rows(name).group_by { _1.fetch(key) } }
      end

      def table = {
        "table" => "objects", "archive" => one("archive").transform_keys(&:to_s),
        "region_lists" => region_lists,
        **@dispatches.to_h { [_1, dispatch(_1)] },
        "sizes" => sizes, "symbol" => symbol, "strings" => strings, "numbers" => numbers
      }

      private

      def rows(name) = @relations.fetch(name)
      def by(name, key) = rows(name).to_h { [_1.fetch(key), _1] }
      def ordered(list) = list.sort_by { _1[:ordinal] }
      # The rows of relation whose column key is owner.
      def owned(relation, key:, owner:) = @owned[[relation, key]].fetch(owner, [])
      # The column of the one row of relation keyed by owner, or nil.
      def column(relation, key:, owner:, name:) = owned(relation, key:, owner:).first&.fetch(name)
      def optional(key, value) = value.nil? ? {} : { key => value }

      def one(name)
        found = rows(name)
        raise Error, "objects: #{name} holds #{found.size} rows, not one" unless found.one?

        found.first
      end

      def citation(id)
        found = @citations.fetch(id, [])
        raise Error, "objects: #{id} has #{found.size} citations, not one" unless found.one?

        found.first.then { { "file" => _1[:file], "line" => _1[:line], "sha256" => @digests.fetch(_1[:file]) } }
      end

      # The cited record of fact id of relation, as the table holds it.
      def record(relation, id) =
        @facts[relation].fetch(id).except(*ADDED).transform_keys(&:to_s).merge("citation" => citation(id))

      # The records joins (rows with a key and a part) name, by key;
      # relations gives each key's relation.
      def parts(joins, relations) = joins.to_h { [_1[:key].to_s, record(relations.fetch(_1[:key].to_s), _1[:part])] }

      def region_lists = {
        **parts(rows("objects_region_part"), REGION_PARTS),
        "rule" => one("objects_region_lists")[:rule],
        "sites" => ordered(rows("objects_site")).map { site(_1[:source], role: _1[:role]) }
      }

      def site(source, role:) = {
        "role" => role, "label" => @sources.fetch(source)[:name],
        "symbols" => ordered(owned("objects_site_symbol", key: :source, owner: source)).map { _1[:symbol] },
        "citation" => citation(source)
      }

      def dispatch(section)
        head = rows("objects_dispatch").find { _1[:section].to_s == section }
        raise Error, "objects: no #{section} dispatch" unless head

        source = head[:source]
        entries = owned("objects_entry", key: :dispatch, owner: source).sort_by { _1[:value] }.map { entry(_1) }
        { "dispatch" => @sources.fetch(source)[:name], "bits" => head[:bits], "citation" => citation(source),
          "entries" => entries }
      end

      def entry(row)
        id = row[:id]
        {
          "value" => row[:value], "name" => column("objects_entry_name", key: :entry, owner: id, name: :name),
          "action" => row[:action].to_s,
          **optional("target", column("objects_entry_target", key: :entry, owner: id, name: :target)),
          **optional("executes_next", executes_next(row)),
          "citation" => citation(id),
          **array_counts(id)
        }
      end

      # Whether the instruction after the dispatch runs first: said of a
      # legal entry only, true when it has the row.
      def executes_next(row) =
        row[:action] == :illegal ? nil : owned("objects_executes_next", key: :entry, owner: row[:id]).any?

      def array_counts(id)
        array = owned("objects_array_entry", key: :entry, owner: id).first
        array ? { "words" => array[:words].to_s, "elements_per_q" => array[:elements_per_q] } : {}
      end

      def sizes
        { "confirm" => text("confirm", one("objects_sizes")[:id]),
          "entries" => ordered(rows("objects_size")).map { size(_1) } }
      end

      # A size entry from its row and the rows keyed by its id. For example
      #   objects_size(Z, 14, "D-SINFSH", bignum, "...").
      #   objects_size_target(Z, "SINF-BIG").
      #   objects_size_plus(Z, 1).                        (SIZE_COUNTS)
      #   objects_size_part(Z, length_field, Z_length_field).  (SIZE_PARTS)
      #   objects_field(Z_length_field, "...", P, S).  with its cite_line
      # give {"dispatch" => "D-SINFSH", "target" => "SINF-BIG",
      # "kind" => "bignum", "rule" => "...", "plus" => 1,
      # "length_field" => {"name", "position", "size", "citation"},
      # "citation" => Z's}.
      def size(row)
        id = row[:id]
        counts = SIZE_COUNTS.to_h { |key, relation| [key, column(relation, key: :size, owner: id, name: :words)] }
        {
          "dispatch" => row[:dispatch], "target" => column("objects_size_target", key: :size, owner: id, name: :target),
          "kind" => row[:kind].to_s, "rule" => row[:rule], **counts.compact,
          **parts(owned("objects_size_part", key: :size, owner: id), SIZE_PARTS),
          "citation" => citation(id)
        }
      end

      def symbol
        words = one("objects_symbol_words")
        cells = ordered(rows("objects_cell")).map do |cell|
          { "name" => cell[:name].to_s, "word" => cell[:word],
            **optional("rule", column("objects_cell_rule", key: :cell, owner: cell[:id], name: :rule)),
            "citation" => citation(cell[:id]) }
        end
        { "words" => words[:words], "words_citation" => citation(words[:id]), "cells" => cells,
          "builder" => citation(one("objects_symbol_builder")[:id]) }
      end

      def strings
        id = one("objects_strings")[:id]
        record("objects_strings", id).merge("confirm" => text("confirm", id))
      end

      def numbers = %w[objects_number_field objects_number_constant].zip(%w[fields constants]).to_h do |relation, key|
        [key, ordered(rows(relation)).map { record(relation, _1[:id]) }]
      end

      def text(mark, id)
        found = rows(mark).find { _1[:fact] == id }
        raise Error, "objects: #{id} has no #{mark}" unless found

        found[:text]
      end
    end
    private_constant :Reader
  end
end
