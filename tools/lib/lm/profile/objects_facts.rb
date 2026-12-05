# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "facts"
require_relative "../objects_table"

module LM
  module Profile
    # The objects table's record, as LM::Profile::Objects extracts it and
    # LM::ObjectsTable rebuilds it, written as the Strata facts
    # strata/objects.dl by docs/profile-datalog.md section 2's mapping
    # ("Extracted tables"):
    #
    # * region_lists is a section without a header whose own value, its
    #   rule, is uncited: a one-row relation. Its cited sub-objects are
    #   facts objects_region_lists_<key>, joined by objects_region_part;
    #   each element k of its sites is a named source (its label),
    #   objects_region_lists_sites<k>, annotated with its role and symbols.
    # * A size dispatch's header is the source objects_<section> (its
    #   dispatch table) with its bits; each entry is the fact
    #   objects_<section>_<value>. A null name or an absent target is a
    #   missing row; executes_next, which every legal entry and no illegal
    #   one carries, is a row when true.
    # * sizes carries a confirm, so it is the fact objects_sizes; each entry
    #   is objects_sizes_<dispatch>_<target>, return for a null target, its
    #   optional counts relations of their own and its cited sub-objects
    #   facts <entry>_<key> joined by objects_size_part.
    # * symbol's words with words_citation, and its builder citation, are
    #   the facts objects_symbol_words and objects_symbol_builder; strings
    #   is the cited fact objects_strings with its confirm.
    #
    # Lists keep their order in an ordinal column. A key no rule takes, a
    # citation with other keys, or a shape the facts cannot give back (an
    # executes_next on an illegal entry, words without elements_per_q) fails.
    # The caller passes the columns strata/rules/objects.dl declares
    # (StrataTable.schema), the header and the syntax.
    module ObjectsFacts
      Archive = Data.define(:name, :sha256)
      CITATION = %w[file line sha256].freeze
      SIZE_KEYS = %w[dispatch target kind rule citation].freeze
      ENTRY_KEYS = %w[value name action citation].freeze
      ENTRY_OPTIONAL = %w[target executes_next words elements_per_q].freeze
      # The document's size dispatches, in the order the facts write them;
      # strata/rules/objects.dl's objects_section requires each one's facts.
      DISPATCHES = %w[representation list_words first_word header_types array_types].freeze

      module_function

      def write(document, schema:, about:, syntax:)
        expect(document, "objects", %w[table archive region_lists sizes symbol strings numbers] +
                                    DISPATCHES)
        raise ExtractError, "objects: the table is #{document["table"].inspect}" unless document["table"] == "objects"

        expect(document["archive"], "objects archive", %w[name sha256])
        Facts.write(table: "objects", archive: Archive.new(**document["archive"].transform_keys(&:to_sym)),
                    files: digests(document), schema:, sections: sections(document, schema), about:, syntax:)
      end

      def sections(document, schema) = [
        Facts::Section.new(comment: "Region lists", facts: region_lists(document["region_lists"], schema)),
        *DISPATCHES.map do |section|
          Facts::Section.new(comment: "The #{section} dispatch", facts: dispatch(section, document[section]))
        end,
        Facts::Section.new(comment: "Sizes", facts: sizes(document["sizes"], schema)),
        Facts::Section.new(comment: "Symbol and strings",
                           facts: symbol(document["symbol"]) + strings(document["strings"], schema)),
        Facts::Section.new(comment: "Numbers", facts: numbers(document["numbers"], schema))
      ]

      # Every release file a citation names, with its one digest.
      def digests(document)
        citations(document).each_with_object({}) do |citation, files|
          file, sha256 = citation.values_at("file", "sha256")
          raise ExtractError, "objects: #{file} has two digests" if files.fetch(file, sha256) != sha256

          files[file] = sha256
        end
      end

      def citations(value)
        case value
        in Hash if value.keys.sort == CITATION then [value]
        in Hash then value.values.flat_map { citations(_1) }
        in Array then value.flat_map { citations(_1) }
        else []
        end
      end

      def region_lists(lists, schema)
        base = :objects_region_lists
        expect(lists, "region_lists", [*ObjectsTable::REGION_PARTS.keys, "rule", "sites"])
        parts = ObjectsTable::REGION_PARTS.flat_map do |key, relation|
          id = Facts.id(base, key)
          [Facts.fact("objects_region_part", key: key.to_sym, part: id),
           *cited(lists[key], schema, where: "region_lists #{key}", relation:, id:)]
        end
        [Facts.fact("objects_region_lists", rule: lists["rule"]), *parts,
         *list(lists["sites"], "region_lists sites").each_with_index.flat_map { site(_1, :"#{base}_sites#{_2}", _2) }]
      end

      def site(site, id, ordinal)
        expect(site, "region_lists site #{ordinal}", %w[role label symbols citation])
        [Facts.fact("source", id:, kind: :label, name: site["label"]), cite(id, site["citation"]),
         Facts.fact("objects_site", source: id, ordinal:, role: site["role"]),
         *list(site["symbols"], "site #{ordinal} symbols").each_with_index.map do
           Facts.fact("objects_site_symbol", source: id, ordinal: _2, symbol: _1)
         end]
      end

      def dispatch(section, table)
        expect(table, section, %w[dispatch bits citation entries])
        id = Facts.id(:objects, section)
        [Facts.fact("source", id:, kind: :dispatch, name: table["dispatch"]), cite(id, table["citation"]),
         Facts.fact("objects_dispatch", source: id, section: section.to_sym, bits: table["bits"]),
         *ordered(list(table["entries"], "#{section} entries"), section).flat_map { entry(_1, section, id) }]
      end

      # A dispatch's entries are its values in order, entry i of value i:
      # the facts keep the value, not the position, so a list out of order
      # or with a value twice would read back otherwise.
      def ordered(entries, section)
        stray = entries.each_with_index.find { |entry, index| !(entry.is_a?(Hash) && entry["value"] == index) }
        return entries unless stray

        raise ExtractError, "objects #{section}: entry #{stray.last} is #{stray.first.inspect}, not value #{stray.last}"
      end

      def entry(entry, section, dispatch)
        where = "#{section} entry #{entry.is_a?(Hash) ? entry["value"].inspect : entry.inspect}"
        expect(entry, where, ENTRY_KEYS, optional: ENTRY_OPTIONAL)
        id = Facts.id(:objects, section, entry["value"])
        action = vocabulary(entry["action"])
        [Facts.fact("objects_entry", id:, dispatch:, value: entry["value"], action:), cite(id, entry["citation"]),
         *entry.slice("name").compact.map { Facts.fact("objects_entry_name", entry: id, name: _2) },
         *entry.slice("target").map { Facts.fact("objects_entry_target", entry: id, target: _2) },
         *executes_next(entry, id, where), *array_entry(entry, id, where)]
      end

      # A legal entry says whether the instruction after the dispatch runs,
      # an illegal one does not; a row stands for true.
      def executes_next(entry, id, where)
        unless entry.key?("executes_next") == (entry["action"] != "illegal")
          raise ExtractError, "objects #{where}: executes_next goes with a legal action, and only with one"
        end

        case entry.fetch("executes_next", :illegal)
        in :illegal | false then []
        in true then [Facts.fact("objects_executes_next", entry: id)]
        in other then raise ExtractError, "objects #{where}: executes_next is #{other.inspect}, not true or false"
        end
      end

      def array_entry(entry, id, where)
        counted = entry.slice("words", "elements_per_q")
        return [] if counted.empty?
        raise ExtractError, "objects #{where}: words and elements_per_q go together" unless counted.size == 2
        raise ExtractError, "objects #{where}: words is #{counted["words"].inspect}" unless counted["words"].is_a?(String)

        [Facts.fact("objects_array_entry", entry: id, words: counted["words"].to_sym,
                                           elements_per_q: counted["elements_per_q"])]
      end

      def sizes(sizes, schema)
        expect(sizes, "sizes", %w[confirm entries])
        [Facts.fact("objects_sizes", id: :objects_sizes), Facts.fact("confirm", fact: :objects_sizes, text: sizes["confirm"]),
         *list(sizes["entries"], "sizes entries").each_with_index.flat_map { size(_1, _2, schema) }]
      end

      def size(size, ordinal, schema)
        where = "size entry #{ordinal}"
        expect(size, where, SIZE_KEYS, optional: ObjectsTable::SIZE_COUNTS.keys + ObjectsTable::SIZE_PARTS.keys)
        id = Facts.id(:objects_sizes, size["dispatch"], size["target"] || "return")
        [Facts.fact("objects_size", id:, ordinal:, dispatch: size["dispatch"], kind: vocabulary(size["kind"]),
                                    rule: size["rule"]),
         cite(id, size["citation"]),
         *size.slice("target").compact.map { Facts.fact("objects_size_target", size: id, target: _2) },
         *size_counts(size, id), *size_parts(size, id, where, schema)]
      end

      def size_counts(size, id) =
        size.slice(*ObjectsTable::SIZE_COUNTS.keys).map do |key, words|
          Facts.fact(ObjectsTable::SIZE_COUNTS.fetch(key), size: id, words:)
        end

      # Each cited sub-object of a size entry is the fact <id>_<key>.
      def size_parts(size, id, where, schema) =
        size.slice(*ObjectsTable::SIZE_PARTS.keys).flat_map do |key, part|
          part_id = Facts.id(id, key)
          [Facts.fact("objects_size_part", size: id, key: key.to_sym, part: part_id),
           *cited(part, schema, where: "#{where} #{key}", relation: ObjectsTable::SIZE_PARTS.fetch(key), id: part_id)]
        end

      def symbol(symbol)
        expect(symbol, "symbol", %w[words words_citation cells builder])
        [Facts.fact("objects_symbol_words", id: :objects_symbol_words, words: symbol["words"]),
         cite(:objects_symbol_words, symbol["words_citation"]),
         Facts.fact("objects_symbol_builder", id: :objects_symbol_builder),
         cite(:objects_symbol_builder, symbol["builder"]),
         *list(symbol["cells"], "symbol cells").each_with_index.flat_map { cell(_1, _2) }]
      end

      def cell(cell, ordinal)
        expect(cell, "symbol cell #{ordinal}", %w[name word citation], optional: %w[rule])
        id = Facts.id(:objects_symbol_cells, cell["name"])
        [Facts.fact("objects_cell", id:, ordinal:, name: vocabulary(cell["name"]), word: cell["word"]),
         cite(id, cell["citation"]),
         *cell.slice("rule").map { Facts.fact("objects_cell_rule", cell: id, rule: _2) }]
      end

      def strings(strings, schema)
        expect(strings, "strings", %w[array_type elements_per_q rule confirm citation])
        [*cited(strings.except("confirm"), schema, where: "strings", relation: "objects_strings", id: :objects_strings),
         Facts.fact("confirm", fact: :objects_strings, text: strings["confirm"])]
      end

      def numbers(numbers, schema)
        expect(numbers, "numbers", %w[fields constants])
        { "fields" => "objects_number_field", "constants" => "objects_number_constant" }.flat_map do |key, relation|
          list(numbers[key], "numbers #{key}").each_with_index.flat_map do |entry, ordinal|
            name = entry.is_a?(Hash) ? entry["name"] : nil
            cited(entry, schema, where: "numbers #{name.inspect}", relation:, id: Facts.id(:objects_numbers, name.to_s),
                                 ordinal:)
          end
        end
      end

      # The fact of a cited record: relation's row of id with the record's
      # keys as its columns (the columns schema declares but
      # ObjectsTable::ADDED, which extra and id give), and its citation. The
      # record holds no other key.
      def cited(record, schema, where:, relation:, id:, **extra)
        columns = schema.fetch(relation).keys - ObjectsTable::ADDED
        expect(record, where, [*columns.map(&:to_s), "citation"])
        [Facts.fact(relation, id:, **extra, **columns.to_h { [_1, record[_1.to_s]] }), cite(id, record["citation"])]
      end

      # A value of the project's vocabulary (an action, a kind, a cell name)
      # as a symbol; anything but a string is left for the writer to refuse.
      def vocabulary(value) = value.is_a?(String) ? value.to_sym : value

      def cite(id, citation)
        raise ExtractError, "objects #{id}: citation #{citation.inspect}" unless citation.is_a?(Hash) &&
                                                                                 citation.keys.sort == CITATION

        Facts.cite(id, citation)
      end

      def list(value, where)
        return value if value.is_a?(Array)

        raise ExtractError, "objects #{where}: #{value.inspect} is not a list"
      end

      # record is a Hash holding every key of keys, and of optional only.
      def expect(record, where, keys, optional: [])
        raise ExtractError, "objects #{where}: #{record.inspect} is not an object" unless record.is_a?(Hash)

        missing = keys - record.keys
        extra = record.keys - keys - optional
        return if missing.empty? && extra.empty?

        raise ExtractError, "objects #{where}: no rule takes #{extra.join(', ')}" unless extra.empty?

        raise ExtractError, "objects #{where}: lacks #{missing.join(', ')}"
      end

      private_class_method :sections, :digests, :citations, :region_lists, :site, :dispatch, :entry,
                           :ordered, :executes_next, :array_entry, :sizes, :size, :size_counts, :size_parts, :symbol, :cell,
                           :strings, :numbers, :cited, :vocabulary, :cite, :list, :expect
    end
  end
end
