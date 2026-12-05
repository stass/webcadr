# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# The vendored Strata (vendor/strata) is the upstream copy its README
# pins, file for file, and is the Strata the loaders load.

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/strata_devices"

class TestStrata < Minitest::Test
  VENDOR = File.expand_path("../../vendor/strata", __dir__)

  def pinned = File.read(File.join(VENDOR, "README")).scan(/^(\h{64})  (\S+)$/).to_h { [_2, _1] }

  def test_the_vendored_files_are_exactly_the_ones_the_readme_pins
    present = Dir.glob("**/*", base: VENDOR).select { File.file?(File.join(VENDOR, _1)) } - ["README"]
    assert_equal pinned.keys.sort, present.sort
    pinned.each { |file, digest| assert_equal digest, Digest::SHA256.file(File.join(VENDOR, file)).hexdigest, file }
  end

  def test_the_loaded_strata_is_the_vendored_one
    loaded = $LOADED_FEATURES.find { _1.end_with?("/strata.rb") }
    assert_equal File.realpath(File.join(VENDOR, "lib", "strata.rb")), File.realpath(loaded)
  end
end
