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
  #
  # Given a pc range, the selector targets code instead of rows: a
  # candidate must also have its instruction N in the range, and every
  # such candidate is kept, in increasing N, unless it overlaps one kept
  # before, up to MAX_WINDOWS. A session that calls the functions under
  # test from one driver function names the driver's code and gets a call
  # window for each of its calls; the required rows are then only
  # reported. The choice is made as the trace is read, over every
  # candidate (RangeChoice).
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
    # pcs: nil, or a Range of virtual byte addresses (the records' pc)
    # that instruction N must lie in.
    def self.call(io, word_rows:, allowed:, required:, pcs: nil)
      stray = required - allowed
      raise FormatError, "required rows not allowed: #{stray.join(', ')}" unless stray.empty?

      scan = Scan.new(word_rows:, allowed:, required:, pcs:)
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

      pcs ? result(scan.chosen, required) : choose(scan.pools, required)
    end

    # The pc range written `FIRST-LAST`, octal virtual byte addresses,
    # FIRST <= LAST.
    def self.parse_pcs(text)
      first, last = text.match(/\A([0-7]{1,11})-([0-7]{1,11})\z/)&.captures&.map { _1.to_i(8) }
      raise FormatError, "pc range #{text.inspect} is not FIRST-LAST in octal" unless first && first <= last

      first..last
    end

    # The pc range as parse_pcs reads it.
    def self.format_pcs(pcs) = "#{pcs.first.to_s(8)}-#{pcs.last.to_s(8)}"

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
      result(kept, required)
    end

    def self.result(kept, required)
      held = required.to_h { |row| [row, kept.count { _1.rows.include?(row) }] }
      Result.new(windows: kept.sort_by(&:first), shortfall: held.select { _2 < PER_ROW })
    end
    private_class_method :parse_rows, :choose, :result

    # The choice with a pc range, made as the scan reads the trace: the
    # candidates are decided in increasing N (the longer first on a tie),
    # each kept unless it overlaps one kept before or MAX_WINDOWS are
    # kept.
    #
    # A candidate starting at N is offered by the record counted N +
    # MAX_LENGTH + 1 at the latest: a body window ends the record before
    # the return that closes it and runs at most MAX_LENGTH instructions,
    # and a call window is offered at its own M, sooner. So once the
    # record counted C is handled, every candidate with N < C -
    # MAX_LENGTH has been offered, and every later one starts at C -
    # MAX_LENGTH or after: those candidates are decided then, in the order
    # the choice over all candidates would decide them. At most two
    # candidates are offered per record, so fewer than 2 * (MAX_LENGTH +
    # 2) wait at a time.
    #
    # The windows kept are disjoint and in increasing N, so a candidate
    # overlaps one of them exactly when its N is at most the last one's M.
    class RangeChoice
      def initialize
        @waiting = []
        @kept = []
      end

      def offer(window)
        key = order(window)
        at = @waiting.bsearch_index { (order(_1) <=> key) >= 0 } || @waiting.size
        @waiting.insert(at, window)
      end

      # Once the record counted count is handled, decides the waiting
      # candidates that start before any a later record can offer.
      def settle(count)
        decide(@waiting.shift) while @waiting.any? && @waiting.first.first < count - MAX_LENGTH
      end

      # Decides the rest, at the end of the trace, and returns the windows
      # kept.
      def finish
        decide(@waiting.shift) while @waiting.any?
        @kept
      end

      private

      def order(window) = [window.first, -window.last]

      def decide(window)
        return if @kept.size == MAX_WINDOWS || (@kept.any? && window.first <= @kept[-1].last)

        @kept << window
      end
    end
    private_constant :RangeChoice

    # The streaming pass. It keeps the open activations, each required
    # row's pool, and for the last RING records their words and the
    # running count of spoilers: `X` lines and instructions outside the
    # allowed set. A window N..M is clean and allowed exactly when no
    # spoiler was counted between record N's line and record M's, so it
    # costs one subtraction to judge. With a pc range, the candidates whose
    # instruction N lies in it go to the RangeChoice instead of the pools.
    class Scan
      RING = MAX_LENGTH + 2

      # caller_fp: the frame pointer before the activation's first
      # boundary, opened: that boundary's count; called: the count of the
      # caller's boundary whose instruction made the call, where its call
      # window starts; nested: whether another activation opened on top
      # of it.
      Activation = Data.define(:caller_fp, :called, :opened, :nested)

      attr_reader :pools

      def initialize(word_rows:, allowed:, required:, pcs:)
        allowed = allowed.to_h { [_1, true] }
        @allowed_word = word_rows.map { allowed.key?(_1) }
        @required_row = word_rows.map { _1 if required.include?(_1) }
        @pools = required.to_h { [_1, []] }
        @pcs = pcs
        @choice = RangeChoice.new
        @words = Array.new(RING, 0)
        @pc_at = Array.new(RING, 0)
        @spoilers_before = Array.new(RING, 0)
        @spoilers = 0
        @stack = []
        @fp = nil
        @count = nil
      end

      def add(line)
        case line
        in Trace::Event then @spoilers += 1
        in Trace::Record(count:, pc:, inst:, fp:) then record(count, pc, inst, fp)
        in Trace::Header | Trace::Digest then nil
        end
      end

      # The windows the RangeChoice keeps, once the trace is read.
      def chosen = @choice.finish

      private

      # A gap in the counts (a windows run's trace) ends every activation
      # and the frame pointer history: no window spans it.
      def record(count, pc, inst, fp)
        if @count && count != @count + 1
          @stack.clear
          @fp = nil
        end
        @count = count
        @words[count % RING] = inst
        @pc_at[count % RING] = pc
        @spoilers_before[count % RING] = @spoilers
        @spoilers += 1 unless @allowed_word[inst]
        closed_windows(fp, count).each { offer(_1) }
        @choice.settle(count) if @pcs
        prune(count)
        @fp = fp
      end

      # Updates the activation stack for the record at count with frame
      # pointer fp and returns the windows that record closes. A rise
      # opens an activation; a fall closes or replaces one:
      #
      # * A fall to the caller frame pointer of an activation on the stack
      #   closes the topmost such one and every one above it: a call whose
      #   value its caller returns (D-RETURN) returns through all those
      #   frames at one boundary, and a throw to a frame on the stack
      #   closes the frames it leaves likewise. Only the lowest one closed
      #   gives windows, since the others' callers never reach a boundary
      #   again.
      # * A fall to between the top one's caller and the top one replaces
      #   the top activation: a call whose value is the last argument of an
      #   open call (D-LAST) returns and activates that call, whose frame
      #   lies below the returning one and above their common caller, at
      #   one boundary. The returning activation gives no window; the one
      #   activated takes its place with the same caller and the same
      #   calling boundary, so its call window starts at the caller's
      #   instruction that made the first call and holds both.
      # * Any other fall, below every caller on the stack, empties it.
      #
      # Nothing else is recognised: a stack-group switch is a rise or a
      # fall by its frame pointer like any other boundary.
      def closed_windows(fp, count)
        return [] if @fp.nil? || fp == @fp

        if fp > @fp
          @stack[-1] = @stack[-1].with(nested: true) unless @stack.empty?
          @stack.push(Activation.new(caller_fp: @fp, called: count - 1, opened: count, nested: false))
          []
        elsif (at = @stack.rindex { _1.caller_fp == fp })
          closed = @stack.slice!(at..).first
          call = Window.new(shape: "call", first: closed.called, last: count, rows: [])
          body = Window.new(shape: "body", first: closed.opened, last: count - 1, rows: [])
          closed.nested ? [call] : [body, call]
        elsif !@stack.empty? && fp > @stack[-1].caller_fp
          @stack[-1] = @stack[-1].with(opened: count, nested: false)
          []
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

      # Adds window to the pool of each required row it executes, or with
      # a pc range to the RangeChoice, when it is a candidate.
      def offer(window)
        return unless (1..MAX_LENGTH).cover?(window.length)
        return unless @spoilers_before[window.first % RING] == @spoilers_before[window.last % RING]

        return if @pcs && !@pcs.cover?(@pc_at[window.first % RING])

        rows = (window.first...window.last).filter_map { @required_row[@words[_1 % RING]] }.uniq.freeze
        candidate = window.with(rows:)
        if @pcs
          @choice.offer(candidate)
        else
          rows.each { |row| insert(@pools.fetch(row), candidate) }
        end
      end

      # Inserts window into pool, kept as the POOL windows shortest first
      # (the lower N on a tie).
      def insert(pool, window)
        mine = [window.length, window.first]
        return if pool.size == POOL && (mine <=> [pool[-1].length, pool[-1].first]) >= 0

        at = pool.bsearch_index { ([_1.length, _1.first] <=> mine) >= 0 } || pool.size
        pool.insert(at, window)
        pool.pop if pool.size > POOL
      end
    end
    private_constant :Scan
  end
end
