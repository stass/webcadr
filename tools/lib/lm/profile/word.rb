# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"
require_relative "../word"
require_relative "facts"

module LM
  module Profile
    # The word table: data types, CDR codes, word fields, the fixnum range,
    # header types and fields, and array types and header fields, all from
    # the constants file sys/cold/qcom.lisp (docs/source-map.md).
    #
    # Three shapes of list are read:
    # * Enumerations (DEFCONST X '(A B C ...)) whose symbols receive values
    #   from an (ASSIGN-VALUES X shift init delta) call in the same file. The
    #   release defines that call (sys/sys/qmisc.lisp) as: the i-th symbol
    #   gets (init + i*delta) shifted left by shift; init 0, delta 1 and
    #   shift 0 by default. The table gives code = init + i*delta and
    #   value = code << shift.
    # * Alternating lists (name value name value ...). A name starting with
    #   "%%" is a byte specifier by the release's naming convention and is
    #   also decoded into position and size.
    # * Association lists ((name . value) ...) keyed by array type.
    #
    # facts turns the sections into the facts of word.dl
    # (docs/profile-datalog.md section 2): a list is a named source; an
    # enumeration's entries are enumerated rows numbered by code, its
    # ASSIGN-VALUES an assign_values row; an alternating list's entries are
    # named_value rows numbered by ordinal, a byte specifier's value its
    # PPSS in octal; an association list's entries are array_type_entry
    # rows with an array_type_value where the release gives one; the fixnum
    # range is a derived fact citing its two fields as sources. An entry's
    # value code << shift is not written: the rules derive what they need
    # from the code and the assignment.
    module Word
      SOURCE = "sys/cold/qcom.lisp"
      # The release files extract reads, each with its reader options.
      SOURCES = { SOURCE => {} }.freeze
      ENUMERATIONS = {
        "data_types" => "Q-DATA-TYPES", "cdr_codes" => "Q-CDR-CODES",
        "header_types" => "Q-HEADER-TYPES", "array_types" => "ARRAY-TYPES"
      }.freeze
      ALTERNATING = {
        "q_fields" => "Q-FIELD-VALUES", "header_fields" => "HEADER-FIELD-VALUES",
        "array_fields" => "ARRAY-FIELD-VALUES", "array_leader_fields" => "ARRAY-LEADER-FIELD-VALUES",
        "array_misc" => "ARRAY-MISC-VALUES"
      }.freeze
      ARRAY_ALISTS = {
        "array_elements_per_q" => "ARRAY-ELEMENTS-PER-Q",
        "array_bits_per_element" => "ARRAY-BITS-PER-ELEMENT"
      }.freeze
      ORDER = %w[data_types cdr_codes q_fields fixnum header_types header_fields array_types
                 array_fields array_leader_fields array_misc array_elements_per_q
                 array_bits_per_element].freeze
      FIXNUM_CONFIRM = "E1: compare with MOST-POSITIVE-FIXNUM and MOST-NEGATIVE-FIXNUM " \
                       "read in the booted LOD2 world"

      # The relations word.dl states, the writer's schema.
      SCHEMA = LM::Word::SCHEMA

      module_function

      # The table's sections, in a fixed order, from the read qcom file.
      def extract(file)
        fields = ALTERNATING.transform_values { Profile.alternating(file, _1) }
        fixnum = fixnum(fields.fetch("q_fields"))
        enumerations = ENUMERATIONS.transform_values { enumeration(file, _1, fixnum:) }
        array_types = enumerations.fetch("array_types").fetch("entries").map { _1.fetch("name") }
        sections = enumerations.merge(fields, ARRAY_ALISTS.transform_values { array_alist(file, _1, array_types:) },
                                      "fixnum" => fixnum)
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # The facts of word.dl, one section per list in ORDER, from the
      # sections extract returns (word.json's shape). An entry or section
      # key the mapping does not name fails.
      def facts(sections)
        ORDER.map do |key|
          section = sections.fetch(key)
          next fixnum_facts(section) if key == "fixnum"

          Facts::Section.new(comment: "#{key}: #{section.fetch('list')}", facts: list_facts(key, section))
        end
      end

      # An enumeration whose values must be fixnums: the release shifts with
      # LSH on a fixnum, which this models only for non-negative codes whose
      # result stays a fixnum.
      def enumeration(file, name, fixnum:)
        Profile.enumeration(file, name).tap do |section|
          shift = section.dig("assignment", "shift")
          section.fetch("entries").each do |entry|
            code = entry.fetch("code")
            next if code >= 0 && entry.fetch("value") <= fixnum.fetch("max")

            raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{name}: #{code} shifted by #{shift} " \
                                "is not a fixnum"
          end
        end
      end

      def array_alist(file, name, array_types:)
        list = Profile.defconst_list(file, name)
        entries = list.items.map do |item|
          unless item in LispReader::List[items: [LispReader::Sym => key], tail: LispReader::Sym | LispReader::Int => value]
            raise ExtractError, "#{file.path}:#{item.line}: #{name} entry is not (name . value)"
          end
          unless array_types.include?(key.name)
            raise ExtractError, "#{file.path}:#{key.line}: #{name} names unknown array type #{key.name}"
          end

          { "name" => key.name, "value" => alist_value(value, file:, list: name), "citation" => file.cite(key) }
        end
        { "list" => name, "citation" => file.cite(list), "entries" => entries }
      end

      # The fixnum range follows from the pointer field read as a two's
      # complement number whose top bit is the boxed sign bit.
      def fixnum(q_fields)
        pointer, sign = %w[%%Q-POINTER %%Q-BOXED-SIGN-BIT].map do |field|
          entry = q_fields.fetch("entries").find { _1.fetch("name") == field }
          raise ExtractError, "#{SOURCE}: #{field} is not defined" unless entry

          entry
        end
        bits = pointer.fetch("size")
        unless sign.fetch("size") == 1 && sign.fetch("position") == pointer.fetch("position") + bits - 1
          raise ExtractError, "#{SOURCE}: %%Q-BOXED-SIGN-BIT is not the top bit of %%Q-POINTER"
        end

        { "status" => "derived", "bits" => bits, "min" => -(1 << (bits - 1)), "max" => (1 << (bits - 1)) - 1,
          "rule" => "two's complement in %%Q-POINTER, whose top bit is %%Q-BOXED-SIGN-BIT",
          "derived_from" => [pointer, sign].map { _1.slice("name", "citation") },
          "confirm" => FIXNUM_CONFIRM }
      end

      # NIL (no value, as for Q-type arrays) becomes null.
      def alist_value(node, file:, list:)
        return nil if node in LispReader::Sym[name: "NIL"]

        Profile.expect_integer(node, file:, list:)
      end

      def list_facts(key, section)
        list = Facts.id(:word, key)
        head = case symbols(section)
               in { list: String => name, citation: Hash => citation, entries: Array, **rest } if rest.keys - %i[assignment] == []
                 [Facts.fact("source", id: list, kind: :list, name:), Facts.cite(list, citation),
                  *rest[:assignment]&.then { assignment_facts(list, _1) }]
               else raise ExtractError, "word #{key}: unexpected section keys #{section.keys.join(', ')}"
               end
        entries = section.fetch("entries").each_with_index.flat_map do |entry, ordinal|
          entry_facts(key, list, entry, ordinal)
        end
        head + entries
      end

      def assignment_facts(list, assignment)
        id = Facts.id(list, :assignment)
        case symbols(assignment)
        in { shift: Integer => shift, init: Integer => init, delta: Integer => delta, citation: Hash => citation, **nil }
          [Facts.fact("assign_values", id:, list:, shift:, init:, delta:), Facts.cite(id, citation)]
        else raise ExtractError, "word #{list}: unexpected assignment #{assignment.inspect}"
        end
      end

      # An entry's row and citation; a per-array-type entry adds its value
      # unless the release gives NIL.
      def entry_facts(key, list, entry, ordinal)
        kind = if ENUMERATIONS.key?(key) then :enumeration
               elsif ALTERNATING.key?(key) then :constants
               else :per_array_type
               end
        case [kind, symbols(entry)]
        in [:enumeration, { name: String => name, code: Integer => code, value: Integer, citation: Hash => citation, **nil }]
          cited(Facts.fact("enumerated", id: Facts.id(:word, :code, name), list:, name:, code:), citation)
        in [:constants, { name: /\A%%/ => name, value: Integer => value, position: Integer, size: Integer,
                          citation: Hash => citation, **nil }]
          cited(Facts.fact("named_value", id: Facts.id(:word, :field, name), list:, ordinal:, name:,
                                          value: Facts::Octal.new(value:)), citation)
        in [:constants, { name: String => name, value: Integer => value, citation: Hash => citation, **nil }] unless name.start_with?("%%")
          cited(Facts.fact("named_value", id: Facts.id(:word, :value, name), list:, ordinal:, name:, value:), citation)
        in [:per_array_type, { name: String => name, value: Integer | nil => value, citation: Hash => citation, **nil }]
          id = Facts.id(:word, key.delete_prefix("array_"), name)
          [*cited(Facts.fact("array_type_entry", id:, list:, ordinal:, array_type: name), citation),
           *value&.then { Facts.fact("array_type_value", entry: id, value: _1) }]
        else raise ExtractError, "word #{key}: unexpected entry #{entry.inspect}"
        end
      end

      def cited(row, citation) = [row, Facts.cite(row.values.fetch(:id), citation)]

      # The derived fixnum range, with its two fields as named sources.
      def fixnum_facts(fixnum)
        id = :word_fixnum
        case symbols(fixnum)
        in { status: "derived", bits: Integer => bits, min: Integer => min, max: Integer => max, rule: String => rule,
             derived_from: Array => sources, confirm: String => confirm, **nil }
          from = sources.each_with_index.flat_map { |source, k| derived_source(id, source, k) }
          Facts::Section.new(comment: "fixnum: derived from the pointer field",
                             facts: [Facts.fact("fixnum", id:, bits:, min:, max:),
                                     Facts.fact("status", fact: id, status: :derived), Facts.fact("rule", fact: id, text: rule),
                                     Facts.fact("confirm", fact: id, text: confirm), *from])
        else raise ExtractError, "word fixnum: unexpected keys #{fixnum.keys.join(', ')}"
        end
      end

      def derived_source(id, source, index)
        from = Facts.id(id, "from#{index}")
        case symbols(source)
        in { name: String => name, citation: Hash => citation, **nil }
          [Facts.fact("source", id: from, kind: :name, name:), Facts.cite(from, citation),
           Facts.fact("derived_from", fact: id, source: from)]
        else raise ExtractError, "word fixnum: unexpected source #{source.inspect}"
        end
      end

      # A section, entry or sub-object with its keys as symbols, for
      # pattern matching; a citation stays as SourceFile#cite gives it.
      def symbols(hash) = hash.transform_keys(&:to_sym)

      private_class_method :enumeration, :array_alist, :fixnum, :alist_value, :list_facts, :assignment_facts,
                           :entry_facts, :cited, :fixnum_facts, :derived_source, :symbols
    end
  end
end
