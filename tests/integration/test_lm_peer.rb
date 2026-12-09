# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "socket"
require "tmpdir"

# `lm peer --chudp` (docs/chaosnet-peer.md section 9) as usim's udp
# backend meets it: a client on 127.0.0.1 sends a malformed datagram and a
# TIME RFC in CHUDP framing and expects the ANS with the start time; a
# signal stops the peer, which reports what it did. Needs LM, the lm
# binary; the pack is an empty one, as TIME needs no file.
class TestLmPeer < Minitest::Test
  LM = ENV.fetch("LM")
  START = "2026-12-04 00:00:00"
  START_SECONDS = Time.utc(2026, 12, 4).to_i + 2_208_988_800
  OZ = 0o3060
  LISPM = 0o3050
  AMS_BRIDGE = 0o4403
  AMS_LISPM = 0o4401
  RFC = 0o1
  ANS = 0o5

  # A packet's words as the guest sends them, with the hardware trailer (check word 0: the peer ignores it).
  def guest_packet(opcode:, data:, guest: LISPM, server: OZ)
    data_words = data.b.ljust((data.bytesize + 1) & ~1, "\0").unpack("v*")
    [opcode << 8, data.bytesize, server, 0, guest, 0o101, 1, 0, *data_words, server, guest, 0]
  end

  def chudp(words) = [1, 1, 0, 0, *words].pack("C4n*")

  # The version, the function and the words of a CHUDP datagram.
  def unchudp(datagram)
    version, function, _, _, *words = datagram.unpack("C4n*")
    [version, function, words]
  end

  # A port the system had free a moment ago.
  def free_port
    socket = UDPSocket.new
    socket.bind("127.0.0.1", 0)
    socket.addr[1]
  ensure
    socket&.close
  end

  def with_pack
    Dir.mktmpdir("lm-peer") do |dir|
      pack = File.join(dir, "empty.pack")
      File.binwrite(pack, ["LMPK", 3, 0, 0, 0].pack("a4V4"))
      yield pack
    end
  end

  Peer = Data.define(:port, :stderr, :wait)

  # Starts the peer, serving pack or none when it is nil, for a usim at
  # client_port on a free port, trying another when a different process
  # took the chosen one first.
  def start_peer(pack, client_port, attempts: 3, options: [])
    said = attempts.times.map do
      port = free_port
      args = ["peer", "--chudp", *(pack ? ["--peer-pack", pack] : []), "--start-time", START, "--bridgeport", port.to_s,
              "--bridgeport-local", client_port.to_s, "--seconds", "30", *options]
      stdin, stdout, stderr, wait = Open3.popen3(LM, *args)
      [stdin, stdout].each(&:close)
      first = stderr.gets
      return Peer.new(port:, stderr:, wait:) if first&.include?("serving")

      wait.join
      [first, stderr.read].join.tap { stderr.close }
    end
    flunk "lm peer did not serve in #{attempts} attempts; it said: #{said.last}"
  end

  def test_peer_answers_a_time_rfc_datagram_and_stops_on_a_signal
    with_pack do |pack|
      client = UDPSocket.new
      client.bind("127.0.0.1", 0)
      peer = start_peer(pack, client.addr[1])
      client.connect("127.0.0.1", peer.port)
      client.send(chudp([0] * 5), 0)
      client.send(chudp(guest_packet(opcode: RFC, data: "TIME")), 0)
      assert IO.select([client], nil, nil, 5), "no answer within 5 s"
      version, function, words = unchudp(client.recv(1024))
      assert_equal [1, 1], [version, function]
      assert_equal [ANS << 8, 4, LISPM, 0o101, OZ], words.first(5)
      answer = words[8] | (words[9] << 16)
      assert_includes START_SECONDS..(START_SECONDS + 10), answer
      assert_equal [LISPM, OZ], words[10, 2]
      Process.kill("TERM", peer.wait.pid)
      assert peer.wait.join(5), "the peer did not stop within 5 s of SIGTERM"
      assert peer.wait.value.success?
      assert_match(/1 packets queued, 1 sent; dropped: 1 malformed datagrams/, peer.stderr.read)
    ensure
      stop(peer.wait) if peer
      peer&.stderr&.close
      client&.close
    end
  end

  # With --site AMS the peer is AMS-BRIDGE-1 at 4403 serving AMS-LISPM-1 at
  # 4401 (docs/worlds.md 3.7): it answers a TIME RFC between those two.
  def test_peer_takes_the_addresses_of_the_site_named
    with_pack do |pack|
      client = UDPSocket.new
      client.bind("127.0.0.1", 0)
      peer = start_peer(pack, client.addr[1], options: ["--site", "AMS"])
      client.connect("127.0.0.1", peer.port)
      client.send(chudp(guest_packet(opcode: RFC, data: "TIME", guest: AMS_LISPM, server: AMS_BRIDGE)), 0)
      assert IO.select([client], nil, nil, 5), "no answer within 5 s"
      _, _, words = unchudp(client.recv(1024))
      assert_equal [ANS << 8, 4, AMS_LISPM, 0o101, AMS_BRIDGE], words.first(5)
      assert_equal [AMS_LISPM, AMS_BRIDGE], words[10, 2]
    ensure
      stop(peer.wait) if peer
      peer&.stderr&.close
      client&.close
    end
  end

  # Kills the peer if a failed assertion left it running.
  def stop(wait)
    Process.kill("KILL", wait.pid) if wait.alive?
  rescue Errno::ESRCH
    nil
  end

  def test_peer_refuses_equal_ports_and_bad_options
    with_pack do |pack|
      [
        ["--chudp", "--peer-pack", pack, "--bridgeport", "42043"],
        ["--peer-pack", pack],
        ["--chudp", "--peer-pack", pack, "--bridgeport", "0"],
        ["--chudp", "--peer-pack", pack, "--bridgeport", "65536"],
        ["--chudp", "--peer-pack", pack, "--start-time", "2026-12-04"],
        ["--chudp", "--peer-pack", pack, "--seconds", "0"],
        ["--chudp", "--chudp", "--peer-pack", pack],
        ["--chudp", "--peer-pack", pack, "--seconds"],
        ["--chudp", "--peer-pack", pack, "--seconds", "1000000001"],
        ["--chudp", "--peer-pack", pack, "--bridgeport-local", "0"],
        ["--chudp", "--peer-pack", pack, "--bridgeport-local", "1", "--bridgeport-local", "2"],
        ["--chudp", "--peer-pack", pack, "--peer-pack", pack],
        ["--chudp", "--peer-pack", pack, "--peer-trace", "--peer-trace"],
        ["--chudp", "--peer-pack", pack, "--address", "10.0.0.1"],
        ["--chudp", "--peer-pack", pack, "--site", "XYZ"],
        ["--chudp", "--peer-pack", pack, "--site", "ams"],
        ["--chudp", "--peer-pack", pack, "--site", "MIT", "--site", "AMS"]
      ].each do |args|
        _out, err, status = Open3.capture3(LM, "peer", *args)
        assert_equal 2, status.exitstatus, args.inspect
        assert_match(/usage: lm peer/, err)
      end
    end
  end

  # The pack is optional (docs/worlds.md 3.4): without one the peer still answers TIME.
  def test_peer_without_a_pack_answers_time
    client = UDPSocket.new
    client.bind("127.0.0.1", 0)
    peer = start_peer(nil, client.addr[1])
    client.connect("127.0.0.1", peer.port)
    client.send(chudp(guest_packet(opcode: RFC, data: "TIME")), 0)
    assert IO.select([client], nil, nil, 5), "no answer within 5 s"
    assert_equal [ANS << 8, 4, LISPM, 0o101, OZ], unchudp(client.recv(1024))[2].first(5)
  ensure
    stop(peer.wait) if peer
    peer&.stderr&.close
    client&.close
  end

  def test_peer_refuses_a_bad_pack
    Dir.mktmpdir("lm-peer") do |dir|
      pack = File.join(dir, "bad.pack")
      File.binwrite(pack, "not a pack")
      _out, err, status = Open3.capture3(LM, "peer", "--chudp", "--peer-pack", pack, "--seconds", "1")
      assert_equal 1, status.exitstatus
      assert_match(/lm peer: .*bad\.pack/, err)
    end
  end
end
