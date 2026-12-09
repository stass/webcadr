# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "tmpdir"
require "zlib"
require_relative "error"
require_relative "fossil"
require_relative "sources"

module LM
  # The source archive of a world whose sources are Fossil check-ins
  # (docs/worlds.md 3.5): the regular files of the tars `fossil tarball`
  # writes, copied into one reproducible .tar.gz. A check-in is untrusted
  # input, handled as opaque data: its tar is read as a stream, no entry is
  # written to disk under its own name, and an entry that is neither a
  # regular file nor a directory fails the build, so there is no link to
  # resolve.
  module CheckinArchive
    class ArchiveError < Error; end

    # One file of the archive: its name (a binary string), its mode (0644,
    # or 0755 for an executable file), its time and its bytes.
    Member = Data.define(:name, :mode, :mtime, :bytes)
    # How many more entries, and bytes of tar, the check-ins' tars may hold.
    # Every entry is charged, header, body and padding, before its body is
    # read, so the limits bound all the work and memory of reading.
    Allowance = Data.define(:entries, :bytes) do
      def spend(size)
        cost = BLOCK + size + (-size % BLOCK)
        raise ArchiveError, "the check-ins' tars hold more entries than the archive allows" if entries < 1
        raise ArchiveError, "the check-ins' tars hold more bytes than the archive allows" if cost > bytes

        with(entries: entries - 1, bytes: bytes - cost)
      end
    end

    BLOCK = 512
    # A tar ends in two zero blocks; a writer may pad it with more, to a
    # record of 20 blocks.
    RECORD = 20 * BLOCK
    # All of a world's check-ins' tars together (docs/worlds.md 3.5).
    LIMITS = Allowance.new(entries: 16_384, bytes: 512 * 1024 * 1024)
    # The ustar header: name, mode, uid, gid, size, mtime, checksum,
    # typeflag, linkname, magic, version, uname, gname, devmajor, devminor,
    # prefix and padding.
    HEADER = "a100 a8 a8 a8 a12 a12 a8 a1 a100 a6 a2 a32 a32 a8 a8 a155 a12"
    CHECKSUM = (148...156)
    MAGIC = "ustar\0"
    # A pax extended header names the next entry; Fossil writes one for a
    # long name, with one path record and nothing else.
    MAX_PAX = 64 * 1024
    PAX_RECORD = /\A([1-9][0-9]*) path=(.*)\n\z/mn
    # The one byte no name may hold. Other control characters are kept (ITS
    # names quote with ^V, 0x16) and every message prints a name escaped.
    NUL = "\0"
    FILE_TYPES = ["0", "\0"].freeze
    DIRECTORY_TYPE = "5"
    PAX_TYPE = "x"
    OTHER_TYPES = {
      "1" => "hard link", "2" => "symbolic link", "3" => "character device", "4" => "block device",
      "6" => "FIFO", "7" => "contiguous file", "g" => "global pax header", "K" => "GNU long link name",
      "L" => "GNU long name"
    }.freeze

    Header = Data.define(:name, :mode, :size, :mtime, :type)

    # The tool a lock names as the builder of a check-in archive.
    BUILDER = "tools/build-source-archive"
    # The directory `fossil tarball` writes every name of a check-in under.
    TOP = "t"

    module_function

    # Builds the archive named source from the check-ins of lock, whose
    # clones are in sources as tools/fetch leaves them, into out, and
    # returns out. For each check-in Fossil writes a tar into a scratch
    # directory, never a check-out, and the archive takes the files under
    # the check-in's directory (all of them when it names none), each under
    # its archive_at. The tars share one allowance, limits. Fails, leaving
    # out as it was, on any refusal of read or write, and unless lock pins
    # source as an entry built_by BUILDER with the digest and size of what
    # was built; with no pin, the error gives them.
    def build(lock:, source:, sources:, out:, limits: LIMITS)
      checkins = lock.artifacts.grep(Sources::Checkin)
      raise ArchiveError, "the lock pins no check-in" if checkins.empty?

      pin = lock.artifacts.find { _1.name == source }
      raise ArchiveError, "#{source} is not built by #{BUILDER}" unless pin.nil? || (pin in Sources::Built[built_by: BUILDER])

      Dir.mktmpdir("lm-source-archive") do |work|
        members = []
        allowance = limits
        checkins.each do |checkin|
          taken, allowance = tree(checkin, sources:, work:, allowance:)
          members.concat(taken)
        end
        Sources.staged(out) do |tmp|
          write(members, tmp)
          tmp.close
          check(tmp.path, pin, source)
        end
      end
    end

    # The regular files of the tar io (a check-in as `fossil tarball` writes
    # it, every name under the directory top), named relative to top, and
    # what is left of allowance. Fails on any other kind of entry; on a name
    # that is absolute, has an empty, "." or ".." component or a NUL, or
    # lies outside top; once the entries pass allowance; and unless the tar
    # ends in zero blocks, at most a record of them, and then the end of io.
    def read(io, top:, allowance:)
      members = []
      pax_name = nil
      while (header = read_header(io))
        allowance = allowance.spend(header.size)
        name = pax_name || header.name
        pax_name = nil
        case header.type
        when PAX_TYPE then pax_name = pax_path(read_body(io, header.size, limit: MAX_PAX))
        when DIRECTORY_TYPE # checked, then skipped: the archive holds files only
          relative(name.chomp("/"), top:)
          read_body(io, header.size, limit: 0)
        when *FILE_TYPES
          path = relative(name, top:) || raise(ArchiveError, "#{name.dump}: a file names the top directory")
          members << Member.new(name: path, mode: header.mode.nobits?(0o111) ? 0o644 : 0o755, mtime: header.mtime,
                                bytes: read_body(io, header.size, limit: header.size))
        else raise ArchiveError, "#{name.dump}: a #{OTHER_TYPES.fetch(header.type, "entry of type #{header.type.dump}")} is neither a regular file nor a directory"
        end
      end
      raise ArchiveError, "a pax header names no entry" if pax_name

      read_end(io)
      [members, allowance]
    end

    # Writes members to io as a tar.gz that depends on nothing but the
    # members (and the zlib that compresses them): regular files in byte
    # order of the names, owner 0, each with its own mode and time, and a
    # gzip header with no time or name. Fails, before writing, on a repeated
    # name or one that does not fit a ustar header.
    def write(members, io)
      repeated = members.map(&:name).tally.select { |_, n| n > 1 }.keys
      raise ArchiveError, "repeated names: #{repeated.map(&:dump).join(", ")}" unless repeated.empty?

      entries = members.sort_by(&:name).map { [header_block(_1), _1.bytes] }
      gzip = Zlib::GzipWriter.new(io, Zlib::BEST_COMPRESSION)
      gzip.mtime = 0
      entries.each { |header, bytes| gzip.write(header, bytes, padding(bytes.bytesize)) }
      gzip.write("\0" * (2 * BLOCK))
      gzip.finish
    end

    # A ustar header for member, its name split between name and prefix
    # when it is longer than 100 bytes.
    def header_block(member)
      prefix, name = split_name(member.name)
      fields = [name, octal(member.mode, 8), octal(0, 8), octal(0, 8), octal(member.bytes.bytesize, 12),
                octal(member.mtime, 12), " " * 8, "0", "", MAGIC, "00", "", "", "", "", prefix, ""]
      block = fields.pack(HEADER)
      block[CHECKSUM] = format("%06o\0 ", block.sum(0)) # the checksum counts its own field as spaces
      block
    end

    # The members one check-in gives the archive, and what is left of the
    # allowance once its whole tar is read.
    private_class_method def tree(checkin, sources:, work:, allowance:)
      clone = File.join(sources, checkin.file_name)
      raise ArchiveError, "no clone #{clone}: run tools/fetch" unless File.file?(clone)

      tar = File.join(work, "#{checkin.name}.tar.gz")
      Fossil.tarball(clone, checkin.checkin, tar, top: TOP)
      members, left = File.open(tar, "rb") do |file|
        Zlib::GzipReader.wrap(file) do |gzip|
          read(gzip, top: TOP, allowance:).tap do
            raise ArchiveError, "#{checkin.name}: the tar Fossil wrote has more after its gzip stream" unless gzip.unused.nil? && file.eof?
          end
        end
      end
      [taken(members, checkin), left]
    rescue Zlib::Error => e
      raise ArchiveError, "#{checkin.name}: the tar Fossil wrote is not sound gzip: #{e.message}"
    end

    # The members under the check-in's directory, renamed from there to its
    # archive_at.
    private_class_method def taken(members, checkin)
      from = checkin.directory.to_s
      members.filter_map { _1.with(name: "#{checkin.archive_at}#{_1.name.delete_prefix(from)}".b) if _1.name.start_with?(from) }
             .tap { raise ArchiveError, "#{checkin.name}: no files under #{from}" if _1.empty? }
    end

    private_class_method def check(path, pin, source)
      built = "sha256 #{Digest::SHA256.file(path).hexdigest} size #{File.size(path)}"
      raise ArchiveError, "the lock pins no #{source}; built #{built}" if pin.nil?

      Sources.problem(path, pin)&.then { raise Sources::VerifyError, _1 }
    end

    # The next header, or nil at the first zero block. The header must be a
    # ustar header with a correct checksum.
    private_class_method def read_header(io)
      block = read_exact(io, BLOCK)
      return nil if zero?(block)

      name, mode, _uid, _gid, size, mtime, checksum, type, _link, magic, version, *, prefix, _pad = block.unpack(HEADER)
      raise ArchiveError, "not a ustar header" unless magic == MAGIC && version == "00"

      spaced = block.dup.tap { _1[CHECKSUM] = " " * 8 }
      raise ArchiveError, "a header's checksum is wrong" unless number(checksum) == spaced.sum(0)

      name = [cstring(prefix), cstring(name)].reject(&:empty?).join("/")
      Header.new(name:, mode: number(mode), size: number(size), mtime: number(mtime), type:)
    end

    # After the first zero block: whole zero blocks, at least one more and
    # at most a record in all, then the end of io (where a gzip stream
    # checks its length and CRC).
    private_class_method def read_end(io)
      rest = io.read(RECORD - BLOCK) || "".b
      sound = rest.bytesize >= BLOCK && (rest.bytesize % BLOCK).zero? && zero?(rest) && io.read(1).to_s.empty?
      raise ArchiveError, "the tar does not end in zero blocks" unless sound
    end

    # Reads an entry's size bytes and its padding, refusing more than limit.
    private_class_method def read_body(io, size, limit:)
      raise ArchiveError, "an entry of #{size} bytes is over its limit of #{limit}" if size > limit

      read_exact(io, size).tap { read_exact(io, padding(size).bytesize) }
    end

    private_class_method def read_exact(io, length)
      bytes = io.read(length) || "".b
      raise ArchiveError, "the tar ends inside an entry" unless bytes.bytesize == length

      bytes
    end

    # The path of a pax extended header's body, which must be exactly one
    # record, "LENGTH path=VALUE\n", LENGTH counting the whole record.
    private_class_method def pax_path(body)
      length, value = PAX_RECORD.match(body)&.captures
      raise ArchiveError, "a pax header other than one path record" unless length && Integer(length, 10) == body.bytesize

      value
    end

    # name relative to top: nil for top itself. Fails on a NUL, an
    # absolute name, an empty, "." or ".." component, or a name outside
    # top.
    private_class_method def relative(name, top:)
      raise ArchiveError, "#{name.dump}: a name holds a NUL" if name.include?(NUL)
      raise ArchiveError, "#{name.dump}: an absolute name" if name.start_with?("/")

      components = name.split("/", -1)
      raise ArchiveError, "#{name.dump}: an empty, . or .. component" if components.any? { ["", ".", ".."].include?(_1) }
      raise ArchiveError, "#{name.dump}: outside #{top}/" unless components.first == top

      components.drop(1).join("/").then { _1.empty? ? nil : _1 }
    end

    # A ustar name as [prefix, name]: name takes at most 100 bytes and
    # prefix, everything before a slash, at most 155.
    private_class_method def split_name(path)
      return ["", path] if path.bytesize <= 100

      cut = (0...path.bytesize).find { path.getbyte(_1) == 0x2f && _1 <= 155 && path.bytesize - _1 - 1 <= 100 }
      raise ArchiveError, "#{path.dump}: a name too long for a ustar header" if cut.nil? || cut.zero?

      [path.byteslice(0, cut), path.byteslice((cut + 1)..)]
    end

    # An octal number field: digits, then NUL or space padding.
    private_class_method def number(field)
      digits = field.sub(/[\0 ]+\z/n, "").sub(/\A +/n, "")
      raise ArchiveError, "a header number #{field.dump} is not octal" unless digits.match?(/\A[0-7]+\z/n)

      Integer(digits, 8)
    end

    private_class_method def octal(value, width) = format("%0#{width - 1}o\0", value)
    private_class_method def cstring(field) = field[/\A[^\0]*/n]
    private_class_method def padding(size) = "\0" * (-size % BLOCK)
    private_class_method def zero?(bytes) = bytes.count("\0") == bytes.bytesize
  end
end
