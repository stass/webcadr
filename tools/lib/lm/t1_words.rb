# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require_relative "error"

module LM
  # The set of control-store words T1's module compiles, as the page's
  # Inside view reads it (docs/inside-view.md 7.2): MAGIC, then the
  # module's SHA-256 (the digest the asset manifest pins), then one bit a
  # word for the 16,384 words, word a at byte a / 8, bit a % 8 (least
  # significant first), set when T1 compiles the word. The set comes from
  # the emitter's report of that module (lm dev compile --report), a line
  # per compiled word.
  module T1Words
    MAGIC = "LMT1SET1".b
    WORDS = 1 << 14
    BYTES = MAGIC.bytesize + 32 + (WORDS / 8)
    # A report line: five octal digits, the word in 16, then the operations its step calls or "-".
    REPORT_LINE = /\A([0-7]{5}) [0-7]{16}(?: [!-~]+)+\z/

    class Error < LM::Error; end

    module_function

    # The set's bytes from the module's bytes and the report's text.
    def bytes(wasm:, report:) =
      MAGIC + Digest::SHA256.digest(wasm) + bitmap(addresses(report))

    # The compiled words' addresses, ascending, from the report; a report
    # with none is refused, since every module compiles some.
    def addresses(report)
      found = report.each_line(chomp: true).with_index(1).map { |line, n| address(line, n) }
      raise Error, "the report names no compiled word" if found.empty?

      found.each_cons(2).with_index(2) do |(before, after), n|
        raise Error, "report line #{n}'s address is not above the one before" unless after > before
      end
      found
    end

    def address(line, n)
      match = REPORT_LINE.match(line) || raise(Error, "report line #{n} is not an address, a word and its operations")
      Integer(match[1], 8).tap do
        raise Error, "report line #{n}'s address is beyond the control store" if _1 >= WORDS
      end
    end

    # One bit a word, least significant first.
    def bitmap(addresses) =
      addresses.each_with_object(Array.new(WORDS / 8, 0)) { |a, bytes| bytes[a / 8] |= 1 << (a % 8) }.pack("C*")

    private_class_method :address, :bitmap
  end
end
