# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../../vendor/strata/lib/strata"

# The assertion the Strata rules tests share (docs/profile-datalog.md): an
# edited database's findings are exactly the expected list, so an edit
# that also breaks something else fails its case. A declaration's finding
# (a duplicate, misfit or dangling row) skips the constraints that depend
# on its relation (LANGUAGE.md R50), so such a case cannot show that its
# edit breaks no constraint.
module StrataFindings
  # Asserts that database's findings are exactly expected, in Strata's
  # order, each as `summary` gives it.
  def assert_finds(expected, database) = assert_equal expected, database.check.findings.map { summary(_1) }

  # A finding by what tells it apart: a violation by its label; a misfit
  # or dangling value by its relation and column; a duplicate or missing
  # row by its relation and key. A restated row or a failure would be a
  # mistake of the edit, named by its kind and the row's relation.
  def summary(finding)
    case finding
    in Strata::Violation[label:] then label
    in Strata::Misfit[row:, column:] then [:misfit, row.class.relation.name, column]
    in Strata::Dangling[row:, column:] then [:dangling, row.class.relation.name, column]
    in Strata::Duplicate[relation:, key:] then [:duplicate, relation, key]
    in Strata::Missing[relation:, key:] then [:missing, relation, key]
    in Strata::Restated[row:] then [:restated, row.class.relation.name]
    in Strata::Failure[operation:] then [:failure, operation]
    end
  end
end
