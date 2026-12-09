# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "rubygems/package"
require "stringio"
require "tmpdir"
require_relative "fossil_repo"
require_relative "../../tools/lib/lm/checkin_archive"

class TestCheckinArchive < Minitest::Test
  Archive = LM::CheckinArchive
  Member = Archive::Member
  ArchiveError = Archive::ArchiveError

  # One tar entry: a header of the given type, changed by the block if one
  # is given and checksummed again, then the body and its padding.
  def entry(name, type: "0", body: "", mode: 0o644)
    block = Archive.header_block(Member.new(name: name.b, mode:, mtime: 1_700_000_000, bytes: body.b))
    block[156] = type
    yield block if block_given?
    block[148, 8] = " " * 8
    block[148, 8] = format("%06o\0 ", block.sum(0))
    block + body.b + ("\0" * (-body.bytesize % 512))
  end

  # A pax header holding each record as "LENGTH record", LENGTH counting
  # itself.
  def pax(*records)
    body = records.map { |record| (record.bytesize + 2..).find { "#{_1} #{record}".bytesize == _1 }.then { "#{_1} #{record}" } }
    entry("t/PaxHeader", type: "x", body: body.join)
  end

  def tar(*entries) = StringIO.new(entries.join + ("\0" * 1024))

  def read(*entries, allowance: Archive::LIMITS) = Archive.read(tar(*entries), top: "t", allowance:)

  def names(*entries) = read(*entries).first.map(&:name)

  def written(members) = StringIO.new("".b).tap { Archive.write(members, _1) }.string

  # The archive's entries as an independent reader (RubyGems) sees them.
  def listing(bytes)
    Zlib::GzipReader.wrap(StringIO.new(bytes)) do |gz|
      Gem::Package::TarReader.new(gz).map { |e| [e.full_name, e.header.mode, e.header.uid, e.header.gid, e.header.mtime, e.read.to_s] }
    end
  end

  def test_read_takes_regular_files_relative_to_the_top_and_skips_directories
    assert_equal %w[a.lisp sub/b.lisp],
                 names(entry("t", type: "5"), entry("t/a.lisp", body: "a"), entry("t/sub/", type: "5"), entry("t/sub/b.lisp", body: "bb"))
    assert_equal ["bb"], read(entry("t/sub/b.lisp", body: "bb")).first.map(&:bytes)
  end

  def test_read_gives_0755_to_executable_files_and_0644_to_the_rest
    members, = read(entry("t/run", mode: 0o755), entry("t/doc", mode: 0o600), entry("t/x", mode: 0o744))
    assert_equal [0o755, 0o644, 0o755], members.map(&:mode)
    assert_equal [1_700_000_000], members.map(&:mtime).uniq
  end

  def test_read_names_an_entry_by_the_pax_path_before_it
    long = "t/#{"d" * 120}/#{"f" * 120}"
    assert_equal [long.delete_prefix("t/"), "short"], names(pax("path=#{long}\n"), entry("t/trunc", body: "x"), entry("t/short"))
  end

  def test_read_refuses_links_devices_fifos_and_other_kinds
    { "1" => "hard link", "2" => "symbolic link", "3" => "character device", "4" => "block device",
      "6" => "FIFO", "g" => "global pax header", "L" => "GNU long name", "S" => "type" }.each do |type, kind|
      error = assert_raises(ArchiveError, type) { read(entry("t/x", type:)) }
      assert_includes error.message, kind
    end
  end

  def test_read_refuses_absolute_dot_dot_dot_empty_and_outside_names
    ["/etc/passwd", "t/../x", "t/./x", "t//x", "t/x/", "u/x", "t", "../t/x"].each do |name|
      assert_raises(ArchiveError, name) { read(entry(name, body: "x")) }
    end
    assert_raises(ArchiveError) { read(entry("t/../up", type: "5")) }
  end

  def test_read_refuses_a_nul_in_a_name
    ["t/a\0b", "t/\0", "\0t/a"].each do |name|
      assert_raises(ArchiveError, name.dump) { read(pax("path=#{name}\n"), entry("t/a", body: "x")) }
    end
  end

  # ITS names quote with ^V (0x16), and System 304 has files so named.
  def test_a_name_with_another_control_character_is_kept_byte_for_byte
    quoted = "t/doc/\x16.compl.prelud"
    other = "t/patch/band\x16.win\x01\e\x7f.lisp"
    members, = read(entry(quoted, body: "q"), pax("path=#{other}\n"), entry("t/a", body: "o"))

    assert_equal ["doc/\x16.compl.prelud".b, "patch/band\x16.win\x01\e\x7f.lisp".b], members.map(&:name)
    assert_equal [["doc/\x16.compl.prelud".b, "q"], ["patch/band\x16.win\x01\e\x7f.lisp".b, "o"]],
                 listing(written(members)).map { [_1.first.b, _1.last] }
  end

  def test_a_refusal_prints_a_name_with_a_control_character_escaped
    ["/t/\x16a", "u/\x16a", "t/\x16/../a"].each do |name|
      message = assert_raises(ArchiveError, name.dump) { read(entry(name, body: "x")) }.message
      assert_includes message, '\x16', name.dump
      refute_match(/[\x00-\x1f\x7f]/n, message.b, name.dump)
    end
    message = assert_raises(ArchiveError) { read(entry("t/a\x16\e", body: "x"), entry("t/a\x16\e", body: "y")).then { written(_1.first) } }.message
    refute_match(/[\x00-\x1f\x7f]/n, message.b)
  end

  def test_read_refuses_a_pax_header_with_other_records
    [["size=1\n"], ["path=t/a\n", "mtime=1\n"], ["path=t/a"], ["path\n"]].each do |records|
      assert_raises(ArchiveError, records.inspect) { read(pax(*records), entry("t/a", body: "x")) }
    end
    ["9 path=t/a\n", "99 path=t/a\n", "12 path=t/a\n12 path=t/b\n"].each do |body|
      assert_raises(ArchiveError, body.dump) { read(entry("t/PaxHeader", type: "x", body:), entry("t/a", body: "x")) }
    end
  end

  def test_read_refuses_a_bad_checksum_a_foreign_header_and_a_truncated_tar
    bad_sum = entry("t/a", body: "x").tap { _1[0] = "u" }
    foreign = entry("t/a", body: "x") { _1[257, 8] = "ustar  \0" }
    [bad_sum, foreign].each { |block| assert_raises(ArchiveError) { read(block) } }
    assert_raises(ArchiveError) { Archive.read(StringIO.new(entry("t/a", body: "x" * 600)[0, 1000]), top: "t", allowance: Archive::LIMITS) }
  end

  def test_read_charges_every_entry_and_its_tar_bytes_to_the_allowance
    entries = [entry("t", type: "5"), entry("t/a", body: "12345"), pax("path=t/b\n"), entry("t/b", body: "x" * 600)]
    used = 512 + 1024 + 1024 + 1536
    assert_equal Archive::Allowance.new(entries: 0, bytes: 0), read(*entries, allowance: Archive::Allowance.new(entries: 4, bytes: used)).last
    assert_raises(ArchiveError) { read(*entries, allowance: Archive::Allowance.new(entries: 3, bytes: used)) }
    assert_raises(ArchiveError) { read(*entries, allowance: Archive::Allowance.new(entries: 4, bytes: used - 1)) }
  end

  def test_read_refuses_a_size_past_the_allowance_before_reading_the_body
    huge = entry("t/a") { _1[124, 12] = format("%011o\0", (8 * 1024 * 1024 * 1024) - 1) }
    error = assert_raises(ArchiveError) { Archive.read(StringIO.new(huge), top: "t", allowance: Archive::LIMITS) }
    assert_includes error.message, "more bytes"
  end

  def test_read_requires_the_tar_to_end_in_zero_blocks_and_nothing_after
    file = entry("t/a", body: "x")
    assert_equal ["a"], Archive.read(StringIO.new(file + ("\0" * 10_240)), top: "t", allowance: Archive::LIMITS).first.map(&:name)
    [file + ("\0" * 512), "#{file}#{"\0" * 1024}junk", file + ("\0" * 10_752), file + ("\0" * 1100)].each do |bytes|
      assert_raises(ArchiveError) { Archive.read(StringIO.new(bytes), top: "t", allowance: Archive::LIMITS) }
    end
    assert_raises(ArchiveError) { read(entry("t/a", body: "x"), pax("path=t/b\n")) }
  end

  def test_write_refuses_repeated_names
    file = Member.new(name: "sys/a".b, mode: 0o644, mtime: 1, bytes: "x")
    assert_raises(ArchiveError) { written([file, file.with(bytes: "y")]) }
  end

  def test_write_orders_by_name_with_owner_zero_and_no_gzip_time_or_name
    members = [Member.new(name: "sys/b".b, mode: 0o755, mtime: 7, bytes: "run"),
               Member.new(name: "ams/site/x".b, mode: 0o644, mtime: 9, bytes: "site"),
               Member.new(name: "sys/a".b, mode: 0o644, mtime: 7, bytes: "")]
    bytes = written(members)

    assert_equal bytes, written(members.reverse)
    assert_equal [["ams/site/x", 0o644, 0, 0, 9, "site"], ["sys/a", 0o644, 0, 0, 7, ""], ["sys/b", 0o755, 0, 0, 7, "run"]],
                 listing(bytes)
    assert_equal "\x1f\x8b\x08\x00\x00\x00\x00\x00".b, bytes[0, 8], "no flags (no name) and no time"
  end

  def test_write_splits_a_long_name_into_the_ustar_prefix
    long = "sys/#{"d" * 120}/#{"f" * 90}"
    assert_equal [long], listing(written([Member.new(name: long.b, mode: 0o644, mtime: 1, bytes: "x")])).map(&:first)
    assert_raises(ArchiveError) { written([Member.new(name: "sys/#{"f" * 120}".b, mode: 0o644, mtime: 1, bytes: "x")]) }
  end

  def test_write_round_trips_through_read
    members = [Member.new(name: "t/sys/a".b, mode: 0o755, mtime: 5, bytes: "abc")]
    back, = Zlib::GzipReader.wrap(StringIO.new(written(members))) { Archive.read(_1, top: "t", allowance: Archive::LIMITS) }
    assert_equal [members.first.with(name: "sys/a".b)], back
  end
end

# The builder on Fossil repositories the test makes: two check-ins, one
# taken whole and one by a directory, as System 304's lock pins them.
class TestCheckinArchiveBuild < Minitest::Test
  Archive = LM::CheckinArchive
  SOURCE = "src.tar.gz"

  def setup
    skip "fossil is not installed" unless FossilRepo.available?
    @dir = Dir.mktmpdir
    @sources = File.join(@dir, "sources")
    Dir.mkdir(@sources)
  end

  def teardown = @dir && FileUtils.rm_rf(@dir)

  def checkin(name, files, directory: nil, archive_at: "#{name}/", **options)
    repo, hash = FossilRepo.create(@dir, name, files, **options)
    FileUtils.cp(repo, File.join(@sources, "#{name}.fossil"))
    { "name" => name, "url" => "https://example.invalid/r/#{name}", "checkin" => hash, "directory" => directory,
      "archive_at" => archive_at, "license" => "MIT", "role" => "test" }.compact
  end

  def lock(*entries) = LM::Sources.parse_lock(JSON.generate({ "comment" => "c", "artifacts" => entries }))

  def pin(sha256:, size:) = { "name" => SOURCE, "built_by" => Archive::BUILDER, "sha256" => sha256, "size" => size,
                              "license" => "MIT", "role" => "test" }

  def build(lock, out: File.join(@dir, "out.tar.gz"), limits: Archive::LIMITS) =
    Archive.build(lock:, source: SOURCE, sources: @sources, out:, limits:)

  def listing(path)
    Zlib::GzipReader.open(path) { |gz| Gem::Package::TarReader.new(gz).map { [_1.full_name, _1.header.mode, _1.header.mtime] } }
  end

  def two_checkins
    [checkin("sys", { "a.lisp" => "a", "sub/b.lisp" => "b", "run.sh" => "#!/bin/sh\n" }, executable: ["run.sh"]),
     checkin("amssite", { "site/x.lisp" => "x", "site/deep/y.lisp" => "y", "other/z" => "z" },
             directory: "site/", archive_at: "ams/site/")]
  end

  def test_an_unpinned_build_reports_its_digest_and_leaves_no_output
    out = File.join(@dir, "out.tar.gz")
    error = assert_raises(Archive::ArchiveError) { build(lock(*two_checkins), out:) }
    assert_match(/pins no #{SOURCE}; built sha256 \h{64} size \d+/, error.message)
    refute File.exist?(out)
  end

  def test_a_pinned_build_lays_out_each_check_in_under_archive_at_reproducibly
    checkins = two_checkins
    error = assert_raises(Archive::ArchiveError) { build(lock(*checkins)) }
    sha256, size = error.message.match(/sha256 (\h{64}) size (\d+)/).captures
    pinned = lock(*checkins, pin(sha256:, size: Integer(size)))

    out = build(pinned)
    again = build(pinned, out: File.join(@dir, "again.tar.gz"))
    assert_equal File.binread(out), File.binread(again)
    entries = listing(out)
    assert_equal %w[ams/site/deep/y.lisp ams/site/x.lisp sys/a.lisp sys/run.sh sys/sub/b.lisp], entries.map(&:first)
    assert_equal [0o644, 0o644, 0o644, 0o755, 0o644], entries.map { _1[1] }
    assert entries.all? { _1[2].positive? }
  end

  def test_a_build_whose_output_is_not_the_pin_fails_and_leaves_no_output
    out = File.join(@dir, "out.tar.gz")
    assert_raises(LM::Sources::VerifyError) { build(lock(*two_checkins, pin(sha256: "0" * 64, size: 1)), out:) }
    refute File.exist?(out)
  end

  def test_a_check_in_with_a_symbolic_link_fails_the_build
    sys = checkin("sys", { "a.lisp" => "a" }, symlinks: { "link" => "a.lisp" })
    error = assert_raises(Archive::ArchiveError) { build(lock(sys)) }
    assert_includes error.message, "symbolic link"
  end

  def test_a_directory_with_no_files_fails_the_build
    site = checkin("amssite", { "other/z" => "z" }, directory: "site/", archive_at: "ams/site/")
    error = assert_raises(Archive::ArchiveError) { build(lock(site)) }
    assert_includes error.message, "no files under site/"
  end

  def test_check_ins_past_the_limits_fail_the_build
    sys = checkin("sys", { "a" => "a", "b" => "b" })
    fit = Archive::Allowance.new(entries: 3, bytes: 512 + 1024 + 1024) # the top directory and two files
    error = assert_raises(Archive::ArchiveError) { build(lock(sys), limits: fit) }
    assert_includes error.message, "pins no #{SOURCE}"
    assert_raises(Archive::ArchiveError) { build(lock(sys), limits: fit.with(entries: 2)) }
    assert_raises(Archive::ArchiveError) { build(lock(sys), limits: fit.with(bytes: fit.bytes - 1)) }
  end

  def test_an_archive_the_lock_downloads_is_not_built
    downloaded = { "name" => SOURCE, "url" => "https://example.invalid/src.tar.gz", "sha256" => "0" * 64, "size" => 1,
                   "license" => "MIT", "role" => "test" }
    assert_raises(Archive::ArchiveError) { build(lock(checkin("sys", { "a" => "a" }), downloaded)) }
  end

  def test_a_missing_clone_fails_the_build
    sys = checkin("sys", { "a" => "a" })
    File.delete(File.join(@sources, "sys.fossil"))
    assert_raises(Archive::ArchiveError) { build(lock(sys)) }
  end
end
