# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "lockstep_session"
require_relative "typed_session"

# Gate G2 (plan.md): the boot of LOD2 from power-on reaches the Listener
# and runs a scripted session in lockstep with the reference, the whole
# machine images equal at checkpoints. With LM_REF holding a build of the
# pinned fork, the reference replays the typed session (TypedSession: a
# date typed and confirmed at the cold boot's prompt, then a form at the
# Listener) once per checkpoint, in parallel, each run exporting a version
# 3 state image at its checkpoint and stopping there (docs/reference.md,
# State image export); the run to the last checkpoint records the keys it
# delivers. lm dev boot replays that log on T0 in one run to the last
# checkpoint, saving an image at each earlier one (--save-state-at) and at
# its stop (--save-state). At each checkpoint the two images
# must be byte-identical; for one that is not, the failure shows lm
# state-diff's report. The runs are made in a directory under LM_REF,
# kept when a check fails and removed otherwise; the reference's disk
# copies are always removed. About 4 minutes of reference time and 15 of
# T0 time, one after the other.
class TestG2Images < Minitest::Test
  RECORDED = File.join(LockstepSession::ROOT, "tests/fixtures/100/typed-session.events")
  include LockstepSession
  include TypedSession
  # The first boundary; one 10000 after the confirming y (typed at
  # 160000000); the Listener's banner complete; the form's value shown.
  CHECKPOINTS = [1, 160_010_000, 160_060_000, BOUNDARY].freeze

  def test_t0_images_equal_the_reference_images_at_every_checkpoint
    # check-g2w replays the committed copy of this recording.
    assert_lockstep_session(name: "g2-images", script: SCRIPT, recorded: RECORDED, checkpoints: CHECKPOINTS,
                            steps: STEPS, seconds: REFERENCE_SECONDS)
  end
end
