# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "sources"
require_relative "strata_table"

module LM
  # The ucode table, read with the vendored Strata from the facts
  # profiles/100/strata/ucode.dl, which profiles/100/extract writes from
  # the release, and the documents it cites (docs/profile-datalog.md is
  # the design). strata/rules/ucode.dl checks them, with metadata.dl and
  # extracted.dl: the versions, the forwarded addresses, the continuation
  # tokens against their labels, the microload records, the error table
  # and the microinstruction fields against the cadr table, for which the
  # program also loads the cadr table's rules and facts. A table with
  # findings raises Strata::Rejected, which carries them.
  #
  # The model holds what the tools read: the named symbols and the
  # microload records. A record's key must be the SHA-256 the lock
  # (profiles/100/sources.lock) records for its contents file, which load
  # checks here because the lock is not a Strata table.
  module Ucode
    # A microcode symbol: name in memory ("I-MEM", "D-MEM", "A-MEM",
    # "M-MEM" or "NUMBER") at value.
    MicrocodeSymbol = Data.define(:name, :memory, :value)
    # A register the boundary record reads, the values (named in
    # docs/reference.md) it gives.
    Register = Data.define(:name, :memory, :value, :gives)
    # A microload record: the partition name, the committed contents file
    # (a path from the repository root), the SHA-256 of the control store,
    # the boundary's dispatch table and the registers.
    Microload = Data.define(:name, :contents, :digest, :boundary, :registers)
    Model = Data.define(:archive, :symbols, :microloads)

    ABOUT = ["The ucode table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/ucode.dl, extracted.dl and metadata.dl",
             "say what must hold of these facts; docs/profile-datalog.md is the design."].freeze

    module_function

    def rules(profile_dir) =
      %w[metadata.dl extracted.dl cadr.dl ucode.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl cadr.dl ucode.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a table with findings raises Strata::Rejected,
    # which carries them, and a record whose key the lock does not record
    # raises LM::Error.
    def load(profile_dir, database: database(profile_dir))
      build(database.check!).tap { check_keys(_1, lock: File.read(File.join(profile_dir, "sources.lock"))) }
    end

    def build(model)
      StrataTable.check_ids_are_facts(model)
      symbols = model.rows(:ucode_microload_symbol).group_by(&:microload)
      gives = model.rows(:ucode_register_gives).group_by(&:register)
      Model.new(archive: model.fetch(:extracted_from).to_h,
                symbols: model.rows(:ucode_symbol).map { MicrocodeSymbol.new(name: _1.name, memory: _1.memory, value: _1.value) }
                              .sort_by { [_1.memory, _1.value, _1.name] },
                microloads: model.rows(:ucode_microload).sort_by(&:name).map do |row|
                  microload(row, symbols: symbols.fetch(row.id, []), gives:)
                end)
    end

    # A record with its boundary and its registers, in name order.
    def microload(row, symbols:, gives:)
      boundary, registers = symbols.partition { _1.role == :boundary }
      Microload.new(name: row.name, contents: row.contents, digest: row.sha256,
                    boundary: boundary.first.then { MicrocodeSymbol.new(name: _1.name, memory: _1.memory, value: _1.value) },
                    registers: registers.sort_by(&:name).map do |r|
                      Register.new(name: r.name, memory: r.memory, value: r.value,
                                   gives: gives.fetch(r.id, []).map(&:value).sort)
                    end)
    end

    def check_keys(model, lock:)
      fixtures = Sources.parse_lock(lock).fixtures.to_h { [_1.path, _1.sha256] }
      model.microloads.each do |record|
        next if fixtures[record.contents] == record.digest

        raise LM::Error, "ucode #{record.name}: key #{record.digest} is not the lock's SHA-256 of #{record.contents}"
      end
    end

    private_class_method :build, :microload, :check_keys
  end
end
