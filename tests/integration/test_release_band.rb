# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm band` on the bands of the unpacked System 100 release disk and
# checks the facts profiles/100/evidence/E11.md part 2 records for them.
# `make check-release-disk` runs it with LM and RELEASE_DISK set, and skips
# it when the image is absent.
#
#   LM=build/native/lm RELEASE_DISK=PATH ruby tests/integration/test_release_band.rb

require "minitest/autorun"
require "open3"
require "tmpdir"

class TestReleaseBand < Minitest::Test
  BLOCK = 1024
  LOD2_START = 91_053

  def test_lod2_matches_e11
    lines = band("LOD2")
    assert_equal 'band "LOD2": regionwise', lines[1]
    assert_includes lines, "header: format 512, valid size 21342, highest virtual page 27904, microcode 323"
    assert_includes lines, "region tables: REGION-ORIGIN at 1792 (octal 3400), virtual pages 7-10"
    assert_includes lines, "regions: 256, 111 live"
    assert_equal({"%REGION-SPACE-NEW" => 12_915, "%REGION-SPACE-STATIC" => 8009, "%REGION-SPACE-FIXED" => 341,
                  "%REGION-SPACE-EXTRA-PDL" => 63, "%REGION-SPACE-COPY" => 14},
                 space_pages(lines))
    assert_equal 21_342, space_pages(lines).values.sum
    assert_includes lines, "blocks: 21342 of 24225"
    assert_includes lines, "highest virtual page: 27904"
    assert_equal "checks: passed", lines.last
  end

  def test_lod1_matches_e11
    lines = band("LOD1")
    assert_equal 'band "LOD1": page image', lines[1]
    assert_includes lines, "header: format 0, valid size 3264, highest virtual page 0, microcode 0"
    assert_includes lines, "regions: 256, 42 live"
    assert_includes lines, "blocks: 3264 of 24225"
    assert_equal "checks: passed", lines.last
  end

  def test_empty_bands_are_refused
    (3..8).each do |n|
      _, err, status = Open3.capture3(ENV.fetch("LM"), "band", ENV.fetch("RELEASE_DISK"), "LOD#{n}")
      refute status.success?
      assert_match(/LOD#{n}: band ends before its region-table window/, err)
    end
  end

  def test_lod2_page_file_holds_the_carried_pages
    Dir.mktmpdir do |dir|
      path = File.join(dir, "lod2.pages")
      lines = band("LOD2", path)
      assert_equal "page file: #{path}", lines.last
      assert_equal 65_536 * BLOCK, File.size(path)
      disk = ENV.fetch("RELEASE_DISK")
      # Page 1, the header, is band block 1; page 7, REGION-ORIGIN, block 3.
      assert_equal File.binread(disk, BLOCK, (LOD2_START + 1) * BLOCK), page(path, 1)
      assert_equal File.binread(disk, BLOCK, (LOD2_START + 3) * BLOCK), page(path, 7)
      # The microcode area and the space past the highest region are not
      # carried.
      assert_equal "\0".b * BLOCK, page(path, 3)
      assert_equal "\0".b * BLOCK, page(path, 27_904)
    end
  end

  private

  def band(name, *pages)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "band", ENV.fetch("RELEASE_DISK"), name, *pages)
    assert status.success?, "lm band #{name} failed: #{err}"
    out.lines(chomp: true)
  end

  def space_pages(lines) =
    lines.filter_map { /\Apages (?<space>%\S+): (?<n>\d+)\z/.match(_1) }.to_h { [_1[:space], Integer(_1[:n])] }

  def page(path, number) = File.binread(path, BLOCK, number * BLOCK)
end
