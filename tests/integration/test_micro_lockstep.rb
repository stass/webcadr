# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"

# Microinstruction lockstep of T0 with the reference from power-on
# (tools/micro-lockstep). With LM_REF holding a build of the pinned fork,
# both record the first STEPS steps of the PROM with S lines, and every
# step T0 completes must equal the reference's: the comparison finds the
# records the same, or T0's incomplete where T0 stopped. `make
# check-micro-lockstep` runs the whole PROM, gate G1p. The records hold
# microcode words, so they stay in a temporary directory under LM_REF.
class TestMicroLockstep < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  STEPS = 20_000

  def test_t0_equals_the_reference_on_every_step_it_completes
    ref = ENV.fetch("LM_REF", "")
    skip "LM_REF with a built usim is not set" unless File.executable?(File.join(ref, "usim", "usim"))

    Dir.mktmpdir("micro-lockstep", ref) do |dir|
      output, status = Open3.capture2e({ "LM_REF" => ref, "LM" => ENV.fetch("LM") },
                                       File.join(ROOT, "tools", "micro-lockstep"),
                                       "--steps", STEPS.to_s, "--digest", "0", File.join(dir, "run"))
      assert_includes [0, 1], status.exitstatus, output
      assert_match(/^(the records are the same|the T0 record is incomplete: .*agree to step \d+)$/, output)
    end
  end
end
