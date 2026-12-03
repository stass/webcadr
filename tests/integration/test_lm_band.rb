# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm band` on a small synthetic image to check its host side: the
# summary, the page file's layout, partition lookup, and that a refused
# band leaves no page file and an existing file unchanged. The decoder's
# rules are tested in tests/unit/test_band.c. `make check-unit` runs it
# with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_band.rb

require "minitest/autorun"
require "open3"
require "tmpdir"

class TestLmBand < Minitest::Test
  BLOCK = 1024
  WORDS = 256
  BAND_START = 8
  BAND_SIZE = 24
  PAGES = 20
  FIXED = 10
  Result = Data.define(:out, :err, :status)

  def test_prints_a_summary_and_writes_the_page_file
    with_image(valid_size: PAGES) do |dir, image|
      pages = File.join(dir, "out.pages")
      result = run_lm(image, "LOD1", pages)
      assert result.status.success?, result.err
      lines = result.out.lines(chomp: true)
      assert_includes lines, 'band "LOD1": page image'
      assert_includes lines, "regions: 256, 7 live"
      assert_includes lines, "pages %REGION-SPACE-FIXED: 7"
      assert_includes lines, "blocks: #{PAGES} of #{BAND_SIZE}"
      assert_equal "page file: #{pages}", lines.last

      assert_equal 65_536 * BLOCK, File.size(pages)
      bytes = File.binread(image)
      PAGES.times do |v|
        assert_equal bytes[(BAND_START + v) * BLOCK, BLOCK], File.binread(pages, BLOCK, v * BLOCK), "page #{v}"
      end
      assert_equal "\0".b * BLOCK, File.binread(pages, BLOCK, PAGES * BLOCK)
    end
  end

  def test_refuses_an_unknown_partition
    with_image(valid_size: PAGES) do |_, image|
      result = run_lm(image, "LOD9")
      refute result.status.success?
      assert_match(/no partition named LOD9/, result.err)
    end
  end

  def test_a_refused_band_leaves_no_page_file
    with_image(valid_size: 10) do |dir, image|
      pages = File.join(dir, "out.pages")
      result = run_lm(image, "LOD1", pages)
      refute result.status.success?
      assert_match(/LOD1: band ends before its region-table window/, result.err)
      refute File.exist?(pages)
    end
  end

  def test_a_refused_band_leaves_an_existing_file_as_it_was
    with_image(valid_size: 10) do |dir, image|
      pages = File.join(dir, "out.pages")
      File.write(pages, "keep")
      refute run_lm(image, "LOD1", pages).status.success?
      assert_equal "keep", File.read(pages)
      assert_equal ["disk.img", "out.pages"], Dir.children(dir).sort
    end
  end

  def test_replaces_a_symbolic_link_instead_of_writing_through_it
    with_image(valid_size: PAGES) do |dir, image|
      target = File.join(dir, "target")
      File.write(target, "keep")
      link = File.join(dir, "link")
      File.symlink(target, link)
      assert run_lm(image, "LOD1", link).status.success?
      assert_equal "keep", File.read(target)
      refute File.symlink?(link)
      assert_equal 65_536 * BLOCK, File.size(link)
    end
  end

  # A PAGES string one byte short of PATH_MAX (padded with "/." so it names
  # a short path): its temporary name does not fit, and the template cut
  # to PATH_MAX would name PAGES itself. The refusal must leave it alone.
  def test_a_page_path_too_long_for_its_temporary_name_leaves_the_file_alone
    with_image(valid_size: PAGES) do |dir, image|
      File.write(File.join(dir, "out.pages"), "keep")
      pages = padded_path(File.realpath(dir), "out.pages", PATH_MAX - 1)
      result = run_lm(image, "LOD1", pages)
      refute result.status.success?
      assert_match(/path too long/, result.err)
      assert_equal "keep", File.read(File.join(dir, "out.pages"))
      assert_equal ["disk.img", "out.pages"], Dir.children(dir).sort
    end
  end

  def test_refuses_to_write_the_page_file_over_the_image
    with_image(valid_size: PAGES) do |dir, image|
      before = File.binread(image)
      result = run_lm(image, "LOD1", image)
      refute result.status.success?
      assert_match(/is the disk image/, result.err)
      assert_equal before, File.binread(image)
      assert_equal ["disk.img"], Dir.children(dir)
    end
  end

  private

  # A T-80 label (blocks 0, 2 and 4) with one partition, LOD1, holding a
  # page-image band whose region tables lie at pages 7-10: regions 0-2 and
  # 4-7 are fixed, one page each, and the rest free. Every other band word
  # is distinct.
  def image(valid_size:)
    blocks = Array.new(BAND_START + BAND_SIZE) { |b| Array.new(WORDS) { |w| (b << 16) | w } }
    label = Array.new(3 * WORDS, 0)
    label[0, 6] = ["LABL".unpack1("V"), 1, 815, 5, 17, 85]
    label[128, 5] = [1, 7, "LOD1".unpack1("V"), BAND_START, BAND_SIZE]
    [0, 2, 4].each_with_index { |block, i| blocks[block] = label[i * WORDS, WORDS] }

    band = blocks[BAND_START, BAND_SIZE]
    band[1][0, 32] = Array.new(32, 0)
    band[1][0] = 7 * WORDS
    band[1][1] = valid_size * WORDS
    tables = (7..10).map { band[_1] }
    tables.each { _1.fill(0) }
    [0, 1, 2, 4, 5, 6, 7].each do |r|
      page = r < 3 ? r : r + 3
      tables[0][r] = page * WORDS
      tables[1][r] = WORDS
      tables[2][r] = FIXED << 9
      tables[3][r] = WORDS
    end
    blocks.flatten.pack("V*")
  end

  # The C library's PATH_MAX, which bounds the page file's temporary name.
  PATH_MAX = RUBY_PLATFORM.include?("linux") ? 4096 : 1024

  # The path of `name` in `dir`, spelled with "/." components and at most
  # one extra "/" so the string is exactly `length` bytes.
  def padded_path(dir, name, length)
    filler = length - dir.size - name.size - 1
    "#{dir}#{'/.' * (filler / 2)}#{'/' * (filler % 2)}/#{name}"
  end

  def with_image(valid_size:)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.img")
      File.binwrite(path, image(valid_size:))
      yield dir, path
    end
  end

  def run_lm(*args)
    out, err, status = Open3.capture3(ENV.fetch("LM"), "band", *args)
    Result.new(out:, err:, status:)
  end
end
