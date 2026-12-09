# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "json"
require "minitest/autorun"
require "open3"
require "tmpdir"
require "zlib"
require_relative "../../tools/lib/lm/disk"
require_relative "../../tools/lib/lm/microload_fixtures"
require_relative "../../tools/lib/lm/sources"
require_relative "typed_keys"

# The world gate (docs/worlds.md 6; make check-world WORLD=...): T0
# cold-boots the world's release disk from power-on with the Chaosnet
# peer, deterministic time, a start time, the world's pack, one upload and
# a download directory, and types a session at the Listener. The first
# form logs in and writes, through the peer to /download/, the value of
# (login 'lispm) and of a probe of one file under each root the world's
# tree serves; the second copies the upload to /download/.
#
# The checks are mechanical: the disk's MCR1 partition is the one the
# microload fixtures were cut from (profiles/100/sources.lock), which T1's
# module, served for every world, compiles; the peer's trace begins with
# the guest's RFC
# to contact TIME and the peer's answer; the trace holds the LOGIN and an
# OPEN of each probed path; the file the first form wrote holds T and
# then no NIL, one value per probe; the copy has the upload's bytes. What
# the band prints on its screen is not read.
#
# Needs WORLD, the world's disk in LM_SOURCES and the pack `make pack`
# builds (LM_PACK); skipped, with a message, without them. One T0 run of
# the world's STOP boundaries: about 5 minutes for System 304, 10 for
# System 100.
class TestWorld < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PROM = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
  START_TIME = "2026-12-08 12:00:00"
  NOTES = "Uploaded to check the world's file peer.\nA second line.\n".b.freeze

  # What the session of a world needs: the boundary by which its Listener
  # is idle after a cold boot with the peer, the host prefix its pathnames
  # reach the peer by, and the logical pathname of one file under each
  # root of its tree with the path the peer is asked for. The files are
  # entries of the world's pack (build/pack/census*.txt lists them).
  Session = Data.define(:listener_at, :host, :probes)
  Probe = Data.define(:pathname, :path)
  SESSIONS = {
    # The Listener by 170,000,000 (tests/integration/test_s4_peer.rb);
    # MIT-OZ: as the S4 peer sessions type it
    # (tests/integration/test_s4_peer_files.rb); SYS: <dir>; at /tree/<dir>/
    # (profiles/100/world.json, tree).
    "100" => Session.new(listener_at: 175_000_000, host: "mit-oz:",
                         probes: [Probe.new(pathname: "SYS: SYS; QMISC LISP", path: "/tree/sys/qmisc.lisp")]),
    # The Listener idle by 48,000,000, OZ: the host (typed with a space
    # after the colon, as the evidence's forms are), SYS: SYS; at /sys/sys/
    # and SYS: SITE; at /ams/site/ (profiles/304/evidence/site.md, Method
    # and results 6 and 11).
    "304" => Session.new(listener_at: 50_000_000, host: "oz: ",
                         probes: [Probe.new(pathname: "SYS: SYS; QMISC LISP", path: "/sys/sys/qmisc.lisp"),
                                  Probe.new(pathname: "SYS: SITE; HSTTBL LISP", path: "/ams/site/hsttbl.lisp")])
  }.freeze
  # Boundaries after a form's last key before the next form, and after the
  # last form's last key to the stop: time for the login, the probes and
  # the copy to finish.
  GAP = 25_000_000
  TAIL = 30_000_000

  def setup
    @world = ENV.fetch("WORLD", "")
    @session = SESSIONS[@world]
    skip "no session for world #{@world.inspect} (set WORLD)" unless @session
    record = JSON.parse(File.read(File.join(ROOT, "profiles", @world, "world.json")), symbolize_names: true)
    @disk_gz = File.join(ENV.fetch("LM_SOURCES", ""), record.fetch(:disk))
    @pack = ENV.fetch("LM_PACK", "")
    skip "no release disk at #{@disk_gz.inspect} (set LM_SOURCES)" unless File.file?(@disk_gz)
    skip "no pack at #{@pack.inspect} (make pack; set LM_PACK)" unless File.file?(@pack)
    @dir = Dir.mktmpdir("check-world-#{@world}", ENV.fetch("LM_WORK", Dir.tmpdir))
  end

  # The run's directory stays when a check fails, for diagnosis.
  def teardown
    FileUtils.rm_rf(@dir) if @dir && passed?
  end

  def test_the_disk_loads_the_microload_the_fixtures_were_cut_from
    lock = LM::Sources.parse_lock(File.read(File.join(ROOT, "profiles/100/sources.lock")))
    pinned = lock.fixtures.find { _1.path == "tests/fixtures/100/microload/mcr1.imem" }.input_sha256
    table = LM::Disk.load(File.join(ROOT, "profiles/100")).table
    partition, = LM::MicroloadFixtures.partition(File.binread(@disk_gz), table:)
    assert_equal pinned, Digest::SHA256.hexdigest(partition)
  end

  def test_the_world_boots_with_the_peer_logs_in_reads_its_tree_and_copies_an_upload
    disk = File.join(@dir, "disk.img")
    Zlib::GzipReader.open(@disk_gz) { |gz| File.open(disk, "wb") { IO.copy_stream(gz, _1) } }
    downloads = File.join(@dir, "downloads")
    FileUtils.mkdir_p(downloads)
    upload = File.join(@dir, "notes.text")
    File.binwrite(upload, NOTES)
    script = File.join(@dir, "script.events")
    File.write(script, TypedKeys.log(groups))
    stop = stop_boundary
    out, err, status = Open3.capture3(ENV.fetch("LM"), "boot", "--boundaries", stop.to_s,
                                      "--steps", (4_000_000 + (stop * 64)).to_s,
                                      "--screen", File.join(@dir, "screen.pbm"), "--events", script,
                                      "--peer-pack", @pack, "--start-time", START_TIME, "--peer-trace",
                                      "--upload", upload, "--download-dir", downloads, PROM, disk)
    File.write(File.join(@dir, "boot.out"), out)
    File.write(File.join(@dir, "peer.err"), err)
    assert_equal 0, status.exitstatus, err.lines.last(5).join

    assert_trace(err.lines(chomp: true))
    assert_results(File.join(downloads, "world.text"))
    assert_equal NOTES, File.binread(File.join(downloads, "notes.text")), "the copy of the upload differs"
  end

  private

  # The Listener reads with the traditional syntax, where / quotes the next
  # character, so each / of a pathname is typed twice.
  def results_form
    file = "#{@session.host}//download//world.text"
    probes = @session.probes.map { "(print (probef \"#{_1.pathname}\") s)" }.join(" ")
    "(let ((l (login 'lispm))) (with-open-file (s \"#{file}\" :direction :output) (print l s) #{probes}))"
  end

  def copy_form =
    "(copy-file \"#{@session.host}//upload//notes.text\" \"#{@session.host}//download//notes.text\" :characters t)"

  # The two forms, each GAP boundaries after the previous one's last key.
  def groups
    first = [@session.listener_at, results_form]
    [first, [TypedKeys.ends(*first) + GAP, copy_form]]
  end

  def stop_boundary = TypedKeys.ends(*groups.last) + TAIL

  # The first packets: the guest's RFC to contact TIME and the peer's ANS;
  # then the login and an OPEN of each probed path.
  def assert_trace(lines)
    packets = lines.grep(/\Apeer (<-|->) /)
    assert_match(/\Apeer <- op 001 .*"TIME"\z/, packets[0].to_s, "the first packet is not the RFC to TIME")
    assert_match(/\Apeer -> op 005 /, packets[1].to_s, "the peer did not answer TIME first")
    refute_empty packets.grep(/<- .*LOGIN LISPM/i), "no LOGIN"
    @session.probes.each do |probe|
      refute_empty packets.grep(/<- .*OPEN .*#{Regexp.escape(probe.path)}/i), "no OPEN of #{probe.path}"
    end
  end

  # PRINT writes a newline, the value and a space: T for the login, then
  # one value per probe, none of them NIL.
  def assert_results(path)
    assert File.file?(path), "the session wrote no #{File.basename(path)}"
    values = File.read(path).lines.map(&:strip).reject(&:empty?)
    assert_equal 1 + @session.probes.size, values.size, values.inspect
    assert_equal "T", values.first, "(login 'lispm) did not return T"
    @session.probes.zip(values.drop(1)).each { |probe, value| refute_equal "NIL", value, "#{probe.pathname} is absent" }
  end
end
