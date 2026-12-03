# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The isa table's decoder sections, read from the guest disassembler
    # (sys/sys2/disass.lisp) and checked against the microcode tests the
    # isa table records. The disassembler's functions are not recorded
    # statement by statement; each section is a table or a field list:
    #
    # * operations: the COND of DISASSEMBLE-INSTRUCTION that tests the
    #   opcode, read as a table (see case_table), with the one widening of
    #   the opcode variable.
    # * address_modes: the COND of DISASSEMBLE-ADDRESS read as a table and
    #   evaluated for every register and offset, once for a one-word
    #   address and once for an extended one, consecutive offsets and
    #   registers that select the same clause merged into ranges.
    # * register_7: the one-word modes of the register whose QADCM1 entry
    #   is QADPDL, compared with the bounds the microcode tests there.
    # * extended_address, long_branch: the second-halfword layouts, from the
    #   clause of DISASSEMBLE-INSTRUCTION that fetches a second halfword and
    #   the branch's (IF (NEQ DISP marker) short long...).
    #
    # A table is a COND or CASE. Each clause gives "when", a list of
    # conditions that all hold (empty for T), and the facts of its body
    # outside any COND or CASE nested in it, which is read as a table of
    # its own ("cases"):
    # * names: each (NTH index '(name ...)), the names selected by index.
    # * name: when there is no name list, the first quoted symbol or
    #   unbound symbol printed by FORMAT or PRINC, else the first word of
    #   the first FORMAT control string when it is an upper-case name.
    # * address: true when the body disassembles a source address.
    # * sets: the variables the body assigns (SETQ).
    # * offset: the first (- variable n).
    # * index: the first (+ (LDB ppss variable) (IF condition n 0)).
    # * undefined: true when a FORMAT control string says UNDEF.
    module Disassembly
      INSTRUCTION = "DISASSEMBLE-INSTRUCTION"
      ADDRESS = "DISASSEMBLE-ADDRESS"
      # The disassembler's variables: the instruction and second halfword,
      # the opcode, register, displacement, instruction length and PC.
      WORD = "WD"
      SECOND_WORD = "SECOND-WORD"
      OPCODE = "OP"
      REGISTER = "REG"
      DISPLACEMENT = "DISP"
      LENGTH = "ILEN"
      PC = "PC"
      TABLES = %w[COND CASE].freeze
      PRINTERS = %w[FORMAT PRINC].freeze
      NAME_WORD = /\A[A-Z][A-Z0-9-]*\z/
      NEGATIONS = { "=" => "/=", "/=" => "=", "<" => ">=", ">=" => "<", ">" => "<=", "<=" => ">" }.freeze
      TESTS = { "=" => :==, "/=" => :!=, "<" => :<, ">" => :>, "<=" => :<=, ">=" => :>= }.freeze
      # The microcode's register 7 handler and the blocks whose tests give
      # its bounds (Isa::TESTED_BLOCKS); the disassembler's name for a
      # popped operand.
      POP_HANDLER = "QADPDL"
      POP_BLOCK = "QADPDL1"
      INSTANCE_BLOCK = "QADPDLT"
      MAPPED_BLOCK = "QADPDLT-MAPPED"
      POP_NAME = "PDL-POP"
      # The negative-displacement block, whose comparison sends a long
      # branch on.
      LONG_BLOCK = "QBRLZ1"
      # Bound on the address modes' enumeration (2**bits cells), far above
      # the 9-bit one-word and 13-bit extended addresses.
      MAX_ADDRESS_BITS = 16

      module_function

      # The decoder sections, from disass.lisp and the sections the isa
      # table has already read.
      def sections(file, reads:, extensions:, tests:, registers:, fields:, branch:, length:, bits:)
        instruction = function(file, INSTRUCTION)
        word_reads = reads.select { _1.fetch("function") == INSTRUCTION && _1.fetch("word") == WORD }
        read = ->(variable) { first_read(word_reads, variable) }
        operations = operations(file, instruction, narrow: read[OPCODE])
        modes = address_modes(file, function(file, ADDRESS), register: read[REGISTER], displacement: read[DISPLACEMENT],
                                                             extended: extended_layout(file, instruction, bits:), bits:)
        { "operations" => operations,
          "address_modes" => modes,
          "register_7" => register_7(modes, tests:, registers:),
          "extended_address" => extended_address(file, instruction, narrow: read[OPCODE], bits:),
          "long_branch" => long_branch(file, instruction, displacement: read[DISPLACEMENT], extensions:, tests:,
                                                          fields:, branch:, length:, bits:) }
      end

      Function = Data.define(:form, :bound)

      # The DEFUN and the variables it binds: its lambda list and every
      # LET or LET* binding in its body.
      def function(file, name)
        form = Profile.single_call(file, heads: ["DEFUN"], name:, top_level: true)
        unless form.items[2] in LispReader::List[items: Array => parameters, tail: nil]
          raise ExtractError, "#{file.path}:#{form.line}: #{name} has no lambda list"
        end

        lets = nodes(form).flat_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "LET" | "LET*"], LispReader::List[items:], *]] then items
          else []
          end
        end
        bound = [*parameters, *lets].filter_map do |binding|
          case binding
          in LispReader::Sym[name: variable] then variable unless variable.start_with?("&")
          in LispReader::List[items: [LispReader::Sym[name: variable], *]] then variable
          else nil
          end
        end
        Function.new(form:, bound: bound.uniq.freeze)
      end

      def first_read(reads, variable) =
        reads.find { _1.fetch("variable") == variable } ||
        raise(ExtractError, "#{Isa::DISASSEMBLER}: #{INSTRUCTION} reads no #{variable} from #{WORD}")

      # -- Operations -------------------------------------------------------

      def operations(file, fun, narrow:)
        conds = nodes(fun.form).select do |node|
          head?(node, "COND") && node.items.drop(1).any? { opcode_test?(_1) }
        end
        raise ExtractError, "#{file.path}: #{conds.size} CONDs on #{OPCODE} in #{INSTRUCTION}, expected 1" \
          unless conds.size == 1

        { "function" => INSTRUCTION, "opcode" => widening(file, fun, narrow:),
          "entries" => case_table(file, conds.first, fun:) }
      end

      def opcode_test?(clause)
        clause in LispReader::List[items: [LispReader::List[items: [LispReader::Sym, LispReader::Sym[name: OPCODE],
                                                                    LispReader::Int]], *]]
      end

      # The one (IF (< OP n) (SETQ OP (LDB ppss WD))): the opcode is read
      # wider when its narrow value is below n.
      def widening(file, fun, narrow:)
        found = nodes(fun.form).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "IF"],
                                      LispReader::List[items: [LispReader::Sym[name: "<"], LispReader::Sym[name: OPCODE],
                                                               LispReader::Int[value: below]], tail: nil],
                                      LispReader::List[items: [LispReader::Sym[name: "SETQ"], LispReader::Sym[name: OPCODE],
                                                               LispReader::List[items: [LispReader::Sym[name: "LDB"],
                                                                                        LispReader::Int[value: spec],
                                                                                        LispReader::Sym[name: WORD]],
                                                                                tail: nil]],
                                                       tail: nil]],
                              tail: nil]
            wide = Profile.byte_spec(spec)
            { "variable" => OPCODE, "narrow" => narrow.slice("position", "size"),
              "wide" => { "position" => wide.position, "size" => wide.size }, "below" => below,
              "citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{found.size} widenings of #{OPCODE} in #{INSTRUCTION}, expected 1" \
          unless found.size == 1

        found.first
      end

      # -- Tables -----------------------------------------------------------

      # A COND or CASE form as a list of clauses: their conditions and the
      # facts of their bodies. A "<" condition following only "<"
      # conditions on the same variable also gives "from", the previous
      # bound, as the earlier clauses take the values below it.
      def case_table(file, form, fun:)
        clauses = case form
                  in LispReader::List[items: [LispReader::Sym[name: "COND"], *clauses], tail: nil]
                    clauses.map { cond_clause(file, _1, fun:) }
                  in LispReader::List[items: [LispReader::Sym[name: "CASE"], LispReader::Sym[name: variable], *clauses],
                                      tail: nil]
                    clauses.map { case_clause(file, _1, variable:, fun:) }
                  else raise ExtractError, "#{file.path}:#{form.line}: #{form.items.first.name} is not a table"
                  end
        with_ranges(clauses)
      end

      def cond_clause(file, clause, fun:)
        case clause
        in LispReader::List[items: [test, _, *] => items, tail: nil]
          { "when" => conditions(file, test), **facts(file, items.drop(1), fun:), "citation" => file.cite(clause) }
        else raise ExtractError, "#{file.path}:#{clause.line}: COND clause is not (test form...)"
        end
      end

      def case_clause(file, clause, variable:, fun:)
        case clause
        in LispReader::List[items: [LispReader::Int[value:], _, *] => items, tail: nil]
          { "when" => [{ "variable" => variable, "test" => "=", "value" => value }], **facts(file, items.drop(1), fun:),
            "citation" => file.cite(clause) }
        in LispReader::List[items: [LispReader::Sym[name: "T" | "OTHERWISE"], _, *] => items, tail: nil]
          { "when" => [], **facts(file, items.drop(1), fun:), "citation" => file.cite(clause) }
        else raise ExtractError, "#{file.path}:#{clause.line}: CASE clause is not (integer form...) or (T form...)"
        end
      end

      # A test as a list of conditions that all hold: T, (AND test...),
      # (NOT variable), (NULL variable), (ZEROP variable) or a comparison
      # of a variable with an integer.
      def conditions(file, test)
        case test
        in LispReader::Sym[name: "T"] then []
        in LispReader::List[items: [LispReader::Sym[name: "AND"], *tests], tail: nil] if tests.any?
          tests.flat_map { conditions(file, _1) }
        in LispReader::List[items: [LispReader::Sym[name: "NOT" | "NULL"], LispReader::Sym[name:]], tail: nil]
          [{ "variable" => name, "test" => "null" }]
        in LispReader::List[items: [LispReader::Sym[name: "ZEROP"], LispReader::Sym[name:]], tail: nil]
          [{ "variable" => name, "test" => "=", "value" => 0 }]
        in LispReader::List[items: [LispReader::Sym[name: operator], LispReader::Sym[name:], LispReader::Int[value:]],
                            tail: nil] if Isa::COMPARISONS.key?(operator)
          [{ "variable" => name, "test" => Isa::COMPARISONS.fetch(operator), "value" => value }]
        else
          raise ExtractError, "#{file.path}:#{test.line}: test is not T, AND, NOT, NULL, ZEROP or a comparison of a " \
                              "variable with an integer"
        end
      end

      def with_ranges(clauses)
        clauses.each_with_index.map do |clause, index|
          bound = find_bound(clause)
          earlier = clauses.take(index).map { find_bound(_1) }
          next clause unless bound && index.positive? && earlier.all? { _1&.first == bound.first }

          clause.merge("when" => [clause.fetch("when").first.merge("from" => earlier.last.last)])
        end
      end

      # [variable, n] for a clause whose one condition is variable < n, nil
      # for any other clause.
      def find_bound(clause)
        conditions = clause.fetch("when")
        return unless conditions.size == 1 && conditions.first.fetch("test") == "<"

        conditions.first.values_at("variable", "value")
      end

      # The facts of a clause body, nil and false ones left out.
      def facts(file, body, fun:)
        own = body.flat_map { own_nodes(_1) }
        nested = body.flat_map { nested_tables(_1) }
        raise ExtractError, "#{file.path}:#{nested[1].line}: more than one nested table in a clause" if nested.size > 1

        names = own.filter_map { name_list(file, _1) }
        undefined = control_strings(own).any? { _1.match?(/undef/i) }
        sets = assigned(own)
        { "names" => (names unless names.empty?),
          "name" => (operation_name(own, fun:) unless !names.empty? || undefined),
          "address" => (true if own.any? { head?(_1, ADDRESS) }),
          "sets" => (sets unless sets.empty?),
          "offset" => offset(own),
          "index" => index_rule(file, own),
          "undefined" => (true if undefined),
          "cases" => (case_table(file, nested.first, fun:) unless nested.empty?) }.compact
      end

      # node and the nodes inside it, outermost first, not entering quoted
      # data or a nested table.
      def own_nodes(node)
        return [] if table?(node)

        children = node.is_a?(LispReader::List) ? [*node.items, node.tail].compact : []
        [node, *children.flat_map { own_nodes(_1) }]
      end

      def nested_tables(node)
        return [node] if table?(node)
        return [] unless node.is_a?(LispReader::List)

        [*node.items, node.tail].compact.flat_map { nested_tables(_1) }
      end

      def table?(node) = TABLES.any? { head?(node, _1) }

      def name_list(file, node)
        case node
        in LispReader::List[items: [LispReader::Sym[name: "NTH"], index,
                                    LispReader::Prefixed[kind: :quote, form: LispReader::List[items:, tail: nil]]],
                            tail: nil]
          unless items.all?(LispReader::Sym)
            raise ExtractError, "#{file.path}:#{node.line}: NTH of a quoted list that is not all symbols"
          end

          { "index" => variable_or_field(file, index), "names" => items.map(&:name), "citation" => file.cite(node) }
        else nil
        end
      end

      def variable_or_field(file, node)
        case node
        in LispReader::Sym[name:] then name
        in LispReader::List[items: [LispReader::Sym[name: "LDB"], LispReader::Int[value: spec], LispReader::Sym[name:]],
                            tail: nil]
          Profile.byte_spec(spec).then { { "variable" => name, "position" => _1.position, "size" => _1.size } }
        else raise ExtractError, "#{file.path}:#{node.line}: index is not a variable or (LDB ppss variable)"
        end
      end

      def operation_name(own, fun:)
        printed = own.select { |node| PRINTERS.any? { head?(node, _1) } }
        symbol = printed.lazy.flat_map { printed_arguments(_1) }.filter_map do |argument|
          case argument
          in LispReader::Prefixed[kind: :quote, form: LispReader::Sym[name:]] then name
          in LispReader::Sym[name:] then name unless fun.bound.include?(name) || %w[T NIL].include?(name)
          else nil
          end
        end.first
        symbol || control_strings(own).first&.split&.first&.then { _1 if _1.match?(NAME_WORD) }
      end

      # The arguments a FORMAT prints (after its destination and control
      # string) or a PRINC prints.
      def printed_arguments(call) = head?(call, "FORMAT") ? call.items.drop(3) : call.items.drop(1)

      def control_strings(own)
        own.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "FORMAT"], _, LispReader::Str[value:], *]] then value
          else nil
          end
        end
      end

      # The variables the forms assign, in order.
      def assigned(own)
        own.flat_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "SETQ"], *pairs], tail: nil]
            pairs.each_slice(2).filter_map { |variable, _| variable.name if variable.is_a?(LispReader::Sym) }
          else []
          end
        end.uniq
      end

      def offset(own)
        own.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "-"], LispReader::Sym[name:], LispReader::Int[value:]], tail: nil]
            { "variable" => name, "minus" => value }
          else nil
          end
        end.first
      end

      # (+ (LDB ppss variable) (IF condition n 0)): the field, plus n when
      # condition holds, which compares a field with an integer or lists
      # the values of a variable (MEMQ).
      def index_rule(file, own)
        own.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "+"], LispReader::List[items: [LispReader::Sym[name: "LDB"], *]] => field,
                                      LispReader::List[items: [LispReader::Sym[name: "IF"], condition,
                                                               LispReader::Int[value: added], LispReader::Int[value: 0]],
                                                       tail: nil]],
                              tail: nil]
            { "field" => variable_or_field(file, field), "add" => added, "when" => index_condition(file, condition),
              "citation" => file.cite(node) }
          else nil
          end
        end.first
      end

      def index_condition(file, node)
        case node
        in LispReader::List[items: [LispReader::Sym[name: "="], LispReader::List => field, LispReader::Int[value:]], tail: nil]
          variable_or_field(file, field).then { _1.is_a?(Hash) ? _1 : { "variable" => _1 } }
                                        .merge("test" => "=", "value" => value)
        in LispReader::List[items: [LispReader::Sym[name: "MEMQ"], LispReader::Sym[name:],
                                    LispReader::Prefixed[kind: :quote, form: LispReader::List[items:, tail: nil]]],
                            tail: nil] if items.all?(LispReader::Int)
          { "variable" => name, "test" => "in", "values" => items.map(&:value) }
        else raise ExtractError, "#{file.path}:#{node.line}: index condition is not (= (LDB ...) n) or (MEMQ variable '(n ...))"
        end
      end

      # -- Address modes ----------------------------------------------------

      Cell = Data.define(:register, :offset, :displacement, :second_word)

      # Each clause of DISASSEMBLE-ADDRESS's COND, evaluated for every cell:
      # one-word cells are the values of the instruction's displacement
      # field, which holds the register field at its top; extended cells
      # are every register and offset of the extended layout.
      def address_modes(file, fun, register:, displacement:, extended:, bits:)
        # The body is forms that do not mention the operands, the mask and
        # the COND, so the COND sees the operands the cells give it.
        *prelude, masking, cond = fun.form.items.drop(3).drop_while { _1.is_a?(LispReader::Str) }
        unless head?(cond, "COND") && masking && prelude.none? { mentions_operand?(_1) }
          raise ExtractError, "#{file.path}: #{ADDRESS} is not forms without #{REGISTER} or #{DISPLACEMENT}, " \
                                "its mask and its COND"
        end

        clauses = case_table(file, cond, fun:)
        mask = address_mask(file, masking)
        widths = [displacement.fetch("size"), extended.fetch("register_size") + extended.fetch("offset_bits")]
        unless displacement.fetch("position") + displacement.fetch("size") <= bits && widths.all? { _1 <= MAX_ADDRESS_BITS }
          raise ExtractError, "#{file.path}: an address is wider than the #{bits}-bit instruction or " \
                              "#{MAX_ADDRESS_BITS} bits"
        end

        offset_bits = register.fetch("position") - displacement.fetch("position")
        unless offset_bits.positive? && register.fetch("position") + register.fetch("size") ==
                                        displacement.fetch("position") + displacement.fetch("size")
          raise ExtractError, "#{file.path}: #{REGISTER} is not the top of #{DISPLACEMENT} in #{INSTRUCTION}"
        end

        one_word = (0...(1 << displacement.fetch("size"))).map do |value|
          Cell.new(register: value >> offset_bits, offset: value & ((1 << offset_bits) - 1), displacement: value,
                   second_word: nil)
        end
        registers = 0...(1 << extended.fetch("register_size"))
        two_word = registers.flat_map do |reg|
          (0...(1 << extended.fetch("offset_bits"))).map do |offset|
            Cell.new(register: reg, offset:, displacement: offset, second_word: 0)
          end
        end
        { "function" => ADDRESS, "mask" => mask,
          "one_word" => modes(file, clauses, one_word, mask:), "extended" => modes(file, clauses, two_word, mask:) }
      end

      def mentions_operand?(form) = nodes(form).any? { [REGISTER, DISPLACEMENT].include?(_1.name) if _1.is_a?(LispReader::Sym) }

      # The form before the COND: (IF test (SETQ DISP (LOGAND mask DISP))).
      def address_mask(file, node)
        case node
        in LispReader::List[items: [LispReader::Sym[name: "IF"], test,
                                      LispReader::List[items: [LispReader::Sym[name: "SETQ"],
                                                               LispReader::Sym[name: DISPLACEMENT],
                                                               LispReader::List[items: [LispReader::Sym[name: "LOGAND"],
                                                                                        LispReader::Int[value: mask],
                                                                                        LispReader::Sym[name: DISPLACEMENT]],
                                                                                tail: nil]],
                                                       tail: nil]],
                              tail: nil]
          { "when" => conditions(file, test), "mask" => mask, "citation" => file.cite(node) }
        else
          raise ExtractError, "#{file.path}:#{node.line}: the form before #{ADDRESS}'s COND is not " \
                              "(IF test (SETQ #{DISPLACEMENT} (LOGAND mask #{DISPLACEMENT})))"
        end
      end

      # The clause a cell selects, and the index it gives the clause.
      Selection = Data.define(:cell, :clause, :index, :minus)

      # The modes of cells: each register's offsets split into runs that
      # select one clause, then consecutive registers whose runs are the
      # same merged run by run.
      def modes(file, clauses, cells, mask:)
        rows = runs_by_register(cells.map { select_clause(file, clauses, _1, mask:) })
        rows.chunk_while { |(_, a), (_, b)| run_shape(a) == run_shape(b) }.flat_map do |group|
          registers = group.map(&:first)
          # The rows of a group have the same shape, so their i-th runs
          # cover the same offsets and clause.
          group.map(&:last).transpose.map { |runs| mode(file, runs.flatten, clauses, registers:) }
        end
      end

      # [register, runs] in register order, each run the selections of
      # consecutive offsets that select one clause.
      def runs_by_register(selected) =
        selected.group_by { _1.cell.register }.sort.map do |register, row|
          [register, row.sort_by { _1.cell.offset }.chunk_while { _1.clause == _2.clause }.to_a]
        end

      def run_shape(runs) = runs.map { [_1.first.cell.offset, _1.last.cell.offset, _1.first.clause] }

      def select_clause(file, clauses, cell, mask:)
        env = { REGISTER => cell.register, DISPLACEMENT => cell.displacement, SECOND_WORD => cell.second_word }
        env = env.merge(DISPLACEMENT => cell.displacement & mask.fetch("mask")) if holds?(file, mask.fetch("when"), env)
        clause = clauses.index { holds?(file, _1.fetch("when"), env) }
        raise ExtractError, "#{file.path}: no #{ADDRESS} clause takes register #{cell.register} offset #{cell.offset}" \
          unless clause

        offset = clauses[clause]["offset"]
        minus = offset && offset.fetch("variable") == DISPLACEMENT ? offset.fetch("minus") : 0
        Selection.new(cell:, clause:, index: env.fetch(DISPLACEMENT) - minus, minus:)
      end

      def holds?(file, conditions, env)
        conditions.all? do |condition|
          value = env.fetch(condition.fetch("variable")) do
            raise ExtractError, "#{file.path}: #{condition.fetch("variable")} is not an operand of #{ADDRESS}"
          end
          next value.nil? if condition.fetch("test") == "null"
          raise ExtractError, "#{file.path}: #{SECOND_WORD} is compared with an integer" if value.nil?

          value.public_send(TESTS.fetch(condition.fetch("test")), condition.fetch("value"))
        end
      end

      # One merged run: its registers, offsets, the clause's facts and what
      # the clause indexes: the offset or the whole displacement field,
      # less its offset's minus.
      def mode(file, selected, clauses, registers:)
        cells = selected.map(&:cell)
        minus = selected.first.minus
        index = if selected.all? { _1.index == _1.cell.offset - minus } then "offset"
                elsif selected.all? { _1.index == _1.cell.displacement - minus } then "displacement"
                else raise ExtractError, "#{file.path}: a #{ADDRESS} clause indexes neither the offset nor the displacement"
                end
        clause = clauses.fetch(selected.first.clause)
        { "registers" => range(registers), "offsets" => range(cells.map(&:offset)),
          "index" => { "of" => index, "minus" => minus },
          **clause.slice("name", "undefined"), "citation" => clause.fetch("citation") }
      end

      def range(values) = { "from" => values.min, "to" => values.max }

      # -- Register 7 -------------------------------------------------------

      # The microcode's bounds for the register QADCM1 sends to QADPDL: the
      # offset QADPDL1 pops at, the bit QADPDLT sends to the mapped block
      # on, and the offset from which QADPDLT-MAPPED traps; and the same
      # bounds in the disassembler's one-word modes of that register.
      def register_7(modes, tests:, registers:)
        handler = registers.fetch("entries").find { _1.fetch("entry").first == POP_HANDLER }
        raise ExtractError, "#{Isa::MACROCODE}: no QADCM1 entry is #{POP_HANDLER}" unless handler

        register = handler.fetch("value")
        microcode = pop_bounds(tests)
        rows = modes.fetch("one_word").select { _1.dig("registers", "from") <= register && register <= _1.dig("registers", "to") }
        disassembler = { "pop" => rows.find { _1["name"] == POP_NAME }&.dig("offsets", "from"),
                         "mapped_from" => rows.find { _1.dig("index", "minus").positive? }&.dig("offsets", "from"),
                         "undefined_from" => rows.find { _1["undefined"] }&.dig("offsets", "from"),
                         "citations" => rows.map { _1.fetch("citation") }.uniq }
        agree = microcode.slice("pop", "mapped_from", "undefined_from") == disassembler.slice("pop", "mapped_from", "undefined_from")
        { "status" => agree ? "derived" : "unverified", "register" => register, "handler" => handler.slice("entry", "citation"),
          "rule" => "one-word offsets: 0 to mapped_from - 1 select an instance variable, mapped_from to " \
                    "undefined_from - 1 a mapped one, undefined_from to pop - 1 are undefined (the microcode " \
                    "traps) and pop pops the stack; only these bounds are compared, not the index each mode " \
                    "gives (address_modes)",
          "microcode" => microcode, "disassembler" => disassembler, "confirm" => Isa::CONFIRM }
      end

      def pop_bounds(tests)
        test = ->(label, instruction) { tests.find { _1.fetch("label") == label && _1.fetch("instruction").start_with?(instruction) } }
        pop = test[POP_BLOCK, "CALL-NOT-EQUAL"]
        mapped = test[INSTANCE_BLOCK, "JUMP-IF-BIT-SET"]
        undefined = test[MAPPED_BLOCK, "CALL-GREATER-OR-EQUAL"]
        case [pop, mapped, undefined].map { operands(_1) }
        in [[String => register, { constant: Integer => pop_at }, INSTANCE_BLOCK],
            [{ position: Integer => bit, size: 1 }, ^register, MAPPED_BLOCK],
            [^register, { constant: Integer => trap_from }, "TRAP"]]
          { "register" => register, "pop" => pop_at, "mapped_from" => 1 << bit, "undefined_from" => trap_from,
            "citations" => [pop, mapped, undefined].map { _1.fetch("citation") } }
        else
          raise ExtractError, "#{Isa::MACROCODE}: #{POP_BLOCK}, #{INSTANCE_BLOCK} and #{MAPPED_BLOCK} do not test one " \
                              "register against a pop offset, a mapped bit and a trap bound"
        end
      end

      # -- Second halfword --------------------------------------------------

      # The clause ((= ILEN n) ...) that fetches the second halfword.
      def second_word_clause(file, fun)
        found = nodes(fun.form).select do
          _1 in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: "="], LispReader::Sym[name: LENGTH],
                                                                   LispReader::Int], tail: nil], _, *], tail: nil]
        end
        raise ExtractError, "#{file.path}: #{found.size} clauses on #{LENGTH} in #{INSTRUCTION}, expected 1" \
          unless found.size == 1

        found.first
      end

      # The (UNLESS test (SETQ REG (LDB ppss SECOND-WORD) DISP (DPB (LDB
      # ppss SECOND-WORD) ppss (LDB ppss SECOND-WORD)))) in that clause.
      def extended_form(file, fun, bits:)
        clause = second_word_clause(file, fun)
        found = nodes(clause).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "UNLESS"], test,
                                      LispReader::List[items: [LispReader::Sym[name: "SETQ"], LispReader::Sym[name: REGISTER],
                                                               register, LispReader::Sym[name: DISPLACEMENT], offset],
                                                       tail: nil]],
                              tail: nil]
            Extended.new(clause:, form: node, test:, register: second_word_field(file, register, bits:),
                         offset: extended_offset(file, offset, bits:))
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{found.size} extended-address forms in #{INSTRUCTION}, expected 1" \
          unless found.size == 1

        found.first
      end

      # The extended-address form: its clause, the UNLESS, its test and the
      # register and offset fields it reads.
      Extended = Data.define(:clause, :form, :test, :register, :offset)

      def extended_layout(file, fun, bits:)
        extended_form(file, fun, bits:).then do
          { "register_size" => _1.register.fetch("size"), "offset_bits" => offset_bits(_1.offset) }
        end
      end

      def extended_address(file, fun, narrow:, bits:)
        extended = extended_form(file, fun, bits:)
        test = extended.test
        length = conditions(file, extended.clause.items.first)
        negated = conditions(file, test).map do |condition|
          unless condition.fetch("variable") == OPCODE && NEGATIONS.key?(condition.fetch("test"))
            raise ExtractError, "#{file.path}:#{test.line}: extended-address test is not a comparison of #{OPCODE}"
          end

          condition.merge("test" => NEGATIONS.fetch(condition.fetch("test")), **narrow.slice("position", "size"))
        end
        { "when" => length + negated, "register" => extended.register, "offset" => extended.offset,
          "offset_bits" => offset_bits(extended.offset), **pc_advance(file, extended.clause),
          "citation" => file.cite(extended.form),
          "rule" => "when a two-halfword instruction's narrow opcode passes the test, its source address is the " \
                    "second halfword's register field and the offset assembled from the listed fields, each placed " \
                    "at its offset_position" }
      end

      def second_word_field(file, node, bits:)
        case node
        in LispReader::List[items: [LispReader::Sym[name: "LDB"], LispReader::Int[value: spec],
                                    LispReader::Sym[name: SECOND_WORD]], tail: nil]
          field = Profile.byte_spec(spec)
          unless field.position + field.size <= bits
            raise ExtractError, "#{file.path}:#{node.line}: #{SECOND_WORD} field passes the #{bits}-bit halfword"
          end

          { "position" => field.position, "size" => field.size }
        else raise ExtractError, "#{file.path}:#{node.line}: not (LDB ppss #{SECOND_WORD})"
        end
      end

      # (DPB high ppss low): low at offset bit 0, high deposited at ppss.
      def extended_offset(file, node, bits:)
        case node
        in LispReader::List[items: [LispReader::Sym[name: "DPB"], high, LispReader::Int[value: spec], low], tail: nil]
          low_field = second_word_field(file, low, bits:)
          high_field = second_word_field(file, high, bits:)
          at = Profile.byte_spec(spec)
          unless at.size == high_field.fetch("size") && at.position >= low_field.fetch("size")
            raise ExtractError, "#{file.path}:#{node.line}: the extended offset's fields overlap or do not fit"
          end

          [low_field.merge("offset_position" => 0), high_field.merge("offset_position" => at.position)]
        else raise ExtractError, "#{file.path}:#{node.line}: extended offset is not (DPB field ppss field)"
        end
      end

      def offset_bits(parts) = parts.map { _1.fetch("offset_position") + _1.fetch("size") }.max

      # The halfwords the PC advances by before the second halfword is read:
      # the one (INCF PC [n]) of the clause.
      def pc_advance(file, clause)
        found = nodes(clause).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "INCF"], LispReader::Sym[name: PC]], tail: nil]
            { "pc_advance" => 1, "advance_citation" => file.cite(node) }
          in LispReader::List[items: [LispReader::Sym[name: "INCF"], LispReader::Sym[name: PC], LispReader::Int[value:]],
                              tail: nil]
            { "pc_advance" => value, "advance_citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}:#{clause.line}: #{found.size} increments of #{PC}, expected 1" \
          unless found.size == 1

        found.first
      end

      # -- Long branch ------------------------------------------------------

      def long_branch(file, fun, displacement:, extensions:, tests:, fields:, branch:, length:, bits:)
        form, marker, short, long = branch_split(file, fun)
        value = marker & ((1 << displacement.fetch("size")) - 1)
        word = long_word(file, long, extensions:, bits:)
        in_length = length.fetch("entries").select do |entry|
          entry.fetch("halfwords") == 2 &&
            entry.fetch("when").any? { _1.fetch("variable") == DISPLACEMENT && _1.fetch("test") == "=" && _1.fetch("value") == value }
        end
        microcode = long_bound(tests, fields:, branch:)
        agree = in_length.size == 1 && microcode.fetch("long_from") == value
        { "status" => agree ? "derived" : "unverified",
          "displacement" => { "value" => value, "sign_extended" => marker, "citation" => file.cite(form) },
          "second_word" => word,
          "short_target" => { "pc_advance" => 0, **target_addend(file, short) },
          "long_target" => { **pc_advance(file, second_word_clause(file, fun)), **target_addend(file, long) },
          "rule" => "a branch whose one-word displacement is value (sign_extended once extended) is long: its " \
                    "displacement is the whole second halfword, negative from negative_from; a branch goes to " \
                    "PC + pc_advance + displacement + addend, PC being the instruction's first halfword; status covers the marker, compared " \
                    "with instruction_length and the microcode, not the targets or the sign",
          "instruction_length" => in_length.map { _1.fetch("citation") },
          "microcode" => microcode, "confirm" => Isa::CONFIRM }
      end

      # The one (IF (NEQ DISP marker) short long...).
      def branch_split(file, fun)
        found = nodes(fun.form).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "IF"],
                                      LispReader::List[items: [LispReader::Sym[name: "NEQ"], LispReader::Sym[name: DISPLACEMENT],
                                                               LispReader::Int[value: marker]], tail: nil],
                                      short, *long], tail: nil] if long.any?
            [node, marker, short, long]
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{found.size} long-branch tests in #{INSTRUCTION}, expected 1" \
          unless found.size == 1

        found.first
      end

      # The long branch takes the whole second halfword, (SETQ DISP
      # SECOND-WORD), and sign-extends it from the halfword's top bit.
      def long_word(file, long, extensions:, bits:)
        takes = long.flat_map { nodes(_1) }.count do
          _1 in LispReader::List[items: [LispReader::Sym[name: "SETQ"], LispReader::Sym[name: DISPLACEMENT],
                                         LispReader::Sym[name: SECOND_WORD]], tail: nil]
        end
        raise ExtractError, "#{file.path}: the long branch does not take #{SECOND_WORD} whole" unless takes == 1

        sign = extensions.fetch("entries").select do
          _1.fetch("variable") == DISPLACEMENT && _1.fetch("or_mask") == -(1 << (bits - 1)) && %w[> >=].include?(_1.fetch("test"))
        end
        raise ExtractError, "#{file.path}: #{sign.size} sign extensions of a #{bits}-bit #{DISPLACEMENT}, expected 1" \
          unless sign.size == 1

        entry = sign.first
        threshold = entry.fetch("threshold")
        { "bits" => bits, "negative_from" => entry.fetch("test") == ">" ? threshold + 1 : threshold,
          "citation" => entry.fetch("citation") }
      end

      def target_addend(file, forms)
        found = Array(forms).flat_map { nodes(_1) }.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "+"], LispReader::Sym[name: PC], LispReader::Sym[name: DISPLACEMENT],
                                      LispReader::Int[value:]], tail: nil]
            { "addend" => value, "citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{found.size} branch targets (+ #{PC} #{DISPLACEMENT} n), expected 1" \
          unless found.size == 1

        found.first
      end

      # QBRLZ1's comparison of the branch register with a constant: the
      # branch is long from that constant up. The register holds the field
      # it was loaded from, whose bits from shift up are the displacement.
      def long_bound(tests, fields:, branch:)
        register, source = branch.fetch("microcode").values_at("register", "loaded_from")
        test = tests.find { _1.fetch("label") == LONG_BLOCK && _1.fetch("instruction").include?("LESS-THAN") }
        unless operands(test) in [^register, { constant: Integer => constant }]
          raise ExtractError, "#{Isa::MACROCODE}: #{LONG_BLOCK} does not compare #{register} with a constant"
        end

        field, adr = [source, Isa::ADR_FIELD].map do |name|
          fields.fetch("entries").find { _1.fetch("name") == name } ||
            raise(ExtractError, "#{Isa::PARAMETERS}: #{name} is not defined")
        end
        shift = (adr.fetch("position") - field.fetch("position")) % Isa::MAX_WORD_BITS
        unless shift + adr.fetch("size") <= field.fetch("size")
          raise ExtractError, "#{Isa::MACROCODE}: #{source} does not hold #{Isa::ADR_FIELD}"
        end
        # The bits below the displacement are not the displacement's, so
        # the bound must not depend on them.
        unless (constant & ((1 << shift) - 1)).zero?
          raise ExtractError, "#{Isa::MACROCODE}: #{LONG_BLOCK} compares #{register} with #{constant}, which sets " \
                              "bits below #{Isa::ADR_FIELD}"
        end

        { "label" => LONG_BLOCK, "register" => register, "constant" => constant, "shift" => shift,
          "long_from" => constant >> shift, "citation" => test.fetch("citation") }
      end

      # -- Shared -----------------------------------------------------------

      # A microcode test's operands with symbol keys, for matching; nil
      # without the test.
      def operands(test) = test&.fetch("operands")&.map { _1.is_a?(Hash) ? _1.transform_keys(&:to_sym) : _1 }

      def nodes(form) = Profile.to_enum(:each_node, form).map { |node, _plain| node }

      def head?(node, name)
        node in LispReader::List[items: [LispReader::Sym[name: ^name], *]]
      end
    end
  end
end
