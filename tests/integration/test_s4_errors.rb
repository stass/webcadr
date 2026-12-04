# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "lockstep_session"
require_relative "typed_session"

# Package S4.1 (plan.md): the error handler, in lockstep with the
# reference. From the typed session's date (TypedSession::DATE), SCRIPT
# types three erring forms at the Listener and handles each in the
# debugger: a type error that is inspected and proceeded with a
# replacement argument, an unbound variable proceeded with a value, and
# a wrong-number-of-arguments error that is aborted. The reference
# replays SCRIPT once per checkpoint (LockstepSession), the run to the
# last recording the keys it delivers, which must equal RECORDED; lm boot
# replays that log on T0. At each checkpoint, one after each error's
# handling, the two state images must be byte-identical, and at the last
# the two screens too. The runs are made in a directory under LM_REF,
# kept when a check fails and removed otherwise. About 7 minutes of
# reference time and 12 of T0 time, one after the other.
class TestS4Errors < Minitest::Test
  RECORDED = File.join(LockstepSession::ROOT, "tests/fixtures/100/error-session.events")
  include LockstepSession
  # Each input comes 5000000 or more boundaries after the one before; the
  # reference's screens at sweeps of these boundaries show each answer
  # complete before the next input. A debugger first asks whether to
  # enter it (y). Control-B prints a backtrace: Control is held by its
  # down and up codes, 76200020 and 76200420, as the reference records
  # its `key ctrl` (a `key NAME` presses and releases). Resume takes the
  # first proceed option, which reads a form; for the replacement argument
  # the debugger then asks to confirm the form's value (y), for the
  # unbound variable it does not. Abort returns to the Listener.
  SCRIPT = TypedSession::DATE + <<~EVENTS
    170000000 type (car 5)
    170000000 key return
    180000000 type y
    190000000 key 76200020
    190000000 key b
    190000000 key 76200420
    200000000 key resume
    205000000 type (list 7)
    205000000 key return
    215000000 type y
    230000000 type foo
    230000000 key return
    240000000 type y
    250000000 key resume
    255000000 type 7
    255000000 key return
    275000000 type (cons 1)
    275000000 key return
    285000000 type y
    295000000 key abort
  EVENTS
  # The value 7 of (car (list 7)) printed; the value 7 given for foo
  # printed; the Listener back at top level after the abort.
  CHECKPOINTS = [225_000_000, 272_000_000, 305_000_000].freeze
  # The reference's wall-time limit in seconds, and T0's step limit,
  # sized as TypedSession's: ample, and a T0 that never reaches the
  # last checkpoint still ends.
  REFERENCE_SECONDS = 2400
  STEPS = 4_000_000 + (CHECKPOINTS.last * 64)

  def test_t0_images_and_screen_equal_the_reference_after_each_error
    assert_lockstep_session(name: "s4-errors", script: SCRIPT, recorded: RECORDED, checkpoints: CHECKPOINTS,
                            steps: STEPS, seconds: REFERENCE_SECONDS, screen: true)
  end
end
