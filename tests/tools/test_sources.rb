# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require "zlib"
require_relative "fossil_repo"
require_relative "../../tools/lib/lm/sources"

class TestSources < Minitest::Test
  BODY = "pinned bytes\n".b
  ENTRY = {
    "name" => "band.gz", "url" => "https://example.invalid/band.gz",
    "sha256" => Digest::SHA256.hexdigest(BODY), "size" => BODY.bytesize,
    "license" => "AGPL-3.0-or-later", "role" => "test band"
  }.freeze

  def lock_text(*entries) = JSON.generate({ "comment" => "c", "artifacts" => entries })

  def artifact(**changes) = LM::Sources.parse_lock(lock_text(ENTRY.merge(changes.transform_keys(&:to_s)))).artifacts.first

  # A downloader that serves fixed bytes and counts its calls.
  def serving(body)
    calls = []
    downloader = lambda do |url, io, limit|
      calls << url
      raise LM::Sources::DownloadError, "over limit" if body.bytesize > limit

      io.write(body)
    end
    [downloader, calls]
  end

  FIXTURE = {
    "path" => "tests/fixtures/100/x/band.part", "source" => "band.gz", "input" => "member band",
    "input_sha256" => "a" * 64, "sha256" => "b" * 64, "size" => 4,
    "license" => "AGPL-3.0-or-later", "role" => "test fixture"
  }.freeze

  def fixture_lock(*fixtures) = JSON.generate({ "comment" => "c", "artifacts" => [ENTRY], "fixtures" => fixtures })

  def test_lock_round_trips_through_dump
    lock = LM::Sources.parse_lock(lock_text(ENTRY))
    assert_equal lock, LM::Sources.parse_lock(LM::Sources.dump_lock(lock))
    refute_includes LM::Sources.dump_lock(lock), "fixtures"
  end

  def test_lock_fixtures_round_trip_and_are_never_artifacts
    lock = LM::Sources.parse_lock(fixture_lock(FIXTURE))

    assert_equal ["tests/fixtures/100/x/band.part"], lock.fixtures.map(&:path)
    assert_equal ["band.gz"], lock.artifacts.map(&:name)
    assert_equal lock, LM::Sources.parse_lock(LM::Sources.dump_lock(lock))
  end

  def test_lock_rejects_fixtures_outside_tests_fixtures_or_with_dot_components
    ["profiles/100/x", "tests/fixtures/../x", "tests/fixtures/./x", "tests/fixtures/.hidden", "tests/fixtures//x", "tests/fixtures"].each do |path|
      assert_raises(LM::Sources::LockError, path) { LM::Sources.parse_lock(fixture_lock(FIXTURE.merge("path" => path))) }
    end
  end

  def test_lock_rejects_fixtures_with_an_unknown_source_bad_fields_or_repeats
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(fixture_lock(FIXTURE.merge("source" => "other.gz"))) }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(fixture_lock(FIXTURE.merge("input_sha256" => "x"))) }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(fixture_lock(FIXTURE.merge("size" => 0))) }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(fixture_lock(FIXTURE.merge("extra" => 1))) }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(fixture_lock(FIXTURE, FIXTURE)) }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(JSON.generate({ "artifacts" => [ENTRY], "fixtures" => {} })) }
  end

  def test_lock_rejects_names_that_leave_the_destination
    ["../band.gz", "sub/band.gz", ".hidden", ""].each do |name|
      assert_raises(LM::Sources::LockError, name) { artifact(name:) }
    end
  end

  def test_lock_rejects_non_https_urls
    ["http://example.invalid/band.gz", "file:///etc/passwd", "https://", "not a url"].each do |url|
      assert_raises(LM::Sources::LockError, url) { artifact(url:) }
    end
  end

  def test_lock_rejects_malformed_digest_and_size
    assert_raises(LM::Sources::LockError) { artifact(sha256: "ABC") }
    assert_raises(LM::Sources::LockError) { artifact(size: 0) }
    assert_raises(LM::Sources::LockError) { artifact(size: LM::Sources::MAX_SIZE + 1) }
    assert_raises(LM::Sources::LockError) { artifact(size: "13") }
  end

  def test_lock_requires_digests_unless_pinning
    unpinned = ENTRY.merge("sha256" => nil, "size" => nil)
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(lock_text(unpinned)) }
    assert_nil LM::Sources.parse_lock(lock_text(unpinned), for_pinning: true).artifacts.first.sha256
  end

  def test_lock_rejects_duplicates_unknown_fields_and_bad_shape
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(lock_text(ENTRY, ENTRY)) }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(lock_text(ENTRY.merge("extra" => 1))) }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock("[]") }
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock("{") }
  end

  def test_fetch_installs_verified_bytes
    Dir.mktmpdir do |dir|
      download, calls = serving(BODY)
      path = LM::Sources.fetch(artifact, dest: dir, download:)
      assert_equal BODY, File.binread(path)
      assert_equal [ENTRY["url"]], calls
      assert_equal ["band.gz"], Dir.children(dir)
    end
  end

  def test_fetch_keeps_a_file_that_already_verifies
    Dir.mktmpdir do |dir|
      File.binwrite(File.join(dir, "band.gz"), BODY)
      download, calls = serving(BODY)
      LM::Sources.fetch(artifact, dest: dir, download:)
      assert_empty calls
    end
  end

  def test_fetch_replaces_a_corrupt_existing_file
    Dir.mktmpdir do |dir|
      File.binwrite(File.join(dir, "band.gz"), "stale")
      download, = serving(BODY)
      assert_equal BODY, File.binread(LM::Sources.fetch(artifact, dest: dir, download:))
    end
  end

  def test_fetch_rejects_wrong_bytes_and_leaves_nothing_behind
    Dir.mktmpdir do |dir|
      download, = serving(BODY.tr("p", "q"))
      assert_raises(LM::Sources::VerifyError) { LM::Sources.fetch(artifact, dest: dir, download:) }
      assert_empty Dir.children(dir)
    end
  end

  def test_fetch_bounds_the_download_by_the_pinned_size
    Dir.mktmpdir do |dir|
      download, = serving(BODY + "more")
      assert_raises(LM::Sources::DownloadError) { LM::Sources.fetch(artifact, dest: dir, download:) }
      assert_empty Dir.children(dir)
    end
  end

  def test_pin_measures_digest_and_size
    Dir.mktmpdir do |dir|
      download, = serving(BODY)
      unpinned = artifact.with(sha256: nil, size: nil)
      assert_equal artifact, LM::Sources.pin(unpinned, dest: dir, download:)
    end
  end

  def test_response_action_keeps_a_success_body
    assert_equal [:body], LM::Sources.response_action(ENTRY["url"], 200, nil)
  end

  def test_response_action_follows_a_relative_redirect_on_the_same_host
    assert_equal [:redirect, "https://example.invalid/mirror/band.gz"],
                 LM::Sources.response_action(ENTRY["url"], 302, "/mirror/band.gz")
  end

  def test_response_action_refuses_redirects_that_leave_https_or_the_host
    ["http://example.invalid/band.gz", "https://other.invalid/band.gz", "ftp://example.invalid/x"].each do |location|
      assert_raises(LM::Sources::DownloadError, location) { LM::Sources.response_action(ENTRY["url"], 301, location) }
    end
  end

  def test_response_action_refuses_missing_or_malformed_locations
    [nil, "", "https://exa mple/"].each do |location|
      assert_raises(LM::Sources::DownloadError, location.inspect) { LM::Sources.response_action(ENTRY["url"], 307, location) }
    end
  end

  def test_response_action_refuses_other_statuses
    [204, 304, 404, 500].each do |code|
      assert_raises(LM::Sources::DownloadError, code.to_s) { LM::Sources.response_action(ENTRY["url"], code, nil) }
    end
  end

  def test_copy_body_stops_at_the_limit_before_writing_past_it
    io = StringIO.new
    assert_raises(LM::Sources::DownloadError) { LM::Sources.copy_body(%w[abc def gh], io, 7) }
    assert_equal "abcdef", io.string
    assert_equal 8, LM::Sources.copy_body(%w[abc def gh], StringIO.new, 8)
  end

  def test_staged_leaves_the_target_untouched_when_the_block_fails
    Dir.mktmpdir do |dir|
      path = File.join(dir, "lock")
      File.write(path, "old")
      assert_raises(RuntimeError) { LM::Sources.staged(path) { _1.write("new"); raise "boom" } }
      assert_equal "old", File.read(path)
      assert_equal ["lock"], Dir.children(dir)
    end
  end

  def test_staged_does_not_follow_a_planted_part_symlink
    Dir.mktmpdir do |dir|
      victim = File.join(dir, "victim")
      File.write(victim, "keep")
      File.symlink(victim, File.join(dir, "band.gz.part"))
      LM::Sources.staged(File.join(dir, "band.gz")) { _1.write("new") }
      assert_equal "keep", File.read(victim)
      assert_equal "new", File.read(File.join(dir, "band.gz"))
    end
  end

  IMAGE = ("disk block " * 100).b
  CHECKIN = {
    "name" => "sys", "url" => "https://example.invalid/r/sys", "checkin" => "c" * 64, "archive_at" => "sys/",
    "license" => "AGPL-3.0-or-later", "license_note" => "by the owner's determination", "role" => "test sources"
  }.freeze
  BUILT = {
    "name" => "src.tar.gz", "built_by" => "tools/build-source-archive", "sha256" => "d" * 64, "size" => 10,
    "license" => "AGPL-3.0-or-later", "role" => "test archive"
  }.freeze

  def gzip(bytes) = StringIO.new("".b).tap { Zlib::GzipWriter.wrap(_1.dup) { |gz| gz.write(bytes) } }.string

  def disk_entry(gz, image: IMAGE) =
    ENTRY.merge("sha256" => Digest::SHA256.hexdigest(gz), "size" => gz.bytesize,
                "image_sha256" => Digest::SHA256.hexdigest(image), "image_size" => image.bytesize)

  def entry_of(fields) = LM::Sources.parse_lock(lock_text(fields)).artifacts.first

  def test_lock_reads_a_disk_entry_with_its_image_and_a_licence_note
    disk = entry_of(ENTRY.merge("image_sha256" => "e" * 64, "image_size" => LM::Sources::MAX_SIZE + 1, "license_note" => "n"))
    assert_equal ["e" * 64, LM::Sources::MAX_SIZE + 1, "n"], [disk.image_sha256, disk.image_size, disk.license_note]
    assert_equal disk, LM::Sources.parse_lock(LM::Sources.dump_lock(LM::Sources.parse_lock(lock_text(disk.to_h.compact)))).artifacts.first
  end

  def test_lock_rejects_half_an_image_pin_an_image_past_its_bound_or_an_empty_note
    [{ "image_sha256" => "e" * 64 }, { "image_size" => 5 }, { "image_sha256" => "E" * 64, "image_size" => 5 },
     { "image_sha256" => "e" * 64, "image_size" => LM::Sources::MAX_IMAGE_SIZE + 1 }, { "license_note" => "" }].each do |fields|
      assert_raises(LM::Sources::LockError, fields.inspect) { entry_of(ENTRY.merge(fields)) }
    end
  end

  def test_dump_writes_no_member_for_an_absent_optional_field
    refute_match(/image|note|directory/, LM::Sources.dump_lock(LM::Sources.parse_lock(lock_text(ENTRY, CHECKIN.except("license_note")))))
  end

  def test_lock_reads_check_in_and_built_entries_and_round_trips
    lock = LM::Sources.parse_lock(lock_text(ENTRY, CHECKIN.merge("directory" => "site/"), BUILT))
    checkin, built = lock.artifacts.drop(1)
    assert_equal ["site/", "sys/", "sys.fossil"], [checkin.directory, checkin.archive_at, checkin.file_name]
    assert_equal ["tools/build-source-archive", "src.tar.gz"], [built.built_by, built.file_name]
    assert_equal lock, LM::Sources.parse_lock(LM::Sources.dump_lock(lock))
  end

  def test_lock_rejects_check_ins_whose_url_or_hash_could_mislead_fossil
    ["http://example.invalid/r/sys", "https://user:pw@example.invalid/r/sys", "-R/etc", "/srv/sys.fossil", "ssh://h/r"].each do |url|
      assert_raises(LM::Sources::LockError, url) { entry_of(CHECKIN.merge("url" => url)) }
    end
    ["C" * 64, "c" * 40, "c" * 65, "-#{"c" * 63}", "tip", 7].each do |checkin|
      assert_raises(LM::Sources::LockError, checkin.inspect) { entry_of(CHECKIN.merge("checkin" => checkin)) }
    end
  end

  def test_lock_rejects_check_ins_with_bad_tree_directories
    ["/sys/", "sys", "../sys/", "./", "sys//", "a/../b/", ".hidden/", ""].each do |dir|
      assert_raises(LM::Sources::LockError, dir) { entry_of(CHECKIN.merge("archive_at" => dir)) }
      assert_raises(LM::Sources::LockError, dir) { entry_of(CHECKIN.merge("directory" => dir)) }
    end
    assert_raises(LM::Sources::LockError) { entry_of(CHECKIN.except("archive_at")) }
    assert_raises(LM::Sources::LockError) { entry_of(CHECKIN.merge("sha256" => "a" * 64)) }
  end

  def test_lock_rejects_built_entries_with_a_bad_builder_or_no_pin
    ["build", "tools/../x", "/usr/bin/x", "tools/X"].each do |builder|
      assert_raises(LM::Sources::LockError, builder) { entry_of(BUILT.merge("built_by" => builder)) }
    end
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(lock_text(BUILT.merge("sha256" => nil, "size" => nil)), for_pinning: true) }
  end

  def test_lock_rejects_entries_that_share_a_file_name
    assert_raises(LM::Sources::LockError) { LM::Sources.parse_lock(lock_text(CHECKIN, ENTRY.merge("name" => "sys.fossil"))) }
  end

  def test_disjoint_refuses_a_file_name_in_two_locks
    one = LM::Sources.parse_lock(lock_text(ENTRY))
    two = LM::Sources.parse_lock(lock_text(CHECKIN, ENTRY))
    error = assert_raises(LM::Sources::LockError) { LM::Sources.disjoint!({ "100" => one, "304" => two }) }
    assert_includes error.message, "band.gz is in 100 and 304"
    assert_equal({ "100" => one }, LM::Sources.disjoint!({ "100" => one }))
  end

  def test_every_committed_lock_parses_and_no_two_share_a_file_name
    locks = LM::Sources.load_locks(File.expand_path("../..", __dir__))
    assert_includes locks.keys, "100"
    assert_includes locks.keys, "304"
  end

  def test_fetch_checks_the_image_a_disk_unpacks_to
    gz = gzip(IMAGE)
    Dir.mktmpdir do |dir|
      download, = serving(gz)
      assert_equal gz, File.binread(LM::Sources.fetch(entry_of(disk_entry(gz)), dest: dir, download:))
    end
    [disk_entry(gz, image: IMAGE + "x"), disk_entry(gz).merge("image_size" => IMAGE.bytesize - 1)].each do |fields|
      Dir.mktmpdir do |dir|
        download, = serving(gz)
        assert_raises(LM::Sources::VerifyError) { LM::Sources.fetch(entry_of(fields), dest: dir, download:) }
        assert_empty Dir.children(dir)
      end
    end
  end

  def test_image_digest_reads_every_gzip_member_and_refuses_what_is_not_gzip
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.gz")
      File.binwrite(path, gzip(IMAGE) + gzip("tail"))
      assert_equal [Digest::SHA256.hexdigest(IMAGE + "tail"), IMAGE.bytesize + 4], LM::Sources.image_digest(path, limit: 10_000)
      File.binwrite(path, "not gzip")
      assert_raises(LM::Sources::VerifyError) { LM::Sources.image_digest(path, limit: 10_000) }
    end
  end

  def test_image_digest_unpacks_in_bounded_chunks_even_without_newlines
    Dir.mktmpdir do |dir|
      path = File.join(dir, "zeros.gz")
      File.binwrite(path, gzip("\0" * (1 << 20)) + gzip("\0" * 1000))
      largest = 0
      LM::Sources.each_unpacked(path) { largest = [largest, _1.bytesize].max }
      assert_operator largest, :<=, LM::Sources::UNPACK_CHUNK
      error = assert_raises(LM::Sources::VerifyError) { LM::Sources.image_digest(path, limit: 1000) }
      assert_includes error.message, "more than 1000 bytes"
    end
  end

  def test_pin_measures_the_image_of_an_entry_that_records_one
    gz = gzip(IMAGE)
    Dir.mktmpdir do |dir|
      download, = serving(gz)
      stale = entry_of(disk_entry(gz)).with(sha256: nil, size: nil, image_sha256: "0" * 64, image_size: 1)
      assert_equal entry_of(disk_entry(gz)), LM::Sources.pin(stale, dest: dir, download:)
    end
  end

  def test_pin_keeps_the_old_file_when_the_new_one_is_not_a_disk_image
    Dir.mktmpdir do |dir|
      File.binwrite(File.join(dir, "band.gz"), "old")
      download, = serving("not gzip")
      stale = entry_of(disk_entry(gzip(IMAGE))).with(sha256: nil, size: nil)
      assert_raises(LM::Sources::VerifyError) { LM::Sources.pin(stale, dest: dir, download:) }
      assert_equal ["band.gz"], Dir.children(dir)
      assert_equal "old", File.read(File.join(dir, "band.gz"))
    end
  end

  # Runs the block with a fake fossil first on PATH; the fake records its
  # arguments, environment, standard input and file size limit in log.
  def with_fake_fossil(dir)
    bin = File.join(dir, "bin")
    log = File.join(dir, "fake.log")
    Dir.mkdir(bin)
    File.write(File.join(bin, "fossil"), <<~SH)
      #!/bin/sh
      { echo "args $*"; echo "home $FOSSIL_HOME"; echo "pwd $(pwd)"; echo "limit $(ulimit -f)"
        if [ -t 0 ] || [ -n "$(cat)" ]; then echo "stdin open"; else echo "stdin empty"; fi
        cat "$OPENSSL_CONF"; } > #{log}
    SH
    File.chmod(0o755, File.join(bin, "fossil"))
    path = ENV.fetch("PATH")
    begin
      ENV["PATH"] = "#{bin}:#{path}"
      yield log
    ensure
      ENV["PATH"] = path
    end
  end

  def test_fossil_runs_with_tls_capped_at_1_2_a_home_of_its_own_no_input_and_a_size_limit
    Dir.mktmpdir do |dir|
      with_fake_fossil(dir) do |log|
        LM::Fossil.clone("https://example.invalid/r/sys", File.join(dir, "sys.fossil"), limit: 1024 * 1024)
        text = File.read(log)
        assert_includes text, "args clone https://example.invalid/r/sys #{File.join(dir, "sys.fossil")}\n"
        home = text[/^home (.*)$/, 1]
        refute_equal ENV.fetch("HOME"), home
        assert_equal File.basename(home), File.basename(text[/^pwd (.*)$/, 1]), "it runs in its home"
        assert_includes %w[1024 2048], text[/^limit (.*)$/, 1], "1 MiB in the shell's 1024- or 512-byte blocks"
        assert_includes text, "stdin empty"
        assert_match(/^MaxProtocol = TLSv1\.2$/, text)
        refute File.exist?(home), "the run's home is removed"
      end
    end
  end

  def test_fossil_refuses_a_check_in_that_is_not_a_full_hash_before_running
    assert_raises(LM::Fossil::FossilError) { LM::Fossil.tarball("/r.fossil", "tip", "/out.tar.gz", top: "t") }
    assert_raises(LM::Fossil::FossilError) { LM::Fossil.clone("--help", "/x.fossil") }
  end

  def fossil_dir
    skip "fossil is not installed" unless FossilRepo.available?
    Dir.mktmpdir { yield _1 }
  end

  def checkin_entry(hash, url) = entry_of(CHECKIN.merge("checkin" => hash, "url" => url))

  # A clone step that clones the repository file origin, whatever the url.
  def cloning(origin)
    calls = []
    [->(url, path) { calls << url; LM::Fossil.clone(origin, path) }, calls]
  end

  def test_fetch_checkin_clones_once_and_keeps_a_clone_that_holds_the_check_in
    fossil_dir do |dir|
      origin, hash = FossilRepo.create(dir, "origin", { "a.lisp" => "a" })
      dest = File.join(dir, "sources")
      clone, calls = cloning(origin)
      path = LM::Sources.fetch_checkin(checkin_entry(hash, CHECKIN["url"]), dest:, clone:)
      assert_equal File.join(File.realpath(dest), "sys.fossil"), File.join(File.realpath(File.dirname(path)), "sys.fossil")
      assert LM::Fossil.holds?(path, hash)
      LM::Sources.fetch_checkin(checkin_entry(hash, CHECKIN["url"]), dest:, clone:)
      assert_equal [CHECKIN["url"]], calls
      assert_equal ["sys.fossil"], Dir.children(dest)
    end
  end

  def test_fetch_checkin_refuses_a_repository_without_the_check_in_and_leaves_nothing
    fossil_dir do |dir|
      origin, = FossilRepo.create(dir, "origin", { "a.lisp" => "a" })
      dest = File.join(dir, "sources")
      clone, = cloning(origin)
      assert_raises(LM::Sources::VerifyError) { LM::Sources.fetch_checkin(checkin_entry("c" * 64, CHECKIN["url"]), dest:, clone:) }
      assert_empty Dir.children(dest)
    end
  end

  def test_fetch_checkin_replaces_a_clone_that_lacks_the_check_in
    fossil_dir do |dir|
      origin, hash = FossilRepo.create(dir, "origin", { "a.lisp" => "a" })
      dest = File.join(dir, "sources")
      FileUtils.mkdir_p(dest)
      File.write(File.join(dest, "sys.fossil"), "not a repository")
      clone, calls = cloning(origin)
      LM::Sources.fetch_checkin(checkin_entry(hash, CHECKIN["url"]), dest:, clone:)
      assert_equal 1, calls.size
      assert LM::Fossil.holds?(File.join(dest, "sys.fossil"), hash)
    end
  end

  def test_a_clone_that_passes_the_file_size_limit_fails_and_leaves_nothing
    fossil_dir do |dir|
      origin, hash = FossilRepo.create(dir, "origin", { "a.lisp" => "a" })
      dest = File.join(dir, "sources")
      clone = ->(url, path) { LM::Fossil.clone(origin, path, limit: 4096) || url }
      assert_raises(LM::Fossil::FossilError) { LM::Sources.fetch_checkin(checkin_entry(hash, CHECKIN["url"]), dest:, clone:) }
      assert_empty Dir.children(dest)
    end
  end
end
