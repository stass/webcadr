# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# A FEF's function name as the Inside view's reading gives it
# (docs/inside-view.md 3.4; src/observe/observe.c, name_of and list_name):
# a symbol's print name, or a list of names such as (:METHOD flavor op)
# read through CDR codes, at most LIST_ELEMENTS elements and LIST_DEPTH
# lists deep, an element or cdr that cannot be read shown as "...",
# characters outside space to tilde shown as "?", and the whole cut to the
# record's NAME_BYTES. The page's function-name table
# (tools/gen-function-names) holds these names for the FEFs of the shipped
# band, so a name the reading finds paged out reads as it would resident.
# It also holds the band's area names, read from the AREA-NAME table
# (profiles/100/evidence/machine-observe.md 4a) with the same printable
# rule, for an area whose AREA-NAME page is not resident.

require_relative "objects"

module LM
  module FunctionNames
    # include/lm/observe.h's LM_OBSERVE_NAME_BYTES; observe.c's list bounds.
    NAME_BYTES = 64
    LIST_DEPTH = 3
    LIST_ELEMENTS = 8
    # The area tables' entries, area numbers 0 to SIZE-OF-AREA-ARRAYS 0377
    # (profiles/100/evidence/machine-observe.md 4a).
    AREAS = 256

    Entry = Data.define(:address, :name)

    module_function

    # The entries of the FEFs at addresses whose names can be read, by address.
    def table(memory, layout, addresses:) =
      addresses.filter_map { |fef| name(memory, layout, fef:)&.then { Entry.new(address: fef, name: _1) } }
               .sort_by(&:address)

    # The FEF's name, or nil when its name word is no symbol or list, cannot be read, or is empty.
    def name(memory, layout, fef:) =
      read(memory, fef + layout.fef_name_word)
      &.then { name_of(memory, layout, word: _1, depth: 0) }
      &.then { printable(_1) }
      &.then { _1.empty? ? nil : _1 }

    # [number, name] for each in-use area, ascending, from the AREA-NAME
    # table at origin `table`: entry n, at table + n with no header, is a
    # DTP-SYMBOL word naming area n (cdr code ignored) or NIL for a free
    # area number. Raises Objects::ObjectError for an entry no page holds,
    # one that is no symbol, or a name that cannot be read or is empty.
    def area_names(memory, layout, table:) =
      (0...AREAS).filter_map { |area| area_name(memory, layout, area:, word: memory.call(table + area))&.then { [area, _1] } }

    # Area area's name from its AREA-NAME word, or nil for NIL.
    def area_name(memory, layout, area:, word:)
      unless layout.data_type.of(word) == layout.type("DTP-SYMBOL")
        raise Objects::ObjectError, "AREA-NAME entry #{area.to_s(8)} is no symbol"
      end

      name = Objects.print_name(memory, layout, symbol: layout.pointer.of(word))
      return nil if name == "NIL"
      raise Objects::ObjectError, "AREA-NAME entry #{area.to_s(8)} has an empty name" if name.empty?

      printable(name)
    end

    # Characters outside space to tilde as "?", cut to NAME_BYTES.
    def printable(name) = name.b.gsub(/[^\x20-\x7e]/n, "?")[0, NAME_BYTES]

    # The name a word stands for, or nil when it is neither a readable symbol nor a list within the depth.
    def name_of(memory, layout, word:, depth:)
      pointer = layout.pointer.of(word)
      case layout.data_type.of(word)
      when layout.type("DTP-SYMBOL") then print_name(memory, layout, symbol: pointer)
      when layout.type("DTP-LIST")
        first = depth < LIST_DEPTH ? read(memory, pointer) : nil
        first && "(#{items(memory, layout, cell: pointer, word: first, depth:, count: 0)})"
      end
    end

    # The list's elements from the one in word at cell, the count-th, separated as observe.c separates them.
    def items(memory, layout, cell:, word:, depth:, count:)
      return "..." if count == LIST_ELEMENTS

      item = (count.positive? ? " " : "") + (name_of(memory, layout, word:, depth: depth + 1) || "...")
      case rest(memory, layout, cell:, word:)
      in [:end] then item
      in [:tail, text] then item + text
      in [:next, at]
        following = read(memory, at)
        following ? item + items(memory, layout, cell: at, word: following, depth:, count: count + 1) : "#{item} ..."
      end
    end

    # Where the list goes on after the element in word at cell: CDR-NIL
    # ends it, CDR-NEXT goes to the next word, CDR-NORMAL takes the next
    # word as the cdr (NIL ends it, a non-list is shown as a dotted tail);
    # any other code or an unreadable cdr ends it with " ...".
    def rest(memory, layout, cell:, word:)
      case layout.size_of("list_words", layout.cdr_code.of(word)).fetch("name")
      when "CDR-NIL" then [:end]
      when "CDR-NEXT" then [:next, layout.pointer.of(cell + 1)]
      when "CDR-NORMAL" then cdr(memory, layout, word: read(memory, cell + 1))
      else [:tail, " ..."]
      end
    end

    # The band holds no A memory, so NIL is known by its print name here
    # where observe.c compares the word with A memory's NIL.
    def cdr(memory, layout, word:)
      if word.nil? then [:tail, " ..."]
      elsif layout.data_type.of(word) == layout.type("DTP-LIST") then [:next, layout.pointer.of(word)]
      elsif layout.data_type.of(word) == layout.type("DTP-SYMBOL") &&
            print_name(memory, layout, symbol: layout.pointer.of(word)) == "NIL" then [:end]
      else [:tail, " . ..."]
      end
    end

    def print_name(memory, layout, symbol:)
      Objects.print_name(memory, layout, symbol:)
    rescue Objects::ObjectError
      nil
    end

    # The word at address, or nil when no page holds it.
    def read(memory, address)
      memory.call(address)
    rescue Objects::ObjectError
      nil
    end

    private_class_method :area_name, :printable, :name_of, :items, :rest, :cdr, :print_name, :read
  end
end
