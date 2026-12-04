# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require_relative "error"

module LM
  # The layout of state image version 3 (docs/state-contract.md 2 and 3),
  # read from profiles/100/state-image.json and, for the device record,
  # devices.json devs (device contract 2). Every reader takes its field
  # tables from here: the C reader through the header gen/state_layout.rb
  # writes, the Ruby validator and the sample builder directly.
  #
  # Loading checks the layout file: every byte of a fixed layout lies in
  # exactly one field, every device block is an even number of u32, and
  # (check_contract) the contract's layout tables give the same offsets and
  # widths as the file.
  module StateLayout
    class LayoutError < Error; end

    KINDS = %w[value reserved checked any].freeze
    TYPE_BYTES = { "u8" => 1, "u16" => 2, "u32" => 4, "u64" => 8 }.freeze

    # One field of a fixed layout: count elements of size bytes each, of
    # type u8 to u64 (an integer) or bytes (a byte string).
    Field = Data.define(:name, :type, :offset, :size, :count, :kind, :mask, :rule) do
      def bytes = size * count
      def range = (offset...(offset + bytes))
    end

    # A fixed layout: its fields, expanded (a nested layout's fields carry
    # its name as prefix), its size, and where its record list starts.
    Layout = Data.define(:name, :fields, :bytes, :records, :table, :top)

    Records = Data.define(:offset, :layout)

    Section = Data.define(:tag, :layout, :optional, :devices)

    # One u32 field of a device block, word its index in the block's fields.
    DevsField = Data.define(:name, :word, :count, :mask, :reserved, :bounds)
    DevsBlock = Data.define(:tag, :device, :fields) do
      def field_words = fields.sum(&:count)
      def words = 2 + field_words
    end
    Devs = Data.define(:version, :blocks) do
      def bytes = 8 + (4 * blocks.sum(&:words))
    end

    Model = Data.define(:version, :sections, :layouts, :devs) do
      def layout(name) = layouts.fetch(name)
      def section(tag) = sections.find { _1.tag == tag }
    end

    module_function

    def load(profile_dir)
      state = JSON.parse(File.read(File.join(profile_dir, "state-image.json")))
      devices = JSON.parse(File.read(File.join(profile_dir, "devices.json")))
      build(state:, devices:)
    end

    def build(state:, devices:)
      raw = state.fetch("layouts")
      layouts = raw.keys.to_h { [_1, layout(_1, raw)] }
      sections = state.fetch("sections").map do |s|
        Section.new(tag: s.fetch("tag"), layout: s["layout"], optional: s.fetch("optional", false),
                    devices: s.key?("devices"))
      end
      Model.new(version: state.fetch("version"), sections:, layouts:, devs: devs(devices))
    end

    # Checks the contract's layout tables (sections 2 and 3) against the
    # model: the n-th table whose first column is Offset belongs to the
    # layout whose table is n, and each row's offset and width must be a
    # top-level field's, and every top-level field a row's.
    def check_contract(model, markdown)
      tables = offset_tables(markdown)
      documented = model.layouts.values.select(&:table).sort_by(&:table)
      unless tables.size == documented.size
        raise LayoutError, "the contract has #{tables.size} layout tables, the layout file #{documented.size}"
      end

      documented.zip(tables).each { |layout, rows| check_table(layout, rows) }
    end

    def layout(name, raw, seen = [])
      raise LayoutError, "layout #{name} contains itself" if seen.include?(name)

      spec = raw.fetch(name) { raise LayoutError, "no layout #{name}" }
      top = spec.fetch("fields").map { top_field(_1, raw, seen + [name]) }
      fields = top.flat_map { |f, nested| nested ? prefixed(nested, f) : [f] }
      records = spec["records"]&.then { Records.new(offset: _1.fetch("offset"), layout: _1.fetch("layout")) }
      bytes = records ? records.offset : fields.map { _1.range.end }.max
      check_coverage(name, fields, bytes)
      Layout.new(name:, fields:, bytes:, records:, table: spec["table"], top: top.map(&:first))
    end

    # A top-level field, and the nested layout it stands for, if any.
    def top_field(spec, raw, seen)
      name = spec.fetch("name")
      if spec.key?("layout")
        nested = layout(spec.fetch("layout"), raw, seen)
        field = Field.new(name:, type: "layout", offset: spec.fetch("offset"), size: nested.bytes, count: 1,
                          kind: "layout", mask: nil, rule: nil)
        return [field, nested]
      end

      kind = spec.fetch("kind")
      raise LayoutError, "field #{name}: unknown kind #{kind}" unless KINDS.include?(kind)

      [Field.new(name:, type: spec.fetch("type"), offset: spec.fetch("offset"), size: type_bytes(spec),
                 count: spec.fetch("count", 1),
                 kind:, mask: kind == "value" ? Integer(spec.fetch("mask"), 8) : nil, rule: spec["rule"]),
       nil]
    end

    def type_bytes(spec) =
      spec.fetch("type") == "bytes" ? spec.fetch("bytes") : TYPE_BYTES.fetch(spec.fetch("type"))

    def prefixed(nested, field) =
      nested.fields.map { _1.with(name: "#{field.name}_#{_1.name}", offset: _1.offset + field.offset) }

    # Every byte of 0...bytes in exactly one field.
    def check_coverage(name, fields, bytes)
      owners = Array.new(bytes) { [] }
      fields.each do |f|
        raise LayoutError, "layout #{name}: field #{f.name} ends past byte #{bytes}" if f.range.end > bytes

        f.range.each { owners[_1] << f.name }
      end
      owners.each_with_index do |names, at|
        raise LayoutError, "layout #{name}: byte #{at} is in no field" if names.empty?
        raise LayoutError, "layout #{name}: byte #{at} is in #{names.join(' and ')}" if names.size > 1
      end
    end

    def devs(devices)
      spec = devices.fetch("devs")
      by_name = devices.fetch("devices").to_h { [_1.fetch("name"), _1] }
      blocks = spec.fetch("blocks").map do |b|
        device = by_name.fetch(b.fetch("device"))
        block = DevsBlock.new(tag: b.fetch("tag"), device: device.fetch("name"),
                              fields: devs_fields(device.fetch("devs_fields")))
        raise LayoutError, "device block #{block.tag} is an odd number of u32" if block.words.odd?

        block
      end
      Devs.new(version: spec.fetch("version"), blocks:)
    end

    def devs_fields(specs)
      words = specs.map { _1.fetch("count", 1) }.each_with_object([0]) { |n, acc| acc << (acc.last + n) }
      specs.zip(words).map do |f, word|
        DevsField.new(name: f.fetch("name"), word:, count: f.fetch("count", 1), mask: Integer(f.fetch("mask"), 8),
                      reserved: f.fetch("reserved", false), bounds: f["bounds"])
      end
    end

    # The rows of every table whose first header cell is Offset, between
    # the contract's sections 2 and 4: [[offset, field cell], ...] each.
    def offset_tables(markdown)
      body = markdown[/^## 2\. .*?(?=^## 4\. )/m] or raise LayoutError, "the contract has no sections 2 and 3"
      body.lines.map(&:strip).chunk_while { _1.start_with?("|") && _2.start_with?("|") }
          .select { _1.first.match?(/\A\|\s*Offset\s*\|/) }
          .map { |rows| rows.drop(2).map { row_cells(_1) } }
    end

    def row_cells(line)
      offset, field = line.split("|").map(&:strip).reject(&:empty?)
      [Integer(offset.delete(","), 10), field]
    end

    def check_table(layout, rows)
      expected = layout.top.map { [_1.offset, _1.bytes] }
      expected << [layout.records.offset, :records] if layout.records
      # A section header's table ends with the payload that follows it.
      documented = rows.map { |offset, cell| [offset, cell_width(cell)] }
                       .reject { |offset, width| width == :payload && offset == layout.bytes }
      return if documented.sort_by(&:first) == expected.sort_by(&:first)

      raise LayoutError, "layout #{layout.name}: the contract's table gives #{documented.inspect}, " \
                         "the layout file #{expected.inspect}"
    end

    # A field cell's width in bytes: a leading type (u8 to u64, or n x
    # type), else the first byte count it states; a record list is :records.
    def cell_width(cell)
      case cell
      when /\A(\d+) x u(8|16|32|64)\b/ then Integer(Regexp.last_match(1)) * Integer(Regexp.last_match(2)) / 8
      when /\Au(8|16|32|64)\b/ then Integer(Regexp.last_match(1)) / 8
      when /\An \w+ records\b/ then :records
      when /\AThe payload\b/ then :payload
      when /(\d[\d,]*) bytes\b/ then Integer(Regexp.last_match(1).delete(","), 10)
      else raise LayoutError, "a contract layout row gives no width: #{cell}"
      end
    end

    private_class_method :layout, :top_field, :type_bytes, :prefixed, :check_coverage, :devs, :devs_fields,
                         :offset_tables, :row_cells, :check_table, :cell_width
  end
end
