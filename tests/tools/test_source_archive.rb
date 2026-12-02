# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/source_archive"

class TestSourceArchive < Minitest::Test
  FILE = "(DEFCONST X 1)\n"

  # A small gzipped tarball built in memory: one file and one directory.
  def tarball
    tar = StringIO.new(+"".b)
    Gem::Package::TarWriter.new(tar) do |writer|
      writer.mkdir("sys/cold", 0o755)
      writer.add_file_simple("sys/cold/x.lisp", 0o644, FILE.bytesize) { _1.write(FILE) }
    end
    Zlib.gzip(tar.string)
  end

  def with_archive(bytes = tarball, pinned: bytes)
    Dir.mktmpdir do |dir|
      File.binwrite(File.join(dir, "src.tar.gz"), bytes)
      artifact = LM::Sources::Artifact.new(
        name: "src.tar.gz", url: "https://example.invalid/src.tar.gz", sha256: Digest::SHA256.hexdigest(pinned),
        size: pinned.bytesize, license: "MIT", role: "test"
      )
      yield artifact, dir
    end
  end

  def test_fetch_returns_member_bytes_and_digest
    with_archive do |artifact, dir|
      archive = LM::SourceArchive.open(artifact, dir:)
      member = archive.fetch("sys/cold/x.lisp")
      assert_equal FILE, member.bytes
      assert_equal Digest::SHA256.hexdigest(FILE), member.sha256
      assert_equal [artifact.name, artifact.sha256], [archive.name, archive.sha256]
    end
  end

  def test_open_refuses_an_archive_that_does_not_match_the_lock
    tampered = tarball.dup.tap { _1.setbyte(20, _1.getbyte(20) ^ 1) }
    with_archive(tampered, pinned: tarball) do |artifact, dir|
      error = assert_raises(LM::SourceArchive::ArchiveError) { LM::SourceArchive.open(artifact, dir:) }
      assert_match(/sha256/, error.message)
    end
    with_archive(tarball, pinned: "#{tarball}x") do |artifact, dir|
      assert_raises(LM::SourceArchive::ArchiveError) { LM::SourceArchive.open(artifact, dir:) }
    end
  end

  def test_open_refuses_a_missing_archive
    with_archive do |artifact, _dir|
      Dir.mktmpdir do |empty|
        error = assert_raises(LM::SourceArchive::ArchiveError) { LM::SourceArchive.open(artifact, dir: empty) }
        assert_match(/missing; run tools\/fetch/, error.message)
      end
    end
  end

  def test_fetch_refuses_absent_members_and_directories
    with_archive do |artifact, dir|
      archive = LM::SourceArchive.open(artifact, dir:)
      assert_raises(LM::SourceArchive::ArchiveError) { archive.fetch("sys/cold/y.lisp") }
      error = assert_raises(LM::SourceArchive::ArchiveError) { archive.fetch("sys/cold") }
      assert_match(/not a regular file/, error.message)
    end
  end

  def test_fetch_refuses_a_truncated_member
    tar = StringIO.new(+"".b)
    Gem::Package::TarWriter.new(tar) { _1.add_file_simple("big", 0o644, 1000) { |io| io.write("x" * 1000) } }
    cut = Zlib.gzip(tar.string.byteslice(0, 512 + 300))
    archive = LM::SourceArchive.new(name: "cut.tar.gz", sha256: "0" * 64, bytes: cut)
    assert_raises(LM::SourceArchive::ArchiveError) { archive.fetch("big") }
    assert_raises(LM::SourceArchive::ArchiveError) { archive.fetch("absent") }
  end

  def test_fetch_reports_a_corrupt_stream
    archive = LM::SourceArchive.new(name: "bad.tar.gz", sha256: "0" * 64, bytes: "not gzip")
    assert_raises(LM::SourceArchive::ArchiveError) { archive.fetch("sys/cold/x.lisp") }
  end
end
