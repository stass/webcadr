# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm state` on the two S0.7 oracle exports, converted to state
# image version 2 (docs/state-contract.md 6.2), and checks the facts
# profiles/100/evidence/S0.7.md and the state contract (sections 2 and 3)
# record for them, then has `lm state --rewrite` write each again and
# requires the same bytes. `make check-oracle-state` runs it with LM and
# ORACLE_TRACES set, and skips it when the images are absent.
#
#   LM=build/native/lm ORACLE_TRACES=DIR ruby tests/integration/test_oracle_state.rb

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

class TestOracleState < Minitest::Test
  Export = Data.define(:path, :facts)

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

  # fef, pc and the stack pointers as the contract's sections 2 and 3 give
  # them; the rest are the version 1 fields and A-memory words the
  # conversion copies. The size is version 1's less 56 bytes: MACH grows
  # by 72 and AMEM loses the 128 bytes of M-memory.
  EXPORTS = {
    first: Export.new(
      path: "s07-first/first.lmstate",
      facts: [
        "size 22745792", "icount 0", "fef 34002327735", "pc 34 (byte address 11537654)",
        "ap 634010", "ipmark 634010", "sp 634010", "sb 674004", "next-tick 16667",
        "events-delivered 0", "findcore-scan 263", "aging-scan 263", "frames recorded 696 of 8192"
      ]
    ),
    listener: Export.new(
      path: "s07-listener/listener.lmstate",
      facts: [
        "size 23570360", "icount 249999999", "fef 4012330075", "pc 326 (byte address 51541240)",
        "ap 2651027", "ipmark 2651077", "sp 2651100", "sb 7745023", "next-tick 250005000",
        "events-delivered 30", "findcore-scan 2560", "aging-scan 2560", "frames recorded 1495 of 8192"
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
