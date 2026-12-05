# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "peer_session"

# The upload and download session of docs/chaosnet-peer.md (package P10;
# sections 5.6, 6.3, 6.4 and 12), in T0: lm boot from power-on with the
# Chaosnet peer, deterministic time, a start time, the release pack, two
# uploads and a download directory whose file limit is lowered to
# LIMIT bytes. At the Listener the script copies the uploaded text, which
# holds tabs and form feeds, from /upload/ to /download/ with COPY-FILE
# and :CHARACTERS T, logging in at the prompt the first FILE access
# raises; it then copies a text longer than LIMIT the same way, which the
# peer fails past the limit.
#
# The checks: the download directory holds the first file with exactly
# the uploaded bytes, and nothing under the second's name; the peer's
# trace shows the first copy's OPEN WRITE, the UKC to its
# CHANGE-PROPERTIES and the CLOSE that handed the file over, and the
# second copy's LOS on its data connection; the run's record replays
# without the peer to the same screen and state image
# (docs/chaosnet-peer.md 3.1). The screen's text is not read.
#
# Needs the release disk (RELEASE_DISK) and the pack `make pack` builds
# (LM_PACK); skipped, with a message, without either. About 12 minutes:
# two T0 runs of BOUNDARY boundaries.
class TestS4PeerFiles < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  BOUNDARY = 270_000_000
  STEPS = 4_000_000 + (BOUNDARY * 64)
  LIMIT = 1000

  # ASCII text with tabs and form feeds, carried unchanged both ways (5.6).
  NOTES = "Notes from the host\n\tindented by a tab\n\fA new page\n\t\ttwo tabs\tand one\n\f\n".b.freeze
  # Longer than LIMIT: the write fails past it.
  BIG = ((("0123456789abcdef" * 4) + "\n").b * 20).freeze

  # The keys of the characters PeerSession::TYPED lacks, from the keyboard
  # table (profiles/100/strata/keyboard.dl): '"' is Shift and the apostrophe key
  # (key_apostrophe_center_dot, shift 1), '/' the question/integral key
  # unshifted (key_question_integral), '.' the period key (key_period).
  # Each is a press and a release; the shifted one inside Shift's.
  LEFT_SHIFT = %w[76200024 76200424].freeze
  EXTRA_KEYS = {
    '"' => [LEFT_SHIFT[0], "76200133", "76200533", LEFT_SHIFT[1]],
    "/" => %w[76200174 76200574],
    "." => %w[76200074 76200474]
  }.freeze

  # The Listener reads with the traditional syntax, where / quotes the
  # next character, so each / of a pathname is typed twice.
  COPY_NOTES = '(copy-file "mit-oz://upload//notes.text" "mit-oz://download//notes.text" :characters t)'
  COPY_BIG = '(copy-file "mit-oz://upload//big.text" "mit-oz://download//big.text" :characters t)'

  # Each line at a count by which T0's run shows its prompt: the Listener
  # by 170000000, the login prompt after the first copy's form, the
  # second copy once the first is done.
  SCRIPT = [
    [175_000_000, COPY_NOTES],
    [190_000_000, "lispm\n"],
    [225_000_000, COPY_BIG]
  ].freeze

  # A long line typed at one count loses keys past the keyboard: a form
  # of 82 characters reached the Listener without its last 22, though
  # every key was delivered (docs/lockstep.md section 2, provisional). A
  # line is therefore typed in pieces of at most CHUNK characters,
  # PIECE_SPACING boundaries apart; S4.4's lines, of at most 30
  # characters, are typed whole.
  CHUNK = 24
  PIECE_SPACING = 1_000_000

  def setup
    @disk = ENV.fetch("RELEASE_DISK", "")
    @pack = ENV.fetch("LM_PACK", "")
    skip "no release disk at #{@disk.inspect} (set RELEASE_DISK)" unless File.file?(@disk)
    skip "no pack at #{@pack.inspect} (make pack; set LM_PACK)" unless File.file?(@pack)
    @dir = Dir.mktmpdir("s4-peer-files", File.dirname(@disk))
  end

  # The runs' directory stays when a check fails, for diagnosis.
  def teardown
    FileUtils.rm_rf(@dir) if @dir && passed?
  end

  def test_a_text_copied_from_upload_to_download_keeps_its_bytes_and_one_past_the_limit_fails
    script = File.join(@dir, "script.events")
    recorded = File.join(@dir, "recorded.events")
    downloads = File.join(@dir, "downloads")
    uploads = File.join(@dir, "uploads")
    FileUtils.mkdir_p([downloads, uploads])
    File.binwrite(File.join(uploads, "notes.text"), NOTES)
    File.binwrite(File.join(uploads, "big.text"), BIG)
    File.write(script, script_log)
    run = boot("peer", "--events", script, "--peer-pack", @pack, "--start-time", PeerSession::START_TIME,
               "--peer-trace", "--record", recorded,
               "--upload", File.join(uploads, "notes.text"), "--upload", File.join(uploads, "big.text"),
               "--download-dir", downloads, "--download-limit", LIMIT.to_s)

    assert_equal ["notes.text"], Dir.children(downloads)
    assert_equal NOTES, File.binread(File.join(downloads, "notes.text"))
    assert_trace(File.join(@dir, "peer.err"))

    replay = boot("replay", "--events", recorded)
    assert_equal run[:digest], replay[:digest]
    assert File.binread(run[:screen]) == File.binread(replay[:screen]), "the screens differ"
    out, err, status = Open3.capture3(ENV.fetch("LM"), "state-diff", run[:image], replay[:image])
    assert_equal [["differences 0"], 0], [out.lines(chomp: true), status.exitstatus], err
  end

  def test_uploads_and_downloads_need_a_start_time_and_uploads_one_from_1970
    file = File.join(@dir, "f")
    File.write(file, "x")
    [["--peer-pack", @pack, "--upload", file],
     ["--peer-pack", @pack, "--download-dir", @dir],
     ["--peer-pack", @pack, "--start-time", "1969-12-31 23:59:59", "--upload", file],
     ["--peer-pack", @pack, "--start-time", PeerSession::START_TIME, "--download-limit", "10"],
     ["--peer-pack", @pack, "--start-time", PeerSession::START_TIME, "--download-dir", @dir,
      "--download-limit", "16777217"],
     ["--upload", file, "--start-time", PeerSession::START_TIME]].each do |options|
      _, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--steps", "1000", *options, PROM, @disk)
      assert_equal 2, status.exitstatus, options.inspect
      assert_match(/\Ausage: lm boot/, err)
    end
  end

  private

  # SCRIPT as `key CODE` lines, every key of a piece (pieces) at the
  # piece's count.
  def script_log
    table = PeerSession.key_table.merge(EXTRA_KEYS)
    SCRIPT.flat_map { |count, text| pieces(count, text) }
          .flat_map { |count, piece| piece.each_char.flat_map { table.fetch(_1) }.map { "#{count} key #{_1}" } }
          .join("\n") + "\n"
  end

  # text in pieces of CHUNK characters, the first at count and each next
  # one PIECE_SPACING boundaries later.
  def pieces(count, text) =
    text.chars.each_slice(CHUNK).with_index.map { |chars, i| [count + (i * PIECE_SPACING), chars.join] }

  # Runs lm boot to BOUNDARY with options, saving the screen and the state
  # image under name; returns them and the record digest.
  def boot(name, *options)
    screen = File.join(@dir, "#{name}.pbm")
    image = File.join(@dir, "#{name}.lmstate")
    out, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--boundaries", BOUNDARY.to_s, "--steps", STEPS.to_s,
                                      "--screen", screen, "--save-state", image, *options, PROM, @disk)
    File.write(File.join(@dir, "#{name}.err"), err)
    assert_equal 0, status.exitstatus, err.lines.last(5).join
    {screen:, image:, digest: out.lines.grep(/\Adigest /).first}
  end

  # The first copy opened its output, was refused CHANGE-PROPERTIES, went
  # on and closed the file, which the native sink saved; the second
  # opened its output and lost its data connection past the limit, and
  # the CLOSE it sent next on the released handle got UKC.
  def assert_trace(trace)
    lines = File.readlines(trace, chomp: true)
    assert_operator lines.grep(%r{<- .*OPEN WRITE .*/download/notes\.text}).size, :>=, 1
    assert_operator lines.grep(/-> .*ERROR UKC F Properties are not kept/).size, :>=, 1
    assert_operator lines.grep(%r{-> .*CLOSE \d\d/\d\d/\d\d \d\d:\d\d:\d\d #{NOTES.bytesize}\\215/download/notes\.text}).size, :>=, 1
    assert_includes lines, "lm: download notes.text saved, #{NOTES.bytesize} bytes"
    assert_operator lines.grep(%r{<- .*OPEN WRITE .*/download/big\.text}).size, :>=, 1
    assert_operator lines.grep(/peer -> op 011 .*Write failed/).size, :>=, 1
    assert_operator lines.grep(/-> .* O\d+ ERROR UKC F Unknown handle/).size, :>=, 1
  end
end
