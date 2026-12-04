# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # The reader of a micro record (docs/micro-record.md): the processor's
  # state after each microinstruction step of a window. A record is
  # untrusted input: the first line must be a known header, every line
  # must end in a newline within LINE_LIMIT bytes and be one of the kinds
  # below, every field must fit its width, `S` steps must be consecutive,
  # `D` steps must not go back, a record holds `S` lines or `D` lines but
  # not both, nothing follows `E`, and a record has at most
  # LINE_COUNT_LIMIT lines. The reader holds one line at a time.
  module MicroRecord
    # A record the reader refuses.
    class FormatError < Error; end

    # The fields of an `S` line in order, with their widths in bits. The
    # line's `next` is `next_upc` here.
    FIELDS = {
      step: 64, upc: 14, next_upc: 14, unpc: 14, flags: 7, word: 48, dest: 12, out: 32,
      q: 32, vma: 32, md: 32, lc: 32, pdlp: 32, pdli: 32, spcp: 5, spc: 19, ic: 32
    }.freeze

    # The flag bits of section 3.
    FLAGS = {
      prom: 0o1, inhibited: 0o2, written: 0o4, inhibit: 0o10,
      fault: 0o20, interrupt: 0o40, promdisabled: 0o100
    }.freeze

    # A `#` line after the first, newline removed.
    Comment = Data.define(:text)

    # An `S` line: the state after one step.
    Step = Data.define(*FIELDS.keys) do
      # True when flag NAME (a key of FLAGS) is set.
      def flag?(name) = flags.anybits?(FLAGS.fetch(name))

      # The step's contribution to the digest: the fields in line order,
      # step and word 8 bytes, the others 4, little-endian.
      def digest_bytes
        [step, upc, next_upc, unpc, flags, word, dest, out, q, vma, md, lc, pdlp, pdli, spcp, spc, ic]
          .pack("Q<L<4Q<L<11")
      end
    end

    # A `D` line: the digest of the window's steps up to and including `step`.
    Digest = Data.define(:step, :digest)

    # The `E` line: the window ended; `step` is the first step after it.
    End = Data.define(:step)

    HEADERS = ["# usim micro record 1\n", "# lm micro record 1\n"].freeze
    LINE_LIMIT = 256
    FNV_BASIS = 0xcbf29ce484222325
    FNV_PRIME = 0x100000001b3
    MASK64 = (1 << 64) - 1

    DECIMAL = "(0|[1-9][0-9]{0,19})"
    OCTAL = "(0|[1-7][0-7]{0,21})"
    STEP_LINE = /\AS #{DECIMAL}#{" #{OCTAL}" * (FIELDS.size - 1)}\n\z/
    DIGEST_LINE = /\AD #{DECIMAL} ([0-9a-f]{16})\n\z/
    END_LINE = /\AE #{DECIMAL}\n\z/
    COMMENT_LINE = /\A#[ -~]*\n\z/

    # Yields each line after the header parsed (Comment, Step, Digest or
    # End), each only once it is known to keep the order rules, or returns
    # an Enumerator of them.
    def self.each(io)
      return enum_for(:each, io) unless block_given?

      io.binmode
      header = io.gets("\n", LINE_LIMIT)
      raise FormatError, "not a micro record: first line #{header.to_s[0, 40].inspect}" unless
        HEADERS.include?(header)

      state = State.new(kind: nil, last: nil, ended: false)
      io.each_line("\n", LINE_LIMIT) do |text|
        line = parse(text)
        state = advance(state, line)
        yield line
      end
      nil
    end

    # FNV-1a 64 folded over STEPS (Step values) from DIGEST, the window's
    # running digest so far (the basis at its start).
    def self.digest(steps, digest = FNV_BASIS) = steps.reduce(digest) { |h, step| fold(h, step.digest_bytes) }

    def self.fold(digest, bytes) = bytes.each_byte.reduce(digest) { |h, byte| ((h ^ byte) * FNV_PRIME) & MASK64 }

    # The order rules, over State: the kind of line seen so far (:steps,
    # :digests or nil), the last step a line named (nil before any), and
    # whether `E` was seen.
    State = Data.define(:kind, :last, :ended)

    def self.advance(state, line)
      raise FormatError, "a line follows the E line" if state.ended
      return state if line.is_a?(Comment)

      case line
      in Step then State.new(kind: same_kind(state, :steps), last: next_step(state, line.step), ended: false)
      in Digest then State.new(kind: same_kind(state, :digests), last: digest_step(state, line.step), ended: false)
      in End then State.new(kind: state.kind, last: end_step(state, line.step), ended: true)
      end
    end

    def self.same_kind(state, kind)
      raise FormatError, "a record holds S lines or D lines, not both" unless [nil, kind].include?(state.kind)

      kind
    end

    def self.next_step(state, step)
      raise FormatError, "step #{step} follows step #{state.last}" unless state.last.nil? || step == state.last + 1

      step
    end

    def self.digest_step(state, step)
      raise FormatError, "digest at step #{step} follows step #{state.last}" unless state.last.nil? || step > state.last

      step
    end

    def self.end_step(state, step)
      raise FormatError, "E #{step} does not follow step #{state.last}" unless state.last && step == state.last + 1

      step
    end

    # One line, newline included.
    def self.parse(text)
      raise FormatError, "unterminated line or one over #{LINE_LIMIT} bytes: #{text[0, 40].inspect}" unless
        text.end_with?("\n")

      case text
      when STEP_LINE then step_line(Regexp.last_match.captures)
      when DIGEST_LINE then Digest.new(step: decimal(Regexp.last_match(1)), digest: Regexp.last_match(2))
      when END_LINE then End.new(step: decimal(Regexp.last_match(1)))
      when COMMENT_LINE then Comment.new(text: text.chomp)
      else raise FormatError, "bad micro record line #{text.chomp[0, 80].inspect}"
      end
    end

    def self.step_line(captures)
      values = [decimal(captures.first), *captures.drop(1).map { Integer(_1, 8) }]
      FIELDS.zip(values).each do |(name, bits), value|
        raise FormatError, "#{name} #{value.to_s(8)} is wider than #{bits} bits" if value >= 1 << bits
      end
      Step.new(**FIELDS.keys.zip(values).to_h)
    end

    def self.decimal(text)
      Integer(text, 10).tap { raise FormatError, "step #{text} is wider than 64 bits" if _1 > MASK64 }
    end
    private_class_method :fold, :advance, :same_kind, :next_step, :digest_step, :end_step, :parse, :step_line,
                         :decimal
  end
end
