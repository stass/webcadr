# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"

module LM
  # The misc table, read with the vendored Strata from the facts
  # profiles/100/strata/misc.dl, which profiles/100/extract writes from the
  # release, and the documents it cites (docs/profile-datalog.md is the
  # design). strata/rules/misc.dl checks them, with metadata.dl and
  # extracted.dl: the aliases and conflict marks and one argument count
  # per number. A table with findings raises Strata::Rejected, which
  # carries them. The numbers are held to the isa table's misc encoding
  # by LM::DecodeTables, which reads both.
  #
  # The model holds what the generators read: the entries in file order.
  module Misc
    # A DEFMIC form: misc number is instruction, named name, taking
    # arguments and rest_arguments (nil without &REST). conflicts_with
    # names the entries it conflicts with, in file order; an entry with
    # any is unverified. citation is {"file", "line", "sha256"}.
    Entry = Data.define(:number, :name, :instruction, :arguments, :rest_arguments, :lisp_function, :qintcmp,
                        :conflicts_with, :citation) do
      def unverified? = !conflicts_with.empty?
    end
    Model = Data.define(:entries)

    ABOUT = ["The misc table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/misc.dl, extracted.dl and metadata.dl",
             "say what must hold of these facts; docs/profile-datalog.md is the design."].freeze

    module_function

    def rules(profile_dir) =
      %w[metadata.dl extracted.dl misc.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl misc.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a table with findings raises Strata::Rejected,
    # which carries them.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    def build(model)
      StrataTable.check_ids_are_facts(model)
      digests = model.rows(:cited_file).to_h { [_1.file, _1.sha256] }
      lines = model.rows(:cite_line).to_h { [_1.fact, _1] }
      rows = model.rows(:misc_entry).sort_by { lines.fetch(_1.id).line }
      names = rows.to_h { [_1.id, _1.name] }
      rest = model.rows(:misc_rest).to_h { [_1.entry, _1.count] }
      others = model.rows(:conflicts_with).group_by(&:fact)
      Model.new(entries: rows.map do |row|
        cite = lines.fetch(row.id)
        Entry.new(number: row.number, name: row.name, instruction: row.instruction, arguments: row.arguments,
                  rest_arguments: rest[row.id],
                  lisp_function: row.lisp_function == :true, qintcmp: row.qintcmp == :true,
                  conflicts_with: others.fetch(row.id, []).map(&:other).sort_by { lines.fetch(_1).line }.map { names.fetch(_1) },
                  citation: { "file" => cite.file, "line" => cite.line, "sha256" => digests.fetch(cite.file) })
      end)
    end

    private_class_method :build
  end
end
