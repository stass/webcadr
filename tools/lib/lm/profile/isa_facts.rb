# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "facts"
require_relative "../isa"

module LM
  module Profile
    # The isa table's record, as LM::Profile::Isa extracts it and
    # profiles/100/extract reads it back from its JSON text (plain values),
    # written as the facts strata/isa.dl by docs/profile-datalog.md section
    # 2's mapping:
    #
    # * every list a relation with an ordinal, and every citation a
    #   cite_line;
    # * cited section headers, derived_from and conflicts_with names and
    #   the branch microcode's loaded_from as named sources, and a cited
    #   opcode value as isa_from_opcode;
    # * a second citation (advance_citation, load_citation) as a fact of
    #   its own, and uncited sub-objects as data of their owner;
    # * the disassembler's clause grammar (conditions, name lists, cases,
    #   indexes, offsets, flags) as relations keyed by the clause.
    #
    # register_7 and long_branch are derived but name no derived_from:
    # each derives from its cited parts. A conflicts_with element is a
    # cited name, such as destination_field's M-INST-DEST; an entry the
    # extractor marks as repeated (a fields or lap_symbols name defined
    # twice) has no mapping and fails (TODO.md). Every key of the record
    # is taken by name; a key no rule below takes fails, so nothing is
    # dropped in silence. strata/rules/isa.dl declares the relations, and
    # the caller passes the columns it declares (StrataTable.schema).
    module IsaFacts
      Facts = Profile::Facts

      # An object of the record read key by key: take returns a key's
      # value and marks it used; done fails on a key nothing took.
      class Record
        def initialize(hash, where)
          raise ExtractError, "isa #{where}: not an object" unless hash.is_a?(Hash)

          @hash, @where, @taken = hash, where, []
        end

        attr_reader :where

        def take(key)
          @taken << key
          @hash.fetch(key) { raise ExtractError, "isa #{@where}: no #{key}" }
        end

        def take_optional(key)
          @taken << key
          @hash[key]
        end

        # A flag is written only when true, so a present flag must be true.
        def take_true(key)
          value = take_optional(key)
          raise ExtractError, "isa #{@where}: #{key} is #{value.inspect}, not true or absent" unless [true, nil].include?(value)

          value == true
        end

        def peek(key) = @hash.fetch(key) { raise ExtractError, "isa #{@where}: no #{key}" }
        def string?(key) = @hash[key].is_a?(String)
        def key?(key) = @hash.key?(key)

        def done
          left = @hash.keys - @taken
          raise ExtractError, "isa #{@where}: no rule takes #{left.map(&:inspect).join(', ')}" unless left.empty?
        end
      end

      SOURCE_KINDS = %w[name list block dispatch label variable form].freeze
      # The release name QB2's conditions give their sub-opcode under.
      SUB_OPCODE = "M-INST-SUB-OPCODE"
      SECTIONS = %w[instruction fields destination_field disassembler_fields opcodes registers branches microcode_tests
                    instruction_length lap_symbols branch_conditions sign_extensions branch_displacement misc_encoding
                    required_destinations operations address_modes register_7 extended_address long_branch].freeze

      Archive = Data.define(:name, :sha256)

      module_function

      # The text of strata/isa.dl for document, the record as plain values,
      # with the columns schema gives, under the header about, in the
      # language syntax names (Facts.write).
      def write(document, schema:, about:, syntax:)
        table = Record.new(document, "table")
        name = table.take("table")
        raise ExtractError, "isa: the table is #{name.inspect}" unless name == "isa"

        archive = Record.new(table.take("archive"), "archive")
        archive = Archive.new(name: archive.take("name"), sha256: archive.take("sha256")).tap { archive.done }
        sections = SECTIONS.map do |section|
          value = Record.new(table.take(section), section)
          Facts::Section.new(comment: section, facts: section(section, value).tap { value.done })
        end
        table.done
        Facts.write(table: "isa", archive:, files: files(document), sections:, schema:, about:, syntax:)
      end

      def section(name, value) = LM::Isa::DISPATCHES.include?(name) ? dispatch(name, value) : send(name, value)

      # Every release file a citation names, with its digest.
      def files(json)
        found = []
        walk = lambda do |value|
          case value
          in Hash if value.keys.sort == %w[file line sha256] then found << value.values_at("file", "sha256")
          in Hash then value.each_value(&walk)
          in Array then value.each(&walk)
          else nil
          end
        end
        walk.(json)
        found.uniq.group_by(&:first).to_h do |file, pairs|
          raise ExtractError, "isa: #{file} has two digests" unless pairs.size == 1

          pairs.first
        end
      end

      def fact(relation, **values) = Facts.fact(relation, **values)
      def part(owner, key, part) = fact("isa_part", owner:, key: key.to_sym, part:)

      # The cite_line fact of id for a citation, which holds exactly a file,
      # a line and the file's digest.
      def citation(id, citation, where)
        unless citation.is_a?(Hash) && citation.keys.sort == %w[file line sha256]
          raise ExtractError, "isa #{where}: a citation is not a file, line and sha256"
        end

        Facts.cite(id, citation)
      end

      def cite(id, record, key = "citation") = citation(id, record.take(key), record.where)

      # A record of a list: read, mapped by block to its facts, and checked
      # for keys nothing took.
      def each_record(list, where)
        list.each_with_index.flat_map do |hash, k|
          record = Record.new(hash, "#{where}[#{k}]")
          yield(record, k).tap { record.done }
        end
      end

      # source(id, kind, name) with its citation, from a record holding one
      # key of SOURCE_KINDS with a string and a citation; the first such key
      # in SOURCE_KINDS' order is the kind.
      def source(id, record)
        kind = SOURCE_KINDS.find { record.string?(_1) } or raise ExtractError, "isa #{record.where}: names no source"
        [fact("source", id:, kind: kind.to_sym, name: record.take(kind)), cite(id, record)]
      end

      # A record's marks: status, rule, confirm, each derived_from element,
      # a named source or a cited opcode value, and each conflicts_with
      # element, a named source (section 2's rows). A derived record that
      # names no derived_from derives from parts, its cited sub-objects.
      def marks(id, record, parts: [])
        elements = record.take_optional("derived_from")
        from = elements ? derived_from(id, elements) : []
        texts = %w[rule confirm].filter_map { |key| record.take_optional(key)&.then { fact(key, fact: id, text: _1) } }
        status = record.take_optional("status")
        # strata/rules/isa.dl's derived_parts requires these rows of a derived record.
        implied = status == "derived" && elements.nil? ? parts.map { fact("derived_from", fact: id, source: _1) } : []
        conflicts = conflicts(id, record.take_optional("conflicts_with").to_a)
        [*(status ? [fact("status", fact: id, status: status.to_sym)] : []), *texts, *from, *implied, *conflicts]
      end

      # Element k of id's conflicts_with list, a cited name: the named
      # source id_conflict<k>, which id conflicts with.
      def conflicts(id, elements)
        each_record(elements, "#{id}.conflicts_with") do |element, k|
          other = Facts.id(id, "conflict#{k}")
          [*source(other, element), fact("conflicts_with", fact: id, other:)]
        end
      end

      def derived_from(id, elements)
        each_record(elements, "#{id}.derived_from") do |element, k|
          from = Facts.id(id, "from#{k}")
          facts = if element.key?("opcode")
                    [fact("isa_from_opcode", id: from, opcode: element.take("opcode")), cite(from, element)]
                  else
                    source(from, element) + test_annotation(from, element)
                  end
          [*facts, fact("derived_from", fact: id, source: from)]
        end
      end

      # isa's further keys of a derived_from element: the bit of a variable
      # tested and the amount added when it is set.
      def test_annotation(source, element)
        return [] unless element.key?("tested")

        [fact("isa_source_test", source:, tested: element.take("tested"), mask: element.take("mask"),
                                 added: element.take("added"))]
      end

      # The uncited header keys of a section (form, register, function).
      def header(section, record, *keys) =
        keys.map { fact("isa_header", section: section.to_sym, key: _1.to_sym, name: record.take(_1)) }

      def instruction(record)
        [fact("isa_instruction", id: :isa_instruction, bits: record.take("bits")), *marks(:isa_instruction, record)]
      end

      def fields(record)
        header(:fields, record, "form", "register") +
          each_record(record.take("entries"), "fields") do |entry, k|
            id = Facts.id(:isa_field, entry.peek("name"))
            [fact("isa_field", id:, ordinal: k, name: entry.take("name"), position: entry.take("position"),
                               size: entry.take("size")), cite(id, entry)]
          end
      end

      def destination_field(record)
        id = :isa_destination_field
        [fact("isa_destination_field", id:, **%w[name value position size].to_h { [_1.to_sym, record.take(_1)] }),
         cite(id, record), *marks(id, record)]
      end

      def disassembler_fields(record)
        header(:disassembler_fields, record, "form") +
          each_record(record.take("entries"), "disassembler_fields") do |entry, k|
            id = Facts.id(:isa_ldb, k.to_s)
            [fact("isa_ldb", id:, ordinal: k, **%w[function variable word position size].to_h { [_1.to_sym, entry.take(_1)] }),
             cite(id, entry)]
          end
      end

      # A dispatch section headed by its dispatch table: one entry per value
      # of its field, each listing the labels the microcode dispatches to.
      def dispatch(name, record)
        section = :"isa_#{name}"
        [*source(section, record), fact("isa_dispatch_field", section:, field: record.take("field")),
         *each_record(record.take("entries"), name) do |entry, _|
           id = Facts.id(section, entry.take("value").to_s)
           [fact("isa_dispatch", id:, section:, value: entry.take("value")), cite(id, entry),
            *labels(id, entry.take("entry")), *marks(id, entry)]
         end]
      end

      def labels(owner, list) = list.each_with_index.map { fact("isa_entry", owner:, ordinal: _2, label: _1) }

      def microcode_tests(record)
        blocks = record.take("blocks").each_with_index.map { fact("isa_test_block", ordinal: _2, label: _1) }
        blocks + each_record(record.take("entries"), "microcode_tests") do |entry, k|
          id = Facts.id(:isa_test, k.to_s)
          [fact("isa_test", id:, ordinal: k, label: entry.take("label"), instruction: entry.take("instruction")),
           *entry.take("operands").each_with_index.flat_map { operand(id, _1, _2) }, cite(id, entry)]
        end
      end

      # An operand of a microinstruction: a bit field, a register or label, a
      # constant, or a constant computed by a form from named arguments.
      def operand(test, value, ordinal)
        if value.is_a?(String) then return [fact("isa_operand_name", test:, ordinal:, name: value)] end

        record = Record.new(value, "#{test}.operands[#{ordinal}]")
        constant = record.take_optional("constant")
        facts = case constant
                when nil then [fact("isa_operand_bits", test:, ordinal:, position: record.take("position"),
                                                        size: record.take("size"))]
                when Integer then [fact("isa_operand_constant", test:, ordinal:, value: constant)]
                else
                  form = Record.new(constant, "#{record.where}.constant")
                  [fact("isa_operand_form", test:, ordinal:, form: form.take("form")),
                   *form.take("args").each_with_index.map { fact("isa_operand_arg", test:, ordinal:, arg: _2, name: _1) }]
                    .tap { form.done }
                end
        facts.tap { record.done }
      end

      # A condition list under owner: each a variable, a test and the keys the
      # test has.
      def whens(owner, list)
        each_record(list, "#{owner}.when") { |condition, k| condition_facts(owner, k, condition) }
      end

      def condition_facts(owner, ordinal, record)
        facts = [fact("isa_when", owner:, ordinal:, variable: record.take("variable"), test: record.take("test"))]
        record.take_optional("value")&.then { facts << fact("isa_when_value", owner:, ordinal:, value: _1) }
        record.take_optional("values")&.each_with_index { facts << fact("isa_when_values", owner:, ordinal:, element: _2, value: _1) }
        record.take_optional("word")&.then { facts << fact("isa_when_word", owner:, ordinal:, word: _1) }
        if record.key?("position")
          facts << fact("isa_when_bits", owner:, ordinal:, position: record.take("position"), size: record.take("size"))
        end
        record.take_optional("from")&.then { facts << fact("isa_when_from", owner:, ordinal:, start: _1) }
        facts
      end

      def instruction_length(record)
        header(:instruction_length, record, "function") +
          each_record(record.take("entries"), "instruction_length") do |entry, k|
            id = Facts.id(:isa_length, k.to_s)
            [fact("isa_length", id:, ordinal: k, halfwords: entry.take("halfwords")), *whens(id, entry.take("when")),
             cite(id, entry)]
          end
      end

      def lap_symbols(record)
        header(:lap_symbols, record, "form") +
          each_record(record.take("entries"), "lap_symbols") do |entry, k|
            id = Facts.id(:isa_lap, k.to_s)
            fields = entry.take("fields").each_with_index.map do |(field, value), ordinal|
              fact("isa_lap_field", symbol: id, ordinal:, field:, value:)
            end
            [fact("isa_lap_symbol", id:, ordinal: k, name: entry.take("name"), value: entry.take("value")), *fields,
             cite(id, entry)]
          end
      end

      # QB2's conditions; the key that names the sub-opcode field is a release
      # name, so it is a column, not a key.
      def branch_conditions(record)
        header(:branch_conditions, record, "function") +
          each_record(record.take("entries"), "branch_conditions") do |entry, k|
            id = Facts.id(:isa_condition, k.to_s)
            row = fact("isa_branch_condition", id:, ordinal: k,
                                               **%w[condition state pop value].to_h { [_1.to_sym, entry.take(_1)] })
            citation = cite(id, entry)
            field = fact("isa_condition_field", condition: id, field: SUB_OPCODE, value: entry.take(SUB_OPCODE))
            [row, field, citation]
          end
      end

      def sign_extensions(record)
        header(:sign_extensions, record, "function") +
          each_record(record.take("entries"), "sign_extensions") do |entry, k|
            id = Facts.id(:isa_sign, k.to_s)
            [fact("isa_sign_extension", id:, ordinal: k,
                                        **%w[variable test threshold or_mask].to_h { [_1.to_sym, entry.take(_1)] }),
             cite(id, entry)]
          end
      end

      def branch_displacement(record)
        id = :isa_branch_displacement
        micro = Record.new(record.take("microcode"), "branch_displacement.microcode")
        micro_id = Facts.id(id, "microcode")
        load = Facts.id(micro_id, "load")
        micro_facts = [
          fact("isa_branch_microcode", id: micro_id,
                                       **%w[negative_from displacement_bit label register bit].to_h { [_1.to_sym, micro.take(_1)] }),
          cite(micro_id, micro), part(id, :microcode, micro_id),
          fact("source", id: load, kind: :name, name: micro.take("loaded_from")), cite(load, micro, "load_citation"),
          part(micro_id, :load, load)
        ].tap { micro.done }
        disasm = Record.new(record.take("disassembler"), "branch_displacement.disassembler")
        disasm_id = Facts.id(id, "disassembler")
        disasm_facts = [
          fact("isa_branch_disassembler", id: disasm_id,
                                          **%w[negative_from variable test threshold or_mask].to_h { [_1.to_sym, disasm.take(_1)] }),
          cite(disasm_id, disasm), part(id, :disassembler, disasm_id)
        ].tap { disasm.done }
        [fact("isa_branch_displacement", id:, field: record.take("field")), *micro_facts, *disasm_facts,
         *marks(id, record, parts: [micro_id, disasm_id])]
      end

      def misc_encoding(record)
        id = :isa_misc_encoding
        [fact("isa_misc_encoding", id:, **%w[misc misc1 extension].to_h { [_1.to_sym, record.take(_1)] }), *marks(id, record)]
      end

      def required_destinations(record)
        section = :isa_required_destinations
        source(section, record) + each_record(record.take("entries"), "required_destinations") do |entry, k|
          id = Facts.id(:isa_required, k.to_s)
          [fact("isa_required", id:, ordinal: k, instruction: entry.take("instruction")),
           *entry.take("destinations").each_with_index.map { fact("isa_required_destination", required: id, ordinal: _2, name: _1) },
           *entry.take("codes").each_with_index.map { fact("isa_required_code", required: id, ordinal: _2, code: _1) },
           cite(id, entry), *marks(id, entry)]
        end
      end

      def operations(record)
        opcode = Record.new(record.take("opcode"), "operations.opcode")
        narrow, wide = %w[narrow wide].map do |key|
          Record.new(opcode.take(key), "operations.opcode.#{key}").then { |bits| [bits.take("position"), bits.take("size")].tap { bits.done } }
        end
        opcode_facts = [fact("isa_operations_opcode", id: :isa_operations_opcode, variable: opcode.take("variable"),
                                                      narrow_position: narrow[0], narrow_size: narrow[1],
                                                      wide_position: wide[0], wide_size: wide[1], below: opcode.take("below")),
                        cite(:isa_operations_opcode, opcode)].tap { opcode.done }
        header(:operations, record, "function") + opcode_facts +
          each_record(record.take("entries"), "operations") do |entry, k|
            id = Facts.id(:isa_op, k.to_s)
            [fact("isa_operation", id:, ordinal: k), *clause(id, entry)]
          end
      end

      # A clause of DISASSEMBLE-INSTRUCTION or of its cases: conditions, the
      # name lists it indexes, flags, the variables it sets, its cases, its
      # computed index, its name and offset, as it has them.
      def clause(id, record)
        names = record.take_optional("names").to_a.each_with_index.flat_map do |hash, j|
          names_id = Facts.id(id, "names#{j}")
          names_record = Record.new(hash, names_id)
          names_facts(id, names_id, j, names_record).tap { names_record.done }
        end
        cases = each_record(record.take_optional("cases").to_a, "#{id}.cases") do |entry, j|
          case_id = Facts.id(id, "cases#{j}")
          [fact("isa_case", id: case_id, operation: id, ordinal: j), *clause(case_id, entry)]
        end
        [*whens(id, record.take("when")), *names,
         *(record.take_true("address") ? [fact("isa_address", owner: id)] : []),
         *record.take_optional("sets").to_a.each_with_index.map { fact("isa_sets", owner: id, ordinal: _2, variable: _1) },
         *cases, *index(id, record.take_optional("index")),
         *(record.take_true("undefined") ? [fact("isa_undefined", owner: id)] : []),
         *record.take_optional("name")&.then { [fact("isa_case_name", clause: id, name: _1)] },
         *record.take_optional("offset")&.then { offset(id, _1) },
         cite(id, record), *marks(id, record)]
      end

      def names_facts(owner, id, ordinal, record)
        index = record.take("index")
        variable, bits = if index.is_a?(String) then [index, []]
                         else
                           field = Record.new(index, "#{id}.index")
                           [field.take("variable"),
                            [fact("isa_names_bits", names: id, position: field.take("position"), size: field.take("size"))]]
                             .tap { field.done }
                         end
        [fact("isa_names", id:, owner:, ordinal:, variable:), *bits,
         *record.take("names").each_with_index.map { fact("isa_name", names: id, ordinal: _2, name: _1) }, cite(id, record)]
      end

      def offset(owner, hash)
        record = Record.new(hash, "#{owner}.offset")
        [fact("isa_offset", owner:, variable: record.take("variable"), minus: record.take("minus"))].tap { record.done }
      end

      # A clause's computed index: a field of a variable plus add, taken when
      # its one condition holds.
      def index(owner, hash)
        return [] if hash.nil?

        record = Record.new(hash, "#{owner}.index")
        id = Facts.id(owner, "index")
        field = Record.new(record.take("field"), "#{id}.field")
        row = fact("isa_index", id:, owner:, variable: field.take("variable"), position: field.take("position"),
                                size: field.take("size"), add: record.take("add")).tap { field.done }
        condition = Record.new(record.take("when"), "#{id}.when")
        [row, *condition_facts(id, 0, condition).tap { condition.done }, cite(id, record)].tap { record.done }
      end

      def address_modes(record)
        mask = Record.new(record.take("mask"), "address_modes.mask")
        mask_id = :isa_address_modes_mask
        mask_facts = [fact("isa_address_mask", id: mask_id, mask: mask.take("mask")), *whens(mask_id, mask.take("when")),
                      cite(mask_id, mask)].tap { mask.done }
        header(:address_modes, record, "function") + mask_facts +
          %w[one_word extended].flat_map do |list|
            each_record(record.take(list), list) do |mode, k|
              id = Facts.id(:isa, list, k.to_s)
              [fact("isa_address_mode", id:, list: list.to_sym, ordinal: k, **ranges(mode)),
               *mode.take_optional("name")&.then { [fact("isa_address_mode_name", mode: id, name: _1)] },
               *(mode.take_true("undefined") ? [fact("isa_undefined", owner: id)] : []), cite(id, mode)]
            end
          end
      end

      def ranges(mode)
        pairs = { "registers" => %w[from to], "offsets" => %w[from to], "index" => %w[of minus] }
        pairs.each_with_object({}) do |(key, names), out|
          sub = Record.new(mode.take(key), "#{mode.where}.#{key}")
          names.each { out[:"#{key}_#{_1}"] = _1 == "of" ? sub.take(_1).to_sym : sub.take(_1) }
          sub.done
        end
      end

      def register_7(record)
        id = :isa_register_7
        handler = Record.new(record.take("handler"), "register_7.handler")
        handler_id = Facts.id(id, "handler")
        handler_facts = [fact("isa_handler", id: handler_id), *labels(handler_id, handler.take("entry")),
                         cite(handler_id, handler), part(id, :handler, handler_id)].tap { handler.done }
        bounds = %w[microcode disassembler].flat_map do |key|
          sub = Record.new(record.take(key), "register_7.#{key}")
          bounds_id = Facts.id(id, key)
          [fact("isa_bounds", id: bounds_id, **%w[pop mapped_from undefined_from].to_h { [_1.to_sym, sub.take(_1)] }),
           *sub.take_optional("register")&.then { [fact("isa_bounds_register", bounds: bounds_id, register: _1)] },
           *sub.take("citations").map { citation(bounds_id, _1, sub.where) }, part(id, key, bounds_id)].tap { sub.done }
        end
        parts = [handler_id, Facts.id(id, "microcode"), Facts.id(id, "disassembler")]
        [fact("isa_register_7", id:, register: record.take("register")), *handler_facts, *bounds,
         *marks(id, record, parts:)]
      end

      # The second citation of a record's pc_advance: a fact of its own.
      def advance(owner, record)
        return [] unless record.key?("advance_citation")

        id = Facts.id(owner, "advance")
        [fact("isa_advance", id:, owner:), cite(id, record, "advance_citation")]
      end

      def extended_address(record)
        id = :isa_extended_address
        register = Record.new(record.take("register"), "extended_address.register")
        position, size = [register.take("position"), register.take("size")].tap { register.done }
        offsets = each_record(record.take("offset"), "extended_address.offset") do |field, k|
          [fact("isa_offset_field", address: id, ordinal: k,
                                    **%w[position size offset_position].to_h { [_1.to_sym, field.take(_1)] })]
        end
        [fact("isa_extended_address", id:, register_position: position, register_size: size,
                                      offset_bits: record.take("offset_bits"), pc_advance: record.take("pc_advance"),
                                      rule: record.take("rule")),
         *whens(id, record.take("when")), *offsets, *advance(id, record), cite(id, record)]
      end

      def long_branch(record)
        id = :isa_long_branch
        sub = lambda do |key, relation, columns|
          part_id = Facts.id(id, key)
          value = Record.new(record.take(key), "long_branch.#{key}")
          [fact(relation, id: part_id, **columns.to_h { [_1.to_sym, value.take(_1)] }), *advance(part_id, value),
           cite(part_id, value), part(id, key, part_id)].tap { value.done }
        end
        length_id = Facts.id(id, "instruction_length")
        parts = %w[displacement second_word short_target long_target instruction_length microcode].map { Facts.id(id, _1) }
        [fact("isa_long_branch", id:),
         *sub.("displacement", "isa_long_displacement", %w[value sign_extended]),
         *sub.("second_word", "isa_second_word", %w[bits negative_from]),
         *sub.("short_target", "isa_target", %w[pc_advance addend]),
         *sub.("long_target", "isa_target", %w[pc_advance addend]),
         fact("isa_citations", id: length_id),
         *record.take("instruction_length").map { citation(length_id, _1, "long_branch.instruction_length") },
         part(id, :instruction_length, length_id),
         *sub.("microcode", "isa_long_microcode", %w[label register constant shift long_from]),
         *marks(id, record, parts:)]
      end
    end
  end
end
