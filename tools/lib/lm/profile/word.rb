# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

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

      private_class_method :enumeration, :array_alist, :fixnum, :alist_value
    end
  end
end
