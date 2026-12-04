# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "datalog"

module LM
  # The processor table, read from the facts profiles/100/cadr.dl and the
  # documents it cites, profiles/100/documents.dl (docs/profile-datalog.md
  # is the design). Loading runs rules/metadata.dl and rules/cadr.dl over
  # them (LM::Datalog), whose declarations and constraints check the
  # citations, the marks, the field and bit-field geometry, the code
  # tables and the address ranges; those files list every check.
  #
  # The model holds what the generators (tools/gen-cadr-tables), the
  # census (LM::MicroCensus), the assembler (LM::Uasm) and LM::Microload
  # read: the memories, the instruction fields, the code tables, the ALU
  # functions, the byte modes and transfer types with their selecting
  # bits, the dispatch-memory word, the registers laid out in bit fields,
  # the address ranges and the sections' notes, each list in the table's
  # order; every cited entry by id; and the exported citation and mark
  # relations, which the census and the checks Datalog does not make read
  # (the usim pin, TODO.md, docs/compatibility.md). The table's other
  # relations (TABLE) are read with LM::Datalog.load and these files.
  module Cadr
    # An internal memory: its number of words and their width.
    Memory = Data.define(:name, :words, :word_bits)
    # An instruction field: bits high to low, the classes whose words have
    # it (in class-code order), its default and the defaults that override
    # it by class name, the code tables its values come from and the
    # fields it shares bits with (by name).
    Field = Data.define(:name, :high, :low, :classes, :default_value, :class_defaults, :tables, :shares) do
      def width = high - low + 1
    end
    # A code table a field's values come from, when the selector fields
    # hold the values given (selector name => value).
    CodeLink = Data.define(:table, :when)
    # An entry of a code table: its code and the classes it is limited to
    # (empty for every class).
    Code = Data.define(:name, :code, :classes)
    # An ALU function: kind :logical or :arithmetic, and its formula.
    AluFunction = Data.define(:code, :name, :kind, :result)
    BitField = Data.define(:name, :high, :low)
    # An entry laid out in bit fields: its width, its Unibus address and,
    # for a spy register, its access (:read or :write); nil where absent.
    Register = Data.define(:section, :name, :width, :address, :access, :bit_fields)
    # The dispatch-memory word's parity bit, the bits it covers (high,
    # low) and its sense.
    Parity = Data.define(:bit, :covers, :sense)
    DispatchMemory = Data.define(:entries, :fields, :parity)
    AddressRange = Data.define(:name, :first, :last)
    # A byte mode and the MR and SR bits that select it.
    ByteMode = Data.define(:name, :mr, :sr)
    # A transfer type, the R and P bits that select it, and the classes it is
    # limited to (empty for every class).
    TransferType = Data.define(:name, :r, :p, :classes)
    # A cited entry: its section and its name (nil for an entry that is a
    # section of its own, such as word).
    Entry = Data.define(:id, :section, :name)
    # section_notes maps a section name to the note on its list.
    Model = Data.define(:archive, :word_bits, :memories, :fields, :code_tables, :alu_functions, :byte_modes,
                        :transfer_types, :dispatch_memory, :registers, :address_ranges, :section_notes, :entries,
                        :metadata) do
      def entry(id) = entries.fetch(id)

      # The status of the entry id (:unverified or :oracle_only), or nil for
      # a settled entry.
      def find_status(id) = metadata.fetch("status").find { _1[:fact] == id }&.fetch(:status)
    end

    # The citation and mark relations, with the documents they cite, as
    # the model's metadata holds them (rules/metadata.dl).
    METADATA = {
      "archive" => { name: String, sha256: String },
      "document" => { doc: Symbol, title: String },
      "release_file" => { doc: Symbol, file: String, sha256: String },
      "commit" => { doc: Symbol, commit: String },
      "pin" => { doc: Symbol, file: String },
      "document_note" => { doc: Symbol, note: String },
      "cites_by" => { doc: Symbol, form: Symbol },
      "cite_lines" => { fact: Symbol, doc: Symbol, first: Integer, last: Integer },
      "cite_section" => { fact: Symbol, doc: Symbol, section: String, first: Integer, last: Integer },
      "cite_file" => { fact: Symbol, doc: Symbol, file: String, first: Integer, last: Integer },
      "cite_bytes" => { fact: Symbol, doc: Symbol, first: Integer, last: Integer },
      **Datalog::MARKS
    }.freeze

    # The relations of cadr.dl (rules/cadr.dl declares and explains each)
    # with their columns.
    TABLE = {
      "cadr_word" => { id: Symbol, width: Integer, parity_bit: Integer, parity_note: String, bit_numbering: String },
      "cadr_section_note" => { section: Symbol, text: String },
      "cadr_entry" => { id: Symbol, section: Symbol, position: Integer, name: String },
      "cadr_code" => { entry: Symbol, code: Integer },
      "cadr_in_class" => { entry: Symbol, class: Symbol },
      "cadr_field" => { entry: Symbol, high: Integer, low: Integer, default_value: Integer, meaning: String },
      "cadr_field_class_default" => { field: Symbol, class: Symbol, value: Integer },
      "cadr_default_note" => { entry: Symbol, text: String },
      "cadr_field_codes" => { field: Symbol, table: Symbol },
      "cadr_field_codes_when" => { field: Symbol, table: Symbol, selector: Symbol, value: Integer },
      "cadr_field_shares" => { field: Symbol, other: Symbol },
      "cadr_effect" => { entry: Symbol, text: String },
      "cadr_selects" => { entry: Symbol, text: String },
      "cadr_alu_function" => { entry: Symbol, kind: Symbol, result: String },
      "cadr_alu_mode_bit" => { id: Symbol },
      "cadr_byte_mode_bits" => { entry: Symbol, mr: Integer, sr: Integer },
      "cadr_transfer_bits" => { entry: Symbol, r: Integer, p: Integer },
      "cadr_memory_words" => { entry: Symbol, words: Integer, word_bits: Integer },
      "cadr_dispatch_memory" => { id: Symbol, entries: Integer },
      "cadr_dispatch_parity" => { id: Symbol, bit: Integer, covers_high: Integer, covers_low: Integer, sense: Symbol },
      "cadr_register_width" => { entry: Symbol, width: Integer },
      "cadr_bit_field" => { owner: Symbol, position: Integer, name: String, high: Integer, low: Integer },
      "cadr_bit_field_meaning" => { owner: Symbol, name: String, meaning: String },
      "cadr_address_range" => { entry: Symbol, first: Datalog::Octal, last: Datalog::Octal },
      "cadr_range_owner" => { entry: Symbol, text: String },
      "cadr_register_address" => { entry: Symbol, address: Datalog::Octal },
      "cadr_spy_access" => { entry: Symbol, access: Symbol }
    }.freeze

    COLUMNS = { **TABLE, **METADATA }.freeze

    # The relations documents.dl and cadr.dl state; every other relation is
    # derived by the rules, so the facts cannot hold its rows.
    STATED = %w[archive document release_file commit pin document_note cites_by
                cite_lines cite_section cite_file cite_bytes status confirm default default_basis safety census
                discrepancy rule derived_from statement note].concat(TABLE.keys).freeze

    module_function

    # The facts files of the table, cadr.dl with the documents it cites,
    # and its rules files. A test passes edited copies.
    def facts(profile_dir, cadr: File.join(profile_dir, "cadr.dl"),
              documents: File.join(profile_dir, "documents.dl")) = [documents, cadr]

    def rules(profile_dir) = %w[metadata.dl cadr.dl].map { File.join(profile_dir, "rules", _1) }

    # The committed profile, profiles/100.
    PROFILE = File.expand_path("../../../profiles/100", __dir__)

    # The table of the profile in profile_dir, loaded once per process and
    # directory, so that LM::Microload's sizes and a tool or test reading
    # the same profile share one awklog run. The model is deeply frozen.
    def profile(profile_dir = PROFILE) = (@profiles ||= {})[File.expand_path(profile_dir)] ||= load(profile_dir)

    def load(profile_dir, **files)
      relations = Datalog.load(facts: facts(profile_dir, **files), rules: rules(profile_dir), stated: STATED,
                               columns: COLUMNS)
      build(relations)
    end

    # The model of the exported relations, deeply frozen (a memoised model
    # is shared by every reader in the process).
    def build(relations)
      listed = Listed.new(relations)
      model = Model.new(archive: relations.fetch("archive").first, word_bits: relations.fetch("cadr_word").first[:width],
                memories: memories(listed), fields: fields(listed), code_tables: code_tables(listed),
                alu_functions: alu_functions(listed), byte_modes: byte_modes(listed),
                transfer_types: transfer_types(listed), dispatch_memory: dispatch_memory(listed),
                registers: registers(listed), address_ranges: address_ranges(listed),
                section_notes: relations.fetch("cadr_section_note").to_h { [_1[:section].to_s, _1[:text]] },
                entries: entries(relations),
                metadata: METADATA.keys.to_h { [_1, relations.fetch(_1)] })
      Ractor.make_shareable(model)
    end

    # The exported relations with the lookups every part of the model
    # takes: each list section's entries in order, a relation's rows by
    # their key column, and an entry's name by id.
    class Listed
      def initialize(relations)
        @relations = relations
        @entries = relations.fetch("cadr_entry").sort_by { _1[:position] }.group_by { _1[:section] }
        @names = relations.fetch("cadr_entry").to_h { [_1[:id], _1[:name]] }
      end

      def section(name) = @entries.fetch(name, [])

      def name(id) = @names.fetch(id)

      # The rows of relation keyed by column, one row per key.
      def by(relation, column = :entry) = @relations.fetch(relation).to_h { [_1[column], _1] }

      # The rows of relation grouped by column.
      def grouped(relation, column = :entry) = @relations.fetch(relation).group_by { _1[column] }

      # The class names of an entry, in class-code order.
      def classes(id)
        codes = by("cadr_code")
        grouped("cadr_in_class").fetch(id, []).map { _1[:class] }.sort_by { codes.fetch(_1)[:code] }.map { name(_1) }
      end

      def bit_fields(owner) =
        grouped("cadr_bit_field", :owner).fetch(owner, []).sort_by { _1[:position] }
                                         .map { BitField.new(name: _1[:name], high: _1[:high], low: _1[:low]) }
    end

    def memories(listed)
      words = listed.by("cadr_memory_words")
      listed.section(:sizes).map do |e|
        size = words.fetch(e[:id])
        Memory.new(name: e[:name], words: size[:words], word_bits: size[:word_bits])
      end
    end

    def fields(listed)
      geometry = listed.by("cadr_field")
      defaults, links, conditions, shares = %w[cadr_field_class_default cadr_field_codes cadr_field_codes_when
                                               cadr_field_shares].map { listed.grouped(_1, :field) }
      listed.section(:fields).map do |e|
        id = e[:id]
        field = geometry.fetch(id)
        Field.new(name: e[:name], high: field[:high], low: field[:low], classes: listed.classes(id),
                  default_value: field[:default_value],
                  class_defaults: defaults.fetch(id, []).to_h { [listed.name(_1[:class]), _1[:value]] }.sort.to_h,
                  tables: links.fetch(id, []).map do |link|
                    selected = conditions.fetch(id, []).select { _1[:table] == link[:table] }
                    CodeLink.new(table: link[:table].to_s,
                                 when: selected.to_h { [listed.name(_1[:selector]), _1[:value]] }.sort.to_h)
                  end.sort_by(&:table),
                  shares: shares.fetch(id, []).map { listed.name(_1[:other]) }.sort)
      end
    end

    # Each section with a coded entry: its coded entries in order.
    def code_tables(listed)
      codes = listed.by("cadr_code")
      SECTIONS.filter_map do |section|
        coded = listed.section(section).select { codes.key?(_1[:id]) }.map do |e|
          Code.new(name: e[:name], code: codes.fetch(e[:id])[:code], classes: listed.classes(e[:id]))
        end
        [section.to_s, coded] unless coded.empty?
      end.to_h
    end

    def alu_functions(listed)
      codes, alu = listed.by("cadr_code"), listed.by("cadr_alu_function")
      listed.section(:alu_functions).map do |e|
        AluFunction.new(code: codes.fetch(e[:id])[:code], name: e[:name], kind: alu.fetch(e[:id])[:kind],
                        result: alu.fetch(e[:id])[:result])
      end
    end

    def byte_modes(listed)
      bits = listed.by("cadr_byte_mode_bits")
      listed.section(:byte_modes).select { bits.key?(_1[:id]) }.map do |e|
        ByteMode.new(name: e[:name], mr: bits.fetch(e[:id])[:mr], sr: bits.fetch(e[:id])[:sr])
      end
    end

    def transfer_types(listed)
      bits = listed.by("cadr_transfer_bits")
      listed.section(:transfer_types).select { bits.key?(_1[:id]) }.map do |e|
        TransferType.new(name: e[:name], r: bits.fetch(e[:id])[:r], p: bits.fetch(e[:id])[:p],
                         classes: listed.classes(e[:id]))
      end
    end

    def dispatch_memory(listed)
      memory = listed.by("cadr_dispatch_memory", :id).values.first
      parity = listed.by("cadr_dispatch_parity", :id).values.first
      DispatchMemory.new(entries: memory[:entries], fields: listed.bit_fields(memory[:id]),
                         parity: Parity.new(bit: parity[:bit], covers: [parity[:covers_high], parity[:covers_low]],
                                            sense: parity[:sense]))
    end

    # Every entry with a width, in section and list order.
    def registers(listed)
      widths, addresses, access = %w[cadr_register_width cadr_register_address cadr_spy_access].map { listed.by(_1) }
      SECTIONS.flat_map { listed.section(_1) }.select { widths.key?(_1[:id]) }.map do |e|
        id = e[:id]
        Register.new(section: e[:section].to_s, name: e[:name], width: widths.fetch(id)[:width],
                     address: addresses[id]&.fetch(:address), access: access[id]&.fetch(:access),
                     bit_fields: listed.bit_fields(id))
      end
    end

    # Each section with an address range: its ranges in order.
    def address_ranges(listed)
      ranges = listed.by("cadr_address_range")
      SECTIONS.filter_map do |section|
        listed.section(section).select { ranges.key?(_1[:id]) }.map do |e|
          AddressRange.new(name: e[:name], first: ranges.fetch(e[:id])[:first], last: ranges.fetch(e[:id])[:last])
        end.then { [section.to_s, _1] unless _1.empty? }
      end.to_h
    end

    # Every cited entry by id: the list entries, and the sections that are
    # one entry of their own.
    def entries(relations)
      listed = relations.fetch("cadr_entry").map { Entry.new(id: _1[:id], section: _1[:section].to_s, name: _1[:name]) }
      single = SINGLE.flat_map do |relation, section|
        relations.fetch(relation).map { Entry.new(id: _1[:id], section:, name: nil) }
      end
      (listed + single).sort_by(&:id).to_h { [_1.id, _1] }
    end

    # The list sections in the table's order (rules/cadr.dl, cadr_section).
    SECTIONS = %i[sizes classes fields misc_functions m_sources functional_destinations output_bus q_control
                  alu_functions conditional_alu byte_modes byte_mask jump_conditions transfer_types dispatch
                  sequencing spc_stack pdl_buffer opc instruction_stream memory_interface map bus_address_space
                  bus_access unibus_map unibus_addresses xbus_io_devices spy_registers bus_interface_registers
                  interrupt_control reset_and_boot microload_format].freeze
    # The sections that are one cited entry each: [relation, section].
    SINGLE = [%w[cadr_word word], %w[cadr_alu_mode_bit alu_mode_bit], %w[cadr_dispatch_memory dispatch_memory],
              %w[cadr_dispatch_parity dispatch_memory.parity]].freeze

    private_class_method :memories, :fields, :code_tables, :alu_functions, :byte_modes, :transfer_types,
                         :dispatch_memory, :registers, :address_ranges, :entries
  end
end
