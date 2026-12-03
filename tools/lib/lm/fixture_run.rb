# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require_relative "error"
require_relative "fixture_select"
require_relative "json_text"
require_relative "state_image"
require_relative "trace"

module LM
  # The fixture run of docs/fixtures.md sections 5 to 7, less the part
  # that drives the reference (tools/fixture-run): reading the windows
  # file, the final greedy choice among the fixtures that built, the run
  # record, and the audit of a committed run directory that the
  # committed-fixture test applies.
  #
  # A run directory (tests/fixtures/PROFILE/RUN) holds run.json, the
  # replayed events.txt, the required.txt row list the choice covered,
  # and one directory per chosen window with entry.lmstate, trace.txt
  # and exit.lmstate. It may also hold uncovered.txt: the required rows
  # that no clean window of the run holds and another run covers
  # (section 11).
  module FixtureRun
    # A windows file, fixture or run directory that is refused.
    class FormatError < Error; end

    NAME = /\A[a-z0-9-]{1,40}\z/
    WINDOWS_LIMIT = 256
    LENGTH_LIMIT = 1000
    FRAMES_LIMIT = 64
    # The cap on a committed run directory (section 11).
    RUN_BYTES_LIMIT = 2 * 1024 * 1024
    # A fixture trace is at most a few header lines and 1001 records.
    TRACE_LINES_LIMIT = 1100
    FILES = %w[entry.lmstate trace.txt exit.lmstate].freeze
    RUN_FILES = %w[run.json events.txt required.txt uncovered.txt].freeze
    LICENSE = "AGPL-3.0-or-later"
    # The floor on the fixtures a run chooses (section 11).
    FLOOR = 20

    # A window of the windows file: boundaries first (N) to last (M).
    Window = Data.define(:name, :first, :last) do
      def length = last - first
    end

    # A fixture that built, with the catalog rows its trace executes and
    # the pc of its instruction N (nil when the trace has no record N).
    Built = Data.define(:window, :rows, :pc)

    # chosen: in the order picked; uncovered: required rows none holds.
    Choice = Data.define(:chosen, :uncovered)

    module_function

    # The windows file of docs/reference.md (Fixture windows): lines
    # `N M NAME`, 1 <= N < M, each N above the previous M, names unique.
    def parse_windows(text)
      lines = text.each_line.to_a
      raise FormatError, "more than #{WINDOWS_LIMIT} windows" if lines.size > WINDOWS_LIMIT

      windows = lines.each_with_index.map { |line, i| window_line(line, i + 1) }
      windows.each_cons(2) do |a, b|
        raise FormatError, "window #{b.name} does not start after #{a.name} ends" unless b.first > a.last
      end
      dups = windows.map(&:name).tally.select { _2 > 1 }.keys
      raise FormatError, "names used twice: #{dups.join(', ')}" unless dups.empty?

      windows
    end

    def window_line(line, number)
      m = /\A([1-9][0-9]{0,19}) ([1-9][0-9]{0,19}) (\S+)\n\z/.match(line)
      raise FormatError, "windows line #{number} is not `N M NAME`" unless m && NAME.match?(m[3])

      Window.new(name: m[3], first: Integer(m[1], 10), last: Integer(m[2], 10)).tap do |w|
        raise FormatError, "windows line #{number}: N is not below M" unless w.first < w.last
      end
    end

    # The windows of a run record, checked like windows file lines and
    # against the length limit; run.json lists them in increasing N.
    def recorded_windows(record)
      listed = record["windows"]
      raise FormatError, "run.json windows is not a list of at most #{WINDOWS_LIMIT} objects" unless
        listed.is_a?(Array) && listed.size <= WINDOWS_LIMIT && listed.all?(Hash)

      text = listed.map { "#{_1['first'].inspect} #{_1['last'].inspect} #{_1['name']}\n" }.join
      parse_windows(text).tap do |windows|
        long = windows.find { _1.length > LENGTH_LIMIT }
        raise FormatError, "run.json window #{long.name} is over #{LENGTH_LIMIT} instructions" if long
      end
    end

    # The records of a fixture's trace.txt on io.
    def read_records(io)
      lines = Trace.each(io).first(TRACE_LINES_LIMIT + 1)
      raise FormatError, "trace over #{TRACE_LINES_LIMIT} lines" if lines.size > TRACE_LINES_LIMIT

      lines.grep(Trace::Record)
    end

    # The catalog rows of the instructions a fixture's records execute:
    # the inst of every record but the last, which is not run.
    def executed_rows(records, word_rows:) = records[0...-1].map { word_rows[_1.inst] }.grep(String).uniq

    # The Built of window from its fixture's records.
    def built(window, records, word_rows:) =
      Built.new(window:, rows: executed_rows(records, word_rows:), pc: instruction_pc(records, window))

    # The problems of the built fixtures whose instruction N lies outside
    # the pc range pcs (nil: none given), each named; the audit applies the
    # same rule to a committed run.
    def outside_pcs(built, pcs) = built.flat_map { |b| pc_problems(b.pc, pcs).map { "#{b.window.name}: #{_1}" } }

    # Section 5's final choice: repeatedly the fixture that adds the most
    # required rows not yet covered, the shorter on a tie, then the lower
    # N, until every required row is covered or none adds one; then, to
    # reach FLOOR, the remaining fixtures that hold the most distinct rows,
    # the shorter on a tie, then the lower N.
    def choose(built, required:)
      chosen = []
      left = required
      pool = built
      loop do
        best = pool.min_by { [-(_1.rows & left).size, _1.window.length, _1.window.first] }
        break if best.nil? || (best.rows & left).empty?

        chosen << best
        left -= best.rows
        pool -= [best]
      end
      Choice.new(chosen: fill(chosen, pool), uncovered: left)
    end

    # chosen and then, while fewer than FLOOR, those of pool holding the
    # most distinct rows, the shorter on a tie, then the lower N. The
    # windows of one windows file never overlap, so none is tested.
    def fill(chosen, pool) =
      chosen + pool.sort_by { [-_1.rows.size, _1.window.length, _1.window.first] }
                   .take([FLOOR - chosen.size, 0].max)

    # The run record of section 7 as a Hash for JsonText. windows: the
    # chosen ones, in increasing N; select_pc: nil, or the pc range the
    # selector was given (FixtureSelect.parse_pcs), which every window's
    # instruction N lies in. Every value is a fact of the run; no host
    # path enters it.
    def record(disk:, fork_commit:, memory_frames:, adapter:, events_sha256:, last_digest:, windows:, select_pc: nil)
      {
        "disk" => disk,
        "fork" => {"pin" => "reference/usim.pin", "commit" => fork_commit},
        "memory_frames" => memory_frames,
        "adapter" => adapter,
        "events" => {"file" => "events.txt", "sha256" => events_sha256},
        "required" => "required.txt",
        **(select_pc ? {"select_pc" => FixtureSelect.format_pcs(select_pc)} : {}),
        "last_digest" => last_digest,
        "license" => LICENSE,
        "windows" => windows.sort_by(&:first).map { {"name" => _1.name, "first" => _1.first, "last" => _1.last} }
      }
    end

    def record_text(record) = "#{JsonText.call(record)}\n"

    # What made a WORKDIR's reference exports: the fork commit the
    # reference was built from and the adapter configuration it ran with.
    # The run writes it beside the exports, and a reused WORKDIR's
    # run.json takes it from there, not from the pin at hand.
    Producer = Data.define(:fork_commit, :adapter)
    PRODUCER_FILE = "producer.json"

    def producer_text(producer) = "#{JsonText.call(producer.to_h.transform_keys(&:to_s))}\n"

    # The producer a WORKDIR records; a malformed one raises FormatError.
    def read_producer(path)
      case JSON.parse(read_bounded(path, RECORD_LIMIT), symbolize_names: true)
      in {fork_commit: /\A\h{40}\z/ => fork_commit,
          adapter: {trace_interval: Integer, trace_full: 0, stop_at: Integer, replay: "events.txt", **nil} => adapter,
          **nil}
        Producer.new(fork_commit:, adapter: adapter.transform_keys(&:to_s))
      else
        raise FormatError, "#{path}: not a fork commit and an adapter configuration"
      end
    rescue JSON::ParserError => e
      raise FormatError, "#{path}: #{e.message}"
    end

    # The trace's last digest line, or nil; one line is held at a time.
    def last_digest(io) = Trace.each(io).reduce(nil) { |last, line| line.is_a?(Trace::Digest) ? line : last }

    # The problems of a committed run directory (docs/fixtures.md section
    # 10), as messages; none when it is sound. known: the catalog's row
    # ids; word_rows: as for executed_rows.
    # A run.json that is itself malformed raises FormatError. A run over
    # its size budget reports that alone: no fixture is read.
    def audit(dir, geometry:, word_rows:, known:)
      oversize = size_problems(dir)
      return oversize unless oversize.empty?

      record = read_record(File.join(dir, "run.json"))
      listed = recorded_windows(record)
      pcs = recorded_pcs(record)
      required = FixtureSelect.read_rows(File.join(dir, "required.txt"), known:)
      uncovered = uncovered_rows(dir, known:)
      present = Dir.children(dir) - RUN_FILES
      found = listed.select { present.include?(_1.name) }
      checked = found.map { audit_fixture(File.join(dir, _1.name), _1, record:, pcs:, geometry:, word_rows:) }
      covered = checked.flat_map(&:last)
      run_problems(dir, record) +
        (present - listed.map(&:name)).map { "#{_1}: not in run.json" } +
        (listed - found).map { "#{_1.name}: listed in run.json but absent" } +
        found.zip(checked).flat_map { |window, (problems, _)| problems.map { "#{window.name}: #{_1}" } } +
        (required - uncovered - covered).map { "required row #{_1} is in no fixture" } +
        (uncovered - required).map { "uncovered row #{_1} is not required" } +
        (uncovered & covered).map { "uncovered row #{_1} is in a fixture" }
    end

    # The pc range of a run record's select_pc, or nil when it has none.
    def recorded_pcs(record)
      return nil unless record.key?("select_pc")

      text = record["select_pc"]
      raise FormatError, "run.json select_pc is not a string" unless text.is_a?(String)

      FixtureSelect.parse_pcs(text)
    rescue FixtureSelect::FormatError => e
      raise FormatError, "run.json select_pc: #{e.message}"
    end

    # The rows of the run's uncovered.txt; none when it is absent.
    def uncovered_rows(dir, known:)
      path = File.join(dir, "uncovered.txt")
      File.exist?(path) ? FixtureSelect.read_rows(path, known:) : []
    end

    RECORD_LIMIT = 1 << 16

    def read_record(path)
      JSON.parse(read_bounded(path, RECORD_LIMIT)).tap { raise FormatError, "#{path}: not an object" unless _1.is_a?(Hash) }
    rescue JSON::ParserError => e
      raise FormatError, "#{path}: #{e.message}"
    end

    # The file's bytes, read no further than one past `limit`; over it raises.
    def read_bounded(path, limit)
      bytes = File.open(path, "rb") { _1.read(limit + 1) } || "".b
      raise FormatError, "#{path}: over #{limit} bytes" if bytes.bytesize > limit

      bytes
    end

    # The size budget, from the file sizes alone.
    def size_problems(dir)
      size = Dir.glob("**/*", base: dir).sum { File.file?(File.join(dir, _1)) ? File.size(File.join(dir, _1)) : 0 }
      [("run directory is #{size} bytes, over #{RUN_BYTES_LIMIT}" if size > RUN_BYTES_LIMIT)].compact
    end

    # The run-wide checks: the event script's digest, the licence.
    def run_problems(dir, record)
      events = Digest::SHA256.file(File.join(dir, "events.txt")).hexdigest
      [("events.txt digest #{events} differs from run.json" if events != record.dig("events", "sha256")),
       ("license is not #{LICENSE}" if record["license"] != LICENSE)].compact
    end

    # [problems, executed rows] of one fixture directory. pcs: the run's
    # recorded_pcs.
    def audit_fixture(path, window, record:, pcs:, geometry:, word_rows:)
      extra = Dir.children(path) - FILES
      return [["unexpected files #{extra.join(', ')}"], []] unless extra.empty?

      # No image is over the run's budget, so none is read past it.
      entry, exit_image = %w[entry exit].map do
        StateImage.parse(read_bounded(File.join(path, "#{_1}.lmstate"), RUN_BYTES_LIMIT), geometry:)
      end
      records = File.open(File.join(path, "trace.txt"), "rb") { read_records(_1) }
      problems = image_problems(entry, exit_image, window, record) + trace_problems(records, window) +
                 pc_problems(instruction_pc(records, window), pcs)
      [problems, executed_rows(records, word_rows:)]
    rescue StateImage::ImageError, Trace::FormatError, FormatError, SystemCallError => e
      [[e.message], []]
    end

    def image_problems(entry, exit_image, window, record)
      disk = record.dig("disk", "sha256")
      [[entry, "entry", window.first], [exit_image, "exit", window.last]].flat_map do |image, what, boundary|
        [("#{what} image is not partial" unless image.machine.partial),
         ("#{what} image is not deterministic" unless image.machine.deterministic),
         ("#{what} icount #{image.machine.icount} is not #{boundary - 1}" if image.machine.icount != boundary - 1),
         ("#{what} disk digest differs from run.json" if image.identity.disk_sha256 != disk),
         ("#{what} image holds #{image.memory.frames.size} frames, over #{FRAMES_LIMIT}" if
           image.memory.frames.size > FRAMES_LIMIT)].compact
      end
    end

    def trace_problems(records, window)
      counts = records.map(&:count)
      consecutive = counts.size == window.length + 1 && counts.first == window.first &&
                    counts.each_cons(2).all? { _2 == _1 + 1 }
      [("trace records are not #{window.first} to #{window.last}" unless consecutive)].compact
    end

    # The pc of record N, or nil when records lack it.
    def instruction_pc(records, window) = records.find { _1.count == window.first }&.pc

    # The selector keeps only windows whose instruction N, at pc, lies in
    # the pc range pcs. A missing record N is trace_problems' to report.
    def pc_problems(pc, pcs)
      return [] if pcs.nil? || pc.nil? || pcs.cover?(pc)

      ["instruction N at pc #{pc.to_s(8)} is outside select_pc #{FixtureSelect.format_pcs(pcs)}"]
    end
  end
end
