# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require_relative "error"

module LM
  # The CADR microload format: the contents of a microcode partition such as
  # MCR1 and of a .mcr file such as the boot PROM sys/ubin/promh.mcr. The
  # facts, from the release (profiles/100/evidence/H12.md cites
  # them):
  #
  # * The load is a stream of 32-bit words. On disk a partition holds them
  #   least significant byte first; a .mcr file holds each as two 16-bit
  #   units, high half first, each unit least significant byte first
  #   (io/disk.lisp LOAD-MCR-FILE swaps the halves when it copies a file to
  #   a partition; MCR1 begins with sys/ubin/ucadr.mcr read this way).
  # * The stream is a list of sections, each opened by three words: the
  #   type, then two operands (ucadr/promh.text PROCESS-SECTION).
  #   1 I-memory: first address, count, then two words per control-store
  #     word, bits 47-32 first and bits 31-0 second.
  #   2 D-memory: first address, count, then one word per entry.
  #   3 main memory: a block count, the first block relative to the start of
  #     the stream, then one more word, the physical address of the first
  #     word. The blocks themselves are not part of the section.
  #   4 A-memory: first address, count, then one word per location. This
  #     section ends the load.
  #
  # The input is untrusted: every count, address and value is checked, the
  # stream and the number of sections are bounded, and a malformed load
  # fails as a FormatError.
  #
  # The writer (stream, file_bytes, partition_bytes) is the reader's
  # inverse; tools/uasm uses it to write assembled microprograms.
  module Microload
    class FormatError < Error; end

    # The memory sizes of profiles/100/cadr.json (its sizes table): words and
    # word width of each memory a load fills.
    MEMORIES = JSON.parse(File.read(File.expand_path("../../../profiles/100/cadr.json", __dir__)))
                   .fetch("sizes").to_h { [_1.fetch("name"), _1.slice("words", "word_bits").freeze] }.freeze

    IMEM_WORDS = MEMORIES.fetch("control_store").fetch("words")
    DMEM_WORDS = MEMORIES.fetch("dispatch_memory").fetch("words")
    AMEM_WORDS = MEMORIES.fetch("a_memory").fetch("words")
    MAIN_WORDS = MEMORIES.fetch("physical_memory").fetch("words")
    BLOCK_WORDS = 256
    # A microload partition is 148 blocks; this leaves room and still bounds
    # what a hostile stream can make the reader allocate.
    MAX_STREAM_WORDS = 1_024 * BLOCK_WORDS
    MAX_SECTIONS = 64
    # A stream word is 32 bits, a property of the format; a control-store
    # word takes two, its high bits in the first.
    WORD_LIMIT = 1 << 32
    DMEM_LIMIT = 1 << MEMORIES.fetch("dispatch_memory").fetch("word_bits")
    IMEM_WORD_LIMIT = 1 << MEMORIES.fetch("control_store").fetch("word_bits")
    IMEM_HIGH_LIMIT = IMEM_WORD_LIMIT / WORD_LIMIT
    TYPES = { 1 => :imem, 2 => :dmem, 3 => :main, 4 => :amem }.freeze
    SIZES = { imem: IMEM_WORDS, dmem: DMEM_WORDS, amem: AMEM_WORDS, main: MAIN_WORDS }.freeze
    LIMITS = { imem: IMEM_WORD_LIMIT, dmem: DMEM_LIMIT, amem: 1 << MEMORIES.fetch("a_memory").fetch("word_bits"),
               main: 1 << MEMORIES.fetch("physical_memory").fetch("word_bits") }.freeze

    # An I-, D- or A-memory section: kind :imem, :dmem or :amem, the first
    # address and the words loaded from it on.
    Section = Data.define(:kind, :address, :words)
    # A main-memory section: blocks of the stream from first_block on, loaded
    # at physical address.
    MainSection = Data.define(:blocks, :first_block, :address)
    # What a load puts in each memory: for imem, dmem, amem and main, a
    # frozen Hash from address to word holding the locations it loads.
    Image = Data.define(:imem, :dmem, :amem, :main)

    module_function

    # The word stream of a .mcr file's bytes.
    def file_words(bytes) =
      checked_words(bytes).unpack("v*").each_slice(2).map { |high, low| (high << 16) | low }

    # The word stream of a partition's bytes.
    def partition_words(bytes) = checked_words(bytes).unpack("V*")

    # The sections of a word stream, in load order, up to and including the
    # A-memory section that ends the load.
    def sections(words)
      cursor = Cursor.new(words)
      stream_blocks = words.size / BLOCK_WORDS
      read = []
      until read.last in Section[kind: :amem]
        raise FormatError, "no A-memory section within #{MAX_SECTIONS} sections" if read.size == MAX_SECTIONS

        read << read_section(cursor, stream_blocks:)
      end
      read.freeze
    end

    # The 16,384 control-store words the sections load, in address order;
    # a location no section loads is 0.
    def control_store(sections) = memory(sections, :imem)

    # The 2,048 dispatch-memory words the sections load, likewise.
    def dispatch_memory(sections) = memory(sections, :dmem)

    # The Image a word stream loads: each location some section loads, a
    # later section overwriting an earlier one as in control_store. The
    # main-memory words are the blocks the main sections name, read from the
    # stream itself, as the PROM reads them from the partition.
    def image(words)
      read = sections(words)
      Image.new(imem: loaded(read, :imem), dmem: loaded(read, :dmem), amem: loaded(read, :amem),
                main: main_loaded(read, words))
    end

    # The word stream that loads image (image of it gives back every word
    # of image, plus the zero fill described below), at most
    # MAX_STREAM_WORDS long so the reader accepts it: one I- or
    # D-memory section for each run of consecutive addresses, one main
    # section for each run of consecutive 256-word pages that hold a main
    # word, and the single A-memory section that ends the load, spanning the
    # lowest to the highest A address (from 0 with no words when the image
    # has none). Main sections come before the A section and their blocks
    # follow the section stream; the stream is zero-padded to whole blocks.
    # Locations inside a loaded A span or main page that the image does not
    # hold load as 0.
    def stream(image)
      check_image(image)
      pages = runs(image.main.keys.map { _1 / BLOCK_WORDS }.uniq)
      leading = runs(image.imem.keys).map { imem_section(image.imem, _1) } +
                runs(image.dmem.keys).map { [TYPES.key(:dmem), _1.begin, _1.size, *image.dmem.values_at(*_1)] }
      trailing = [amem_section(image.amem)]
      count = leading.size + pages.size + trailing.size
      raise FormatError, "image needs #{count} sections, more than #{MAX_SECTIONS}" if count > MAX_SECTIONS

      header_words = (leading + trailing).sum(&:size) + (4 * pages.size)
      total = (blocks_for(header_words) + pages.sum(&:size)) * BLOCK_WORDS
      raise FormatError, "image needs #{total} words, more than #{MAX_STREAM_WORDS}" if total > MAX_STREAM_WORDS

      header =leading + main_sections(pages, first_block: blocks_for(header_words)) + trailing
      padded(header.flatten) + pages.flat_map { page_words(image.main, _1) }
    end

    # The bytes of a .mcr file holding words (the inverse of file_words).
    def file_bytes(words) = words.flat_map { [_1 >> 16, _1 & 0xffff] }.pack("v*")

    # The bytes of a partition holding words (the inverse of partition_words).
    def partition_bytes(words) = words.pack("V*")

    private_class_method def checked_words(bytes)
      raise FormatError, "load of #{bytes.bytesize} bytes is not a whole number of words" unless (bytes.bytesize % 4).zero?
      raise FormatError, "load of #{bytes.bytesize / 4} words exceeds #{MAX_STREAM_WORDS}" if bytes.bytesize / 4 > MAX_STREAM_WORDS

      bytes.b
    end

    # Later sections overwrite earlier ones, as the PROM's loader does.
    private_class_method def memory(sections, kind)
      sections.grep(Section).select { _1.kind == kind }.each_with_object(Array.new(SIZES.fetch(kind), 0)) do |section, image|
        image[section.address, section.words.size] = section.words
      end
    end

    private_class_method def loaded(sections, kind) =
      sections.grep(Section).select { _1.kind == kind }
              .reduce({}) { |memory, section| memory.merge(located(section.words, section.address)) }.freeze

    private_class_method def main_loaded(sections, words) =
      sections.grep(MainSection)
              .map { located(words[_1.first_block * BLOCK_WORDS, _1.blocks * BLOCK_WORDS], _1.address) }
              .reduce({}, :merge).freeze

    private_class_method def located(words, address) = words.each.with_index(address).to_h { |word, at| [at, word] }

    private_class_method def check_image(image)
      image.to_h.each do |kind, memory|
        size = SIZES.fetch(kind)
        memory.each do |address, word|
          raise FormatError, "#{kind} address #{address} outside 0..#{size - 1}" unless (0...size).cover?(address)
          raise FormatError, "#{kind} word #{word} at #{address} exceeds its width" unless (0...LIMITS.fetch(kind)).cover?(word)
        end
      end
    end

    # The runs of consecutive integers in keys, as ranges in ascending order.
    private_class_method def runs(keys) = keys.sort.slice_when { _2 != _1 + 1 }.map { _1.first.._1.last }

    private_class_method def imem_section(imem, run) =
      [TYPES.key(:imem), run.begin, run.size, *imem.values_at(*run).flat_map { [_1 >> 32, _1 & (WORD_LIMIT - 1)] }]

    private_class_method def amem_section(amem)
      span = amem.empty? ? (0...0) : amem.keys.minmax.then { _1.._2 }
      [TYPES.key(:amem), span.begin, span.size, *span.map { amem.fetch(_1, 0) }]
    end

    # One main section per page run, its blocks following one another from
    # first_block on: a run's first block is first_block plus the sizes of
    # the runs before it.
    private_class_method def main_sections(pages, first_block:)
      starts = pages.map(&:size).reduce([first_block]) { |blocks, size| blocks + [blocks.last + size] }
      pages.zip(starts).map { |run, block| [TYPES.key(:main), run.size, block, run.begin * BLOCK_WORDS] }
    end

    private_class_method def page_words(main, pages) =
      ((pages.begin * BLOCK_WORDS)...((pages.end + 1) * BLOCK_WORDS)).map { main.fetch(_1, 0) }

    private_class_method def blocks_for(words) = (words + BLOCK_WORDS - 1) / BLOCK_WORDS

    private_class_method def padded(words) = words + Array.new((blocks_for(words.size) * BLOCK_WORDS) - words.size, 0)

    private_class_method def read_section(cursor, stream_blocks:)
      at = cursor.position
      type, first, second = cursor.take(3)
      case TYPES[type]
      in :imem then memory_section(:imem, first, cursor.take(2 * second).each_slice(2).map { imem_word(*_1, at:) }, at:)
      in :dmem then memory_section(:dmem, first, cursor.take(second).map { dmem_word(_1, at:) }, at:)
      in :amem then memory_section(:amem, first, cursor.take(second), at:)
      in :main then main_section(first, second, cursor.take(1).first, stream_blocks:, at:)
      in nil then raise FormatError, "word #{at}: unknown section type #{type}"
      end
    end

    private_class_method def memory_section(kind, address, words, at:)
      size = SIZES.fetch(kind)
      unless address < size && words.size <= size - address
        raise FormatError, "word #{at}: #{kind} section of #{words.size} words at #{address} exceeds #{size}"
      end

      Section.new(kind:, address:, words: words.freeze)
    end

    private_class_method def imem_word(high, low, at:)
      raise FormatError, "word #{at}: control-store high half #{high} exceeds #{IMEM_HIGH_LIMIT.bit_length - 1} bits" unless high < IMEM_HIGH_LIMIT

      (high << 32) | low
    end

    private_class_method def dmem_word(word, at:)
      raise FormatError, "word #{at}: dispatch word #{word} exceeds #{DMEM_LIMIT.bit_length - 1} bits" unless word < DMEM_LIMIT

      word
    end

    private_class_method def main_section(blocks, first_block, address, stream_blocks:, at:)
      unless first_block <= stream_blocks && blocks <= stream_blocks - first_block
        raise FormatError, "word #{at}: main-memory blocks #{first_block}+#{blocks} lie outside the #{stream_blocks}-block stream"
      end

      # A section of no blocks loads nothing; its address word may hold a
      # microcode version instead.
      unless blocks.zero? || address <= MAIN_WORDS - (blocks * BLOCK_WORDS)
        raise FormatError, "word #{at}: main-memory blocks #{blocks} at #{address} exceed #{MAIN_WORDS} words"
      end

      MainSection.new(blocks:, first_block:, address:)
    end

    # Reads a word stream front to back; reading past the end is a
    # FormatError, never a short array.
    class Cursor
      attr_reader :position

      def initialize(words)
        @words = words
        @position = 0
      end

      def take(count)
        unless count <= @words.size - @position
          raise FormatError, "word #{@position}: #{count} words wanted, #{@words.size - @position} left"
        end

        @words[@position, count].tap { @position += count }
      end
    end
  end
end
