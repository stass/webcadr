# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"

module LM
  module Profile
    # The objects table: which regions make up an area, how long each object
    # in a region is, and where a symbol keeps its cells and print name, from
    # six release files (docs/source-map.md). The microcode files are read
    # with Profile.microcode_items.
    #
    # * region_lists: the area and thread tables an area's regions are
    #   chained through, the field that ends the chain and the field holding
    #   a region number (DEF-DATA-FIELDs of the parameters file), and the
    #   microcode instructions that follow the chain (sites). fixed_areas
    #   cites the cold-load builder's CREATE-AREAS, which gives fixed area i
    #   the single region i.
    # * The size dispatches of the storage-allocation file's STRUCTURE-INFO,
    #   which the scavenger steps through a region with: representation
    #   (D-SINF, on the region's representation type), list_words (D-SINFL,
    #   on a list word's CDR code), first_word (D-SINFS, on a structure's
    #   first word's data type), header_types (D-SINFSH) and array_types
    #   (D-SINFSA). Every entry is read as the microcode assembler lays the
    #   table out (a REPEAT fills the codes past the named ones) and gets an
    #   action: "go" to a target label, "return", or "illegal" (ILLOP), with
    #   executes_next telling whether the instruction after the DISPATCH
    #   runs first. Each target and return is given a size kind from KINDS,
    #   whose values are read from the constants or checked against the
    #   label's instructions.
    # * symbol: the words of a symbol (LENGTH-OF-ATOM-HEAD), each cell's word
    #   as the cell-location entries of the functions file add it, and the
    #   print-name reading of GET-PNAME; strings: an ART-STRING's packing,
    #   as the cold-load builder's STORE-STRING writes it.
    # * numbers: the fields of a bignum header, a flonum's two words and a
    #   small flonum's pointer, and the exponent constants, as the
    #   arithmetic file's DEF-DATA-FIELDs and ASSIGNs give them
    #   (docs/microcode-notes/numbers-contract.md section 2).
    module Objects
      CONSTANTS = "sys/cold/qcom.lisp"
      PARAMETERS = "sys/ucadr/uc-parameters.lisp"
      ALLOCATION = "sys/ucadr/uc-storage-allocation.lisp"
      FUNCTIONS = "sys/ucadr/uc-fctns.lisp"
      ARITHMETIC = "sys/ucadr/uc-arith.lisp"
      BUILDER = "sys/cold/coldut.lisp"
      # The release files extract reads, each with its reader options.
      SOURCES = { CONSTANTS => {}, PARAMETERS => { base: 8 }, ALLOCATION => { base: 8 }, FUNCTIONS => { base: 8 },
                  ARITHMETIC => { base: 8 }, BUILDER => {} }.freeze

      List = LispReader::List
      Sym = LispReader::Sym
      Int = LispReader::Int

      FLAGS = %w[P-BIT R-BIT INHIBIT-XCT-NEXT-BIT].freeze
      ILLOP = "ILLOP"
      AREA_TABLE = "AREA-REGION-LIST"
      THREAD_TABLE = "REGION-LIST-THREAD"
      LOCATE = "the cold-load builder's CREATE-AREAS gives fixed area i the single region i, so a fixed " \
               "area's table starts at the i-th REGION-ORIGIN entry"
      CHAIN = "AREA-REGION-LIST, indexed by area number, holds the area's first region number; " \
              "REGION-LIST-THREAD, indexed by region number, holds the next region number of the same area. " \
              "A word whose end_bit is set ends the chain (its number field then holds the area number, an " \
              "AREA-REGION-LIST word with it set means the area has no region); otherwise its number field " \
              "is the region number"

      # A size kind for each dispatch target (by table and label, or "return"
      # for an entry that returns), with the prose rule written from the
      # cited instructions. The values each kind needs are added by size.
      KINDS = {
        ["D-SINF", "SINFL"] => ["list", "the region holds CDR-coded list words, measured by list_words"],
        ["D-SINF", "SINFS"] => ["structure", "the region holds structures, measured from their first word by first_word"],
        ["D-SINFL", "SINFL0"] => ["continue", "the next word belongs to the same object"],
        ["D-SINFL", "return"] => ["end", "this word is the object's last"],
        ["D-SINFS", "return"] => ["symbol", "a symbol: `words` boxed words (LENGTH-OF-ATOM-HEAD)"],
        ["D-SINFS", "SINFSH"] => ["header", "measured by the header type, header_types"],
        ["D-SINFS", "SINFS-HFWD"] => ["header_forward", "a forwarded structure: this word and each following " \
                                                        "word, up to the first that is not a DTP-BODY-FORWARD " \
                                                        "pointing at it or the region's free pointer"],
        ["D-SINFS", "SINFS-BFWD"] => ["body_forward", "a forwarded structure whose first words lie below its " \
                                                    "header (an array leader): the words from here up to the " \
                                                    "DTP-HEADER-FORWARD it points at, which must lie above, then " \
                                                    "that word's header_forward words"],
        ["D-SINFS", "SINFSA"] => ["array", "an array: its header words (the header, a long-length word when " \
                                         "%%ARRAY-LONG-LENGTH-FLAG is set, and one word per dimension past the " \
                                         "first, so %%ARRAY-NUMBER-DIMENSIONS plus the flag), then its data as " \
                                         "array_types gives for the index length (%%ARRAY-INDEX-LENGTH-IF-SHORT, " \
                                         "or the long-length word's pointer); a displaced array " \
                                         "(%%ARRAY-DISPLACED-BIT) has index-length boxed words whatever its type"],
        ["D-SINFS", "SINFSI"] => ["instance", "an instance: the pointer field of the word size_word words past " \
                                            "its header's pointer (the instance descriptor) is its size, all boxed"],
        ["D-SINFSH", "SINF-FEF"] => ["fef", "a FEF: pc_field of the header is its boxed words; the pointer field " \
                                          "of the word length_word words past the header is its total length"],
        ["D-SINFSH", "SINF-AL"] => ["leader", "an array leader: length_field of the header is the words before " \
                                            "the array header, all boxed; the array follows as first_word's array"],
        ["D-SINFSH", "SINF-FLO"] => ["constant", "a flonum: unboxed words"],
        ["D-SINFSH", "SINF-BRAT"] => ["constant", "a complex or rational: boxed words"],
        ["D-SINFSH", "SINF-BIG"] => ["bignum", "a bignum: the header's `length_field` plus `plus` unboxed words"],
        ["D-SINFSA", "return"] => ["elements", "one boxed word per element"],
        ["D-SINFSA", "SINF-BNDPDL"] => ["elements", "one boxed word per element; the words past the PDL pointer " \
                                                  "change only the boxed count, not the size"],
        ["D-SINFSA", "SINF-REGPDL"] => ["elements", "one boxed word per element; the words past the PDL pointer " \
                                                  "change only the boxed count, not the size"],
        ["D-SINFSA", "SINFSA-CPLX"] => ["elements", "boxed words by elements_per_q"]
      }.freeze
      # The entries whose size is set by the instruction after the DISPATCH,
      # which must therefore run (executes_next).
      NEXT_RUNS = [%w[D-SINFS return], %w[D-SINFSA return], %w[D-SINFSA SINF-BNDPDL], %w[D-SINFSA SINF-REGPDL]].freeze
      # Array targets measuring unboxed words, by elements_per_q (n > 0: n
      # elements per word, rounded up; n < 0: -n words per element).
      UNBOXED_ARRAYS = %w[SINFSA-1B SINFSA-2B SINFSA-4B SINFSA-8B SINFSA-16B SINFSA-32B SINFSA-FLOAT
                          SINFSA-CPLXFL SINFSA-CPLX-FPSFL].freeze
      BOXED_ARRAY_TARGETS = ["return", "SINF-BNDPDL", "SINF-REGPDL", "SINFSA-CPLX"].freeze
      # The dispatches, each with the enumeration naming its values.
      DISPATCHES = { "representation" => ["D-SINF", nil], "list_words" => ["D-SINFL", "Q-CDR-CODES"],
                     "first_word" => ["D-SINFS", "Q-DATA-TYPES"], "header_types" => ["D-SINFSH", "Q-HEADER-TYPES"],
                     "array_types" => ["D-SINFSA", "ARRAY-TYPES"] }.freeze
      # The region representation types, named in Q-REGION-BITS-VALUES.
      REPRESENTATION_LIST = "Q-REGION-BITS-VALUES"
      REPRESENTATIONS = %w[%REGION-REPRESENTATION-TYPE-LIST %REGION-REPRESENTATION-TYPE-STRUCTURE].freeze
      # The cell-location entries, the cell word each adds and its name.
      CELLS = { "XVCL" => "value", "XFCL" => "function", "XPRPCL" => "property_list",
                "XPACKAGE-CELL-LOCATION" => "package" }.freeze
      PRINT_NAME = "the pointer field of word 0 (DTP-SYMBOL-HEADER) is the address of the print name's array " \
                   "header, an ART-STRING"
      PACKING = "characters fill a word from its least significant byte: character i of the string is byte " \
                "i mod elements_per_q of data word i div elements_per_q"
      NUMBER_FIELDS = %w[BIGNUM-HEADER-SIGN BIGNUM-HEADER-LENGTH HEADER-FLONUM-EXPONENT HEADER-FLONUM-HIGH-MANTISSA
                         FLONUM-HEADER-HIGH-MANTISSA FLONUM-HEADER-LOW-MANTISSA SMALL-FLONUM-EXPONENT
                         FLONUM-SMALL-MANTISSA-FIELD].freeze
      NUMBER_CONSTANTS = %w[FLONUM-EXPONENT-EXCESS SMALL-FLONUM-EXPONENT-OFFSET SMALL-FLONUM-MAX-EXPONENT].freeze
      CONFIRM = "S1.8: walk LOD2's regions with these sizes; every structure region must end at its free pointer"

      module_function

      def extract(constants, parameters, allocation, functions, arithmetic, builder)
        items = { PARAMETERS => Profile.microcode_items(parameters), ALLOCATION => Profile.microcode_items(allocation),
                  FUNCTIONS => Profile.microcode_items(functions), ARITHMETIC => Profile.microcode_items(arithmetic) }
        count_of = ->(count) { repeat_count(count, constants:, parameters:, items: items[PARAMETERS]) }
        dispatches = DISPATCHES.to_h do |section, (label, list)|
          names = list ? codes(constants, list) : representations(constants)
          [section, dispatch(allocation, items[ALLOCATION], label:, names:, count_of:)]
        end
        sizes = sizes(dispatches, constants:, allocation:, items: items[ALLOCATION],
                                  arithmetic: [arithmetic, items[ARITHMETIC]])
        {
          "region_lists" => region_lists(constants, parameters, items[PARAMETERS], allocation, items[ALLOCATION],
                                         builder),
          **dispatches.merge("array_types" => arrays(dispatches.fetch("array_types"), constants)),
          "sizes" => { "confirm" => CONFIRM, "entries" => sizes },
          "symbol" => symbol(constants, functions, items[FUNCTIONS], builder),
          "strings" => strings(constants, builder),
          "numbers" => numbers(arithmetic, items[ARITHMETIC])
        }
      end

      # -- Region lists ----------------------------------------------------

      def region_lists(constants, parameters, parameter_items, allocation, allocation_items, builder)
        areas = Profile.defconst_list(constants, "AREA-LIST").items
        table = lambda do |name|
          area = areas.index { _1 in Sym[name: ^name] }
          raise ExtractError, "#{constants.path}: AREA-LIST lacks #{name}" unless area

          { "name" => name, "area" => area, "citation" => constants.cite(areas[area]) }
        end
        { "area_table" => table.call(AREA_TABLE), "thread_table" => table.call(THREAD_TABLE),
          "end_bit" => data_field(parameters, parameter_items, name: "BOXED-SIGN-BIT"),
          "number" => data_field(parameters, parameter_items, name: "Q-POINTER"),
          "rule" => CHAIN,
          "sites" => [site(allocation, allocation_items, label: "LCONS0", role: "first region",
                           symbols: %w[JUMP-IF-BIT-SET BOXED-SIGN-BIT]),
                      site(allocation, allocation_items, label: "RCONS0", role: "next region",
                           symbols: %w[JUMP-IF-BIT-CLEAR-XCT-NEXT BOXED-SIGN-BIT])],
          "fixed_areas" => { "rule" => LOCATE, "citation" => defun(builder, "CREATE-AREAS") } }
      end

      # -- Dispatches ------------------------------------------------------

      # The dispatch table labelled label, each entry named from names (nil
      # for a code past them) and given its action.
      def dispatch(file, items, label:, names:, count_of:)
        found = Profile.dispatch(file, repeated(file, items, label:, named: names.size, count_of:), label:)
        default = found.fetch("default")
        entries = found.fetch("entries").map do |entry|
          value = entry.fetch("value")
          { "value" => value, "name" => names[value] }.merge(action(file, entry, default:, label:),
                                                                            "citation" => entry.fetch("citation"))
        end
        found.slice("dispatch", "bits", "citation").merge("entries" => entries)
      end

      # items with the one (REPEAT count item) of label's table, if any,
      # replaced by copies of item filling the table to 2**bits entries, as
      # the assembler does with the count of codes past the named ones; the
      # entries before it must be exactly the named codes, and its count
      # (count_of resolves it) the number of codes past them.
      def repeated(file, items, label:, named:, count_of:)
        at = Profile.label_index(file, items, label:)
        stop = items.drop(at).index { _1 in List[items: [Sym[name: "END-DISPATCH"], *]] }
        raise ExtractError, "#{file.path}: #{label} has no (END-DISPATCH)" unless stop

        body = items[at + 1, stop - 1]
        repeats = body.each_index.select { body[_1] in List[items: [Sym[name: "REPEAT"], *]] }
        return items if repeats.empty?

        width = case items[at - 1]
                in List[items: [Sym[name: "START-DISPATCH"], Int[value: ^(1..MAX_DISPATCH_BITS) => bits], *]] then 1 << bits
                else 0
                end
        case [repeats, body[repeats.first]]
        in [[^named], List[items: [_, count, copied], tail: nil]] if repeats.first == body.size - 1 && named < width
          fill = count_of.call(count)
          unless fill == width - named
            raise ExtractError, "#{file.path}:#{count.line}: #{label}'s REPEAT count is #{fill}, not the " \
                                "#{width - named} codes past its #{named} named ones"
          end

          items.take(at + 1) + body.take(named) + ([copied] * fill) + items.drop(at + stop)
        else raise ExtractError, "#{file.path}: #{label}'s REPEAT does not fill the codes past its #{named} named ones"
        end
      end

      # A REPEAT count: a number, or a symbol the parameters assign once as
      # (ASSIGN-EVAL symbol (EVAL (- n (LENGTH list)))) with list a DEFCONST
      # list of the constants; the symbol's value is n less the list's length.
      def repeat_count(count, constants:, parameters:, items:)
        case count
        in Int[value:] then value
        in Sym[name:]
          found = items.select { _1 in List[items: [Sym[name: "ASSIGN-EVAL"], Sym[name: ^name], *]] }
          case found
          in [List[items: [_, _, List[items: [Sym[name: "EVAL"], formula], tail: nil]], tail: nil]]
            value = unused_codes(formula, constants:)
            raise ExtractError, "#{parameters.path}: #{name}'s ASSIGN-EVAL is not (- n (LENGTH list))" unless value

            value
          in [_] then raise ExtractError, "#{parameters.path}: #{name}'s ASSIGN-EVAL is not (EVAL (- n (LENGTH list)))"
          else raise ExtractError, "#{parameters.path}: REPEAT count #{name} has #{found.size} ASSIGN-EVALs, expected 1"
          end
        else raise ExtractError, "line #{count.line}: a REPEAT count is neither a number nor a symbol"
        end
      end

      # The value of (- n (LENGTH list)), list a DEFCONST list of the
      # constants, or nil for another form.
      def unused_codes(formula, constants:)
        case formula
        in List[items: [Sym[name: "-"], Int[value: total], List[items: [Sym[name: "LENGTH"], Sym[name: list]], tail: nil]],
                tail: nil]
          total - Profile.defconst_list(constants, list).items.size
        else nil
        end
      end

      # What an entry does: go to its one target, return, or halt (ILLOP).
      def action(file, entry, default:, label:)
        symbols = entry.fetch("entry") + default
        next_runs = !symbols.include?("INHIBIT-XCT-NEXT-BIT")
        case symbols - FLAGS
        in [ILLOP] then { "action" => "illegal" }
        in [] if symbols.include?("R-BIT") then { "action" => "return", "executes_next" => next_runs }
        in [String => target] unless symbols.include?("R-BIT")
          { "action" => "go", "target" => target, "executes_next" => next_runs }
        else raise ExtractError, "#{file.path}:#{entry.dig("citation", "line")}: #{label} entry is neither a " \
                                 "target, a return nor ILLOP"
        end
      end

      # The array dispatch, each named type with its ARRAY-ELEMENTS-PER-Q
      # and whether its data words are boxed. Types sharing a target must
      # share a count.
      def arrays(section, constants)
        per_q = Profile.defconst_list(constants, "ARRAY-ELEMENTS-PER-Q").items.to_h do |pair|
          case pair
          in List[items: [Sym[name:]], tail: Int[value:]] then [name, value]
          else raise ExtractError, "#{constants.path}:#{pair.line}: ARRAY-ELEMENTS-PER-Q entry is not (type . count)"
          end
        end
        entries = section.fetch("entries").map do |entry|
          next entry if entry.fetch("action") == "illegal" || entry.fetch("name").nil?

          key = entry.fetch("target", "return")
          words = BOXED_ARRAY_TARGETS.include?(key) ? "boxed" : "unboxed"
          raise ExtractError, "#{ALLOCATION}: array target #{key} has no size" unless words == "boxed" || UNBOXED_ARRAYS.include?(key)

          count = per_q.fetch(entry.fetch("name")) { raise ExtractError, "#{constants.path}: no ARRAY-ELEMENTS-PER-Q for #{entry.fetch("name")}" }
          entry.merge("words" => words, "elements_per_q" => count)
        end
        shared = entries.select { _1.key?("words") }.group_by { _1.fetch("target", "return") }
        mixed = shared.reject { |key, group| key == "return" || group.map { _1.fetch("elements_per_q") }.uniq.size == 1 }
        raise ExtractError, "#{ALLOCATION}: array targets #{mixed.keys.join(", ")} serve different element counts" unless mixed.empty?

        section.merge("entries" => entries)
      end

      # -- Sizes -----------------------------------------------------------

      # The size kind of every target and return the dispatches reach, with
      # the values it needs; every reached one must have a kind.
      def sizes(dispatches, constants:, allocation:, items:, arithmetic:)
        reached = dispatches.values.flat_map do |section|
          section.fetch("entries").filter_map do |entry|
            next if entry.fetch("action") == "illegal"

            key = [section.fetch("dispatch"), entry.fetch("target", "return")]
            if NEXT_RUNS.include?(key) && !entry.fetch("executes_next")
              raise ExtractError, "#{allocation.path}: #{key.join(" ")} entry #{entry.fetch("value")} skips the " \
                                  "instruction that sizes it"
            end

            key
          end
        end.uniq
        reached.map do |key|
          dispatch, target = key
          kind, rule = KINDS.fetch(key) do
            next ["elements", "unboxed words by elements_per_q"] if dispatch == "D-SINFSA" && UNBOXED_ARRAYS.include?(target)

            raise ExtractError, "#{allocation.path}: #{dispatch} reaches #{target}, which has no size kind"
          end
          { "dispatch" => dispatch, "target" => target == "return" ? nil : target, "kind" => kind, "rule" => rule }
            .merge(values(kind, dispatch:, target:, constants:, allocation:, items:, arithmetic:))
        end
      end

      def values(kind, dispatch:, target:, constants:, allocation:, items:, arithmetic:)
        cite = ->(label) { { "citation" => allocation.cite(items[Profile.label_index(allocation, items, label:)]) } }
        label = target == "return" ? successor_label(dispatch) : target
        case kind
        when "symbol"
          words = constant_at(allocation, items, label:, register: "M-3")
          expected = defconst_integer(constants, "LENGTH-OF-ATOM-HEAD")
          raise ExtractError, "#{allocation.path}: #{label} sizes a symbol #{words}, not LENGTH-OF-ATOM-HEAD #{expected}" unless words == expected

          { "words" => words }.merge(cite.call(label))
        when "fef"
          refer(allocation, items, label:, symbols: %w[%%FEFH-PC-IN-WORDS %FEFHI-STORAGE-LENGTH])
          { "pc_field" => alternating_field(constants, "FEFH-CONSTANT-VALUES", "%%FEFH-PC-IN-WORDS"),
            "length_word" => enumerated(constants, "FEFHI-INDEXES", "%FEFHI-STORAGE-LENGTH") }.merge(cite.call(label))
        when "leader"
          refer(allocation, items, label:, symbols: %w[%%ARRAY-LEADER-LENGTH])
          { "length_field" => alternating_field(constants, "ARRAY-LEADER-FIELD-VALUES", "%%ARRAY-LEADER-LENGTH") }
            .merge(cite.call(label))
        when "instance"
          refer(allocation, items, label:, symbols: %w[%INSTANCE-DESCRIPTOR-SIZE])
          { "size_word" => enumerated(constants, "INSTANCE-DESCRIPTOR-OFFSETS", "%INSTANCE-DESCRIPTOR-SIZE") }
            .merge(cite.call(label))
        when "constant"
          register = { "SINF-FLO" => "M-4", "SINF-BRAT" => "M-3" }.fetch(label)
          { register == "M-3" ? "boxed" : "unboxed" => constant_at(allocation, items, label:, register:) }
            .merge(cite.call(label))
        when "bignum"
          file, arith_items = arithmetic
          { "length_field" => data_field(file, arith_items, name: "BIGNUM-HEADER-LENGTH"),
            "plus" => constant_at(allocation, items, label:, register: "M-4", add: true) }.merge(cite.call(label))
        when "header_forward", "body_forward"
          refer(allocation, items, label:, symbols: %w[DTP-BODY-FORWARD]) if kind == "header_forward"
          cite.call(label)
        when "list"
          refer(allocation, items, label: "SINFL", symbols: %w[DTP-HEADER-FORWARD])
          { "forward_words" => 2 }.merge(cite.call(label))
        else cite.call(label)
        end
      end

      # The label whose block holds the instruction a returning entry of
      # dispatch runs first: the dispatch's own successor.
      def successor_label(dispatch) = { "D-SINFS" => "SINFS", "D-SINFSA" => "SINFSA1", "D-SINFL" => "SINFL" }
        .fetch(dispatch)

      # -- Symbols and strings ---------------------------------------------

      def symbol(constants, functions, items, builder)
        reader = one(functions, items, label: "XGPN", what: "read of the symbol's word 0") do
          _1 in List[items: [List[items: [Sym[name: "VMA-START-READ"]]], Sym[name: "Q-TYPED-POINTER"],
                             Sym[name: "PDL-POP"]], tail: nil]
        end
        cells = [{ "name" => "print_name", "word" => 0, "rule" => PRINT_NAME, "citation" => functions.cite(reader) }] +
                CELLS.map do |label, name|
                  { "name" => name, "word" => constant_at(functions, items, label:, register: "A-TEM1"),
                    "citation" => functions.cite(items[Profile.label_index(functions, items, label:)]) }
                end
        { "words" => defconst_integer(constants, "LENGTH-OF-ATOM-HEAD"),
          "words_citation" => constants.cite(Profile.single_call(constants, heads: ["DEFCONST"],
                                                                 name: "LENGTH-OF-ATOM-HEAD", top_level: true)),
          "cells" => cells, "builder" => defun(builder, "STORE-SYMBOL-VECTOR") }
      end

      def strings(constants, builder)
        per_q = Profile.defconst_list(constants, "ARRAY-ELEMENTS-PER-Q").items
                       .find { _1 in List[items: [Sym[name: "ART-STRING"]], tail: Int] }
        raise ExtractError, "#{constants.path}: no ARRAY-ELEMENTS-PER-Q for ART-STRING" unless per_q

        { "array_type" => "ART-STRING", "elements_per_q" => per_q.tail.value, "rule" => PACKING,
          "citation" => defun(builder, "STORE-STRING"),
          "confirm" => "S1.8: the print names of LOD2's FEF names read as symbol names" }
      end

      # -- Helpers ---------------------------------------------------------

      # The names of an enumerated list by code.
      def codes(file, list) = Profile.enumeration(file, list).fetch("entries").to_h { [_1.fetch("code"), _1.fetch("name")] }

      # The representation types by value.
      def representations(file)
        found = Profile.alternating(file, REPRESENTATION_LIST).fetch("entries").select { REPRESENTATIONS.include?(_1.fetch("name")) }
        raise ExtractError, "#{file.path}: #{REPRESENTATION_LIST} lacks a representation type" unless found.size == REPRESENTATIONS.size

        found.to_h { [_1.fetch("value"), _1.fetch("name")] }
      end

      def data_field(file, items, name:)
        found = items.select { _1 in List[items: [Sym[name: "DEF-DATA-FIELD"], Sym[name: ^name], *]] }
        case found
        in [List[items: [_, _, Int[value: 1..32 => size], Int[value: 0..31 => position]], tail: nil] => item]
          { "name" => name, "position" => position, "size" => size, "citation" => file.cite(item) }
        else raise ExtractError, "#{file.path}: #{found.size} (DEF-DATA-FIELD #{name} size position), expected 1"
        end
      end

      # -- Numbers -----------------------------------------------------------

      def numbers(file, items) =
        { "fields" => NUMBER_FIELDS.map { data_field(file, items, name: _1) },
          "constants" => NUMBER_CONSTANTS.map { assigned(file, items, name: _1) } }

      # The one (ASSIGN name value) among items, a non-negative integer.
      def assigned(file, items, name:)
        found = items.select { _1 in List[items: [Sym[name: "ASSIGN"], Sym[name: ^name], *]] }
        case found
        in [List[items: [_, _, Int[value: Integer => value]], tail: nil] => item] if value >= 0
          { "name" => name, "value" => value, "citation" => file.cite(item) }
        else raise ExtractError, "#{file.path}: #{found.size} (ASSIGN #{name} value), expected 1 with a non-negative integer"
        end
      end

      # The one instruction of label's block holding every symbol in symbols.
      def site(file, items, label:, role:, symbols:)
        found = one(file, items, label:, what: "instruction with #{symbols.join(" ")}") do |item|
          (symbols - nodes(item).filter_map { _1.name if _1.is_a?(Sym) }).empty?
        end
        { "role" => role, "label" => label, "symbols" => symbols, "citation" => file.cite(found) }
      end

      # Checks that label's block names every symbol in symbols.
      def refer(file, items, label:, symbols:)
        named = block(file, items, label:).flat_map { |item| nodes(item).filter_map { _1.name if _1.is_a?(Sym) } }
        missing = symbols - named
        raise ExtractError, "#{file.path}: #{label} does not use #{missing.join(", ")}" unless missing.empty?
      end

      # The n of the one ((register) (A-CONSTANT n)) in label's block, or of
      # ((register) ADD register (A-CONSTANT n)) when add, either possibly
      # led by POPJ-AFTER-NEXT.
      def constant_at(file, items, label:, register:, add: false)
        found = block(file, items, label:).filter_map do |item|
          case [item, add]
          in [List[items: [*, List[items: [Sym[name: ^register]]], Sym[name: "ADD"], Sym[name: ^register],
                           List[items: [Sym[name: "A-CONSTANT"], Int[value:]]]], tail: nil], true]
            value
          in [List[items: [*, List[items: [Sym[name: ^register]]], List[items: [Sym[name: "A-CONSTANT"], Int[value:]]]],
                   tail: nil], false]
            value
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{found.size} constants into #{register} at #{label}, expected 1" unless found.size == 1

        found.first
      end

      def defconst_integer(file, name)
        case Profile.single_call(file, heads: ["DEFCONST"], name:, top_level: true)
        in List[items: [_, _, Int[value:]], tail: nil] then value
        else raise ExtractError, "#{file.path}: #{name} is not (DEFCONST #{name} integer)"
        end
      end

      def alternating_field(file, list, name)
        entry = Profile.alternating(file, list).fetch("entries").find { _1.fetch("name") == name }
        raise ExtractError, "#{file.path}: #{list} lacks #{name}" unless entry&.key?("position")

        entry.slice("name", "position", "size", "citation")
      end

      def enumerated(file, list, name)
        entry = Profile.enumeration(file, list).fetch("entries").find { _1.fetch("name") == name }
        raise ExtractError, "#{file.path}: #{list} lacks #{name}" unless entry

        { "name" => name, "word" => entry.fetch("code"), "citation" => entry.fetch("citation") }
      end

      def defun(file, name) = file.cite(Profile.single_call(file, heads: ["DEFUN"], name:, top_level: true))

      def block(file, items, label:) =
        items.drop(Profile.label_index(file, items, label:) + 1).take_while { !_1.is_a?(Sym) }

      def one(file, items, label:, what:, &match)
        found = block(file, items, label:).select(&match)
        raise ExtractError, "#{file.path}: #{found.size} #{what} at #{label}, expected 1" unless found.size == 1

        found.first
      end

      def nodes(form) = [].tap { |out| Profile.each_node(form) { |node, _| out << node } }

      private_class_method :region_lists, :dispatch, :repeated, :action, :arrays, :sizes, :values, :successor_label,
                           :symbol, :strings, :codes, :representations, :data_field, :site, :refer, :constant_at, :defconst_integer,
                           :alternating_field, :enumerated, :defun, :block, :one, :nodes
    end
  end
end
