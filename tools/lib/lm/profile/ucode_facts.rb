# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "facts"

module LM
  module Profile
    # The ucode table's sections (LM::Profile::Ucode.extract) as Strata
    # facts for strata/ucode.dl, by the rows of docs/profile-datalog.md
    # section 2 ("Extracted tables"); strata/rules/ucode.dl declares each
    # relation. Every section, entry and sub-object but a citation is
    # matched with its whole set of keys, so a key no row covers fails with
    # ExtractError rather than being dropped; a citation gives its file
    # and line, and the writer the file's digest.
    module UcodeFacts
      module_function

      def call(sections)
        sections.map do |key, section|
          facts = send(:"#{key}_facts", symbols(section))
          Facts::Section.new(comment: key, facts:)
        rescue NoMatchingPatternError => e
          raise ExtractError, "ucode #{key}: a key or value the facts do not map: #{e.message}"
        end
      end

      def version_facts(section)
        section => { microcode: Integer => microcode, citation: Hash => citation, error_table: Integer => error_table,
                     error_table_citation: Hash => table_citation, **marks }
        id = :ucode_version
        [Facts.fact("ucode_version", id:, microcode:, error_table:), cite(id, citation), cite(id, table_citation),
         *unverified(id, marks)]
      end

      def unverified(id, marks)
        case marks
        in {} then []
        in { status: "unverified", confirm: String => confirm, **nil } then marks(id, status: :unverified, confirm:)
        end
      end

      def symbol_file_facts(section)
        section => { file: String => file, base: Integer => base, reader: Hash => reader, base_citation: Hash => base_citation,
                     blocks: Array => blocks, symbols: Integer => count, memories: Hash => memories, **nil }
        id = :ucode_symbol_file
        [Facts.fact("ucode_symbol_file", id:, file:, base:, symbols: count), cite(id, reader), cite(id, base_citation),
         *blocks.each_with_index.map do |block, ordinal|
           block => { header: Integer => header, holds: String => holds, **nil }
           Facts.fact("ucode_symbol_block", header:, holds:, ordinal:)
         end,
         *memories.map { |memory, n| Facts.fact("ucode_memory_count", memory: memory.to_s, count: n) }]
      end

      def a_memory_virtual_address_facts(section)
        section => { value: Integer => value, citation: Hash => citation, constant: String => constant,
                     literal: Integer => literal, constant_citation: Hash => constant_citation,
                     status: "derived" | "unverified" => status, rule: String => rule, confirm: String => confirm, **rest }
        rest => {} | { conflicts_with: [^constant], **nil }
        id = :ucode_a_memory_virtual_address
        constant_source, symbol_source = Facts.id(id, "from0"), Facts.id(id, "from1")
        [Facts.fact("ucode_a_memory_base", id:, value:, constant:, literal:),
         *marks(id, status: status.to_sym, rule:, confirm:),
         Facts.fact("source", id: constant_source, kind: :name, name: constant), cite(constant_source, constant_citation),
         Facts.fact("derived_from", fact: id, source: constant_source),
         Facts.fact("source", id: symbol_source, kind: :name, name: "LOWEST-A-MEM-VIRTUAL-ADDRESS"),
         cite(symbol_source, citation), Facts.fact("derived_from", fact: id, source: symbol_source),
         *(rest.empty? ? [] : [Facts.fact("conflicts_with", fact: id, other: constant_source)])]
      end

      def forwarding_facts(section)
        section => { forward: String => forward, forward_citation: Hash => forward_citation,
                     a_memory_first: Integer => a_memory_first, citation: Hash => citation,
                     m_memory_property: String => m_memory_property, m_memory_citation: Hash => m_memory_citation, **nil }
        id = :ucode_forwarding
        [Facts.fact("ucode_forwarding", id:, forward:, a_memory_first:, m_memory_property:),
         cite(id, forward_citation), cite(id, citation), cite(id, m_memory_citation)]
      end

      def m_memory_variables_facts(section)
        section => { list: String => list, citation: Hash => citation, status: "derived", rule: String => rule,
                     confirm: String => confirm, entries: Array => entries, **nil }
        id = :ucode_m_memory_variables
        source = Facts.id(id, "list")
        [Facts.fact("ucode_m_memory_variables", id:), cite(id, citation),
         *marks(id, status: :derived, rule:, confirm:),
         Facts.fact("source", id: source, kind: :list, name: list), cite(source, citation),
         Facts.fact("derived_from", fact: id, source:),
         *entries.flat_map { variable_facts(_1) }]
      end

      def variable_facts(entry)
        entry => { name: String => name, a_memory: Integer => a_memory, virtual_address: Integer => virtual_address,
                   microcode: Array => microcode, citation: Hash => citation, **nil }
        id = Facts.id(:ucode_variable, name)
        [Facts.fact("ucode_variable", id:, name:, a_memory:, virtual_address:), cite(id, citation),
         *microcode.flat_map do |symbol|
           symbol => { name: String => symbol_name, citation: Hash => symbol_citation, **nil }
           xref = Facts.id(id, symbol_name)
           [Facts.fact("ucode_variable_symbol", id: xref, variable: id, name: symbol_name), cite(xref, symbol_citation)]
         end]
      end

      def other_forwarded_facts(section)
        section => { rule: String => rule, entries: Array => entries, **nil }
        id = :ucode_other_forwarded
        [Facts.fact("ucode_other_forwarded", id:), Facts.fact("rule", fact: id, text: rule),
         *entries.flat_map do |entry|
           entry => { name: String => name, origin: Integer => origin, word: String => word, index: Integer => index,
                      virtual_address: Integer => virtual_address, citation: Hash => citation,
                      word_citation: Hash => word_citation, **nil }
           forwarded = Facts.id(:ucode_forwarded, name)
           [Facts.fact("ucode_forwarded", id: forwarded, name:, origin:, word:, index:, virtual_address:),
            cite(forwarded, citation), cite(forwarded, word_citation)]
         end]
      end

      def symbols_facts(section)
        section => { entries: Array => entries, **nil }
        entries.flat_map do |entry|
          entry => { name: String => name, memory: String => memory, value: Integer => value, uses: Array => uses,
                     citation: Hash => citation, **nil }
          id = Facts.id(:ucode_symbol, memory, name)
          [Facts.fact("ucode_symbol", id:, name:, memory:, value:), cite(id, citation),
           *uses.map { Facts.fact("ucode_symbol_use", symbol: id, use: _1.to_sym) }]
        end
      end

      def continuation_tokens_facts(section)
        section => { entries: Array => entries, **nil }
        entries.flat_map do |entry|
          entry => { name: String => name, label: String => label, offset: Integer => offset, value: Integer => address,
                     contract: String => contract, citation: Hash => citation, **nil }
          id = Facts.id(:ucode_token, name)
          [Facts.fact("ucode_continuation", id:, name:, label:, offset:, address:, contract:), cite(id, citation)]
        end
      end

      def microloads_facts(section)
        section => { key: String => key, lock: String => lock, definitions: String => definitions, entries: Array => entries,
                     **nil }
        [Facts.fact("ucode_microloads", id: :ucode_microloads, key:, lock:, definitions:),
         *entries.flat_map do |entry|
           entry => { name: String => name, contents: String => contents, control_store_sha256: String => sha256,
                      boundary: Hash => boundary, registers: Array => registers, **nil }
           id = Facts.id(:ucode_microload, name)
           [Facts.fact("ucode_microload", id:, name:, contents:, sha256:),
            *microload_symbol(id, :boundary, boundary),
            *registers.flat_map { microload_symbol(id, :register, _1) }]
         end]
      end

      # The boundary's dispatch table or a register of microload, a symbol
      # in its memory; a register lists the values it gives.
      def microload_symbol(microload, role, entry)
        entry => { name: String => name, memory: String => memory, value: Integer => value, citation: Hash => citation,
                   **gives }
        id = Facts.id(microload, name)
        [Facts.fact("ucode_microload_symbol", id:, microload:, role:, name:, memory:, value:), cite(id, citation),
         *register_gives(id, role, gives)]
      end

      def register_gives(id, role, gives)
        case [role, gives]
        in [:boundary, {}] then []
        in [:register, { gives: Array => values, **nil }] then values.map { Facts.fact("ucode_register_gives", register: id, value: _1) }
        end
      end

      def microinstruction_fields_facts(section)
        section => { fields: Array => fields, top_bits: Array => top_bits, dispatch_class: Integer => code, **nil }
        [*fields.map do |field|
          field => { name: String => name, low: Integer => low, high: Integer => high, **nil }
          Facts.fact("ucode_field", name:, low:, high:)
        end,
         *top_bits.map do |top|
           top => { field: String => field, bit: Integer => bit, **nil }
           Facts.fact("ucode_top_bit", field:, bit:)
         end,
         Facts.fact("ucode_dispatch_class", code:)]
      end

      def error_table_facts(section)
        section => { list: String => list, citation: Hash => citation, base: Integer => base, writer: Hash => writer,
                     address: String => address, annotations: Array => annotations,
                     annotations_source: { file: String => file, function: String => function, **nil },
                     confirm: String => confirm, entries: Array => entries, **nil }
        id = :ucode_error_table
        [Facts.fact("ucode_error_table", id:, list:, base:, address:), cite(id, citation), cite(id, writer),
         Facts.fact("confirm", fact: id, text: confirm),
         *annotations.map do |annotation|
           annotation => { name: String => name, holds: String => holds, **nil }
           Facts.fact("ucode_annotation", name:, holds:)
         end,
         Facts.fact("ucode_annotations_source", file:, function:),
         *entries.each_with_index.flat_map { |entry, ordinal| error_facts(entry, ordinal) }]
      end

      def error_facts(entry, ordinal)
        entry => { address: Integer => address, name: String => name, kind: "error" | "annotation" => kind,
                   arguments: Array => arguments, citation: Hash => citation, **restart }
        id = Facts.id(:ucode_error, ordinal.to_s)
        [Facts.fact("ucode_error", id:, address:, name:, kind: kind.to_sym, ordinal:), cite(id, citation),
         *arguments.each_with_index.map { |argument, k| Facts.fact("ucode_error_argument", error: id, ordinal: k, value: lisp(argument)) },
         *restart_fact(id, restart)]
      end

      def restart_fact(id, restart)
        case restart
        in {} then []
        in { restart_address: Integer => address, **nil } then [Facts.fact("ucode_restart", error: id, address:)]
        end
      end

      # An error-table argument as the table writes it: a symbol's name,
      # an integer in base 8, 'x for (QUOTE x) and a list in parentheses.
      def lisp(datum)
        case datum
        in String then datum
        in Integer then datum.negative? ? "-#{(-datum).to_s(8)}" : datum.to_s(8)
        in ["QUOTE", quoted] then "'#{lisp(quoted)}"
        in Array then "(#{datum.map { lisp(_1) }.join(" ")})"
        end
      end

      def marks(id, status:, confirm:, rule: nil) =
        [Facts.fact("status", fact: id, status:), *rule&.then { [Facts.fact("rule", fact: id, text: _1)] },
         Facts.fact("confirm", fact: id, text: confirm)]

      # The cite_line of id for a citation with symbol keys, {file:, line:,
      # sha256:}; the writer states the file's digest once.
      def cite(id, citation) = Facts.fact("cite_line", fact: id, file: citation.fetch(:file), line: citation.fetch(:line))

      # A section with every key, at every depth, a symbol, for pattern
      # matching.
      def symbols(value)
        case value
        in Hash then value.to_h { [_1.to_sym, symbols(_2)] }
        in Array then value.map { symbols(_1) }
        else value
        end
      end

      private_class_method(*(singleton_methods - %i[call]))
    end
  end
end
