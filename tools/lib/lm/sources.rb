# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "fileutils"
require "json"
require "net/http"
require "stringio"
require "tempfile"
require "tmpdir"
require "uri"
require "zlib"
require_relative "error"
require_relative "fossil"
require_relative "json_text"

module LM
  # The pinned external artifacts listed in each world's
  # profiles/<world>/sources.lock, and the steps that fetch and verify them.
  # Nothing here is committed except the locks. The artifacts of every world
  # land in one scratch directory, each under its file_name, which no two
  # entries of all the locks share (disjoint!).
  #
  # A lock entry is one of three kinds, told apart by its fields:
  # * Artifact: a file downloaded from url and pinned by sha256 and size; a
  #   compressed disk also pins the image it unpacks to;
  # * Checkin: a Fossil check-in, pinned by its repository url and its full
  #   check-in hash, which tools/fetch clones into <name>.fossil;
  # * Built: a file the project builds (built_by names the tool), pinned by
  #   sha256 and size; tools/fetch leaves it to its builder.
  module Sources
    class LockError < Error; end
    class DownloadError < Error; end
    class VerifyError < Error; end

    # Upper bound on any single artifact. The largest release file is a few
    # tens of MiB; the bound stops a wrong or hostile server from filling the
    # disk before the digest check could reject the bytes.
    MAX_SIZE = 256 * 1024 * 1024
    # Upper bound on the image a compressed disk unpacks to. Every disk the
    # runtime accepts fits (LM_DISK_MAX_BLOCKS, 421,000 blocks of 1,024
    # bytes); the bound stops a hostile stream before its digest is known.
    MAX_IMAGE_SIZE = 512 * 1024 * 1024
    UNPACK_CHUNK = 64 * 1024
    # A redirect's own body is read and discarded, up to this many bytes.
    MAX_REDIRECT_BODY = 64 * 1024
    MAX_REDIRECTS = 5
    NAME = /\A[A-Za-z0-9][A-Za-z0-9._-]*\z/
    SHA256 = /\A[0-9a-f]{64}\z/
    # A directory of a tree: relative, ending in /, and no component starts
    # with a dot, so none is "." or "..".
    TREE_DIRECTORY = %r{\A(?:[A-Za-z0-9_-][A-Za-z0-9._-]*/)+\z}
    BUILDER = %r{\Atools/[a-z][a-z0-9-]*\z}
    ARTIFACT_FIELDS = %i[name url sha256 size image_sha256 image_size license license_note role].freeze
    CHECKIN_FIELDS = %i[name url checkin directory archive_at license license_note role].freeze
    BUILT_FIELDS = %i[name built_by sha256 size license license_note role].freeze
    FIXTURE_FIELDS = %i[path source input input_sha256 sha256 size license role].freeze
    # A committed fixture lives under tests/fixtures; no path component may
    # start with a dot, so none is "." or "..".
    FIXTURE_PATH = %r{\Atests/fixtures(?:/[A-Za-z0-9_-][A-Za-z0-9._-]*)+\z}
    REDIRECTS = [301, 302, 303, 307, 308].freeze
    # Transport failures that mean "this download did not happen".
    NETWORK_ERRORS = [SocketError, IOError, Timeout::Error, Net::HTTPBadResponse,
                      OpenSSL::SSL::SSLError, SystemCallError].freeze

    # One downloaded file. sha256 and size are nil only in a lock being
    # pinned. image_sha256 and image_size, both set or both nil, pin what a
    # gzip-compressed disk unpacks to. license_note, in every kind, says on
    # what ground the licence is recorded.
    Artifact = Data.define(*ARTIFACT_FIELDS) do
      def initialize(image_sha256: nil, image_size: nil, license_note: nil, **) = super
      def file_name = name
    end
    # One Fossil check-in of the repository at url (checkin is the SHA3-256
    # of its manifest). The source archive takes its whole tree, or only
    # directory when that is set, and writes it under archive_at.
    Checkin = Data.define(*CHECKIN_FIELDS) do
      def initialize(directory: nil, license_note: nil, **) = super
      def file_name = "#{name}.fossil"
    end
    # One file the tool built_by makes from the lock's check-ins.
    Built = Data.define(*BUILT_FIELDS) do
      def initialize(license_note: nil, **) = super
      def file_name = name
    end
    # A file committed under tests/fixtures that a tool extracts from the
    # pinned artifact named by source: input says what was read from it (a
    # member path or a partition) and input_sha256 is that input's digest;
    # sha256 and size are the committed file's. Fixtures are never fetched.
    Fixture = Data.define(*FIXTURE_FIELDS)
    Lock = Data.define(:comment, :artifacts, :fixtures)

    module_function

    # Parses a lock. Every entry must carry its digest and size unless
    # for_pinning is set, which accepts downloaded files still to be pinned.
    def parse_lock(text, for_pinning: false)
      data = begin
        JSON.parse(text)
      rescue JSON::ParserError => e
        raise LockError, "lock is not JSON: #{e.message}"
      end
      raise LockError, "lock must be an object with an artifacts list" unless data.is_a?(Hash) && data["artifacts"].is_a?(Array)

      artifacts = data.fetch("artifacts").map { entry_from(_1, for_pinning:) }
      repeated(artifacts.map(&:name)).then { raise LockError, "duplicate artifact names: #{_1.join(", ")}" unless _1.empty? }
      repeated(artifacts.map(&:file_name)).then { raise LockError, "artifacts share file names: #{_1.join(", ")}" unless _1.empty? }

      Lock.new(comment: data["comment"], artifacts:, fixtures: fixtures_from(data.fetch("fixtures", []), artifacts))
    end

    # The lock as committed: an absent optional field has no member, and a
    # lock without fixtures has no fixtures member.
    def dump_lock(lock)
      data = { "comment" => lock.comment, "artifacts" => lock.artifacts.map { _1.to_h.compact.transform_keys(&:to_s) } }
      data["fixtures"] = lock.fixtures.map { _1.to_h.transform_keys(&:to_s) } unless lock.fixtures.empty?
      "#{JsonText.call(data)}\n"
    end

    # Every world's lock under root (profiles/<world>/sources.lock), by the
    # world's name, checked disjoint!: what every tool that reads or writes
    # the sources directory starts from.
    def load_locks(root, for_pinning: false)
      locks = Dir.glob(File.join(root, "profiles/*/sources.lock")).sort.to_h do |path|
        [File.basename(File.dirname(path)), parse_lock(File.read(path), for_pinning:)]
      end
      disjoint!(locks)
    end

    # Requires that no two entries of the locks (a hash of a label, such as
    # the world, to its Lock) share a file name, so every world's files can
    # land in one directory. Returns locks.
    def disjoint!(locks)
      owners = locks.flat_map { |label, lock| lock.artifacts.map { [_1.file_name, label] } }
      shared = repeated(owners.map(&:first))
      return locks if shared.empty?

      raise LockError, shared.map { |file| "#{file} is in #{owners.select { _1.first == file }.map(&:last).join(" and ")}" }.join("; ")
    end

    # Ensures dest/<name> holds the pinned bytes. An existing file that
    # verifies is kept; anything else is downloaded to a fresh temporary
    # file, verified, and only then renamed into place. Returns the path.
    def fetch(artifact, dest:, download:)
      path = File.join(dest, artifact.file_name)
      return path if File.file?(path) && artifact_problem(path, artifact).nil?

      staged(path) do |tmp|
        download.call(artifact.url, tmp, artifact.size)
        tmp.close
        artifact_problem(tmp.path, artifact)&.then { raise VerifyError, _1 }
      end
    end

    # Ensures dest/<name>.fossil is a clone that holds the pinned check-in.
    # An existing clone that does is kept; otherwise clone (a callable taking
    # the url and the new file's path, Fossil.clone in tools/fetch) clones
    # into a fresh directory beside it, and the clone replaces the old one
    # only once it holds the check-in. Returns the path.
    def fetch_checkin(checkin, dest:, clone:)
      path = File.expand_path(checkin.file_name, dest)
      return path if File.file?(path) && Fossil.holds?(path, checkin.checkin)

      FileUtils.mkdir_p(dest)
      Dir.mktmpdir([checkin.file_name, ".part"], dest) do |work|
        fresh = File.join(work, checkin.file_name)
        clone.call(checkin.url, fresh)
        raise VerifyError, "#{checkin.name}: #{checkin.url} has no check-in #{checkin.checkin}" unless Fossil.holds?(fresh, checkin.checkin)

        File.rename(fresh, path)
      end
      path
    end

    # Downloads an unpinned artifact into dest and returns it with digest and
    # size measured, and those of its image when it records one.
    # Everything is measured before the download replaces an existing file.
    def pin(artifact, dest:, download:)
      pinned = nil
      staged(File.join(dest, artifact.file_name)) do |tmp|
        download.call(artifact.url, tmp, MAX_SIZE)
        tmp.close
        pinned = measured(artifact, tmp.path)
      end
      pinned
    end

    # artifact with the digest and size of the file at path, and those of
    # its image when it records one.
    def measured(artifact, path)
      pinned = artifact.with(sha256: Digest::SHA256.file(path).hexdigest, size: File.size(path))
      return pinned if artifact.image_sha256.nil?

      image_sha256, image_size = image_digest(path, limit: MAX_IMAGE_SIZE)
      pinned.with(image_sha256:, image_size:)
    end

    # Writes path atomically: the block fills a new file created exclusively
    # next to it (never following an existing name), and it replaces path
    # only if the block returns. Returns path.
    def staged(path)
      FileUtils.mkdir_p(File.dirname(path))
      tmp = Tempfile.create([File.basename(path), ".part"], File.dirname(path), binmode: true)
      begin
        yield tmp
        tmp.close
        File.rename(tmp.path, path)
      ensure
        tmp.close
        FileUtils.rm_f(tmp.path) # a no-op once the rename has happened
      end
      path
    end

    # Why path does not hold the bytes pinned by an Artifact or a Built
    # entry, or nil if it does.
    def problem(path, pinned)
      size = File.size(path)
      return "#{pinned.name}: size #{size}, expected #{pinned.size}" unless size == pinned.size

      digest = Digest::SHA256.file(path).hexdigest
      "#{pinned.name}: sha256 #{digest}, expected #{pinned.sha256}" unless digest == pinned.sha256
    end

    # Why path does not hold the downloaded artifact: its bytes, then, for a
    # disk, its image.
    def artifact_problem(path, artifact)
      problem(path, artifact) || (image_problem(path, artifact) if artifact.image_sha256)
    end

    # Why the image the disk at path unpacks to is not the pinned one, or nil.
    def image_problem(path, artifact)
      digest, size = image_digest(path, limit: artifact.image_size)
      return "#{artifact.name}: unpacks to #{size} bytes, expected #{artifact.image_size}" unless size == artifact.image_size

      "#{artifact.name}: unpacks to sha256 #{digest}, expected #{artifact.image_sha256}" unless digest == artifact.image_sha256
    end

    # The SHA-256 and size of what the gzip file at path unpacks to, every
    # member in turn as gzip -d does. Fails as soon as more than limit bytes
    # come out, so a hostile stream cannot run on.
    def image_digest(path, limit:)
      digest = Digest::SHA256.new
      size = each_unpacked(path).reduce(0) do |total, chunk|
        raise VerifyError, "#{File.basename(path)}: unpacks to more than #{limit} bytes" if total + chunk.bytesize > limit

        digest << chunk
        total + chunk.bytesize
      end
      [digest.hexdigest, size]
    end

    # Yields what the gzip file at path unpacks to, every member in turn, in
    # chunks of at most UNPACK_CHUNK bytes (Zlib::GzipReader.zcat yields
    # lines, which a stream with no newline makes as long as it likes).
    # Without a block, returns an Enumerator.
    def each_unpacked(path)
      return enum_for(:each_unpacked, path) unless block_given?

      File.open(path, "rb") do |file|
        loop do
          gzip = Zlib::GzipReader.new(file)
          while (chunk = gzip.read(UNPACK_CHUNK))
            yield chunk
          end
          unused = gzip.unused
          gzip.finish # leaves file open
          file.seek(-unused.bytesize, IO::SEEK_CUR) if unused
          break if file.eof?
        end
      end
    rescue Zlib::Error => e
      raise VerifyError, "#{File.basename(path)}: not a sound gzip file: #{e.message}"
    end

    # The downloader tools/fetch uses: HTTPS only, same host throughout, at
    # most MAX_REDIRECTS hops, no content decoding, at most limit bytes.
    def http_download(url, io, limit)
      (MAX_REDIRECTS + 1).times do
        action = http_get(url) do |response|
          response_action(url, response.code.to_i, response["location"]).tap do |kind, _|
            sink = kind == :body ? io : StringIO.new
            copy_body(response.enum_for(:read_body), sink, kind == :body ? limit : MAX_REDIRECT_BODY)
          end
        end
        return if action.first == :body

        url = action.last
      end
      raise DownloadError, "#{url}: more than #{MAX_REDIRECTS} redirects"
    rescue *NETWORK_ERRORS => e
      raise DownloadError, "#{url}: #{e.class}: #{e.message}"
    end

    # What to do with one HTTP response to url: [:body] to keep its body,
    # [:redirect, next_url] to follow. Raises for anything else.
    def response_action(url, code, location)
      case code
      when 200 then [:body]
      when *REDIRECTS
        raise DownloadError, "#{url}: redirect without a location" if location.to_s.empty?

        target = begin
          URI.join(url, location).to_s
        rescue URI::Error, ArgumentError
          raise DownloadError, "#{url}: bad redirect location #{location.inspect}"
        end
        raise DownloadError, "#{url}: redirect to #{target} leaves HTTPS or the host" unless same_https_host?(url, target)

        [:redirect, target]
      else raise DownloadError, "#{url}: HTTP #{code}"
      end
    end

    # Copies chunks to io, failing as soon as more than limit bytes arrive.
    def copy_body(chunks, io, limit)
      chunks.reduce(0) do |written, chunk|
        (written + chunk.bytesize).tap do |total|
          raise DownloadError, "body exceeds #{limit} bytes" if total > limit

          io.write(chunk)
        end
      end
    end

    def https_url?(text)
      uri = URI(text)
      uri.is_a?(URI::HTTPS) && !uri.host.to_s.empty?
    rescue URI::Error, ArgumentError
      false
    end

    def same_https_host?(from, to) = https_url?(to) && URI(from).host == URI(to).host

    # Sends one GET and returns what the block makes of the response.
    private_class_method def http_get(url)
      uri = URI(url)
      # identity: store the bytes exactly as served, never a decoded copy.
      request = Net::HTTP::Get.new(uri, "Accept-Encoding" => "identity")
      Net::HTTP.start(uri.host, uri.port, use_ssl: true, open_timeout: 30, read_timeout: 120) do |http|
        result = nil
        http.request(request) { result = yield _1 }
        result
      end
    end

    private_class_method def repeated(values) = values.tally.select { |_, n| n > 1 }.keys

    # One lock entry, of the kind its fields name: a check-in has a checkin,
    # a built file a built_by, and a downloaded file neither.
    private_class_method def entry_from(entry, for_pinning:)
      raise LockError, "artifact entry must be an object" unless entry.is_a?(Hash)

      kind, fields = if entry.key?("checkin") then [Checkin, CHECKIN_FIELDS]
                     elsif entry.key?("built_by") then [Built, BUILT_FIELDS]
                     else [Artifact, ARTIFACT_FIELDS]
                     end
      unknown = entry.keys - fields.map(&:to_s)
      raise LockError, "unknown artifact fields: #{unknown.join(", ")}" unless unknown.empty?

      record = kind.new(**fields.to_h { [_1, entry[_1.to_s]] })
      bad = bad_fields(record, for_pinning:)
      return record if bad.empty?

      raise LockError, "#{record.name.inspect}: bad #{bad.map { "#{_1} #{record.public_send(_1).inspect}" }.join(", ")}"
    end

    # The lock's fixture entries. Each names an artifact of the lock as its
    # source, and no path repeats.
    private_class_method def fixtures_from(entries, artifacts)
      raise LockError, "fixtures must be a list" unless entries.is_a?(Array)

      fixtures = entries.map { fixture_from(_1, sources: artifacts.map(&:name)) }
      duplicates = repeated(fixtures.map(&:path))
      raise LockError, "duplicate fixture paths: #{duplicates.join(", ")}" unless duplicates.empty?

      fixtures
    end

    private_class_method def fixture_from(entry, sources:)
      raise LockError, "fixture entry must be an object" unless entry.is_a?(Hash)

      unknown = entry.keys - FIXTURE_FIELDS.map(&:to_s)
      raise LockError, "unknown fixture fields: #{unknown.join(", ")}" unless unknown.empty?

      fixture = Fixture.new(**FIXTURE_FIELDS.to_h { [_1, entry[_1.to_s]] })
      bad = bad_fixture_fields(fixture, sources:)
      return fixture if bad.empty?

      raise LockError, "fixture #{fixture.path.inspect}: bad #{bad.map { "#{_1} #{fixture.public_send(_1).inspect}" }.join(", ")}"
    end

    private_class_method def bad_fixture_fields(fixture, sources:) =
      {
        path: fixture.path.is_a?(String) && FIXTURE_PATH.match?(fixture.path),
        source: sources.include?(fixture.source),
        input: nonempty?(fixture.input),
        input_sha256: sha256?(fixture.input_sha256),
        sha256: sha256?(fixture.sha256),
        size: size_in?(fixture.size, MAX_SIZE),
        license: nonempty?(fixture.license),
        role: nonempty?(fixture.role)
      }.reject { |_, ok| ok }.keys

    # Names of the fields of a lock entry that do not hold a valid value.
    private_class_method def bad_fields(entry, for_pinning:)
      common = {
        name: entry.name.is_a?(String) && NAME.match?(entry.name),
        license: nonempty?(entry.license),
        license_note: entry.license_note.nil? || nonempty?(entry.license_note),
        role: nonempty?(entry.role)
      }
      common.merge(kind_checks(entry, for_pinning:)).reject { |_, ok| ok }.keys
    end

    private_class_method def kind_checks(entry, for_pinning:)
      case entry
      in Artifact
        unpinned = for_pinning && entry.sha256.nil? && entry.size.nil?
        no_image = entry.image_sha256.nil? && entry.image_size.nil?
        {
          url: entry.url.is_a?(String) && https_url?(entry.url),
          sha256: unpinned || sha256?(entry.sha256),
          size: unpinned || size_in?(entry.size, MAX_SIZE),
          image_sha256: no_image || sha256?(entry.image_sha256),
          image_size: no_image || size_in?(entry.image_size, MAX_IMAGE_SIZE)
        }
      in Checkin
        {
          # A check-in's url and hash reach Fossil's command line: an https
          # URL with no user or password, and exactly 64 lowercase hex digits.
          url: entry.url.is_a?(String) && https_url?(entry.url) && URI(entry.url).userinfo.nil?,
          checkin: sha256?(entry.checkin),
          directory: entry.directory.nil? || tree_directory?(entry.directory),
          archive_at: tree_directory?(entry.archive_at)
        }
      in Built
        {
          built_by: entry.built_by.is_a?(String) && BUILDER.match?(entry.built_by),
          sha256: sha256?(entry.sha256),
          size: size_in?(entry.size, MAX_SIZE)
        }
      end
    end

    private_class_method def sha256?(value) = value.is_a?(String) && SHA256.match?(value)
    private_class_method def size_in?(value, max) = value.is_a?(Integer) && (1..max).cover?(value)
    private_class_method def tree_directory?(value) = value.is_a?(String) && TREE_DIRECTORY.match?(value)
    private_class_method def nonempty?(value) = value.is_a?(String) && !value.empty?
  end
end
