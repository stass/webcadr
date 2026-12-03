# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"

module LM
  module Catalog
    # A histogram written by tools/trace-histogram: instruction words with
    # their boot and Listener counts. words maps each executed word to
    # {"boot" => n, "listener" => m}.
    Histogram = Data.define(:listener_from, :digest, :words) do
      # Reads the histogram text, checking that the words are distinct,
      # sorted and 16 bits, and that they add up to the header's totals.
      def self.parse(text)
        raise Error, "histogram: not ASCII text" unless text.ascii_only?
        raise Error, "histogram: not a trace-histogram 1 file" unless text.start_with?("# trace-histogram 1\n")

        header = text.lines.take_while { _1.start_with?("#") }
        body = text.lines.drop(header.size)
        listener_from = header_value(header, /\A# listener phase from count (\d+)$/).to_i
        digest = header_value(header, /\A# last digest: (.+)$/)
        totals = header_value(header, /\A# instructions: boot (\d+) listener (\d+)$/, all: true).map(&:to_i)
        words = body.to_h { parse_line(_1) }
        raise Error, "histogram: words repeat or are out of order" unless words.keys == words.keys.sort && words.size == body.size
        raise Error, "histogram: counts do not add up to the header's totals" unless
          %w[boot listener].map { |phase| words.values.sum { _1.fetch(phase) } } == totals

        new(listener_from:, digest:, words:)
      end

      def self.header_value(header, pattern, all: false)
        match = header.lazy.filter_map { pattern.match(_1) }.first
        raise Error, "histogram: no header #{pattern.source}" unless match

        all ? match.captures : match[1]
      end

      def self.parse_line(line)
        word, boot, listener = line.split
        raise Error, "histogram: bad line #{line.chomp.inspect}" unless
          line.match?(/\A[0-7]{6} \d+ \d+\n?\z/) && Integer(word, 8) < (1 << 16)

        [Integer(word, 8), {"boot" => Integer(boot, 10), "listener" => Integer(listener, 10)}]
      end
      private_class_method :header_value, :parse_line
    end
  end
end
