# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/source_archive"
require_relative "../../tools/lib/lm/sources"

# The pack tools/build-pack wrote from the pinned archive (make check-pack,
# which sets LM_PACK and LM_SOURCES): its tree/file/ entries, the files the
# LOCAL-FILE load reads, hold the archive's sys/file/ names, served at
# tree/ as profiles/100/world.json says, and their times and bytes. The
# entries are decoded here straight from the layout of include/lm/pack.h;
# the C reader's own test opens the same pack.
class TestReleasePack < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  PREFIX = "tree/file/"

  def pack_path = ENV.fetch("LM_PACK", "")
  def sources = ENV.fetch("LM_SOURCES", "")

  def setup
    skip "LM_PACK and LM_SOURCES are not set (make check-pack)" if pack_path.empty? || sources.empty?
  end

  # name => [mtime, bytes] for every entry of the pack.
  def pack_entries
    bytes = File.binread(pack_path)
    _, version, count, names_size = bytes.unpack("a4V3")
    assert_equal 3, version
    names = 20 + (32 * count)
    data = names + names_size + (32 * count)
    (0...count).to_h do |i|
      name_at, name_length, mtime, data_at, length = bytes.byteslice(20 + (32 * i), 32).unpack("VVQ<VV")
      [bytes.byteslice(names + name_at, name_length), [mtime, bytes.byteslice(data + data_at, length)]]
    end
  end

  def archive_entries
    lock = LM::Sources.parse_lock(File.read(File.join(ROOT, "profiles/100/sources.lock")))
    artifact = lock.artifacts.find { _1.name == "sys-100-0.tar.gz" }
    LM::SourceArchive.open(artifact, dir: sources).items
                     .select { _1.type == :file && _1.path.start_with?("sys/file/") }
                     .to_h { ["tree/#{_1.path.delete_prefix("sys/")}", [_1.mtime, _1.bytes]] }
  end

  def test_file_entries_match_the_archive
    expected = archive_entries
    refute_empty expected
    assert_equal expected, pack_entries.select { |name, _| name.start_with?(PREFIX) }
  end
end
