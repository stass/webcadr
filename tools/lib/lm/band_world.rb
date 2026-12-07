# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# A band of a disk image as the object walker reads it (tools/object-walk,
# tools/gen-function-names): the band's bytes by partition name, its words
# by virtual address, its regions' extents through the band's region
# tables and fixed area tables, and the addresses of the FEFs its live
# structure regions hold.

require_relative "band"
require_relative "disk"
require_relative "disk_label"
require_relative "fef"
require_relative "layout"
require_relative "objects"
require_relative "objects_table"
require_relative "word"

module LM
  module BandWorld
    PROFILE = File.expand_path("../../../profiles/100", __dir__)
    FEF_KIND = "%HEADER-TYPE-FEF"

    # One region's used words, origin...limit, and its representation type.
    Extent = Data.define(:number, :origin, :limit, :representation)

    # The band's region tables, found through the system communication area.
    class Regions
      def initialize(memory, disk:, layout:, bits:)
        band = disk.fetch("band")
        @memory, @layout, @bits = memory, layout, bits
        origins = layout.pointer.of(memory.call(band.dig("system_communication_address", "value") +
                                                band.dig("origin_pointer", "word")))
        @origin_of = ->(region) { layout.pointer.of(memory.call(origins + region)) }
        @tables = band.fetch("areas").to_h { [_1.fetch("role"), @origin_of.call(_1.fetch("region"))] }
      end

      def table(area) = @origin_of.call(area)

      def extent(number)
        origin = @origin_of.call(number)
        used = @layout.pointer.of(@memory.call(@tables.fetch("free_pointer") + number))
        Extent.new(number:, origin:, limit: origin + used,
                   representation: @bits.of(@memory.call(@tables.fetch("bits") + number)))
      end
    end

    # An opened band: its partition name, its words by address (raising
    # ObjectError for an address no page holds), the object layout, the
    # layout table, its region tables and its live regions' numbers.
    World = Data.define(:band, :memory, :layout, :layout_table, :regions, :live)

    module_function

    # The partition's bytes, checked to lie within the image.
    def band_bytes(io, label, name, block_bytes:)
      part = label.partitions.find { _1.name == name }
      raise Band::BandError, "no partition #{name.inspect}" unless part
      raise Band::BandError, "#{name.inspect} runs past the image" if part.start + part.size > label.image_blocks

      io.seek(part.start * block_bytes)
      bytes = io.read(part.size * block_bytes)
      raise Band::BandError, "short read of #{name.inspect}" unless bytes&.bytesize == part.size * block_bytes

      bytes
    end

    # The band named (the label's current band when nil) of the disk image io.
    def open(io, band: nil)
      disk = Disk.load(PROFILE).table
      layout = Objects::Layout.new(objects: ObjectsTable.load(PROFILE), word: Word.load(PROFILE), fef: Fef.load(PROFILE).table)
      layout_table = Layout.load(PROFILE)
      bits = Objects::Field.new(**layout_table.region_bits.entries
                                              .find { _1.name == "%%REGION-REPRESENTATION-TYPE" }.byte.to_h)
      label = DiskLabel.read(io, size: io.size, table: disk)
      name = band || label.fields.fetch("current_band")
      image = Band.decode(band_bytes(io, label, name, block_bytes: io.size / label.image_blocks), table: disk)
      memory = ->(address) { image.find_address(address) || raise(Objects::ObjectError, "no page at #{address.to_s(8)}") }
      World.new(band: name, memory:, layout:, layout_table:, regions: Regions.new(memory, disk:, layout:, bits:),
                live: image.regions.map(&:number))
    end

    def walk_region(world, extent) =
      Objects.walk(world.memory, world.layout, origin: extent.origin, limit: extent.limit,
                                               representation: extent.representation)

    # The extents of the world's live structure regions (the scavenger needs
    # no object boundaries in a list region, and the fixed list-represented
    # areas hold tables rather than lists).
    def structure_extents(world) =
      world.live.map { world.regions.extent(_1) }
           .select { world.layout.size_of("representation", _1.representation).fetch("kind") == "structure" }

    # Each live structure region's objects by region number, or the
    # ObjectError the walk refused it with (fixed table areas hold no objects).
    def structure_walks(world) =
      structure_extents(world).to_h do |extent|
        [extent.number, walk_region(world, extent)]
      rescue Objects::ObjectError => e
        [extent.number, e]
      end

    # The origin of the table that fixed area name holds (fixed area n is
    # region n, profiles/100/strata/layout.dl's layout_areas).
    def fixed_area_table(world, name)
      area = world.layout_table.areas.entries.find { _1.fixed && _1.name == name }
      raise Layout::Error, "the layout has no fixed area #{name}" unless area

      world.regions.table(area.number)
    end

    # The addresses of the FEFs the walked regions hold, ascending.
    def fef_addresses(walks) =
      walks.values.grep_v(Objects::ObjectError).flatten.select { _1.kind == FEF_KIND }.map(&:address).sort
  end
end
