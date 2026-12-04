# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "lockstep_session"
require_relative "typed_session"

# Package S4.2 (plan.md): window-system screens, in lockstep with the
# reference, driven from the keyboard. From the typed session's date
# (TypedSession::DATE), SCRIPT selects the editor with System E, types a
# definition into its buffer and evaluates it there, selects Peek with
# System P and switches it to its process display, and returns to Lisp
# Listener 1 with System L, where it calls the function the editor
# defined. The reference replays SCRIPT once per checkpoint
# (LockstepSession), the run to the last recording the keys it delivers,
# which must equal RECORDED; lm boot replays that log on T0. At each
# checkpoint, one on each screen the session shows (the editor, Peek's
# help, Peek's process display, the Listener), the two state images must
# be byte-identical, and at the last the two screens too. The runs are
# made in a directory under LM_REF, kept when a check fails and removed
# otherwise. About 15 minutes, the reference's runs and T0's one after
# the other. The pointer half of the package is not here: the
# reference's replay and T0's event log carry no mouse events (TODO.md).
class TestS4Windows < Minitest::Test
  RECORDED = File.join(LockstepSession::ROOT, "tests/fixtures/100/windows-session.events")
  include LockstepSession
  # The inputs at one count form a group, and each group comes 5000000 or
  # more boundaries after the one before; the reference's screens at
  # sweeps of these boundaries show each screen complete before the next
  # group. Control-Shift-E evaluates the
  # definition: the reference's screen shows TWO in the editor's echo area
  # by 188000000. Control is held by its down and up codes, as in
  # test_s4_errors.rb, and the typed capital E adds Shift. Peek opens on
  # its help, which asks for any character to dismiss it (space); p then
  # selects its process display.
  SCRIPT = TypedSession::DATE + <<~EVENTS
    170000000 key system
    170000000 key e
    180000000 type (defun two (x) (list x x))
    185000000 key 76200020
    185000000 type E
    185000000 key 76200420
    190000000 key system
    190000000 key p
    200000000 key space
    205000000 type p
    220000000 key system
    220000000 key l
    230000000 type (two 12)
    230000000 key return
  EVENTS
  # The editor with the evaluated definition; Peek's help; Peek's process
  # display; the Listener with (two 12)'s value.
  CHECKPOINTS = [188_000_000, 199_000_000, 218_000_000, 245_000_000].freeze
  # The reference's wall-time limit in seconds, and T0's step limit,
  # sized as TypedSession's: ample, and a T0 that never reaches the
  # last checkpoint still ends.
  REFERENCE_SECONDS = 2400
  STEPS = 4_000_000 + (CHECKPOINTS.last * 64)

  def test_t0_images_and_screen_equal_the_reference_across_window_selections
    assert_lockstep_session(name: "s4-windows", script: SCRIPT, recorded: RECORDED, checkpoints: CHECKPOINTS,
                            steps: STEPS, seconds: REFERENCE_SECONDS, screen: true)
  end
end
