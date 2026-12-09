# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "openssl"
require "tmpdir"
require_relative "error"

module LM
  # The Fossil commands the source tools run (docs/worlds.md 3.5). Each is
  # one `fossil` process, started without a shell, with its standard input
  # closed and its output kept in a log, and with:
  # * a file size limit (RLIMIT_FSIZE) of LIMIT, so a repository that has
  #   grown past it fails the run instead of filling the disk;
  # * TLS capped at 1.2 by an OPENSSL_CONF of its own, because the server
  #   of the pinned repositories refuses the TLS 1.3 handshake of a Fossil
  #   built against OpenSSL 4 (docs/reference.md);
  # * a FOSSIL_HOME of its own, so it neither reads nor records anything in
  #   the user's Fossil configuration.
  # A clone is untrusted input: nothing here opens a check-out of one.
  module Fossil
    class FossilError < Error; end

    LIMIT = 1024 * 1024 * 1024
    TLS_1_2 = <<~CONF
      openssl_conf = openssl_init
      [openssl_init]
      ssl_conf = ssl_configuration
      [ssl_configuration]
      system_default = tls_1_2
      [tls_1_2]
      MaxProtocol = TLSv1.2
    CONF
    # How much of a failed run's log its error quotes.
    LOG_TAIL = 2048
    HASH = /\A[0-9a-f]{64}\z/

    module_function

    # Clones the repository at url (or a local repository file, which only
    # tests use) into the new file path.
    def clone(url, path, limit: LIMIT)
      raise FossilError, "clone: #{url.dump} is not a repository location" if url.start_with?("-")

      run("clone", url, File.expand_path(path), limit:)
    end

    # Whether the repository file repo holds the check-in: Fossil must give
    # an artifact by that hash, and its SHA3-256 must be the hash, so the
    # answer does not rest on how Fossil resolves the name.
    def holds?(repo, checkin)
      Dir.mktmpdir("lm-fossil-artifact") do |dir|
        manifest = File.join(dir, "manifest")
        run("artifact", hash!(checkin), manifest, "-R", File.expand_path(repo))
        sha3_256(manifest) == checkin
      rescue FossilError
        false
      end
    end

    # Writes the check-in's files as a gzip-compressed tar to the new file
    # path, every name under the directory top.
    def tarball(repo, checkin, path, top:)
      run("tarball", hash!(checkin), File.expand_path(path), "--name", top, "-R", File.expand_path(repo))
    end

    # Runs fossil with args in a fresh directory that is its home and its
    # working directory. Paths in args must be absolute.
    private_class_method def run(*args, limit: LIMIT)
      Dir.mktmpdir("lm-fossil") do |home|
        conf = File.join(home, "openssl.cnf")
        File.write(conf, TLS_1_2)
        log = File.join(home, "log")
        env = { "FOSSIL_HOME" => home, "OPENSSL_CONF" => conf }
        pid = Process.spawn(env, "fossil", *args,
                            chdir: home, in: File::NULL, %i[out err] => [log, "w"], rlimit_fsize: limit)
        status = Process.wait2(pid).last
        raise FossilError, "fossil #{args.first} failed (#{status}): #{tail(log)}" unless status.success?
      end
    end

    private_class_method def hash!(checkin)
      raise FossilError, "#{checkin.inspect} is not a full check-in hash" unless checkin.is_a?(String) && HASH.match?(checkin)

      checkin
    end

    private_class_method def sha3_256(path)
      digest = OpenSSL::Digest.new("SHA3-256")
      File.open(path, "rb") { |file| digest << file.read(64 * 1024) until file.eof? }
      digest.hexdigest
    end

    # The end of a log, with anything but printable ASCII and newlines
    # shown as "?", since the remote end chose some of its text.
    private_class_method def tail(log)
      File.open(log, "rb") do |file|
        file.seek([file.size - LOG_TAIL, 0].max)
        file.read.gsub(/[^\x20-\x7e\n]/n, "?").strip
      end
    end
  end
end
