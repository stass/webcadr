# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "layout"
require_relative "strata_table"

module LM
  # The layout table read with the vendored Strata (docs/strata-trial.md): the facts profiles/100/strata/layout.dl, which
  # profiles/100/extract writes beside layout.dl, and documents.dl,
  # checked by strata/rules/metadata.dl, strata/rules/extracted.dl and
  # strata/rules/layout.dl, which list every check. It builds the same
  # LM::Layout::Model as LM::Layout, which reads the awklog copy of the
  # table; tests/tools/test_strata_layout.rb requires the two models to be
  # equal until the awklog path is deleted (section 4, step 4).
  # tools/gen-address-layout and tools/gen-objects-table read it.
  #
  # Strata reads the files with its own parser and never evaluates their
  # text as Ruby, and refuses a facts file holding anything but facts, or
  # a row of a relation the rules state or derive or do not declare. The
  # rows reach LM::Layout's reader as each row's to_h, so no column is
  # listed here: the declarations of strata/rules/layout.dl are the
  # table's one list of columns, and the extractor writes the facts by
  # them (StrataTable.schema).
  module StrataLayout
    module_function

    def rules(profile_dir) = %w[metadata.dl extracted.dl layout.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl layout.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a table with findings raises Strata::Rejected,
    # which carries them.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    def build(model)
      StrataTable.check_ids_are_facts(model)
      Layout.build(model.program.relations.keys.to_h { [_1.to_s, model.rows(_1).map(&:to_h)] })
    end

    # The header of strata/layout.dl.
    ABOUT = ["The layout table, written by profiles/100/extract from the System 100",
             "release; do not edit. It is the Strata copy of layout.dl for the Strata",
             "trial (docs/strata-trial.md). strata/rules/layout.dl, extracted.dl and",
             "metadata.dl say what must hold of these facts; docs/profile-datalog.md",
             "is the design."].freeze
  end
end
