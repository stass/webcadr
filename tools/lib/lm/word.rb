# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"

module LM
  # The word table, read with the vendored Strata from the facts
  # profiles/100/strata/word.dl, which profiles/100/extract writes, and
  # the documents its archive is checked against, strata/documents.dl
  # (docs/profile-datalog.md is the design). strata/rules/metadata.dl,
  # extracted.dl and word.dl check them: the citations, the numbering of
  # every list, the word and header layouts, the per-array-type values and
  # the fixnum range. Those files list every check, so the model below is
  # checked data; a table with findings raises Strata::Rejected, which
  # carries them. Strata reads the files with its own parser and never
  # evaluates their text as Ruby. The rows reach the reader as each row's
  # to_h, so no column is listed here: the declarations of
  # strata/rules/word.dl are the table's one list of columns, and the
  # extractor writes the facts by them (StrataTable.schema).
  #
  # The model holds what include/lm/word_table.h (LM::Gen::WordTable) and
  # the object walker (LM::Objects::Layout) read: each list of the table by
  # its fact id (word_data_types, ...) with its release name and citation,
  # and the fixnum range. Only a model load returns is checked data; one
  # built by hand, as tests do, is not.
  module Word
    Citation = Data.define(:file, :line)
    # A DEFCONST list of the release: its fact id, its name and where it is defined.
    List = Data.define(:id, :name, :citation) do
      def heading = "#{name} (#{citation.file}:#{citation.line})"
    end
    # Names in code order, from 0; field is the byte specifier the codes
    # are stored in.
    Enumeration = Data.define(:list, :field, :names)
    # A byte specifier (a name starting %%): position and size in a word.
    Field = Data.define(:name, :position, :size)
    # A named value that is not a byte specifier.
    Value = Data.define(:name, :value)
    # Names with values in list order, each a Field or a Value.
    Constants = Data.define(:list, :entries)
    # [array type name, value] pairs in list order, the value nil where the
    # release gives NIL.
    PerArrayType = Data.define(:list, :values)
    # The derived fixnum range, with its derivation rule and the experiment
    # that confirms it.
    Fixnum = Data.define(:bits, :min, :max, :rule, :confirm)
    Model = Data.define(:archive, :lists, :fixnum) do
      def list(id) = lists.fetch(id) { raise Error, "the word table has no list #{id}" }

      # Every byte specifier of the table by name.
      def fields = lists.values.grep(Constants).flat_map(&:entries).grep(Field).to_h { [_1.name, _1] }

      # An enumeration's codes by name.
      def codes(id) = list(id).names.each_with_index.to_h
    end

    # The reader of each kind of list (strata/rules/word.dl's list_kind).
    READERS = { enumeration: :enumeration, constants: :constants, header_layout: :constants,
                per_array_type: :per_array_type }.freeze

    # The header of strata/word.dl.
    ABOUT = ["The word table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/word.dl, extracted.dl and metadata.dl",
             "say what must hold of these facts; docs/profile-datalog.md is the design."].freeze

    module_function

    def rules(profile_dir) = %w[metadata.dl extracted.dl word.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl word.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a test passes an edited database.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    # The model of a checked table. The reader below takes every relation
    # as a list of rows by column, keyed by the relation's name.
    def build(model)
      StrataTable.check_ids_are_facts(model)
      read(model.program.relations.keys.to_h { [_1.to_s, model.rows(_1).map(&:to_h)] })
    end

    def read(relations)
      kinds = relations.fetch("word_list").to_h { [_1[:list], _1[:kind]] }
      lists = kinds.to_h { |id, kind| [id, send(READERS.fetch(kind), relations, list(relations, id))] }
      Model.new(archive: relations.fetch("archive").first, lists:, fixnum: fixnum(relations))
    end

    def list(relations, id)
      name = relations.fetch("source").find { _1[:id] == id }.fetch(:name)
      cite = relations.fetch("cite_line").select { _1[:fact] == id }.min_by { _1[:line] }
      raise Error, "list #{id} cites no line of a release file" unless cite

      List.new(id:, name:, citation: Citation.new(file: cite[:file], line: cite[:line]))
    end

    def enumeration(relations, list)
      field = relations.fetch("stored_in").find { _1[:list] == list.id }.fetch(:field)
      names = relations.fetch("enumerated").select { _1[:list] == list.id }.sort_by { _1[:code] }.map { _1[:name] }
      Enumeration.new(list:, field:, names:)
    end

    def constants(relations, list)
      fields = relations.fetch("byte_field").to_h { [_1[:constant], _1] }
      entries = relations.fetch("named_value").select { _1[:list] == list.id }.sort_by { _1[:ordinal] }.map do |row|
        field = fields[row[:id]]
        next Value.new(name: row[:name], value: row[:value]) unless field

        Field.new(name: row[:name], position: field[:position], size: field[:size])
      end
      Constants.new(list:, entries:)
    end

    def per_array_type(relations, list)
      values = relations.fetch("array_type_value").to_h { [_1[:entry], _1[:value]] }
      entries = relations.fetch("array_type_entry").select { _1[:list] == list.id }.sort_by { _1[:ordinal] }
      PerArrayType.new(list:, values: entries.map { [_1[:array_type], values[_1[:id]]] })
    end

    def fixnum(relations)
      row = relations.fetch("fixnum").first
      text = ->(mark) { relations.fetch(mark).find { _1[:fact] == row[:id] }.fetch(:text) }
      Fixnum.new(bits: row[:bits], min: row[:min], max: row[:max], rule: text.("rule"), confirm: text.("confirm"))
    end

    private_class_method :read, :list, :enumeration, :constants, :per_array_type, :fixnum
  end
end
