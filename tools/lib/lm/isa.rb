# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"
require_relative "profile/facts"

module LM
  # The macroinstruction table, read with the vendored Strata from the
  # facts profiles/100/strata/isa.dl, which profiles/100/extract writes,
  # and the documents its archive is checked against, strata/documents.dl.
  # strata/rules/metadata.dl, extracted.dl and isa.dl check them: the
  # citations and marks and the table's structure (field widths, dispatch
  # coverage, the misc encoding, the address-mode tiling, the long-branch
  # and extended-address forms). Those files list every check, so the
  # readers take the table as checked; a table with findings raises
  # Strata::Rejected, which carries them. Strata reads the files with its
  # own parser and never evaluates their text as Ruby. The rows reach the
  # reader as each row's to_h, so no column is listed here: the
  # declarations of strata/rules/isa.dl are the table's one list of
  # columns, and the extractor writes the facts by them
  # (StrataTable.schema).
  #
  # The model's table is the table as one nested Hash with String keys,
  # the shape tools/gen-decode-tables (LM::DecodeTables) and
  # tools/gen-catalog (LM::Catalog) read: the readers interpret the
  # disassembler's clause grammar (operations, address_modes) and read the
  # citations the catalog carries as evidence, so the loader rebuilds that
  # grammar rather than a model of each form. It is the record the
  # extractor (LM::Profile::Isa) reads from the release and
  # LM::Profile::IsaFacts writes as the facts, except that a list of bare
  # citations (register_7's `citations`, long_branch's
  # `instruction_length`) is a set, so it comes sorted by file and line.
  # metadata holds the archive, cited-file, citation, source and mark
  # relations (Profile::Facts::METADATA).
  #
  # Callers build a model through load, or build from a model Strata
  # checked with these rules: Model is private and has no public with. Reader stays public for the tests of the loader's own
  # guards, which build tables past the rules. A loaded model is deeply
  # frozen, so no reader changes the table the rules checked.
  module Isa
    Model = Data.define(:table, :metadata) do
      private :with
    end
    private_constant :Model

    # The three dispatch sections, each headed by its dispatch table.
    DISPATCHES = %w[opcodes registers branches].freeze

    # The header of strata/isa.dl.
    ABOUT = ["The isa table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/isa.dl, extracted.dl and metadata.dl",
             "say what must hold of these facts; docs/profile-datalog.md is the design."].freeze

    module_function

    def rules(profile_dir) = %w[metadata.dl extracted.dl isa.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl isa.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a test passes an edited database.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    # The model of a checked Strata model: the reader takes every
    # relation's rows by name, each row as its to_h.
    def build(model)
      StrataTable.check_ids_are_facts(model)
      relations = relations(model)
      Ractor.make_shareable(
        Model.new(table: Reader.new(relations).table,
                  metadata: Profile::Facts::METADATA.keys.to_h { [_1, relations.fetch(_1)] })
      )
    end

    # Every relation's rows of a checked model by name, each row as its
    # to_h: what the reader takes.
    def relations(model) = model.program.relations.keys.to_h { [_1.to_s, model.rows(_1).map(&:to_h)] }

    # Rebuilds the table's Hash from the checked relations. Every lookup
    # is by id or owner; the rules guarantee each row a lookup needs.
    class Reader
      def initialize(relations)
        @relations = relations
        @digests = rows("cited_file").to_h { [_1[:file], _1[:sha256]] }
        @citations = rows("cite_line").group_by { _1[:fact] }
        @sources = by("source", :id)
        @parts = rows("isa_part").to_h { [[_1[:owner], _1[:key]], _1[:part]] }
        @owned = Hash.new { |cache, name| cache[name] = group(name) }
      end

      def table = {
        "table" => "isa", "archive" => one("archive").transform_keys(&:to_s),
        "instruction" => record(:isa_instruction, one("isa_instruction").slice(:bits), cited: false),
        "fields" => header(:fields).merge("entries" => ordered("isa_field").map { cited_row(_1, :name, :position, :size) }),
        "destination_field" => cited_row(one("isa_destination_field"), :name, :value, :position, :size),
        "disassembler_fields" => header(:disassembler_fields).merge(
          "entries" => ordered("isa_ldb").map { cited_row(_1, :function, :variable, :word, :position, :size) }
        ),
        **DISPATCHES.to_h { [_1, dispatch(_1)] },
        "microcode_tests" => microcode_tests,
        "instruction_length" => header(:instruction_length).merge(
          "entries" => ordered("isa_length").map { cited_row(_1, :halfwords).merge("when" => whens(_1[:id])) }
        ),
        "lap_symbols" => header(:lap_symbols).merge("entries" => ordered("isa_lap_symbol").map { lap_symbol(_1) }),
        "branch_conditions" => header(:branch_conditions).merge(
          "entries" => ordered("isa_branch_condition").map { branch_condition(_1) }
        ),
        "sign_extensions" => header(:sign_extensions).merge(
          "entries" => ordered("isa_sign_extension").map { cited_row(_1, :variable, :test, :threshold, :or_mask) }
        ),
        "branch_displacement" => branch_displacement,
        "misc_encoding" => record(:isa_misc_encoding, one("isa_misc_encoding").slice(:misc, :misc1, :extension),
                                  cited: false),
        "required_destinations" => required_destinations,
        "operations" => operations,
        "address_modes" => address_modes,
        "register_7" => register_7,
        "extended_address" => extended_address,
        "long_branch" => long_branch
      }

      private

      def rows(name) = @relations.fetch(name)
      def by(name, key) = rows(name).to_h { [_1.fetch(key), _1] }
      def ordered(name) = rows(name).sort_by { _1[:ordinal] }
      # name's rows by their first column, the owner, each list in order.
      def group(name) = rows(name).group_by { _1.values.first }.transform_values { |all| all.sort_by { _1[:ordinal].to_i } }
      def owned(name, owner) = @owned[name].fetch(owner, [])

      def one(name)
        found = rows(name)
        raise Error, "isa: #{name} holds #{found.size} rows, not one" unless found.one?

        found.first
      end

      def part(owner, key) = @parts.fetch([owner, key]) { raise Error, "isa: #{owner} has no #{key}" }

      def part_row(name, owner, key)
        id = part(owner, key)
        by(name, :id).fetch(id) { raise Error, "isa: #{owner}'s #{key}, #{id}, is no #{name}" }
      end

      def citation(id)
        found = @citations.fetch(id, [])
        raise Error, "isa: #{id} has #{found.size} citations, not one" unless found.one?

        cited(found.first)
      end

      def cited(row) = { "file" => row[:file], "line" => row[:line], "sha256" => @digests.fetch(row[:file]) }
      def citation_list(id) = @citations.fetch(id, []).sort_by { [_1[:file], _1[:line]] }.map { cited(_1) }

      def strings(hash) = hash.to_h { |key, value| [key.to_s, value.is_a?(Symbol) ? value.to_s : value] }

      # A record's keys, its citation and its marks.
      def record(id, values, cited: true)
        base = strings(values)
        base = base.merge("citation" => citation(id)) if cited
        base.merge(marks(id))
      end

      def cited_row(row, *keys) = record(row[:id], row.slice(*keys))

      def marks(id)
        status = rows("status").find { _1[:fact] == id }
        texts = %w[rule confirm].to_h { |name| [name, rows(name).find { _1[:fact] == id }&.dig(:text)] }.compact
        from = derived_from(id)
        conflicts = conflicts_with(id)
        { **(status ? { "status" => status[:status].to_s } : {}), **texts,
          **(from.empty? ? {} : { "derived_from" => from }),
          **(conflicts.empty? ? {} : { "conflicts_with" => conflicts }) }
      end

      # The conflicts_with elements a record states, each a cited name, in
      # order (their ids end in conflict<k>).
      def conflicts_with(id) =
        rows("conflicts_with").select { _1[:fact] == id }.map { _1[:other] }
                              .sort_by { _1.to_s[/conflict(\d+)\z/, 1].to_i }.map { conflict_element(_1) }

      def conflict_element(id)
        @sources.fetch(id) { raise Error, "isa: conflicts_with names #{id}, not a source" }
        source_header(id)
      end

      # The derived_from elements a record states, in order (their ids end
      # in from<k>); a derivation from the record's own parts is not one.
      def derived_from(id)
        parts = @parts.filter_map { |(owner, _), part| part if owner == id }
        rows("derived_from").select { _1[:fact] == id && !parts.include?(_1[:source]) }
                            .map { _1[:source] }.sort_by { _1.to_s[/from(\d+)\z/, 1].to_i }.map { from_element(_1) }
      end

      def from_element(id)
        opcode = rows("isa_from_opcode").find { _1[:id] == id }
        return { "opcode" => opcode[:opcode], "citation" => citation(id) } if opcode

        source = @sources.fetch(id) { raise Error, "isa: derived_from names #{id}, not a source" }
        test = rows("isa_source_test").find { _1[:source] == id }
        { source[:kind].to_s => source[:name], **(test ? strings(test.except(:source)) : {}), "citation" => citation(id) }
      end

      def header(section) =
        rows("isa_header").select { _1[:section] == section }.to_h { [_1[:key].to_s, _1[:name]] }

      def source_header(id)
        source = @sources.fetch(id)
        { source[:kind].to_s => source[:name], "citation" => citation(id) }
      end

      def dispatch(section)
        id = :"isa_#{section}"
        field = rows("isa_dispatch_field").find { _1[:section] == id }.fetch(:field)
        entries = rows("isa_dispatch").select { _1[:section] == id }.sort_by { _1[:value] }
        source_header(id).merge("field" => field,
                                "entries" => entries.map { cited_row(_1, :value).merge("entry" => labels(_1[:id])) })
      end

      def labels(owner) = owned("isa_entry", owner).map { _1[:label] }

      def microcode_tests = {
        "blocks" => ordered("isa_test_block").map { _1[:label] },
        "entries" => ordered("isa_test").map { cited_row(_1, :label, :instruction).merge("operands" => operands(_1[:id])) }
      }

      def operands(test)
        kinds = %w[isa_operand_bits isa_operand_name isa_operand_constant isa_operand_form]
        kinds.flat_map { |name| owned(name, test).map { [name, _1] } }.sort_by { _2[:ordinal] }.map do |name, row|
          case name
          when "isa_operand_bits" then strings(row.slice(:position, :size))
          when "isa_operand_name" then row[:name]
          when "isa_operand_constant" then { "constant" => row[:value] }
          else
            args = owned("isa_operand_arg", test).select { _1[:ordinal] == row[:ordinal] }.sort_by { _1[:arg] }
            { "constant" => { "form" => row[:form], "args" => args.map { _1[:name] } } }
          end
        end
      end

      # The conditions of owner, in order: a test of a variable with a
      # value, values, a word and a bit field, or a start, as each has them.
      def whens(owner) = owned("isa_when", owner).map { when_hash(owner, _1) }

      def when_hash(owner, row)
        at = ->(name) { owned(name, owner).select { _1[:ordinal] == row[:ordinal] } }
        values = at.("isa_when_values").sort_by { _1[:element] }.map { _1[:value] }
        { **strings(row.slice(:variable, :test)),
          **at.("isa_when_value").to_h { ["value", _1[:value]] },
          **(values.empty? ? {} : { "values" => values }),
          **at.("isa_when_word").to_h { ["word", _1[:word]] },
          **at.("isa_when_bits").first.to_h.slice(:position, :size).then { strings(_1) },
          **at.("isa_when_from").to_h { ["from", _1[:start]] } }
      end

      def lap_symbol(row) =
        cited_row(row, :name, :value).merge("fields" => owned("isa_lap_field", row[:id]).to_h { [_1[:field], _1[:value]] })

      def branch_condition(row) =
        cited_row(row, :condition, :state, :pop, :value)
        .merge(rows("isa_condition_field").select { _1[:condition] == row[:id] }.to_h { [_1[:field], _1[:value]] })

      def branch_displacement
        row = one("isa_branch_displacement")
        micro = part_row("isa_branch_microcode", row[:id], :microcode)
        load = part_row("source", micro[:id], :load)
        record(row[:id], row.slice(:field), cited: false).merge(
          "microcode" => cited_row(micro, :negative_from, :displacement_bit, :label, :register, :bit)
                           .merge("loaded_from" => load[:name], "load_citation" => citation(load[:id])),
          "disassembler" => cited_row(part_row("isa_branch_disassembler", row[:id], :disassembler),
                                      :negative_from, :variable, :test, :threshold, :or_mask)
        )
      end

      def required_destinations
        entries = ordered("isa_required").map do |row|
          cited_row(row, :instruction).merge("destinations" => owned("isa_required_destination", row[:id]).map { _1[:name] },
                                             "codes" => owned("isa_required_code", row[:id]).map { _1[:code] })
        end
        source_header(:isa_required_destinations).merge("entries" => entries)
      end

      def operations
        opcode = one("isa_operations_opcode")
        { **header(:operations),
          "opcode" => { "variable" => opcode[:variable],
                        "narrow" => { "position" => opcode[:narrow_position], "size" => opcode[:narrow_size] },
                        "wide" => { "position" => opcode[:wide_position], "size" => opcode[:wide_size] },
                        "below" => opcode[:below], "citation" => citation(opcode[:id]) },
          "entries" => ordered("isa_operation").map { clause(_1[:id]) } }
      end

      # A clause of DISASSEMBLE-INSTRUCTION or one of its cases: its
      # conditions and each key it has. Cases nest one level (strata/rules/isa.dl
      # case_owner); a case of a case is refused before it is read, so the
      # recursion is one deep whatever the facts hold.
      def clause(id, depth: 0)
        names = rows("isa_names").select { _1[:owner] == id }.sort_by { _1[:ordinal] }.map { names_hash(_1) }
        sets = owned("isa_sets", id).map { _1[:variable] }
        cases = rows("isa_case").select { _1[:operation] == id }.sort_by { _1[:ordinal] }
        raise Error, "isa: #{id} is a case with cases; cases nest one level" if depth.positive? && cases.any?

        index = rows("isa_index").find { _1[:owner] == id }
        name = rows("isa_case_name").find { _1[:clause] == id }
        offset = rows("isa_offset").find { _1[:owner] == id }
        { "when" => whens(id),
          **(names.empty? ? {} : { "names" => names }),
          **(flag?("isa_address", id) ? { "address" => true } : {}),
          **(sets.empty? ? {} : { "sets" => sets }),
          **(cases.empty? ? {} : { "cases" => cases.map { clause(_1[:id], depth: depth + 1) } }),
          **(index ? { "index" => index_hash(index) } : {}),
          **(flag?("isa_undefined", id) ? { "undefined" => true } : {}),
          **(name ? { "name" => name[:name] } : {}),
          **(offset ? { "offset" => strings(offset.slice(:variable, :minus)) } : {}),
          "citation" => citation(id), **marks(id) }
      end

      def flag?(name, owner) = rows(name).any? { _1[:owner] == owner }

      def names_hash(row)
        bits = rows("isa_names_bits").find { _1[:names] == row[:id] }
        index = bits ? { "variable" => row[:variable], **strings(bits.slice(:position, :size)) } : row[:variable]
        { "index" => index, "names" => owned("isa_name", row[:id]).map { _1[:name] }, "citation" => citation(row[:id]) }
      end

      def index_hash(row)
        conditions = whens(row[:id])
        raise Error, "isa: #{row[:id]} has #{conditions.size} conditions, not one" unless conditions.one?

        { "field" => strings(row.slice(:variable, :position, :size)), "add" => row[:add], "when" => conditions.first,
          "citation" => citation(row[:id]) }
      end

      def address_modes
        mask = one("isa_address_mask")
        { **header(:address_modes),
          "mask" => { "when" => whens(mask[:id]), "mask" => mask[:mask], "citation" => citation(mask[:id]) },
          **%i[one_word extended].to_h { |list| [list.to_s, address_mode_list(list)] } }
      end

      def address_mode_list(list)
        rows("isa_address_mode").select { _1[:list] == list }.sort_by { _1[:ordinal] }.map do |row|
          name = rows("isa_address_mode_name").find { _1[:mode] == row[:id] }
          { "registers" => { "from" => row[:registers_from], "to" => row[:registers_to] },
            "offsets" => { "from" => row[:offsets_from], "to" => row[:offsets_to] },
            "index" => { "of" => row[:index_of].to_s, "minus" => row[:index_minus] },
            **(name ? { "name" => name[:name] } : {}),
            **(flag?("isa_undefined", row[:id]) ? { "undefined" => true } : {}),
            "citation" => citation(row[:id]) }
        end
      end

      def register_7
        row = one("isa_register_7")
        handler = part(row[:id], :handler)
        record(row[:id], row.slice(:register), cited: false).merge(
          "handler" => { "entry" => labels(handler), "citation" => citation(handler) },
          **%i[microcode disassembler].to_h { |key| [key.to_s, bounds(part_row("isa_bounds", row[:id], key))] }
        )
      end

      def bounds(row)
        register = rows("isa_bounds_register").find { _1[:bounds] == row[:id] }
        { **(register ? { "register" => register[:register] } : {}),
          **strings(row.slice(:pop, :mapped_from, :undefined_from)), "citations" => citation_list(row[:id]) }
      end

      # The second citation of owner's pc_advance, if it has one.
      def advance(owner)
        found = rows("isa_advance").find { _1[:owner] == owner }
        found ? { "advance_citation" => citation(found[:id]) } : {}
      end

      def extended_address
        row = one("isa_extended_address")
        { "when" => whens(row[:id]),
          "register" => { "position" => row[:register_position], "size" => row[:register_size] },
          "offset" => owned("isa_offset_field", row[:id]).map { strings(_1.slice(:position, :size, :offset_position)) },
          **strings(row.slice(:offset_bits, :pc_advance)), **advance(row[:id]),
          "citation" => citation(row[:id]), "rule" => row[:rule], **marks(row[:id]) }
      end

      def long_branch
        id = one("isa_long_branch")[:id]
        target = ->(key) { part_row("isa_target", id, key).then { cited_row(_1, :pc_advance, :addend).merge(advance(_1[:id])) } }
        record(id, {}, cited: false).merge(
          "displacement" => cited_row(part_row("isa_long_displacement", id, :displacement), :value, :sign_extended),
          "second_word" => cited_row(part_row("isa_second_word", id, :second_word), :bits, :negative_from),
          "short_target" => target.(:short_target), "long_target" => target.(:long_target),
          "instruction_length" => citation_list(part(id, :instruction_length)),
          "microcode" => cited_row(part_row("isa_long_microcode", id, :microcode),
                                   :label, :register, :constant, :shift, :long_from)
        )
      end
    end
  end
end
