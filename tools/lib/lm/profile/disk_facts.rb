# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "set"
require_relative "facts"
require_relative "../disk"

module LM
  module Profile
    # The disk table as Strata facts, strata/disk.dl: the record
    # LM::Profile::Disk extracts, mapped to the relations of
    # strata/rules/disk.dl by
    # docs/profile-datalog.md section 2 ("Extracted tables") and written by
    # LM::Profile::Facts. Every value of the record lands in a fact, a
    # citation or a mark; a key no mapping reads fails the extraction.
    module DiskFacts
      # The marks of README.md a record may carry.
      MARKS = %w[status confirm default default_basis safety census discrepancy rule statement note].freeze

      # The record's values, read by path; every path read is remembered so
      # unread asks for the values no mapping took. Only a scalar (a leaf)
      # counts as read: reading a Hash or Array reads none of its keys, so a
      # key a mapping does not name stays unread and fails the write. An
      # optional key holding null writes no fact; a required one fails.
      class Record
        # The digest of each release file the citations read name.
        attr_reader :files

        def initialize(document)
          @document = document
          @read = Set.new
          @files = {}
        end

        def [](*path)
          @read << path
          @document.dig(*path)
        end

        # The paths under path whose elements a mapping reads in turn.
        def each_index(*path) = @document.dig(*path).each_index.map { [*path, _1] }

        def key?(*path, key) = @document.dig(*path)&.key?(key)

        # The citation at path ({"file", "line", "sha256"}), its file's
        # digest kept; a file cited with two digests fails.
        def citation(*path)
          file, line, sha256 = %w[file line sha256].map { self[*path, _1] }
          raise ExtractError, "disk: #{path.join('.')} is not a citation" unless [file, line, sha256].all?

          @files.merge!(file => sha256) { |_, a, b| a == b ? a : raise(ExtractError, "disk: #{file} has two digests") }
          { "file" => file, "line" => line }
        end

        def unread = leaves(@document, []).reject { @read.include?(_1) }

        private

        def leaves(value, path) =
          case value
          in Hash if value.any? then value.flat_map { |key, inner| leaves(inner, [*path, key]) }
          in Array if value.any? then value.each_with_index.flat_map { |inner, i| leaves(inner, [*path, i]) }
          else [path]
          end
      end

      module_function

      # The text of strata/disk.dl for document, the disk table's record,
      # written with schema, the columns the Strata program declares
      # (LM::StrataTable.schema).
      def write(document, schema:)
        record = Record.new(document)
        table = record["table"]
        raise ExtractError, "disk: the record is of table #{table.inspect}" unless table == "disk"

        archive = LM::Disk::Archive.new(**LM::Disk::Archive.members.to_h { [_1, record["archive", _1.to_s]] })
        sections = sections(record)
        unread = record.unread
        raise ExtractError, "disk: no fact holds #{unread.map { _1.join('.') }.join(', ')}" if unread.any?

        Facts.write(table: "disk", archive:, files: record.files, schema:, sections:, about: LM::Disk::ABOUT,
                    syntax: Facts::STRATA)
      end

      def sections(record)
        [Facts::Section.new(comment: "Constants, each cited where the release states it", facts: constants(record)),
         Facts::Section.new(comment: "How the disk tools address a word", facts: word_encoding(record)),
         Facts::Section.new(comment: "The label editor's pack types (PACK-TYPES)", facts: geometry(record)),
         Facts::Section.new(comment: "The label: its blocks, check word, READ-DISK-LABEL's tests and fields",
                            facts: label(record)),
         Facts::Section.new(comment: "The partition descriptors", facts: partition_table(record)),
         Facts::Section.new(comment: "The band header and the band's data layout", facts: band(record))]
      end

      # The fact of relation with id, its citation at path and its marks.
      def cited(record, relation, id, citation, **values) =
        [Facts.fact(relation, id:, **values), Facts.cite(id, record.citation(*citation)),
         *marks(record, id, citation[0...-1])]

      def marks(record, id, path) =
        MARKS.select { record.key?(*path, _1) }.map do |key|
          value = record[*path, key]
          case key
          in "status" then Facts.fact("status", fact: id, status: value.to_sym)
          in "default_basis" then Facts.fact("default_basis", fact: id, basis: value.to_sym)
          else Facts.fact(key, fact: id, text: value)
          end
        end

      def constants(record) =
        LM::Disk::CONSTANTS.flat_map do |id, (value, citation)|
          [Facts.fact("disk_value", id:, value: record[*value]), Facts.cite(id, record.citation(*citation))]
        end

      # The character order is derived from cited values: the check word and
      # the halfwords READ-DISK-LABEL tests.
      def word_encoding(record)
        order = %w[word_encoding character_order]
        id = :disk_character_order
        sources = record.each_index(*order, "derived_from").map do |element|
          from = :"#{id}_from#{element.last}"
          value = if record.key?(*element, "value")
                    Facts.fact("disk_cited_text", id: from, text: record[*element, "value"])
                  else
                    Facts.fact("disk_cited_halfword", id: from, halfword: record[*element, "halfword"])
                  end
          [value, Facts.cite(from, record.citation(*element, "citation")),
           Facts.fact("derived_from", fact: id, source: from)]
        end
        [Facts.fact("disk_high_halfword", position: record["word_encoding", "high_halfword", "position"],
                                          size: record["word_encoding", "high_halfword", "size"]),
         Facts.fact("disk_character_order", id:, order: record[*order, "value"].to_sym),
         *marks(record, id, order), *sources.flatten]
      end

      def geometry(record)
        list = :disk_geometry
        [Facts.fact("source", id: list, kind: :list, name: record["geometry", "list"]),
         Facts.cite(list, record.citation("geometry", "citation")),
         *record.each_index("geometry", "entries").flat_map do |entry|
           name = record[*entry, "name"]
           cited(record, "disk_pack", Facts.id(:disk_pack, name), [*entry, "citation"],
                 list:, ordinal: entry.last, name:, **%w[cylinders heads blocks_per_track blocks_per_cylinder blocks]
                                                        .to_h { [_1.to_sym, record[*entry, _1]] })
         end]
      end

      def label(record)
        blocks = :disk_label_blocks
        [Facts.fact("disk_label_blocks", id: blocks), Facts.cite(blocks, record.citation("label", "blocks_citation")),
         *record.each_index("label", "blocks").map { Facts.fact("disk_label_block", ordinal: _1.last, block: record[*_1]) },
         *cited(record, "disk_label_check", :disk_label_check, %w[label check citation],
                **%w[word characters value].to_h { [_1.to_sym, record["label", "check", _1]] }),
         *record.each_index("label", "read_checks").flat_map { read_check(record, _1) },
         *record.each_index("label", "fields").flat_map { field(record, _1, "disk_label_field", "word") }]
      end

      def read_check(record, path)
        id = Facts.id(:disk_read_check, record[*path, "halfword"])
        characters = if record.key?(*path, "high")
                       [Facts.fact("disk_read_check_characters", check: id, high: record[*path, "high"],
                                                                 low: record[*path, "low"])]
                     end
        [*cited(record, "disk_read_check", id, [*path, "citation"], halfword: record[*path, "halfword"],
                                                                     value: record[*path, "value"]),
         *characters]
      end

      # A label field (at a word) or a descriptor field (at an offset), with
      # the optional keys it has.
      def field(record, path, relation, place)
        name = record[*path, "field"]
        id = Facts.id(relation, name)
        optional = {
          "characters" => -> { Facts.fact("disk_field_characters", field: id, characters: _1) },
          "written" => -> { Facts.fact("disk_field_written", field: id, value: _1) },
          "editor_name" => -> { Facts.fact("disk_field_editor_name", field: id, name: _1) },
          "to_end" => lambda do |_|
            Facts.fact("disk_field_to_end", field: id, from_offset: record[*path, "to_end", "from_offset"],
                                            characters_per_word: record[*path, "to_end", "characters_per_word"])
          end
        }
        [*cited(record, relation, id, [*path, "citation"], field: name.to_sym, place.to_sym => record[*path, place],
                                                          kind: record[*path, "kind"].to_sym),
         *optional.filter_map { |key, fact| record[*path, key]&.then { fact.call(_1) } }]
      end

      def partition_table(record) = [
        Facts.fact("disk_partition_table", count_field: record["partition_table", "count_field"].to_sym,
                                           stride_field: record["partition_table", "stride_field"].to_sym),
        *record.each_index("partition_table", "fields").flat_map { field(record, _1, "disk_partition_field", "offset") }
      ]

      def band(record) = [
        *record.each_index("band", "words").flat_map { header_word(record, _1) },
        *record.each_index("band", "formats").flat_map do
          flag = record[*_1, "flag"]
          cited(record, "disk_band_format", Facts.id(:disk_band_format, flag), [*_1, "citation"], flag:,
                                                                                                 value: record[*_1, "value"])
        end,
        *page_number(record),
        *record.each_index("band", "layouts").flat_map do
          layout = record[*_1, "layout"]
          cited(record, "disk_band_layout", Facts.id(:disk_band_layout, layout), [*_1, "citation"],
                layout: layout.to_sym, value: record[*_1, "value"], label: record[*_1, "label"])
        end,
        *LM::Disk::BIT_FIELDS.flat_map { |id, path| bits(record, id, path) },
        *record.each_index("band", "areas").flat_map do
          role = record[*_1, "role"]
          cited(record, "disk_area", Facts.id(:disk_area, role), [*_1, "citation"], role: role.to_sym,
                                                                                    name: record[*_1, "name"],
                                                                                    region: record[*_1, "region"])
        end,
        *cited(record, "disk_origin_pointer", :disk_band_origin_pointer, %w[band origin_pointer citation],
               name: record["band", "origin_pointer", "name"], word: record["band", "origin_pointer", "word"]),
        *record.each_index("band", "space_type", "kinds").flat_map do
          name = record[*_1, "name"]
          cited(record, "disk_space_kind", Facts.id(:disk_space_kind, name), [*_1, "citation"], name:,
                                                                                               value: record[*_1, "value"])
        end
      ]

      # A header word: where the band reader reads it, and the release name
      # whose place in SYSTEM-COMMUNICATION-AREA-QS is its word, cited apart.
      def header_word(record, path)
        name = record[*path, "name"]
        id = Facts.id(:disk_header_word, name)
        listed_at = :"#{id}_word"
        [*cited(record, "disk_header_word", id, [*path, "citation"], ordinal: path.last, listed_at:,
                                                                     word: record[*path, "word"],
                                                                     read: record[*path, "read"].to_sym),
         Facts.fact("source", id: listed_at, kind: :name, name:),
         Facts.cite(listed_at, record.citation(*path, "word_citation"))]
      end

      # The page number: the mask and shift, the shift cited apart where the
      # release names the field it is the position of.
      def page_number(record)
        path = %w[band page_number]
        shift_field = :disk_band_page_number_shift
        [*cited(record, "disk_page_number", :disk_band_page_number, [*path, "citation"],
                mask: record[*path, "mask"], shift: record[*path, "shift"], shift_field:),
         Facts.fact("source", id: shift_field, kind: :name, name: record[*path, "shift_field"]),
         Facts.cite(shift_field, record.citation(*path, "shift_citation"))]
      end

      def bits(record, id, path)
        name = record.key?(*path, "name") ? [Facts.fact("disk_bits_name", bits: id, name: record[*path, "name"])] : []
        [*cited(record, "disk_bits", id, [*path, "citation"], position: record[*path, "position"],
                                                              size: record[*path, "size"]),
         *name]
      end

      private_class_method :sections, :cited, :marks, :constants, :word_encoding, :geometry, :label,
                           :read_check, :field, :partition_table, :band, :header_word, :page_number, :bits
    end
  end
end
