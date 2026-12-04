# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "lockstep_session"
require_relative "typed_session"

# Package S4.3 (plan.md): the garbage collector, in lockstep with the
# reference. From the typed session's date (TypedSession::DATE), SCRIPT
# turns the incremental collector on at the Listener, which flips at
# once, allocates under it, forces a second flip and allocates again,
# printing the collector's status after turning it on, after the forced
# flip and at the end. The reference replays SCRIPT once per checkpoint
# (LockstepSession), the run to the last recording the keys it delivers,
# which must equal RECORDED; lm boot replays that log on T0. At each
# checkpoint the two state images must be byte-identical, and at the last
# the two screens too. The runs are made in a directory under LM_REF,
# kept when a check fails and removed otherwise. About 6 minutes of
# reference time and 12 of T0 time, one after the other.
class TestS4Gc < Minitest::Test
  RECORDED = File.join(LockstepSession::ROOT, "tests/fixtures/100/gc-session.events")
  include LockstepSession
  # Each input comes 2000000 or more boundaries after the one before; the
  # reference's screens at sweeps of these boundaries show each answer
  # complete before the next input. (gc-on) warns that there may not be
  # enough free space for incremental collection and asks whether to
  # collect after all: the Return typed after the form reaches that
  # question as an invalid answer, so it is asked again, and y answers
  # it. It then asks whether to reclaim immediately, and n keeps the
  # collector incremental. It then prints "About to flip". The
  # allocating loops cons 200000 cells each, scavenging during consing.
  # (si:gc-flip-now) returns T, then the collector's process prints
  # "Flushing oldspace" and "About to flip": the first cycle completes
  # and a second flip follows.
  SCRIPT = TypedSession::DATE + <<~EVENTS
    170000000 type (gc-on)
    170000000 key return
    175000000 type y
    178000000 type n
    180000000 type (gc-status)
    180000000 key return
    195000000 type (dotimes (i 2000) (make-list 100))
    195000000 key return
    220000000 type (si:gc-flip-now)
    220000000 key return
    240000000 type (gc-status)
    240000000 key return
    260000000 type (dotimes (i 2000) (make-list 100))
    260000000 key return
    285000000 type (gc-status)
    285000000 key return
  EVENTS
  # The collector on and flipped, its status printed; the first loop's
  # NIL; the forced flip's messages printed; the last status printed.
  CHECKPOINTS = [192_000_000, 218_000_000, 238_000_000, 300_000_000].freeze
  # The reference's wall-time limit in seconds, and T0's step limit,
  # sized as TypedSession's: ample, and a T0 that never reaches the
  # last checkpoint still ends.
  REFERENCE_SECONDS = 2400
  STEPS = 4_000_000 + (CHECKPOINTS.last * 64)

  def test_t0_images_and_screen_equal_the_reference_with_the_collector_flipping
    assert_lockstep_session(name: "s4-gc", script: SCRIPT, recorded: RECORDED, checkpoints: CHECKPOINTS,
                            steps: STEPS, seconds: REFERENCE_SECONDS, screen: true)
  end
end
