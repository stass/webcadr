# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "fileutils"
require "json"
require "net/http"
require "stringio"
require "tempfile"
require "uri"
require_relative "error"
require_relative "json_text"

module LM
  # The pinned external artifacts listed in profiles/100/sources.lock, and the
  # one step that downloads and verifies them. Nothing here is committed
  # except the lock; the artifacts land in a scratch directory.
  module Sources
    class LockError < Error; end
    class DownloadError < Error; end
    class VerifyError < Error; end

    # Upper bound on any single artifact. The largest release file is a few
    # tens of MiB; the bound stops a wrong or hostile server from filling the
    # disk before the digest check could reject the bytes.
    MAX_SIZE = 256 * 1024 * 1024
    # A redirect's own body is read and discarded, up to this many bytes.
    MAX_REDIRECT_BODY = 64 * 1024
    MAX_REDIRECTS = 5
    NAME = /\A[A-Za-z0-9][A-Za-z0-9._-]*\z/
    SHA256 = /\A[0-9a-f]{64}\z/
    FIELDS = %i[name url sha256 size license role].freeze
    FIXTURE_FIELDS = %i[path source input input_sha256 sha256 size license role].freeze
    # A committed fixture lives under tests/fixtures; no path component may
    # start with a dot, so none is "." or "..".
    FIXTURE_PATH = %r{\Atests/fixtures(?:/[A-Za-z0-9_-][A-Za-z0-9._-]*)+\z}
    REDIRECTS = [301, 302, 303, 307, 308].freeze
    # Transport failures that mean "this download did not happen".
    NETWORK_ERRORS = [SocketError, IOError, Timeout::Error, Net::HTTPBadResponse,
                      OpenSSL::SSL::SSLError, SystemCallError].freeze

    # One pinned file. sha256 and size are nil only in a lock being pinned.
    Artifact = Data.define(*FIELDS)
    # A file committed under tests/fixtures that a tool extracts from the
    # pinned artifact named by source: input says what was read from it (a
    # member path or a partition) and input_sha256 is that input's digest;
    # sha256 and size are the committed file's. Fixtures are never fetched.
    Fixture = Data.define(*FIXTURE_FIELDS)
    Lock = Data.define(:comment, :artifacts, :fixtures)

    module_function

    # Parses a lock. Every entry must carry its digest and size unless
    # for_pinning is set, which accepts entries that are still to be pinned.
    def parse_lock(text, for_pinning: false)
      data = begin
        JSON.parse(text)
      rescue JSON::ParserError => e
        raise LockError, "lock is not JSON: #{e.message}"
      end
      raise LockError, "lock must be an object with an artifacts list" unless data.is_a?(Hash) && data["artifacts"].is_a?(Array)

      artifacts = data.fetch("artifacts").map { artifact_from(_1, for_pinning:) }
      duplicates = artifacts.map(&:name).tally.select { |_, n| n > 1 }.keys
      raise LockError, "duplicate artifact names: #{duplicates.join(", ")}" unless duplicates.empty?

      Lock.new(comment: data["comment"], artifacts:, fixtures: fixtures_from(data.fetch("fixtures", []), artifacts))
    end

    # The lock as committed; a lock without fixtures has no fixtures member.
    def dump_lock(lock)
      data = { "comment" => lock.comment, "artifacts" => lock.artifacts.map { _1.to_h.transform_keys(&:to_s) } }
      data["fixtures"] = lock.fixtures.map { _1.to_h.transform_keys(&:to_s) } unless lock.fixtures.empty?
      "#{JsonText.call(data)}\n"
    end

    # Ensures dest/<name> holds the pinned bytes. An existing file that
    # verifies is kept; anything else is downloaded to a fresh temporary
    # file, verified, and only then renamed into place. Returns the path.
    def fetch(artifact, dest:, download:)
      path = File.join(dest, artifact.name)
      return path if File.file?(path) && problem(path, artifact).nil?

      staged(path) do |tmp|
        download.call(artifact.url, tmp, artifact.size)
        tmp.close
        problem(tmp.path, artifact)&.then { raise VerifyError, _1 }
      end
    end

    # Downloads an unpinned artifact into dest and returns it with digest and
    # size measured.
    def pin(artifact, dest:, download:)
      path = File.join(dest, artifact.name)
      staged(path) do |tmp|
        download.call(artifact.url, tmp, MAX_SIZE)
        tmp.close
      end
      artifact.with(sha256: Digest::SHA256.file(path).hexdigest, size: File.size(path))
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

    # Why path does not hold the pinned bytes, or nil if it does.
    def problem(path, artifact)
      size = File.size(path)
      return "#{artifact.name}: size #{size}, expected #{artifact.size}" unless size == artifact.size

      digest = Digest::SHA256.file(path).hexdigest
      "#{artifact.name}: sha256 #{digest}, expected #{artifact.sha256}" unless digest == artifact.sha256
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

    private_class_method def artifact_from(entry, for_pinning:)
      raise LockError, "artifact entry must be an object" unless entry.is_a?(Hash)

      unknown = entry.keys - FIELDS.map(&:to_s)
      raise LockError, "unknown artifact fields: #{unknown.join(", ")}" unless unknown.empty?

      artifact = Artifact.new(**FIELDS.to_h { [_1, entry[_1.to_s]] })
      bad = bad_fields(artifact, for_pinning:)
      return artifact if bad.empty?

      raise LockError, "#{artifact.name.inspect}: bad #{bad.map { "#{_1} #{artifact.public_send(_1).inspect}" }.join(", ")}"
    end

    # The lock's fixture entries. Each names an artifact of the lock as its
    # source, and no path repeats.
    private_class_method def fixtures_from(entries, artifacts)
      raise LockError, "fixtures must be a list" unless entries.is_a?(Array)

      fixtures = entries.map { fixture_from(_1, sources: artifacts.map(&:name)) }
      duplicates = fixtures.map(&:path).tally.select { |_, n| n > 1 }.keys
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
        input_sha256: fixture.input_sha256.is_a?(String) && SHA256.match?(fixture.input_sha256),
        sha256: fixture.sha256.is_a?(String) && SHA256.match?(fixture.sha256),
        size: fixture.size.is_a?(Integer) && (1..MAX_SIZE).cover?(fixture.size),
        license: nonempty?(fixture.license),
        role: nonempty?(fixture.role)
      }.reject { |_, ok| ok }.keys

    # Names of the fields of artifact that do not hold a valid value.
    private_class_method def bad_fields(artifact, for_pinning:)
      unpinned = for_pinning && artifact.sha256.nil? && artifact.size.nil?
      {
        name: artifact.name.is_a?(String) && NAME.match?(artifact.name),
        url: artifact.url.is_a?(String) && https_url?(artifact.url),
        license: nonempty?(artifact.license),
        role: nonempty?(artifact.role),
        sha256: unpinned || (artifact.sha256.is_a?(String) && SHA256.match?(artifact.sha256)),
        size: unpinned || (artifact.size.is_a?(Integer) && (1..MAX_SIZE).cover?(artifact.size))
      }.reject { |_, ok| ok }.keys
    end

    private_class_method def nonempty?(value) = value.is_a?(String) && !value.empty?
  end
end
