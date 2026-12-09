# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/site_table"

# The site table generator (docs/worlds.md 3.1) on profiles/sites.json and
# on the file with one field changed for each refusal of section 5.
class TestGenSites < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  SITES = JSON.parse(File.read(File.join(ROOT, "profiles/sites.json")), symbolize_names: true).freeze

  def generate(sites) = LM::Gen::SiteTable.call(JSON.generate({sites:}))

  # The sites file with site index's fields changed by edit, a Hash merged deeply.
  def edited(index, edit) =
    SITES[:sites].each_with_index.map { |s, i| i == index ? merge(s, edit) : s }

  def merge(a, b) = a.merge(b) { |_, x, y| x.is_a?(Hash) && y.is_a?(Hash) ? merge(x, y) : y }

  def assert_refused(sites, pattern)
    error = assert_raises(LM::Error) { generate(sites) }
    assert_match pattern, error.message
  end

  def test_sites_file_generates_the_committed_table
    assert_equal File.read(File.join(ROOT, "include/lm/site_table.h")), generate(SITES[:sites])
  end

  def test_addresses_are_read_as_octal
    out = generate(SITES[:sites])
    assert_includes out, %(X("MIT", "MIT-LISPM-1", 03050, "MIT-OZ", 03060, 5))
    assert_includes out, %(X("AMS", "AMS-LISPM-1", 04401, "AMS-BRIDGE-1", 04403, -1))
    assert out.ascii_only?
  end

  def test_fallback_is_the_index_of_mit_and_the_names_are_listed
    out = generate(SITES[:sites].reverse)
    assert_includes out, "#define LM_SITE_FALLBACK 1\n"
    assert_includes out, %(#define LM_SITE_NAMES "AMS, MIT"\n)
  end

  def test_names_with_a_quote_backslash_or_question_mark_are_escaped
    out = generate(edited(1, {server: {name: %(A"B\\C??=)}}))
    assert_includes out, %("A\\"B\\\\C\\?\\?=")
  end

  def test_a_host_name_repeated_in_another_case_is_refused
    assert_refused edited(1, {host: {name: "mit-lispm-1"}}), /one host name/
  end

  def test_a_repeated_site_name_or_host_address_is_refused
    assert_refused edited(1, {name: "MIT"}), /one site name/
    assert_refused edited(1, {host: {address: "3050"}, server: {address: "3060"}}), /one host address/
  end

  def test_an_address_of_zero_wider_than_16_bits_or_not_octal_is_refused
    assert_refused edited(0, {host: {address: "0"}}), /is 0 or wider/
    assert_refused edited(0, {server: {address: "200000"}}), /is 0 or wider/
    assert_refused edited(0, {host: {address: "3058"}}), /not octal/
    assert_refused edited(0, {host: {address: ""}}), /not octal/
  end

  def test_host_and_server_on_two_subnets_or_at_one_address_are_refused
    assert_refused edited(1, {server: {address: "3123"}}), /different subnets/
    assert_refused edited(1, {server: {address: "4401"}}), /one address/
  end

  def test_a_zone_of_13_or_of_1_5_is_refused
    assert_refused edited(0, {timezone: 13}), /not from -12 to 12/
    assert_refused edited(0, {timezone: -13}), /not from -12 to 12/
    assert_refused edited(0, {timezone: 1.5}), /not a whole number/
  end

  def test_an_empty_name_or_one_outside_041_to_176_is_refused
    assert_refused edited(0, {name: ""}), /empty or holds a byte/
    assert_refused edited(0, {server: {name: "MIT OZ"}}), /empty or holds a byte/
    assert_refused edited(0, {host: {name: "MIT-LISPM-\u00e9"}}), /empty or holds a byte/
  end

  def test_a_host_name_longer_than_the_label_field_is_refused
    assert_refused edited(0, {host: {name: "M" * 33}}), /longer than the label/
    generate(edited(0, {host: {name: "M" * 32}}))
  end

  def test_a_file_without_mit_is_refused
    assert_refused SITES[:sites].drop(1), /no site MIT/
  end

  def test_a_site_without_its_citations_or_with_a_missing_field_is_refused
    assert_refused edited(0, {cite: {server: ""}}), /no citation for server/
    assert_refused [SITES[:sites].first.except(:server)], /malformed site/
    assert_raises(LM::Error) { LM::Gen::SiteTable.call("{}") }
    assert_raises(LM::Error) { LM::Gen::SiteTable.call("not json") }
  end
end
