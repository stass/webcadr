# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# A typed session the reference replays (docs/reference.md,
# Deterministic mode): SCRIPT types a date at the cold boot's prompt,
# confirms it, and types FORM at the Listener; by boundary BOUNDARY the
# form's value is on the screen. Shared by test_replay_screen.rb and
# test_g2_images.rb, which include it, and test_g2w_images.rb;
# test_s4_errors.rb, test_s4_gc.rb, test_s4_windows.rb,
# test_s4_pointer.rb and test_mouse_lockstep.rb start from its DATE.
module TypedSession
  FORM = "(expt 2 10)"
  FORM_AT = 230_000_000
  # The date prompt is up by 150000000; after the confirming y, the
  # Listener's banner is complete by 160060000 (not yet at 160030000).
  DATE = <<~EVENTS
    150000000 type 12/2/86 12:00
    150000000 key return
    160000000 type y
  EVENTS
  SCRIPT = DATE + <<~EVENTS
    #{FORM_AT} type #{FORM}
    #{FORM_AT} key return
  EVENTS
  BOUNDARY = 250_000_000
  # The reference's wall-time limit in seconds, and T0's step limit: the
  # session takes about 37 steps a boundary, so this is ample and a T0
  # that never reaches the boundary still ends.
  REFERENCE_SECONDS = 2400
  STEPS = 4_000_000 + (BOUNDARY * 64)
end
