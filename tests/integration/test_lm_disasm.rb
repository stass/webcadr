# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm disasm` on the sample word file and on word files it must
# refuse, to check its host side: the word file parser, the header
# printout and the exit status when a FEF fails its checks. `make
# check-unit` runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_disasm.rb

require "minitest/autorun"
require "open3"
require "tmpdir"

class TestLmDisasm < Minitest::Test
  SAMPLE = File.expand_path("fef-sample.words", __dir__)
  Result = Data.define(:out, :err, :status)

  def test_prints_the_header_and_every_instruction_of_the_sample
    result = run_lm(SAMPLE, "1000")
    assert result.status.success?, result.err
    assert_equal <<~OUT, result.out
      FEF at 1000: length 14, start PC 16, limit PC 27
      name: dtp 3 pointer 1234 (print name: a word that was needed could not be read)
      flags: none
      local block length: 2
      ADL: origin 6 length 1 end 7 ; unverified
      ADL 0 at 6: 01200000000 syntax 0 init option 0
      16  042002        MOVE D-PDL FEF|2 ; FEF|2 %FEFHI-FCTN-NAME: dtp 3 pointer 1234
      17  042776 012574 MOVE D-PDL LOCAL|1274
      21  014777 177776 BR 21
      23  174003        BR-ILL-7 ; invalid
      24  000000        (none) ; undefined
      25  034005        BR-NIL 33 ; target outside the code
      26  042020        MOVE D-PDL FEF|20 ; FEF|20 is outside the FEF
    OUT
  end

  def test_reports_a_fef_that_fails_its_checks
    result = run_lm(SAMPLE, "1001")
    refute result.status.success?
    assert_empty result.out
    assert_match(/FEF at 1001: the first word is not a header/, result.err)
  end

  def test_reports_an_address_not_in_the_file
    result = run_lm(SAMPLE, "2000")
    refute result.status.success?
    assert_match(/could not be read/, result.err)
  end

  def test_refuses_malformed_word_files
    {
      "1000 8\n" => /:1: not an octal address and word/,
      "1000\n" => /:1: not an octal address and word/,
      "1000 1 2\n" => /:1: not an octal address and word/,
      "# fine\n\n200000000 1\n" => /:3: not an octal address and word/,
      "1000 40000000000\n" => /:1: not an octal address and word/,
      "1000 1\n1000 2\n" => /address 1000 appears twice/,
      "1000 #{"0" * 300}1\n" => /:1: line too long/
    }.each do |text, message|
      result = with_file(text) { run_lm(_1, "1000") }
      refute result.status.success?, text
      assert_match(message, result.err, text)
    end
  end

  def test_refuses_a_bad_address_and_a_missing_file
    assert_match(/12x: not an octal address/, run_lm(SAMPLE, "12x").err)
    assert_match(/no-such-file/, run_lm("no-such-file", "1000").err)
  end

  private

  def with_file(text)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "words")
      File.write(path, text)
      yield path
    end
  end

  def run_lm(*args)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "disasm", *args)
    Result.new(out:, err:, status:)
  end
end
