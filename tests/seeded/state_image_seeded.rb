# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# The seeded run of the Ruby validator's rule test (make check-seeded):
# for each reader rule, the validator leaves out that rule's check, and
# the rule's samples must then not all be rejected with it, or the seed
# was not caught. Exits 1 naming every rule whose seed was not caught.

require_relative "../../tools/lib/lm/state_image"
require_relative "../../tools/lib/lm/state_samples"

profile = File.expand_path("../../profiles/100", __dir__)
model = LM::StateLayout.load(profile)
prom = LM::StateSamples.prom_sha256(profile)
samples = LM::StateSamples.samples(model, prom).reject(&:c_only)

# The rule the validator reports, or :accepted; any other error fails the
# test too, so it counts as caught.
verdict = lambda do |validator, bytes|
  validator.call(bytes)
  :accepted
rescue LM::StateImage::RuleError => e
  e.rule
rescue StandardError => e
  e.class
end

uncaught = samples.group_by(&:rule).filter_map do |rule, cases|
  validator = LM::StateImage::Validator.new(model:, prom_sha256: prom, skip: rule)
  rule if cases.all? { verdict.(validator, _1.bytes) == rule }
end
abort "state-image seeded: not caught with the check left out: #{uncaught.join(' ')}" unless uncaught.empty?
puts "state-image seeded: #{samples.map(&:rule).uniq.size} rules, every seed caught"
