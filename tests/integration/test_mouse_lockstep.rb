# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "lockstep_session"
require_relative "typed_session"

# Mouse events in lockstep with the reference (docs/device-contract.md
# 7.3). From the typed session's date (TypedSession::DATE), SCRIPT sends
# four `mouse` lines at the idle Listener: a move that takes both 12-bit
# counters below 0, so they wrap to 3596, a move back by 30, and a press
# and release of the head switch. The reference replays SCRIPT
# (LockstepSession), recording the events it delivers, which must equal
# RECORDED; lm boot replays that log on T0. At the checkpoint, after the
# mouse lines, the two state images must be byte-identical: the I/O
# board's counters, switches and CSR in the IOBD block included.
#
# This checks device state only. Without (si:setup-cpt) nothing enters
# the Xbus interrupt's 60-cycle work at an idle Listener, so TRACK-MOUSE
# never reads the counters and the cursor does not move
# (profiles/100/evidence/E12.md, Idle mouse tracking); the screen says
# nothing about the mouse and is not compared. The scripted pointer
# session of plan.md S4.2 is docs/todo-mouse.md section 2. About 4 minutes of reference time and 8 of T0 time, one
# after the other.
class TestMouseLockstep < Minitest::Test
  RECORDED = File.join(LockstepSession::ROOT, "tests/fixtures/100/mouse-session.events")
  include LockstepSession
  # The counters start at 0: -500 wraps them to 3596, 30 brings them to
  # 3626 (octal 7052). Switch 4 is the head switch, MOUSE-R. The events
  # come 20000 boundaries apart, so a 60 Hz tick falls between any two.
  SCRIPT = TypedSession::DATE + <<~EVENTS
    170000000 mouse -500 -500 0
    170020000 mouse 30 30 0
    170040000 mouse 0 0 4
    170060000 mouse 0 0 0
  EVENTS
  CHECKPOINTS = [172_000_000].freeze
  # The reference's wall-time limit in seconds, and T0's step limit,
  # sized as TypedSession's.
  REFERENCE_SECONDS = 2400
  STEPS = 4_000_000 + (CHECKPOINTS.last * 64)

  def test_t0_image_equals_the_reference_after_mouse_events
    assert_lockstep_session(name: "mouse", script: SCRIPT, recorded: RECORDED, checkpoints: CHECKPOINTS,
                            steps: STEPS, seconds: REFERENCE_SECONDS)
  end
end
