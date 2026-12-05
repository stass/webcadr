# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # The pure half of tools/measure-boot (engine 11.5, the boot workload):
  # parsers for what the timed runs print, the summary of the runs, and
  # the H13 phase profile from lm boot measurement files. The script owns
  # the processes and the files; everything here takes text and returns
  # values, so it is tested without running a machine.
  module BootMeasure
    # Output a run or a measurement file did not have.
    class FormatError < Error; end

    # time(1)'s -l report (macOS): seconds and the peak resident set in bytes.
    TimeReport = Data.define(:wall, :user, :sys, :max_rss) do
      # Wall time the process was not on a CPU: for a single-threaded
      # engine, time another process took from it, or I/O waits.
      def off_cpu = wall - user - sys
    end

    # Where a run stopped: the steps before the boundary's DISPATCH and the
    # record digest over the boundaries up to it (docs/reference.md, State
    # and digest), which T0 and the reference fold the same way.
    Stop = Data.define(:steps, :digest)

    # One timed run: which engine, which round, its time report, where it
    # stopped, the load average before and after, the number of other
    # processes above half a core around it (not their names: the results
    # are published) and whether the run counts as contaminated.
    Run = Data.define(:engine, :round, :time, :stop, :load_before, :load_after, :busy, :contaminated)

    # The figures of one engine over its runs.
    Summary = Data.define(:engine, :runs, :steps, :wall, :cpu, :max_rss, :contaminated)

    # The median, least and greatest of a sample.
    Spread = Data.define(:median, :min, :max)

    # A digest line of a version 3 adapter trace.
    DigestLine = Data.define(:count, :digest, :step)

    # The counts of one measurement file: its step span and the h13 steps by
    # [space, address], space "prom" or "control".
    Measure = Data.define(:from, :to, :steps_by_address)

    # One phase of the profile: its name, the boundaries it spans, its
    # steps and its steps by [space, address].
    Phase = Data.define(:name, :first, :last, :steps, :steps_by_address)

    TIME_LINE = /\A\s*(\d+\.\d+) real\s+(\d+\.\d+) user\s+(\d+\.\d+) sys\s*\z/
    RSS_LINE = /\A\s*(\d+)\s+maximum resident set size\s*\z/

    def self.parse_time(text)
      times = text.lines.filter_map { TIME_LINE.match(_1.chomp) }.last
      rss = text.lines.filter_map { RSS_LINE.match(_1.chomp) }.last
      raise FormatError, "no time(1) -l report" unless times && rss

      TimeReport.new(wall: Float(times[1]), user: Float(times[2]), sys: Float(times[3]),
                     max_rss: Integer(rss[1], 10))
    end

    # lm boot's and tools/wasm-boot.mjs's lines: the stop, the step count and
    # the record digest at the stop (the last digest line).
    def self.parse_boot(text)
      stop = text[/^stop (\S+):/, 1]
      steps = text[/^steps (\d+)$/, 1]
      digest = text.scan(/^digest (\h{16}) records \d+$/).last&.first
      raise FormatError, "no stop, steps or digest line in the run's output" unless stop && steps && digest
      raise FormatError, "the run stopped #{stop}, not at its boundary" unless stop == "BOUNDARY"

      Stop.new(steps: Integer(steps, 10), digest:)
    end

    # A version 3 adapter trace's digest lines (`D count digest step`,
    # docs/reference.md, Trace file), in file order.
    def self.digest_lines(text)
      raise FormatError, "not a version 3 trace (trace_steps = 1)" unless text.start_with?("# usim adapter trace 3\n")

      text.each_line.filter_map do
        m = /\AD (\d+) (\h{16}) (\d+)\n\z/.match(_1)
        m && DigestLine.new(count: Integer(m[1], 10), digest: m[2], step: Integer(m[3], 10))
      end
    end

    # Where the reference stopped at stop_at = boundary, as lm boot reports
    # the same stop: the steps before the boundary's DISPATCH. The trace's
    # last digest line is the boundary's own periodic line, written before
    # the DISPATCH, when the boundary is a multiple of the interval;
    # otherwise it is the line written at exit, after the DISPATCH, whose
    # step is one more (docs/reference.md, Trace file).
    def self.reference_stop(trace_text, boundary:, interval:)
      last = digest_lines(trace_text).last || raise(FormatError, "the trace has no digest line")
      raise FormatError, "the trace ends at count #{last.count}, not #{boundary}" unless last.count == boundary

      Stop.new(steps: (boundary % interval).zero? ? last.step : last.step - 1, digest: last.digest)
    end

    # The per-window steps of the reference run: [first count, last count,
    # steps] from power-on (count 0, step 0) to the first digest line and
    # between each pair of consecutive ones.
    def self.windows(trace_text) =
      [DigestLine.new(count: 0, digest: nil, step: 0), *digest_lines(trace_text)]
        .each_cons(2).map { |a, b| [a.count, b.count, b.step - a.step] }

    def self.spread(values)
      sorted = values.sort
      mid = sorted.size / 2
      median = sorted.size.odd? ? sorted[mid] : (sorted[mid - 1] + sorted[mid]) / 2.0
      Spread.new(median:, min: sorted.first, max: sorted.last)
    end

    # Per engine, in first-run order. Every run must have stopped where
    # every other did, whatever its engine.
    def self.summarize(runs)
      stops = runs.map(&:stop).uniq
      raise FormatError, "the runs stopped in different places: #{stops.inspect}" unless stops.one?

      runs.group_by(&:engine).map do |engine, own|
        times = own.map(&:time)
        Summary.new(engine:, runs: own.size, steps: stops.first.steps, wall: spread(times.map(&:wall)),
                    cpu: spread(times.map { _1.user + _1.sys }), max_rss: times.map(&:max_rss).max,
                    contaminated: own.count(&:contaminated))
      end
    end

    MEASURE_HEADER = "# lm-measure 4\n"

    def self.parse_measure(text)
      raise FormatError, "not a version 4 measurement file" unless text.start_with?(MEASURE_HEADER)
      raise FormatError, "the measurement file was cut short" unless text.end_with?("\nend\n")

      span = /^steps (\d+) (\d+)$/.match(text) || raise(FormatError, "no steps record")
      from, to = span.captures.map { Integer(_1, 10) }
      counts = text.scan(/^h13 (prom|control) ([0-7]{5}) (\d+)$/)
                   .to_h { |space, address, count| [[space, Integer(address, 8)], Integer(count, 10)] }
      sum = counts.values.sum
      raise FormatError, "the h13 counts sum to #{sum}, not #{to - from}" unless sum == to - from

      Measure.new(from:, to:, steps_by_address: counts.freeze)
    end

    # The phases between consecutive cut points, from measurements that
    # each ran from power-on to one cut (cuts: boundary => Measure, in
    # increasing order). The first phase, before boundary 1, is split into
    # the PROM's steps and the microload's (the cold boot). Each later
    # phase must hold exactly the steps between its two cuts.
    def self.phases(cuts)
      first_cut, first = cuts.first
      raise FormatError, "the first cut must be boundary 1, not #{first_cut}" unless first_cut == 1
      raise FormatError, "every measurement must start at power-on" unless cuts.values.all? { _1.from.zero? }

      prom, cold = first.steps_by_address.partition { |(space, _), _| space == "prom" }.map(&:to_h)
      [phase("PROM", 0, 0, prom), phase("cold boot", 0, 1, cold)] +
        cuts.each_cons(2).map { |(a, ma), (b, mb)| between(a, ma, b, mb) }
    end

    def self.between(first, earlier, last, later)
      p = phase("boundaries #{first} to #{last}", first, last,
                difference(later.steps_by_address, earlier.steps_by_address))
      raise FormatError, "#{p.name} holds #{p.steps} steps, not #{later.to - earlier.to}" unless
        p.steps == later.to - earlier.to

      p
    end

    def self.phase(name, first, last, counts) =
      Phase.new(name:, first:, last:, steps: counts.values.sum, steps_by_address: counts.freeze)

    def self.difference(later, earlier) =
      later.filter_map do |key, count|
        rest = count - earlier.fetch(key, 0)
        raise FormatError, "a later cut counts fewer steps at #{key.inspect}" if rest.negative?

        [key, rest] unless rest.zero?
      end.to_h

    # The n addresses of a phase with the most steps, as [space, address,
    # steps], most first, ties in address order.
    def self.top(phase, n) =
      phase.steps_by_address.sort_by { |(space, address), count| [-count, space, address] }
           .first(n).map { |(space, address), count| [space, address, count] }

    # A control-store address as the nearest named address at or below it,
    # NAME or NAME+OFFSET (octal), from names (address => name); "" when
    # none is below. The names are only the profile table's few cited
    # symbols, so an offset says where the address lies, not that it is in
    # that routine.
    def self.nearest_name(address, names)
      base = names.keys.select { _1 <= address }.max
      return "" unless base

      address == base ? names[base] : format("%<name>s+%<offset>o", name: names[base], offset: address - base)
    end

    private_class_method :between, :phase, :difference
  end
end
