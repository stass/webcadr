# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require_relative "error"

module LM
  # T1's code ABI (docs/design-ucode-compiler.md 6.2): the version, the
  # SHA-256 of the emitter's directory, and include/lm/t1_abi.h, written
  # from the directory's interface table with the version in it.
  module T1Abi
    class AbiError < LM::Error; end

    TABLE = "interface.json"
    # The emitter writes these two signatures and nothing else: a block's
    # one parameter makes its status local 1, and an operation's call
    # passes the working values' address and three arguments.
    SIGNATURES = {
      "BLOCK" => { params: %w[i32], results: %w[i32] },
      "OPERATION" => { params: %w[i32 i32 i32 i32], results: %w[i32] }
    }.freeze
    WIDTHS = [1, 2, 4, 8].freeze
    # The values an operation takes as arguments, in the header's codes
    # (5.2); 0 is a parameter left over, which is passed zero.
    ARGUMENTS = { "M" => 1, "A" => 2, "RESULT" => 3 }.freeze
    # What an operation yields: the working values' members it writes,
    # which its caller loads into the locals of the same values.
    YIELDS = { [] => "NOTHING", %w[M_VALUE A_VALUE] => "SOURCES", %w[RESULT] => "RESULT" }.freeze
    # The names a file of src/jit may have: source, headers and the table.
    # Anything else, an editor's backup or a Finder's .DS_Store, would
    # change the version unseen, so it is refused.
    FILE_NAME = /\A[a-z0-9_]+\.(?:c|h|json)\z/

    module_function

    # The version: SHA-256 over every file of dir in byte order of name,
    # each as its name, a NUL, its size in decimal, a NUL, and its bytes,
    # so no two directories give the same message. The directory is flat:
    # an entry that is not a regular file named as FILE_NAME allows is
    # refused.
    def version(dir)
      names = Dir.children(dir).sort
      odd = names.reject { FILE_NAME.match?(_1) && regular_file?(File.join(dir, _1)) }
      raise AbiError, "#{dir}: not a source file: #{odd.join(', ')}" unless odd.empty?

      names.each_with_object(Digest::SHA256.new) do |name, sha|
        bytes = File.binread(File.join(dir, name))
        sha << name.b << "\0" << bytes.bytesize.to_s << "\0" << bytes
      end.digest
    end

    def regular_file?(path) = File.file?(path) && !File.symlink?(path)

    # The directory is checked, and hashed, before the table is read, so
    # a link or a special file in its place is refused unread.
    def header(dir)
      digest = version(dir)
      table = JSON.parse(File.read(File.join(dir, TABLE)), symbolize_names: true)
      check(table)
      render(digest, table)
    end

    def check(table)
      table => { statuses:, types:, constants:, operations:, working_values:, machine: }
      check_signatures(types)
      [statuses, types, constants, operations, working_values, machine].each { unique_names(_1) }
      [types, operations].each { check_indexes(_1) }
      (working_values + machine).each { check_field(_1) }
      operations.each { check_operation(_1, working_values) }
      check_statuses(statuses)
      check_constants(constants)
    end

    def check_signatures(types)
      found = types.to_h { [_1[:name], _1.slice(:params, :results)] }
      return if found == SIGNATURES

      raise AbiError, "types are not BLOCK (i32) -> i32 and OPERATION (i32 x 4) -> i32"
    end

    # The table states every number a module depends on; the generator
    # only checks it. A type's or an operation's index is its position.
    def check_indexes(rows)
      wrong = rows.each_with_index.reject { |row, i| row[:index] == i }.map { _1.first[:name] }
      raise AbiError, "indexes not 0, 1, ... in order at: #{wrong.join(', ')}" unless wrong.empty?
    end

    # Slot 0 stays the table's null entry, so a null function pointer in
    # the core traps rather than reaching a block.
    def check_constants(constants)
      values = constants.to_h { [_1[:name], _1[:value]] }
      odd = values.reject { |_, v| v.is_a?(Integer) && v >= 0 }.keys
      raise AbiError, "constants not non-negative integers: #{odd.join(', ')}" unless odd.empty?
      raise AbiError, "SLOT_BASE must be at least 1" unless values.fetch("SLOT_BASE") >= 1
    end

    def unique_names(rows)
      twice = rows.map { _1.fetch(:name) }.tally.select { |_, n| n > 1 }.keys
      raise AbiError, "names repeated: #{twice.join(', ')}" unless twice.empty?
      bad = rows.map { _1[:name] }.grep_v(/\A[A-Z][A-Z0-9_]*\z/)
      raise AbiError, "names not upper-case identifiers: #{bad.join(', ')}" unless bad.empty?
    end

    # A field's width is a Wasm load's and its offset is aligned to it, so
    # compiled code loads it with its natural alignment.
    def check_field(row)
      row => { name:, offset: Integer => offset, width: Integer => width }
      raise AbiError, "field #{name}: width #{width} is not 1, 2, 4 or 8" unless WIDTHS.include?(width)
      raise AbiError, "field #{name}: offset #{offset} is not aligned to #{width}" unless (offset % width).zero?
    end

    # An operation takes at most three of the step's values and yields
    # the two source values, the result or nothing (5.2); a yield names
    # working-values members, which the table must hold.
    def check_operation(row, working_values)
      row => { name:, arguments:, yields: }
      raise AbiError, "operation #{name}: arguments #{arguments} is not a list" unless arguments.is_a?(Array)

      odd = arguments.reject { ARGUMENTS.key?(_1) }
      raise AbiError, "operation #{name}: arguments not of M, A and RESULT: #{odd.join(', ')}" unless odd.empty?
      raise AbiError, "operation #{name}: more than three arguments" if arguments.size > 3
      raise AbiError, "operation #{name}: yields #{yields} is not one of #{YIELDS.keys}" unless YIELDS.key?(yields)

      missing = yields - working_values.map { _1[:name] }
      raise AbiError, "operation #{name}: yields #{missing.join(', ')}, not a working value" unless missing.empty?
    end

    # Compiled code accumulates an instruction's statuses with OR and
    # tests the FAULT bit (5.3), so CONTINUE is 0 and the others are bits.
    def check_statuses(statuses)
      values = statuses.to_h { [_1[:name], _1[:value]] }
      return if values == { "CONTINUE" => 0, "EXIT" => 1, "FAULT" => 2 }

      raise AbiError, "statuses must be CONTINUE 0, EXIT 1 and FAULT 2: #{values}"
    end

    def render(version, table)
      [preamble(version),
       defines("LM_T1_STATUS", table[:statuses]) { _1[:value] },
       types(table[:types]),
       defines("LM_T1", table[:constants]) { _1[:value] },
       defines("LM_T1_OP", table[:operations]) { _1[:index] } +
         "#define LM_T1_OPERATIONS #{table[:operations].size}\n",
       operation_rows(table[:operations]),
       fields("LM_T1_WORKING", table[:working_values]),
       fields("LM_T1_MACHINE", table[:machine]),
       field_list("LM_T1_WORKING_FIELDS", table[:working_values]),
       field_list("LM_T1_MACHINE_FIELDS", table[:machine]),
       "#endif /* LM_T1_ABI_H */\n"].join("\n")
    end

    def preamble(version)
      bytes = version.unpack("C*").map { format("0x%02x", _1) }.each_slice(8).map { "\t#{_1.join(', ')}" }
      <<~C
        /* SPDX-License-Identifier: MIT */
        /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
        /*
         * Generated by tools/gen-t1-abi from src/jit/#{TABLE}; do not edit.
         * T1's code ABI (docs/design-ucode-compiler.md 6.2): the only place
         * the core and the emitter take the interface from.
         */
        #ifndef LM_T1_ABI_H
        #define LM_T1_ABI_H

        /* The code ABI version: the SHA-256 of src/jit (6.2). */
        #define LM_T1_ABI_VERSION_BYTES 32
        #define LM_T1_ABI_VERSION { \\
        #{bytes.join(", \\\n")} }
      C
    end

    # One #define per row, its value from the block.
    def defines(prefix, rows, &value)
      rows.map { "#define #{prefix}_#{_1[:name]} #{value.(_1)} /* #{comment(_1)} */\n" }.join
    end

    def types(rows)
      rows.map do |row|
        "/* #{comment(row)} */\n#define LM_T1_TYPE_#{row[:name]} #{row[:index]}\n" \
          "#define LM_T1_TYPE_#{row[:name]}_PARAMS #{row[:params].size}\n" \
          "#define LM_T1_TYPE_#{row[:name]}_RESULTS #{row[:results].size}\n"
      end.join
    end

    def fields(prefix, rows)
      rows.map do |row|
        "/* #{comment(row)} */\n#define #{prefix}_#{row[:name]}_OFFSET #{row[:offset]}\n" \
          "#define #{prefix}_#{row[:name]}_WIDTH #{row[:width]}\n"
      end.join
    end

    # The argument and yield codes, then X(NAME, index, argument 1,
    # argument 2, argument 3, yields) for each operation in vector order.
    def operation_rows(rows)
      codes = ARGUMENTS.map { "#define LM_T1_VALUE_#{_1} #{_2}\n" }.join
      yields = YIELDS.values.each_with_index.map { "#define LM_T1_YIELDS_#{_1} #{_2}\n" }.join
      entries = rows.map do |row|
        values = row[:arguments].map { "LM_T1_VALUE_#{_1}" } + ["0"] * (3 - row[:arguments].size)
        "\tX(#{row[:name]}, #{row[:index]}, #{values.join(', ')}, LM_T1_YIELDS_#{YIELDS.fetch(row[:yields])})"
      end
      "/* An operation's arguments (5.2); 0 is a parameter passed zero. */\n#{codes}" \
        "/* What an operation yields into the working values (5.2). */\n#{yields}" \
        "/* X(NAME, index, argument 1, argument 2, argument 3, yields), in vector order. */\n" \
        "#define LM_T1_OPERATION_ROWS(X) \\\n#{entries.join(" \\\n")}\n"
    end

    # X(NAME, member, offset, width) for each row, which the Wasm build
    # asserts against the compiler's layout: the working values in
    # src/cadr/step.c, the machine fields in src/host/wasm.c.
    def field_list(macro, rows)
      entries = rows.map { "\tX(#{_1[:name]}, #{_1[:member]}, #{_1[:offset]}, #{_1[:width]})" }
      "#define #{macro}(X) \\\n#{entries.join(" \\\n")}\n"
    end

    def comment(row) = (row[:meaning] || row[:t0]).to_s.gsub("*/", "* /")
  end
end
