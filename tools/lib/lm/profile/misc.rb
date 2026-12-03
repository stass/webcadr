# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The misc table: the miscellaneous instructions, one entry per DEFMIC
    # form of sys/cold/defmic.lisp (docs/source-map.md). The file's header
    # comment defines the form as
    #
    #   (DEFMIC name number arglist lisp-function-p [no-qintcmp])
    #
    # * name is a symbol naming both the Lisp function and the instruction,
    #   or (function . instruction) when the two differ.
    # * number is the misc number, read in the file's base.
    # * arglist is a list of argument symbols, NIL when empty. The release's
    #   DEFMIC (sys/cold/coldut.lisp) refuses lambda-list keywords except
    #   &REST, which it allows only when no-qintcmp is non-NIL, and then
    #   requires a Lisp function's &REST to be followed by exactly one
    #   symbol. The table records counts, not argument names: arguments,
    #   the symbols before &REST (all of them without it), and
    #   rest_arguments, the symbols after it (null without &REST). With
    #   &REST the cold-load generator does not use the count before &REST:
    #   it gives the entry at least (arglist length - 2) arguments, that is
    #   arguments + rest_arguments - 1, and at most 77 octal. A form with
    #   nothing after &REST is refused, as that minimum would not hold.
    # * lisp-function-p, T or NIL: whether the initial environment defines a
    #   Lisp function for the instruction (lisp_function).
    # * no-qintcmp, optional and NIL when absent: when non-NIL the name gets
    #   no QINTCMP property, so the compiler does not compile calls to it as
    #   this instruction. The table gives the positive flag, qintcmp.
    # Symbols are matched only without a package prefix; NIL may be written
    # as ().
    #
    # Several entries may name one instruction: (FIXP . INTEGERP) adds the
    # function name FIXP to the instruction INTEGERP. Entries with different
    # names that agree on everything else (number, instruction, argument
    # counts and flags) are such aliases. Any other two entries that share a
    # number or a symbol, used as name or instruction, conflict: both are
    # kept as read, marked unverified and pointed at each other.
    module Misc
      SOURCE = "sys/cold/defmic.lisp"
      # The misc numbers the file leaves room for: its LAP section
      # encodes numbers from 1000 octal up with a second base (MISC1) and
      # marks the space after the last entry free up to 1777.
      NUMBERS = (0..0o1777)
      CONFLICT_CONFIRM = "E2: find the misc dispatch target of each number in the 323 microcode " \
                         "symbol table; in the booted LOD2 world, read the QLVAL and QINTCMP " \
                         "properties of each name listed and how DISASSEMBLE prints a call to each"

      # One DEFMIC form, as read; node is the form, for its citation.
      Entry = Data.define(:number, :name, :instruction, :arguments, :rest_arguments,
                          :lisp_function, :qintcmp, :node) do
        # The facts besides the name; two entries that agree on them are
        # aliases. A repeated name is never an alias, even of an identical
        # form, so a form written twice is reported. The flags are included
        # on purpose although the release sets them per name: aliases that
        # differ in them are reported rather than judged consistent.
        def facts = [number, instruction, arguments, rest_arguments, lisp_function, qintcmp]

        def alias_of?(other) = name != other.name && facts == other.facts

        # The keys two entries must not share unless they are aliases.
        def keys = [[:number, number], *[name, instruction].uniq.map { [:symbol, _1] }]
      end

      module_function

      # The table's one section: the DEFMIC entries in file order.
      def extract(file)
        entries = defmic_forms(file).map { entry(file, _1) }
        rows = entries.zip(conflicts(entries)).map { |entry, conflicts| row(file, entry, conflicts) }
        { "instructions" => { "form" => "DEFMIC", "entries" => rows } }
      end

      # Every DEFMIC form in the file. Each must be a top-level form, so that
      # none is feature-dependent or quoted data.
      def defmic_forms(file)
        top_level = file.forms.each_with_object({}.compare_by_identity) { |form, set| set[form] = true }
        forms = file.nodes.select { _1 in LispReader::List[items: [LispReader::Sym[name: "DEFMIC"], *]] }
        stray = forms.find { !top_level.key?(_1) }
        raise ExtractError, "#{file.path}:#{stray.line}: DEFMIC is conditional, quoted or nested" if stray

        forms
      end

      def entry(file, node)
        at = "#{file.path}:#{node.line}: DEFMIC"
        unless node.tail.nil? && (5..6).cover?(node.items.size) && node.items.first.package.nil?
          raise ExtractError, "#{at} is not (DEFMIC name number arglist lisp-function-p [no-qintcmp])"
        end

        _, name_node, number_node, arglist_node, lisp_function_node, no_qintcmp_node = node.items
        function, instruction = names(name_node, at:)
        lisp_function = truth(lisp_function_node, at:, what: "lisp-function-p")
        no_qintcmp = !no_qintcmp_node.nil? && truth(no_qintcmp_node, at:, what: "no-qintcmp")
        arguments, rest_arguments = argument_counts(arglist_node, at:, no_qintcmp:, lisp_function:)
        Entry.new(number: misc_number(number_node, at:), name: function, instruction:, arguments:, rest_arguments:,
                  lisp_function:, qintcmp: !no_qintcmp, node:)
      end

      # For each entry, in file order, the other entries it conflicts with:
      # those sharing one of its keys that are not its aliases.
      def conflicts(entries)
        holders = entries.each_with_index.flat_map { |entry, index| entry.keys.map { [_1, index] } }
                         .group_by(&:first).transform_values { _1.map(&:last) }
        entries.each_with_index.map do |entry, index|
          sharing = entry.keys.flat_map { holders.fetch(_1) }.uniq.sort - [index]
          sharing.map { entries[_1] }.reject { entry.alias_of?(_1) }
        end
      end

      def row(file, entry, conflicts)
        { "number" => entry.number, "name" => entry.name, "instruction" => entry.instruction,
          "arguments" => entry.arguments, "rest_arguments" => entry.rest_arguments,
          "lisp_function" => entry.lisp_function, "qintcmp" => entry.qintcmp,
          **conflict_fields(conflicts), "citation" => file.cite(entry.node) }
      end

      def conflict_fields(conflicts)
        return {} if conflicts.empty?

        { "status" => "unverified",
          "conflicts_with" => conflicts.map { { "name" => _1.name, "line" => _1.node.line } },
          "confirm" => CONFLICT_CONFIRM }
      end

      # The function and instruction names of a DEFMIC name field.
      def names(node, at:)
        case node
        in LispReader::Sym[package: nil, name:] then [name, name]
        in LispReader::List[items: [LispReader::Sym[package: nil, name: function]],
                            tail: LispReader::Sym[package: nil, name: instruction]]
          [function, instruction]
        else raise ExtractError, "#{at} name is not a symbol or (function . instruction)"
        end
      end

      def misc_number(node, at:)
        return node.value if node in LispReader::Int[value: NUMBERS]

        raise ExtractError, "#{at} number is not an integer in 0..#{NUMBERS.max.to_s(8)} octal"
      end

      def truth(node, at:, what:)
        case node
        in LispReader::Sym[package: nil, name: "T"] then true
        in LispReader::Sym[package: nil, name: "NIL"] | LispReader::List[items: [], tail: nil] then false
        else raise ExtractError, "#{at} #{what} is not T or NIL"
        end
      end

      # [arguments, rest_arguments] of an arglist, under the release's rules
      # (see the module comment). Every symbol starting with "&" counts as a
      # lambda-list keyword, which may refuse a form the release would take
      # but never misreads one.
      def argument_counts(node, at:, no_qintcmp:, lisp_function:)
        symbols = case node
                  in LispReader::Sym[package: nil, name: "NIL"] then []
                  in LispReader::List[tail: nil, items:] if items.all? { _1 in LispReader::Sym[package: nil] }
                    items.map(&:name)
                  else raise ExtractError, "#{at} arglist is not a proper list of unqualified symbols"
                  end
        keywords = symbols.select { _1.start_with?("&") }
        unless keywords.empty? || (keywords == ["&REST"] && no_qintcmp)
          raise ExtractError, "#{at} arglist has #{keywords.join(" ")}; only one &REST, with no-qintcmp, is allowed"
        end

        rest = symbols.index("&REST")
        return [symbols.size, nil] unless rest

        after = symbols.size - rest - 1
        raise ExtractError, "#{at} nothing follows &REST" if after.zero?
        raise ExtractError, "#{at} &REST of a Lisp function is not followed by one symbol" if lisp_function && after != 1

        [rest, after]
      end

      private_class_method :defmic_forms, :entry, :conflicts, :row, :conflict_fields, :names, :misc_number,
                           :truth, :argument_counts
    end
  end
end
