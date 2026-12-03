# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm state` on the two S0.7 oracle exports and checks the facts
# profiles/100/evidence/S0.7.md records for them, then has `lm state
# --rewrite` write each again and requires the same bytes. `make
# check-oracle-state` runs it with LM and ORACLE_TRACES set, and skips it
# when the images are absent.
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
    "interrupt-control 1000000000",
    "bus-interrupt-status 6000",
    "flags 1 (deterministic)",
    "timer 0",
    /\Adisk blocks recorded 21340 generation 21340 overlay 0{32}\z/
  ].freeze

  EXPORTS = {
    first: Export.new(
      path: "s07-first/first.lmstate",
      sha256: "ec15a200ad8916c9cedebf09170531b900ed5d9b013b91291aa797a2164ff224",
      facts: [
        "size 22745848", "instructions 0", "pc 11537654 (word 2327753, halfword 0)",
        "fef 34002327735", "ap 634010", "sp 634010", "sb 674004", "sg 34601740053",
        /\Apdl base \d+ live 4 \(decimal\) head 0 pointer 3\z/, "next-tick 16667", "events 0",
        "frames recorded 696 of 8192"
      ]
    ),
    listener: Export.new(
      path: "s07-listener/listener.lmstate",
      sha256: "07d6ea036898e2418319e7d24c916456e61798aa157d1b141ce4007eeba793d4",
      facts: [
        "size 23570416", "instructions 249999999", "pc 51541240 (word 12330250, halfword 0)",
        "fef 4012330075", "ap 2651027", "sp 2651100", "sb 7745023", "sg 4607745014",
        /\Apdl base \d+ live 45 \(decimal\) head 0 pointer 54\z/, "next-tick 250005000", "events 30",
        "frames recorded 1495 of 8192"
      ]
    )
  }.freeze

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
        assert_equal export.sha256, Digest::SHA256.file(path).hexdigest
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
