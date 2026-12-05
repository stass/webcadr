# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "compatibility_table"
require_relative "../../tools/lib/lm/cadr"

# The checks of the processor table against files Datalog does not read
# (docs/profile-datalog.md section 2): usim's commit against
# reference/usim.pin, deviations against TODO.md, and oracle-only entries
# and usim's defaults against docs/compatibility.md. They read the model
# LM::Cadr loads, after strata/rules/metadata.dl and strata/rules/cadr.dl have checked
# the facts; tests/tools/test_cadr_rules.rb breaks each of those rules.
class TestProfileCadr < Minitest::Test
  MODEL = LM::Cadr.profile
  TODO_MD = File.read(File.expand_path("../../TODO.md", __dir__)).freeze

  def test_usim_citations_name_the_pinned_commit
    pin = File.read(File.expand_path("../../reference/usim.pin", __dir__))[/^commit=(\h{40})$/, 1]
    assert_equal [{ doc: :usim, commit: pin }], MODEL.metadata.fetch("commit")
  end

  # A deviation is a departure from usim that the reference fork is to
  # adopt; a TODO.md item names its entry (or its section, for an entry
  # that is a section of its own).
  def test_every_deviation_is_tracked_in_todo
    deviations = MODEL.metadata.fetch("default_basis").select { _1[:basis] == :deviation }
    deviations.each do |row|
      entry = MODEL.entry(row[:fact])
      name = entry.name || entry.section
      assert TODO_MD.each_line.any? { _1.include?("`#{name}`") }, "#{row[:fact]}: no TODO.md line names the deviation"
    end
  end

  # docs/compatibility.md lists each oracle-only entry, and each unverified
  # entry whose default is usim's, in a table of its own kind with the
  # sheet that would confirm it, and lists nothing else there.
  def test_compatibility_lists_every_oracle_only_entry_with_its_sheet
    assert_compatibility_rows("`profiles/100/strata/cadr.dl`", status_of(:oracle_only))
  end

  def test_compatibility_lists_every_usim_default_with_its_sheet
    usim_defaults = MODEL.metadata.fetch("default").select { _1[:text].include?("marked oracle-only") }.map { _1[:fact] }
    assert_compatibility_rows("Defaults taken from usim", status_of(:unverified) & usim_defaults)
  end

  private

  def status_of(status) = MODEL.metadata.fetch("status").select { _1[:status] == status }.map { _1[:fact] }

  def assert_compatibility_rows(heading, facts)
    keys = facts.map { MODEL.entry(_1) }.map { "#{_1.section} #{_1.name}" }
    rows = CompatibilityTable.rows(heading)
    refute_empty keys, heading
    assert_equal keys.sort, rows.keys.sort, heading
    rows.each { |key, cells| assert(cells.size == 2 && !cells.last.empty?, "#{key}: no sheet") }
  end
end
