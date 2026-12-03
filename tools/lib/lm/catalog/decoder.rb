# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../bit_field"
require_relative "../error"

module LM
  module Catalog
    # Raised when the isa table does not have the shape the decoder reads.
    class TableError < Error; end

    # One decoded instruction word: the catalog row it belongs to.
    #
    # * group: the microcode's dispatch target for the word's M-INST-OP (the
    #   isa table's `opcodes` entry, such as QIMOVE or MISC).
    # * name: the name the disassembler selects for the form; for a misc
    #   instruction, the name of the case that names its number, else nil
    #   (the row is the misc table's entry for the number).
    # * misc: the misc number of a misc instruction, else nil.
    # * encoding: the opcode, the field values that select the name
    #   (`index`), the conditions of the nested case taken (`when`), and
    #   for a misc case that names variants of the instruction by DEST, the
    #   variant names (`variants`).
    # * operands: what the clause says the instruction also carries:
    #   "address" (it disassembles a source address), "destination" (a
    #   destination name list that is not the form's name), "displacement"
    #   (it sets DISP outside the misc clause), "index" (an index rule).
    # * citation: the citation of the case taken, else of the clause.
    Form = Data.define(:group, :name, :misc, :encoding, :operands, :citation)

    # A word that is no form, and why. The reason names both readers, so a
    # disagreement between the disassembler and the microcode dispatch is
    # visible where it is reported.
    Undefined = Data.define(:reason)

    # Decodes a 16-bit instruction word with the isa table alone, by
    # evaluating the disassembler's operations table (profiles/100/README.md,
    # "operations"): the opcode variable is read narrow and widened when it
    # is below the bound, the first clause whose conditions hold is taken,
    # and a nested table (`cases`) is evaluated the same way. A misc
    # instruction's number is DISP plus the misc extension (`misc_encoding`).
    #
    # decode is total: it returns a Form, or an Undefined when the clause or
    # case taken is marked undefined, when the clause names nothing (the
    # zero word), or when the microcode's dispatch entry for the word is
    # TRAP. Only the first halfword is read: a two-halfword instruction is
    # named by its first.
    class Decoder
      FIELD_FUNCTION = "DISASSEMBLE-INSTRUCTION"
      TESTS = {
        "=" => ->(a, b) { a == b }, "/=" => ->(a, b) { a != b },
        "<" => ->(a, b) { a < b }, ">" => ->(a, b) { a > b },
        "<=" => ->(a, b) { a <= b }, ">=" => ->(a, b) { a >= b }
      }.freeze

      # isa: the parsed isa table (string keys).
      def initialize(isa)
        @operations = isa.fetch("operations")
        @fields = word_fields(isa.fetch("disassembler_fields").fetch("entries"))
        dispatch = isa.fetch("opcodes")
        @dispatch_field = isa.fetch("fields").fetch("entries").find { _1["name"] == dispatch.fetch("field") } or
          raise TableError, "no field #{dispatch.fetch('field')}"
        @groups = dispatch.fetch("entries").to_h { [_1.fetch("value"), _1.fetch("entry")] }
        @misc = misc_extension(isa.fetch("misc_encoding"))
      rescue KeyError => e
        raise TableError, "isa table: #{e.message}"
      end

      def decode(word)
        vars = variables(word)
        target = dispatch(word)
        clause = select(@operations.fetch("entries"), vars)
        form = if clause.nil? then unnamed(word, "names nothing")
               elsif misc_clause?(clause) then misc_form(clause, vars)
               else plain_form(clause, vars)
               end
        return Undefined.new(reason: "the microcode dispatch is TRAP; #{disassembler_view(form)}") if
          target.include?("TRAP")

        form
      end

      private

      # What the disassembler alone makes of a word: the form it names, or
      # its own reason without the microcode part.
      def disassembler_view(form)
        return form.reason.sub(/ \(microcode dispatch: [^)]*\)\z/, "") if form.is_a?(Undefined)

        "the disassembler names #{form.name || "misc #{form.misc}"}"
      end

      # A word the disassembler does not name, with what the microcode does.
      def unnamed(word, what) = Undefined.new(reason: "the disassembler #{what} (microcode dispatch: #{group(word)})")

      # The disassembler's fields of the instruction word (WD) other than
      # the opcode, which the operations table reads itself.
      def word_fields(entries) =
        entries.select { _1["function"] == FIELD_FUNCTION && _1["word"] == "WD" && _1["variable"] != "OP" }
               .to_h { [_1.fetch("variable"), _1] }

      # The misc extension: the misc opcodes, and the bit of the tested
      # variable that adds `added` to DISP.
      def misc_extension(encoding)
        rule = encoding.fetch("derived_from").find { _1.key?("tested") } or
          raise TableError, "misc_encoding has no extension"
        {opcodes: encoding.fetch("derived_from").filter_map { _1["opcode"] }, tested: rule.fetch("tested"),
         mask: rule.fetch("mask"), variable: rule.fetch("variable"), added: rule.fetch("added")}
      end

      def variables(word)
        opcode = @operations.fetch("opcode")
        narrow = ldb(word, opcode.fetch("narrow"))
        op = narrow < opcode.fetch("below") ? ldb(word, opcode.fetch("wide")) : narrow
        @fields.transform_values { ldb(word, _1) }.merge("WD" => word, "OP" => op)
      end

      # Every field the tables give is read here, so this one check keeps
      # each shift and mask inside a 32-bit word.
      def ldb(value, field)
        position, size = field.fetch("position"), field.fetch("size")
        raise TableError, "field #{field} is not inside a word" unless BitField.valid?(position, size)

        (value >> position) & ((1 << size) - 1)
      end

      def select(clauses, vars) = clauses.find { |c| c.fetch("when").all? { holds?(_1, vars) } }

      def holds?(condition, vars)
        value = operand(condition, vars)
        test = condition["test"]
        return condition.fetch("values").include?(value) if test == "in"
        raise TableError, "unknown condition #{condition}" unless TESTS.key?(test) && condition["value"].is_a?(Integer)

        TESTS.fetch(test).call(value, condition["value"])
      end

      # A condition's or index's operand: a variable, or a field of one.
      def operand(spec, vars)
        variable = spec.is_a?(String) ? spec : spec.fetch("variable")
        value = vars.fetch(variable) { raise TableError, "unknown variable #{variable}" }
        spec.is_a?(Hash) && spec.key?("position") ? ldb(value, spec) : value
      end

      # The microcode's dispatch entry for the word's M-INST-OP.
      def dispatch(word) = @groups.fetch(ldb(word, @dispatch_field)) { raise TableError, "no dispatch entry for #{word}" }

      def misc_clause?(clause) =
        clause.fetch("when").any? { _1["variable"] == "OP" && _1["test"] == "=" && @misc[:opcodes].include?(_1["value"]) }

      # A misc instruction: its number, the case taken for it, and that
      # case's name when it names the number (the array references). A
      # case that names variants by DEST (FLOOR, CEILING, ...) leaves the
      # number unnamed and records the variants instead.
      def misc_form(clause, vars)
        number = vars.fetch(@misc[:variable]) + (vars.fetch(@misc[:tested]) & @misc[:mask]).clamp(0, 1) * @misc[:added]
        mvars = vars.merge(@misc[:variable] => number)
        inner = select(clause.fetch("cases", []), mvars)
        return unnamed(vars["WD"], "marks it undefined") if inner&.dig("undefined")

        named = inner && inner.fetch("names", []).find { _1["index"] != "DEST" }
        variants = inner && inner.fetch("names", []).find { _1["index"] == "DEST" }
        encoding = {"opcode" => vars["OP"], "misc" => number}
        encoding = {"opcode" => vars["OP"], "when" => inner["when"], "index" => [selector(named, mvars)]} if named
        encoding["variants"] = variants.fetch("names") if variants
        operands = (variants ? [] : misc_destination(clause)) + (inner&.dig("index") ? ["index"] : [])
        Form.new(group: group(vars["WD"]), name: named && pick(named, mvars), misc: number, encoding:, operands:,
                 citation: (inner || clause)["citation"])
      end

      def misc_destination(clause) = clause.fetch("names", []).any? { _1["index"] == "DEST" } ? ["destination"] : []

      # Any other instruction: the first name list not on DEST names the
      # form (DEST lists are operands), else a case's name.
      def plain_form(clause, vars)
        inner = clause["cases"] && select(clause["cases"], vars)
        source = inner || clause
        return unnamed(vars["WD"], "marks it undefined") if clause["undefined"] || inner&.dig("undefined")

        lists = clause.fetch("names", [])
        named = lists.find { _1["index"] != "DEST" }
        name = named ? pick(named, vars) : source["name"]
        return unnamed(vars["WD"], "names nothing") unless name

        encoding = {"opcode" => vars["OP"]}
        encoding["index"] = [selector(named, vars)] if named && named["index"] != "OP"
        encoding["when"] = inner["when"] if inner
        Form.new(group: group(vars["WD"]), name:, misc: nil, encoding:, operands: operands(clause, source, lists),
                 citation: source["citation"])
      end

      def group(word) = dispatch(word).first

      def operands(clause, source, lists)
        [("address" if source["address"] || clause["address"]),
         ("destination" if lists.any? { _1["index"] == "DEST" }),
         ("displacement" if clause.fetch("sets", []).include?("DISP")),
         ("index" if source["index"] || clause["index"])].compact
      end

      def pick(list, vars)
        names = list.fetch("names")
        names.fetch(operand(list.fetch("index"), vars)) { raise TableError, "no name at #{list['index']}" }
      end

      def selector(list, vars)
        index = list.fetch("index")
        base = index.is_a?(String) ? {"variable" => index} : index
        base.merge("value" => operand(index, vars))
      end
    end
  end
end
