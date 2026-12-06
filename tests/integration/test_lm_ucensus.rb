# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"

# lm dev ucensus on the committed microload fixtures: the PROM and MCR1 pass,
# and a word changed to a form T0 stops at is reported at its address. The
# fixtures are the AGPL data of tests/fixtures/100/microload; the mutated
# copies stay in a temporary directory. `make check-unit` runs it with LM
# set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_ucensus.rb
class TestLmUcensus < Minitest::Test
  LM = ENV.fetch("LM")
  FIXTURES = File.expand_path("../fixtures/100/microload", __dir__)
  PROM = File.join(FIXTURES, "promh.mcr")
  IMEM = File.join(FIXTURES, "mcr1.imem")

  # Control-store field positions (profiles/100/strata/cadr.dl fields).
  STATISTICS = 1 << 46
  M_FUNCTIONAL = 1 << 31
  DEST_FUNCTIONAL_AT = 19
  ALU_SETM = 0 # an ALU word: every field zero

  # The control-store words MCR1 loads: its first imem section's count.
  MCR1_COUNT = Integer(File.read(File.join(FIXTURES, "mcr1.sections"))[/^imem address 0 count (\d+)/, 1])

  def ucensus(*args) = Open3.capture3(LM, "dev", "ucensus", *args)

  def lines(out, kind) = out.lines.select { _1.start_with?("#{kind} ") }.map(&:split)

  # MCR1's imem with `changes` ({address => word}) written over it.
  def mutated_imem(dir, changes)
    File.join(dir, "mutated.imem").tap do |path|
      words = File.binread(IMEM).unpack("Q<*")
      changes.each { |address, word| words[address] = word }
      File.binwrite(path, words.pack("Q<*"))
    end
  end

  def test_prom_words_all_execute
    out, err, status = ucensus("prom", PROM)
    assert status.success?, err
    assert_includes out, "words 454 executes 454 stops 0 reserved 0\n"
    assert_empty lines(out, "stop")
  end

  def test_mcr1_words_all_execute_and_the_reserved_sources_are_reported_without_a_stop
    out, err, status = ucensus("imem", IMEM, MCR1_COUNT.to_s)
    assert status.success?, err
    assert_includes out, "words #{MCR1_COUNT} executes #{MCR1_COUNT} stops 0 reserved 2\n"
    assert_equal [%w[reserved 8541 13], %w[reserved 8645 22]], lines(out, "reserved")
    assert_empty lines(out, "stop")
  end

  def test_the_whole_file_is_censused_without_a_count
    out, err, status = ucensus("imem", IMEM)
    assert status.success?, err
    assert_includes out, "words 16384 executes 16384 stops 0 reserved 2\n"
  end

  def test_words_changed_to_stop_forms_are_reported_at_their_addresses
    Dir.mktmpdir do |dir|
      imem = mutated_imem(
        dir,
        100 => STATISTICS,                                     # S1
        5000 => M_FUNCTIONAL | (31 << 26),                     # S2: functional source 31
        8541 => M_FUNCTIONAL | (14 << 26),                     # was reserved source 13: S2
        MCR1_COUNT - 1 => ALU_SETM | (3 << DEST_FUNCTIONAL_AT) # S4: functional destination 3
      )
      out, _, status = ucensus("imem", imem, MCR1_COUNT.to_s)
      assert_equal 1, status.exitstatus
      assert_equal [["stop", "100", "S1"], ["stop", "5000", "S2"], ["stop", "8541", "S2"],
                    ["stop", (MCR1_COUNT - 1).to_s, "S4"]],
                   lines(out, "stop").map { _1.first(3) }
      assert_equal ["8645"], lines(out, "reserved").map { _1[1] }
      assert_includes out, "stops 4 reserved 1\n"
    end
  end

  def test_a_changed_word_beyond_the_count_is_not_censused
    Dir.mktmpdir do |dir|
      imem = mutated_imem(dir, MCR1_COUNT => STATISTICS)
      _, err, status = ucensus("imem", imem, MCR1_COUNT.to_s)
      assert status.success?, err
    end
  end

  def test_a_word_wider_than_48_bits_is_refused
    Dir.mktmpdir do |dir|
      _, err, status = ucensus("imem", mutated_imem(dir, 7 => 1 << 48))
      assert_equal 2, status.exitstatus
      assert_match(/word 7 is wider than 48 bits/, err)
    end
  end

  def test_files_and_counts_that_do_not_fit_are_refused
    Dir.mktmpdir do |dir|
      short = File.join(dir, "short.imem")
      File.binwrite(short, "\0" * 12)
      assert_equal 2, ucensus("imem", short).last.exitstatus
      assert_equal 2, ucensus("imem", IMEM, "16385").last.exitstatus
      assert_equal 2, ucensus("imem", IMEM, "-1").last.exitstatus
      assert_equal 2, ucensus("imem", IMEM, "12x").last.exitstatus
      assert_equal 2, ucensus("imem", IMEM, "0").last.exitstatus
      empty = File.join(dir, "empty.imem")
      File.binwrite(empty, "")
      assert_equal 2, ucensus("imem", empty).last.exitstatus
      assert_equal 2, ucensus("imem", File.join(dir, "missing")).last.exitstatus
      other = File.join(dir, "prom")
      File.binwrite(other, File.binread(PROM).tap { _1.setbyte(40, _1.getbyte(40) ^ 1) })
      assert_equal 2, ucensus("prom", other).last.exitstatus
      assert_equal 2, ucensus("prom").last.exitstatus
    end
  end
end
