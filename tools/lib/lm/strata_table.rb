# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../../../vendor/strata/lib/strata"
require_relative "error"

module LM
  # What the Strata loaders (docs/profile-datalog.md) share: the check of a model that Strata's rules cannot state, and the
  # columns a facts file is written with, read from the program's
  # declarations so that no Ruby list repeats them.
  module StrataTable
    class Error < LM::Error; end

    # The citation and mark relations, with the documents they cite, that a
    # hand-maintained table's model holds as its metadata
    # (strata/rules/metadata.dl).
    METADATA = %w[archive document release_file commit pin document_note cites_by
                  cite_lines cite_section cite_file cite_bytes status confirm default default_basis safety census
                  discrepancy rule derived_from statement note].freeze

    # The relations an extracted table's model holds as its metadata
    # (strata/rules/metadata.dl and extracted.dl): the archive, the release
    # files it cites with their digests, its citations by line, its named
    # sources, and its marks and conflicts joined by fact id.
    EXTRACTED_METADATA = %w[archive cited_file cite_line source status confirm default safety census discrepancy
                            rule statement note default_basis derived_from conflicts_with].freeze

    # The column type of an integer the facts write in octal: an address,
    # a mask, a byte specifier or another bit pattern, whose interval the
    # rules declare in octal (docs/profile-datalog.md section 2, "Values").
    # It reads back as an Integer.
    Octal = Class.new

    module_function

    # Every row of a relation whose first column is named id is a fact: it
    # has the row fact(name: id, relation:) (docs/profile-datalog.md
    # section 2), so a cited relation a rules file leaves out of fact,
    # which would escape every constraint over fact, fails here.
    def check_ids_are_facts(model)
      model.program.relations.each_value.select { _1.column_names.first == :id }.each do |relation|
        missing = model.rows(relation.name).find { !model.find(:fact, name: _1.id, relation: relation.name) }
        raise Error, "#{relation.name}(id: :#{missing.id}) has no row fact(name: :#{missing.id})" if missing
      end
    end

    # Every relation of program by name, with its columns in declaration
    # order and the type LM::Profile::Facts.write takes for each: an
    # integer column whose interval's upper bound is written in octal is
    # Octal, so the facts print it as Strata's findings do.
    def schema(program) =
      program.relations.to_h { |name, relation| [name.to_s, relation.columns.to_h { [_1.name, type(_1)] }] }

    def type(column)
      case column.root
      in Strata::Interval[base: :oct] then Octal
      in Strata::Interval | :integer then Integer
      in :symbol then Symbol
      in :string then String
      end
    end

    private_class_method :type
  end
end
