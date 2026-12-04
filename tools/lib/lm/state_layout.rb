# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "set"
require_relative "datalog"
require_relative "devices"
require_relative "error"

module LM
  # The layout of state image version 3 (docs/state-contract.md 2 and 3),
  # read from the facts profiles/100/state-image.dl and, for the device
  # record, the devs relations of profiles/100/devices.dl (device contract
  # 2). Every reader takes its
  # field tables from here: the C reader through the header
  # gen/state_layout.rb writes, the Ruby validator and the sample builder
  # directly.
  #
  # Loading runs rules/state-image.dl over the facts in one run with the
  # device table (LM::Devices names its files), whose constraints check the
  # layouts (each byte in exactly one field, alignment, masks and kinds;
  # that file lists them all) and the device record (rules/devices.dl:
  # every block an even number of u32, masks within their widths, bounds
  # within their buffers), and whose derived relations give the layouts'
  # sizes and expansions and the record fields' words. check_contract
  # checks that the contract's layout tables give the same offsets and
  # widths as the facts.
  module StateLayout
    class LayoutError < Error; end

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

    # The relations the loader reads from the export of state-image.dl
    # under rules/state-image.dl, which checks them first, with their
    # columns (docs/profile-datalog.md section 4). size, kind, lsize, top
    # and flat are derived there, devs_start in rules/devices.dl; the rest
    # are the facts.
    COLUMNS = {
      "image_version" => { version: Integer },
      "section" => { tag: String, ordinal: Integer },
      "section_layout" => { tag: String, layout: String },
      "optional_section" => { tag: String },
      "devs_section" => { tag: String },
      "layout" => { name: String, ordinal: Integer },
      "lsize" => { layout: String, bytes: Integer },
      "contract_table" => { layout: String, table: Integer },
      "records" => { layout: String, offset: Integer, record: String },
      "field" => { layout: String, name: String, offset: Integer, type: String, count: Integer },
      "size" => { layout: String, name: String, bytes: Integer },
      "kind" => { layout: String, name: String, kind: String },
      "value" => { layout: String, name: String, mask: Integer },
      "checked" => { layout: String, name: String, rule: String },
      "top" => { layout: String, name: String, offset: Integer, bytes: Integer },
      "flat" => { layout: String, name: String, offset: Integer, leaf: String, field: String },
      "devs_record" => { version: Integer, reserved_words: Integer, design: String, statement: String },
      "devs_block" => { device: String, tag: String, ordinal: Integer },
      "devs_field" => { device: String, ordinal: Integer, name: String, count: Integer, width: Integer, mask: Integer,
                        rule: String },
      "devs_start" => { device: String, ordinal: Integer, word: Integer },
      "devs_reserved" => { device: String, field: String },
      "devs_bound" => { device: String, field: String, buffer: String, max: Integer }
    }.freeze

    # The relations state-image.dl states; every other relation the loader
    # reads is derived by the rules, so the facts cannot hold its rows.
    STATED = %w[image_version section section_layout optional_section devs_section layout contract_table records
                field byte_string nested value checked reserved any].freeze

    module_function

    # The model of profile_dir. A test passes facts, an edited copy of
    # state-image.dl, or devices, an edited copy of devices.dl.
    def load(profile_dir, facts: File.join(profile_dir, "state-image.dl"),
             devices: File.join(profile_dir, "devices.dl"))
      relations = Datalog.load(facts: [facts, *Devices.facts(profile_dir, devices:)],
                               rules: [File.join(profile_dir, "rules", "state-image.dl"), *Devices.rules(profile_dir)],
                               stated: STATED + Devices::STATED, columns: COLUMNS)
      build(relations)
    end

    # The model of the checked relations (COLUMNS). Each layout's members
    # (top) and expanded fields (flat) name the field rows they stand for,
    # which leaf_fields turns into Fields.
    def build(relations)
      leaves = leaf_fields(relations)
      bytes = column(relations, "lsize", :layout, :bytes)
      tables = column(relations, "contract_table", :layout, :table)
      records = relations.fetch("records").to_h { [_1[:layout], Records.new(offset: _1[:offset], layout: _1[:record])] }
      members = relations.fetch("top").group_by { _1[:layout] }
      expansions = relations.fetch("flat").group_by { _1[:layout] }
      layouts = relations.fetch("layout").sort_by { _1[:ordinal] }.to_h do |row|
        name = row[:name]
        layout = Layout.new(name:, fields: expanded(expansions.fetch(name), leaves), bytes: bytes.fetch(name),
                            records: records[name], table: tables[name], top: top_fields(members.fetch(name), leaves))
        [name, layout]
      end
      Model.new(version: relations.fetch("image_version").first[:version], sections: sections(relations), layouts:,
                devs: devs(relations))
    end

    # The value column of relation name's rows, by the value of key.
    def column(relations, name, key, value) = relations.fetch(name).to_h { [_1[key], _1[value]] }

    # Every field as its own layout states it, by [layout, name]; mask and
    # rule are nil unless the field is of kind value or checked.
    def leaf_fields(relations)
      by_field = ->(name, value) { relations.fetch(name).to_h { [[_1[:layout], _1[:name]], _1[value]] } }
      size, kind, mask, rule = { "size" => :bytes, "kind" => :kind, "value" => :mask, "checked" => :rule }
                               .map { |name, value| by_field.(name, value) }
      relations.fetch("field").to_h do |f|
        key = [f[:layout], f[:name]]
        [key, Field.new(name: f[:name], type: f[:type], offset: f[:offset], size: size.fetch(key), count: f[:count],
                        kind: kind.fetch(key), mask: mask[key], rule: rule[key])]
      end
    end

    # A layout's expanded fields in offset order: each is the leaf field
    # it stands for, renamed and moved to its place in the layout.
    def expanded(rows, leaves) =
      rows.sort_by { _1[:offset] }.map { leaves.fetch([_1[:leaf], _1[:field]]).with(name: _1[:name], offset: _1[:offset]) }

    # A layout's members in offset order: a field as itself, a nested
    # layout as one Field of type and kind "layout" spanning its bytes.
    def top_fields(rows, leaves) =
      rows.sort_by { _1[:offset] }.map do |m|
        leaves.fetch([m[:layout], m[:name]]) do
          Field.new(name: m[:name], type: "layout", offset: m[:offset], size: m[:bytes], count: 1, kind: "layout",
                    mask: nil, rule: nil)
        end
      end

    def sections(relations)
      layouts = column(relations, "section_layout", :tag, :layout)
      optional, devs = %w[optional_section devs_section].map { |name| relations.fetch(name).map { _1[:tag] } }
      relations.fetch("section").sort_by { _1[:ordinal] }.map do |s|
        Section.new(tag: s[:tag], layout: layouts[s[:tag]], optional: optional.include?(s[:tag]),
                    devices: devs.include?(s[:tag]))
      end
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

    # The device record: its blocks in payload order, each with its fields
    # in block order at the words devs_start derives.
    def devs(relations)
      words = relations.fetch("devs_start").to_h { [[_1[:device], _1[:ordinal]], _1[:word]] }
      reserved = relations.fetch("devs_reserved").to_set { [_1[:device], _1[:field]] }
      bounds = relations.fetch("devs_bound").to_h { [[_1[:device], _1[:field]], { "buffer" => _1[:buffer], "max" => _1[:max] }] }
      fields = relations.fetch("devs_field").group_by { _1[:device] }
      blocks = relations.fetch("devs_block").sort_by { _1[:ordinal] }.map do |b|
        device = b[:device]
        DevsBlock.new(tag: b[:tag], device:, fields: fields.fetch(device, []).sort_by { _1[:ordinal] }.map do |f|
          key = [device, f[:name]]
          DevsField.new(name: f[:name], word: words.fetch([device, f[:ordinal]]), count: f[:count], mask: f[:mask],
                        reserved: reserved.include?(key), bounds: bounds[key])
        end)
      end
      Devs.new(version: relations.fetch("devs_record").first[:version], blocks:)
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

    private_class_method :build, :column, :leaf_fields, :expanded, :top_fields, :sections, :devs,
                         :offset_tables, :row_cells, :check_table, :cell_width
  end
end
