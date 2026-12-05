# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# The S4.4 session's script (docs/chaosnet-peer.md 11), shared by the
# session test in T0 (test_s4_peer.rb) and its lockstep with the
# reference (test_s4_peer_lockstep.rb). With the Chaosnet peer attached and
# a start time, the boot takes the date from the peer's TIME answer, so
# no date is typed; the script then loads the LOCAL-FILE system from the
# peer and formats the FILE partition.
#
# The keys come from tests/fixtures/100/cadet-keys.events: the events.log
# of a reference run (start_time 2026-12-03 00:00:00) replaying
# `175000000 type TYPED` and `175000000 key return`.
module PeerSession
  ROOT = File.expand_path("../..", __dir__)
  START_TIME = "2026-12-03 00:00:00"
  # 2026-12-03 00:00:00 GMT in seconds since 1900.
  START_SECONDS = 4_005_244_800

  # The keys of each character: the reference's recording of TYPED typed
  # and then Return (cadet-keys.events), a press and a release each, the
  # capital inside Shift's.
  KEYS = File.join(ROOT, "tests/fixtures/100/cadet-keys.events")
  TYPED = "abcdefghijklmnopqrstuvwxyz():-'Y 0123456789"

  # Each line at a count by which T0's run shows its prompt. A form is
  # read when its parenthesis closes, so it takes no Return: a Return
  # after make-system's form would answer the login prompt with an empty
  # name. The guest asks for the user name, then one confirmation
  # (S, Y, or N) before loading; LOCAL-FILE is loaded by 250000000; the
  # format asks (Yes or No), read as a line, by 270000000.
  SCRIPT = [
    [170_000_000, "(time:print-current-time)\n"],
    [175_000_000, "(make-system (quote local-file))"],
    [185_000_000, "lispm\n"],
    [215_000_000, "Y"],
    [255_000_000, "(fboundp 'fs:boot-file-system)"],
    [260_000_000, "(fs:initialize-file-system)"],
    [270_000_000, "Yes\n"]
  ].freeze

  module_function

  # SCRIPT as `key CODE` lines, every key of a line at its count.
  def script_log
    table = key_table
    SCRIPT.flat_map { |count, text| text.each_char.flat_map { table.fetch(_1) }.map { "#{count} key #{_1}" } }
          .join("\n") + "\n"
  end

  # Each character of TYPED and Return to its codes, in the recording's
  # order. script_log raises KeyError for a character the table lacks.
  def key_table
    codes = File.readlines(KEYS).grep_v(/\A#/).map { _1.split.fetch(2) }
    chars = "#{TYPED}\n".chars
    widths = chars.map { _1.match?(/[A-Z]/) ? 4 : 2 }
    raise ArgumentError, "#{KEYS} does not hold the keys of TYPED and Return" unless widths.sum == codes.size

    chars.zip(widths.map { codes.shift(_1) }).to_h
  end
end
