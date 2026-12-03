# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # Decodes a saved band (a LOD partition's blocks) into the virtual pages
  # it holds, using only the band section of the profile's disk table
  # (profiles/100/disk.json; docs/band-format.md states the format). The
  # band is untrusted: every header word, table address, region extent and
  # block number is checked before use, every virtual page is placed at
  # most once, and the work is bounded by the band's size.
  #
  # A band block is one virtual page: block-words words, each least
  # significant byte first, as in DiskLabel.
  module Band
    class BandError < Error; end

    WORD_MASK = 0xffff_ffff
    BYTES_PER_WORD = 4

    # A region the band's region tables describe: its number, space-type
    # code, first virtual page, pages held in the band (from its free
    # pointer) and the page after its end (from its length).
    Region = Data.define(:number, :space_type, :origin_page, :pages, :end_page)

    # The region tables: the address of each (by role) and the number of
    # regions, one word each.
    Tables = Data.define(:bases, :count) do
      # The virtual pages the tables occupy, with position the page shift.
      def pages(position) = bases.values.flat_map { ((_1 >> position)..((_1 + count - 1) >> position)).to_a }.uniq
    end

    # A decoded band: the layout its format selects ("page_image",
    # "regionwise"), the header values by system-communication name (the
    # format as the whole word, the others as the table reads them), the
    # non-free regions, the band block of each virtual page, and the
    # blocks the layout consumed.
    Image = Data.define(:layout, :header, :regions, :page_blocks, :blocks_used, :bytes, :block_bytes) do
      # The word at virtual address address, or nil when the band does not
      # hold its page.
      def find_address(address) = find_word(*address.divmod(block_bytes / BYTES_PER_WORD))

      # Word index of virtual page page, or nil when the band does not
      # hold the page.
      def find_word(page, index)
        block = page_blocks[page]
        return nil unless block && (0...(block_bytes / BYTES_PER_WORD)).cover?(index)

        bytes.byteslice((block * block_bytes) + (index * BYTES_PER_WORD), BYTES_PER_WORD).unpack1("V")
      end
    end

    module_function

    # The image of the band whose blocks are bytes (the whole partition),
    # read by table, a parsed disk.json.
    def decode(bytes, table:)
      layout = Layout.new(table)
      unless (bytes.bytesize % layout.block_bytes).zero? && bytes.bytesize.positive?
        raise BandError, "band size #{bytes.bytesize} is not a whole number of #{layout.block_bytes}-byte blocks"
      end

      blocks = bytes.bytesize / layout.block_bytes
      raise BandError, "band of #{blocks} blocks exceeds #{layout.page_limit} pages" if blocks > layout.page_limit
      raise BandError, "band of #{blocks} blocks has no header block" unless layout.header_block < blocks

      header = header(bytes, layout:)
      kind = layout.layout_of(header.fetch(Layout::FORMAT))
      page_blocks = case kind
                    in "page_image" then page_image(header, blocks:, layout:)
                    in "regionwise" then regionwise(bytes, blocks:, layout:)
                    in "incremental"
                      raise BandError, "format #{header.fetch(Layout::FORMAT)} is an incremental band; " \
                                       "decoding it needs its base band and is not implemented"
                    end
      read = reader(bytes, page_blocks, layout:)
      Image.new(layout: kind, header:, regions: regions(read, tables(read, layout:), layout:), page_blocks:,
                blocks_used: page_blocks.empty? ? 0 : page_blocks.values.max + 1, bytes:, block_bytes: layout.block_bytes)
    end

    # The header block's words the table names; the format is kept whole,
    # because DISK-RESTORE compares the whole word.
    def header(bytes, layout:)
      words = bytes.byteslice(layout.header_block * layout.block_bytes, layout.block_bytes).unpack("V*")
      layout.header_words.to_h do |entry|
        word = words.fetch(entry.fetch("word"))
        value = case [entry.fetch("name"), entry.fetch("read")]
                in [Layout::FORMAT, _] then word
                in [_, "page_number"] then (word & layout.page_mask) >> layout.page_shift
                in [_, "low_halfword"] then word & 0xffff
                end
        [entry.fetch("name"), value]
      end
    end

    # Format 0 and any other unrecognized value: block v is virtual page v
    # for the valid size, or the whole band if that is smaller.
    def page_image(header, blocks:, layout:)
      count = [header.fetch(Layout::VALID_SIZE), blocks].min
      raise BandError, "page image holds no pages" unless count.positive?

      (0...count).to_h { [_1, _1] }.tap { layout.check_low_pages(_1) }
    end

    # The low pages, then each non-free region from first_region on, its
    # free-pointer pages in order. The region tables are read from the
    # table window, where the restore reads them (window page v at block
    # low_pages + v - first window page); the walk must place the tables'
    # pages on those same blocks, so the decoded image holds the tables it
    # was decoded by.
    def regionwise(bytes, blocks:, layout:)
      low = (0...layout.low_pages).to_h { [_1, _1] }
      window = layout.window_pages.to_h { [_1, layout.low_pages + _1 - layout.window_pages.first] }
      provisional = low.merge(window)
      if provisional.values.max >= blocks
        raise BandError, "band of #{blocks} blocks is shorter than its low pages and table window"
      end
      read = reader(bytes, provisional, layout:)
      tables = tables(read, layout:)
      placed = regions(read, tables, layout:).select { _1.number >= layout.first_region }
                                             .each_with_object(low.dup) { |region, map| place(region, map, blocks:, layout:) }
      moved = tables.pages(layout.page_position).find { placed[_1] != provisional[_1] }
      if moved
        raise BandError, "region-table page #{moved} is placed at block #{placed[moved].inspect}, " \
                         "not at block #{provisional[moved]} where the tables were read"
      end

      placed
    end

    # Adds region's pages to map, at the blocks after the last one placed.
    def place(region, map, blocks:, layout:)
      cursor = map.values.max + 1
      # The restore stops when the walk reaches the band's last block.
      if cursor + region.pages >= blocks
        raise BandError, "region #{region.number}: #{region.pages} pages at block #{cursor} run past the band's #{blocks - 1} usable blocks"
      end
      if region.origin_page + region.pages > layout.page_limit
        raise BandError, "region #{region.number}: pages #{region.origin_page}+#{region.pages} pass the address space"
      end

      region.pages.times do |offset|
        page = region.origin_page + offset
        raise BandError, "region #{region.number}: virtual page #{page} is placed twice" if map.key?(page)

        map[page] = cursor + offset
      end
    end

    # The region tables, read through reader (a virtual address to its
    # word). The REGION-ORIGIN table's address is in the
    # system-communication area; its own entry must point back at it, and
    # the REGION-LENGTH table follows it, so the gap is the number of
    # regions.
    def tables(reader, layout:)
      table = layout.pointer(reader.call(layout.system_communication_address + layout.origin_pointer_word))
      origin_of = ->(role) { layout.pointer(reader.call(table + layout.region_of(role))) }
      unless origin_of.call("origin") == table
        raise BandError, "REGION-ORIGIN entry #{origin_of.call("origin")} does not point at its own table #{table}"
      end

      count = origin_of.call("length") - table
      unless (layout.minimum_regions..layout.region_limit).cover?(count)
        raise BandError, "#{count} regions is outside #{layout.minimum_regions}..#{layout.region_limit}"
      end

      Tables.new(bases: Layout::TABLES.to_h { [_1, origin_of.call(_1)] }, count:)
    end

    # The non-free regions the tables describe.
    def regions(reader, tables, layout:) =
      (0...tables.count).filter_map { region(reader, tables.bases, number: _1, layout:) }

    def region(reader, bases, number:, layout:)
      word = ->(role) { reader.call(bases.fetch(role) + number) }
      type = layout.space_type(word.call("bits"))
      return nil if type == layout.free_space

      origin = layout.pointer(word.call("origin"))
      origin_page = origin >> layout.page_position
      pages = (layout.pointer(word.call("free_pointer")) + layout.page_round) >> layout.page_position
      # The restore keeps only page_field bits of each; refuse rather than wrap.
      unless origin_page < layout.page_limit && pages < layout.page_limit
        raise BandError, "region #{number}: origin page #{origin_page} or #{pages} pages is wider than the page field"
      end

      Region.new(number:, space_type: type, origin_page:, pages:,
                 end_page: (origin + layout.pointer(word.call("length")) + layout.page_round) >> layout.page_position)
    end

    # A virtual address's word through page_blocks; an address the map
    # does not hold is refused.
    def reader(bytes, page_blocks, layout:)
      lambda do |address|
        block = page_blocks[address >> layout.page_position]
        raise BandError, "address #{address.to_s(8)} (octal) is not in the band's pages" unless block

        bytes.byteslice((block * layout.block_bytes) + (layout.word_in_page(address) * BYTES_PER_WORD), BYTES_PER_WORD).unpack1("V")
      end
    end

    # The band section of the table, checked for the shapes the decoder
    # relies on before any band byte is read.
    class Layout
      FORMAT = "%SYS-COM-BAND-FORMAT"
      VALID_SIZE = "%SYS-COM-VALID-SIZE"
      TABLES = %w[origin length bits free_pointer].freeze
      ROLES = [*TABLES, "system_communication"].freeze
      SMALL = (0...(1 << 16))

      attr_reader :block_bytes, :header_block, :header_words, :page_mask, :page_shift, :low_pages, :first_region,
                  :page_position, :page_limit, :page_round, :window_pages, :system_communication_address,
                  :origin_pointer_word, :free_space

      def initialize(table)
        band = fetch(table, "band")
        words = integer(fetch(fetch(table, "block"), "words"), "block words", (1..SMALL.max))
        @block_bytes = words * BYTES_PER_WORD
        @header_block = small(fetch(fetch(band, "header_block"), "block"), "header block")
        @header_words = fetch(band, "words").map { header_word(_1, words) }
        missing = [FORMAT, VALID_SIZE] - @header_words.map { _1.fetch("name") }
        raise BandError, "table lacks header words #{missing.join(", ")}" unless missing.empty?
        number = fetch(band, "page_number")
        @page_mask = integer(fetch(number, "mask"), "page-number mask", 0..WORD_MASK)
        @page_shift = integer(fetch(number, "shift"), "page-number shift", 0..31)
        @formats = fetch(band, "layouts").to_h { [integer(fetch(_1, "value"), "format", 0..WORD_MASK), layout_name(_1)] }
        @low_pages = small(fetch(fetch(band, "low_pages"), "value"), "low pages")
        @first_region = small(fetch(fetch(band, "first_region"), "value"), "first region")
        @page_position, page_size = field(fetch(band, "page_field"), "page field")
        @page_limit = 1 << page_size
        @page_round = integer(fetch(fetch(band, "page_round"), "value"), "page rounding", 0..WORD_MASK)
        unless words == 1 << @page_position && @page_round == words - 1
          raise BandError, "page field and rounding do not match #{words}-word blocks"
        end

        @pointer_position, @pointer_size = field(fetch(band, "pointer_field"), "pointer field")
        window = fetch(band, "table_window")
        @window_pages = (small(fetch(window, "first_page"), "window")...small(fetch(window, "end_page"), "window"))
        @system_communication_address = small(fetch(fetch(band, "system_communication_address"), "value"), "address")
        @origin_pointer_word = integer(fetch(fetch(band, "origin_pointer"), "word"), "origin word", 0...words)
        @regions = fetch(band, "areas").to_h { [fetch(_1, "role"), small(fetch(_1, "region"), "region")] }
        raise BandError, "table names no #{(ROLES - @regions.keys).join(", ")} area" unless (ROLES - @regions.keys).empty?
        space = fetch(band, "space_type")
        @space_position, @space_size = field(space, "space-type field")
        @free_space = small(fetch(space, "free"), "free space type")
        check_shape
      end

      def layout_of(format) = @formats.fetch(format, "page_image")
      def region_of(role) = @regions.fetch(role)
      def pointer(word) = (word >> @pointer_position) & ((1 << @pointer_size) - 1)
      def word_in_page(address) = address & ((1 << @page_position) - 1)
      def space_type(word) = (word >> @space_position) & ((1 << @space_size) - 1)
      # The tables must hold every fixed region the layout names, and fit
      # in the table window (four tables of one word per region).
      def minimum_regions = [*@regions.values, @first_region].max + 1
      def region_limit = (@window_pages.size << @page_position) / TABLES.size

      # The system-communication page must be one of the pages decoded
      # before the region tables are read.
      def check_low_pages(page_blocks)
        page = @system_communication_address >> @page_position
        raise BandError, "system-communication page #{page} is not in the band" unless page_blocks.key?(page)
      end

      private

      def check_shape
        page = @system_communication_address >> @page_position
        unless page < @low_pages && @low_pages <= @window_pages.first && @window_pages.size.positive?
          raise BandError, "the low pages, system-communication page and table window are out of order"
        end
        raise BandError, "origin word passes the system-communication page" if (@system_communication_address & @page_round) + @origin_pointer_word >= (1 << @page_position)
      end

      def header_word(entry, words)
        integer(fetch(entry, "word"), "header word", 0...words)
        raise BandError, "unknown header read #{entry["read"].inspect}" unless %w[page_number low_halfword].include?(fetch(entry, "read"))
        raise BandError, "header word has no name" unless fetch(entry, "name").is_a?(String)

        entry
      end

      def layout_name(entry)
        name = fetch(entry, "layout")
        raise BandError, "unknown layout #{name.inspect}" unless %w[regionwise incremental].include?(name)

        name
      end

      def field(entry, what)
        position = integer(fetch(entry, "position"), what, 0..31)
        size = integer(fetch(entry, "size"), what, 1..(32 - position))
        [position, size]
      end

      def small(value, what) = integer(value, what, SMALL)

      def integer(value, what, range)
        return value if value.is_a?(Integer) && range.cover?(value)

        raise BandError, "table #{what} #{value.inspect} is not an integer in #{range}"
      end

      def fetch(hash, key)
        raise BandError, "table entry is not an object" unless hash.is_a?(Hash)

        hash.fetch(key) { raise BandError, "table lacks #{key}" }
      end
    end

    private_class_method :header, :page_image, :regionwise, :place, :tables, :regions, :region, :reader
  end
end
