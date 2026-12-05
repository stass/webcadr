# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"

# The session test of plan.md S4.4 (docs/chaosnet-peer.md 11), in T0: lm
# boot from power-on with the Chaosnet peer attached under deterministic
# time, a start time and the release pack. The boot takes the date from
# the peer's TIME answer, so no date is typed; SCRIPT then loads the
# LOCAL-FILE system from the peer and formats the FILE partition. The run
# records every input it delivers and saves a checkpoint while LOCAL-FILE
# loads; a second run replays that log without the peer, and a third
# resumes the checkpoint from the log without the peer, and each must
# leave the same machine (docs/chaosnet-peer.md 3.1).
#
# The checks: the recorded log's first packet is the TIME answer, with the
# start time (the boot then shows no date prompt, so the typed forms reach
# the Listener); the peer served the system's files (its trace); the
# saved disk's label gives the FILE partition the comment
# "LM File System" and the partition's first block is no longer zero; the
# replay's screen, state image and record digest equal the run's, and the
# resumed run's screen and state image do. The screen's text is not read:
# these facts say the same without a font.
#
# The keys come from tests/fixtures/100/cadet-keys.events: the events.log
# of a reference run (start_time 2026-12-03 00:00:00) replaying
# `175000000 type TYPED` and `175000000 key return`.
#
# Needs the release disk (RELEASE_DISK) and the pack `make pack` builds
# (LM_PACK); skipped, with a message, without either. About 30 minutes:
# two T0 runs of 330000000 boundaries and one of 90000000.
class TestS4Peer < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  START_TIME = "2026-12-03 00:00:00"
  # 2026-12-03 00:00:00 GMT in seconds since 1900.
  START_SECONDS = 4_005_244_800

  # The keys of each character: the reference's recording of TYPED typed
  # and then Return (cadet-keys.events), a press and a release each, the
  # capital inside Shift's.
  KEYS = File.join(ROOT, "tests/fixtures/100/cadet-keys.events")
  TYPED = "abcdefghijklmnopqrstuvwxyz():-'Y 0123456789"

  # Each line at a count by which the T0 run shows its prompt. A form is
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
  BOUNDARY = 330_000_000
  # While LOCAL-FILE's files are read from the peer.
  CHECKPOINT = 240_000_000
  STEPS = 4_000_000 + (BOUNDARY * 64)

  # The FILE partition (docs/chaosnet-peer.md 11; test_release_label.rb).
  FILE_START = 260_628
  BLOCK_BYTES = 1024

  def setup
    @disk = ENV.fetch("RELEASE_DISK", "")
    @pack = ENV.fetch("LM_PACK", "")
    skip "no release disk at #{@disk.inspect} (set RELEASE_DISK)" unless File.file?(@disk)
    skip "no pack at #{@pack.inspect} (make pack; set LM_PACK)" unless File.file?(@pack)
    @dir = Dir.mktmpdir("s4-peer", File.dirname(@disk))
  end

  # The runs' directory stays when a check fails, for diagnosis.
  def teardown
    FileUtils.rm_rf(@dir) if @dir && passed?
  end

  def test_the_session_loads_local_file_and_formats_file_and_replays_and_resumes_without_the_peer
    script = File.join(@dir, "script.events")
    recorded = File.join(@dir, "recorded.events")
    checkpoint = File.join(@dir, "checkpoint.lmstate")
    File.write(script, script_log)
    run = boot("peer", "--events", script, "--peer-pack", @pack, "--start-time", START_TIME, "--peer-trace",
               "--record", recorded, "--save-state-at", "#{CHECKPOINT}:#{checkpoint}",
               "--save-disk", File.join(@dir, "disk.img"))

    assert_time_answer(recorded)
    assert_files_served(File.join(@dir, "peer.err"))
    assert_file_system(File.join(@dir, "disk.img"))

    replay = boot("replay", "--events", recorded)
    assert_equal run[:digest], replay[:digest]
    assert_same_machine(run, replay)

    resumed = boot("resumed", "--load-state", checkpoint, "--events", recorded)
    assert_same_machine(run, resumed)
    assert_checkpoint_refuses_logs_not_its_own(checkpoint, script)
  end

  # The peer is the run's only packet source (docs/chaosnet-peer.md 3.1).
  def test_a_log_holding_a_packet_is_refused_with_the_peer
    log = File.join(@dir, "packet.events")
    File.write(log, "10 key 76200123\n20 chaos 2400 0 3050 0 3060 0 0 0 3050 3060 0\n")
    _, err, status = lm_boot("--events", log, "--peer-pack", @pack)
    assert_equal 2, status.exitstatus
    assert_match(/the event log holds packets/, err)
  end

  def test_options_out_of_their_time_are_refused
    [["--peer-pack", @pack, "--start-time", "2026-12-03 0:00:00"],
     ["--peer-pack", @pack, "--start-time", "2035-02-29 00:00:00"],
     ["--peer-pack", @pack, "--start-time", START_TIME, "--interactive"],
     ["--start-time", START_TIME],
     ["--interactive", "--record", File.join(@dir, "r.events")]].each do |options|
      _, err, status = lm_boot(*options)
      assert_equal 2, status.exitstatus, options.inspect
      assert_match(/\Ausage: lm boot/, err)
    end
  end

  private

  def lm_boot(*options) =
    Open3.capture3(ENV.fetch("LM"), "boot", "--steps", "1000", *options, PROM, @disk)

  # SCRIPT as `key CODE` lines, every key of a line at its count.
  def script_log
    SCRIPT.flat_map { |count, text| text.each_char.flat_map { keys_of(_1) }.map { "#{count} key #{_1}" } }
          .join("\n") + "\n"
  end

  def keys_of(char) = key_table.fetch(char) { flunk "no recorded key for #{char.inspect}" }

  # Each character of TYPED and Return to its codes, in the recording's order.
  def key_table
    @key_table ||= begin
      codes = File.readlines(KEYS).grep_v(/\A#/).map { _1.split.fetch(2) }
      chars = "#{TYPED}\n".chars
      widths = chars.map { _1.match?(/[A-Z]/) ? 4 : 2 }
      assert_equal widths.sum, codes.size, "#{KEYS} holds the keys of TYPED and Return"
      chars.zip(widths.each_with_object([]) { |w, a| a << codes.shift(w) }).to_h
    end
  end

  # Runs lm boot to BOUNDARY with options, saving the screen and the state
  # image under name; returns them and the record digest.
  def boot(name, *options)
    screen = File.join(@dir, "#{name}.pbm")
    image = File.join(@dir, "#{name}.lmstate")
    out, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--boundaries", BOUNDARY.to_s, "--steps", STEPS.to_s,
                                      "--screen", screen, "--save-state", image, *options, PROM, @disk)
    File.write(File.join(@dir, "#{name}.err"), err)
    assert_equal 0, status.exitstatus, err.lines.last(5).join
    assert_match(/\Astop BOUNDARY: /, out)
    {screen:, image:, digest: out.lines.grep(/\Adigest /).first}
  end

  # The first packet the run delivered is the TIME answer: ANS, its 32 bits the start time plus whole virtual seconds.
  def assert_time_answer(log)
    first = File.readlines(log).grep(/\A\d+ chaos /).first
    refute_nil first, "no packet was delivered"
    words = first.split.drop(2).map { Integer(_1, 8) }
    assert_equal 0o5, words[0] >> 8, "the first packet is an ANS: #{first}"
    seconds = words[8] | (words[9] << 16)
    assert_operator seconds, :>=, START_SECONDS
    assert_operator seconds, :<, START_SECONDS + 3600
  end

  # A run without the peer leaves the peer run's machine and screen
  # (docs/chaosnet-peer.md 3.1): the images are the same, events_delivered
  # included, since it counts every input, logged or the peer's.
  def assert_same_machine(run, other)
    assert File.binread(run[:screen]) == File.binread(other[:screen]), "the screens differ: #{run[:screen]} and #{other[:screen]}"
    out, err, status = Open3.capture3(ENV.fetch("LM"), "state-diff", run[:image], other[:image])
    assert_equal [["differences 0"], 0], [out.lines(chomp: true), status.exitstatus], err
  end

  # A log that does not hold the checkpoint's inputs is refused before the
  # run, and so is a continuation script with a line due before the
  # checkpoint (docs/chaosnet-peer.md 3.1): the session's script types its
  # first line at 170000000.
  def assert_checkpoint_refuses_logs_not_its_own(checkpoint, script)
    short = File.join(@dir, "short.events")
    File.write(short, "0 key 0101\n")
    _, err, status = lm_boot("--load-state", checkpoint, "--events", short)
    assert_equal [2, true], [status.exitstatus, err.include?("the event log does not fit the state image")], err
    _, err, status = lm_boot("--load-state", checkpoint, "--events", script, "--peer-pack", @pack)
    assert_equal [2, true], [status.exitstatus, err.include?("the continuation script's event 0 (from 0) is due at")], err
  end

  # The guest opened each QFASL file of LOCAL-FILE for reading, in the
  # order of docs/chaosnet-peer.md section 1, and the peer answered each
  # OPEN, never an error.
  def assert_files_served(trace)
    lines = File.readlines(trace)
    opened = lines.filter_map { _1[%r{<- .*OPEN READ BINARY BYTE-SIZE 16\\215/tree/file/(\w+)\.qfasl}, 1] }
    assert_equal %w[fsdefs fsstr fsguts fsacc], opened
    answers = lines.grep(/-> .*"T\d+ I\d+ OPEN \d/).size
    assert_operator answers, :>=, opened.size
    assert_empty lines.grep(/ERROR (?!FNF)/), "the peer refused a command"
  end

  def assert_file_system(disk)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "label", disk)
    assert status.success?, err
    assert_match(/^partition "FILE" start #{FILE_START}, size \d+, comment "LM File System"$/, out)
    first = File.open(disk, "rb") { _1.pread(BLOCK_BYTES, FILE_START * BLOCK_BYTES) }
    refute first.bytes.all?(&:zero?), "the FILE partition's first block is still zero"
  end
end
