# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"

# Fossil repositories the tests make: one check-in of the files they are
# given, in a directory of the test's own. Fossil runs with a home of that
# directory, so the user's configuration is neither read nor changed.
module FossilRepo
  module_function

  def available? = system("fossil", "version", out: File::NULL, err: File::NULL) || false

  # Creates dir/name.fossil with one check-in holding files (path => bytes),
  # executable (paths marked executable) and symlinks (path => target), and
  # returns the repository's path and the check-in's hash.
  def create(dir, name, files, executable: [], symlinks: {})
    work = File.join(dir, "#{name}-work")
    home = File.join(dir, "#{name}-home")
    FileUtils.mkdir_p([work, home])
    repo = File.join(dir, "#{name}.fossil")
    fossil = ->(*args) { run(*args, work:, home:) }
    fossil.call("init", "-A", "test", repo)
    fossil.call("open", repo)
    files.each do |path, bytes|
      FileUtils.mkdir_p(File.dirname(File.join(work, path)))
      File.binwrite(File.join(work, path), bytes)
    end
    executable.each { File.chmod(0o755, File.join(work, _1)) }
    fossil.call("settings", "allow-symlinks", "on") unless symlinks.empty?
    symlinks.each { |path, target| File.symlink(target, File.join(work, path)) }
    fossil.call("add", ".")
    committed = fossil.call("commit", "-m", "fixture", "--no-warnings")
    [repo, committed[/^New_Version: (\h{64})$/, 1] || raise("no check-in hash in #{committed}")]
  end

  # Runs fossil in work and returns its output; fails unless it succeeds.
  def run(*args, work:, home:)
    env = { "FOSSIL_HOME" => home, "FOSSIL_USER" => "test" }
    output = IO.popen(env, ["fossil", *args], chdir: work, err: %i[child out], &:read)
    raise "fossil #{args.join(" ")} failed: #{output}" unless Process.last_status.success?

    output
  end
end
