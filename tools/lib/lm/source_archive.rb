# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "rubygems/package"
require "stringio"
require "zlib"
require_relative "sources"

module LM
  # Files read straight out of a pinned release tarball. The archive is
  # loaded into memory once and checked against its lock entry's size and
  # SHA-256 before anything is decompressed, so every byte read afterwards
  # is the pinned content (there is no window to swap the file between the
  # check and the read).
  class SourceArchive
    class ArchiveError < Error; end

    # Bound on one member. The largest file in the release is under 1 MiB.
    MAX_MEMBER = 8 * 1024 * 1024
    DRAIN_CHUNK = 64 * 1024

    # A member's bytes and their digest, which profile citations carry.
    Member = Data.define(:path, :bytes, :sha256)
    # One archive member as listed: its path, :file or :other, its recorded
    # modification time (seconds since 1970) and a file's bytes.
    Item = Data.define(:path, :type, :mtime, :bytes)

    attr_reader :name, :sha256

    # Opens dir/<artifact.name> and verifies it against artifact.
    def self.open(artifact, dir:) =
      new(name: artifact.name, sha256: artifact.sha256, bytes: verified_bytes(artifact, dir:))

    # The bytes of dir/<artifact.name>, after checking them against the
    # artifact's pinned size and SHA-256.
    def self.verified_bytes(artifact, dir:)
      path = File.join(dir, artifact.name)
      raise ArchiveError, "#{path}: missing; run tools/fetch" unless File.file?(path)

      # One byte more than pinned, so a longer file shows without reading it all.
      bytes = File.open(path, "rb") { _1.read(artifact.size + 1) }.to_s
      raise ArchiveError, "#{path}: size differs from the pinned #{artifact.size}" unless bytes.bytesize == artifact.size

      digest = Digest::SHA256.hexdigest(bytes)
      raise ArchiveError, "#{path}: sha256 #{digest}, expected #{artifact.sha256}" unless digest == artifact.sha256

      bytes
    end

    def initialize(name:, sha256:, bytes:)
      @name = name
      @sha256 = sha256
      @bytes = bytes
    end

    # The regular file at path inside the archive (e.g. "sys/cold/qcom.lisp").
    def fetch(path)
      found = reading do |gzip|
        entry = Gem::Package::TarReader.new(gzip).find { _1.full_name == path }
        entry && member(entry, path)
      end
      raise ArchiveError, "#{@name}: no member #{path}" unless found

      found
    end

    # Every member of the archive, in archive order. A regular file carries
    # its bytes; any other member (a directory, link or device) has type
    # :other and no bytes.
    def items
      reading { |gzip| Gem::Package::TarReader.new(gzip).map { item(_1) } }
    end

    private

    # Tar extension headers (GNU long names, PAX) that TarReader does not
    # apply: a member behind one would be listed under a wrong name.
    EXTENSION_TYPES = %w[L K x g].freeze

    # Runs the block on the decompressed stream, drains the stream so its
    # trailer and CRC are checked, and turns a damaged archive into an
    # ArchiveError. A member cut short makes RubyGems raise EOFError or,
    # in the RubyGems of Ruby 3.2 (the project floor), a NameError for its
    # own undefined TarReader::Entry::UnexpectedEOF; only that NameError is
    # taken.
    def reading
      Zlib::GzipReader.wrap(StringIO.new(@bytes)) do |gzip|
        result = yield gzip
        drain(gzip)
        result
      end
    rescue Zlib::Error, Gem::Package::TarInvalidError, EOFError => e
      raise ArchiveError, "#{@name}: #{e.class}: #{e.message}"
    rescue NameError => e
      raise unless e.name == :UnexpectedEOF

      raise ArchiveError, "#{@name}: a member is truncated"
    end

    def item(entry)
      path = entry.full_name.b
      raise ArchiveError, "#{@name}: #{path}: tar extension header (type #{entry.header.typeflag}) is not supported" if EXTENSION_TYPES.include?(entry.header.typeflag)

      mtime = entry.header.mtime
      return Item.new(path:, type: :other, mtime:, bytes: nil) unless entry.file?

      Item.new(path:, type: :file, mtime:, bytes: member(entry, path).bytes)
    end

    # Reads the rest of the stream, so that it ends complete (its trailer and
    # CRC checked) instead of being abandoned midway.
    def drain(gzip)
      nil while gzip.read(DRAIN_CHUNK)
    end

    def member(entry, path)
      raise ArchiveError, "#{@name}: #{path} is not a regular file" unless entry.file?

      size = entry.header.size
      raise ArchiveError, "#{@name}: #{path} is #{size} bytes, over #{MAX_MEMBER}" if size > MAX_MEMBER

      bytes = (entry.read || "").b
      raise ArchiveError, "#{@name}: #{path} is truncated" unless bytes.bytesize == size

      Member.new(path:, bytes:, sha256: Digest::SHA256.hexdigest(bytes))
    end
  end
end
