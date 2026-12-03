# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The isa table: the macroinstruction format, from six release files
    # (docs/source-map.md). Each section reads one kind of form:
    #
    # * Microcode (uc-parameters.lisp, uc-macrocode.lisp). Each file is one
    #   (SETQ name '(...)) whose items the microcode assembler processes in
    #   order (CONS-LAP-PASS1 in sys/sys/cadrlp.lisp). Profile.microcode_items
    #   takes the items as that assembler takes them for the CADR: a feature
    #   conditional keeps its form when the feature is CADR (present) or
    #   LAMBDA (absent), any other feature is refused, and everything from a
    #   (BEGIN-COMMENT ...) through the next (END-COMMENT) is dropped.
    #   - fields: every (DEF-BIT-FIELD-IN-REG name size position register)
    #     whose register mentions M-INST-BUFFER, the macroinstruction
    #     buffer. cadrlp.lisp defines the argument order: size, then
    #     position.
    #   - opcodes, registers, branches: the dispatch tables OPDTB, QADCM1
    #     and BRDTAB. A table is (START-DISPATCH bits ...), its label, then
    #     2**bits entry forms up to (END-DISPATCH); the i-th entry is taken
    #     for field value i. Each entry is recorded as the symbols it holds
    #     (its target and dispatch flags). OPDTB dispatches on M-INST-OP,
    #     QADCM1 on M-INST-REGISTER and BRDTAB on M-INST-SUB-OPCODE; each
    #     table's bit count must match its field's size.
    # * The compiler (defmic.lisp, qclap.lisp).
    #   - lap_symbols: every top-level (DEFPROP symbol value QLVAL), the
    #     value LAP adds into an instruction for the symbol (opcodes,
    #     sub-opcodes, source address types, destinations). Each is also
    #     split into the microcode fields that lie in an instruction.
    #   - destination_field: (DEFCONST %%MACRO-DEST-FIELD ppss), checked
    #     against M-INST-DEST.
    #   - branch_conditions: the quoted alist ((condition state pop) .
    #     value) searched by ASSOC-EQUAL in QB2, the branch assembler; each
    #     value is also given as its M-INST-SUB-OPCODE.
    #   - required_destinations: the quoted list of (instruction
    #     destination...) in the DEFVAR MISC-INSTRUCTION-REQUIRED-
    #     DESTINATION-ALIST; each destination must be a LAP symbol.
    # * The disassembler and loader (disass.lisp, qfasl.lisp).
    #   - disassembler_fields: every (SETQ ... var (LDB ppss word) ...) pair
    #     in DISASSEMBLE-INSTRUCTION and FEF-INSTRUCTION-LENGTH, in the
    #     order found. The condition under which a read happens is not
    #     recorded; the citation gives its line.
    #   - instruction_length: the clauses of the COND in
    #     FEF-INSTRUCTION-LENGTH, each a conjunction of (test variable
    #     value) comparisons and the length in halfwords.
    #   - sign_extensions: every (IF (test var threshold) (SETQ var (LOGIOR
    #     mask var))) in DISASSEMBLE-INSTRUCTION.
    #   - misc_encoding (derived): MISC and MISC1 from lap_symbols, their
    #     OPDTB entries, and the one (IF (BIT-TEST mask var) (SETQ number (+
    #     number extension))) in DISASSEMBLE-INSTRUCTION.
    # * instruction (derived): the instruction width, the end of the
    #   highest field the disassembler reads from an instruction word.
    # * microcode_tests: the conditional transfers in the microcode blocks
    #   of TESTED_BLOCKS, a block being the items from its label to the
    #   next label.
    # * branch_displacement (derived): where a one-word branch displacement
    #   (a value of M-INST-ADR) turns negative, read twice. Microcode: the
    #   one dispatch on BRDTAB executes the next item, ((register) field),
    #   and QBRALW's first conditional transfer tests one bit of that
    #   register; the field's extraction rotates the buffer, so register
    #   bit b is buffer bit (field position + b) mod 32, which must be the
    #   displacement's top bit. Disassembler: the sign extension whose mask
    #   sets every bit above the displacement. Unverified when they differ.
    # * operations, address_modes, register_7, extended_address,
    #   long_branch: the disassembler read as decoder tables (Disassembly).
    #
    # Symbols are matched by name whatever their package.
    module Isa
      DEFMIC = "sys/cold/defmic.lisp"
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      MACROCODE = "sys/ucadr/uc-macrocode.lisp"
      DISASSEMBLER = "sys/sys2/disass.lisp"
      ASSEMBLER = "sys/sys/qclap.lisp"
      LOADER = "sys/sys/qfasl.lisp"
      # The microcode assembler reads in base 8 (ASSEMBLE in
      # sys/sys/cadrlp.lisp); uc-macrocode.lisp has no Base attribute.
      SOURCES = { DEFMIC => {}, PARAMETERS => { base: 8 }, MACROCODE => { base: 8 },
                  DISASSEMBLER => {}, ASSEMBLER => {}, LOADER => {} }.freeze
      INSTRUCTION_BUFFER = "M-INST-BUFFER"
      OPCODE_FIELD = "M-INST-OP"
      REGISTER_FIELD = "M-INST-REGISTER"
      DEST_FIELD = "M-INST-DEST"
      SUB_OPCODE_FIELD = "M-INST-SUB-OPCODE"
      ADR_FIELD = "M-INST-ADR"
      DEST_CONSTANT = "%%MACRO-DEST-FIELD"
      REQUIRED_DESTINATIONS = "MISC-INSTRUCTION-REQUIRED-DESTINATION-ALIST"
      DISASSEMBLE = "DISASSEMBLE-INSTRUCTION"
      LENGTH = "FEF-INSTRUCTION-LENGTH"
      BRANCH_ASSEMBLER = "QB2"
      BRANCH_DISPATCH = "BRDTAB"
      BRANCH_HANDLER = "QBRALW"
      # The blocks whose tests microcode_tests records: the taken branch
      # and its negative and long displacement block, then the register 7
      # operand handler and its instance-variable blocks.
      TESTED_BLOCKS = %w[QBRALW QBRLZ1 QADPDL1 QADPDLT QADPDLT-MAPPED].freeze
      # A microcode conditional transfer: jump, call or return on a bit
      # test or a comparison.
      CONDITIONAL = /\A(?:CALL|JUMP|POPJ)(?:-XCT-NEXT)?-(?:IF-BIT-SET|IF-BIT-CLEAR|EQUAL|NOT-EQUAL|LESS-THAN|
                     GREATER-THAN|LESS-OR-EQUAL|GREATER-OR-EQUAL)(?:-XCT-NEXT)?\z/x
      # The disassembler's variable holding the instruction word.
      INSTRUCTION_WORD = "WD"
      # The microcode handlers of the two misc opcodes, named like their
      # LAP symbols.
      MISC_HANDLERS = %w[MISC MISC1].freeze
      MAX_DISPATCH_BITS = 8
      MAX_WORD_BITS = 32
      # Comparison functions by symbol name: the three Lisp Machine
      # characters read as the symbols not-equal, less-or-equal and
      # greater-or-equal (LM::LispReader).
      COMPARISONS = { "=" => "=", "<" => "<", ">" => ">", "\x1a" => "/=", "\x1c" => "<=", "\x1d" => ">=" }.freeze
      CONFIRM = "E2: compare our disassembly with the guest's DISASSEMBLE on a FEF corpus " \
                "in the booted LOD2 world"

      module_function

      # The table's sections, in a fixed order, from the files in SOURCES.
      def extract(*files)
        by_path = files.to_h { [_1.path, _1] }
        file = ->(path) { by_path.fetch(path) { raise ExtractError, "#{path} was not read" } }
        fields = fields(file[PARAMETERS])
        reads = disassembler_fields(file[DISASSEMBLER], DISASSEMBLE) + disassembler_fields(file[LOADER], LENGTH)
        instruction = instruction(reads)
        layout = fields.select { _1.fetch("position") + _1.fetch("size") <= instruction.fetch("bits") }
        decoder = Decoder.new(layout:, bits: instruction.fetch("bits"))
        items = Profile.microcode_items(file[MACROCODE])
        opcodes = dispatch(file[MACROCODE], items, "OPDTB", field: field(fields, OPCODE_FIELD))
        lap = lap_symbols(file[DEFMIC], decoder)
        tests = microcode_tests(file[MACROCODE], items)
        extensions = sign_extensions(file[DISASSEMBLER])
        registers = dispatch(file[MACROCODE], items, "QADCM1", field: field(fields, REGISTER_FIELD))
        length = instruction_length(file[LOADER])
        branch = branch_displacement(file[MACROCODE], items, tests:, extensions:, fields:)
        { "instruction" => instruction,
          "fields" => { "form" => "DEF-BIT-FIELD-IN-REG", "register" => INSTRUCTION_BUFFER, "entries" => fields },
          "destination_field" => destination_field(file[DEFMIC], field(fields, DEST_FIELD)),
          "disassembler_fields" => { "form" => "LDB", "entries" => reads },
          "opcodes" => opcodes,
          "registers" => registers,
          "branches" => dispatch(file[MACROCODE], items, BRANCH_DISPATCH, field: field(fields, SUB_OPCODE_FIELD)),
          "microcode_tests" => { "blocks" => TESTED_BLOCKS, "entries" => tests },
          "instruction_length" => length,
          "lap_symbols" => { "form" => "DEFPROP QLVAL", "entries" => lap },
          "branch_conditions" => branch_conditions(file[ASSEMBLER], decoder, sub_opcode: field(fields, SUB_OPCODE_FIELD)),
          "sign_extensions" => extensions,
          "branch_displacement" => branch,
          "misc_encoding" => misc_encoding(file[DISASSEMBLER], lap:, opcodes:, adr: field(fields, ADR_FIELD), decoder:),
          "required_destinations" => required_destinations(file[DEFMIC], lap:, dest: field(fields, DEST_FIELD)),
          **Disassembly.sections(file[DISASSEMBLER], reads:, extensions:, tests:, registers:,
                                                     fields: { "entries" => fields }, branch:, length:,
                                                     bits: instruction.fetch("bits")) }
      end

      # Splits a word into the instruction fields.
      Decoder = Data.define(:layout, :bits) do
        def max = (1 << bits) - 1

        def decode(value) =
          layout.to_h { [_1.fetch("name"), (value >> _1.fetch("position")) & ((1 << _1.fetch("size")) - 1)] }
      end

      def field(fields, name) =
        fields.find { _1.fetch("name") == name } || raise(ExtractError, "#{PARAMETERS}: #{name} is not defined")

      # -- Microcode --------------------------------------------------------

      def fields(file)
        forms = Profile.microcode_items(file).select do |item|
          head?(item, "DEF-BIT-FIELD-IN-REG") && nodes(item).any? { _1 in LispReader::Sym[name: INSTRUCTION_BUFFER] }
        end
        entries = forms.map do |form|
          case form
          in LispReader::List[items: [_, LispReader::Sym => name, LispReader::Int[value: ^(1..MAX_WORD_BITS)] => size,
                                      LispReader::Int[value: ^(0...MAX_WORD_BITS)] => position, _], tail: nil]
            { "name" => name.name, "position" => position.value, "size" => size.value, "citation" => file.cite(form) }
          else
            raise ExtractError, "#{file.path}:#{form.line}: DEF-BIT-FIELD-IN-REG is not (name size position register) " \
                                "with size 1..#{MAX_WORD_BITS} and position 0..#{MAX_WORD_BITS - 1}"
          end
        end
        raise ExtractError, "#{file.path}: no field of #{INSTRUCTION_BUFFER}" if entries.empty?

        mark_repeated(entries, file:, key: "name")
      end

      # The dispatch table labelled label among items, one entry per value
      # of field.
      def dispatch(file, items, label, field:)
        at = items.each_index.select { items[_1] in LispReader::Sym[name: ^label] }
        raise ExtractError, "#{file.path}: #{at.size} labels #{label}, expected 1" unless at.size == 1

        start = at.first.positive? ? items[at.first - 1] : nil
        bits = case start
               in LispReader::List[items: [LispReader::Sym[name: "START-DISPATCH"],
                                           LispReader::Int[value: ^(1..MAX_DISPATCH_BITS) => bits], *]] then bits
               else raise ExtractError, "#{file.path}: #{label} does not follow (START-DISPATCH bits ...)"
               end
        rest = items.drop(at.first + 1)
        entries = rest.take_while { !head?(_1, "END-DISPATCH") }
        unless entries.size == 1 << bits && entries.size < rest.size
          raise ExtractError, "#{file.path}: #{label} is not #{1 << bits} entries closed by (END-DISPATCH)"
        end
        unless bits == field.fetch("size")
          raise ExtractError, "#{file.path}: #{label} dispatches on #{bits} bits, #{field.fetch("name")} has " \
                              "#{field.fetch("size")}"
        end

        { "dispatch" => label, "field" => field.fetch("name"), "citation" => file.cite(items[at.first]),
          "entries" => entries.each_with_index.map { |entry, index| dispatch_entry(file, entry, index, label:) } }
      end

      def dispatch_entry(file, entry, index, label:)
        unless symbol_list?(entry, min: 1)
          raise ExtractError, "#{file.path}:#{entry.line}: #{label} entry is not a list of symbols"
        end

        { "value" => index, "entry" => entry.items.map(&:name), "citation" => file.cite(entry) }
      end

      # -- Compiler ---------------------------------------------------------

      def lap_symbols(file, decoder)
        forms = Profile.top_level_forms(file, what: "DEFPROP QLVAL") do
          _1 in LispReader::List[items: [LispReader::Sym[name: "DEFPROP"], _, _, LispReader::Sym[name: "QLVAL"]]]
        end
        entries = forms.map do |form|
          case form
          in LispReader::List[items: [_, LispReader::Sym => name, LispReader::Int[value: ^(0..decoder.max) => value], _],
                              tail: nil]
            { "name" => name.name, "value" => value, "fields" => decoder.decode(value), "citation" => file.cite(form) }
          else
            raise ExtractError, "#{file.path}:#{form.line}: DEFPROP QLVAL value is not an instruction word"
          end
        end
        raise ExtractError, "#{file.path}: no DEFPROP QLVAL forms" if entries.empty?

        mark_repeated(entries, file:, key: "name")
      end

      def destination_field(file, dest)
        call = Profile.single_call(file, heads: ["DEFCONST"], name: DEST_CONSTANT, top_level: true)
        unless call in LispReader::List[items: [_, _, LispReader::Int => value], tail: nil]
          raise ExtractError, "#{file.path}:#{call.line}: #{DEST_CONSTANT} is not (DEFCONST name ppss)"
        end

        spec = Profile.byte_spec(value.value)
        entry = { "name" => DEST_CONSTANT, "value" => value.value, "position" => spec.position, "size" => spec.size,
                  "citation" => file.cite(call) }
        return entry if dest.values_at("position", "size") == [spec.position, spec.size]

        entry.merge("status" => "unverified", "conflicts_with" => [dest.slice("name", "citation")], "confirm" => CONFIRM)
      end

      def branch_conditions(file, decoder, sub_opcode:)
        alists = nodes(defun(file, BRANCH_ASSEMBLER)).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "ASSOC-EQUAL"], _,
                                      LispReader::Prefixed[kind: :quote, form: LispReader::List[tail: nil] => alist]],
                              tail: nil]
            alist
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{alists.size} quoted ASSOC-EQUAL alists in #{BRANCH_ASSEMBLER}, expected 1" \
          unless alists.size == 1

        entries = alists.first.items.map do |pair|
          case pair
          in LispReader::List[items: [LispReader::List[items: [LispReader::Sym => condition, LispReader::Sym => state,
                                                               LispReader::Sym => pop], tail: nil]],
                              tail: LispReader::Int[value: ^(0..decoder.max) => value]]
            { "condition" => condition.name, "state" => state.name, "pop" => pop.name, "value" => value,
              sub_opcode.fetch("name") => decoder.decode(value).fetch(sub_opcode.fetch("name")), "citation" => file.cite(pair) }
          else
            raise ExtractError, "#{file.path}:#{pair.line}: branch condition is not ((condition state pop) . word)"
          end
        end
        { "function" => BRANCH_ASSEMBLER, "entries" => entries }
      end

      def required_destinations(file, lap:, dest:)
        list = Profile.defconst_list(file, REQUIRED_DESTINATIONS, heads: ["DEFVAR"])
        values = lap.to_h { [_1.fetch("name"), _1.fetch("value")] }
        entries = list.items.map do |item|
          unless symbol_list?(item, min: 2)
            raise ExtractError, "#{file.path}:#{item.line}: #{REQUIRED_DESTINATIONS} entry is not (instruction dest...)"
          end

          instruction, *destinations = item.items
          names = destinations.map(&:name)
          unknown = names.reject { values.key?(_1) }
          raise ExtractError, "#{file.path}:#{item.line}: #{unknown.join(" ")} not a LAP symbol" unless unknown.empty?

          codes = names.map { (values.fetch(_1) >> dest.fetch("position")) & ((1 << dest.fetch("size")) - 1) }
          { "instruction" => instruction.name, "destinations" => names, "codes" => codes.uniq.sort,
            "citation" => file.cite(item) }
        end
        { "list" => REQUIRED_DESTINATIONS, "citation" => file.cite(list), "entries" => entries }
      end

      # -- Disassembler and loader ------------------------------------------

      def disassembler_fields(file, function)
        nodes(defun(file, function)).flat_map do |node|
          next [] unless node in LispReader::List[items: [LispReader::Sym[name: "SETQ"], *pairs], tail: nil]

          pairs.each_slice(2).filter_map do |variable, value|
            next unless variable.is_a?(LispReader::Sym) &&
                        value in LispReader::List[items: [LispReader::Sym[name: "LDB"], LispReader::Int => spec,
                                                          LispReader::Sym => word], tail: nil]

            Profile.byte_spec(spec.value).then do
              { "function" => function, "variable" => variable.name, "word" => word.name, "position" => _1.position,
                "size" => _1.size, "citation" => file.cite(value) }
            end
          end
        end
      end

      def instruction(reads)
        word = reads.select { _1.fetch("word") == INSTRUCTION_WORD }
        raise ExtractError, "#{DISASSEMBLER}: no field read from #{INSTRUCTION_WORD}" if word.empty?

        ends = word.map { _1.fetch("position") + _1.fetch("size") }
        bits = ends.max
        raise ExtractError, "#{DISASSEMBLER}: an instruction field ends at bit #{bits}" unless bits <= MAX_WORD_BITS

        { "status" => "derived", "bits" => bits,
          "rule" => "the end of the highest field the disassembler reads from an instruction word " \
                    "(#{INSTRUCTION_WORD})",
          "derived_from" => word.zip(ends).select { _2 == bits }.map { _1.first.slice("variable", "citation") },
          "confirm" => CONFIRM }
      end

      # Each comparison also gives the field its variable holds: the
      # variable must be read by exactly one LDB in the function.
      def instruction_length(file)
        conds = nodes(defun(file, LENGTH)).select { head?(_1, "COND") }
        raise ExtractError, "#{file.path}: #{conds.size} CONDs in #{LENGTH}, expected 1" unless conds.size == 1

        reads = disassembler_fields(file, LENGTH).group_by { _1.fetch("variable") }
        compare = lambda do |test|
          comparison(file, test).then do |found|
            read = reads.fetch(found.fetch("variable"), [])
            unless read.size == 1
              raise ExtractError, "#{file.path}:#{test.line}: #{found.fetch("variable")} is read by #{read.size} LDBs " \
                                  "in #{LENGTH}, expected 1"
            end

            found.merge(read.first.slice("word", "position", "size"))
          end
        end
        clauses = conds.first.items.drop(1).map do |clause|
          case clause
          in LispReader::List[items: [LispReader::Sym[name: "T"], LispReader::Int[value: 1..2 => length]], tail: nil]
            { "when" => [], "halfwords" => length, "citation" => file.cite(clause) }
          in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: "AND"], *tests], tail: nil],
                                      LispReader::Int[value: 1..2 => length]], tail: nil]
            { "when" => tests.map(&compare), "halfwords" => length, "citation" => file.cite(clause) }
          else raise ExtractError, "#{file.path}:#{clause.line}: #{LENGTH} clause is not (test halfwords)"
          end
        end
        { "function" => LENGTH, "entries" => clauses }
      end

      def sign_extensions(file)
        entries = nodes(defun(file, DISASSEMBLE)).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "IF"],
                                      LispReader::List[items: [LispReader::Sym[name: test], LispReader::Sym[name: variable],
                                                               LispReader::Int[value: threshold]], tail: nil],
                                      LispReader::List[items: [LispReader::Sym[name: "SETQ"], LispReader::Sym[name: ^variable],
                                                               LispReader::List[items: [LispReader::Sym[name: "LOGIOR"],
                                                                                        LispReader::Int[value: mask],
                                                                                        LispReader::Sym[name: ^variable]],
                                                                                tail: nil]],
                                                       tail: nil]],
                              tail: nil] if COMPARISONS.key?(test)
            { "variable" => variable, "test" => COMPARISONS.fetch(test), "threshold" => threshold, "or_mask" => mask,
              "citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}: no sign extension in #{DISASSEMBLE}" if entries.empty?

        { "function" => DISASSEMBLE, "entries" => entries }
      end

      # Each conditional transfer in the TESTED_BLOCKS: the block's label,
      # the transfer, and the operands after it (registers and targets by
      # name, {"constant"} for an A-CONSTANT, {"position", "size"} for a
      # BYTE-FIELD).
      def microcode_tests(file, items)
        TESTED_BLOCKS.flat_map do |label|
          at = items.each_index.select { items[_1] in LispReader::Sym[name: ^label] }
          raise ExtractError, "#{file.path}: #{at.size} labels #{label}, expected 1" unless at.size == 1

          block = items.drop(at.first + 1).take_while { !_1.is_a?(LispReader::Sym) }
          block.filter_map do |item|
            parts = item.is_a?(LispReader::List) ? item.items : []
            transfer = parts.index { _1 in LispReader::Sym[name: CONDITIONAL] }
            next unless transfer

            { "label" => label, "instruction" => parts[transfer].name,
              "operands" => parts.drop(transfer + 1).map { microcode_operand(file, _1) }, "citation" => file.cite(item) }
          end
        end
      end

      def microcode_operand(file, node)
        case node
        in LispReader::Int[value:] then value
        in LispReader::Sym[name:] then name
        in LispReader::List[items: [LispReader::Sym[name: "A-CONSTANT"], value], tail: nil]
          { "constant" => microcode_operand(file, value) }
        in LispReader::List[items: [LispReader::Sym[name: "BYTE-FIELD"], *]]
          byte_field(file, node)
        in LispReader::List[items: [LispReader::Sym[name:], *args], tail: nil]
          { "form" => name, "args" => args.map { microcode_operand(file, _1) } }
        else raise ExtractError, "#{file.path}:#{node.line}: microcode operand is not a symbol, integer or form"
        end
      end

      def byte_field(file, node)
        case node
        in LispReader::List[items: [_, LispReader::Int[value: ^(1..MAX_WORD_BITS) => size],
                                    LispReader::Int[value: ^(0...MAX_WORD_BITS) => position]], tail: nil]
          { "position" => position, "size" => size }
        else
          raise ExtractError, "#{file.path}:#{node.line}: BYTE-FIELD is not (BYTE-FIELD size position) " \
                              "with size 1..#{MAX_WORD_BITS} and position 0..#{MAX_WORD_BITS - 1}"
        end
      end

      def branch_displacement(file, items, tests:, extensions:, fields:)
        adr = field(fields, ADR_FIELD)
        microcode = branch_sign_test(file, items, tests:, fields:, adr:)
        disassembler = displacement_extension(extensions, adr:)
        agree = microcode.fetch("negative_from") == disassembler.fetch("negative_from")
        { "status" => agree ? "derived" : "unverified", "field" => ADR_FIELD,
          "rule" => "a displacement is negative from negative_from up; microcode: 2**displacement_bit, the " \
                    "displacement bit that the bit test at label reads in register (loaded from loaded_from); " \
                    "disassembler: the first value its sign extension's test accepts",
          "microcode" => microcode, "disassembler" => disassembler, "confirm" => CONFIRM }
      end

      def branch_sign_test(file, items, tests:, fields:, adr:)
        source, register, load = branch_register(file, items, fields)
        test = tests.find { _1.fetch("label") == BRANCH_HANDLER }
        byte, tested = test&.fetch("operands")
        is_bit_test = test&.fetch("instruction") == "CALL-IF-BIT-SET" && byte.is_a?(Hash) && byte.fetch("size") == 1
        unless is_bit_test && tested == register && byte.fetch("position") < source.fetch("size")
          raise ExtractError, "#{file.path}: the first test in #{BRANCH_HANDLER} is not a bit test of #{register} " \
                              "within #{source.fetch("name")}"
        end

        bit = byte.fetch("position")
        # Bit b of the register is buffer bit (position + b) mod 32.
        displacement_bit = ((source.fetch("position") + bit) % MAX_WORD_BITS) - adr.fetch("position")
        unless displacement_bit == adr.fetch("size") - 1
          raise ExtractError, "#{file.path}: #{BRANCH_HANDLER} tests bit #{bit} of #{source.fetch("name")}, " \
                              "not the top bit of #{ADR_FIELD}"
        end

        { "negative_from" => 1 << displacement_bit, "displacement_bit" => displacement_bit, "label" => BRANCH_HANDLER,
          "register" => register, "bit" => bit, "loaded_from" => source.fetch("name"),
          "load_citation" => file.cite(load), "citation" => test.fetch("citation") }
      end

      # The instruction field, register and item of the one load that the
      # dispatch on BRDTAB executes with it.
      def branch_register(file, items, fields)
        at = items.each_index.select do
          items[_1] in LispReader::List[items: [LispReader::Sym[name: "DISPATCH-XCT-NEXT"], _,
                                                LispReader::Sym[name: BRANCH_DISPATCH]], tail: nil]
        end
        raise ExtractError, "#{file.path}: #{at.size} dispatches on #{BRANCH_DISPATCH}, expected 1" unless at.size == 1

        load = items[at.first + 1]
        case load
        in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: register]], tail: nil],
                                    LispReader::Sym[name: source]], tail: nil]
          [field(fields, source), register, load]
        else
          raise ExtractError, "#{file.path}: the #{BRANCH_DISPATCH} dispatch does not load a register from an " \
                              "instruction field"
        end
      end

      # The one sign extension whose mask sets every bit above the
      # displacement, with the first value its test accepts.
      def displacement_extension(extensions, adr:)
        mask = -(1 << (adr.fetch("size") - 1))
        found = extensions.fetch("entries").select { _1.fetch("or_mask") == mask && %w[> >=].include?(_1.fetch("test")) }
        raise ExtractError, "#{DISASSEMBLER}: #{found.size} sign extensions by #{mask}, expected 1" unless found.size == 1

        entry = found.first
        threshold = entry.fetch("threshold")
        { "negative_from" => entry.fetch("test") == ">" ? threshold + 1 : threshold, **entry }
      end

      # How misc numbers are encoded: MISC + n below the extension, MISC1 + n
      # from it up, each checked against the OPDTB entry its opcode reaches.
      def misc_encoding(file, lap:, opcodes:, adr:, decoder:)
        extension = misc_extension(file)
        unless extension.fetch("added") == 1 << adr.fetch("size")
          raise ExtractError, "#{file.path}: the misc extension #{extension.fetch("added")} is not " \
                              "2**#{adr.fetch("size")} (#{adr.fetch("name")})"
        end

        bases = MISC_HANDLERS.map do |name|
          lap.find { _1.fetch("name") == name } || raise(ExtractError, "#{DEFMIC}: #{name} has no QLVAL")
        end
        # The first and last number of each range must reach the opcode
        # whose OPDTB entry is the base's handler.
        added = extension.fetch("added")
        ranges = [0..(added - 1), added..((2 * added) - 1)]
        reached = bases.zip(ranges).map do |base, numbers|
          words = numbers.minmax.map { base.fetch("value") + _1 }
          raise ExtractError, "#{DEFMIC}: #{base.fetch("name")} + misc number exceeds a word" if words.max > decoder.max

          words.map { opcodes.fetch("entries").fetch(decoder.decode(_1).fetch(OPCODE_FIELD)) }.uniq
        end
        dispatched = reached.map(&:first)
        unless reached.map { |entries| entries.map { _1.fetch("entry") } } == MISC_HANDLERS.map { [[_1]] }
          raise ExtractError, "#{MACROCODE}: the misc opcodes do not dispatch to #{MISC_HANDLERS.join(" and ")}"
        end

        { "status" => "derived", "misc" => bases[0].fetch("value"), "misc1" => bases[1].fetch("value"),
          "extension" => extension.fetch("added"),
          "rule" => "a misc number n below extension is the word misc + n; a number from extension up is " \
                    "misc1 + n, which carries into the next opcode and leaves n - extension in " \
                    "#{adr.fetch("name")}; the disassembler adds extension when the given bit of the " \
                    "sub-opcode is set",
          "derived_from" => [*bases.map { _1.slice("name", "citation") },
                             *dispatched.map { { "opcode" => _1.fetch("value"), "citation" => _1.fetch("citation") } },
                             extension],
          "confirm" => CONFIRM }
      end

      def misc_extension(file)
        found = nodes(defun(file, DISASSEMBLE)).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "IF"],
                                      LispReader::List[items: [LispReader::Sym[name: "BIT-TEST"], LispReader::Int[value: mask],
                                                               LispReader::Sym[name: tested]], tail: nil],
                                      LispReader::List[items: [LispReader::Sym[name: "SETQ"], LispReader::Sym[name: number],
                                                               LispReader::List[items: [LispReader::Sym[name: "+"],
                                                                                        LispReader::Sym[name: ^number],
                                                                                        LispReader::Int[value: added]],
                                                                                tail: nil]],
                                                       tail: nil]],
                              tail: nil]
            { "tested" => tested, "mask" => mask, "variable" => number, "added" => added, "citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{found.size} misc extensions in #{DISASSEMBLE}, expected 1" \
          unless found.size == 1

        found.first
      end

      def comparison(file, node)
        case node
        in LispReader::List[items: [LispReader::Sym[name: test], LispReader::Sym => variable, LispReader::Int => value],
                            tail: nil] if COMPARISONS.key?(test)
          { "variable" => variable.name, "test" => COMPARISONS.fetch(test), "value" => value.value }
        else raise ExtractError, "#{file.path}:#{node.line}: not a comparison of a variable with an integer"
        end
      end

      # -- Shared -----------------------------------------------------------

      def defun(file, name) = Profile.single_call(file, heads: ["DEFUN"], name:, top_level: true)

      def nodes(form) = Profile.to_enum(:each_node, form).map { |node, _plain| node }

      def head?(node, name)
        node in LispReader::List[items: [LispReader::Sym[name: ^name], *]]
      end

      def symbol_list?(node, min:) =
        (node in LispReader::List[items: [_, *] => items, tail: nil]) && items.size >= min && items.all?(LispReader::Sym)

      # entries, each whose key is repeated marked unverified and pointed at
      # the other entries with that key.
      def mark_repeated(entries, file:, key:)
        lines = entries.group_by { _1.fetch(key) }
        entries.map do |entry|
          others = lines.fetch(entry.fetch(key)).reject { _1.equal?(entry) }
          next entry if others.empty?

          entry.merge("status" => "unverified",
                      "conflicts_with" => others.map { { key => _1.fetch(key), "line" => _1.dig("citation", "line") } },
                      "confirm" => "#{CONFIRM}; #{file.path} defines #{key} #{entry.fetch(key)} more than once")
        end
      end

      private_class_method :field, :fields, :dispatch, :dispatch_entry,
                           :lap_symbols, :destination_field, :branch_conditions, :required_destinations,
                           :disassembler_fields, :instruction, :instruction_length, :sign_extensions, :misc_encoding,
                           :misc_extension, :comparison, :defun, :nodes, :head?, :symbol_list?, :mark_repeated,
                           :microcode_tests, :microcode_operand, :byte_field, :branch_displacement,
                           :branch_sign_test, :branch_register, :displacement_extension
    end
  end
end

# The decoder sections use the constants above.
require_relative "disassembly"
