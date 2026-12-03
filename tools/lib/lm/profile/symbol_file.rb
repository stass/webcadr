# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The assembled microcode symbol table (sys/ubin/ucadr.sym), read as the
    # guest's loader reads it (SYM-HEADER-DISPATCH and READ-OCTAL in
    # sys/sys2/usymld.lisp): in base 8, a -4 header and the assembler state,
    # a -2 header and (name memory value) triples, then -1. Each address
    # must lie within its memory, whose size the constants file
    # (sys/cold/qcom.lisp) gives for the CADR. The ucode and layout tables
    # both read their microcode addresses through this module.
    module SymbolFile
      PATH = "sys/ubin/ucadr.sym"
      # The memories a symbol's value addresses, each with the constant
      # giving its size; NUMBER symbols are plain values.
      MEMORY_SIZES = { "I-MEM" => "SIZE-OF-HARDWARE-CONTROL-MEMORY", "D-MEM" => "SIZE-OF-HARDWARE-DISPATCH-MEMORY",
                       "A-MEM" => "SIZE-OF-HARDWARE-A-MEMORY", "M-MEM" => "SIZE-OF-HARDWARE-M-MEMORY" }.freeze
      NUMBER = "NUMBER"

      # One assembled microcode symbol.
      MicrocodeSymbol = Data.define(:name, :memory, :value, :citation) do
        def to_h = { "name" => name, "memory" => memory, "value" => value, "citation" => citation }
      end

      module_function

      # Each memory's size: the constant's value for the CADR (its #+CADR
      # alternative where the definition gives several).
      def memory_sizes(file) = MEMORY_SIZES.transform_values { hardware_size(file, _1) }

      # The symbols of the symbol file, by name.
      def read(file, sizes:)
        triples = case file.forms
                  in [LispReader::Int[value: -4], LispReader::List, LispReader::Int[value: -2], *body,
                      LispReader::Int[value: -1]] if (body.size % 3).zero?
                    body.each_slice(3)
                  else raise ExtractError, "#{file.path}: is not -4 state -2 (name memory value)... -1"
                  end
        triples.each_with_object({}) do |(name, memory, value), table|
          symbol = microcode_symbol(name:, memory:, value:, file:, sizes:)
          raise ExtractError, "#{file.path}:#{name.line}: #{symbol.name} is defined twice" if table.key?(symbol.name)

          table[symbol.name] = symbol
        end
      end

      # The symbol `name`, which must be one of `memory`.
      def fetch(symbols, name, memory:)
        symbol = symbols[name]
        return symbol if symbol&.memory == memory

        raise ExtractError, "#{PATH}: #{name} is not a symbol in #{memory}"
      end

      # The hardware size constant name's value for the CADR (the state
      # table reads the PDL buffer's).
      def hardware_size(file, name)
        call = Profile.single_call(file, heads: ["DEFCONST"], name:, top_level: true)
        case call.items.drop(2).filter_map { for_cadr(_1, file:) }
        in [LispReader::Int[value: 1.. => size]] then size
        else raise ExtractError, "#{file.path}:#{call.line}: #{name} is not one positive integer for the CADR"
        end
      end

      # node with a feature conditional decided for the CADR, nil when
      # dropped: the CADR is present, every other named feature absent.
      def for_cadr(node, file:)
        return node unless node.is_a?(LispReader::Conditional)
        raise ExtractError, "#{file.path}:#{node.line}: feature is not a name" unless node.feature.is_a?(LispReader::Sym)

        node.form if (node.feature.name == "CADR") == node.if_present
      end

      # One (name memory value) triple; a memory address must lie within
      # its memory.
      def microcode_symbol(name:, memory:, value:, file:, sizes:)
        unless [name, memory].all?(LispReader::Sym) && value.is_a?(LispReader::Int)
          raise ExtractError, "#{file.path}:#{name.line}: symbol entry is not (name memory value)"
        end
        unless memory.name == NUMBER || (0...sizes.fetch(memory.name, 0)).cover?(value.value)
          raise ExtractError, "#{file.path}:#{name.line}: #{name.name}: #{value.value} is not an address in #{memory.name}"
        end

        MicrocodeSymbol.new(name: name.name, memory: memory.name, value: value.value, citation: file.cite(name))
      end

      private_class_method :for_cadr, :microcode_symbol
    end
  end
end
