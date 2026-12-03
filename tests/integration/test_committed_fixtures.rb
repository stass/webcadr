# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Checks the committed fixtures (docs/fixtures.md section 10): every run
# directory under tests/fixtures passes LM::FixtureRun.audit (the images
# pass the reader and are partial, each fixture matches its run.json
# entry, the required rows not in uncovered.txt are covered, the run is
# under 2 MB) and every image passes `lm state`. Seeded copies show that
# the audit catches a changed byte, a fixture missing from run.json, a
# removed fixture and an uncovered.txt row that a fixture holds.
# `make check-unit` runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_committed_fixtures.rb

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/catalog/build"
require_relative "../../tools/lib/lm/fixture_run"

class TestCommittedFixtures < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  FIXTURES = File.join(ROOT, "tests/fixtures")
  PROFILE = File.join(ROOT, "profiles/100")
  RUNS = Dir.glob("100/*/run.json", base: FIXTURES).map { File.join(FIXTURES, File.dirname(_1)) }.sort.freeze
  GEOMETRY = LM::StateImage.geometry(PROFILE)
  WORD_ROWS = LM::Catalog::Build.word_ids(**%w[isa misc].to_h do
    [_1.to_sym, JSON.parse(File.read(File.join(PROFILE, "#{_1}.json")))]
  end).freeze
  KNOWN = WORD_ROWS.grep(String).uniq.freeze

  def test_there_is_a_run_with_at_least_twenty_fixtures
    refute_empty RUNS
    assert(RUNS.any? { windows(_1).size >= 20 })
  end

  def test_every_run_passes_the_audit
    RUNS.each { assert_equal [], audit(_1), _1 }
  end

  # A run's uncovered.txt names rows another run covers (docs/fixtures.md
  # sections 7 and 11), so each must be held by a fixture of another run.
  def test_every_uncovered_row_is_held_by_a_fixture_of_another_run
    RUNS.each do |run|
      others = (RUNS - [run]).flat_map { |dir| windows(dir).flat_map { rows_of(File.join(dir, _1["name"])) } }
      missing = LM::FixtureRun.uncovered_rows(run, known: KNOWN) - others
      assert_empty missing, "#{run}: uncovered rows no other run holds"
    end
  end

  def test_every_image_passes_lm_state_as_partial
    lm = ENV.fetch("LM") { skip "LM is not set (make check-unit sets it)" }
    RUNS.flat_map { Dir.glob(File.join(_1, "*", "*.lmstate")) }.each do |image|
      out, err, status = Open3.capture3(lm, "state", image)
      assert status.success?, "#{image}: #{err}"
      assert_match(/^flags \d+ \(.*partial.*\)$/, out, image)
    end
  end

  def test_a_changed_byte_fails_the_image_digest
    with_copy do |dir, name|
      path = File.join(dir, name, "exit.lmstate")
      bytes = File.binread(path)
      bytes.setbyte(100, bytes.getbyte(100) ^ 1)
      File.binwrite(path, bytes)
      assert_includes audit(dir), "#{name}: END digest does not match the image"
    end
  end

  # The size budget is checked from the file sizes before any fixture is
  # read, so an oversized image is never read into memory.
  def test_a_run_over_its_size_budget_is_reported_before_any_fixture_is_read
    with_copy do |dir, name|
      File.open(File.join(dir, name, "entry.lmstate"), "ab") { _1.write("\0" * LM::FixtureRun::RUN_BYTES_LIMIT) }
      problems = audit(dir)
      assert_equal 1, problems.size, problems.inspect
      assert_match(/\Arun directory is \d+ bytes, over #{LM::FixtureRun::RUN_BYTES_LIMIT}\z/, problems.first)
    end
  end

  def test_a_fixture_missing_from_the_run_record_is_reported
    with_copy do |dir, name|
      FileUtils.cp_r(File.join(dir, name), File.join(dir, "stray-1"))
      assert_includes audit(dir), "stray-1: not in run.json"
    end
  end

  def test_a_removed_fixture_names_the_rows_that_lost_their_only_fixture
    with_copy do |dir, _|
      rows = windows(dir).map { _1["name"] }.to_h { [_1, rows_of(File.join(dir, _1))] }
      required = LM::FixtureSelect.read_rows(File.join(dir, "required.txt"), known: KNOWN)
      lost_without = ->(name) { (rows.fetch(name) & required) - rows.except(name).values.flatten }
      # The first fixture holding a required row alone; the floor fill adds
      # fixtures that hold none.
      name = rows.keys.find { lost_without.(_1).any? }
      refute_nil name, "no fixture holds a required row alone; the seeded removal would prove nothing"
      lost = lost_without.(name)
      FileUtils.rm_r(File.join(dir, name))
      problems = audit(dir)
      assert_includes problems, "#{name}: listed in run.json but absent"
      lost.each { assert_includes problems, "required row #{_1} is in no fixture" }
    end
  end

  def test_an_uncovered_row_that_a_fixture_holds_is_reported
    with_copy do |dir, name|
      row = rows_of(File.join(dir, name)).first
      File.open(File.join(dir, "uncovered.txt"), "a") { _1.puts(row) }
      assert_includes audit(dir), "uncovered row #{row} is in a fixture"
    end
  end

  def test_without_uncovered_txt_its_rows_are_reported_and_a_stray_row_is_refused
    with_copy do |dir, _|
      path = File.join(dir, "uncovered.txt")
      listed = LM::FixtureSelect.read_rows(path, known: KNOWN)
      File.delete(path)
      problems = audit(dir)
      listed.each { assert_includes problems, "required row #{_1} is in no fixture" }
      stray = (KNOWN - LM::FixtureSelect.read_rows(File.join(dir, "required.txt"), known: KNOWN)).first
      File.write(path, "#{stray}\n")
      assert_includes audit(dir), "uncovered row #{stray} is not required"
    end
  end

  def test_a_fixture_starting_outside_the_recorded_pc_range_is_reported
    with_copy do |dir, name|
      path = File.join(dir, "run.json")
      record = JSON.parse(File.read(path))
      File.write(path, JSON.generate(record.merge("select_pc" => "0-0")))
      assert(audit(dir).any? { _1.start_with?("#{name}: instruction N at pc ") && _1.end_with?("outside select_pc 0-0") })
      File.write(path, JSON.generate(record.merge("select_pc" => "0-8")))
      error = assert_raises(LM::FixtureRun::FormatError) { audit(dir) }
      assert_match(/select_pc/, error.message)
      File.write(path, JSON.generate(record.merge("select_pc" => 8)))
      assert_match(/select_pc is not a string/, assert_raises(LM::FixtureRun::FormatError) { audit(dir) }.message)
    end
  end

  private

  def audit(dir) = LM::FixtureRun.audit(dir, geometry: GEOMETRY, word_rows: WORD_ROWS, known: KNOWN)

  def windows(dir) = JSON.parse(File.read(File.join(dir, "run.json"))).fetch("windows")

  def rows_of(fixture)
    records = File.open(File.join(fixture, "trace.txt"), "rb") { LM::FixtureRun.read_records(_1) }
    LM::FixtureRun.executed_rows(records, word_rows: WORD_ROWS)
  end

  # Yields a copy of the first run directory and its first fixture's name.
  def with_copy
    skip "no committed run" if RUNS.empty?
    Dir.mktmpdir do |tmp|
      dir = File.join(tmp, File.basename(RUNS.first))
      FileUtils.cp_r(RUNS.first, dir)
      yield dir, windows(dir).first.fetch("name")
    end
  end
end
