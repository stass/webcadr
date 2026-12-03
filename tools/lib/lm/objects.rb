# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "bit_field"
require_relative "error"

module LM
  # Reads objects out of a band's memory with the objects table
  # (profiles/100/objects.json), the word table's fields and names
  # (word.json) and the FEF name word (fef.json): the regions of an area,
  # the object boundaries in a region, and a symbol's print name.
  #
  # Memory is a callable from a virtual address to its 32-bit word that
  # raises ObjectError when the band does not hold the address. The words
  # are untrusted: every chain is bounded by the regions that exist, every
  # object must end inside its region's used words, and a print name must
  # be a one-dimensional, undisplaced ART-STRING of at most MAX_NAME
  # characters. Names are returned as read; callers printing them escape
  # control bytes.
  module Objects
    class ObjectError < Error; end

    # A byte field of a word; from refuses a table entry whose field is not
    # inside a 32-bit word.
    Field = Data.define(:position, :size) do
      def self.from(entry)
        position, size = entry.fetch("position"), entry.fetch("size")
        raise ObjectError, "field #{entry["name"]} (#{position}, #{size}) is not inside a word" unless
          BitField.valid?(position, size)

        new(position:, size:)
      end

      def of(word) = (word >> position) & ((1 << size) - 1)
    end

    # Characters a string's word packs: one byte each, so at most four.
    STRING_PACKING = 1..4

    # An object a region walk found: its address, size kind (the objects
    # table's, or the header type's name for a header) and words.
    Item = Data.define(:address, :kind, :size)

    # The longest print name read, in characters.
    MAX_NAME = 1024
    # The most list elements a function name prints.
    MAX_ELEMENTS = 8

    # The facts a reader uses, gathered from the tables once.
    class Layout
      # The objects table sections that dispatch on a value.
      DISPATCHES = %w[representation list_words first_word header_types array_types].freeze

      attr_reader :pointer, :data_type, :cdr_code, :end_bit, :area_table, :thread_table,
                  :fef_name_word, :string_type, :per_word, :list_forward_words

      def initialize(objects:, word:, fef:)
        fields = word.values_at("q_fields", "header_fields", "array_fields").flat_map { _1.fetch("entries") }
                     .select { _1.key?("position") }.to_h { [_1.fetch("name"), Field.from(_1)] }
        @field = ->(name) { fields.fetch(name) { raise ObjectError, "word table lacks #{name}" } }
        @pointer, @data_type, @cdr_code = @field.call("%%Q-POINTER"), @field.call("%%Q-DATA-TYPE"), @field.call("%%Q-CDR-CODE")
        @types = word.dig("data_types", "entries").to_h { [_1.fetch("name"), _1.fetch("code")] }
        lists = objects.fetch("region_lists")
        @end_bit = Field.from(lists.fetch("end_bit"))
        @area_table, @thread_table = lists.fetch("area_table").fetch("area"), lists.fetch("thread_table").fetch("area")
        @dispatch = DISPATCHES.to_h { [_1, objects.fetch(_1)] }
        @sizes = objects.dig("sizes", "entries").to_h { [[_1.fetch("dispatch"), _1.fetch("target")], _1] }
        list = @sizes.values.find { _1.fetch("kind") == "list" }
        raise ObjectError, "objects table sizes no list region" unless list

        @list_forward_words = list.fetch("forward_words")
        @string_type, @per_word = objects.fetch("strings").values_at("array_type", "elements_per_q")
        raise ObjectError, "strings pack #{@per_word.inspect} characters per word" unless
          @per_word.is_a?(Integer) && STRING_PACKING.cover?(@per_word)

        check_packing(@dispatch.fetch("array_types"))
        @fef_name_word = fef.dig("header_words", "entries").find { _1.fetch("name") == "%FEFHI-FCTN-NAME" }&.fetch("code")
        raise ObjectError, "fef table lacks %FEFHI-FCTN-NAME" unless @fef_name_word
      end

      def field(name) = @field.call(name)
      def type(name) = @types.fetch(name) { raise ObjectError, "word table lacks #{name}" }

      # The size entry the dispatch table named section gives value: the
      # entry's kind and values, or a refusal for an illegal value.
      def size_of(section, value)
        table = @dispatch.fetch(section)
        entry = table.fetch("entries").find { _1.fetch("value") == value }
        raise ObjectError, "#{section} has no value #{value}" unless entry
        raise ObjectError, "#{section} value #{value} (#{entry["name"]}) is illegal" if entry.fetch("action") == "illegal"

        @sizes.fetch([table.fetch("dispatch"), entry["target"]]).merge("name" => entry["name"], "entry" => entry)
      end

      private

      # Every legal array type packs n > 0 elements per word or n < 0 words
      # per element; a missing, zero or non-integer value would leave the
      # size of its arrays undefined.
      def check_packing(array_types)
        bad = array_types.fetch("entries").find do
          _1.fetch("action") != "illegal" && !(_1["elements_per_q"].is_a?(Integer) && _1["elements_per_q"].nonzero?)
        end
        raise ObjectError, "array type #{bad["name"]} packs #{bad["elements_per_q"].inspect} per word" if bad
      end
    end

    module_function

    # The region numbers of area, in chain order, from the area and thread
    # tables at the addresses given. Each must be one of regions (the
    # band's live region numbers), at most once; the chain's end must name
    # area.
    def regions_of(memory, layout, area:, area_table:, thread_table:, regions:)
      word = memory.call(area_table + area)
      chain = []
      until layout.end_bit.of(word) == 1
        region = layout.pointer.of(word)
        raise ObjectError, "area #{area}: region #{region} is not a live region" unless regions.include?(region)
        raise ObjectError, "area #{area}: region #{region} repeats" if chain.include?(region)

        chain << region
        word = memory.call(thread_table + region)
      end
      ending = layout.pointer.of(word) & ~(1 << layout.end_bit.position)
      raise ObjectError, "area #{area}: chain ends with area #{ending}" unless ending == area

      chain
    end

    # The objects of the region whose used words are origin...limit, with
    # representation code representation, in address order. The last must
    # end exactly at limit.
    def walk(memory, layout, origin:, limit:, representation:)
      list = case layout.size_of("representation", representation).fetch("kind")
             in "list" then true
             in "structure" then false
             in other then raise ObjectError, "representation kind #{other}"
             end
      address = origin
      items = []
      while address < limit
        item = list ? list_item(memory, layout, address:, limit:) : structure_item(memory, layout, address:, limit:)
        items << item
        address += item.size
      end
      items
    end

    # A list object: words up to and including the first whose CDR code
    # ends it; a header-forward word ends it and counts forward_words.
    def list_item(memory, layout, address:, limit:)
      (address...limit).each do |at|
        word = memory.call(at)
        if layout.data_type.of(word) == layout.type("DTP-HEADER-FORWARD")
          return checked(Item.new(address:, kind: "list", size: at - address + layout.list_forward_words), limit)
        end
        next unless layout.size_of("list_words", layout.cdr_code.of(word)).fetch("kind") == "end"

        return Item.new(address:, kind: "list", size: at - address + 1)
      end
      raise ObjectError, "list at #{address.to_s(8)} runs past #{limit.to_s(8)}"
    end

    # A structure object, sized by its first word.
    def structure_item(memory, layout, address:, limit:)
      word = memory.call(address)
      size = layout.size_of("first_word", layout.data_type.of(word))
      item = case size.fetch("kind")
             when "symbol" then Item.new(address:, kind: "symbol", size: size.fetch("words"))
             when "header" then header_item(memory, layout, address:, word:)
             when "array" then Item.new(address:, kind: "array", size: array_words(memory, layout, address:, word:))
             when "instance" then instance_item(memory, layout, address:, word:, size:)
             when "header_forward" then forward_item(memory, layout, address:, limit:)
             when "body_forward" then body_item(memory, layout, address:, word:, limit:)
             else raise ObjectError, "#{size.fetch("name")} at #{address.to_s(8)} cannot start an object"
             end
      checked(item, limit)
    end

    def header_item(memory, layout, address:, word:)
      size = layout.size_of("header_types", layout.field("%%HEADER-TYPE-FIELD").of(word))
      words = case size.fetch("kind")
              when "fef" then layout.pointer.of(memory.call(address + size.dig("length_word", "word")))
              when "leader"
                leader = Field.from(size.fetch("length_field")).of(word)
                raise ObjectError, "empty array leader at #{address.to_s(8)}" if leader.zero?

                header = memory.call(address + leader)
                unless layout.data_type.of(header) == layout.type("DTP-ARRAY-HEADER")
                  raise ObjectError, "leader at #{address.to_s(8)} is not followed by an array header"
                end

                leader + array_words(memory, layout, address: address + leader, word: header)
              when "constant" then size.fetch("boxed", 0) + size.fetch("unboxed", 0)
              when "bignum" then Field.from(size.fetch("length_field")).of(word) + size.fetch("plus")
              else raise ObjectError, "header kind #{size.fetch("kind")} at #{address.to_s(8)}"
              end
      Item.new(address:, kind: size.fetch("name"), size: words)
    end

    # An array's words from its header word: header words, then the data
    # its type packs (n > 0 elements per word, n < 0 words per element).
    def array_words(memory, layout, address:, word:)
      long = layout.field("%%ARRAY-LONG-LENGTH-FLAG").of(word)
      length = long == 1 ? layout.pointer.of(memory.call(address + 1)) : layout.field("%%ARRAY-INDEX-LENGTH-IF-SHORT").of(word)
      header = layout.field("%%ARRAY-NUMBER-DIMENSIONS").of(word) + long
      return header + length if layout.field("%%ARRAY-DISPLACED-BIT").of(word) == 1

      per_q = layout.size_of("array_types", layout.field("%%ARRAY-TYPE-FIELD").of(word)).dig("entry", "elements_per_q")
      header + (per_q.positive? ? (length + per_q - 1) / per_q : length * -per_q)
    end

    def instance_item(memory, layout, address:, word:, size:)
      descriptor = layout.pointer.of(word)
      Item.new(address:, kind: "instance",
               size: layout.pointer.of(memory.call(descriptor + size.dig("size_word", "word"))))
    end

    # A forwarded structure: the header-forward word and the body-forward
    # words after it that point at it.
    def forward_item(memory, layout, address:, limit:)
      body = layout.type("DTP-BODY-FORWARD")
      size = 1 + ((address + 1)...limit).take_while do |at|
        word = memory.call(at)
        layout.data_type.of(word) == body && layout.pointer.of(word) == address
      end.size
      Item.new(address:, kind: "header_forward", size:)
    end

    # A forwarded structure starting below its header: the words up to the
    # header-forward word the first one points at, then that structure.
    def body_item(memory, layout, address:, word:, limit:)
      header = layout.pointer.of(word)
      unless (address + 1...limit).cover?(header) &&
             layout.data_type.of(memory.call(header)) == layout.type("DTP-HEADER-FORWARD")
        raise ObjectError, "body forward at #{address.to_s(8)} points at no header forward above it"
      end

      Item.new(address:, kind: "header_forward",
               size: header - address + forward_item(memory, layout, address: header, limit:).size)
    end

    def checked(item, limit)
      return item if item.size.positive? && item.address + item.size <= limit

      raise ObjectError, "#{item.kind} at #{item.address.to_s(8)} of #{item.size} words leaves its region " \
                         "(used words end at #{limit.to_s(8)})"
    end

    # The print name of the symbol at address.
    def print_name(memory, layout, symbol:)
      first = memory.call(symbol)
      raise ObjectError, "no symbol header at #{symbol.to_s(8)}" unless layout.data_type.of(first) == layout.type("DTP-SYMBOL-HEADER")

      header_address = layout.pointer.of(first)
      header = memory.call(header_address)
      unless layout.data_type.of(header) == layout.type("DTP-ARRAY-HEADER") &&
             layout.size_of("array_types", layout.field("%%ARRAY-TYPE-FIELD").of(header)).fetch("name") == layout.string_type &&
             layout.field("%%ARRAY-NUMBER-DIMENSIONS").of(header) == 1 &&
             layout.field("%%ARRAY-DISPLACED-BIT").of(header).zero?
        raise ObjectError, "symbol at #{symbol.to_s(8)}: print name at #{header_address.to_s(8)} is no simple string"
      end

      long = layout.field("%%ARRAY-LONG-LENGTH-FLAG").of(header)
      length = long == 1 ? layout.pointer.of(memory.call(header_address + 1)) : layout.field("%%ARRAY-INDEX-LENGTH-IF-SHORT").of(header)
      raise ObjectError, "symbol at #{symbol.to_s(8)}: print name of #{length} characters" if length > MAX_NAME

      data = header_address + 1 + long
      (0...length).map { |i| ((memory.call(data + (i / layout.per_word)) >> (8 * (i % layout.per_word))) & 0xff).chr }
                  .join.b
    end

    # The FEF at address's function name: a symbol's print name, or a list
    # of them (a function spec) read through CDR codes; other words print
    # as their data type and pointer.
    def function_name(memory, layout, fef:)
      printed_name(memory, layout, word: memory.call(fef + layout.fef_name_word), depth: 0)
    end

    def printed_name(memory, layout, word:, depth:)
      type, pointer = layout.data_type.of(word), layout.pointer.of(word)
      case type
      when layout.type("DTP-SYMBOL") then print_name(memory, layout, symbol: pointer)
      when layout.type("DTP-LIST") then depth.zero? ? "(#{elements(memory, layout, cell: pointer).join(" ")})" : "(...)"
      else "#<#{type} #{pointer.to_s(8)}>"
      end
    end

    # Up to MAX_ELEMENTS elements of the list at cell: CDR-NEXT goes on to
    # the next word, CDR-NORMAL takes the next word as the rest of the list,
    # anything else ends it.
    def elements(memory, layout, cell:)
      out = []
      while out.size < MAX_ELEMENTS
        word = memory.call(cell)
        out << printed_name(memory, layout, word:, depth: 1)
        case layout.size_of("list_words", layout.cdr_code.of(word)).fetch("name")
        when "CDR-NEXT" then cell += 1
        when "CDR-NORMAL"
          rest = memory.call(cell + 1)
          break unless layout.data_type.of(rest) == layout.type("DTP-LIST")

          cell = layout.pointer.of(rest)
        else break
        end
      end
      out
    end

    private_class_method :list_item, :structure_item, :header_item, :array_words, :instance_item, :forward_item, :body_item,
                         :checked, :printed_name, :elements
  end
end
