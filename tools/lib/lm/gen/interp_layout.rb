# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"
require_relative "emit"

module LM
  module Gen
    # Turns a profile's frame table (profiles/*/frame.json) and microcode
    # table (profiles/*/ucode.json), parsed with symbolized keys, into the C
    # header include/lm/interp_layout.h: the frame facts the interpreter
    # reads (src/core/interp.c), the fields of %MODE-FLAGS and of a special
    # PDL binding's lower word (SPECPDL-FIELD-VALUES) and of
    # M-ERROR-SUBSTATUS (a FEF entry's argument-count flags), the fields and
    # kinds of an ADI word (ADI-FIELD-VALUES, ADI-KINDS), and the virtual
    # addresses of the Lisp-visible A-memory and M-memory variables.
    #
    # Names follow the word table's rule (LM::Gen::WordTable): a call block
    # index %LP-FEF gives LM_LP_FEF, a state field %%LP-ENS-... gives
    # LM_LP_ENS_..._POS, _SIZE and _MASK. The first argument's index is
    # LM_LP_FIRST_ARGUMENT, an A-memory variable SELF gives LM_AVAR_SELF
    # and an M-memory variable %MODE-FLAGS gives LM_MVAR_MODE_FLAGS, their
    # virtual word addresses.
    module InterpLayout
      Define = Emit::Define
      Block = Emit::Block

      ADDRESS_LIMIT = 1 << 25
      # A token is a micro-stack word: its pointer-field bits 14-24 are clear
      # (docs/stack-group-contract.md 7.4).
      TOKEN_LIMIT = 1 << 14

      extend self

      def call(frame:, ucode:, profile:)
        raise LM::Error, "not a frame table" unless frame.is_a?(Hash) && frame[:table] == "frame"
        raise LM::Error, "not a ucode table" unless ucode.is_a?(Hash) && ucode[:table] == "ucode"
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(Emit::PROFILE_NAME)

        blocks = [
          version_block(section(ucode, :version)),
          Emit.field_block(section(frame, :call_block), :call_block),
          first_argument_block(section(frame, :call_block_layout)),
          Emit.field_block(section(frame, :state_fields), :state_fields),
          Emit.field_block(section(frame, :m_flags_fields), :m_flags_fields),
          Emit.field_block(section(frame, :specpdl_fields), :specpdl_fields),
          Emit.field_block(section(frame, :error_substatus_fields), :error_substatus_fields),
          Emit.field_block(section(frame, :adi_fields), :adi_fields),
          Emit.field_block(section(frame, :adi_kinds), :adi_kinds),
          Emit.field_block(section(frame, :adi_storing_options), :adi_storing_options),
          variable_block(section(ucode, :a_memory_variables), key: :a_memory_variables, prefix: "AVAR",
                                                              memory: "A-memory"),
          variable_block(section(ucode, :m_memory_variables), key: :m_memory_variables, prefix: "MVAR",
                                                              memory: "M-memory"),
          token_block(section(ucode, :continuation_tokens))
        ]
        Emit.check_unique(blocks + [Block.new(comment: "", note: nil,
                                              items: [Define.new(name: "LM_INTERP_LAYOUT_H", value: "", note: nil)])])
        render(profile:, blocks:)
      end

      private

      def section(table, key) =
        table.fetch(key) { raise LM::Error, "missing section #{key}" }
             .then { _1.is_a?(Hash) ? _1 : raise(LM::Error, "#{key}: not an object") }

      # The microcode version the profile describes: what a microload's
      # A-VERSION and a band's desired microcode version must name.
      def version_block(version)
        case version
        in {microcode: Integer => number, citation: {file: String => file, line: Integer => line}} if number.between?(1, 0xffff)
          Block.new(comment: "The microcode version (#{file}:#{line}).", note: nil,
                    items: [Define.new(name: "LM_MICROCODE_VERSION", value: "#{number}u", note: nil)])
        else raise LM::Error, "version: no microcode version below 2^16 with a citation"
        end
      end

      def first_argument_block(layout)
        case layout
        in {first_argument: Integer => first} if first.positive?
          Block.new(comment: "The first argument's index from the frame pointer (call_block_layout).",
                    note: Emit.find_note(layout),
                    items: [Define.new(name: "LM_LP_FIRST_ARGUMENT", value: first.to_s, note: nil)])
        else
          raise LM::Error, "call_block_layout: first_argument is not a positive integer"
        end
      end

      def variable_block(variables, key:, prefix:, memory:)
        defines = Emit.entries(variables, key).map do |entry|
          case entry
          in {name: String => name, virtual_address: Integer => address} if (0...ADDRESS_LIMIT).cover?(address)
            Define.new(name: "LM_#{prefix}_#{Emit.c_name(name).delete_prefix("LM_")}", value: "#{address}u", note: nil)
          else
            raise LM::Error, "#{key}: malformed entry #{entry[:name].inspect}"
          end
        end
        Block.new(comment: "Virtual word addresses of the Lisp-visible #{memory} variables, " \
                           "#{Emit.heading(variables)}.",
                  note: Emit.find_note(variables), items: defines)
      end

      # The continuation tokens (stack-group contract 7.4), each as
      # LM_TOKEN_<name> with "+n" spelled "_n", and the closed set as the
      # initializer LM_CONTINUATION_TOKENS.
      def token_block(tokens)
        defines = Emit.entries(tokens, :continuation_tokens).map do |entry|
          case entry
          in {name: String => name, value: Integer => value} if (0...TOKEN_LIMIT).cover?(value)
            Define.new(name: "LM_TOKEN_#{Emit.c_name(name.sub(/\+(\d+)\z/, '-\\1')).delete_prefix("LM_")}",
                       value: "#{value}u", note: nil)
          else
            raise LM::Error, "continuation_tokens: malformed entry #{entry[:name].inspect}"
          end
        end
        set = Define.new(name: "LM_CONTINUATION_TOKENS", value: "{ #{defines.map(&:name).join(", ")} }", note: nil)
        Block.new(comment: "The microcode continuation tokens (continuation_tokens).", note: nil,
                  items: defines + [set])
      end

      def render(profile:, blocks:)
        <<~C
          /* SPDX-License-Identifier: MIT */
          /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
          /* Generated by tools/gen-interp-layout from profiles/#{profile}/frame.json and ucode.json; do not edit. */
          /* Run `make generate` after changing the profile tables. */

          /*
           * The frame and A-memory facts the interpreter reads, named as in
           * include/lm/word_table.h: a call block index %X gives LM_X, a byte
           * specifier %%X gives LM_X_POS, LM_X_SIZE and LM_X_MASK, and a
           * Lisp-visible A-memory or M-memory variable X gives LM_AVAR_X or
           * LM_MVAR_X, its virtual word address. An entry the table derives
           * or leaves unverified has a comment giving its status and the
           * experiment that confirms it.
           */

          #ifndef LM_INTERP_LAYOUT_H
          #define LM_INTERP_LAYOUT_H

          #{blocks.map { Emit.render_block(_1) }.join("\n\n")}

          #endif
        C
      end
    end
  end
end
