# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require_relative "error"

module LM
  # Reads the label and partition table of a raw disk image using only the
  # layout in the profile's disk table (profiles/100/strata/disk.dl). The image
  # is untrusted: every word read is bounds-checked against the image and
  # the label, and only the label's blocks and band header blocks are read.
  # The table is checked for the shapes the reader relies on (Layout).
  #
  # A raw image holds block n at byte n * block-words * 4, each word's
  # bytes least significant first. Characters are taken low byte first,
  # as the table's word_encoding.character_order derives.
  module DiskLabel
    class LabelError < Error; end

    BYTES_PER_WORD = 4
    WORD_MASK = 0xffff_ffff
    # Bound on any word count or index the table gives.
    MAX_WORDS = 1 << 16

    Partition = Data.define(:name, :start, :size, :comment)
    # fields: label field name to value; partitions in label order;
    # image_blocks: whole blocks in the image.
    Label = Data.define(:fields, :partitions, :image_blocks)

    module_function

    # The label of the image open on io (size bytes long), read by table, a
    # the disk table LM::Disk loads.
    def read(io, size:, table:)
      layout = Layout.new(table)
      unless size.positive? && (size % layout.block_bytes).zero?
        raise LabelError, "image size #{size} is not a whole number of #{layout.block_bytes}-byte blocks"
      end

      image_blocks = size / layout.block_bytes
      words = layout.blocks.flat_map { read_block(io, _1, layout:, image_blocks:) }
      fields = layout.fields.to_h { [_1.fetch("field"), value(words, _1.fetch("word"), _1, layout:)] }
      check(words, fields, layout:)
      Label.new(fields:, partitions: partitions(words, fields, layout:), image_blocks:)
    end

    # The system-communication words the table's band section names, read
    # from partition's header block: name to value, a low halfword or a
    # page number (the word masked, then shifted right).
    def band_header(io, partition, image_blocks:, table:)
      layout = Layout.new(table)
      offset = layout.header_block
      unless offset < partition.size
        raise LabelError, "#{partition.name.inspect}: header block #{offset} is past the partition's #{partition.size} blocks"
      end

      words = read_block(io, partition.start + offset, layout:, image_blocks:)
      layout.band_words.to_h do |entry|
        word = words.fetch(entry.fetch("word"))
        [entry.fetch("name"), entry.fetch("read") == "page_number" ? (word & layout.mask) >> layout.shift : word & 0xffff]
      end
    end

    # The words of one block of the image.
    def read_block(io, block, layout:, image_blocks:)
      raise LabelError, "block #{block} is past the image's #{image_blocks} blocks" unless block < image_blocks

      io.seek(block * layout.block_bytes)
      bytes = io.read(layout.block_bytes)
      raise LabelError, "short read of block #{block}" unless bytes&.bytesize == layout.block_bytes

      bytes.unpack("V*")
    end

    # The release's own label tests: the check word, and each halfword
    # test READ-DISK-LABEL makes (the version is the low halfword of its
    # word, so only that half is compared).
    def check(words, fields, layout:)
      check = fields.fetch(layout.check_field)
      raise LabelError, "label check word is #{check.inspect}, not #{layout.check.inspect}" unless check == layout.check

      layout.read_checks.each do |test|
        halfword = (words.fetch(test.fetch("halfword") / 2) >> (16 * (test.fetch("halfword") % 2))) & 0xffff
        next if halfword == test.fetch("value")

        raise LabelError, "label halfword #{test.fetch("halfword")} is #{halfword}, not #{test.fetch("value")}"
      end
    end

    def partitions(words, fields, layout:)
      count, stride = fields.values_at(layout.count_field, layout.stride_field)
      first = layout.first_word
      unless stride.between?(layout.fixed_words, words.size) && count <= (words.size - first) / stride
        raise LabelError, "#{count} partition descriptors of #{stride} words do not fit the #{words.size}-word label"
      end

      Array.new(count) do |index|
        base = first + (index * stride)
        values = layout.partition_fields.to_h do |field|
          [field.fetch("field").to_sym, value(words, base + field.fetch("offset"), field, layout:, stride:)]
        end
        Partition.new(**values)
      end
    end

    # The value of a field at label word: a fixnum is the whole word; a
    # string its characters with trailing NULs dropped, as GET-DISK-STRING
    # returns them. A to_end string runs to the end of the descriptor.
    def value(words, word, field, layout:, stride: nil)
      return words.fetch(word) { raise LabelError, "label word #{word} is past the label" } if field.fetch("kind") == "fixnum"

      length = field["characters"] || ((stride - field.dig("to_end", "from_offset")) * BYTES_PER_WORD)
      count = (length + BYTES_PER_WORD - 1) / BYTES_PER_WORD
      raise LabelError, "label string at word #{word} runs past the label" if word + count > words.size

      words[word, count].pack("V*").byteslice(0, length).sub(/\0+\z/, "")
    end

    # The parts of the disk table the reader uses. Every one is checked
    # here, so a malformed table fails as a LabelError before any read.
    class Layout
      attr_reader :block_bytes, :blocks, :check, :read_checks, :fields, :check_field, :count_field, :stride_field,
                  :first_word, :partition_fields, :fixed_words, :header_block, :band_words, :mask, :shift

      def initialize(table)
        words = count(table.dig("block", "words"), "block words", from: 1)
        @block_bytes = words * BYTES_PER_WORD
        encoding = table.fetch("word_encoding")
        order = encoding.fetch("character_order").values_at("status", "value")
        unless order == %w[derived low_byte_first] && encoding["characters_per_word"] == BYTES_PER_WORD
          raise LabelError, "the disk table's word encoding is not 4 characters, low byte first (derived)"
        end

        label(table.fetch("label"))
        partitions(table.fetch("partition_table"))
        band(table.fetch("band"), block_words: words)
      rescue KeyError, TypeError, NoMethodError => e
        raise LabelError, "malformed disk table: #{e.message}"
      end

      private

      def label(label)
        @blocks = label.fetch("blocks").map { count(_1, "label block") }
        raise LabelError, "the disk table names no label blocks" if @blocks.empty?

        @check = label.dig("check", "value").then { _1.is_a?(String) ? _1 : raise(LabelError, "no check word") }
        @read_checks = label.fetch("read_checks").map do |test|
          count(test["halfword"], "checked halfword")
          count(test["value"], "checked halfword value", to: 0xffff)
          test
        end
        @fields = label.fetch("fields").map { field(_1, "word") }
        @check_field = name_at(label.dig("check", "word"))
      end

      def partitions(partitions)
        names = @fields.map { _1.fetch("field") }
        @count_field, @stride_field = partitions.values_at("count_field", "stride_field")
        raise LabelError, "the partition count or stride field is not a label field" unless (names & [@count_field, @stride_field]).size == 2

        @first_word = count(partitions.dig("first_word", "word"), "first descriptor word")
        @partition_fields = partitions.fetch("fields").map { field(_1, "offset") }
        unless @partition_fields.map { _1.fetch("field").to_sym }.sort == Partition.members.sort
          raise LabelError, "the descriptor fields are not #{Partition.members.join(", ")}"
        end

        @fixed_words = @partition_fields.map { _1.fetch("offset") + 1 }.max
      end

      def band(band, block_words:)
        @header_block = count(band.dig("header_block", "block"), "header block")
        @band_words = band.fetch("words").each { count(_1["word"], "band word", to: block_words - 1) }
        @mask = count(band.dig("page_number", "mask"), "page-number mask", to: WORD_MASK)
        @shift = count(band.dig("page_number", "shift"), "page-number shift", to: 31)
      end

      # A label field at key (word or offset): a fixnum, a string of
      # characters, or a string running to the descriptor's end.
      def field(field, key)
        count(field[key], "field #{key}")
        well_formed = case field["kind"]
                      when "fixnum" then true
                      when "string"
                        field["characters"] ? count(field["characters"], "string length") : field.dig("to_end", "from_offset") == field[key]
                      else false
                      end
        raise LabelError, "malformed field #{field["field"].inspect}" unless well_formed && field["field"].is_a?(String)

        field
      end

      def name_at(word) = @fields.find { _1.fetch("word") == word }&.fetch("field") || raise(LabelError, "no check field")

      def count(value, what, from: 0, to: MAX_WORDS)
        return value if value.is_a?(Integer) && value.between?(from, to)

        raise LabelError, "#{what} #{value.inspect} is not an integer in #{from}..#{to}"
      end
    end

    private_class_method :read_block, :check, :partitions, :value
  end
end
