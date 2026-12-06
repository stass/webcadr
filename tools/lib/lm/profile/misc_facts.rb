# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "facts"

module LM
  module Profile
    # The misc table's section (LM::Profile::Misc.extract) as Strata facts
    # for strata/misc.dl, by the rows of docs/profile-datalog.md section 2
    # ("Extracted tables"); strata/rules/misc.dl declares each relation.
    # Every entry is matched with its whole set of keys, so a key no row
    # covers fails with ExtractError rather than being dropped. An entry's
    # id is its form's line, by which a conflict names the other entry.
    module MiscFacts
      module_function

      def call(sections)
        symbols(sections) => { instructions: section, **nil }
        symbols(section) => { form: "DEFMIC", entries: Array => entries, **nil }
        [Facts::Section.new(comment: "instructions", facts: entries.flat_map { entry_facts(symbols(_1)) })]
      rescue NoMatchingPatternError => e
        raise ExtractError, "misc: a key or value the facts do not map: #{e.message}"
      end

      def entry_facts(entry)
        entry => { number: Integer => number, name: String => name, instruction: String => instruction,
                   arguments: Integer => arguments, rest_arguments: Integer | nil => rest,
                   lisp_function: true | false => lisp_function, qintcmp: true | false => qintcmp,
                   citation: Hash => citation, **conflict }
        id = id(citation.fetch("line"))
        [Facts.fact("misc_entry", id:, number:, name:, instruction:, arguments:,
                                  lisp_function: lisp_function.to_s.to_sym, qintcmp: qintcmp.to_s.to_sym),
         Facts.cite(id, citation), *(rest && [Facts.fact("misc_rest", entry: id, count: rest)]),
         *conflict_facts(id, conflict)]
      end

      def conflict_facts(id, conflict)
        case conflict
        in {} then []
        in { status: "unverified", conflicts_with: Array => others, confirm: String => confirm, **nil }
          [Facts.fact("status", fact: id, status: :unverified), Facts.fact("confirm", fact: id, text: confirm),
           *others.map { conflicts_with(id, symbols(_1)) }]
        end
      end

      # A conflicts_with element names the other entry and its form's line.
      def conflicts_with(id, other)
        other => { name: String, line: Integer => line, **nil }
        Facts.fact("conflicts_with", fact: id, other: id(line))
      end

      def id(line) = Facts.id(:misc, line.to_s)

      def symbols(hash) = hash.transform_keys(&:to_sym)

      private_class_method(*(singleton_methods - %i[call]))
    end
  end
end
