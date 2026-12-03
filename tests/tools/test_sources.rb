# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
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
end
