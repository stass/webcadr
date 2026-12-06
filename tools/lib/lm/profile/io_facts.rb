# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "facts"

module LM
  module Profile
    # The io table's sections (LM::Profile::Io.extract) as Strata facts
    # for strata/io.dl, by the rows of docs/profile-datalog.md section 2
    # ("Extracted tables"); strata/rules/io.dl declares each relation.
    # Every section, entry and sub-object but a citation is matched with
    # its whole set of keys, so a key no row covers fails with
    # ExtractError rather than being dropped; a citation gives its file
    # and line, and the writer the file's digest.
    module IoFacts
      module_function

      def call(sections)
        sections.map do |key, section|
          facts = send(:"#{key}_facts", symbols(section))
          Facts::Section.new(comment: key, facts:)
        rescue NoMatchingPatternError => e
          raise ExtractError, "io #{key}: a key or value the facts do not map: #{e.message}"
        end
      end

      def assigns_facts(section)
        section => { form: String => form, entries: Array => entries, **nil }
        [Facts.fact("io_assigns", id: :io_assigns, form:),
         *entries.flat_map do |entry|
           symbols(entry) => { name: String => name, value: Integer => value, citations: Array => citations, **nil }
           id = Facts.id(:io_assign, name)
           [Facts.fact("io_assign", id:, name:, value:), *citations.map { cite(id, _1) }]
         end]
      end

      def windows_facts(section)
        section => { status: "derived", xbus_io: Hash => xbus_io, unibus: Hash => unibus, rule: String => rule,
                     derived_from: Array => sources, lisp: Array => lisp, confirm: String => confirm, **nil }
        id = :io_windows
        [Facts.fact("io_windows", id:), *marks(id, status: :derived, rule:, confirm:),
         *sources.each_with_index.flat_map { |source, k| named_source(id, symbols(source), k) },
         *{ xbus_io:, unibus: }.flat_map { |name, window| window_facts(name, symbols(window)) },
         *lisp.flat_map { lisp_window_facts(symbols(_1)) }]
      end

      def window_facts(window, entry)
        entry => { first: Integer => first, limit: Integer => limit, alias_bit: Integer => alias_bit, **rest }
        rest => {} | { byte_address: String }
        [Facts.fact("io_window", window:, first:, limit:, alias_bit:),
         *rest[:byte_address]&.then { [Facts.fact("io_window_byte_address", window:, rule: _1)] }]
      end

      def lisp_window_facts(entry)
        case entry
        in { name: String => name, status: "unverified", address: Integer => address, offset: Integer => offset,
             confirm: String => confirm, byte: { position: Integer => position, size: Integer => size, **nil },
             citation: Hash => citation, **nil }
          id = Facts.id(:io_lisp, name)
          [Facts.fact("io_lisp_window", id:, name:, address:, offset:, position:, size:), cite(id, citation),
           *marks(id, status: :unverified, confirm:)]
        in { name: String => name, first: Integer => first, byte_address_shift: Integer => shift, citation: Hash => citation,
             **nil }
          id = Facts.id(:io_lisp, name)
          [Facts.fact("io_lisp_byte_window", id:, name:, first:, shift:), cite(id, citation)]
        end
      end

      def devices_facts(section)
        section => { status: "derived", rule: String => rule, derived_from: ["assigns", "windows"],
                     confirm: String => confirm, entries: Array => entries, **nil }
        id = :io_devices
        [Facts.fact("io_devices", id:), *marks(id, status: :derived, rule:, confirm:),
         Facts.fact("derived_from", fact: id, source: :io_assigns), Facts.fact("derived_from", fact: id, source: :io_windows),
         *entries.flat_map { device_facts(symbols(_1)) }]
      end

      def device_facts(entry)
        entry => { name: String => name, device: String => device, address: Integer => address,
                   window: "xbus_io" | "unibus" => window, citations: Array => citations, **placement }
        id = Facts.id(:io_device, name)
        [Facts.fact("io_device", id:, name:, device:, address:, window: window.to_sym),
         *citations.map { cite(id, _1) }, placement_fact(id, placement)]
      end

      def placement_fact(id, placement)
        case placement
        in { offset: Integer => offset, **nil } then Facts.fact("io_device_offset", device: id, offset:)
        in { unibus_address: Integer => unibus_address, **nil }
          Facts.fact("io_device_unibus", device: id, unibus_address:)
        end
      end

      def channel_words_facts(section) = enumeration_facts(:io_channel_words, section)
      def chaos_buffer_leader_facts(section) = enumeration_facts(:io_chaos_buffer_leader, section)
      def channel_csr_bits_facts(section) = values_facts(:io_channel_csr_bits, section)
      def chaos_hardware_facts(section) = values_facts(:io_chaos_hardware, section)

      # A list numbered by ASSIGN-VALUES: its header, its assignment and
      # its entries.
      def enumeration_facts(list, section)
        section => { list: String => name, citation: Hash => citation, entries: Array => entries,
                     assignment: { shift: Integer => shift, init: Integer => init, delta: Integer => delta,
                                   citation: Hash => assigned }, **nil }
        assignment = Facts.id(list, "assignment")
        [*list_source(list, name, citation),
         Facts.fact("io_assign_values", id: assignment, list:, shift:, init:, delta:), cite(assignment, assigned),
         *entries.flat_map do |entry|
           symbols(entry) => { name: String => name, code: Integer => code, value: Integer => value,
                               citation: Hash => citation, **nil }
           id = Facts.id(:io_code, name)
           [Facts.fact("io_enumerated", id:, list:, name:, code:, value:), cite(id, citation)]
         end]
      end

      # A list of values, a %% name with its byte field.
      def values_facts(list, section)
        section => { list: String => name, citation: Hash => citation, entries: Array => entries, **nil }
        [*list_source(list, name, citation),
         *entries.each_with_index.flat_map do |entry, ordinal|
           symbols(entry) => { name: String => name, value: Integer => value, citation: Hash => citation, **field }
           field => {} | { position: Integer, size: Integer }
           id = Facts.id(:io_value, name)
           [Facts.fact("io_named_value", id:, list:, name:, value:, ordinal:), cite(id, citation),
            *(field.empty? ? [] : [Facts.fact("io_byte_field", constant: id, **field)])]
         end]
      end

      def keyboard_channel_facts(section)
        section => { function: String => function, channel: Integer => channel,
                     list_head: { word: String => word, citation: Hash => head_citation }, entries: Array => entries,
                     **nil }
        [Facts.fact("io_keyboard_channel", function:, channel:),
         Facts.fact("io_list_head", id: :io_keyboard_channel_list_head, word:),
         cite(:io_keyboard_channel_list_head, head_citation),
         *entries.each_with_index.flat_map do |entry, ordinal|
           entry => { word: String => word, field: String => field, citation: Hash => citation, **stored }
           id = Facts.id(:io_keyboard_channel_entries, ordinal.to_s)
           [Facts.fact("io_channel_store", id:, word:, field:, ordinal:), cite(id, citation), stored_fact(id, stored)]
         end]
      end

      def stored_fact(id, stored)
        case stored
        in { value: Integer => value, **nil } then Facts.fact("io_channel_value", store: id, value:)
        in { unibus_address: Integer => unibus_address, **nil }
          Facts.fact("io_channel_address", store: id, unibus_address:)
        end
      end

      def keyboard_modes_facts(section)
        section => { function: String => function, entries: Array => entries, **nil }
        [Facts.fact("io_keyboard_modes", function:),
         *entries.flat_map do |entry|
           symbols(entry) => { mode: String => mode, unibus_address: Integer => unibus_address, value: Integer => value,
                               citation: Hash => citation, **nil }
           id = Facts.id(:io_mode, mode)
           [Facts.fact("io_mouse_mode", id:, mode:, unibus_address:, value:), cite(id, citation)]
         end]
      end

      def keyboard_fields_facts(section)
        section => { table: String => table, list: String => list, names: Array => names, **nil }
        [Facts.fact("io_keyboard_fields", table:, list:),
         *names.each_with_index.map { |name, ordinal| Facts.fact("io_keyboard_field", name:, ordinal:) }]
      end

      def interrupts_facts(section)
        section => { status_register: { name: String => register, citation: Hash => register_citation },
                     status_fields: Array => fields, unibus_vectors: Array => vectors, tv_flag: Hash => tv_flag,
                     tv_calls: Array => calls, disk_request: Hash => disk_request, **nil }
        [Facts.fact("io_status_register", id: :io_interrupts_status_register, name: register),
         cite(:io_interrupts_status_register, register_citation),
         *fields.flat_map do |field|
           symbols(field) => { name: String => name, position: Integer => position, size: Integer => size,
                               citation: Hash => citation, **nil }
           id = Facts.id(:io_status, name)
           [Facts.fact("io_status_field", id:, name:, position:, size:), cite(id, citation)]
         end,
         *vectors.flat_map do |vector|
           symbols(vector) => { vector: Integer => number, handler: String => handler, citation: Hash => citation, **nil }
           id = Facts.id(:io_vector, handler)
           [Facts.fact("io_unibus_vector", id:, vector: number, handler:), cite(id, citation)]
         end,
         *{ tv_flag:, disk_request: }.flat_map { |flag, entry| flag_facts(flag, symbols(entry)) },
         *calls.each_with_index.flat_map do |call, ordinal|
           symbols(call) => { routine: String => routine, citation: Hash => citation, **nil }
           id = Facts.id(:io_interrupts_tv_calls, ordinal.to_s)
           [Facts.fact("io_tv_call", id:, routine:, ordinal:), cite(id, citation)]
         end]
      end

      def flag_facts(flag, entry)
        entry => { position: Integer => position, size: Integer => size, target: String => target,
                   citation: Hash => citation, **nil }
        id = Facts.id(:io_interrupts, flag.to_s)
        [Facts.fact("io_interrupt_flag", id:, flag:, position:, size:, target:), cite(id, citation)]
      end

      def display_facts(section)
        section.flat_map do |quantity, entry|
          id = Facts.id(:io_display, quantity.to_s)
          [Facts.fact("io_display", id:, quantity:), *display_value(id, symbols(entry))]
        end
      end

      def display_value(id, entry)
        case entry
        in { value: Integer => value, flavor: String => flavor, citation: Hash => citation, **nil }
          [Facts.fact("io_display_value", entry: id, value:), Facts.fact("io_display_flavor", entry: id, flavor:),
           cite(id, citation)]
        in { status: "unverified", value: nil, confirm: String => confirm, **nil }
          marks(id, status: :unverified, confirm:)
        end
      end

      # The E12 entries: each derived from bare citations, each the fact
      # F_from<k> of relation io_citation.
      def e12_facts(entries)
        entries.flat_map do |entry|
          entry => { device: String => device, status: "derived" | "unverified" => status, path: String => path, rule: String => rule,
                              derived_from: Array => sources, confirm: String => confirm, **nil }
          id = Facts.id(:io_e12, device)
          [Facts.fact("io_e12", id:, device:, path:), *marks(id, status: status.to_sym, rule:, confirm:),
           *sources.each_with_index.flat_map do |citation, k|
             from = Facts.id(id, "from#{k}")
             [Facts.fact("io_citation", id: from), cite(from, citation),
              Facts.fact("derived_from", fact: id, source: from)]
           end]
        end
      end

      # A list's header: a named source of kind :list.
      def list_source(id, name, citation) = [Facts.fact("source", id:, kind: :list, name:), cite(id, citation)]

      # A derived_from element {name, citations}: a source cited at every
      # line it lists.
      def named_source(id, source, index)
        source => { name: String => name, citations: Array => citations, **nil }
        from = Facts.id(id, "from#{index}")
        [Facts.fact("source", id: from, kind: :name, name:), *citations.map { cite(from, _1) },
         Facts.fact("derived_from", fact: id, source: from)]
      end

      def marks(id, status:, confirm:, rule: nil) =
        [Facts.fact("status", fact: id, status:), *rule&.then { [Facts.fact("rule", fact: id, text: _1)] },
         Facts.fact("confirm", fact: id, text: confirm)]

      # Facts.cite for a citation with symbol keys, {file:, line:, sha256:},
      # as the cite_line of id; the
      # writer states the file's digest once.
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
