# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/state_samples"

# lm dev micro-record and lm dev micro-compare on the committed PROM fixture,
# without the reference. The disk controller attaches the disk image by
# its label, so the tests make a sparse T-80 image holding a label and
# zeros; the first steps never reach it. Records hold microcode words:
# they stay in a temporary directory.
class TestLmMicro < Minitest::Test
  LM = ENV.fetch("LM")
  PROM = File.expand_path("../fixtures/100/microload/promh.mcr", __dir__)
  T80 = { cylinders: 815, heads: 5, blocks_per_track: 17 }.freeze

  EXISTS = "it exists; lm does not overwrite files, so remove it or choose another name"

  def lm(*args) = Open3.capture3(LM, *args)

  def record(dir, *options, name: "t0.txt") =
    lm("dev", "micro-record", *options, PROM, disk(dir), File.join(dir, name))

  # A T-80 label with no partitions in block 0, the rest of the pack zero.
  def disk(dir)
    File.join(dir, "disk.img").tap do |path|
      next if File.exist?(path)

      label = Array.new(256, 0)
      label[0, 6] = ["LABL".unpack1("V"), 1, *T80.values, T80[:heads] * T80[:blocks_per_track]]
      label[128, 2] = [0, 7] # no partitions, 7 words each
      File.open(path, "wb") do |f|
        f.write(label.pack("V*"))
        f.truncate(T80.values.reduce(:*) * 1024)
      end
    end
  end

  def test_record_of_the_first_steps_is_complete_and_owner_only
    Dir.mktmpdir do |dir|
      _, err, status = record(dir, "--steps", "50")
      assert status.success?, err
      path = File.join(dir, "t0.txt")
      lines = File.readlines(path)
      assert_equal "# lm micro record 1\n", lines.first
      assert_equal (0..49).map { "S #{_1}" }, lines.grep(/\AS /).map { _1.split[0, 2].join(" ") }
      assert_equal "S 0 0 0 1 23 0 0 0 0 0 0 0 0 0 0 0 0\n", lines.grep(/\AS 0 /).first
      assert_equal "E 50\n", lines.last
      assert_equal 0o600, File.stat(path).mode & 0o777
    end
  end

  def test_digest_record_compares_same_with_itself
    Dir.mktmpdir do |dir|
      _, err, status = record(dir, "--start", "10", "--steps", "40", "--digest", "16")
      assert status.success?, err
      path = File.join(dir, "t0.txt")
      assert_equal %w[D D D E], File.readlines(path).grep(/\A[SDE] /).map { _1[0] }
      out, _, status = lm("dev", "micro-compare", "--start", "10", path, path)
      assert_equal [0, "the records are the same\n"], [status.exitstatus, out]
    end
  end

  def test_a_t0_record_cut_short_compares_incomplete
    Dir.mktmpdir do |dir|
      _, err, status = record(dir, "--steps", "50")
      assert status.success?, err
      full = File.join(dir, "t0.txt")
      short = File.join(dir, "short.txt")
      File.write(short, File.readlines(full).take_while { !_1.start_with?("S 30 ") }.join)
      out, _, status = lm("dev", "micro-compare", full, short)
      assert_equal 1, status.exitstatus
      assert_match(/\Athe T0 record is incomplete: .*agree to step 29$/, out)
    end
  end

  def test_an_existing_file_or_link_is_never_overwritten
    Dir.mktmpdir do |dir|
      File.write(File.join(dir, "t0.txt"), "kept")
      File.symlink(File.join(dir, "elsewhere"), File.join(dir, "link.txt"))
      assert_equal 2, record(dir, "--steps", "1")[2].exitstatus
      assert_equal 2, record(dir, "--steps", "1", name: "link.txt")[2].exitstatus
      assert_equal "kept", File.read(File.join(dir, "t0.txt"))
      refute File.exist?(File.join(dir, "elsewhere"))
    end
  end

  def test_another_prom_image_and_bad_usage_are_refused
    Dir.mktmpdir do |dir|
      other = File.join(dir, "prom.mcr")
      File.binwrite(other, File.binread(PROM).tap { _1.setbyte(100, _1.getbyte(100) ^ 1) })
      _, err, status = lm("dev", "micro-record", "--steps", "1", other, PROM, File.join(dir, "t0.txt"))
      assert_equal 2, status.exitstatus
      assert_match(/not the profile's PROM image/, err)
      _, err, status = lm("dev", "micro-record", "--steps", "1", PROM, PROM, File.join(dir, "t0.txt"))
      assert_equal 2, status.exitstatus
      assert_match(/the disk image's label is refused/, err)
      short = File.join(dir, "short.img")
      File.binwrite(short, File.binread(disk(dir), 1024 * 5))
      _, err, status = lm("dev", "micro-record", "--steps", "1", PROM, short, File.join(dir, "t0.txt"))
      assert_equal 2, status.exitstatus
      assert_match(/does not hold its geometry's blocks/, err)
      [%w[dev micro-record --steps 0 a b c], %w[dev micro-record a b c], %w[dev micro-record --steps 1x a b c],
       %w[dev micro-compare a], %w[dev micro-compare --digest 1 a b]].each do |args|
        assert_equal 2, lm(*args)[2].exitstatus, args.join(" ")
      end
    end
  end

  DEV_BOOT_OPTIONS = %w[--measure --save-state-at].freeze

  # The boot options that only the developer command takes select `lm dev boot`.
  def boot_command(options) = options.intersect?(DEV_BOOT_OPTIONS) ? %w[dev boot] : %w[boot]

  def boot(dir, *options) = lm(*boot_command(options), *options, PROM, disk(dir))

  # A T-80 label whose current microload and band are partitions MCR1 and
  # LOD1, as a saved state image needs, with pack name pack_name; the rest
  # of the pack zero.
  def band_disk(dir, pack_name: "")
    File.join(dir, "band.img").tap do |path|
      label = Array.new(256, 0)
      label[0, 8] = ["LABL".unpack1("V"), 1, *T80.values, T80[:heads] * T80[:blocks_per_track],
                     "MCR1".unpack1("V"), "LOD1".unpack1("V")]
      label[128, 2] = [2, 7]
      label[130, 3] = ["MCR1".unpack1("V"), 10, 4]
      label[137, 3] = ["LOD1".unpack1("V"), 20, 8]
      block = label.pack("V*")
      File.open(path, "wb") do |f|
        f.write(block.byteslice(0, 64) + pack_name.b.ljust(32, "\0") + block.byteslice(96..))
        f.truncate(T80.values.reduce(:*) * 1024)
      end
    end
  end

  # A pack of no files, for a run with the peer attached.
  def empty_pack(dir) = File.join(dir, "empty.pack").tap { File.binwrite(_1, ["LMPK", 3, 0, 0, 0].pack("a4V4")) }

  STATE_MODEL = ::LM::StateLayout.load(File.expand_path("../../profiles/100", __dir__))

  # The state image at path as its sections, the 32-byte header and END dropped.
  def state_image(path)
    bytes = File.binread(path)
    sections = []
    at = 32
    while at < bytes.bytesize
      tag, _, length = bytes.unpack("Z4VQ<", offset: at)
      sections << [tag, bytes.byteslice(at + 16, length)] unless tag == "END"
      at += 16 + length
    end
    ::LM::StateSamples::Image.new(STATE_MODEL, sections)
  end

  def interface_address(image) =
    image.payload("DEVS").unpack1("V", offset: image.devs_offset("CHAO", "host_address"))

  # The site of the interface's address is printed with the peer's
  # configuration and saved with the state: --site AMS gives 4401.
  def test_boot_site_sets_the_interfaces_address
    Dir.mktmpdir do |dir|
      image = File.join(dir, "ams.lmstate")
      _, err, status = lm("boot", "--steps", "10", "--site", "AMS", "--peer-pack", empty_pack(dir),
                          "--save-state", image, PROM, band_disk(dir))
      assert status.success?, err
      assert_equal ["site AMS 4401 4403"], err.lines(chomp: true).grep(/\Asite /)
      assert_equal 0o4401, interface_address(state_image(image))
      _, err, status = lm("boot", "--steps", "10", "--peer-pack", empty_pack(dir), PROM, band_disk(dir))
      assert status.success?, err
      assert_equal ["site MIT 3050 3060"], err.lines(chomp: true).grep(/\Asite /)
    end
  end

  # --peer attaches the file server without a pack (docs/worlds.md 3.7):
  # the site is printed, no pack digest is, and --start-time is taken.
  def test_boot_peer_attaches_the_file_server_without_a_pack
    Dir.mktmpdir do |dir|
      _, err, status = lm("boot", "--steps", "10", "--peer", "--start-time", "2026-12-04 12:00:00",
                          PROM, band_disk(dir))
      assert status.success?, err
      assert_equal ["site MIT 3050 3060"], err.lines(chomp: true).grep(/\Asite /)
      assert_empty err.lines.grep(/\Apack /)
      _, err, status = lm("boot", "--steps", "10", "--start-time", "2026-12-04 12:00:00", PROM, band_disk(dir))
      refute status.success?, "--start-time without the peer: #{err}"
    end
  end

  # An image saved with an interface address no site has (4402) loads and
  # runs isolated: the peer is refused with the address, and the run goes on
  # (docs/worlds.md 4).
  def test_boot_runs_isolated_when_no_site_has_the_saved_interfaces_address
    Dir.mktmpdir do |dir|
      saved = File.join(dir, "ams.lmstate")
      _, err, status = lm("boot", "--steps", "10", "--site", "AMS", "--save-state", saved, PROM, band_disk(dir))
      assert status.success?, err
      image = state_image(saved)
      other = File.join(dir, "other.lmstate")
      File.binwrite(other, image.set_devs("CHAO", "host_address", 0o4402).bytes)
      out, err, status = lm("boot", "--load-state", other, "--steps", "10", "--peer-pack", empty_pack(dir),
                            PROM, band_disk(dir))
      assert_equal 0, status.exitstatus, err
      assert_match(/\Astop BUDGET: /, out)
      assert_match(/no site has the interface's address 4402: the peer is refused/, err)
      assert_empty err.lines.grep(/\A(site|pack) /)
    end
  end

  def test_boot_runs_its_budget_and_dumps_an_owner_only_screen
    Dir.mktmpdir do |dir|
      screen = File.join(dir, "screen.pbm")
      out, err, status = boot(dir, "--steps", "50", "--screen", screen)
      assert status.success?, err
      assert_equal ["stop BUDGET: none, upc 0, word 0", "steps 50", "icount 0", "vtime 0", "events 0",
                    "tv mode 0", "digest cbf29ce484222325 records 0"],
                   out.lines(chomp: true)
      text = File.binread(screen)
      assert_equal ["P1\n768 963\n", 750_160], [text[0, 11], text.bytesize]
      assert_equal 0o600, File.stat(screen).mode & 0o777
    end
  end

  def test_boot_steps_bound_a_run_that_never_reaches_its_boundary
    Dir.mktmpdir do |dir|
      out, err, status = boot(dir, "--boundaries", "1", "--steps", "60")
      assert status.success?, err
      assert_equal ["stop BUDGET: none, upc 0, word 0", "steps 60", "icount 0"], out.lines(chomp: true)[0, 3]
    end
  end

  def test_boot_runs_under_interactive_time
    Dir.mktmpdir do |dir|
      out, err, status = boot(dir, "--interactive", "--steps", "120000")
      assert status.success?, err
      assert_includes out.lines, "steps 120000\n"
    end
  end

  def test_boot_refuses_an_existing_screen_file_before_it_runs
    Dir.mktmpdir do |dir|
      screen = File.join(dir, "screen.pbm")
      File.write(screen, "keep")
      out, err, status = boot(dir, "--steps", "50", "--screen", screen)
      assert_equal [2, "", "keep"], [status.exitstatus, out, File.read(screen)]
      assert_match(/cannot create/, err)
      link = File.join(dir, "link.pbm")
      File.symlink(File.join(dir, "absent.pbm"), link)
      assert_equal 2, boot(dir, "--steps", "50", "--screen", link)[2].exitstatus
      refute File.exist?(File.join(dir, "absent.pbm"))
    end
  end

  # The first boundary comes at step 2035603 (test_boot_screen.rb): a 60-step run never stands at one.
  def test_boot_reports_a_save_state_at_boundary_the_run_never_reached
    Dir.mktmpdir do |dir|
      image = File.join(dir, "first.lmstate")
      out, err, status = boot(dir, "--steps", "60", "--save-state-at", "1:#{image}")
      assert_equal [1, "stop BUDGET: none, upc 0, word 0"], [status.exitstatus, out.lines(chomp: true).first]
      assert_equal "lm boot: the run did not stand at boundary 1: #{image} not written\n", err
      refute File.exist?(image)
    end
  end

  def test_boot_refuses_an_existing_image_file_before_it_runs
    Dir.mktmpdir do |dir|
      image = File.join(dir, "kept.lmstate")
      File.write(image, "keep")
      [["--save-state-at", "1:#{image}"], ["--save-state", image]].each do |option|
        out, err, status = boot(dir, "--steps", "50", *option)
        assert_equal [2, "", "lm boot: #{image}: #{EXISTS}\n", "keep"], [status.exitstatus, out, err, File.read(image)]
      end
      # Refused before the screen is created, and a path two outputs share is refused as usage.
      screen = File.join(dir, "screen.pbm")
      assert_equal 2, boot(dir, "--steps", "50", "--screen", screen, "--save-state", image)[2].exitstatus
      refute File.exist?(screen)
      _, err, status = boot(dir, "--steps", "50", "--screen", screen, "--save-state-at", "1:#{screen}")
      assert_equal [2, false], [status.exitstatus, File.exist?(screen)]
      assert_match(/^usage: lm (dev )?boot/, err)
      # A path that cannot be looked up (a file as its directory) is refused too.
      _, err, status = boot(dir, "--steps", "50", "--save-state-at", "1:#{image}/x.lmstate")
      assert_equal [2, "lm boot: #{image}/x.lmstate: Not a directory\n"], [status.exitstatus, err]
    end
  end

  # The records of a measurement file (docs/lockstep.md 2), checked for its shape.
  def measure_records(path)
    text = File.binread(path)
    assert text.ascii_only?
    assert_equal 0o600, File.stat(path).mode & 0o777
    header, steps, h18, *records, last = text.lines(chomp: true)
    assert_equal ["# lm-measure 4", "end"], [header, last]
    assert_match(/\Ah18 \d+\z/, h18)
    groups = records.group_by { _1[/\A(h18|h13|h14|h19) /, 1] || flunk("bad record #{_1}") }
    assert_equal records, groups.values_at("h18", "h13", "h14", "h19").compact.flatten, "records out of group order"
    by_address = groups.fetch("h18", [])
    h19 = groups.fetch("h19", [])
    from, to = steps.split.drop(1).map(&:to_i)
    assert_equal h18.split[1].to_i, address_counts(by_address, "h18")
    assert_equal to - from, address_counts(groups.fetch("h13", []), "h13")
    h14_records(groups.fetch("h14"))
    addresses = h19.map { _1[/\Ah19 (1[7][0-7]{6}) (\d+) (\d+)\z/, 1] || flunk("bad record #{_1}") }
    assert_equal addresses.sort.uniq, addresses
    { steps: steps.split.drop(1).map(&:to_i), h18: h18.split[1].to_i, h18_by_address: by_address, h19: h19 }
  end

  H14_KINDS = %w[oa-write oa control-write dispatch-write].freeze
  H14_LOG_ENTRIES = 4096 # LM_CADR_H14_LOG_ENTRIES

  # The h14 records (docs/lockstep.md 2), checked for shape and order: the
  # four totals, the counts by address, then the write log, which holds
  # the first writes up to its capacity. The OA writes by address sum to
  # the two totals by half.
  def h14_records(records)
    totals = records.take(4).map { _1.match(/\Ah14 (executed|oa-low|oa-high|after-load) (\d+)\z/)&.captures || flunk("bad record #{_1}") }
    assert_equal %w[executed oa-low oa-high after-load], totals.map(&:first)
    executed, oa_low, oa_high, after_load = totals.map { _2.to_i }
    tables, log = records.drop(4).partition { !_1.start_with?("h14 write ") }
    assert_equal records.drop(4), tables + log, "h14 write records not last"
    kinds = tables.map { _1[/\Ah14 (oa-write|oa|control-write|dispatch-write) /, 1] || flunk("bad record #{_1}") }
    assert_equal kinds, kinds.sort_by { H14_KINDS.index(_1) }, "h14 records out of order"
    by_kind = tables.group_by { _1.split[1] }
    assert_equal oa_low + oa_high, address_counts(by_kind.fetch("oa-write", []), "h14 oa-write")
    assert_operator address_counts(by_kind.fetch("oa", []), "h14 oa"), :<=, executed
    address_counts(by_kind.fetch("control-write", []), "h14 control-write")
    by_kind.fetch("dispatch-write", []).each do
      assert_match(/\Ah14 dispatch-write (prom|control) [0-3][0-7]{3} [1-9]\d*\z/, _1)
    end
    log.each { assert_match(/\Ah14 write \d+ (control [0-3][0-7]{4}|dispatch [0-3][0-7]{3}) [0-3][0-7]{4}\z/, _1) }
    assert_equal [after_load, H14_LOG_ENTRIES].min, log.size
  end

  # The KIND records by address, checked for shape and order: each
  # [space, address] once, prom before control, in address order. Returns
  # the sum of their counts.
  def address_counts(records, kind)
    places = records.map do
      _1.match(/\A#{kind} (prom|control) ([0-3][0-7]{4}) ([1-9]\d*)\z/)&.captures || flunk("bad record #{_1}")
    end
    keys = places.map { |space, address, _| [space == "prom" ? 0 : 1, address] }
    assert_equal keys.sort.uniq, keys
    places.sum { _1[2].to_i }
  end

  # On this disk the PROM halts at about step 1,030,000, having reached the
  # bus. The disk names no band, so no image can be saved: the release-disk
  # test below compares the images.
  def test_boot_measure_writes_counts_without_changing_the_run
    Dir.mktmpdir do |dir|
      screen = ->(name) { File.join(dir, "#{name}.pbm") }
      measure = File.join(dir, "measure.txt")
      plain, _, status = boot(dir, "--steps", "2000000", "--screen", screen.("plain"))
      assert_equal 1, status.exitstatus
      assert_match(/\Astop HALT: /, plain)
      out, _, status = boot(dir, "--steps", "2000000", "--screen", screen.("measured"), "--measure", measure)
      assert_equal 1, status.exitstatus
      assert_equal [plain, File.binread(screen.("plain"))], [out, File.binread(screen.("measured"))]
      records = measure_records(measure)
      assert_equal [0, plain[/^steps (\d+)$/, 1].to_i], records[:steps]
      # The PROM's map writes and started cycles are not map uses (machine contract 8.11).
      assert_equal [0, []], records.values_at(:h18, :h18_by_address)
      refute_empty records[:h19]
    end
  end

  def test_boot_measure_refuses_an_existing_file_a_link_and_a_shared_path
    Dir.mktmpdir do |dir|
      kept = File.join(dir, "kept.txt")
      File.write(kept, "keep")
      screen = File.join(dir, "screen.pbm")
      out, err, status = boot(dir, "--steps", "50", "--screen", screen, "--measure", kept)
      assert_equal [2, "", "lm boot: #{kept}: #{EXISTS}\n", "keep"], [status.exitstatus, out, err, File.read(kept)]
      refute File.exist?(screen)
      link = File.join(dir, "link.txt")
      File.symlink(File.join(dir, "absent.txt"), link)
      assert_equal 2, boot(dir, "--steps", "50", "--measure", link)[2].exitstatus
      refute File.exist?(File.join(dir, "absent.txt"))
      path = File.join(dir, "m.txt")
      [%w[--measure a --measure b], ["--screen", path, "--measure", path], ["--measure", path, "--save-state", path],
       ["--measure", path, "--save-state-at", "1:#{path}"], %w[--measure]].each do |options|
        _, err, status = boot(dir, "--steps", "50", *options)
        assert_equal 2, status.exitstatus, options.join(" ")
        assert_match(/^usage: lm (dev )?boot/, err)
      end
      refute File.exist?(path)
    end
  end

  # With the release disk the boot reaches the bus: the measured run saves
  # the same image and prints the same lines, and after --load-state the
  # measurement counts from the image's step.
  def test_boot_measure_counts_the_bus_and_leaves_the_images_alike
    release = release_disk

    Dir.mktmpdir do |dir|
      path = ->(name) { File.join(dir, name) }
      run = ->(*options) { lm(*boot_command(options), *options, PROM, release) }
      plain, err, status = run.("--boundaries", "2", "--save-state", path.("plain.lmstate"))
      assert status.success?, err
      out, err, status = run.("--boundaries", "2", "--save-state", path.("measured.lmstate"),
                              "--measure", path.("boot.txt"))
      assert status.success?, err
      assert_equal plain, out
      assert File.binread(path.("plain.lmstate")) == File.binread(path.("measured.lmstate"))
      records = measure_records(path.("boot.txt"))
      steps = out[/^steps (\d+)$/, 1].to_i
      assert_equal [0, steps], records[:steps]
      refute_empty records[:h19]

      out, err, status = run.("--load-state", path.("plain.lmstate"), "--steps", "1000", "--measure", path.("on.txt"))
      assert status.success?, err
      assert_equal [steps, steps + 1000], measure_records(path.("on.txt"))[:steps]
      assert_includes out.lines, "steps #{steps + 1000}\n"
    end
  end

  # The release disk in LM_REF (reference/build-usim.sh); the test skips without it.
  def release_disk
    File.join(ENV.fetch("LM_REF", ""), "disk-sys-100-0.img").tap do |path|
      skip "LM_REF holds no release disk" unless File.file?(path)
    end
  end

  # With the release disk, runs past the first boundaries, which come about
  # 2,035,600 steps from power-on.
  def test_boot_saves_images_on_the_way_as_runs_stopping_there_save_them
    release = release_disk

    Dir.mktmpdir do |dir|
      path = ->(name) { File.join(dir, "#{name}.lmstate") }
      run = ->(*options) { lm(*boot_command(options), *options, PROM, release) }
      %w[1 2].each { |b| assert run.("--boundaries", b, "--save-state", path.("stop#{b}"))[2].success? }
      _, err, status = run.("--boundaries", "3", "--save-state-at", "1:#{path.('at1')}",
                            "--save-state-at", "2:#{path.('at2')}")
      assert status.success?, err
      %w[1 2].each { |b| assert File.binread(path.("stop#{b}")) == File.binread(path.("at#{b}")), "boundary #{b}" }

      # One --steps budget for the whole run: it ends between the two images.
      out, err, status = run.("--steps", "2035700", "--save-state-at", "1:#{path.('b1')}",
                              "--save-state-at", "2:#{path.('b2')}")
      assert_equal 1, status.exitstatus
      assert_match(/\Astop BUDGET: /, out)
      assert_equal "lm boot: the run did not stand at boundary 2: #{path.('b2')} not written\n", err
      assert File.binread(path.("stop1")) == File.binread(path.("b1"))
      refute File.exist?(path.("b2"))

      # A loaded state past the image's boundary misses it and goes on to its own stop.
      out, err, status = run.("--load-state", path.("stop2"), "--boundaries", "3",
                              "--save-state-at", "1:#{path.('c1')}")
      assert_equal [1, "lm boot: the run did not stand at boundary 1: #{path.('c1')} not written\n"],
                   [status.exitstatus, err]
      assert_includes out.lines, "icount 2\n"
    end
  end

  # A deterministic boot runs in slices of a million steps; the slices leave
  # the state and digest of one unsliced run. The expected reports are those
  # of a boot that ran as one call: one stopping at a boundary past two
  # slices, one stopping at its budget inside the third.
  def test_boot_in_slices_reports_what_one_unsliced_run_does
    release = release_disk
    {
      %w[--boundaries 3] => ["stop BOUNDARY: none, upc 166, word 1400014423006267", "steps 2037845", "icount 2",
                             "vtime 21", "events 0", "tv mode 0", "digest 803d82af29b3a0b8 records 3"],
      %w[--steps 2500001] => ["stop BUDGET: none, upc 0, word 0", "steps 2500001", "icount 8223", "vtime 8591",
                              "events 0", "tv mode 0", "digest f5d2f2005de53201 records 8224"]
    }.each do |options, report|
      out, err, status = lm("boot", *options, PROM, release)
      assert status.success?, err
      assert_equal report, out.lines(chomp: true), options.join(" ")
    end
  end

  # Interactive vtime moves only when the host delivers its time. From boundary
  # 1 to 4, saving images at 2 and 3, the run takes far fewer steps than a
  # slice, so the vtime it gains is the host time delivered as it resumes
  # after each save. Its digests are those of the deterministic run.
  def test_boot_delivers_host_time_when_it_resumes_after_saving_an_image
    release = release_disk

    Dir.mktmpdir do |dir|
      path = ->(name) { File.join(dir, "#{name}.lmstate") }
      vtime = ->(out) { out.lines.grep(/\Avtime /).first.split[1].to_i }
      digests = ->(out) { out.lines.grep(/digest /) }
      run = ->(*options) { lm(*boot_command(options), *options, PROM, release) }
      out, err, status = run.("--boundaries", "1", "--save-state", path.("stop1"))
      assert status.success?, err
      loaded = vtime.(out)
      across = ->(mode, tag) do
        run.(*mode, "--load-state", path.("stop1"), "--boundaries", "4",
             "--save-state-at", "2:#{path.("#{tag}2")}", "--save-state-at", "3:#{path.("#{tag}3")}")
      end
      out, err, status = across.(["--interactive"], "i")
      assert status.success?, err
      assert_includes out.lines, "icount 3\n"
      assert_operator vtime.(out), :>, loaded
      deterministic, err, status = across.([], "d")
      assert status.success?, err
      assert_equal [3, digests.(deterministic)], [digests.(out).size, digests.(out)]
    end
  end

  def test_boot_refuses_bad_options_and_images
    Dir.mktmpdir do |dir|
      [[], %w[--steps 0], %w[--boundaries 0], %w[--boundaries 1 --boundaries 2], %w[--steps 1 --steps 2],
       %w[--steps 1x], %w[--interactive --interactive --steps 1], %w[--steps 1 --screen a --screen b],
       %w[--start 1 --steps 1], %w[--steps 1 --events a --events b],
       %w[--steps 1 --events a --interactive], %w[--steps 1 --save-state-at 0:a],
       %w[--steps 1 --save-state-at 5], %w[--steps 1 --save-state-at 5:], %w[--steps 1 --save-state-at :a],
       %w[--steps 1 --save-state-at 5x:a], %w[--steps 1 --save-state-at 5:a --save-state-at 5:b],
       %w[--boundaries 4 --save-state-at 5:a], %w[--boundaries 5 --save-state-at 5:a],
       %w[--steps 1 --save-state-at 1:a --save-state-at 2:a], %w[--steps 1 --save-state a --save-state-at 1:a],
       %w[--steps 1 --save-state-at 1:a --save-state a], %w[--steps 1 --site XYZ], %w[--steps 1 --site mit],
       %w[--steps 1 --site MIT --site AMS], %w[--steps 1 --site AMS --load-state a]].each do |options|
        _, err, status = boot(dir, *options)
        assert_equal 2, status.exitstatus, options.join(" ")
        assert_match(/^usage: lm (dev )?boot/, err)
      end
      assert_match(/--site XYZ: no such site; the sites are MIT, AMS/, boot(dir, "--steps", "1", "--site", "XYZ")[1])
      assert_equal 2, lm("boot", "--steps", "1", PROM)[2].exitstatus
      assert_equal 2, lm("boot", "--steps", "1", "--screen")[2].exitstatus
      _, err, status = lm("boot", "--steps", "1", disk(dir), disk(dir))
      assert_equal 2, status.exitstatus
      assert_match(/not the profile's PROM image/, err)
    end
  end

  # The commands that replay an event log, each with options that run a few steps.
  def replaying(dir, log)
    {
      "boot" => ["boot", "--steps", "50", "--events", log, PROM, disk(dir)],
      "trace" => ["dev", "trace", "--events", log, "--count", "1", PROM, disk(dir), File.join(dir, "trace.txt")],
      "micro-record" => ["dev", "micro-record", "--steps", "50", "--events", log, PROM, disk(dir),
                         File.join(dir, "record.txt")]
    }
  end

  # Each command's exit status on a blank disk, which never reaches a boundary:
  # the step budgets are spent, and the trace stops before its count.
  REPLAY_STATUS = { "boot" => 0, "trace" => 1, "micro-record" => 0 }.freeze

  def test_a_recorded_log_of_keys_and_a_packet_is_taken_by_each_command
    Dir.mktmpdir do |dir|
      log = File.join(dir, "events.log")
      File.write(log, "# usim adapter events 2: virtual time 1 us per macroinstruction and per clock " \
                      "read, 60 Hz tick every 16667 us\n150000000 key 76200121\n150000001 chaos 2400 4\n" \
                      "150000002 key 76200521\n")
      replaying(dir, log).each do |name, args|
        out, err, status = lm(*args)
        refute_match(/event/, err, name)
        assert_equal REPLAY_STATUS.fetch(name), status.exitstatus, "#{name}: #{err}"
        assert_includes out.lines, "events 0\n" if name == "boot"
      end
    end
  end

  RefusedLog = Data.define(:text, :error)

  def test_an_event_log_the_run_loop_cannot_deliver_is_refused_before_the_run
    Dir.mktmpdir do |dir|
      [
        RefusedLog.new(text: nil, error: /cannot read the event log/),
        RefusedLog.new(text: "6 key 15\n5 key 15\n", error: /a count decreases/),
        RefusedLog.new(text: "5 key return\n", error: /key name/),
        RefusedLog.new(text: "5 type 12/2/86\n", error: /type text/),
        RefusedLog.new(text: "5 key 15\n6 chaos 1 200000\n", error: /octal within 16 bits/),
        RefusedLog.new(text: "5 key 77600046\n", error: /boot word/),
        RefusedLog.new(text: "# usim adapter events 1: virtual time 1 us per macroinstruction\n5 key 15\n",
                       error: /not this version/),
        RefusedLog.new(text: "5 key 100000000\n", error: /within 24 bits/)
      ].each do |refused|
        log = File.join(dir, "bad.log")
        FileUtils.rm_f(log)
        File.write(log, refused.text) if refused.text
        replaying(dir, log).each do |name, args|
          out, err, status = lm(*args)
          assert_equal [2, ""], [status.exitstatus, out], "#{name} #{refused.error}"
          assert_match refused.error, err, name
        end
      end
      refute File.exist?(File.join(dir, "trace.txt"))
      refute File.exist?(File.join(dir, "record.txt"))
    end
  end

  # lm dev trace to the third boundary on the release disk writes the documented
  # lines: the header, an I line for each of the first --full boundaries, a D
  # line every --interval boundaries and one at the end, and no X lines. The
  # values are compared with the reference's in test_lm_trace_compare.rb.
  def test_trace_writes_the_header_and_the_i_and_d_lines
    release = release_disk
    Dir.mktmpdir do |dir|
      path = File.join(dir, "trace.txt")
      out, err, status = lm("dev", "trace", "--full", "2", "--interval", "2", "--count", "3", PROM, release, path)
      assert_equal [0, "", ""], [status.exitstatus, out, err]
      lines = File.readlines(path)
      assert_equal "# lm trace 3\n", lines.first
      assert lines.all? { _1.ascii_only? && _1.bytesize <= 128 && _1.end_with?("\n") }, "a line is not ASCII, within 128 bytes and LF-ended"
      octal = " [0-7]+"
      records = lines.grep_v(/\A#/)
      assert_equal 4, records.size, "no I line for the third boundary, and no X lines"
      assert_match(/\AI 1#{octal * 6} \d+\n\z/, records[0])
      assert_match(/\AI 2#{octal * 6} \d+\n\z/, records[1])
      assert_match(/\AD 2 \h{16} \d+\n\z/, records[2])
      assert_match(/\AD 3 \h{16} \d+\n\z/, records[3])
      assert_equal 0o600, File.stat(path).mode & 0o777
    end
  end

  # A run that stops before boundary 1 writes the one D line, for count 0, with
  # the digest basis and the steps completed (the halt's step included), which
  # is the step its own stop report names (docs/lockstep.md section 3).
  def test_trace_that_stops_before_boundary_one_writes_d_zero_with_the_steps_completed
    Dir.mktmpdir do |dir|
      path = File.join(dir, "trace.txt")
      _, err, status = lm("dev", "trace", "--count", "1", PROM, disk(dir), path)
      assert_equal 1, status.exitstatus, err
      stop_step = err[/step (\d+)/, 1]
      refute_nil stop_step, err
      assert_equal ["D 0 cbf29ce484222325 #{stop_step}\n"], File.readlines(path).grep_v(/\A#/)
    end
  end

  # The D line lm dev trace writes every --interval boundaries carries its
  # boundary's dispatch step, as the I line does; the one it writes at the
  # end carries one more, the step after the stop boundary's DISPATCH, as
  # the reference's line written at exit does (docs/lockstep.md section 3).
  def test_trace_end_d_line_counts_the_stop_boundarys_dispatch
    release = release_disk
    Dir.mktmpdir do |dir|
      path = File.join(dir, "trace.txt")
      _, err, status = lm("dev", "trace", "--full", "3", "--interval", "2", "--count", "3", PROM, release, path)
      assert_equal 0, status.exitstatus, err
      records = File.readlines(path).grep_v(/\A#/)
      assert_equal %w[I I D I D], records.map { _1[0] }
      i2, d2, i3, d3 = records.drop(1).map { Integer(_1.split.last, 10) }
      assert_equal [i2, i3 + 1], [d2, d3]
    end
  end

  def test_trace_refuses_bad_usage_without_writing
    Dir.mktmpdir do |dir|
      out = File.join(dir, "trace.txt")
      [[], %w[--count 0], %w[--count 1 --interval 0], %w[--count 1 --bogus 1]].each do |options|
        o, err, status = lm("dev", "trace", *options, PROM, disk(dir), out)
        assert_equal [2, ""], [status.exitstatus, o], options.inspect
        refute_empty err, options.inspect
      end
      refute File.exist?(out)
    end
  end

  def test_cut_agrees_at_every_step_of_a_short_window_from_power_on_and_from_an_image
    release = release_disk
    Dir.mktmpdir do |dir|
      out, err, status = lm("dev", "cut", "--steps", "20", PROM, release)
      assert_equal [0, "cut at every step: 20 steps agree\n", ""], [status.exitstatus, out, err]
      image = File.join(dir, "at50.lmstate")
      _, err, status = lm("boot", "--steps", "50", "--save-state", image, PROM, release)
      assert status.success?, err
      out, err, status = lm("dev", "cut", "--steps", "10", "--load-state", image, PROM, release)
      assert_equal [0, "cut at every step: 10 steps agree\n", ""], [status.exitstatus, out, err]
    end
  end

  def test_cut_refuses_bad_usage_a_missing_image_and_a_window_the_run_never_reaches
    Dir.mktmpdir do |dir|
      [[], %w[--steps 5 --bogus 1]].each do |options|
        out, err, status = lm("dev", "cut", *options, PROM, disk(dir))
        assert_equal [2, ""], [status.exitstatus, out], options.inspect
        assert_match(/^usage: lm dev cut /, err, options.inspect)
      end
      out, err, status = lm("dev", "cut", "--steps", "5", "--load-state", File.join(dir, "none.lmstate"), PROM, disk(dir))
      assert_equal [2, ""], [status.exitstatus, out]
      assert_match(/cannot read the state image/, err)
      # The blank disk's run stops, with its first boundary far off, before the window.
      out, err, status = lm("dev", "cut", "--start", "5000000", "--steps", "5", PROM, disk(dir))
      assert_equal [2, ""], [status.exitstatus, out]
      assert_match(/\Alm cut: the machine stopped before the window, at step \d+\n\z/, err)
    end
  end
end
