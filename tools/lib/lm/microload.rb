# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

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
  module Microload
    class FormatError < Error; end

    IMEM_WORDS = 16_384
    DMEM_WORDS = 2_048
    AMEM_WORDS = 1_024
    BLOCK_WORDS = 256
    # A microload partition is 148 blocks; this leaves room and still bounds
    # what a hostile stream can make the reader allocate.
    MAX_STREAM_WORDS = 1_024 * BLOCK_WORDS
    MAX_SECTIONS = 64
    IMEM_HIGH_LIMIT = 1 << 16
    DMEM_LIMIT = 1 << 18
    TYPES = { 1 => :imem, 2 => :dmem, 3 => :main, 4 => :amem }.freeze
    SIZES = { imem: IMEM_WORDS, dmem: DMEM_WORDS, amem: AMEM_WORDS }.freeze

    # An I-, D- or A-memory section: kind :imem, :dmem or :amem, the first
    # address and the words loaded from it on.
    Section = Data.define(:kind, :address, :words)
    # A main-memory section: blocks of the stream from first_block on, loaded
    # at physical address.
    MainSection = Data.define(:blocks, :first_block, :address)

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
      raise FormatError, "word #{at}: control-store high half #{high} exceeds 16 bits" unless high < IMEM_HIGH_LIMIT

      (high << 32) | low
    end

    private_class_method def dmem_word(word, at:)
      raise FormatError, "word #{at}: dispatch word #{word} exceeds 18 bits" unless word < DMEM_LIMIT

      word
    end

    private_class_method def main_section(blocks, first_block, address, stream_blocks:, at:)
      unless first_block <= stream_blocks && blocks <= stream_blocks - first_block
        raise FormatError, "word #{at}: main-memory blocks #{first_block}+#{blocks} lie outside the #{stream_blocks}-block stream"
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
