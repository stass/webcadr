# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs tests/fuzz/state-image-seeds and requires `lm state` and the Ruby
# validator (tools/lib/lm/state_image.rb) to accept each seed and
# `lm state --rewrite` to reproduce it byte for byte, so the seeds and both
# readers follow one format. `make check-unit` runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_state_image_seeds.rb

require "fileutils"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/state_image"

class TestStateImageSeeds < Minitest::Test
  GENERATOR = File.expand_path("../fuzz/state-image-seeds", __dir__)

  def test_every_seed_is_an_image_lm_reads_and_rewrites_unchanged
    Dir.mktmpdir do |dir|
      seeds = File.join(dir, "seeds")
      _, err, status = Open3.capture3(RbConfig.ruby, GENERATOR, seeds)
      assert status.success?, err
      paths = Dir[File.join(seeds, "*")].sort
      refute_empty paths
      paths.each { assert_reads_and_rewrites(_1, File.join(dir, "rewritten")) }
      geometry = LM::StateImage.geometry(File.expand_path("../../profiles/100", __dir__))
      images = paths.to_h { [File.basename(_1), LM::StateImage.parse(File.binread(_1), geometry:)] }
      assert_nil images.fetch("empty").devices
      assert_equal [0o123, 0o177777, 7], images.fetch("devices").devices.rx
    end
  end

  private

  def assert_reads_and_rewrites(path, out)
    _, err, status = Open3.capture3(ENV.fetch("LM"), "state", path)
    assert status.success?, "#{File.basename(path)}: #{err}"
    _, err, status = Open3.capture3(ENV.fetch("LM"), "state", "--rewrite", path, out)
    assert status.success?, "#{File.basename(path)}: #{err}"
    assert_equal File.binread(path), File.binread(out), File.basename(path)
  ensure
    FileUtils.rm_f(out)
  end
end
