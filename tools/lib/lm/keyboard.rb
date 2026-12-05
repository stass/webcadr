# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"

module LM
  # The Space Cadet keyboard table, read with the vendored Strata
  # (docs/profile-datalog.md): the facts profiles/100/strata/keyboard.dl and
  # the documents it cites, strata/documents.dl, checked by
  # strata/rules/metadata.dl and strata/rules/keyboard.dl, whose
  # constraints check the citations, the word format, each key's one kind
  # of meaning and the shifting pairs. The keymap generator
  # (tools/gen-keymap) and the table's test read it.
  #
  # Strata reads the files with its own parser and never evaluates their
  # text as Ruby, and refuses a facts file holding anything but facts, or
  # a row of a relation the rules state or derive or do not declare. The
  # rows come as each row's to_h, so no column is listed here: the
  # declarations of strata/rules/keyboard.dl are the table's one list of
  # columns.
  module Keyboard
    PROFILE = File.expand_path("../../../profiles/100", __dir__)

    module_function

    def rules(profile_dir) = %w[metadata.dl keyboard.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl keyboard.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # Every relation of the table, stated or derived, by name, as rows of
    # hashes; a table with findings raises Strata::Rejected, which carries
    # them. A test passes an edited database.
    def load(profile_dir = PROFILE, database: database(profile_dir)) = build(database.check!)

    def build(model)
      StrataTable.check_ids_are_facts(model)
      model.program.relations.keys.to_h { [_1.to_s, model.rows(_1).map(&:to_h)] }
    end
  end
end
