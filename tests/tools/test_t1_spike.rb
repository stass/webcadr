# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/t1_spike"

# The H16 spike's modules (tools/lib/lm/t1_spike.rb): their encoding, their
# shape, and, where Node is installed, that they validate and run.
class TestT1Spike < Minitest::Test
  S = LM::T1Spike
  ROOT = File.expand_path("../..", __dir__)

  def test_leb128_encodes_unsigned_and_signed_values
    assert_equal ["\x00", "\x7f", "\x80\x01", "\xe5\x8e\x26"].map(&:b), [0, 127, 128, 624_485].map { S.uleb(_1) }
    assert_equal ["\x00", "\x3f", "\xc0\x00", "\x7f", "\x40", "\x80\x7f", "\x80\x80\x80\x80\x04"].map(&:b),
                 [0, 63, 64, -1, -64, -128, 1 << 30].map { S.sleb(_1) }
  end

  def test_blocks_cover_the_control_store_and_end_at_the_hot_region
    %i[block instruction].each do |shape|
      blocks = S.cut(Random.new(S::SEED), shape)
      assert_equal (0...S::WORDS).to_a, blocks.flat_map { |first, length| (first...first + length).to_a }
      assert_includes blocks.map(&:first), S::HOT_WORDS
      assert_equal S::WORDS, S.slot_functions(blocks, stub_index: blocks.size).size
    end
    lengths = S.cut(Random.new(S::SEED), :block).map(&:last)
    assert lengths.all? { (1..10).cover?(_1) } && lengths.count { _1 < 2 } <= 2
  end

  def test_same_options_give_the_same_bytes_and_shapes_differ
    block = S.t1(S::Options.new(shape: :block))
    assert_equal block.bytes, S.t1(S::Options.new(shape: :block)).bytes
    instruction = S.t1(S::Options.new(shape: :instruction))
    assert_equal [S::WORDS + 1, S::WORDS], [instruction.functions, instruction.blocks]
    assert_equal block.blocks + 1, block.functions
    assert block.bytes.start_with?("\0asm\x01\0\0\0".b)
  end

  def test_options_outside_the_shapes_and_weights_are_refused
    assert_raises(S::SpikeError) { S::Options.new(shape: :function) }
    assert_raises(S::SpikeError) { S::Options.new(weight: 0) }
  end

  # Node validates both modules and the harness runs them: every call
  # executes at least its budget and stops within one block of it.
  def test_modules_validate_and_run_under_node
    skip "node is not installed" unless system("node", "--version", out: File::NULL, err: File::NULL)
    Dir.mktmpdir do |dir|
      File.binwrite(File.join(dir, "core.wasm"), S.core)
      File.binwrite(File.join(dir, "t1.wasm"), S.t1(S::Options.new(weight: 2)).bytes)
      out, status = Open3.capture2("node", File.join(ROOT, "tools/t1-spike-run.js"), File.join(dir, "core.wasm"),
                                   File.join(dir, "t1.wasm"), "10000", "3")
      assert status.success?, out
      executed = out[/"executedPerCall":([\d.]+)/, 1].to_f
      assert_operator executed, :>=, 10_000
      assert_operator executed, :<, 10_010
    end
  end
end
