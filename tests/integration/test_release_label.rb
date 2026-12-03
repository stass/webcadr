# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm label` on the unpacked System 100 release disk and checks the
# facts profiles/100/evidence/E11.md records for it. `make
# check-release-disk` runs it with LM and RELEASE_DISK set, and skips it when
# the image is absent.
#
#   LM=build/native/lm RELEASE_DISK=PATH ruby tests/integration/test_release_label.rb

require "minitest/autorun"
require "open3"

class TestReleaseLabel < Minitest::Test
  Partition = Data.define(:name, :start, :size, :comment)
  Band = Data.define(:name, :format, :valid_size, :highest_virtual_page, :microcode)

  # E11's partition table: MCRn from 165 + 148 i, LODn from 115,278 + 24,225 i.
  PARTITIONS = [
    Partition.new(name: "MCR1", start: 17, size: 148, comment: "UCADR 323"),
    *(2..8).map { Partition.new(name: "MCR#{_1}", start: 165 + (148 * (_1 - 2)), size: 148, comment: "") },
    Partition.new(name: "PAGE", start: 1292, size: 65_536, comment: ""),
    Partition.new(name: "LOD1", start: 66_828, size: 24_225, comment: "cold 3/23/23"),
    Partition.new(name: "LOD2", start: 91_053, size: 24_225, comment: "Exp 100.0"),
    *(3..8).map { Partition.new(name: "LOD#{_1}", start: 115_278 + (24_225 * (_1 - 3)), size: 24_225, comment: "") },
    Partition.new(name: "FILE", start: 260_628, size: 2617, comment: "")
  ].freeze

  BANDS = [
    Band.new(name: "LOD1", format: 0, valid_size: 3264, highest_virtual_page: 0, microcode: 0),
    Band.new(name: "LOD2", format: 512, valid_size: 21_342, highest_virtual_page: 27_904, microcode: 323),
    *(3..8).map { Band.new(name: "LOD#{_1}", format: 0, valid_size: 0, highest_virtual_page: 0, microcode: 0) }
  ].freeze

  PARTITION_LINE = /\Apartition "(?<name>[^"]*)" start (?<start>\d+), size (?<size>\d+), comment "(?<comment>[^"]*)"\z/
  BAND_LINE = /\Aband "(?<name>[^"]*)" format (?<format>\d+)[^,]*, valid size (?<valid>\d+)[^,]*, highest virtual page (?<hvp>\d+), microcode (?<mc>\d+)\z/

  def setup
    @lines = run_label
  end

  def test_label_fields_match_e11
    expected = [
      "image: 269562880 bytes, 263245 blocks",
      "geometry: Trident T-300, 815 cylinders, 19 heads, 17 blocks per track, 323 blocks per cylinder, 263245 blocks",
      "version: 1",
      'current microload: "MCR1"',
      'current band: "LOD2"',
      'drive name: "Trident T-300"',
      'pack name: "MIT-LISPM-1"',
      'comment: "System 100 Distribution Tape"',
      "partitions: 18, 7 words each"
    ]
    assert_equal expected, @lines.first(expected.size)
  end

  def test_partitions_match_e11_and_none_overlap
    partitions = @lines.filter_map { PARTITION_LINE.match(_1) }.map do
      Partition.new(name: _1[:name], start: Integer(_1[:start]), size: Integer(_1[:size]), comment: _1[:comment])
    end
    assert_equal PARTITIONS, partitions
    assert_equal PARTITIONS.size, @lines.count { _1.start_with?("partition \"") }
  end

  def test_band_headers_match_e11
    bands = @lines.filter_map { BAND_LINE.match(_1) }.map do
      Band.new(name: _1[:name], format: Integer(_1[:format]), valid_size: Integer(_1[:valid]),
               highest_virtual_page: Integer(_1[:hvp]), microcode: Integer(_1[:mc]))
    end
    assert_equal BANDS, bands
  end

  private

  def run_label
    lm = ENV.fetch("LM")
    disk = ENV.fetch("RELEASE_DISK")
    out, err, status = Open3.capture3(lm, "label", disk)
    assert status.success?, "lm label failed: #{err}"
    out.lines(chomp: true)
  end
end
