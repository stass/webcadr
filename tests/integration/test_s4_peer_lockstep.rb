# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "socket"
require "tmpdir"
require_relative "lockstep_session"
require_relative "peer_session"

# The S4.4 session (docs/chaosnet-peer.md 8 and 11) in lockstep with the
# reference, and E11 part 3 (profiles/100/evidence/E11.md) in it.
#
# The recording (configuration 2 of section 8): `lm peer --chudp` serves
# the release pack with PeerSession's start time, and the reference, with
# its `udp` backend, replays SCRIPT's keys while polling the peer,
# recording the keys and the peer's packets at their delivery counts. The
# session is PeerSession::SCRIPT, which loads LOCAL-FILE and formats FILE,
# then FILE_FORMS, which write a file in the local file system, read it
# back and write what they read, reversed, to a second file. The
# recording's packets arrive at counts that depend on wall time, so each
# run records anew; the log is never committed (it holds the four QFASL
# files the peer serves, about 150 KB of release data).
#
# The lockstep (configuration 3): LockstepSession replays the recording
# in the reference, which runs with no backend and delivers the log's
# packets, once per checkpoint, and must record the same log again; lm
# boot replays it on T0; the state images at each checkpoint and the last
# screens must be byte-identical.
#
# The recording's own facts are checked too: its first packet is the
# TIME answer with the start time; the peer opened the four QFASL files
# of LOCAL-FILE; the reference's disk gives FILE the comment
# "LM File System" and holds the text written to the file and the
# reversed text, which only a successful readback can write.
#
# Needs the reference build and the release disk (LM_REF) and the pack
# (LM_PACK); skipped, with a message, without either. The recording run
# uses two UDP ports on 127.0.0.1 that were free when it started. About
# 35 minutes: the recording, then the three reference replays in
# parallel, then T0's.
class TestS4PeerLockstep < Minitest::Test
  include LockstepSession

  # E11 part 3: after the format, write a file and read it back. The
  # reference types these (`type`, the text after one space, so a second
  # space is typed). Its keyboard has no key for `"`, so the strings are
  # made from symbols. A `type` line's keys reach the guest a boundary or
  # two apart, faster than the Listener reads them, and the guest keeps
  # only the first 64 characters of a longer line, so a long form is
  # typed in pieces 2000000 counts apart. A directory is created on first
  # use only with fs:lm-automatically-create-directories set
  # (sys/file/fsguts.lisp 1205); fs:initialize-file-system boots the file
  # system, which makes the local host a file host (fsguts.lisp 66-67).
  #
  # The last form proves the readback on the disk: it writes
  # string-reverse (sys2/string.lisp 603) of what readline returned to
  # TEST.BACK, so a read that fails or returns other text, or a recording
  # without the read's keys, leaves no READ_BACK in FILE. The screens are
  # compared byte for byte, but no tool reads text from them, so the disk
  # is where a test can find what the guest read.
  FILE_FORMS = <<~EVENTS
    340000000 type (setq fs:lm-automatically-create-directories t)
    350000000 type (setq p (fs:make-pathname ':host si:local-host
    352000000 type  ':directory (string 'lispm)
    354000000 type  ':name (string 'test)
    356000000 type  ':type (string 'text)))
    360000000 type (with-open-file (s p ':direction ':output)
    362000000 type  (princ 'hello-from-file s))
    380000000 type (with-open-file (o (send p ':new-type (string 'back))
    382000000 type  ':direction ':output)
    384000000 type  (princ (string-reverse
    386000000 type  (with-open-file (s p) (readline s))) o))
  EVENTS
  # What the files hold, as they are on the disk.
  WRITTEN = "HELLO-FROM-FILE"
  READ_BACK = WRITTEN.reverse.freeze

  # LOCAL-FILE loaded; FILE formatted; the file read back.
  CHECKPOINTS = [250_000_000, 335_000_000, 420_000_000].freeze
  REFERENCE_SECONDS = 3600
  STEPS = 4_000_000 + (CHECKPOINTS.last * 64)
  # How long the peer has to start serving, and to exit after SIGTERM.
  SERVE_SECONDS = 60
  STOP_SECONDS = 10
  # The peer's UDP port and usim's, on 127.0.0.1.
  Ports = Data.define(:peer, :usim)

  # The FILE partition (test_release_label.rb).
  FILE_START = 260_628
  FILE_BLOCKS = 2617
  BLOCK_BYTES = 1024

  def setup
    @ref = ENV.fetch("LM_REF", "")
    @pack = ENV.fetch("LM_PACK", "")
    skip "LM_REF is not set" if @ref.empty?
    skip "LM_REF holds no usim build" unless File.executable?(File.join(@ref, "usim", "usim"))
    skip "no pack at #{@pack.inspect} (make pack; set LM_PACK)" unless File.file?(@pack)
    @dir = Dir.mktmpdir("s4-peer-record", @ref)
  end

  # The recording's directory stays when a check fails, for diagnosis.
  def teardown
    FileUtils.rm_rf(@dir) if @dir && passed?
  end

  def test_t0_images_and_screen_equal_the_reference_replaying_its_recording_with_the_peer
    run = record
    log = File.join(run, "events.log")
    assert_time_answer(log)
    assert_keys_delivered(log)
    assert_files_served(File.join(@dir, "peer.err"))
    assert_files_written(File.join(run, "disk-sys-100-0.img"))
    assert_lockstep_session(name: "s4-peer", script: File.read(log), recorded: log, checkpoints: CHECKPOINTS,
                            steps: STEPS, seconds: REFERENCE_SECONDS, screen: true)
  end

  private

  # Runs the peer and the reference, which replays the script's keys and
  # records every input it delivers to the last checkpoint; returns the
  # reference's run directory.
  def record
    script = File.join(@dir, "script.events")
    File.write(script, PeerSession.script_log + FILE_FORMS)
    ini = File.join(@dir, "record.ini")
    run = File.join(@dir, "record")
    trace = File.join(@dir, "peer.err")
    peer, ports = start_peer(trace)
    peer_status = nil
    output, status = begin
      File.write(ini, record_settings(script, ports))
      Open3.capture2e(File.join(ROOT, "reference", "run-usim.sh"), run, REFERENCE_SECONDS.to_s, ini)
    ensure
      peer_status = stop(peer)
    end
    assert peer_status.success?, "lm peer failed (#{peer_status}): #{File.readlines(trace).last(3).join}"
    assert_match(/dropped: 0 malformed datagrams, 0 from another address, 0 not for the peer, 0 at a full queue; 0 sends refused$/,
                 File.readlines(trace).last, "the peer dropped or could not send a datagram")
    assert status.success?, output
    assert_match(/^adapter: stopping after #{CHECKPOINTS.last} macroinstructions$/, File.read(File.join(run, "usim.log")))
    run
  end

  # Starts the peer on a free port for a usim on another, trying again
  # when it exits before serving, as when a different process took a
  # chosen port first. Returns the serving peer's PID, not yet reaped, and
  # the ports; stop is the one place that reaps it. A different process
  # taking usim's port before usim binds it fails the recording instead.
  def start_peer(trace, attempts: 3)
    attempts.times do
      ports = free_ports
      # --seconds ends a peer left running when this process dies.
      pid = Process.spawn(ENV.fetch("LM"), "peer", "--chudp", "--peer-pack", @pack,
                          "--start-time", PeerSession::START_TIME, "--peer-trace", "--seconds", (REFERENCE_SECONDS + 60).to_s,
                          "--bridgeport", ports.peer.to_s, "--bridgeport-local", ports.usim.to_s, err: trace)
      return [pid, ports] if await_serving(pid, trace)
    end
    flunk "lm peer exited before serving in #{attempts} attempts: #{File.read(trace)}"
  end

  # Two UDP ports on 127.0.0.1 the system had free a moment ago, held at
  # once so that they differ.
  def free_ports
    sockets = Array.new(2) { UDPSocket.new }
    sockets.each { _1.bind("127.0.0.1", 0) }
    peer, usim = sockets.map { _1.addr[1] }
    Ports.new(peer:, usim:)
  ensure
    sockets&.each(&:close)
  end

  # Waits until the peer reports that it serves (it reads the pack first),
  # so the boot's TIME request finds it. Returns true when it serves, and
  # false when it exits first, which reaps it; a peer not serving after
  # SERVE_SECONDS is stopped and the test fails.
  def await_serving(pid, trace)
    deadline = now + SERVE_SECONDS
    until File.read(trace).include?("lm peer: serving")
      return false if Process.wait(pid, Process::WNOHANG)

      if now > deadline
        stop(pid)
        flunk "lm peer is not serving after #{SERVE_SECONDS} s: #{File.read(trace)}"
      end
      sleep 0.1
    end
    true
  end

  # Sends SIGTERM to the peer, which must not have been reaped, and
  # returns its exit status; a peer still running after STOP_SECONDS gets
  # SIGKILL, which its status then shows.
  def stop(pid)
    Process.kill("TERM", pid)
    status = await_exit(pid, STOP_SECONDS)
    return status if status

    Process.kill("KILL", pid)
    Process.wait2(pid).last
  end

  # The process's exit status once it exits, or nil after seconds.
  def await_exit(pid, seconds)
    deadline = now + seconds
    loop do
      reaped = Process.wait2(pid, Process::WNOHANG)
      return reaped.last if reaped
      return nil if now > deadline

      sleep 0.1
    end
  end

  def now = Process.clock_gettime(Process::CLOCK_MONOTONIC)

  # The adapter's settings and the `udp` backend's (docs/reference.md,
  # Running with the Chaosnet peer); usim takes a setting's last value, so
  # these replace run-usim.sh's `backend = local`.
  def record_settings(script, ports) = <<~INI
    [adapter]
    replay = #{script}
    record = events.log
    stop_at = #{CHECKPOINTS.last}

    [chaos]
    backend = udp
    bridgeip = 127.0.0.1
    bridgeport = #{ports.peer}
    bridgeport_local = #{ports.usim}
    bridgechaos = 3060
  INI

  # The first packet the reference took is the TIME answer: ANS, its 32
  # bits the start time plus the wall seconds the peer had run.
  def assert_time_answer(log)
    first = File.readlines(log).grep(/\A\d+ chaos /).first
    refute_nil first, "no packet was delivered"
    words = first.split.drop(2).map { Integer(_1, 8) }
    assert_equal 0o5, words[0] >> 8, "the first packet is an ANS: #{first}"
    seconds = words[8] | (words[9] << 16)
    assert_operator seconds, :>=, PeerSession::START_SECONDS
    assert_operator seconds, :<, PeerSession::START_SECONDS + REFERENCE_SECONDS
  end

  # The recording holds every key the script types, the last typed piece
  # included, so the replays the lockstep compares do the file round trip
  # too: a recorder that stopped early would leave both replays agreeing
  # without it.
  def assert_keys_delivered(log)
    keys = File.readlines(log).grep(/\A\d+ key /)
    typed = PeerSession.script_log.lines.size + FILE_FORMS.lines.sum { _1.split(" ", 3).fetch(2).chomp.size }
    last = FILE_FORMS.lines.map { Integer(_1.split.first) }.max
    assert_operator keys.size, :>=, typed, "the recording lacks keys the script typed"
    assert_operator Integer(keys.last.split.first), :>=, last, "the recording ends before the last typed piece"
  end

  # The guest opened each QFASL file of LOCAL-FILE for reading, in the
  # order of docs/chaosnet-peer.md section 1, and the peer refused nothing
  # but the missing init file. A retransmitted OPEN is traced again with
  # the same connection and packet number, so each packet counts once.
  def assert_files_served(trace)
    lines = File.readlines(trace)
    opened = lines.filter_map { _1.match(%r{<- op 200 (\S+) #(\d+) .*OPEN READ BINARY BYTE-SIZE 16\\215/tree/file/(\w+)\.qfasl}) }
                  .uniq { [_1[1], _1[2]] }.map { _1[3] }
    assert_equal %w[fsdefs fsstr fsguts fsacc], opened
    assert_empty lines.grep(/-> op 200 .*"T\d+ [^"]*ERROR (?!FNF)/), "the peer refused a command"
  end

  # The format wrote the partition's comment, and the partition holds
  # the file's text and TEST.BACK's, the readback reversed.
  def assert_files_written(disk)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "label", disk)
    assert status.success?, err
    assert_match(/^partition "FILE" start #{FILE_START}, size #{FILE_BLOCKS}, comment "LM File System"$/, out)
    partition = File.open(disk, "rb") { _1.pread(FILE_BLOCKS * BLOCK_BYTES, FILE_START * BLOCK_BYTES) }
    assert_includes partition, WRITTEN.b, "the FILE partition does not hold the written text"
    assert_includes partition, READ_BACK.b, "the FILE partition does not hold the reversed readback: the read failed"
  end
end
