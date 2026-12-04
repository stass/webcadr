# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# The entry tables of docs/compatibility.md. A row reads
# "| `section` `name` | experiment | sheet |" and belongs to the table under
# the nearest "### " heading above it.
module CompatibilityTable
  module_function

  DOC = File.read(File.expand_path("../../docs/compatibility.md", __dir__)).freeze
  ROW = /\A\| `([^`]+)` `([^`]+)` \|(.*)\|\z/

  # The rows under the heading that starts with +heading+, keyed by
  # "section name", each the list of its other cells; empty when there is
  # no such heading.
  def rows(heading) =
    DOC.split(/^### /).find { _1.start_with?(heading) }.to_s.lines
      .filter_map { ROW.match(_1.strip) }
      .to_h { ["#{_1[1]} #{_1[2]}", _1[3].split("|").map(&:strip)] }
end
