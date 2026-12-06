# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "facts"

module LM
  module Profile
    # The layout table's sections (LM::Profile::Layout.extract: Hashes and
    # Arrays of plain values) as the facts of strata/layout.dl, by
    # docs/profile-datalog.md section 2's mapping: every record a relation
    # of the table, every citation a cite_line, every header, derived_from
    # or conflicts_with element and sub-object name a named source, every
    # mark a mark relation, and sub-objects joined to their owner by
    # layout_part. Every key is taken by name; a key no rule below takes
    # fails, so nothing is dropped in silence. strata/rules/layout.dl
    # declares the relations.
    module LayoutFacts
      Facts = Profile::Facts

      # A record read key by key: take returns a key's value and marks it
      # used; done fails on a key nothing took.
      class Record
        def initialize(hash, where)
          raise ExtractError, "layout #{where}: not an object" unless hash.is_a?(Hash)

          @hash, @where, @taken = hash, where, []
        end

        attr_reader :where

        def take(key)
          @taken << key
          @hash.fetch(key) { raise ExtractError, "layout #{@where}: no #{key}" }
        end

        def take_optional(key)
          @taken << key
          @hash[key]
        end

        # A flag: true or false, nothing else.
        def take_flag(key)
          value = take(key)
          raise ExtractError, "layout #{@where}: #{key} is #{value.inspect}, not true or false" unless [true, false].include?(value)

          value
        end

        def key?(key) = @hash.key?(key)
        def string?(key) = @hash[key].is_a?(String)
        def object?(key) = @hash[key].is_a?(Hash)

        def done
          left = @hash.keys - @taken
          raise ExtractError, "layout #{@where}: no rule takes #{left.map(&:inspect).join(', ')}" unless left.empty?
        end
      end

      # The sections this maps, each by the function of its name.
      SECTIONS = %w[constants address_space areas area_layout system_communication scratch_pad region_bits
                    page_hash_fields page_hash_table physical_page_data map_loads address_windows state_registers
                    mouse_registers a_memory_arrays].freeze
      SOURCE_KINDS = %w[name list block dispatch label variable form].freeze
      SETS = %w[wired read_only pdl_buffer list_structured static].freeze
      WIRED_VALUES = %w[map_bits access_code status_code meta_bits representation_type extra_pdl_meta_bit
                        oldspace_meta_bit].freeze

      module_function

      # One section of facts per layout section, in order (the extractor's
      # ORDER, every name one of SECTIONS), each headed by its name.
      def call(sections, order:)
        unknown = order - SECTIONS
        raise ExtractError, "layout: no mapping for #{unknown.join(', ')}" unless unknown.empty?

        table = Record.new(sections, "sections")
        order.map { |name| Facts::Section.new(comment: name, facts: send(name, table.take(name))) }
             .tap { table.done }
      end

      def fact(relation, **values) = Facts.fact(relation, **values)

      # The cite_line fact of id for record's citation under key, which holds
      # exactly a file, a line and the file's digest.
      def cite(id, record, key = "citation")
        citation = record.take(key)
        unless citation.is_a?(Hash) && citation.keys.sort == %w[file line sha256]
          raise ExtractError, "layout #{record.where}: #{key} is not a file, line and sha256"
        end

        Facts.cite(id, citation)
      end

      def part(owner, key, part) = fact("layout_part", owner:, key: key.to_sym, part:)

      # source(id, kind, name) with its citation, from a record holding one
      # key of SOURCE_KINDS with a string and a citation. Only a string names
      # the source: a key of the same name may hold a sub-object (the map
      # reload names its block and has a dispatch part).
      def source(id, record)
        kinds = SOURCE_KINDS.select { record.string?(_1) }
        raise ExtractError, "layout #{record.where}: names #{kinds.size} sources" unless kinds.size == 1

        [fact("source", id:, kind: kinds.first.to_sym, name: record.take(kinds.first)), cite(id, record)]
      end

      # A sub-object {K: "NAME", citation} under key of owner: a source
      # joined to owner.
      def named_part(owner, key, value)
        id = Facts.id(owner, key)
        record = Record.new(value, id)
        [*source(id, record), part(owner, key, id)].tap { record.done }
      end

      # A fact's marks: status, rule and confirm, then each derived_from and
      # conflicts_with element.
      def marks(id, record)
        texts = %w[status rule confirm].filter_map do |key|
          value = record.take_optional(key)
          next if value.nil?

          key == "status" ? fact("status", fact: id, status: value.to_sym) : fact(key, fact: id, text: value)
        end
        sources = record.take_optional("derived_from").to_a.each_with_index.flat_map do |element, k|
          other_fact(id, record, element, "from#{k}") { fact("derived_from", fact: id, source: _1) }
        end
        conflicts = record.take_optional("conflicts_with").to_a.each_with_index.flat_map do |element, k|
          other_fact(id, record, element, "conflict#{k}") { fact("conflicts_with", fact: id, other: _1) }
        end
        [*texts, *sources, *conflicts]
      end

      # The fact an element of id's derived_from or conflicts_with names,
      # and the mark relate makes of its id: a string names a key of record
      # holding a sub-object, whose fact is F_<key> (the map reload's cited
      # parts, a page value's microcode field); a cited name {K: "NAME",
      # citation} is a named source F_<suffix>, with the value it gives
      # when it gives one (the builder's area origin).
      def other_fact(id, record, element, suffix, &relate)
        if element.is_a?(String)
          unless record.object?(element)
            raise ExtractError, "layout #{id}: #{element} is no key of it that holds a sub-object"
          end

          return [relate.(Facts.id(id, element))]
        end

        other = Facts.id(id, suffix)
        named = Record.new(element, other)
        given = named.take_optional("value")&.then { fact("layout_source_value", source: other, value: _1) }
        [*source(other, named), *given, relate.(other)].tap { named.done }
      end

      # A section's entries, each read with its id: the section's and the
      # entry's name.
      def entries(record, id)
        record.take("entries").map do |entry|
          raise ExtractError, "layout #{id}: an entry is not an object with a name" unless entry.is_a?(Hash) && entry["name"].is_a?(String)

          Record.new(entry, Facts.id(id, entry.fetch("name")))
        end
      end

      def constants(value)
        section = Record.new(value, "constants")
        facts = [fact("layout_constants", form: section.take("form")),
                 *entries(section, :layout_constants).flat_map do |e|
                   [fact("layout_constant", id: e.where, name: e.take("name"), value: e.take("value")), cite(e.where, e)]
                     .tap { e.done }
                 end]
        facts.tap { section.done }
      end

      def address_space(value)
        id = :layout_address_space
        space = Record.new(value, id)
        [fact("layout_address_space", id:, **%w[page_size page_bits pointer_bits mapped_bits pages].to_h { [_1.to_sym, space.take(_1)] }),
         *marks(id, space)].tap { space.done }
      end

      def areas(value)
        id = :layout_areas
        section = Record.new(value, id)
        sets = Record.new(section.take("sets"), "areas sets")
        header = [*source(id, section),
                  *%w[last_fixed sizes region_sizes].flat_map { named_part(id, _1, section.take(_1)) },
                  *SETS.flat_map do |set|
                    set_id = Facts.id(id, "sets", set)
                    list = Record.new(sets.take(set), set_id)
                    [*source(set_id, list), fact("layout_area_set", set: set.to_sym, list: set_id)].tap { list.done }
                  end]
        sets.done
        [*header, *entries(section, id).flat_map { area(_1, id) }].tap { section.done }
      end

      def area(entry, list)
        id = entry.where
        [fact("layout_area", id:, list:, number: entry.take("number"), name: entry.take("name")), cite(id, entry),
         *entry.take("pages")&.then { fact("layout_area_pages", area: id, pages: _1) },
         *entry.take("region_size")&.then { fact("layout_area_region_size", area: id, words: _1) },
         *(entry.take_flag("fixed") ? [fact("layout_fixed_area", area: id)] : []),
         *SETS.select { entry.take_flag(_1) }.map { fact("layout_area_in_set", area: id, set: _1.to_sym) }].tap { entry.done }
      end

      def area_layout(value)
        id = :layout_area_layout
        layout = Record.new(value, id)
        places = layout.take("entries").map do |place|
          place = Record.new(place, "area_layout entry")
          fact("layout_area_place", area: Facts.id(:layout_areas, place.take("name")), origin: place.take("origin"),
                                    words: place.take("words")).tap { place.done }
        end
        [fact("layout_area_layout", id:, dynamic_origin: layout.take("dynamic_origin")), *marks(id, layout), *places]
          .tap { layout.done }
      end

      def system_communication(value)
        id = :layout_system_communication
        section = Record.new(value, id)
        assignment_id = Facts.id(id, "assignment")
        assignment = Record.new(section.take("assignment"), assignment_id)
        [*source(id, section),
         fact("layout_assignment", id: assignment_id, **%w[shift init delta].to_h { [_1.to_sym, assignment.take(_1)] }),
         cite(assignment_id, assignment), part(id, :assignment, assignment_id),
         *entries(section, id).flat_map do |e|
           [fact("layout_sys_com_word", id: e.where, list: id, name: e.take("name"), code: e.take("code"),
                                        value: e.take("value")), cite(e.where, e)].tap { e.done }
         end].tap { assignment.done; section.done }
      end

      def scratch_pad(value)
        id = :layout_scratch_pad
        pad = Record.new(value, id)
        lists = %w[pointers parameters temps].flat_map do |key|
          list_id = Facts.id(id, key)
          list = Record.new(pad.take(key), list_id)
          [*source(list_id, list), *marks(list_id, list), part(id, key, list_id),
           *entries(list, list_id).flat_map do |e|
             [fact("layout_scratch_word", id: e.where, list: list_id, name: e.take("name"), index: e.take("index")),
              *e.take_optional("offset")&.then { fact("layout_scratch_offset", word: e.where, offset: _1) },
              cite(e.where, e)].tap { e.done }
           end].tap { list.done }
        end
        [fact("layout_scratch_pad", id:), *marks(id, pad), *lists].tap { pad.done }
      end

      # The byte specifier of an entry that has a position and a size.
      def byte_spec(entry)
        return [] unless entry.key?("position")

        [fact("layout_byte_spec", entry: entry.where, position: entry.take("position"), size: entry.take("size"))]
      end

      def microcode_field(id, value)
        field = Record.new(value, id)
        [fact("layout_microcode_field", id:, name: field.take("name"), position: field.take("position"),
                                        size: field.take("size")), cite(id, field)].tap { field.done }
      end

      def region_bits(value)
        id = :layout_region_bits
        section = Record.new(value, id)
        [*source(id, section),
         *entries(section, id).each_with_index.flat_map do |e, ordinal|
           [fact("layout_region_bit", id: e.where, list: id, ordinal:, name: e.take("name"), value: e.take("value")),
            *byte_spec(e), cite(e.where, e)].tap { e.done }
         end].tap { section.done }
      end

      def page_hash_fields(value)
        id = :layout_page_hash_fields
        section = Record.new(value, id)
        values = entries(section, id).flat_map do |e|
          microcode = e.take_optional("microcode")&.then do |field|
            [*microcode_field(Facts.id(e.where, "microcode"), field), part(e.where, :microcode, Facts.id(e.where, "microcode"))]
          end
          [fact("layout_page_value", id: e.where, list: id, name: e.take("name"), value: e.take("value")), *byte_spec(e),
           cite(e.where, e), *marks(e.where, e), *microcode].tap { e.done }
        end
        only = section.take("microcode_only").each_with_index.flat_map do |field, k|
          field_id = Facts.id(id, "microcode_only#{k}")
          [*microcode_field(field_id, field), fact("layout_microcode_only", list: id, field: field_id)]
        end
        [*source(id, section), *values, *only].tap { section.done }
      end

      # A cited sub-object {value, citation} under key of owner.
      def cited_value(owner, key, value)
        id = Facts.id(owner, key)
        record = Record.new(value, id)
        [fact("layout_value", id:, value: record.take("value")), cite(id, record), part(owner, key, id)].tap { record.done }
      end

      # A cited sub-object {position, size, citation} under key of owner.
      def cited_field(owner, key, value)
        id = Facts.id(owner, key)
        record = Record.new(value, id)
        [fact("layout_field", id:, position: record.take("position"), size: record.take("size")), cite(id, record),
         part(owner, key, id)].tap { record.done }
      end

      def memory_symbol(id, record)
        [fact("layout_memory_symbol", id:, name: record.take("name"), memory: record.take("memory"), value: record.take("value")),
         cite(id, record)]
      end

      def page_hash_table(value)
        id = :layout_page_hash_table
        table = Record.new(value, id)
        registers = table.take("registers").each_with_index.flat_map do |register, ordinal|
          symbol = Facts.id(id, "registers#{ordinal}")
          register = Record.new(register, symbol)
          [*memory_symbol(symbol, register), fact("layout_pht_register", table: id, ordinal:, symbol:)].tap { register.done }
        end
        [fact("layout_page_hash_table", id:, **%w[entry_words cold_load_pages cold_load_entries].to_h { [_1.to_sym, table.take(_1)] }),
         *marks(id, table), *cited_value(id, "probe_stride", table.take("probe_stride")), *page_hash(id, table.take("hash")),
         *lookup_end(id, table.take("end")), *registers].tap { table.done }
      end

      def page_hash(owner, value)
        id = Facts.id(owner, "hash")
        hash = Record.new(value, id)
        bytes = hash.take("byte_fields").each_with_index.flat_map do |field, ordinal|
          byte = Facts.id(id, "byte_fields#{ordinal}")
          field = Record.new(field, byte)
          size = field.take("size")
          size = if size.is_a?(Integer)
                   fact("layout_hash_byte_size", byte:, size:)
                 else
                   less = Record.new(size, "#{byte} size")
                   fact("layout_hash_byte_size_less", byte:, name: less.take("name"), minus: less.take("minus"))
                     .tap { less.done }
                 end
          [fact("layout_hash_byte", id: byte, page_hash: id, ordinal:, position: field.take("position")), size, cite(byte, field)]
            .tap { field.done }
        end
        constants = hash.take("constants").each_with_index.flat_map do |constant, ordinal|
          constant_id = Facts.id(id, "constants#{ordinal}")
          constant = Record.new(constant, constant_id)
          [fact("layout_hash_constant", id: constant_id, page_hash: id, ordinal:, value: constant.take("value")),
           cite(constant_id, constant)].tap { constant.done }
        end
        registers = hash.take("registers").each_with_index.map { |name, ordinal| fact("layout_hash_register", page_hash: id, ordinal:, name:) }
        [*source(id, hash), part(owner, :hash, id), *bytes, *constants, *registers].tap { hash.done }
      end

      def lookup_end(owner, value)
        id = Facts.id(owner, "end")
        ending = Record.new(value, id)
        [fact("layout_lookup_end", id:, ending: ending.take("value"), rule: ending.take("rule")), cite(id, ending),
         part(owner, :end, id), *named_part(id, "delete", ending.take("delete"))].tap { ending.done }
      end

      def physical_page_data(value)
        id = :layout_physical_page_data
        data = Record.new(value, id)
        [fact("layout_physical_page_data", id:, **%w[cold_load_pages cold_load_frames cold_load_memory_words].to_h { [_1.to_sym, data.take(_1)] }),
         *marks(id, data), *cited_field(id, "pht_index", data.take("pht_index")),
         *cited_value(id, "no_entry", data.take("no_entry")), *cited_field(id, "gc_data", data.take("gc_data"))]
          .tap { data.done }
      end

      # map_loads groups the reload and the wired map; it holds no value or
      # mark of its own, so it is no fact.
      def map_loads(value)
        loads = Record.new(value, :layout_map_loads)
        [*map_reload(loads.take("reload")), *wired_map(loads.take("wired"))].tap { loads.done }
      end

      def map_reload(value)
        id = :layout_map_loads_reload
        reload = Record.new(value, id)
        verify_id = Facts.id(id, "verify")
        verify = Record.new(reload.take("verify"), verify_id)
        parts = [*named_part(id, "dispatch", reload.take("dispatch")),
                 *source(verify_id, verify), part(id, :verify, verify_id),
                 *verify.take("halting_map_statuses").map { fact("layout_halting_map_status", verify: verify_id, status: _1) },
                 *%w[word map_bits entry_bits].flat_map do |key|
                   [*microcode_field(Facts.id(id, key), reload.take(key)), part(id, key, Facts.id(id, key))]
                 end]
        verify.done
        [*source(id, reload), fact("layout_map_reload", reload: id), *marks(id, reload),
         *reload.take("swap_statuses").map { fact("layout_swap_status", reload: id, status: _1) }, *parts].tap { reload.done }
      end

      def wired_map(value)
        id = :layout_map_loads_wired
        wired = Record.new(value, id)
        bytes = wired.take("byte_values").map do |byte|
          byte = Record.new(byte, "wired byte value")
          fact("layout_wired_byte_value", wired: id, field: byte.take("field"), value: byte.take("value"),
                                          position: byte.take("position")).tap { byte.done }
        end
        [*source(id, wired),
         fact("layout_wired_map", wired: id, **WIRED_VALUES.to_h { [_1.to_sym, wired.take(_1)] }, rule: wired.take("rule")),
         *bytes, *named_part(id, "wired_size", wired.take("wired_size"))].tap { wired.done }
      end

      def address_windows(value)
        id = :layout_address_windows
        section = Record.new(value, id)
        windows = entries(section, id).flat_map do |e|
          parts = %w[microcode internal].flat_map do |key|
            assign = e.take(key)
            next [] if assign.nil?

            assign_id = Facts.id(e.where, key)
            assign = Record.new(assign, assign_id)
            [fact("layout_assign", id: assign_id, name: assign.take("name"), value: assign.take("value")),
             cite(assign_id, assign), part(e.where, key, assign_id)].tap { assign.done }
          end
          [fact("layout_window", id: e.where, section: id, window: e.take("window").to_sym, name: e.take("name"),
                                 **%w[address literal position size].to_h { [_1.to_sym, e.take(_1)] }),
           cite(e.where, e), *marks(e.where, e), *parts].tap { e.done }
        end
        [fact("layout_address_windows", id:, form: section.take("form")), *marks(id, section), *windows,
         *lowest_direct(id, section.take("lowest_direct"))].tap { section.done }
      end

      # A-LOWEST-DIRECT-VIRTUAL-ADDRESS: a symbol-file symbol whose initial
      # value is the ASSIGN its parameter form names, cited apart.
      def lowest_direct(owner, value)
        id = Facts.id(owner, "lowest_direct")
        lowest = Record.new(value, id)
        initial = Facts.id(id, "initial")
        [*memory_symbol(id, lowest),
         fact("source", id: initial, kind: :name, name: lowest.take("initial_form")), cite(initial, lowest, "initial_citation"),
         fact("layout_lowest_direct", symbol: id, initial: lowest.take("initial"), initial_form: initial)].tap { lowest.done }
      end

      def mouse_registers(value)
        section = Record.new(value, :layout_mouse_registers)
        entries(section, :layout_mouse_registers).flat_map do |e|
          [*memory_symbol(e.where, e), fact("layout_mouse_register", symbol: e.where)].tap { e.done }
        end.tap { section.done }
      end

      def state_registers(value)
        section = Record.new(value, :layout_state_registers)
        entries(section, :layout_state_registers).each_with_index.flat_map do |e, ordinal|
          [*memory_symbol(e.where, e), fact("layout_state_register", ordinal:, symbol: e.where)].tap { e.done }
        end.tap { section.done }
      end

      def a_memory_arrays(value)
        id = :layout_a_memory_arrays
        section = Record.new(value, id)
        [*source(id, section),
         *entries(section, id).flat_map do |e|
           [fact("layout_a_memory_array", id: e.where, list: id, name: e.take("name"), value: e.take("value")),
            cite(e.where, e)].tap { e.done }
         end].tap { section.done }
      end

      private_class_method(*(singleton_methods - %i[call]))
    end
  end
end
