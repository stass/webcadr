# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# `lm run`, `lm trace` and `lm compare` (docs/lockstep.md) on the committed
# fixtures. Every fixture runs through `lm compare` as section 7 says, and
# its outcome is pinned in OUTCOMES: a fixture that agrees must keep
# agreeing, and a change in where a fixture stops shows here. Seeded copies
# of a fixture's trace, written to a temporary directory, show that each
# check runs and each refusal of section 8 is made with status 2.
#
#   LM=build/native/lm ruby tests/integration/test_lm_lockstep.rb

require "digest"
require "minitest/autorun"
require "open3"
require "tmpdir"

class TestLmLockstep < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  FIXTURES = File.join(ROOT, "tests/fixtures/100")
  AGREES = "s011/body-52816"

  # Each fixture's result, by run and name: :agree, or the stop and the
  # boundary it ends at.
  OUTCOMES = {
    "s011/body-11518" => ["UNIMPLEMENTED", 11_544],
    "s011/body-14843" => :agree,
    "s011/body-150026696" => ["UNIMPLEMENTED", 150_026_707],
    "s011/body-150030546" => :agree,
    "s011/body-15587" => :agree,
    "s011/body-160044678" => :agree,
    "s011/body-285023865" => :agree,
    "s011/body-285026339" => ["UNIMPLEMENTED", 285_026_352],
    "s011/body-40979" => :agree,
    "s011/body-4987" => ["UNIMPLEMENTED", 5013],
    "s011/body-52816" => :agree,
    "s011/body-55299" => :agree,
    "s011/body-56610" => ["UNIMPLEMENTED", 56_610],
    "s011/call-19548" => :agree,
    "s011/call-19862" => :agree,
    "s011/call-285023226" => ["UNIMPLEMENTED", 285_023_238],
    "s011/call-285023745" => ["UNIMPLEMENTED", 285_023_757],
    "s011/call-285024168" => ["UNIMPLEMENTED", 285_024_180],
    "s011/call-42938" => :agree,
    "s011/call-54349" => ["UNIMPLEMENTED", 54_349],
    "s27/call-1035007099" => :agree,
    "s27/call-1035007298" => :agree,
    "s27/call-1035007377" => :agree,
    "s27/call-1035007413" => :agree,
    "s27/call-1035007424" => :agree,
    "s27/call-1035007436" => :agree,
    "s27/call-1035007450" => :agree,
    "s27/call-1035007460" => :agree,
    "s27/call-1035007465" => :agree,
    "s27/call-1035007477" => :agree,
    "s27/call-1035007553" => :agree,
    "s27/call-1035007582" => :agree,
    "s27/call-1035007624" => :agree,
    "s27/call-1035007647" => :agree,
    "s27/call-1035007651" => ["UNIMPLEMENTED", 1_035_007_654],
    "s27/call-1035007658" => ["UNIMPLEMENTED", 1_035_007_661],
    "s27/call-1035007670" => :agree
  }.freeze

  # A stop report naming an absent frame (lm compare prints it on standard
  # output, or on standard error when the load meets it). The builder
  # records every frame the engine reads (docs/fixtures.md section 3, set
  # E), so such a stop usually means the fixture predates the engine, which
  # now reads more: the fixture is rebuilt, not pinned. A stop that
  # survives a rebuild is an engine bug.
  STALE = /^  memory frame absent from a partial store at /

  Record = Data.define(:count, :upc, :pc, :inst, :sp, :tos, :fp)

  def setup
    @lm = ENV.fetch("LM") { skip "LM is not set (make check-unit sets it)" }
  end

  def test_every_fixture_is_pinned
    assert_equal OUTCOMES.keys.sort, Dir.glob("*/*/", base: FIXTURES).map { _1.chomp("/") }.sort
  end

  def test_every_fixture_compares_to_its_pinned_outcome
    OUTCOMES.each do |name, outcome|
      out, err, status = compare(fixture(name))
      refute_match STALE, out + err, "#{name} stops on an absent frame: rebuild it with tools/fixture-run --rebuild"
      case outcome
      in :agree
        assert_equal 0, status, "#{name}: #{out}#{err}"
        assert_match(/^checkpoints compared: 1$/, out, name)
      in [reason, boundary]
        assert_equal 1, status, "#{name}: #{out}#{err}"
        assert_match(/^stopped at boundary #{boundary}\nstop #{reason}: /, out, name)
      end
    end
  end

  def test_an_agreeing_fixture_reports_its_instructions_and_checkpoint
    out, = compare(fixture(AGREES))
    first, last = records(AGREES).values_at(0, -1).map(&:count)
    assert_match(/^agree: boundaries #{first} to #{last}, #{last - first} instructions$/, out)
    assert_match(/^digests not checked: no seed$/, out)
  end

  def test_lm_trace_full_equals_the_fixture_trace_but_for_upc
    dir = fixture(AGREES)
    last = records(AGREES).last.count
    out, _, status = Open3.capture3(@lm, "trace", "--full", File.join(dir, "entry.lmstate"), last.to_s)
    assert_equal 0, status.exitstatus
    assert_equal "# lm trace 2", out.lines.first.chomp
    expected = trace_lines(AGREES).grep(/^I /).map { _1.sub(/^(I \d+) \d+/, '\1 0') }
    assert_equal expected, out.lines.map(&:chomp).grep_v(/^#/)
  end

  def test_lm_run_reaches_m_and_says_it_has_no_digest
    dir = fixture(AGREES)
    last = records(AGREES).last.count
    out, _, status = Open3.capture3(@lm, "run", File.join(dir, "entry.lmstate"), last.to_s)
    assert_equal 0, status.exitstatus
    assert_match(/^boundary #{last}\nno digest: /, out)
  end

  def test_lm_run_reports_a_stop_with_status_one
    name, (reason, boundary) = OUTCOMES.find { _2 != :agree }
    out, _, status = Open3.capture3(@lm, "run", File.join(fixture(name), "entry.lmstate"), (boundary + 10).to_s)
    assert_equal 1, status.exitstatus
    assert_match(/^boundary #{boundary}\nstop #{reason}: /, out)
  end

  def test_a_changed_field_diverges_at_its_record_and_locates_the_instruction
    recs = records(AGREES)
    k = recs[5]
    %w[pc inst sp tos fp].each do |field|
      out, _, status = with_trace(AGREES, ->(r) { r.count == k.count ? r.with(field.to_sym => r.public_send(field) ^ 1) : r })
      assert_equal 1, status, field
      assert_match(/^divergence at .* line \d+: I #{k.count}$/, out, field)
      assert_match(/^  #{field}: reference /, out, field)
      assert_match(/^bracket \(#{k.count - 1}, #{k.count}\]$/, out, field)
      assert_match(/^located instruction: boundary #{k.count - 1}, /, out, field)
      assert_match(/^windows line: #{k.count - 1} #{k.count} /, out, field)
    end
  end

  def test_the_located_instruction_names_its_fef_and_fef_relative_pc
    k = records(AGREES)[5]
    out, = with_trace(AGREES, ->(r) { r.count == k.count ? r.with(sp: r.sp ^ 1) : r })
    line = out.lines.grep(/^located instruction: /).first
    m = /, pc (\d+), fef (\d+) pc (\d+), inst \d+: /.match(line)
    refute_nil m, line
    byte_pc, fef, pc = m.captures.map { Integer(_1, 8) }
    assert_equal byte_pc, (4 * fef + 2 * pc) & ((1 << 26) - 1)
    # The instruction at this boundary is a branch; its target is a
    # halfword pc in the FEF, as the stop report prints it.
    target = Integer(line[/ BR\S* (\d+);/, 1], 8)
    assert_operator target, :<, 1 << 16, line
  end

  def test_a_changed_upc_still_agrees
    _, _, status = with_trace(AGREES, ->(r) { r.with(upc: r.upc + 1) })
    assert_equal 0, status
  end

  def test_a_first_record_that_does_not_match_the_image_is_refused
    first = records(AGREES).first.count
    _, err, status = with_trace(AGREES, ->(r) { r.count == first ? r.with(sp: r.sp + 1) : r })
    assert_equal 2, status
    assert_match(/the first record does not match the image/, err)
  end

  def test_d_lines_with_a_seed_are_checked_and_a_wrong_one_brackets
    recs = records(AGREES)
    seed = 0x0123456789abcdef
    digest = recs.take(10).reduce(seed) { |h, r| fnv(h, r) }
    good = ->(d) { ["D #{recs.first.count - 1} #{format('%016x', seed)}"] + i_lines(recs.take(10)) + ["D #{recs[9].count} #{format('%016x', d)}"] + i_lines(recs.drop(10)) }
    out, _, status = run_trace(AGREES, good.call(digest))
    assert_equal 0, status, out
    assert_match(/^lines checked: I #{recs.size}, D 1; /, out)
    out, _, status = run_trace(AGREES, good.call(digest ^ 1))
    assert_equal 1, status
    assert_match(/^bracket \(#{recs.first.count - 1}, #{recs[9].count}\]$/, out)
    # Without the seed the D line is counted unchecked and the records pass.
    out, _, status = run_trace(AGREES, good.call(digest ^ 1).drop(1))
    assert_equal 0, status, out
    assert_match(/D unchecked 1;/, out)
  end

  def test_a_trace_of_d_lines_without_a_seed_is_refused_as_nothing_checked
    recs = records(AGREES)
    _, err, status = run_trace(AGREES, ["D #{recs.last.count} 0123456789abcdef"], checkpoint: false)
    assert_equal 2, status
    assert_match(/nothing was checked/, err)
  end

  def test_an_x_line_between_checked_lines_is_refused
    lines = i_lines(records(AGREES))
    _, err, status = run_trace(AGREES, lines.take(3) + ["X #{records(AGREES)[2].count} tick"] + lines.drop(3))
    assert_equal 2, status
    assert_match(/took an input/, err)
  end

  def test_malformed_traces_are_refused_with_file_line_and_rule
    lines = i_lines(records(AGREES))
    {
      "a line is longer than 128 bytes" => lines + ["# #{'x' * 127}"],
      "a count decreases" => lines + ["D #{records(AGREES).first.count} 0123456789abcdef"],
      "a D line's digest is not 16 lower-case hex digits" => lines + ["D #{records(AGREES).last.count} 0123456789abcdef0"],
      "not a D, I or X line" => lines + ["Q 1"]
    }.each do |rule, body|
      _, err, status = run_trace(AGREES, body)
      assert_equal 2, status, rule
      assert_match(/line \d+: #{Regexp.escape(rule)}$/, err)
    end
    with_dir do |dir|
      path = File.join(dir, "trace.txt")
      File.write(path, "# not a trace\n")
      _, err, status = compare_paths(path, fixture(AGREES))
      assert_equal 2, status
      assert_match(/line 1: the first line is not/, err)
      File.write(path, "# lm trace 2\n#{lines.join("\n")}")
      _, err, status = compare_paths(path, fixture(AGREES))
      assert_equal 2, status
      assert_match(/the last line does not end in LF/, err)
    end
  end

  def test_a_bad_image_and_bad_arguments_are_refused
    with_dir do |dir|
      bad = File.join(dir, "entry.lmstate")
      bytes = File.binread(File.join(fixture(AGREES), "entry.lmstate"))
      bytes.setbyte(100, bytes.getbyte(100) ^ 1)
      File.binwrite(bad, bytes)
      _, err, status = Open3.capture3(@lm, "compare", File.join(fixture(AGREES), "trace.txt"), bad)
      assert_equal 2, status.exitstatus
      assert_match(/cannot be loaded/, err)
      entry = File.join(fixture(AGREES), "entry.lmstate")
      _, _, status = Open3.capture3(@lm, "run", entry, records(AGREES).first.count.to_s)
      assert_equal 2, status.exitstatus
      _, _, status = Open3.capture3(@lm, "run", entry, "+5")
      assert_equal 2, status.exitstatus
      # A checkpoint at the image's own boundary.
      _, err, status = Open3.capture3(@lm, "compare", File.join(fixture(AGREES), "trace.txt"), entry, entry)
      assert_equal 2, status.exitstatus
      assert_match(/not above the image's boundary/, err)
      # A checkpoint of another identity: a byte of IDNT's disk digest
      # changed and the image's END digest (its last 32 bytes, over all but
      # the END section) written again.
      other = File.join(dir, "exit.lmstate")
      bytes = File.binread(File.join(fixture(AGREES), "exit.lmstate"))
      bytes.setbyte(80, bytes.getbyte(80) ^ 1)
      File.binwrite(other, bytes.byteslice(0, bytes.bytesize - 32) + Digest::SHA256.digest(bytes.byteslice(0, bytes.bytesize - 48)))
      _, err, status = Open3.capture3(@lm, "compare", File.join(fixture(AGREES), "trace.txt"), entry, other)
      assert_equal 2, status.exitstatus
      assert_match(/IDNT differs from the image's/, err)
    end
  end

  def test_a_replayed_event_inside_the_window_stops_naming_it
    with_dir do |dir|
      log = File.join(dir, "events.txt")
      File.write(log, "#{records(AGREES)[3].count - 1} key return\n")
      out, _, status = Open3.capture3(@lm, "compare", "--replay", log, File.join(fixture(AGREES), "trace.txt"),
                                      File.join(fixture(AGREES), "entry.lmstate"))
      assert_equal 1, status.exitstatus
      assert_match(/^stop UNIMPLEMENTED: a replayed key event names a key, and no key table/, out)
      # A key code reaches the keyboard, which a loaded image without a device record cannot take.
      File.write(log, "#{records(AGREES)[3].count - 1} key 15\n")
      out, _, status = Open3.capture3(@lm, "compare", "--replay", log, File.join(fixture(AGREES), "trace.txt"),
                                      File.join(fixture(AGREES), "entry.lmstate"))
      assert_equal 1, status.exitstatus
      assert_match(/^stop UNIMPLEMENTED: a keyboard event is due and the state has no device record/, out)
      # So does a packet to the Chaosnet interface, unknown until a reset write.
      File.write(log, "#{records(AGREES)[3].count - 1} chaos 2400 4 3050\n")
      out, _, status = Open3.capture3(@lm, "compare", "--replay", log, File.join(fixture(AGREES), "trace.txt"),
                                      File.join(fixture(AGREES), "entry.lmstate"))
      assert_equal 1, status.exitstatus
      assert_match(/^stop UNIMPLEMENTED: a chaos event is due and the Chaosnet interface's state/, out)
      File.write(log, "1 chaos#{" 1" * 256}\n")
      _, err, status = Open3.capture3(@lm, "run", "--replay", log, File.join(fixture(AGREES), "entry.lmstate"), "99999999")
      assert_equal 2, status.exitstatus
      assert_match(/line 1: a chaos line has more than 255/, err)
      File.write(log, "1 key 100000000\n")
      _, err, status = Open3.capture3(@lm, "run", "--replay", log, File.join(fixture(AGREES), "entry.lmstate"), "99999999")
      assert_equal 2, status.exitstatus
      assert_match(/line 1: a key code is not within 24 bits/, err)
    end
  end

  private

  def fixture(name) = File.join(FIXTURES, name)

  def trace_lines(name) = File.readlines(File.join(fixture(name), "trace.txt"), chomp: true)

  def records(name)
    trace_lines(name).grep(/^I /).map do |line|
      count, upc, *rest = line.split.drop(1)
      Record.new(count.to_i, *[upc, *rest].map { _1.to_i(8) })
    end
  end

  def i_lines(recs) = recs.map { |r| format("I %d %o %o %o %o %o %o", *r.to_h.values) }

  # FNV-1a 64 over le32 pc, sp, tos, fp, as docs/lockstep.md section 3 defines it.
  def fnv(hash, rec)
    [rec.pc, rec.sp, rec.tos, rec.fp].pack("V4").bytes.reduce(hash) { |h, b| ((h ^ b) * 0x100000001b3) & ((1 << 64) - 1) }
  end

  def compare(dir) = compare_paths(File.join(dir, "trace.txt"), dir)

  def compare_paths(trace, dir, checkpoint: true)
    args = [File.join(dir, "entry.lmstate")] + (checkpoint ? [File.join(dir, "exit.lmstate")] : [])
    out, err, status = Open3.capture3(@lm, "compare", trace, *args)
    [out, err, status.exitstatus]
  end

  def with_dir(&) = Dir.mktmpdir("lm-lockstep", &)

  def run_trace(name, body, checkpoint: true)
    with_dir do |dir|
      path = File.join(dir, "trace.txt")
      File.write(path, (["# usim adapter trace 2"] + body).map { "#{_1}\n" }.join)
      compare_paths(path, fixture(name), checkpoint: checkpoint)
    end
  end

  def with_trace(name, edit) = run_trace(name, i_lines(records(name).map(&edit)))
end
