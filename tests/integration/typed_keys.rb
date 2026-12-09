# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../../tools/lib/lm/keyboard"

# Text typed at the Space Cadet keyboard as the key lines of an event log
# (docs/lm.md, the event log). Each character is typed with the key the
# keyboard table (profiles/100/strata/keyboard.dl) gives it, chosen as the
# page chooses (tools/gen-keymap): a key that types it unshifted if there
# is one, else one with Shift, the lower key number first; a newline is
# Return and a space Space. A key is a press and a release, a shifted one
# inside Left Shift's, and the key transitions are STEP boundaries apart,
# as the Listener checkpoint's log of System 304 has them (this module
# writes that log byte for byte from its three lines).
module TypedKeys
  STEP = 20_000
  HEADER = "# usim adapter events 2: virtual time 1 us per macroinstruction and per clock read, " \
           "60 Hz tick every 16667 us"
  # The printing characters (tools/gen-keymap PRINTING).
  PRINTING = (0o40..0o176)

  module_function

  # The event log of groups, each [boundary, text]: the text's keys from
  # that boundary on. Raises KeyError for a character no key types.
  def log(groups)
    table = transitions
    lines = groups.flat_map do |at, text|
      text.each_char.flat_map { table.fetch(_1) }.each_with_index.map { |code, i| "#{at + (i * STEP)} key #{code.to_s(8)}" }
    end
    "#{[HEADER, *lines].join("\n")}\n"
  end

  # The boundary after the last key transition of text typed from at.
  def ends(at, text) = at + (text.each_char.sum { transitions.fetch(_1).size } * STEP)

  # Each character to its key transitions.
  def transitions
    @transitions ||= begin
      model = LM::Keyboard.load
      by_id = model.fetch("cadet_key").to_h { [_1[:id], _1] }
      by_label = by_id.values.to_h { [_1[:label], _1] }
      shift = by_label.fetch("Left Shift")
      stroke = ->(key) { [key[:press], key[:release]] }
      model.fetch("cadet_key_char")
           .select { PRINTING.cover?(_1[:char]) }
           .sort_by { [_1[:shift], by_id.fetch(_1[:key])[:code]] }
           .uniq { _1[:char] }
           .to_h do |row|
             key = stroke.call(by_id.fetch(row[:key]))
             [row[:char].chr, row[:shift] == 1 ? [shift[:press], *key, shift[:release]] : key]
           end
           .merge("\n" => stroke.call(by_label.fetch("Return")), " " => stroke.call(by_label.fetch("Space")))
           .freeze
    end
  end
end
