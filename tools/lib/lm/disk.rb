# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "datalog"
require_relative "profile/facts"

module LM
  # The disk table, read from the facts profiles/100/disk.dl (written by
  # profiles/100/extract) with the documents of the release,
  # profiles/100/documents.dl. Loading runs rules/metadata.dl and
  # rules/disk.dl over them (LM::Datalog): their declarations and
  # constraints check the citations, the derivation of the character order
  # and every rule of the layout the readers implement (the pack geometry,
  # the check word against READ-DISK-LABEL's tests, the label fields, the
  # partition descriptor, the band header words and the band layout), so
  # the readers take the table as checked.
  #
  # The model's table is the layout as one nested Hash with String keys,
  # the shape tools/gen-disk-layout, LM::DiskLabel and LM::Band read:
  # the facts' values without their citations and marks, except the
  # character order's status, which LM::DiskLabel reads. Lists come in the
  # order their ordinal or their key gives (rules/disk.dl).
  module Disk
    Archive = Data.define(:name, :sha256)
    Model = Data.define(:table, :metadata)

    # The cited constants, by fact id: where the table holds each value and
    # the citation that supports it. The facts state each as
    # disk_value(Id, Value); rules/disk.dl names the same ids.
    CONSTANTS = {
      disk_block_words: [%w[block words], %w[block citation]],
      disk_halfwords_per_word: [%w[word_encoding halfwords_per_word], %w[word_encoding halfword_citation]],
      disk_characters_per_word: [%w[word_encoding characters_per_word], %w[word_encoding character_citation]],
      disk_label_pages: [%w[label pages], %w[label pages_citation]],
      disk_label_prom_words: [%w[label prom_words words], %w[label prom_words citation]],
      disk_partition_first_word: [%w[partition_table first_word word], %w[partition_table first_word citation]],
      disk_band_header_block: [%w[band header_block block], %w[band header_block citation]],
      disk_band_valid_size_floor: [%w[band valid_size_floor value], %w[band valid_size_floor citation]],
      disk_band_system_communication_address: [%w[band system_communication_address value],
                                               %w[band system_communication_address citation]],
      disk_band_low_pages: [%w[band low_pages value], %w[band low_pages citation]],
      disk_band_first_region: [%w[band first_region value], %w[band first_region citation]],
      disk_band_page_round: [%w[band page_round value], %w[band page_round citation]],
      disk_band_table_window_first_page: [%w[band table_window first_page], %w[band table_window first_citation]],
      disk_band_table_window_end_page: [%w[band table_window end_page], %w[band table_window end_citation]],
      disk_band_space_type_free: [%w[band space_type free], %w[band space_type free_citation]],
      disk_band_incremental_base_data_block: [%w[band incremental base_data_block value],
                                              %w[band incremental base_data_block citation]],
      disk_band_incremental_bitmap_size_word: [%w[band incremental bitmap_size_word value],
                                               %w[band incremental bitmap_size_word citation]],
      disk_band_incremental_base_free_pointers_block: [%w[band incremental base_free_pointers_block value],
                                                       %w[band incremental base_free_pointers_block citation]],
      disk_band_incremental_bitmap_block: [%w[band incremental bitmap_block value],
                                           %w[band incremental bitmap_block citation]]
    }.freeze

    # The bit fields of a band word, by fact id, and where the table holds
    # each; a field with a release name states it in disk_bits_name.
    BIT_FIELDS = { disk_band_page_field: %w[band page_field], disk_band_pointer_field: %w[band pointer_field],
                   disk_band_space_type: %w[band space_type] }.freeze

    # The table's own relations (rules/disk.dl declares them), with
    # Facts::METADATA the columns the extractor writes and the loader reads.
    TABLE = {
      "disk_value" => { id: Symbol, value: Integer },
      "disk_high_halfword" => { position: Integer, size: Integer },
      "disk_character_order" => { id: Symbol, order: Symbol },
      "disk_cited_text" => { id: Symbol, text: String },
      "disk_cited_halfword" => { id: Symbol, halfword: Integer },
      "disk_pack" => { id: Symbol, list: Symbol, ordinal: Integer, name: String, cylinders: Integer, heads: Integer,
                       blocks_per_track: Integer, blocks_per_cylinder: Integer, blocks: Integer },
      "disk_label_blocks" => { id: Symbol },
      "disk_label_block" => { ordinal: Integer, block: Integer },
      "disk_label_check" => { id: Symbol, word: Integer, characters: Integer, value: String },
      "disk_read_check" => { id: Symbol, halfword: Integer, value: Integer },
      "disk_read_check_characters" => { check: Symbol, high: String, low: String },
      "disk_label_field" => { id: Symbol, field: Symbol, word: Integer, kind: Symbol },
      "disk_partition_field" => { id: Symbol, field: Symbol, offset: Integer, kind: Symbol },
      "disk_field_characters" => { field: Symbol, characters: Integer },
      "disk_field_written" => { field: Symbol, value: Integer },
      "disk_field_editor_name" => { field: Symbol, name: String },
      "disk_field_to_end" => { field: Symbol, from_offset: Integer, characters_per_word: Integer },
      "disk_partition_table" => { count_field: Symbol, stride_field: Symbol },
      "disk_header_word" => { id: Symbol, ordinal: Integer, listed_at: Symbol, word: Integer, read: Symbol },
      "disk_page_number" => { id: Symbol, mask: Datalog::Octal, shift: Integer, shift_field: Symbol },
      "disk_band_format" => { id: Symbol, flag: String, value: Integer },
      "disk_band_layout" => { id: Symbol, layout: Symbol, value: Integer, label: String },
      "disk_bits" => { id: Symbol, position: Integer, size: Integer },
      "disk_bits_name" => { bits: Symbol, name: String },
      "disk_area" => { id: Symbol, role: Symbol, name: String, region: Integer },
      "disk_origin_pointer" => { id: Symbol, name: String, word: Integer },
      "disk_space_kind" => { id: Symbol, name: String, value: Integer }
    }.freeze

    COLUMNS = { **TABLE, **Profile::Facts::METADATA }.freeze

    # The relations documents.dl and disk.dl state; every other relation
    # is derived by the rules, so the facts cannot hold its rows.
    STATED = [*%w[document release_file commit pin document_note cites_by cite_lines cite_section cite_file
                  cite_bytes], *Profile::Facts::METADATA.keys, *TABLE.keys].freeze

    module_function

    # The facts files of the table, disk.dl with the documents of the
    # release, and its rules files. A test passes edited copies.
    def facts(profile_dir, disk: File.join(profile_dir, "disk.dl"),
              documents: File.join(profile_dir, "documents.dl")) = [documents, disk]

    def rules(profile_dir) = %w[metadata.dl disk.dl].map { File.join(profile_dir, "rules", _1) }

    def load(profile_dir, **files)
      relations = Datalog.load(facts: facts(profile_dir, **files), rules: rules(profile_dir), stated: STATED,
                               columns: COLUMNS)
      Model.new(table: table(relations), metadata: Profile::Facts::METADATA.keys.to_h { [_1, relations.fetch(_1)] })
    end

    # The layout as nested Hashes: each part of the table a fragment, the
    # fragments merged key by key.
    def table(relations)
      constants = relations.fetch("disk_value").map { nest(CONSTANTS.fetch(_1[:id]).first, _1[:value]) }
      archive = relations.fetch("archive").first
      [{ "archive" => { "name" => archive[:name], "sha256" => archive[:sha256] } }, *constants,
       word_encoding(relations), geometry(relations), label(relations), partition_table(relations), band(relations)]
        .reduce { merge(_1, _2) }
    end

    def word_encoding(relations)
      high = relations.fetch("disk_high_halfword").first
      order = relations.fetch("disk_character_order").first
      # order_derived requires the status.
      status = relations.fetch("status").find { _1[:fact] == order[:id] }.fetch(:status)
      { "word_encoding" => { "high_halfword" => { "position" => high[:position], "size" => high[:size] },
                             "character_order" => { "status" => status.to_s, "value" => order[:order].to_s } } }
    end

    def geometry(relations)
      # no_pack requires a pack.
      packs = relations.fetch("disk_pack").sort_by { _1[:ordinal] }
      { "geometry" => { "list" => source_name(relations, packs.first.fetch(:list)),
                        "entries" => packs.map { _1.slice(*PACK).transform_keys(&:to_s) } } }
    end
    PACK = %i[name cylinders heads blocks_per_track blocks_per_cylinder blocks].freeze

    def label(relations)
      check = relations.fetch("disk_label_check").first
      characters = relations.fetch("disk_read_check_characters").to_h { [_1[:check], _1] }
      checks = relations.fetch("disk_read_check").sort_by { _1[:halfword] }.map do |c|
        { "halfword" => c[:halfword], "value" => c[:value],
          **characters[c[:id]]&.then { { "high" => _1[:high], "low" => _1[:low] } }.to_h }
      end
      { "label" => { "blocks" => relations.fetch("disk_label_block").sort_by { _1[:ordinal] }.map { _1[:block] },
                     "check" => { "word" => check[:word], "characters" => check[:characters], "value" => check[:value] },
                     "read_checks" => checks,
                     "fields" => fields(relations, "disk_label_field", :word) } }
    end

    def partition_table(relations)
      table = relations.fetch("disk_partition_table").first
      { "partition_table" => { "count_field" => table[:count_field].to_s, "stride_field" => table[:stride_field].to_s,
                               "fields" => fields(relations, "disk_partition_field", :offset) } }
    end

    # The fields of relation in order of place (word or offset), each with
    # the optional keys it has.
    def fields(relations, relation, place)
      optional = %w[disk_field_characters disk_field_written disk_field_editor_name disk_field_to_end]
                 .to_h { |name| [name, relations.fetch(name).to_h { [_1[:field], _1] }] }
      relations.fetch(relation).sort_by { _1[place] }.map do |f|
        id = f[:id]
        { "field" => f[:field].to_s, place.to_s => f[place], "kind" => f[:kind].to_s,
          "characters" => optional.fetch("disk_field_characters")[id]&.fetch(:characters),
          "written" => optional.fetch("disk_field_written")[id]&.fetch(:value),
          "editor_name" => optional.fetch("disk_field_editor_name")[id]&.fetch(:name),
          "to_end" => optional.fetch("disk_field_to_end")[id]&.then do
            { "from_offset" => _1[:from_offset], "characters_per_word" => _1[:characters_per_word] }
          end }.compact
      end
    end

    def band(relations)
      number = relations.fetch("disk_page_number").first
      origin = relations.fetch("disk_origin_pointer").first
      names = relations.fetch("disk_bits_name").to_h { [_1[:bits], _1[:name]] }
      bits = relations.fetch("disk_bits").map do |b|
        nest(BIT_FIELDS.fetch(b[:id]), { "name" => names[b[:id]], "position" => b[:position], "size" => b[:size] }.compact)
      end
      band = {
        "words" => relations.fetch("disk_header_word").sort_by { _1[:ordinal] }.map do |w|
          { "name" => source_name(relations, w[:listed_at]), "word" => w[:word], "read" => w[:read].to_s }
        end,
        "formats" => sorted(relations, "disk_band_format", :value) { { "value" => _1[:value], "flag" => _1[:flag] } },
        "page_number" => { "mask" => number[:mask], "shift_field" => source_name(relations, number[:shift_field]),
                           "shift" => number[:shift] },
        "layouts" => sorted(relations, "disk_band_layout", :value) do
          { "value" => _1[:value], "layout" => _1[:layout].to_s, "label" => _1[:label] }
        end,
        "areas" => sorted(relations, "disk_area", :region) do
          { "name" => _1[:name], "role" => _1[:role].to_s, "region" => _1[:region] }
        end,
        "origin_pointer" => { "name" => origin[:name], "word" => origin[:word] },
        "space_type" => { "kinds" => sorted(relations, "disk_space_kind", :value) { { "name" => _1[:name], "value" => _1[:value] } } }
      }
      [{ "band" => band }, *bits].reduce { merge(_1, _2) }
    end

    def sorted(relations, relation, key, &) = relations.fetch(relation).sort_by { _1[key] }.map(&)

    def source_name(relations, id) = relations.fetch("source").find { _1[:id] == id }.fetch(:name)

    # value under the keys of path, as nested Hashes.
    def nest(path, value) = path.reverse.reduce(value) { |inner, key| { key => inner } }

    # Two fragments merged key by key; a key both give a value is a defect
    # of the fragments, not of the facts.
    def merge(one, other) =
      one.merge(other) do |key, a, b|
        raise LM::Error, "disk table key #{key} given twice" unless a.is_a?(Hash) && b.is_a?(Hash)

        merge(a, b)
      end

    private_class_method :table, :word_encoding, :geometry, :label, :partition_table, :fields, :band, :sorted,
                         :source_name, :nest, :merge
  end
end
