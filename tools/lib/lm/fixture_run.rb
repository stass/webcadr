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

    # A fixture that built, with the catalog rows its trace executes.
    Built = Data.define(:window, :rows)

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

    # Section 5's final choice: repeatedly the fixture that adds the most
    # required rows not yet covered, the shorter on a tie, then the lower
    # N, until every required row is covered or none adds one; then, to
    # reach FLOOR, the shortest remaining fixtures that overlap no chosen
    # window, the lower N on a tie.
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

    # chosen and then, while fewer than FLOOR, the shortest of pool (the
    # lower N on a tie) that overlap none of them. The windows of one
    # windows file never overlap; the test keeps choose total over any
    # list of fixtures.
    def fill(chosen, pool)
      pool.sort_by { [_1.window.length, _1.window.first] }.each_with_object(chosen.dup) do |b, out|
        out << b if out.size < FLOOR && out.none? { overlap?(_1.window, b.window) }
      end
    end

    def overlap?(a, b) = a.first <= b.last && b.first <= a.last

    # The run record of section 7 as a Hash for JsonText. windows: the
    # chosen ones, in increasing N. Every value is a fact of the run; no
    # host path enters it.
    def record(disk:, fork_commit:, memory_frames:, adapter:, events_sha256:, last_digest:, windows:)
      {
        "disk" => disk,
        "fork" => {"pin" => "reference/usim.pin", "commit" => fork_commit},
        "memory_frames" => memory_frames,
        "adapter" => adapter,
        "events" => {"file" => "events.txt", "sha256" => events_sha256},
        "required" => "required.txt",
        "last_digest" => last_digest,
        "license" => LICENSE,
        "windows" => windows.sort_by(&:first).map { {"name" => _1.name, "first" => _1.first, "last" => _1.last} }
      }
    end

    def record_text(record) = "#{JsonText.call(record)}\n"

    # The problems of a committed run directory (docs/fixtures.md section
    # 10), as messages; none when it is sound. known: the catalog's row
    # ids; word_rows: as for executed_rows.
    # A run.json that is itself malformed raises FormatError.
    def audit(dir, geometry:, word_rows:, known:)
      record = read_record(File.join(dir, "run.json"))
      listed = recorded_windows(record)
      required = FixtureSelect.read_rows(File.join(dir, "required.txt"), known:)
      uncovered = uncovered_rows(dir, known:)
      present = Dir.children(dir) - RUN_FILES
      found = listed.select { present.include?(_1.name) }
      checked = found.map { audit_fixture(File.join(dir, _1.name), _1, record:, geometry:, word_rows:) }
      covered = checked.flat_map(&:last)
      run_problems(dir, record) +
        (present - listed.map(&:name)).map { "#{_1}: not in run.json" } +
        (listed - found).map { "#{_1.name}: listed in run.json but absent" } +
        found.zip(checked).flat_map { |window, (problems, _)| problems.map { "#{window.name}: #{_1}" } } +
        (required - uncovered - covered).map { "required row #{_1} is in no fixture" } +
        (uncovered - required).map { "uncovered row #{_1} is not required" } +
        (uncovered & covered).map { "uncovered row #{_1} is in a fixture" }
    end

    # The rows of the run's uncovered.txt; none when it is absent.
    def uncovered_rows(dir, known:)
      path = File.join(dir, "uncovered.txt")
      File.exist?(path) ? FixtureSelect.read_rows(path, known:) : []
    end

    RECORD_LIMIT = 1 << 16

    def read_record(path)
      text = File.open(path, "rb") { _1.read(RECORD_LIMIT + 1) } || ""
      raise FormatError, "#{path}: over #{RECORD_LIMIT} bytes" if text.bytesize > RECORD_LIMIT

      JSON.parse(text).tap { raise FormatError, "#{path}: not an object" unless _1.is_a?(Hash) }
    rescue JSON::ParserError => e
      raise FormatError, "#{path}: #{e.message}"
    end

    # The run-wide checks: the size cap, the event script's digest, the licence.
    def run_problems(dir, record)
      size = Dir.glob("**/*", base: dir).sum { File.file?(File.join(dir, _1)) ? File.size(File.join(dir, _1)) : 0 }
      events = Digest::SHA256.file(File.join(dir, "events.txt")).hexdigest
      [("run directory is #{size} bytes, over #{RUN_BYTES_LIMIT}" if size > RUN_BYTES_LIMIT),
       ("events.txt digest #{events} differs from run.json" if events != record.dig("events", "sha256")),
       ("license is not #{LICENSE}" if record["license"] != LICENSE)].compact
    end

    # [problems, executed rows] of one fixture directory.
    def audit_fixture(path, window, record:, geometry:, word_rows:)
      extra = Dir.children(path) - FILES
      return [["unexpected files #{extra.join(', ')}"], []] unless extra.empty?

      entry, exit_image = %w[entry exit].map { StateImage.parse(File.binread(File.join(path, "#{_1}.lmstate")), geometry:) }
      records = File.open(File.join(path, "trace.txt"), "rb") { read_records(_1) }
      problems = image_problems(entry, exit_image, window, record) + trace_problems(records, window)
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
  end
end
