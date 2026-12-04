# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "datalog"
require_relative "profile/facts"

module LM
  # The word table, read from the facts profiles/100/word.dl and the
  # documents its archive is checked against, profiles/100/documents.dl
  # (docs/profile-datalog.md is the design). Loading runs rules/metadata.dl
  # and rules/word.dl over them (LM::Datalog), whose declarations and
  # constraints check the citations, the numbering of every list, the word
  # and header layouts, the per-array-type values and the fixnum range;
  # those files list every check, so the model below is checked data.
  #
  # The model holds what include/lm/word_table.h (LM::Gen::WordTable) and
  # the object walker (LM::Objects::Layout) read: each list of the table by
  # its fact id (word_data_types, ...) with its release name and citation,
  # and the fixnum range, plus the exported citation and mark relations.
  module Word
    Citation = Data.define(:file, :line)
    # A DEFCONST list of the release: its fact id, its name and where it is defined.
    List = Data.define(:id, :name, :citation) do
      def heading = "#{name} (#{citation.file}:#{citation.line})"
    end
    # Names in code order, from 0; field is the byte specifier the codes
    # are stored in, shift the ASSIGN-VALUES shift of the values.
    Enumeration = Data.define(:list, :field, :shift, :names)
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
    Model = Data.define(:archive, :lists, :fixnum, :metadata) do
      def list(id) = lists.fetch(id) { raise Error, "the word table has no list #{id}" }

      # Every byte specifier of the table by name.
      def fields = lists.values.grep(Constants).flat_map(&:entries).grep(Field).to_h { [_1.name, _1] }

      # An enumeration's codes by name.
      def codes(id) = list(id).names.each_with_index.to_h
    end

    # The relations word.dl states besides Profile::Facts::METADATA, with
    # their columns (rules/word.dl declares them); the extractor writes
    # word.dl with SCHEMA, and the loader reads the same columns.
    RELATIONS = {
      "enumerated" => { id: Symbol, list: Symbol, name: String, code: Integer },
      "assign_values" => { id: Symbol, list: Symbol, shift: Integer, init: Integer, delta: Integer },
      "named_value" => { id: Symbol, list: Symbol, ordinal: Integer, name: String, value: Integer },
      "array_type_entry" => { id: Symbol, list: Symbol, ordinal: Integer, array_type: String },
      "array_type_value" => { entry: Symbol, value: Integer },
      "fixnum" => { id: Symbol, bits: Integer, min: Integer, max: Integer }
    }.freeze
    SCHEMA = Profile::Facts::METADATA.merge(RELATIONS).freeze

    # The citation and mark relations as the model's metadata holds them.
    METADATA = Profile::Facts::METADATA.keys.freeze

    # The relations the model is built from: the stated ones and those the
    # rules derive or state (rules/word.dl).
    COLUMNS = SCHEMA.merge(
      "word_list" => { list: Symbol, kind: Symbol },
      "stored_in" => { list: Symbol, field: String },
      "byte_field" => { constant: Symbol, list: Symbol, name: String, position: Integer, size: Integer }
    ).freeze

    # The relations documents.dl and word.dl state; every other relation
    # is the rules', so the facts cannot hold its rows.
    STATED = [*%w[archive document release_file commit pin document_note cites_by], *SCHEMA.keys].uniq.freeze

    # The reader of each kind of list (rules/word.dl's list_kind).
    READERS = { enumeration: :enumeration, constants: :constants, header_layout: :constants,
                per_array_type: :per_array_type }.freeze

    module_function

    # The facts files of the table, word.dl with the documents, and its
    # rules files. A test passes an edited copy of word.dl.
    def facts(profile_dir, word: File.join(profile_dir, "word.dl")) = [File.join(profile_dir, "documents.dl"), word]

    def rules(profile_dir) = %w[metadata.dl word.dl].map { File.join(profile_dir, "rules", _1) }

    def load(profile_dir, **files)
      relations = Datalog.load(facts: facts(profile_dir, **files), rules: rules(profile_dir), stated: STATED,
                               columns: COLUMNS)
      build(relations)
    end

    def build(relations)
      kinds = relations.fetch("word_list").to_h { [_1[:list], _1[:kind]] }
      lists = kinds.to_h { |id, kind| [id, send(READERS.fetch(kind), relations, list(relations, id))] }
      Model.new(archive: relations.fetch("archive").first, lists:, fixnum: fixnum(relations),
                metadata: METADATA.to_h { [_1, relations.fetch(_1)] })
    end

    def list(relations, id)
      name = relations.fetch("source").find { _1[:id] == id }.fetch(:name)
      cite = relations.fetch("cite_line").select { _1[:fact] == id }.min_by { _1[:line] }
      List.new(id:, name:, citation: Citation.new(file: cite[:file], line: cite[:line]))
    end

    def enumeration(relations, list)
      field = relations.fetch("stored_in").find { _1[:list] == list.id }.fetch(:field)
      shift = relations.fetch("assign_values").find { _1[:list] == list.id }.fetch(:shift)
      names = relations.fetch("enumerated").select { _1[:list] == list.id }.sort_by { _1[:code] }.map { _1[:name] }
      Enumeration.new(list:, field:, shift:, names:)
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

    private_class_method :list, :enumeration, :constants, :per_array_type, :fixnum
  end
end
