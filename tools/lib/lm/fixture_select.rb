# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"
require_relative "trace"

module LM
  # The fixture selector of docs/fixtures.md section 5: reads a
  # full-record adapter trace as a stream and chooses candidate windows
  # for the fixture run's windows file (section 4).
  #
  # A window is a pair of boundary counts N < M. Two shapes come from the
  # frame pointers of the records:
  #
  # * body: an activation's first boundary to its last, where its
  #   returning instruction is about to be dispatched;
  # * call: the caller's boundary that activates the callee to the first
  #   boundary back at the caller's frame pointer.
  #
  # A candidate is clean (section 2: no `X` line between its `I N` and
  # `I M` lines), runs 1 to MAX_LENGTH instructions, and executes (the
  # inst of records N to M - 1) only words whose catalog row is allowed.
  # For each required row in the order listed, the PER_ROW shortest
  # candidates (the lower N on a tie) that hold the row and overlap no
  # window kept so far are kept, up to MAX_WINDOWS in all. A window kept
  # for an earlier row does not count toward a later row's PER_ROW.
  module FixtureSelect
    # A trace or row list the selector refuses.
    class FormatError < Error; end

    MAX_LENGTH = 1000
    MAX_WINDOWS = 256
    PER_ROW = 4
    # The shortest candidates remembered per required row. The choice
    # looks no further, so it keeps fewer than PER_ROW for a row when this
    # many of its shortest candidates overlap windows already kept; the
    # shortfall is reported.
    POOL = 1024
    # Bounds on an allowed or required row list.
    ROW_FILE_LIMIT = 1 << 16
    ROW_LINE_LIMIT = 128

    # The first line of a trace with event lines (docs/reference.md, Trace
    # file). An earlier trace has none, so its windows would all look
    # clean; it is refused.
    VERSION_LINE = "# usim adapter trace 2"

    # A window file line `N M NAME`, NAME formed from shape and N. rows:
    # the required rows it executes, once it is a candidate.
    Window = Data.define(:shape, :first, :last, :rows) do
      def name = "#{shape}-#{first}"
      def length = last - first
      def overlap?(other) = first <= other.last && other.first <= last
      def to_s = "#{first} #{last} #{name}"
    end

    # windows: the kept windows in increasing order; shortfall: each
    # required row that fewer than PER_ROW kept windows hold, with the
    # number that do.
    Result = Data.define(:windows, :shortfall)

    # Reads the trace on io. word_rows: each 16-bit word's catalog row id
    # (LM::Catalog::Build.word_ids; a non-String for a word in no row).
    # allowed, required: lists of row ids (read_rows); required ones must
    # be allowed.
    def self.call(io, word_rows:, allowed:, required:)
      stray = required - allowed
      raise FormatError, "required rows not allowed: #{stray.join(', ')}" unless stray.empty?

      scan = Scan.new(word_rows:, allowed:, required:)
      versioned = false
      Trace.each(io) do |line|
        if versioned
          scan.add(line)
        elsif line == Trace::Header.new(text: VERSION_LINE)
          versioned = true
        else
          raise FormatError, "the trace does not begin with #{VERSION_LINE.inspect}"
        end
      end
      raise FormatError, "the trace does not begin with #{VERSION_LINE.inspect}" unless versioned

      choose(scan.pools, required)
    end

    # The row ids listed in the file at path, one per line; blank lines
    # and `#` lines are skipped. known: every row id the catalog has.
    def self.read_rows(path, known:)
      text = File.open(path, "rb") { _1.read(ROW_FILE_LIMIT + 1) } || ""
      raise FormatError, "longer than #{ROW_FILE_LIMIT} bytes" if text.bytesize > ROW_FILE_LIMIT

      parse_rows(text, known:)
    rescue FormatError => e
      raise FormatError, "#{path}: #{e.message}"
    end

    def self.parse_rows(text, known:)
      ids = text.each_line.map(&:chomp).reject { _1.empty? || _1.start_with?("#") }
      ids.each do |id|
        raise FormatError, "row id over #{ROW_LINE_LIMIT} bytes" if id.bytesize > ROW_LINE_LIMIT
        raise FormatError, "no catalog row #{id.inspect}" unless known.include?(id)
      end
      dups = ids.tally.select { _2 > 1 }.keys
      raise FormatError, "rows listed twice: #{dups.join(', ')}" unless dups.empty?

      ids.freeze
    end

    # Takes from each required row's pool, in the rows' order, the first
    # PER_ROW windows that overlap none kept before, until MAX_WINDOWS
    # are kept. Windows sharing a boundary overlap: the windows file
    # needs each N above the previous M.
    def self.choose(pools, required)
      kept = []
      required.each do |row|
        picked = 0
        pools.fetch(row).each do |window|
          break if picked == PER_ROW || kept.size == MAX_WINDOWS
          next if kept.any? { _1.overlap?(window) }

          kept << window
          picked += 1
        end
      end
      held = required.to_h { |row| [row, kept.count { _1.rows.include?(row) }] }
      Result.new(windows: kept.sort_by(&:first), shortfall: held.select { _2 < PER_ROW })
    end
    private_class_method :parse_rows, :choose

    # The streaming pass. It keeps the open activations, each required
    # row's pool, and for the last RING records their words and the
    # running count of spoilers: `X` lines and instructions outside the
    # allowed set. A window N..M is clean and allowed exactly when no
    # spoiler was counted between record N's line and record M's, so it
    # costs one subtraction to judge.
    class Scan
      RING = MAX_LENGTH + 2

      # caller_fp: the frame pointer before the activation's first
      # boundary, opened: that boundary's count; nested: whether another
      # activation opened on top of it.
      Activation = Data.define(:caller_fp, :opened, :nested)

      attr_reader :pools

      def initialize(word_rows:, allowed:, required:)
        allowed = allowed.to_h { [_1, true] }
        @allowed_word = word_rows.map { allowed.key?(_1) }
        @required_row = word_rows.map { _1 if required.include?(_1) }
        @pools = required.to_h { [_1, []] }
        @words = Array.new(RING, 0)
        @spoilers_before = Array.new(RING, 0)
        @spoilers = 0
        @stack = []
        @fp = nil
        @count = nil
      end

      def add(line)
        case line
        in Trace::Event then @spoilers += 1
        in Trace::Record(count:, inst:, fp:) then record(count, inst, fp)
        in Trace::Header | Trace::Digest then nil
        end
      end

      private

      # A gap in the counts (a windows run's trace) ends every activation
      # and the frame pointer history: no window spans it.
      def record(count, inst, fp)
        if @count && count != @count + 1
          @stack.clear
          @fp = nil
        end
        @count = count
        @words[count % RING] = inst
        @spoilers_before[count % RING] = @spoilers
        @spoilers += 1 unless @allowed_word[inst]
        closed_windows(fp, count).each { offer(_1) }
        prune(count)
        @fp = fp
      end

      # Updates the activation stack for the record at count with frame
      # pointer fp and returns the windows that record closes. A rise
      # opens an activation; a return to the top one's caller closes it;
      # any other fall (a throw past several frames, a stack-group switch)
      # empties the stack.
      def closed_windows(fp, count)
        return [] if @fp.nil? || fp == @fp

        if fp > @fp
          @stack[-1] = @stack[-1].with(nested: true) unless @stack.empty?
          @stack.push(Activation.new(caller_fp: @fp, opened: count, nested: false))
          []
        elsif !@stack.empty? && fp == @stack[-1].caller_fp
          closed = @stack.pop
          call = Window.new(shape: "call", first: closed.opened - 1, last: count, rows: [])
          body = Window.new(shape: "body", first: closed.opened, last: count - 1, rows: [])
          closed.nested ? [call] : [body, call]
        else
          @stack.clear
          []
        end
      end

      # Drops the activations that opened more than MAX_LENGTH boundaries
      # ago, which cannot give a window. The stack is in increasing order
      # of opened, so they are at its bottom and everything below one is
      # older still. When the frame pointer later returns past them, the
      # fall empties the stack, which is where closing them would have
      # left it.
      def prune(count)
        @stack.shift while @stack.any? && count - @stack.first.opened > MAX_LENGTH
      end

      # Adds window to the pool of each required row it executes when it
      # is a candidate.
      def offer(window)
        return unless (1..MAX_LENGTH).cover?(window.length)
        return unless @spoilers_before[window.first % RING] == @spoilers_before[window.last % RING]

        rows = (window.first...window.last).filter_map { @required_row[@words[_1 % RING]] }.uniq.freeze
        candidate = window.with(rows:)
        rows.each { insert(@pools.fetch(_1), candidate) }
      end

      # Inserts window into pool, kept as the POOL shortest by length and
      # then N.
      def insert(pool, window)
        key = [window.length, window.first]
        return if pool.size == POOL && (key <=> [pool[-1].length, pool[-1].first]) >= 0

        at = pool.bsearch_index { ([_1.length, _1.first] <=> key) >= 0 } || pool.size
        pool.insert(at, window)
        pool.pop if pool.size > POOL
      end
    end
    private_constant :Scan
  end
end
