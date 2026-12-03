# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # The reader of an adapter trace (docs/reference.md, Trace file;
  # docs/fixtures.md section 4 for the event lines), shared by the tools
  # that read one. A trace is untrusted input: every line must end in a
  # newline within LINE_LIMIT bytes and be one of the four kinds below,
  # every field must fit its width, the counts must not go back, and a
  # trace has at most LINE_COUNT_LIMIT lines. The reader holds one line
  # at a time, so a trace can be streamed.
  module Trace
    # A trace the reader refuses.
    class FormatError < Error; end

    # A `#` header line, newline removed.
    Header = Data.define(:text)
    # A full record `I count upc pc inst sp tos fp`: count decimal, the
    # rest octal, inst 16 bits and the others 32.
    Record = Data.define(:count, :upc, :pc, :inst, :sp, :tos, :fp)
    # An event line `X count kind` (docs/reference.md, Trace file). It
    # belongs to the gap between the records it sits in, not to its count.
    Event = Data.define(:count, :kind)
    # A digest line `D count digest`, the digest as its 16 hex digits.
    Digest = Data.define(:count, :digest)

    # Longer than any adapter line; a longer one is refused, not buffered.
    LINE_LIMIT = 256
    # Far above the S0.11 run's 345 million boundaries; bounds the work an
    # endless stream can cause.
    LINE_COUNT_LIMIT = 1 << 36
    COUNT_LIMIT = 1 << 64
    FIELD_LIMIT = 1 << 32
    INST_LIMIT = 1 << 16
    EVENT_KINDS = %w[disk device tick timer input pending].freeze

    COUNT = "(0|[1-9][0-9]{0,19})"
    FIELD = "([0-7]{1,11})"
    RECORD = /\AI #{COUNT} #{FIELD} #{FIELD} ([0-7]{1,6}) #{FIELD} #{FIELD} #{FIELD}\n\z/
    EVENT = /\AX #{COUNT} (#{EVENT_KINDS.join('|')})\n\z/
    DIGEST = /\AD #{COUNT} (\h{16})\n\z/
    HEADER = /\A#.*\n\z/

    # Yields each line of io parsed, or returns an Enumerator of them.
    # Record counts increase from 1; a trace from a run with fixture
    # windows has gaps between them. An event or digest line's count is
    # the boundaries dispatched when it was written, so it is not below
    # the count of any line before it, and a record after it counts higher.
    def self.each(io)
      return enum_for(:each, io) unless block_given?

      io.binmode
      last = 0
      lines = 0
      io.each_line("\n", LINE_LIMIT) do |text|
        raise FormatError, "more than #{LINE_COUNT_LIMIT} lines" if (lines += 1) > LINE_COUNT_LIMIT

        line = parse(text)
        case line
        when Record
          raise FormatError, "record #{line.count} follows count #{last}" unless line.count > last

          last = line.count
        when Event, Digest
          what = line.is_a?(Event) ? "event" : "digest"
          raise FormatError, "#{what} at count #{line.count} follows count #{last}" unless line.count >= last

          last = line.count
        end
        yield line
      end
    end

    # One line, newline included.
    def self.parse(text)
      raise FormatError, "unterminated line or one over #{LINE_LIMIT} bytes: #{text[0, 40].inspect}" unless
        text.end_with?("\n")

      case text
      when RECORD
        m = Regexp.last_match
        inst = Integer(m[4], 8)
        raise FormatError, "instruction #{m[4]} is wider than 16 bits" if inst >= INST_LIMIT

        # The fields in line order: count upc pc inst sp tos fp.
        Record.new(decimal(m[1]), octal(m[2]), octal(m[3]), inst, octal(m[5]), octal(m[6]), octal(m[7]))
      when EVENT then Event.new(count: decimal(Regexp.last_match(1)), kind: Regexp.last_match(2))
      when DIGEST then Digest.new(count: decimal(Regexp.last_match(1)), digest: Regexp.last_match(2))
      when HEADER then Header.new(text: text.chomp)
      else raise FormatError, "bad trace line #{text.chomp[0, 80].inspect}"
      end
    end

    def self.decimal(text)
      Integer(text, 10).tap { raise FormatError, "count #{text} is wider than 64 bits" if _1 >= COUNT_LIMIT }
    end

    def self.octal(text)
      Integer(text, 8).tap { raise FormatError, "field #{text} is wider than 32 bits" if _1 >= FIELD_LIMIT }
    end
    private_class_method :parse, :decimal, :octal
  end
end
