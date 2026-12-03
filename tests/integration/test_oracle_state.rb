# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm state` on the two S0.7 oracle exports, state image version 2
# from the pinned fork (profiles/100/evidence/S0.7.md, Fork `f8a4875`),
# checks each file's SHA-256 and the facts the evidence note and the
# state contract (sections 2 and 3 at tag macro-interpreter) record for it, then has
# `lm state --rewrite` write each again and requires the same bytes.
# `make check-oracle-state` runs it with LM and ORACLE_TRACES set, and
# skips it when the images are absent.
#
#   LM=build/native/lm ORACLE_TRACES=DIR ruby tests/integration/test_oracle_state.rb

require "digest"
require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

class TestOracleState < Minitest::Test
  Export = Data.define(:path, :sha256, :facts)

  # S0.7's summary table; the values are lines of `lm state` output.
  SHARED = [
    "profile 100",
    "microcode-version 01200000503 (fixnum 323)",
    /\Adisk blocks 263245 sha256 30c12dba\h{51}980a3\z/,
    /\Aband LOD2 first 91053 blocks 24225 sha256 cb50eeb7\h{51}e4f92\z/,
    /\Amicroload MCR1 first 17 blocks 148 sha256 5e1fd852\h{51}7360e\z/,
    "flags 1 (deterministic)",
    "timer-due 0",
    "sb-request 0",
    "bus-status 6000",
    /\Adisk blocks recorded 21340 generation 21340 overlay 0{32}\z/
  ].freeze

  # fef and pc as section 2 derives them (byte address 4 * pointer(fef) +
  # 2 * pc), ap, ipmark and sp as section 3 gives them, and the rest as the
  # exports record them.
  EXPORTS = {
    first: Export.new(
      path: "s07v2-first/first.lmstate",
      sha256: "0e0833502c4b1b4dea859848d9c4ed0a6ad6c0f0b5654523b1cf9180e87d19f6",
      facts: [
        "size 22745792", "icount 0", "vtime 14", "fef 34002327735", "pc 34 (byte address 11537654)",
        "ap 634010", "ipmark 634010", "sp 634010", "sb 674004", "next-tick 16667",
        "events-delivered 0", "findcore-scan 263", "aging-scan 263", "frames recorded 696 of 8192"
      ]
    ),
    listener: Export.new(
      path: "s07v2-listener/listener.lmstate",
      sha256: "b4201d796b376db6218707d0f311548574116807bb69d0c7e1ea763589151517",
      facts: [
        "size 23570360", "icount 249999999", "vtime 251155086", "fef 4012421606",
        "pc 30 (byte address 52107110)", "ap 2651106", "ipmark 2651106", "sp 2651106", "sb 7745026",
        "next-tick 251171690", "events-delivered 30", "findcore-scan 2560", "aging-scan 2560",
        "frames recorded 1495 of 8192"
      ]
    )
  }.freeze

  def test_each_export_is_the_pinned_file
    EXPORTS.each do |name, export|
      assert_equal export.sha256, Digest::SHA256.file(image_path(export)).hexdigest, name.to_s
    end
  end

  def test_lm_state_reports_the_s07_facts
    EXPORTS.each do |name, export|
      out, err, status = Open3.capture3(lm, "state", image_path(export))
      assert status.success?, "#{name}: #{err}"
      lines = out.lines(chomp: true)
      (SHARED + export.facts).each do |fact|
        assert(lines.any? { fact === _1 }, "#{name}: no line matches #{fact.inspect}")
      end
    end
  end

  def test_lm_state_rewrite_reproduces_each_export_byte_for_byte
    Dir.mktmpdir do |dir|
      EXPORTS.each do |name, export|
        path = image_path(export)
        copy = File.join(dir, "#{name}.lmstate")
        _, err, status = Open3.capture3(lm, "state", "--rewrite", path, copy)
        assert status.success?, "#{name}: #{err}"
        assert FileUtils.compare_file(path, copy), "#{name}: rewritten image differs"
        assert_equal 0o600, File.stat(copy).mode & 0o777
      end
    end
  end

  private

  def lm = ENV.fetch("LM")
  def image_path(export) = File.join(ENV.fetch("ORACLE_TRACES"), export.path)
end
