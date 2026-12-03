# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # Counts the instruction words of an adapter trace by phase (see
  # tools/trace-histogram for the formats). The histogram, not the trace,
  # is what the repository keeps: it is a few thousand lines, and the
  # catalog generator decodes it with the profile tables, so a better
  # decoder needs no new run.
  module TraceHistogram
    # A trace the counter refuses.
    class FormatError < Error; end

    WORD_LIMIT = 1 << 16
    # Longer than any adapter line; a longer one is refused, not buffered.
    LINE_LIMIT = 256
    RECORD = /\AI (\d{1,20}) [0-7]+ [0-7]+ ([0-7]{1,6}) [0-7]+ [0-7]+ [0-7]+\n\z/
    DIGEST = /\AD (\d{1,20}) \h{16}\n\z/
    # An event line (trace version 2), one of the kinds the adapter writes:
    # counted by nothing here.
    EVENT = /\AX \d{1,20} (?:disk|device|tick|timer|input|pending)\n\z/

    # Reads every line of io and returns the histogram text. listener_from
    # is the first count of the Listener phase. The records must count 1,
    # 2, 3, ... and the last digest line, which the adapter writes at exit,
    # must carry the last record's count: a trace cut short between digest
    # lines, or one whose full records stop before the run does, is
    # refused. A trace cut just after a periodic digest line passes; compare
    # its last digest with the run's (evidence/S0.11.md does).
    def self.call(io, listener_from:)
      io.binmode
      boot = Array.new(WORD_LIMIT, 0)
      listener = Array.new(WORD_LIMIT, 0)
      count = 0
      digest = nil
      io.each_line("\n", LINE_LIMIT) do |line|
        case line
        when RECORD
          n = Integer(Regexp.last_match(1), 10)
          word = Integer(Regexp.last_match(2), 8)
          raise FormatError, "record #{n} follows record #{count}" unless n == count + 1
          raise FormatError, "instruction #{Regexp.last_match(2)} is wider than 16 bits" if word >= WORD_LIMIT

          count = n
          (n < listener_from ? boot : listener)[word] += 1
        when DIGEST then digest = line
        when EVENT then nil
        when /\A#/ then nil
        else raise FormatError, "bad trace line #{line.chomp.inspect}"
        end
      end
      raise FormatError, "the trace ends without a digest line at its last record #{count}" unless
        digest && Integer(digest[DIGEST, 1], 10) == count

      render(boot, listener, digest: digest.chomp, listener_from:)
    end

    def self.render(boot, listener, digest:, listener_from:)
      header = [
        "# trace-histogram 1",
        "# last digest: #{digest}",
        "# listener phase from count #{listener_from}",
        "# instructions: boot #{boot.sum} listener #{listener.sum}",
        "# word boot listener"
      ]
      lines = boot.zip(listener).each_with_index.filter_map do |(b, l), word|
        format("%06o %d %d", word, b, l) unless (b + l).zero?
      end
      (header + lines).join("\n") << "\n"
    end
    private_class_method :render
  end
end
