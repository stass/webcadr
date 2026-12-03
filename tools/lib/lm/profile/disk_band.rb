# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The layout of a saved band's data, the part of the disk table's band
    # section that DISK-RESTORE (sys/ucadr/uc-cold-disk.lisp) reads by:
    #
    # * system_communication_address: where the restore reads the
    #   system-communication words, (PLUS address (EVAL %SYS-COM-...)).
    # * layouts: the band-format values the restore dispatches on, compared
    #   with the whole word, and the routine each selects. Each must be a
    #   format DESCRIBE-PARTITION also tests.
    # * low_pages: the blocks the restore skips before the regions, which
    #   hold virtual pages 0 up to low_pages; first_region: the region
    #   number the restore's walk starts at.
    # * page_field: the address field a region's origin and its rounded
    #   free pointer are read through (VMA-PAGE-ADDR-PART, uc-page-fault);
    #   page_round: what the walk adds to a free pointer before that.
    # * table_window: the virtual pages the restore reads straight from the
    #   band's blocks to find the region tables: from
    #   END-OF-MICRO-CODE-SYMBOL-AREA (uc-parameters) up to
    #   INC-BAND-BITMAP-BUFFER-PAGE-ORIGIN.
    # * areas: the region numbers (positions in qcom's AREA-LIST) of the
    #   system-communication area, the microcode's area and the four region
    #   tables; origin_pointer: the system-communication word holding the
    #   REGION-ORIGIN table's address; pointer_field: %%Q-POINTER.
    # * space_type: the region-bits field the walk tests, the code of a
    #   free region and the space-type codes (Q-REGION-BITS-VALUES).
    # * incremental: the blocks and word an incremental band keeps its base
    #   band, check page and bitmap in (the INC-BAND- assignments).
    module DiskBand
      COLD_DISK = "sys/ucadr/uc-cold-disk.lisp"
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      PAGE_FAULT = "sys/ucadr/uc-page-fault.lisp"
      # The microcode assembler reads in base 8 (Isa); uc-cold-disk and
      # uc-page-fault have no Base attribute.
      SOURCES = [COLD_DISK, PARAMETERS, PAGE_FAULT].to_h { [_1, { base: 8 }] }.freeze

      Sym = LispReader::Sym
      List = LispReader::List
      Int = LispReader::Int

      # The restore routine each dispatched format selects, by its label.
      LAYOUTS = { "DISK-RESTORE-REGIONWISE" => "regionwise", "DISK-RESTORE-INCREMENTAL" => "incremental" }.freeze
      # What the band layout uses each area for, by its AREA-LIST name.
      AREAS = { "SYSTEM-COMMUNICATION-AREA" => "system_communication", "MICRO-CODE-SYMBOL-AREA" => "microcode",
                "REGION-ORIGIN" => "origin", "REGION-LENGTH" => "length", "REGION-BITS" => "bits",
                "REGION-FREE-POINTER" => "free_pointer" }.freeze
      INCREMENTAL = { "INC-BAND-BASE-DATA-PAGE" => "base_data_block", "INC-BAND-BITMAP-SIZE-INDEX" => "bitmap_size_word",
                      "INC-BAND-BASE-FREE-POINTERS-PAGE" => "base_free_pointers_block",
                      "INC-BAND-BITMAP-PAGE" => "bitmap_block" }.freeze
      WINDOW_FIRST = "END-OF-MICRO-CODE-SYMBOL-AREA"
      WINDOW_END = "INC-BAND-BITMAP-BUFFER-PAGE-ORIGIN"
      PAGE_FIELD = "VMA-PAGE-ADDR-PART"
      ORIGIN_POINTER = "%SYS-COM-AREA-ORIGIN-PNTR"
      SPACE_TYPE = "%%REGION-SPACE-TYPE"
      SPACE_FREE = "%REGION-SPACE-FREE"
      SPACE_PREFIX = "%REGION-SPACE-"
      # Bounds a hostile source must not exceed: block and page numbers and
      # word indexes are below 2**16, fields lie within a 32-bit word.
      SMALL = (0...(1 << 16))
      WORD = (0...(1 << 32))
      WORD_BITS = 32

      module_function

      # The layout keys of the band section. constants is qcom, com the
      # SYSTEM-COMMUNICATION-AREA-QS entries by name, formats the formats
      # DESCRIBE-PARTITION tests.
      def extract(constants, cold_disk, parameters, page_fault, com:, formats:)
        items = Profile.microcode_items(cold_disk)
        field_values = Profile.alternating(constants, "Q-FIELD-VALUES").fetch("entries")
        { "system_communication_address" => system_communication_address(cold_disk, items),
          "layouts" => layouts(cold_disk, items, formats:),
          "low_pages" => low_pages(cold_disk, items),
          "first_region" => first_region(cold_disk, items),
          "page_field" => page_field(page_fault),
          "page_round" => page_round(cold_disk, items),
          "pointer_field" => pointer_field(constants, field_values),
          "table_window" => table_window(cold_disk, items, parameters),
          "areas" => areas(constants),
          "origin_pointer" => origin_pointer(constants, com),
          "space_type" => space_type(constants, cold_disk, items),
          "incremental" => incremental(cold_disk, items) }.tap { check_round(_1, cold_disk) }
      end

      # Every (PLUS address (EVAL %SYS-COM-name)) the restore code reads
      # through gives the same address.
      def system_communication_address(file, items)
        found = items.flat_map { nodes(_1) }.filter_map do |node|
          case node
          in List[items: [Sym[name: "PLUS"], Int[value: SMALL => value],
                          List[items: [Sym[name: "EVAL"], Sym[name: /\A%SYS-COM-/]]]]]
            [value, node]
          else nil
          end
        end
        values = found.map(&:first).uniq
        raise ExtractError, "#{file.path}: system-communication addresses #{values.inspect}, expected one" unless values.size == 1

        { "value" => values.first, "citation" => file.cite(found.first.last) }
      end

      # (JUMP-EQUAL MD (A-CONSTANT value) routine), one for each routine.
      def layouts(file, items, formats:)
        found = items.filter_map do |item|
          case item
          in List[items: [Sym[name: "JUMP-EQUAL"], Sym[name: "MD"],
                          List[items: [Sym[name: "A-CONSTANT"], Int[value: WORD => value]]], Sym[name: label]]]
            { "value" => value, "layout" => LAYOUTS.fetch(label), "label" => label, "citation" => file.cite(item) } if LAYOUTS.key?(label)
          else nil
          end
        end
        unless found.map { _1.fetch("label") }.sort == LAYOUTS.keys.sort
          raise ExtractError, "#{file.path}: the restore does not dispatch once to each of #{LAYOUTS.keys.join(", ")}"
        end
        tested = formats.map { _1.fetch("value") }
        stray = found.find { !tested.include?(_1.fetch("value")) }
        raise ExtractError, "#{file.path}: format #{stray.fetch("value")} is not one DESCRIBE-PARTITION tests" if stray

        found
      end

      # ((M-I) ADD M-I (A-CONSTANT n)) at DISK-RESTORE-REGIONWISE: the band
      # blocks before the regions.
      def low_pages(file, items) =
        one(file, items, label: "DISK-RESTORE-REGIONWISE", what: "low-page skips", range: SMALL) do
          constant(_1, dest: "M-I", add: true)
        end

      # ((M-AP) (A-CONSTANT n)) at DISK-RESTORE-REGIONWISE-SUBR.
      def first_region(file, items) =
        one(file, items, label: "DISK-RESTORE-REGIONWISE-SUBR", what: "first regions", range: SMALL) do
          constant(_1, dest: "M-AP", add: false)
        end

      # ((MD) ADD MD (A-CONSTANT n)) at DISK-RR-1, whose two other loads of
      # a region word take its page field.
      def page_round(file, items)
        round = one(file, items, label: "DISK-RR-1", what: "free-pointer roundings", range: WORD) do
          constant(_1, dest: "MD", add: true)
        end
        pages = block(file, items, "DISK-RR-1").count { _1 in List[items: [List, Sym[name: "LDB"], Sym[name: PAGE_FIELD], *]] }
        raise ExtractError, "#{file.path}: DISK-RR-1 takes #{pages} page fields, expected 2" unless pages == 2

        round
      end

      # (DEF-DATA-FIELD VMA-PAGE-ADDR-PART size position).
      def page_field(file)
        found = Profile.microcode_items(file).select { _1 in List[items: [Sym[name: "DEF-DATA-FIELD"], Sym[name: PAGE_FIELD], *]] }
        case found
        in [List[items: [_, _, Int[value: size], Int[value: position]], tail: nil] => item]
          raise ExtractError, "#{file.path}:#{item.line}: #{PAGE_FIELD} lies outside a word" unless field_fits?(position, size)

          { "name" => PAGE_FIELD, "position" => position, "size" => size, "citation" => file.cite(item) }
        else raise ExtractError, "#{file.path}: #{found.size} (DEF-DATA-FIELD #{PAGE_FIELD} size position), expected 1"
        end
      end

      def pointer_field(file, field_values)
        entry = field_values.find { _1.fetch("name") == "%%Q-POINTER" }
        raise ExtractError, "#{file.path}: %%Q-POINTER is not in Q-FIELD-VALUES" unless entry

        entry.slice("name", "position", "size", "citation")
      end

      def table_window(file, items, parameters)
        first = assigned(parameters, Profile.microcode_items(parameters), [WINDOW_FIRST]).fetch(WINDOW_FIRST)
        ending = assigned(file, items, [WINDOW_END]).fetch(WINDOW_END)
        unless first.fetch("value") < ending.fetch("value")
          raise ExtractError, "#{file.path}: the region-table window #{first.fetch("value")}...#{ending.fetch("value")} is empty"
        end

        { "first_page" => first.fetch("value"), "end_page" => ending.fetch("value"),
          "first_citation" => first.fetch("citation"), "end_citation" => ending.fetch("citation") }
      end

      # A fixed area's region number is its position in AREA-LIST.
      def areas(file)
        list = Profile.defconst_list(file, "AREA-LIST").items
        AREAS.map do |name, role|
          at = list.each_index.select { list[_1] in Sym[name: ^name] }
          raise ExtractError, "#{file.path}: AREA-LIST names #{name} #{at.size} times, expected 1" unless at.size == 1

          { "name" => name, "role" => role, "region" => at.first, "citation" => file.cite(list[at.first]) }
        end
      end

      def origin_pointer(file, com)
        entry = com.fetch(ORIGIN_POINTER) { raise ExtractError, "#{file.path}: #{ORIGIN_POINTER} is not a system-communication word" }
        { "name" => ORIGIN_POINTER, "word" => entry.fetch("code"), "citation" => entry.fetch("citation") }
      end

      # The field from Q-REGION-BITS-VALUES, checked to be the one DISK-RR-1
      # loads through (LISP-BYTE %%REGION-SPACE-TYPE).
      def space_type(file, cold_disk, items)
        entries = Profile.alternating(file, "Q-REGION-BITS-VALUES").fetch("entries")
        field = entries.find { _1.fetch("name") == SPACE_TYPE }
        free = entries.find { _1.fetch("name") == SPACE_FREE }
        raise ExtractError, "#{file.path}: Q-REGION-BITS-VALUES lacks #{SPACE_TYPE} or #{SPACE_FREE}" unless field && free
        unless block(cold_disk, items, "DISK-RR-1").any? { nodes(_1).any? { |node| node in List[items: [Sym[name: "LISP-BYTE"], Sym[name: SPACE_TYPE]]] } }
          raise ExtractError, "#{cold_disk.path}: DISK-RR-1 does not test #{SPACE_TYPE}"
        end

        kinds = entries.select { _1.fetch("name").start_with?(SPACE_PREFIX) }
                       .map { _1.slice("name", "value", "citation") }
        { "position" => field.fetch("position"), "size" => field.fetch("size"), "free" => free.fetch("value"),
          "citation" => field.fetch("citation"), "free_citation" => free.fetch("citation"), "kinds" => kinds }
      end

      def incremental(file, items)
        assigned(file, items, INCREMENTAL.keys).to_h { |name, entry| [INCREMENTAL.fetch(name), entry] }
      end

      # The one (ASSIGN name value) of each name among forms, a small value.
      def assigned(file, forms, names)
        names.to_h do |name|
          found = forms.select { _1 in List[items: [Sym[name: "ASSIGN"], Sym[name: ^name], *]] }
          case found
          in [List[items: [_, _, Int[value: SMALL => value]], tail: nil] => item]
            [name, { "value" => value, "citation" => file.cite(item) }]
          else raise ExtractError, "#{file.path}: #{found.size} (ASSIGN #{name} value) with a small value, expected 1"
          end
        end
      end

      # The rounding must make a free pointer's page field its page count.
      def check_round(layout, file)
        expected = (1 << layout.dig("page_field", "position")) - 1
        return if layout.dig("page_round", "value") == expected

        raise ExtractError, "#{file.path}: free pointers are rounded by #{layout.dig("page_round", "value")}, not #{expected}"
      end

      # The one item of label's block (up to the next label) the block maps
      # to a value.
      def one(file, items, label:, what:, range:, &match)
        found = block(file, items, label).filter_map { |item| match.call(item)&.then { [_1, item] } }
        raise ExtractError, "#{file.path}: #{found.size} #{what} at #{label}, expected 1" unless found.size == 1

        value, item = found.first
        raise ExtractError, "#{file.path}:#{item.line}: #{what}: #{value} is out of range" unless range.cover?(value)

        { "value" => value, "citation" => file.cite(item) }
      end

      # n when item loads the constant n into dest: ((dest) ADD dest
      # (A-CONSTANT n)) when add, ((dest) (A-CONSTANT n)) otherwise.
      def constant(item, dest:, add:)
        case [item, add]
        in [List[items: [List[items: [Sym[name: ^dest]]], Sym[name: "ADD"], Sym[name: ^dest],
                         List[items: [Sym[name: "A-CONSTANT"], Int[value:]]]]], true]
          value
        in [List[items: [List[items: [Sym[name: ^dest]]], List[items: [Sym[name: "A-CONSTANT"], Int[value:]]]]], false]
          value
        else nil
        end
      end

      def block(file, items, label) =
        items.drop(Profile.label_index(file, items, label:) + 1).take_while { !_1.is_a?(Sym) }

      def field_fits?(position, size) = size.positive? && position >= 0 && position + size <= WORD_BITS

      def nodes(form) = [].tap { |out| Profile.each_node(form) { |node, _| out << node } }

      private_class_method :system_communication_address, :layouts, :low_pages, :first_region, :page_round,
                           :page_field, :pointer_field, :table_window, :areas, :origin_pointer, :space_type,
                           :incremental, :assigned, :check_round, :one, :constant, :block, :field_fits?, :nodes
    end
  end
end
