# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "datalog"
require_relative "profile/facts"

module LM
  # The objects table, read from the facts profiles/100/objects.dl with the
  # documents of the release, profiles/100/documents.dl. Loading runs
  # rules/metadata.dl and rules/objects.dl over them (LM::Datalog): their
  # declarations and constraints check the citations and marks and the
  # table's structure (the region-list fields, each size dispatch's dense
  # entries and the size kind every entry reaches, the values each kind
  # needs, the symbol's words and cells, the string packing, the number
  # fields), so the readers take the table as checked.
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

    I = Integer
    S = String
    Y = Symbol

    # The table's relations and their columns, in declaration order: the
    # writer's schema (with Facts::METADATA) and the loader's. Every
    # integer is a count, a position, a word offset, a code or an ordinal,
    # so every integer column is decimal (docs/profile-datalog.md section
    # 2, "Values").
    TABLE = {
      "objects_region_lists" => { rule: S },
      "objects_region_part" => { key: Y, part: Y },
      "objects_area_table" => { id: Y, name: S, area: I },
      "objects_field" => { id: Y, name: S, position: I, size: I },
      "objects_fixed_areas" => { id: Y, rule: S },
      "objects_site" => { source: Y, ordinal: I, role: S },
      "objects_site_symbol" => { source: Y, ordinal: I, symbol: S },
      "objects_dispatch" => { source: Y, section: Y, bits: I },
      "objects_entry" => { id: Y, dispatch: Y, value: I, action: Y },
      "objects_entry_name" => { entry: Y, name: S },
      "objects_entry_target" => { entry: Y, target: S },
      "objects_executes_next" => { entry: Y },
      "objects_array_entry" => { entry: Y, words: Y, elements_per_q: I },
      "objects_sizes" => { id: Y },
      "objects_size" => { id: Y, ordinal: I, dispatch: S, kind: Y, rule: S },
      "objects_size_target" => { size: Y, target: S },
      "objects_size_forward_words" => { size: Y, words: I },
      "objects_size_words" => { size: Y, words: I },
      "objects_size_boxed" => { size: Y, words: I },
      "objects_size_unboxed" => { size: Y, words: I },
      "objects_size_plus" => { size: Y, words: I },
      "objects_size_part" => { size: Y, key: Y, part: Y },
      "objects_word" => { id: Y, name: S, word: I },
      "objects_symbol_words" => { id: Y, words: I },
      "objects_symbol_builder" => { id: Y },
      "objects_cell" => { id: Y, ordinal: I, name: Y, word: I },
      "objects_cell_rule" => { cell: Y, rule: S },
      "objects_strings" => { id: Y, array_type: S, elements_per_q: I, rule: S },
      "objects_number_field" => { id: Y, ordinal: I, name: S, position: I, size: I },
      "objects_number_constant" => { id: Y, ordinal: I, name: S, value: I }
    }.freeze

    SCHEMA = { **TABLE, **Profile::Facts::METADATA }.freeze

    # The closed vocabularies rules/objects.dl states, which the loader
    # reads but no facts file may state.
    VOCABULARY = {
      "objects_section" => { name: Y, ordinal: I },
      "objects_kind" => { name: Y, ordinal: I }
    }.freeze

    # The relations documents.dl and objects.dl state; every other relation
    # is derived by the rules, so the facts cannot hold its rows.
    STATED = [*%w[document release_file commit pin document_note cites_by cite_lines cite_section cite_file
                  cite_bytes], *SCHEMA.keys].freeze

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

    module_function

    # The keys of a cited record of relation, in the table: its columns but
    # the id and the ordinal, which the facts add.
    def record_columns(relation) = TABLE.fetch(relation).keys - %i[id ordinal]

    # The facts files of the table, objects.dl with the documents file, and
    # its rules files. A test passes edited copies.
    def facts(profile_dir, objects: File.join(profile_dir, "objects.dl"),
              documents: File.join(profile_dir, "documents.dl")) = [documents, objects]

    def rules(profile_dir) = %w[metadata.dl objects.dl].map { File.join(profile_dir, "rules", _1) }

    def load(profile_dir, **files)
      relations = Datalog.load(facts: facts(profile_dir, **files), rules: rules(profile_dir), stated: STATED,
                               columns: { **SCHEMA, **VOCABULARY })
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
        @facts[relation].fetch(id).slice(*ObjectsTable.record_columns(relation)).transform_keys(&:to_s)
                        .merge("citation" => citation(id))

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
