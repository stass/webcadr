# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/state_image"
require_relative "../../tools/lib/lm/state_samples"
require_relative "fact_text"

# The Ruby validator against the reader-rule samples of
# docs/state-contract.md section 4: it accepts V, Vp and Vt, and rejects every
# sample with the sample's rule.
class TestStateImage < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  MODEL = LM::StateLayout.load(PROFILE)
  PROM = LM::StateSamples.prom_sha256(PROFILE)
  SAMPLES = LM::StateSamples.samples(MODEL, PROM).reject(&:c_only).freeze
  BASES = LM::StateSamples.base_images(MODEL, PROM)

  def validator(model = MODEL) = LM::StateImage::Validator.new(model:, prom_sha256: PROM)

  # The rule a sample is rejected with, or :accepted.
  def verdict(bytes, model = MODEL)
    validator(model).call(bytes)
    :accepted
  rescue LM::StateImage::RuleError => e
    e.rule
  end

  def test_complete_base_image_is_accepted
    summary = validator.call(BASES.fetch("V").bytes)
    refute summary.partial
    assert_equal [4, 2, 2, 2], [summary.frames, summary.recorded_frames, summary.recorded_blocks, summary.generation]
    assert_equal "LOD1", summary.identity[:band].name
  end

  def test_partial_base_image_with_an_all_zero_frame_is_accepted
    summary = validator.call(BASES.fetch("Vp").bytes)
    assert summary.partial
    assert_equal %w[IDNT CPU AMEM PDLB MAPS PMEM DISK DEVS END], summary.tags
  end

  def test_image_with_vtime_below_icount_is_accepted
    summary = validator.call(BASES.fetch("Vt").bytes)
    assert_equal [7, 6], summary.cpu.values_at(:icount, :vtime)
  end

  def test_every_sample_is_rejected_with_its_rule
    wrong = SAMPLES.filter_map do |s|
      got = verdict(s.bytes)
      "#{s.name}: #{got}, want #{s.rule}" unless got == s.rule
    end
    assert_empty wrong
  end

  def test_every_rule_of_the_contract_has_a_sample
    rules = %w[F1 F2 F3 F4 F5 F6 F7 F8 F9 F10 F11 F12 D1 L1 L2 R1 W1 I1 I2 I3 I4 I5 C1 C2 C3 C4 M1 M2
               P1 P2 P3 P4 P5 P6 K1 K2 K3 K4 K5 K6 V1 V2 V3 V4]
    assert_equal rules.sort, SAMPLES.map(&:rule).uniq.sort
  end

  def test_samples_have_unique_names
    names = LM::StateSamples.samples(MODEL, PROM).map(&:name)
    assert_equal names.size, names.uniq.size
  end

  def test_a_mask_widened_in_the_layout_lets_its_width_sample_through
    sample = SAMPLES.find { _1.name == "width-cpu-upc" }
    facts = FactText.flatten(File.read(File.join(PROFILE, "state-image.dl")),
                             columns: FactText.profile_columns(PROFILE))
    assert_includes facts, "value(cpu, upc, 0o37777)."
    loose = Dir.mktmpdir do |dir|
      path = File.join(dir, "state-image.dl")
      File.write(path, facts.sub("value(cpu, upc, 0o37777).", "value(cpu, upc, 0o177777)."))
      LM::StateLayout.load(PROFILE, facts: path)
    end
    assert_equal :accepted, verdict(sample.bytes, loose)
  end
end
