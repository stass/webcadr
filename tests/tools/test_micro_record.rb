# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "stringio"
require "tmpdir"
require_relative "../../tools/lib/lm/micro_record"

class TestMicroRecord < Minitest::Test
  # A made-up step: its word is not a microinstruction of any microload.
  LINE = "S 7 12 13 14 25 1234567012345670 3021 17 20 21 22 23 24 25 26 27 30\n"
  HEADER = "# usim micro record 1\n"
  ROOT = File.expand_path("../..", __dir__)

  def read(text) = LM::MicroRecord.each(StringIO.new(text)).to_a

  def test_step_line_decodes_fields_in_line_order
    step = read(HEADER + LINE).first
    assert_equal [7, 0o12, 0o13, 0o14, 0o1234567012345670, 0o3021, 0o17, 0o30],
                 [step.step, step.upc, step.next_upc, step.unpc, step.word, step.dest, step.out, step.ic]
  end

  def test_flags_name_their_bits
    step = read(HEADER + LINE).first
    assert step.flag?(:prom)
    assert step.flag?(:written)
    assert step.flag?(:fault)
    refute step.flag?(:inhibited)
    refute step.flag?(:promdisabled)
  end

  # The expected value comes from an independent FNV-1a over the 76 bytes
  # `<QIIIIQ` + 11 `I` of this step.
  def test_digest_folds_the_fields_little_endian
    assert_equal 0x77dc4e5b7535411a, LM::MicroRecord.digest(read(HEADER + LINE))
  end

  # The same window digests are pinned by tests/unit/test_micro_record.c,
  # so the C writer and this reader agree on them.
  WINDOW = [
    "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n",
    "S 1 0 1 45 31 200000000450247 0 0 0 0 0 0 0 0 0 0 0\n",
    "S 2 1 45 46 25 7777777777777777 7777 37777777777 1 2 3 25000000123 1777 5 37 777777 5000000000\n"
  ].freeze

  def test_window_digests_equal_the_c_writers
    steps = read(HEADER + WINDOW.join)
    assert_equal [0x0a8afa1a42dbc2d7, 0xc9ffb4694be8dd36, 0x374ba55eb5f92589],
                 (1..3).map { LM::MicroRecord.digest(steps.take(_1)) }
  end

  def test_spc_wider_than_19_bits_is_refused
    assert_raises(LM::MicroRecord::FormatError) { read(HEADER + LINE.sub(" 26 27 30", " 26 2000000 30")) }
  end

  def test_a_line_out_of_order_is_refused_before_it_is_yielded
    seen = []
    assert_raises(LM::MicroRecord::FormatError) do
      LM::MicroRecord.each(StringIO.new(HEADER + LINE + LINE.sub("S 7", "S 9"))) { seen << _1.step }
    end
    assert_equal [7], seen
  end

  def test_window_of_steps_digests_and_end_are_read
    lines = read(HEADER + "# window\n" + LINE + LINE.sub("S 7", "S 8") + "E 9\n")
    assert_equal %w[Comment Step Step End], lines.map { _1.class.name.split("::").last }
    assert_equal [LM::MicroRecord::Digest.new(step: 4, digest: "00ff00ff00ff00ff"), LM::MicroRecord::End.new(step: 5)],
                 read("#{HEADER}D 4 00ff00ff00ff00ff\nE 5\n")
  end

  def test_malformed_records_are_refused
    [
      "# usim adapter trace 2\n#{LINE}",
      HEADER + LINE + LINE,
      HEADER + LINE + LINE.sub("S 7", "S 9"),
      HEADER + LINE.sub("S 7 12", "S 7 40000"),
      HEADER + LINE.sub(" 25 ", " 200 "),
      HEADER + LINE.sub(" 12 ", " 012 "),
      HEADER + LINE.chomp,
      HEADER + LINE + "D 7 0000000000000000\n",
      HEADER + LINE + "E 8\n" + LINE.sub("S 7", "S 8"),
      HEADER + LINE + "E 9\n",
      "#{HEADER}D 4 0000000000000000\nD 4 0000000000000000\n",
      "#{HEADER}D 4 0000000000000000\nD 3 0000000000000000\n",
      "#{HEADER}D 4 0000000000000000\n#{LINE}",
      "#{HEADER}D 4 00FF00FF00FF00FF\n",
      "#{HEADER}E 5\n",
      "#{HEADER}#{LINE}E 8\n# after\n",
      "#{HEADER}# #{'x' * 300}\n",
      "#{HEADER}S 7 1 2\n"
    ].each do |text|
      assert_raises(LM::MicroRecord::FormatError, text.inspect) { read(text) }
    end
  end

  # Against the reference: with LM_REF holding a build of the pinned fork
  # (reference/build-usim.sh), two deterministic runs record the same 300
  # steps from power-on, and a digest run's D lines are the digests of
  # those steps. The records hold microcode words, so they stay in a
  # temporary directory under LM_REF and are not kept.
  def test_reference_record_is_deterministic_and_matches_its_digests
    ref = ENV.fetch("LM_REF", "")
    skip "LM_REF with a built usim is not set" unless File.executable?(File.join(ref, "usim", "usim"))

    Dir.mktmpdir("micro-record", ref) do |dir|
      full = Array.new(2) { record(dir, "full#{_1}", "micro_steps = 300\n") }
      digests = record(dir, "digest", "micro_steps = 300\nmicro_digest = 100\n")

      assert_equal full[0], full[1]
      lines = read(full[0])
      steps = lines.grep(LM::MicroRecord::Step)
      assert_equal (0..299).to_a, steps.map(&:step)
      assert_equal LM::MicroRecord::End.new(step: 300), lines.last
      assert(steps.all? { _1.flag?(:prom) })
      expected = [99, 199, 299].map { |last| format("%016x", LM::MicroRecord.digest(steps.take(last + 1))) }
      assert_equal expected, read(digests).grep(LM::MicroRecord::Digest).map(&:digest)
    end
  end

  private def record(dir, name, settings)
    ini = File.join(dir, "#{name}.ini")
    File.write(ini, "[adapter]\nrecord = events.log\nmicro = micro.txt\nstop_at = 1\n#{settings}")
    run = File.join(dir, name)
    output, status = Open3.capture2e({ "LM_REF" => ENV.fetch("LM_REF") },
                                     File.join(ROOT, "reference", "run-usim.sh"), run, "120", ini)
    log = File.join(run, "usim.log")
    assert status.success?, "run-usim.sh failed: #{output}#{File.exist?(log) ? File.read(log).lines.last(5).join : ''}"
    File.binread(File.join(run, "micro.txt"))
  end
end
