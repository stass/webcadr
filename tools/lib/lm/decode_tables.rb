# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # Builds the instruction decoder's tables (src/isa/decode_tables.h) from
  # the profile's isa and misc tables (profiles/100/README.md describes
  # their format).
  #
  # The decoder's control flow is fixed C (src/isa/decode.c): one form per
  # clause of the guest disassembler's operations table. This module reads
  # each clause by its expected shape, in order, and refuses a table whose
  # shape differs. What the C indexes by a field is sized by that field and
  # checked by _Static_assert in decode.c, and the opcode-to-form map is a
  # generated table, so a changed table either regenerates consistently or
  # fails. Names, numbers, layouts and unverified marks come from the
  # tables; the one rule added here is mode_unverified?.
  module DecodeTables
    class Error < LM::Error; end

    extend self

    # Address-mode names the decoder knows, and their C enum constants
    # (include/lm/decode.h). A mode the disassembler leaves unnamed takes
    # the microcode's register dispatch label (`registers`).
    MODES = {
      "FEF" => "LM_AMODE_FEF", "QAQT" => "LM_AMODE_QAQT",
      "LOCAL" => "LM_AMODE_LOCAL", "ARG" => "LM_AMODE_ARG",
      "SELF" => "LM_AMODE_SELF", "SELF-MAP" => "LM_AMODE_SELF_MAP",
      "PDL-POP" => "LM_AMODE_PDL_POP"
    }.freeze

    CITATION_KEYS = %i[citation citations advance_citation load_citation].freeze

    # A branch's pc_advance and addend: decode_branch adds both to a
    # displacement of at most 16 bits in int32_t, so each is held to a
    # halfword offset and the sum cannot overflow.
    HALFWORD_OFFSETS = (-(1 << 15)...(1 << 15))

    Field = Data.define(:position, :size) do
      def mask = (1 << size) - 1
    end

    # One run of an address-mode table: registers and offsets selecting a
    # mode, its index rule and whether it is unverified. Fields in the order
    # of lm_isa_mode_run_t (src/isa/decode.c).
    ModeRun = Data.define(:reg_from, :reg_to, :off_from, :off_to, :mode, :whole, :minus, :unverified) do
      def cells = (reg_from..reg_to).to_a.product((off_from..off_to).to_a)
      def to_c = "{#{to_h.values.join(", ")}}"
    end

    # isa and misc are the parsed tables (JSON with symbolized names).
    # Citations are dropped first: they document a fact, they do not
    # change its shape.
    def call(isa:, misc:, profile:)
      isa = without_citations(isa)
      misc = without_citations(misc)
      fields = fields(isa)
      ops = operations(isa:, fields:)
      check_traps(isa:, fields:, ops:)
      length = instruction_length(isa:, fields:, ops:)
      header(profile:, body: [
        field_macros(fields), form_table(isa:, fields:, ops:), length_macros(length),
        extended_address(isa:, fields:, length:), branch_macros(isa:, fields:, length:),
        misc_macros(isa:, fields:, ops:), name_tables(ops), mode_tables(isa, fields), misc_table(misc, ops)
      ])
    end

    private

    # The disassembler's fields of the instruction and second halfword.
    def fields(isa)
      read = ->(variable, word) { disassembler_field(isa, variable:, word:) }
      opcode = fetch(isa, :operations, :opcode)
      check_fields(
        op_narrow: field_of(opcode[:narrow]), op_wide: field_of(opcode[:wide]),
        subop: read.("SUBOP", "WD"), dest: read.("DEST", "WD"), disp: read.("DISP", "WD"),
        reg: read.("REG", "WD"), ext_reg: read.("REG", "SECOND-WORD"),
        width: fetch(isa, :instruction, :bits), widen_below: integer(opcode[:below], "operations opcode below")
      )
    end

    def disassembler_field(isa, variable:, word:)
      found = fetch(isa, :disassembler_fields, :entries).select do
        _1 in {function: "DISASSEMBLE-INSTRUCTION", variable: ^variable, word: ^word}
      end
      raise Error, "disassembler_fields: expected one #{variable} of #{word}, found #{found.size}" unless found.one?

      field_of(found.first)
    end

    # A field of a 16-bit halfword.
    def field_of(hash)
      case hash
      in {position: Integer => position, size: Integer => size} if position >= 0 && size.positive? && position + size <= 16
        Field.new(position:, size:)
      else
        raise Error, "malformed field #{hash.inspect}"
      end
    end

    def check_fields(fields)
      raise Error, "instruction width #{fields[:width]} is not 16" unless fields[:width] == 16

      narrow, wide, reg, disp = fields.values_at(:op_narrow, :op_wide, :reg, :disp)
      unless wide.position == narrow.position && wide.size == narrow.size + 1
        raise Error, "the wide opcode must extend the narrow one by one bit"
      end
      raise Error, "the register must be the top of the displacement" unless
        reg.position + reg.size == disp.position + disp.size && reg.position > disp.position
      fields
    end

    # The clauses of DISASSEMBLE-INSTRUCTION, in the order the disassembler
    # tests them. Each clause must have exactly the shape matched here.
    def operations(isa:, fields:)
      clauses = fetch(isa, :operations, :entries)
      raise Error, "operations: expected 10 clauses, found #{clauses.size}" unless clauses.size == 10

      zero, main, nd1, nd2, nd3, branch, misc, nd4, arefi, fallback = clauses
      dest = dest_names(main)
      zero_clause(zero)
      undefined_clause(fallback)
      {
        main: main_clause(main, fields), nd: [nd1, nd2, nd3].map { nd_clause(_1) },
        branch: branch_clause(branch), misc: misc_clause(misc, dest), nd4: nd4_clause(nd4),
        arefi: arefi_clause(arefi, dest), dest:
      }
    end

    def zero_clause(clause)
      return if clause in {when: [{variable: "WD", test: "=", value: 0}], **nil}

      raise Error, "operations: clause 1 is not the zero word: #{clause.inspect}"
    end

    def main_clause(clause, fields)
      case clause
      in {when: [{variable: "OP", test: "<", value: Integer => below}],
          names: [{index: "OP", names: [String, *] => names}, {index: "DEST"}], address: true, **nil}
        raise Error, "operations: main clause bound #{below} is not the widening bound" unless below == fields[:widen_below]
        raise Error, "operations: main clause has #{names.size} names for #{below} opcodes" unless names.size == below

        {below:, names: names.map { name(_1) }}
      else
        raise Error, "operations: clause 2 is not the main form: #{clause.inspect}"
      end
    end

    def dest_names(clause)
      case clause
      in {names: [_, {index: "DEST", names: [String, String, String, String] => names}]}
        names.map { name(_1) }
      else
        raise Error, "operations: main clause does not name four destinations"
      end
    end

    def nd_clause(clause)
      case clause
      in {when: [{variable: "OP", test: "=", value: Integer => op}],
          names: [{index: "SUBOP", names: [String, String, String, String, String, String, String, String] => names}],
          address: true, **nil}
        {op:, names: names.map { name(_1) }}
      else
        raise Error, "operations: expected a sub-opcode form with an address: #{clause.inspect}"
      end
    end

    def branch_clause(clause)
      case clause
      in {when: [{variable: "OP", test: "=", value: Integer => op}],
          names: [{index: "SUBOP", names: [String, String, String, String, String, String, String, String] => names}],
          sets: ["DISP"], **nil}
        {op:, names: names.map { name(_1) }}
      else
        raise Error, "operations: expected the branch form: #{clause.inspect}"
      end
    end

    # The misc clause's cases: the array references, the counted ranges
    # (each has an `offset`), the destination-selected numbers (each sets
    # DEST), and the fallback to the misc table.
    def misc_clause(clause, dest)
      case clause
      in {when: [{variable: "OP", test: "=", value: Integer => op}], names: [{index: "DEST", names: ^dest}],
          sets: ["DISP"], cases: [aref, *middle, {when: [], offset: {variable: "DISP", minus: Integer}, **nil}]}
        ranges, selected = middle.partition { _1.key?(:offset) }
        raise Error, "operations: counted misc ranges must precede the selected numbers" unless
          middle == ranges + selected
        array = array_case(aref)
        {op:, array:, ranges: count_ranges(ranges, array[:below]), selected: selected.map { selected_case(_1) }}
      else
        raise Error, "operations: expected the misc form: #{clause.inspect}"
      end
    end

    def array_case(clause)
      case clause
      in {when: [{variable: "DISP", test: "<", value: Integer => below}],
          names: [{index: {variable: "DISP", position: Integer => position, size: Integer => size}, names: [String, *] => names}],
          index: {field: {variable: "DISP", position: Integer, size: Integer} => index, add: Integer => add,
                  when: {variable: "DISP", position: Integer, size: Integer, test: "=", value: Integer => value} => test},
          **nil}
        name_field = Field.new(position:, size:)
        raise Error, "misc array names: #{names.size} names for a #{size}-bit field" unless names.size == 1 << size
        raise Error, "misc array names field passes the bound #{below}" unless (below - 1) >> position <= name_field.mask

        {below:, name_field:, names: names.map { name(_1) }, index: field_of(index), add:,
         test: field_of(test), test_value: value}
      else
        raise Error, "operations: expected the misc array references: #{clause.inspect}"
      end
    end

    # The counted misc ranges (UNBIND, PDL-POP): contiguous from `start`,
    # each beginning where the previous one ends, with a count base at or
    # below its first number.
    def count_ranges(clauses, start)
      clauses.each_with_object([]) do |clause, ranges|
        from = ranges.empty? ? start : ranges.last[:below]
        case clause
        in {when: [{variable: "DISP", test: "<", value: Integer => below, from: ^from}], name: String => label,
            offset: {variable: "DISP", minus: Integer => minus}, **nil} if below > from && minus <= from
          ranges << {from:, below:, name: name(label), minus:}
        else
          raise Error, "operations: expected a counted misc range from #{from}: #{clause.inspect}"
        end
      end
    end

    def selected_case(clause)
      case clause
      in {when: [{variable: "DISP", test: "=", value: Integer => number}],
          names: [{index: "DEST", names: [String, String, String, String] => names}], sets: ["DEST"], **nil}
        {number:, names: names.map { name(_1) }}
      else
        raise Error, "operations: expected a destination-selected misc number: #{clause.inspect}"
      end
    end

    def nd4_clause(clause)
      case clause
      in {when: [{variable: "OP", test: "=", value: Integer => op}], cases: [*subops, {when: [], undefined: true, **nil}], **nil}
        entries = subops.each_with_index.map { |subop, i| nd4_case(subop, i) }
        raise Error, "operations: more than eight sub-opcode cases" if entries.size > 8

        {op:, entries: entries + Array.new(8 - entries.size) { {name: nil, address: false} }}
      else
        raise Error, "operations: expected the sub-opcode case form: #{clause.inspect}"
      end
    end

    def nd4_case(clause, subop)
      case clause
      in {when: [{variable: "SUBOP", test: "=", value: ^subop}], name: String => label, **rest}
        raise Error, "operations: unexpected keys in sub-opcode case #{subop}: #{rest.keys}" unless
          rest.empty? || rest == {address: true}

        {name: name(label), address: rest.key?(:address)}
      else
        raise Error, "operations: sub-opcode cases must run from 0 in order: #{clause.inspect}"
      end
    end

    def arefi_clause(clause, dest)
      case clause
      in {when: [{variable: "OP", test: "=", value: Integer => op}],
          names: [{index: "REG", names: [String, String, String, String, String, String, String, String] => names},
                  {index: "DEST", names: ^dest}],
          index: {field: {variable: "DISP", position: Integer, size: Integer} => index, add: Integer => add,
                  when: {variable: "REG", test: "in", values: [Integer, *] => registers}},
          **nil} if registers.all? { _1.between?(0, 7) }
        {op:, names: names.map { name(_1) }, index: field_of(index), add:, registers:}
      else
        raise Error, "operations: expected the register-selected array form: #{clause.inspect}"
      end
    end

    def undefined_clause(clause)
      return if clause in {when: [], undefined: true, **nil}

      raise Error, "operations: the last clause is not an undefined fallback: #{clause.inspect}"
    end

    # The form of each wide opcode, as the disassembler's COND selects it:
    # OP is widened below the bound, the main clause takes OP below it, the
    # other forms their OP value; the rest have no form.
    def forms(fields:, ops:)
      by_op = {
        ops[:nd][0][:op] => "LM_FORM_ND1", ops[:nd][1][:op] => "LM_FORM_ND2", ops[:nd][2][:op] => "LM_FORM_ND3",
        ops[:branch][:op] => "LM_FORM_BRANCH", ops[:misc][:op] => "LM_FORM_MISC", ops[:nd4][:op] => "LM_FORM_ND4",
        ops[:arefi][:op] => "LM_FORM_AREFI"
      }
      raise Error, "operations: two forms share an opcode" unless by_op.size == 7

      Array.new(1 << fields[:op_wide].size) do |wide|
        narrow = wide & fields[:op_narrow].mask
        op = narrow < fields[:widen_below] ? wide : narrow
        op < ops[:main][:below] ? "LM_FORM_MAIN" : by_op.fetch(op, "LM_FORM_NONE")
      end
    end

    def form_table(isa:, fields:, ops:)
      traps = dispatch(isa, :opcodes, count: 1 << fields[:op_wide].size).each_with_index.sum { |e, w| e.include?("TRAP") ? 1 << w : 0 }
      illops = dispatch(isa, :branches, count: 1 << fields[:subop].size).each_with_index.sum { |e, s| e.include?("ILLOP") ? 1 << s : 0 }
      macros(LM_ISA_TRAP_OPCODES: format("0x%08xu", traps), LM_ISA_ILLOP_BRANCHES: format("0x%02xu", illops)) +
        "\n" + c_array("lm_isa_forms", "uint8_t", rows: forms(fields:, ops:))
    end

    # The microcode traps exactly the wide opcodes the disassembler leaves
    # without a form; the decoder relies on it to call a trap invalid.
    def check_traps(isa:, fields:, ops:)
      entries = dispatch(isa, :opcodes, count: 1 << fields[:op_wide].size)
      forms(fields:, ops:).zip(entries).each_with_index do |(form, entry), wide|
        none = form == "LM_FORM_NONE"
        next if entry.include?("TRAP") == none

        raise Error, "opcode #{wide}: microcode #{entry.join(" ")} but the disassembler #{none ? "has no form" : "decodes it"}"
      end
    end

    def dispatch(isa, section, count:)
      entries = fetch(isa, section, :entries)
      raise Error, "#{section}: expected #{count} entries" unless entries.map { _1[:value] } == (0...count).to_a
      raise Error, "#{section}: malformed entry" unless entries.all? { _1[:entry] in [String, *] }

      entries.map { _1[:entry] }
    end

    def instruction_length(isa:, fields:, ops:)
      narrow = fields[:op_narrow]
      disp = fields[:disp]
      case fetch(isa, :instruction_length, :entries)
      in [{when: [{variable: "OP", test: "=", value: Integer => long_op, **op1},
                  {variable: "DISP", test: "=", value: Integer => long_marker, **disp1}], halfwords: 2},
          {when: [{variable: "OP", test: "<", value: Integer => ext_below, **op2},
                  {variable: "DISP", test: "=", value: Integer => ext_marker, **disp2}], halfwords: 2},
          {when: [], halfwords: 1}]
        [op1, op2].each { raise Error, "instruction_length: OP is not the narrow opcode" unless field_of(_1) == narrow }
        [disp1, disp2].each { raise Error, "instruction_length: DISP is not the displacement" unless field_of(_1) == disp }
        raise Error, "instruction_length: the long form is not the branch" unless long_op == ops[:branch][:op]
        # decode.c tells the long branch from an extended address by form;
        # that matches the table's narrow-opcode test only above the widening.
        raise Error, "instruction_length: the branch opcode is below the widening bound" if long_op < fields[:widen_below]
        raise Error, "instruction_length: markers out of range" unless [long_marker, ext_marker].all? { _1 <= disp.mask }

        {long_op:, long_marker:, ext_below:, ext_marker:}
      else
        raise Error, "instruction_length: expected a long-branch, an extended-address and a one-halfword clause"
      end
    end

    def length_macros(length) =
      macros(LM_ISA_LONG_BRANCH_OP: length[:long_op], LM_ISA_LONG_BRANCH_DISP: length[:long_marker],
             LM_ISA_EXTENDED_BELOW: length[:ext_below], LM_ISA_EXTENDED_DISP: length[:ext_marker])

    # The extended address: applies to every two-halfword instruction but
    # the branch, and replaces REG and DISP by the second halfword's
    # register and assembled offset.
    def extended_address(isa:, fields:, length:)
      ext = fetch(isa, :extended_address)
      long_op = length[:long_op]
      case ext[:when]
      in [{variable: "ILEN", test: "=", value: 2}, {variable: "OP", test: "/=", value: ^long_op, **op}]
        raise Error, "extended_address: OP is not the narrow opcode" unless field_of(op) == fields[:op_narrow]
      else
        raise Error, "extended_address: expected the two-halfword, non-branch condition"
      end
      raise Error, "extended_address: register field differs from the disassembler's" unless
        field_of(ext[:register]) == fields[:ext_reg]
      raise Error, "extended_address: pc_advance is not 1" unless ext[:pc_advance] == 1

      macros(LM_ISA_EXTENDED_OFFSET_BITS: ext[:offset_bits]) + "\n" +
        c_array("lm_isa_extended_offset", "lm_isa_piece_t", rows: offset_pieces(ext).map { "{#{_1.join(", ")}}" })
    end

    # The second halfword's offset fields; together they fill offset_bits
    # (at most 16) without overlapping.
    def offset_pieces(ext)
      bits = integer(ext[:offset_bits], "offset_bits")
      pieces = Array(ext[:offset]).map do
        case _1
        in {offset_position: Integer => at} if at >= 0
          field_of(_1).then { |f| [f.position, f.size, at] }
        else
          raise Error, "extended_address: malformed offset field #{_1.inspect}"
        end
      end
      covered = pieces.flat_map { |_, size, at| (at...at + size).to_a }
      raise Error, "extended_address: offset fields do not fill #{bits} bits" unless
        bits <= 16 && covered.sort == (0...bits).to_a
      pieces
    end

    def field_macros(fields) =
      macros(**{
        LM_ISA_OP: fields[:op_narrow], LM_ISA_OP_WIDE: fields[:op_wide], LM_ISA_SUBOP: fields[:subop],
        LM_ISA_DEST: fields[:dest], LM_ISA_DISP: fields[:disp], LM_ISA_REG: fields[:reg],
        LM_ISA_EXT_REG: fields[:ext_reg]
      }.flat_map { |prefix, f| [[:"#{prefix}_POS", f.position], [:"#{prefix}_BITS", f.size]] }.to_h,
             LM_ISA_WIDEN_BELOW: fields[:widen_below])

    # Short displacements turn negative from the microcode's bound; values
    # between the microcode's and the disassembler's bounds are unverified.
    def branch_macros(isa:, fields:, length:)
      sign = fetch(isa, :branch_displacement)
      micro = integer(sign.dig(:microcode, :negative_from), "branch_displacement microcode")
      disasm = integer(sign.dig(:disassembler, :negative_from), "branch_displacement disassembler")
      low, high = sign[:status] == "unverified" ? [micro, disasm].minmax : [micro, micro]
      long = fetch(isa, :long_branch)
      case long
      in {displacement: {value: Integer => marker}, second_word: {bits: 16, negative_from: Integer => long_negative},
          short_target: {pc_advance: Integer => short_advance, addend: Integer => short_addend},
          long_target: {pc_advance: Integer => long_advance, addend: Integer => long_addend}}
        raise Error, "long_branch: marker differs from instruction_length" unless marker == length[:long_marker]
        raise Error, "branch_displacement: bound outside the displacement" unless micro.between?(1, fields[:disp].mask + 1)
        raise Error, "long_branch: negative_from outside the second word" unless long_negative.between?(1, 1 << 16)

        { "short_target pc_advance" => short_advance, "short_target addend" => short_addend,
          "long_target pc_advance" => long_advance, "long_target addend" => long_addend }.each do |name, value|
          raise Error, "long_branch: #{name} #{value} outside a halfword offset" unless HALFWORD_OFFSETS.cover?(value)
        end

        macros(LM_ISA_BRANCH_NEGATIVE_FROM: micro, LM_ISA_BRANCH_UNVERIFIED_FROM: low,
               LM_ISA_BRANCH_UNVERIFIED_BELOW: high, LM_ISA_LONG_NEGATIVE_FROM: long_negative,
               LM_ISA_SHORT_PC_ADVANCE: short_advance, LM_ISA_SHORT_ADDEND: short_addend,
               LM_ISA_LONG_PC_ADVANCE: long_advance, LM_ISA_LONG_ADDEND: long_addend,
               LM_ISA_LONG_UNVERIFIED: long[:status] == "unverified" ? 1 : 0)
      else
        raise Error, "long_branch: malformed section"
      end
    end

    def misc_macros(isa:, fields:, ops:)
      enc = fetch(isa, :misc_encoding)
      ext = enc[:derived_from]&.find { _1 in {tested: "SUBOP", variable: "DISP"} }
      case [enc, ext]
      in [{misc: Integer => misc, misc1: Integer => misc1, extension: Integer => extension},
          {mask: Integer => mask, added: ^extension}]
        raise Error, "misc_encoding: misc is not the misc opcode" unless misc == ops[:misc][:op] << fields[:op_narrow].position
        raise Error, "misc_encoding: misc1 + extension is not misc with the sub-opcode bit" unless
          misc1 + extension == misc + (mask << fields[:subop].position)
        raise Error, "misc_encoding: extension is not one past the displacement" unless extension == fields[:disp].mask + 1

        array = ops[:misc][:array]
        macros(LM_ISA_MISC_EXT_SUBOP_MASK: mask, LM_ISA_MISC_EXTENSION: extension, LM_ISA_MISC_ARRAY_BELOW: array[:below],
               LM_ISA_MISC_ARRAY_NAME_POS: array[:name_field].position, LM_ISA_MISC_ARRAY_NAME_BITS: array[:name_field].size,
               LM_ISA_MISC_ARRAY_INDEX_POS: array[:index].position, LM_ISA_MISC_ARRAY_INDEX_BITS: array[:index].size,
               LM_ISA_MISC_ARRAY_ADD: array[:add], LM_ISA_MISC_ARRAY_TEST_POS: array[:test].position,
               LM_ISA_MISC_ARRAY_TEST_BITS: array[:test].size, LM_ISA_MISC_ARRAY_TEST_VALUE: array[:test_value])
      else
        raise Error, "misc_encoding: malformed section"
      end
    end

    def name_tables(ops)
      arefi = ops[:arefi]
      [
        c_strings("lm_isa_dest_names", ops[:dest]),
        c_strings("lm_isa_main_names", ops[:main][:names]),
        c_array("lm_isa_nd_names", "char *const", rows: ops[:nd].map { c_list(_1[:names]) }, dims: "[8]"),
        c_strings("lm_isa_branch_names", ops[:branch][:names]),
        c_array("lm_isa_nd4", "lm_isa_nd4_t", rows: ops[:nd4][:entries].map { "{#{c_string(_1[:name])}, #{_1[:address]}}" }),
        c_strings("lm_isa_arefi_names", arefi[:names]),
        macros(LM_ISA_AREFI_INDEX_POS: arefi[:index].position, LM_ISA_AREFI_INDEX_BITS: arefi[:index].size,
               LM_ISA_AREFI_ADD: arefi[:add],
               LM_ISA_AREFI_ADD_REGISTERS: format("0x%02xu", arefi[:registers].sum { 1 << _1 })),
        c_strings("lm_isa_misc_array_names", ops[:misc][:array][:names]),
        c_array("lm_isa_misc_ranges", "lm_isa_range_t",
                rows: ops[:misc][:ranges].map { "{#{_1[:from]}, #{_1[:below]}, #{_1[:minus]}, #{c_string(_1[:name])}}" }),
        c_array("lm_isa_misc_selected", "lm_isa_selected_t",
                rows: ops[:misc][:selected].map { "{#{_1[:number]}, #{c_list(_1[:names])}}" })
      ].join("\n")
    end

    # One-word and extended operand modes as runs of registers and offsets.
    # Every register and offset falls in exactly one run.
    def mode_tables(isa, fields)
      offset_bits = fields[:reg].position - fields[:disp].position
      modes = fetch(isa, :address_modes)
      unless modes[:mask] in {when: [{variable: "REG", test: ">=", value: Integer}, {variable: "SECOND-WORD", test: "null"}],
                              mask: ^((1 << offset_bits) - 1)}
        raise Error, "address_modes: the mask is not the one-word offset field"
      end

      context = {labels: dispatch(isa, :registers, count: 8), reg7: fetch(isa, :register_7)}
      ext_bits = integer(fetch(isa, :extended_address)[:offset_bits], "offset_bits")
      tables = {one_word: offset_bits, extended: ext_bits}.map do |key, bits|
        runs = Array(modes[key]).map { mode_run(_1, extended: key == :extended, **context) }
        check_coverage(runs, key:, offsets: 1 << bits)
        c_array("lm_isa_modes_#{key}", "lm_isa_mode_run_t", rows: runs.map(&:to_c))
      end
      names = c_array("lm_isa_mode_names", "char *const", rows: MODES.map { |label, c| "[#{c}] = #{c_string(label)}" })
      [names, *tables].join("\n")
    end

    # An extended run indexes the offset: the whole displacement is a
    # one-word notion.
    def mode_run(run, extended:, labels:, reg7:)
      case run
      in {registers: {from: Integer => rf, to: Integer => rt}, offsets: {from: Integer => of, to: Integer => ot},
          index: {of: "displacement" | "offset" => index_of, minus: Integer => minus}} if
          rf <= rt && rt < 8 && of <= ot && minus <= of && !(extended && index_of == "displacement")
        label = run[:undefined] ? nil : (run[:name] || single_label(labels[rf..rt]))
        mode = label ? MODES.fetch(label) { raise Error, "address_modes: unknown mode #{label}" } : "LM_AMODE_UNDEFINED"
        ModeRun.new(reg_from: rf, reg_to: rt, off_from: of, off_to: ot, mode:, whole: index_of == "displacement",
                    minus:, unverified: mode_unverified?(register: rf, minus:, reg7:))
      else
        raise Error, "address_modes: malformed run #{run.inspect}"
      end
    end

    def single_label(labels)
      names = labels.map(&:first).uniq
      raise Error, "address_modes: unnamed run over registers with different labels" unless names.one?

      names.first
    end

    # register_7 compares only the register's bounds with the microcode,
    # not the index a mode gives, so a register-7 mode that rebases its
    # index is unverified; so is every register-7 mode when the bounds
    # themselves are unverified.
    def mode_unverified?(register:, minus:, reg7:) =
      register == reg7[:register] && (reg7[:status] == "unverified" || minus != 0)

    def check_coverage(runs, key:, offsets:)
      expected = (0...8).to_a.product((0...offsets).to_a)
      raise Error, "address_modes #{key}: runs do not cover each register and offset once" unless
        runs.flat_map(&:cells).sort == expected
    end

    # misc.json grouped by number. Aliases (same instruction, arguments
    # and rest arguments) become one row named by the instruction. A
    # number the table marks as a conflict keeps every instruction name,
    # joined by "/", and is unverified.
    def misc_table(misc, ops)
      entries = fetch(misc, :instructions, :entries)
      raise Error, "misc: no entries" if entries.empty?

      rows = entries.group_by { misc_number(_1, ops) }.transform_values { misc_row(_1) }
      first, last = rows.keys.minmax
      body = (first..last).map do |n|
        row = rows[n]
        row ? "{#{c_string(row[:name])}, #{row[:arguments]}, #{row[:rest]}, #{row[:unverified]}}" : "{0, 0, 0, false}"
      end
      macros(LM_ISA_MISC_FIRST: first, LM_ISA_MISC_LAST: last) + "\n" + c_array("lm_isa_misc", "lm_misc_info_t", rows: body)
    end

    def misc_number(entry, ops)
      number = entry[:number]
      limit = ops[:misc][:array][:below]
      raise Error, "misc: number #{number.inspect} outside #{limit}..1023" unless number.is_a?(Integer) && number.between?(limit, 1023)

      number
    end

    def misc_row(entries)
      rows = entries.map do
        case _1
        in {instruction: String => instruction, arguments: Integer => arguments, rest_arguments: Integer | nil => rest}
          {name: name(instruction), arguments:, rest: rest || -1, unverified: _1[:status] == "unverified"}
        else
          raise Error, "misc: malformed entry #{_1.inspect}"
        end
      end
      shapes = rows.map { _1.slice(:arguments, :rest) }.uniq
      raise Error, "misc #{entries.first[:number]}: entries disagree on arguments" unless shapes.one?
      names = rows.map { _1[:name] }.uniq
      raise Error, "misc #{entries.first[:number]}: conflicting instructions not marked unverified" if
        names.size > 1 && !rows.all? { _1[:unverified] }

      shapes.first.merge(name: names.join("/"), unverified: rows.any? { _1[:unverified] })
    end

    # Helpers.

    def without_citations(node) =
      case node
      in Hash then node.except(*CITATION_KEYS).transform_values { without_citations(_1) }
      in Array then node.map { without_citations(_1) }
      else node
      end

    def fetch(table, *keys)
      keys.reduce(table) do |node, key|
        node.is_a?(Hash) && node.key?(key) ? node[key] : raise(Error, "missing #{keys.join(".")}")
      end
    end

    def integer(value, what)
      raise Error, "#{what}: #{value.inspect} is not an integer" unless value.is_a?(Integer)

      value
    end

    def name(value)
      raise Error, "bad name #{value.inspect}" unless value.is_a?(String) && value.match?(/\A[\x21-\x7e]{1,40}\z/)

      value
    end

    def c_string(value) = value.nil? ? "0" : "\"#{value.gsub(/[\\"?]/) { "\\#{_1}" }}\""

    def c_list(names) = "{#{names.map { c_string(_1) }.join(", ")}}"

    def c_strings(c_name, names) = c_array(c_name, "char *const", rows: names.map { c_string(_1) })

    def c_array(c_name, type, rows:, dims: "")
      "static const #{type} #{c_name}[]#{dims} = {\n#{rows.map { "\t#{_1},\n" }.join}};\n"
    end

    def macros(**values) =
      values.map { |key, value| "#define #{key} #{value}\n" }.join

    def header(profile:, body:)
      <<~C
        /* SPDX-License-Identifier: MIT */
        /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
        /* Generated by tools/gen-decode-tables from profiles/#{profile}; do not edit. */
        /* Run `make generate` after changing the profile tables. */

        /*
         * The decoder's tables, included only by src/isa/decode.c, which
         * defines the row types and checks each table's size against the
         * field that indexes it. Field macros are a position and a width
         * in bits; names are the guest disassembler's and the misc table's.
         */

        #ifndef LM_ISA_DECODE_TABLES_H
        #define LM_ISA_DECODE_TABLES_H

        #{body.join("\n")}
        #endif
      C
    end
  end
end
