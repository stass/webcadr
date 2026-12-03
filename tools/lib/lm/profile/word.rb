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
      ASSIGNERS = %w[ASSIGN-VALUES ASSIGN-VALUES-INIT-DELTA].freeze
      ORDER = %w[data_types cdr_codes q_fields fixnum header_types header_fields array_types
                 array_fields array_leader_fields array_misc array_elements_per_q
                 array_bits_per_element].freeze
      FIXNUM_CONFIRM = "E1: compare with MOST-POSITIVE-FIXNUM and MOST-NEGATIVE-FIXNUM " \
                       "read in the booted LOD2 world"

      module_function

      # The table's sections, in a fixed order, from the read qcom file.
      def extract(file)
        fields = ALTERNATING.transform_values { alternating(file, _1) }
        fixnum = fixnum(fields.fetch("q_fields"))
        enumerations = ENUMERATIONS.transform_values { enumeration(file, _1, fixnum:) }
        array_types = enumerations.fetch("array_types").fetch("entries").map { _1.fetch("name") }
        sections = enumerations.merge(fields, ARRAY_ALISTS.transform_values { array_alist(file, _1, array_types:) },
                                      "fixnum" => fixnum)
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      def enumeration(file, name, fixnum:)
        list = Profile.defconst_list(file, name)
        assignment = assignment(file, name)
        shift = assignment.fetch("shift")
        entries = list.items.each_with_index.map do |item, index|
          symbol = expect_symbol(item, file:, list: name)
          code = assignment.fetch("init") + (index * assignment.fetch("delta"))
          value = code << shift
          # The release shifts with LSH on a fixnum, which this models only
          # for non-negative codes whose result stays a fixnum.
          unless code >= 0 && value <= fixnum.fetch("max")
            raise ExtractError, "#{file.path}:#{symbol.line}: #{name}: #{code} shifted by #{shift} is not a fixnum"
          end

          { "name" => symbol.name, "code" => code, "value" => value, "citation" => file.cite(symbol) }
        end
        { "list" => name, "citation" => file.cite(list), "assignment" => assignment, "entries" => entries }
      end

      def alternating(file, name)
        list = Profile.defconst_list(file, name)
        raise ExtractError, "#{file.path}:#{list.line}: #{name} has an odd length" if list.items.size.odd?

        entries = list.items.each_slice(2).map do |key, value|
          symbol = expect_symbol(key, file:, list: name)
          number = expect_integer(value, file:, list: name)
          { "name" => symbol.name, "value" => number, **byte_fields(symbol.name, number),
            "citation" => file.cite(symbol) }
        end
        { "list" => name, "citation" => file.cite(list), "entries" => entries }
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

      # The one ASSIGN-VALUES call for list name, as shift, init, delta and
      # citation. ASSIGN-VALUES takes up to three of them, defaulting the
      # rest; ASSIGN-VALUES-INIT-DELTA takes all three.
      def assignment(file, name)
        call = Profile.single_call(file, heads: ASSIGNERS, name:)
        args = call.items.drop(2)
        arity = call.items.first.name == "ASSIGN-VALUES" ? (0..3) : (3..3)
        unless arity.cover?(args.size) && call.tail.nil?
          raise ExtractError, "#{file.path}:#{call.line}: unexpected ASSIGN-VALUES arguments for #{name}"
        end

        shift, init, delta = args.map { expect_integer(_1, file:, list: name) }
        { "shift" => shift || 0, "init" => init || 0, "delta" => delta || 1, "citation" => file.cite(call) }
      end

      def byte_fields(name, value)
        return {} unless name.start_with?("%%")

        Profile.byte_spec(value).then { { "position" => _1.position, "size" => _1.size } }
      end

      # NIL (no value, as for Q-type arrays) becomes null.
      def alist_value(node, file:, list:)
        return nil if node in LispReader::Sym[name: "NIL"]

        expect_integer(node, file:, list:)
      end

      def expect_symbol(node, file:, list:)
        return node if node.is_a?(LispReader::Sym)

        raise ExtractError, "#{file.path}:#{node.line}: #{list}: expected a symbol"
      end

      def expect_integer(node, file:, list:)
        return node.value if node.is_a?(LispReader::Int)

        raise ExtractError, "#{file.path}:#{node.line}: #{list}: expected an integer"
      end

      private_class_method :enumeration, :alternating, :array_alist, :fixnum, :assignment, :byte_fields,
                           :alist_value, :expect_symbol, :expect_integer
    end
  end
end
