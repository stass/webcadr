# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "lockstep_session"
require_relative "typed_session"

# Package S4.2 (plan.md): the scripted pointer session, in lockstep with
# the reference. From the typed session's date (TypedSession::DATE),
# SCRIPT runs (si:setup-cpt), which sets the TV's frame interrupt enable
# so that TRACK-MOUSE reads the mouse at an idle Listener
# (profiles/100/evidence/E12.md, Idle mouse tracking). It then pushes the
# cursor to the top left corner, (0, 0), with four large negative moves,
# moves it six steps down and right to (480, 432), and double-clicks the
# right button (switch value 4), which brings up the System menu
# (E12, The pointer session).
#
# Twelve steps would clip X at the right edge, so the script makes six.
# The four button lines are 20000 boundaries apart; the guest reads
# their transitions 17 to 33 ms of virtual time apart, well within its
# double-click time.
#
# The reference replays SCRIPT once per checkpoint (LockstepSession), the
# run to the last recording the events it delivers, which must equal
# RECORDED; lm boot replays that log on T0. At each checkpoint the two
# state images must be byte-identical, and at the last the two screens
# too. The reference's images must also show the pointer at work
# (MOUSE_WORDS), so that a session in which both machines ignore the
# mouse fails. The runs are made in a directory under LM_REF, kept when
# a check fails and removed otherwise. About 12 minutes, the reference's
# runs and T0's one after the other.
class TestS4Pointer < Minitest::Test
  RECORDED = File.join(LockstepSession::ROOT, "tests/fixtures/100/pointer-session.events")
  include LockstepSession
  SCRIPT = TypedSession::DATE + <<~EVENTS
    161000000 type (si:setup-cpt)
    161000000 key return
    170000000 mouse -500 -500 0
    170020000 mouse -500 -500 0
    170040000 mouse -500 -500 0
    170060000 mouse -500 -500 0
    170100000 mouse 30 30 0
    170120000 mouse 30 30 0
    170140000 mouse 30 30 0
    170160000 mouse 30 30 0
    170180000 mouse 30 30 0
    170200000 mouse 30 30 0
    170400000 mouse 0 0 4
    170420000 mouse 0 0 0
    170440000 mouse 0 0 4
    170460000 mouse 0 0 0
  EVENTS
  # After the homing moves, after the six steps, and with the menu up.
  CHECKPOINTS = [170_090_000, 170_300_000, 172_000_000].freeze
  # The mouse words of A memory in the reference's image at each
  # checkpoint, all fixnums: A 116 and 117 (A-MOUSE-X, -Y) the cursor at
  # (0, 0), then at (480, 432); at the last, A 126 and 127 (the buttons
  # buffer's in and out pointers) both 16, the four transitions queued
  # and read (E12, The pointer session).
  MOUSE_WORDS = [
    { 0o116 => 0o1200000000, 0o117 => 0o1200000000 },
    { 0o116 => 0o1200000740, 0o117 => 0o1200000660 },
    { 0o116 => 0o1200000740, 0o117 => 0o1200000660, 0o126 => 0o1200000020, 0o127 => 0o1200000020 }
  ].freeze
  # A version 3 image's AMEM section follows the 32-byte header and the
  # IDNT (256-byte) and CPU (384-byte) sections, each with a 16-byte
  # section header; its payload is 1024 little-endian 32-bit words
  # (docs/state-contract.md sections 2 and 3).
  AMEM_AT = 32 + (16 + 256) + (16 + 384)
  # The reference's wall-time limit in seconds, and T0's step limit,
  # sized as TypedSession's: ample, and a T0 that never reaches the last
  # checkpoint still ends.
  REFERENCE_SECONDS = 2400
  STEPS = 4_000_000 + (CHECKPOINTS.last * 64)

  def test_t0_images_and_screen_equal_the_reference_through_a_double_click_menu
    assert_lockstep_session(name: "s4-pointer", script: SCRIPT, recorded: RECORDED, checkpoints: CHECKPOINTS,
                            steps: STEPS, seconds: REFERENCE_SECONDS, screen: true) do |images|
      images.zip(CHECKPOINTS, MOUSE_WORDS).each do |image, b, words|
        a = a_memory(image)
        words.each { |at, want| assert_equal format("%011o", want), format("%011o", a[at]), "boundary #{b}: A #{at.to_s(8)}" }
      end
    end
  end

  private

  def a_memory(path)
    image = File.binread(path)
    assert_equal "AMEM", image.byteslice(AMEM_AT, 4), "#{path}: AMEM is not the third section"
    image.byteslice(AMEM_AT + 16, 4096).unpack("V1024")
  end
end
