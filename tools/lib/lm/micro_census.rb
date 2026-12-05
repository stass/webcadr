# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"
require_relative "microload"

module LM
  # The microload census (register entry H12 of docs/microcode-engine.md
  # 4.5): every control-store word of a population (the boot PROM, the MCR1
  # microload) decoded with the field definitions of profiles/100/strata/cadr.dl
  # and counted by form. Field positions, class codes and the names and
  # statuses of codes come only from the table; this module knows field and
  # entry names, never bit positions.
  module MicroCensus
    class CensusError < Error; end

    WORD_LIMIT = 1 << 48
    # Addresses listed for a form of the unverified-forms table.
    ADDRESSES_SHOWN = 6

    SECTION_LINE = /\A(?<kind>imem|dmem|amem) address (?<address>\d{1,6}) count (?<count>\d{1,6})\z|\Amain blocks \d{1,6} first_block \d{1,6} address \d{1,10}\z/

    # A named list of [address, word] pairs.
    Population = Data.define(:name, :words)
    # One unverified-forms row: the cadr.dl entry it bears on ([table,
    # name]), what the form is, and the test a decoded word passes when it
    # has the form.
    Check = Data.define(:entry, :form, :test)

    # Decodes a 48-bit word into its class name and the values of the
    # fields the table gives that class.
    class Decoder
      def initialize(cadr)
        @classes = cadr.code_tables.fetch("classes").to_h { [_1.code, _1.name] }
        @opcode = cadr.fields.find { _1.name == "opcode" } || raise(CensusError, "cadr.dl has no field opcode")
        @fields = cadr.fields
      end

      def call(word)
        raise CensusError, "word #{word.inspect} is not a 48-bit value" unless word.is_a?(Integer) && (0...WORD_LIMIT).cover?(word)

        klass = @classes.fetch(value(word, @opcode))
        @fields.select { _1.classes.include?(klass) }.to_h { [_1.name, value(word, _1)] }.merge("class" => klass).freeze
      end

      private

      def value(word, field) = (word >> field.low) & ((1 << field.width) - 1)
    end

    # Name and status lookups in the table's entries and code tables, by
    # section name ("table") and entry name.
    class Tables
      def initialize(cadr)
        @cadr = cadr
        @ids = cadr.entries.each_value.select(&:name).to_h { [[_1.section, _1.name], _1.id] }
      end

      # The id of the entry of table whose name is name; a missing one is an
      # error, so a renamed entry cannot silently drop out of the census.
      def entry(table, name) = @ids.fetch([table, name]) { raise CensusError, "cadr.dl #{table} has no entry #{name.inspect}" }

      # The note on table's list; a missing one is an error, as for entry.
      def note(table) = @cadr.section_notes.fetch(table) { raise CensusError, "cadr.dl #{table} has no note" }

      def code(table, name) =
        (codes(table).find { _1.name == name } || raise(CensusError, "cadr.dl #{table} has no code for #{name.inspect}")).code

      # The entry of table with code, or nil when the table does not list it.
      def find_entry(table, code) = codes(table).find { _1.code == code }

      def name_of(table, code) = (find_entry(table, code) || raise(CensusError, "cadr.dl #{table} has no code #{code}")).name

      # "NN NAME" for a coded table entry, "NN (not in cadr.dl)" for an
      # unlisted code; two digits so that values sort numerically.
      def label(table, code)
        found = find_entry(table, code)
        text = found ? found.name : "(not in cadr.dl)"
        format("%02d %s%s", code, text, found && find_status_text(table, found.name)&.then { " [#{_1}]" })
      end

      # "unverified", "oracle-only" or "settled".
      def status(table, name) = find_status_text(table, name) || "settled"

      def byte_mode(mr, sr) =
        @cadr.byte_modes.find { _1.mr == mr && _1.sr == sr }.then { "mr #{mr} sr #{sr} #{_1.name}" }

      def transfer(r, p, klass)
        named = @cadr.transfer_types.find { _1.r == r && _1.p == p && (_1.classes.empty? || _1.classes.include?(klass)) }
        "r #{r} p #{p} #{named.name}"
      end

      private

      def codes(table) = @cadr.code_tables.fetch(table) { raise CensusError, "cadr.dl has no code table #{table}" }

      # The status of an unproven entry as the census writes it, or nil.
      def find_status_text(table, name) = @cadr.find_status(entry(table, name))&.to_s&.tr("_", "-")
    end

    module_function

    # The dimensions of one decoded word w: [dimension, value] pairs. The
    # census counts each pair, and the class's pairs together are its form.
    def features(w, tables)
      klass = w.fetch("class")
      [["class", klass],
       ["POPJ", "#{klass} popj #{w.fetch("popj")}"],
       ["misc function", "#{klass} #{tables.label("misc_functions", w.fetch("misc"))}"],
       ["M source", m_source(w, tables)],
       *class_features(w, klass, tables)]
    end

    # The unverified-forms checks, built against tables (each check's entry
    # must exist in cadr.dl).
    def checks(tables)
      code = ->(table, name) { tables.code(table, name) }
      functional = ->(w, table, name) { w["m_functional"] == 1 && w["m_address"] == code.(table, name) }
      dest = ->(w, name) { w["dest_a_select"]&.zero? && w["dest_functional"] == code.("functional_destinations", name) }
      unlisted_source = ->(w) { w["m_functional"] == 1 && unlisted?(tables, "m_sources", w["m_address"]) }
      jump = ->(w) { w["class"] == "JUMP" }
      condition = ->(w, c) { jump.(w) && w["jump_test_kind"] == 1 && c.call(w["jump_test"]) }
      dispatch = ->(w) { w["class"] == "DISPATCH" }
      dispatch_write = ->(w) { dispatch.(w) && w["misc"] == code.("misc_functions", "WRITE-DISPATCH-RAM") }
      imem_write = ->(w) { jump.(w) && w["jump_r"] == 1 && w["jump_p"] == 1 }
      [
        Check.new(["fields", "dest_unused_24"], "ALU or BYTE with destination bit 24 set", ->(w) { w["dest_unused_24"] == 1 }),
        Check.new(["fields", "alu_conditional"], "ALU with the conditional bit set", ->(w) { w["alu_conditional"] == 1 }),
        *%w[ALU JUMP DISPATCH BYTE].map do |klass|
          Check.new(["misc_functions", "HALT-CONS"], "#{klass} with misc function 1",
                    ->(w) { w["class"] == klass && w["misc"] == code.("misc_functions", "HALT-CONS") })
        end,
        *%w[illegal_4 reserved_13 reserved_22].map do |name|
          Check.new(["m_sources", name], "functional M source #{code.("m_sources", name)}", ->(w) { functional.(w, "m_sources", name) })
        end,
        Check.new(["m_sources_note", nil], "functional M source not in cadr.dl", unlisted_source),
        Check.new(["functional_destinations_note", nil], "functional destination not in cadr.dl",
                  ->(w) { w["dest_a_select"]&.zero? && unlisted?(tables, "functional_destinations", w["dest_functional"]) }),
        *%w[byte_extractor OUTPUT-SELECTOR-RIGHTSHIFT-1 OUTPUT-SELECTOR-LEFTSHIFT-1].map do |name|
          Check.new(["output_bus", name], "ALU with output bus #{code.("output_bus", name)}",
                    ->(w) { w["class"] == "ALU" && w["output_bus"] == code.("output_bus", name) })
        end,
        Check.new(["output_bus", "byte_extractor"], "the all-zero word (an ALU word with output bus 0)",
                  ->(w) { w.except("class").values.all?(&:zero?) }),
        Check.new(["output_bus", "byte_extractor"], "ALU with output bus 0, other than the all-zero word",
                  ->(w) { w["class"] == "ALU" && w["output_bus"].zero? && !w.except("class").values.all?(&:zero?) }),
        Check.new(["byte_modes", "unnamed_0"], "BYTE with MR 0 and SR 0",
                  ->(w) { w["class"] == "BYTE" && w["byte_mr"].zero? && w["byte_sr"].zero? }),
        *[0, 1, 2, 5, 6].map do |c|
          Check.new(["jump_conditions", tables.name_of("jump_conditions", c)], "JUMP on condition #{c}", ->(w) { condition.(w, ->(t) { t == c }) })
        end,
        Check.new(["jump_conditions", "codes_8_to_31"], "JUMP on a condition 8-31", ->(w) { condition.(w, ->(t) { t >= 8 }) }),
        Check.new(["jump_conditions", "lc_rotate_jump"], "bit-testing JUMP with misc function 3",
                  ->(w) { jump.(w) && w["jump_test_kind"].zero? && w["misc"] == code.("misc_functions", "INSTRUCTION-STREAM") }),
        Check.new(["transfer_types", "WRITE-I-MEM"], "JUMP with R 1 and P 1 (control-store write)", imem_write),
        Check.new(["dispatch", "map_select"], "DISPATCH with a nonzero map select",
                  ->(w) { dispatch.(w) && w["dispatch_map"].positive? }),
        Check.new(["dispatch", "map_select"], "DISPATCH with a nonzero map select and a nonzero length",
                  ->(w) { dispatch.(w) && w["dispatch_map"].positive? && w["dispatch_length"].positive? }),
        Check.new(["dispatch", "write"], "DISPATCH writing dispatch memory", dispatch_write),
        Check.new(["dispatch", "write"], "DISPATCH writing dispatch memory with a nonzero length",
                  ->(w) { dispatch_write.(w) && w["dispatch_length"].positive? }),
        Check.new(["dispatch", "push_own_address"], "DISPATCH with bit 25 set", ->(w) { dispatch.(w) && w["dispatch_push_own_address"] == 1 }),
        Check.new(["dispatch", "popj"], "DISPATCH with POPJ", ->(w) { dispatch.(w) && w["popj"] == 1 }),
        Check.new(["sequencing", "popj_bit"], "JUMP with POPJ", ->(w) { jump.(w) && w["popj"] == 1 }),
        Check.new(["sequencing", "popj_forbidden"], "POPJ with a dispatch-memory or control-store write",
                  ->(w) { w["popj"] == 1 && (dispatch_write.(w) || imem_write.(w)) }),
        Check.new(["sequencing", "popj_forbidden"], "POPJ with the SPC pop source or push destination",
                  ->(w) { w["popj"] == 1 && (functional.(w, "m_sources", "MICRO-STACK-PNTR-AND-DATA-POP") || dest.(w, "MICRO-STACK-DATA-PUSH")) }),
        Check.new(["sequencing", "oa_modification"], "ALU or BYTE writing OA-REG-LOW or OA-REG-HIGH",
                  ->(w) { dest.(w, "OA-REG-LOW") || dest.(w, "OA-REG-HIGH") }),
        Check.new(["pdl_buffer", "push_and_pop"], "PDL pointer pop source with PDL push destination",
                  ->(w) { functional.(w, "m_sources", "C-PDL-BUFFER-POINTER-POP") && dest.(w, "C-PDL-BUFFER-POINTER-PUSH") }),
        Check.new(["instruction_stream", "lc_rotate_halfword"], "BYTE or DISPATCH with misc function 3",
                  ->(w) { %w[BYTE DISPATCH].include?(w["class"]) && w["misc"] == code.("misc_functions", "INSTRUCTION-STREAM") }),
        Check.new(["instruction_stream", "byte_mode"], "ALU or BYTE writing INTERRUPT-CONTROL (byte mode is its bit 29)",
                  ->(w) { dest.(w, "INTERRUPT-CONTROL") }),
        Check.new(["opc", "registers"], "functional M source C-OPC-BUFFER", ->(w) { functional.(w, "m_sources", "C-OPC-BUFFER") }),
        Check.new(["fields", "statistics"], "statistics bit set", ->(w) { w["statistics"] == 1 }),
        Check.new(["fields", "unused_47"], "bit 47 set", ->(w) { w["unused_47"] == 1 }),
        Check.new(["fields", "alu_unused_9"], "ALU with bit 9 set", ->(w) { w["alu_unused_9"] == 1 }),
        Check.new(["fields", "dispatch_unused_23"], "DISPATCH with bit 23 set", ->(w) { w["dispatch_unused_23"] == 1 })
      ].each { |check| check_entry(tables, *check.entry) }
    end

    # An entry [table, name] names an entry of the table; [table_note, nil]
    # names the note on a table's list (the unlisted codes it explains).
    private_class_method def check_entry(tables, table, name) =
      name ? tables.entry(table, name) : tables.note(table.delete_suffix("_note"))

    # The census of populations as Markdown. preamble is written under the
    # title; dmem is the MCR1 dispatch memory (an array of words) or nil.
    def report(cadr, populations, dmem:, preamble:)
      tables = Tables.new(cadr)
      decoded = decode(cadr, populations)
      names = populations.map(&:name)
      [
        "# H12: microload census\n\n#{preamble}",
        unverified_section(decoded, checks(tables), tables, names),
        dimension_sections(decoded, tables, names),
        dmem ? dmem_section(cadr, dmem) : "",
        forms_section(decoded, tables, names)
      ].join
    end

    # The populations of the fixture directory (tests/fixtures/100/microload)
    # and the MCR1 dispatch memory: PROM is the I-memory of promh.mcr, MCR1
    # the control-store words mcr1.sections says MCR1 loads, from mcr1.imem.
    def fixture_populations(dir)
      read = ->(name) { File.binread(File.join(dir, name)) }
      imem = read.("mcr1.imem").unpack("Q<*")
      dmem = read.("mcr1.dmem").unpack("V*")
      unless imem.size == Microload::IMEM_WORDS && dmem.size == Microload::DMEM_WORDS
        raise CensusError, "mcr1.imem or mcr1.dmem is not the size of its memory"
      end

      prom = Microload.sections(Microload.file_words(read.("promh.mcr")))
      prom_ranges = prom.grep(Microload::Section).select { _1.kind == :imem }.map { _1.address...(_1.address + _1.words.size) }
      [[Population.new(name: "PROM", words: loaded_words(prom_ranges, Microload.control_store(prom))),
        Population.new(name: "MCR1", words: loaded_words(imem_ranges(read.("mcr1.sections")), imem))], dmem]
    end

    # The cadr.dl entries, as [table, name], whose census mark does not
    # match the census: an unproven entry carries census exactly when it has
    # checks and no word of populations has any of their forms.
    def census_mismatches(cadr, populations)
      tables = Tables.new(cadr)
      words = decode(cadr, populations).values.flatten(1).map(&:last)
      unused = checks(tables).select { _1.entry[1] && tables.status(*_1.entry) != "settled" }.group_by(&:entry)
                             .reject { |_, entry_checks| entry_checks.any? { |check| words.any?(&check.test) } }.keys
      marked = cadr.metadata.fetch("census").map { cadr.entry(_1[:fact]).then { |e| [e.section, e.name] } }
      (unused - marked) + (marked - unused)
    end

    # The control-store address ranges a section list (mcr1.sections)
    # loads; a line of another shape is an error.
    private_class_method def imem_ranges(text)
      lines = text.lines(chomp: true)
      raise CensusError, "section list has more than #{Microload::MAX_SECTIONS} lines" if lines.size > Microload::MAX_SECTIONS

      lines.map { SECTION_LINE.match(_1) || raise(CensusError, "malformed section line #{_1.inspect}") }
           .select { _1[:kind] == "imem" }
           .map { |line| Integer(line[:address], 10).then { _1...(_1 + Integer(line[:count], 10)) } }
    end

    # The [address, word] pairs of image at the addresses ranges cover, each
    # once and ascending, so overlapping sections count once, as loaded.
    private_class_method def loaded_words(ranges, image)
      raise CensusError, "a section loads outside the control store" unless ranges.all? { _1.end <= image.size }

      ranges.flat_map(&:to_a).uniq.sort.map { [_1, image[_1]] }
    end

    private_class_method def decode(cadr, populations)
      decoder = Decoder.new(cadr)
      populations.to_h { |pop| [pop.name, pop.words.map { |address, word| [address, decoder.call(word)] }] }
    end

    private_class_method def unlisted?(tables, table, code) = tables.find_entry(table, code).nil?

    private_class_method def m_source(w, tables) =
      w.fetch("m_functional").zero? ? "M memory" : "functional #{tables.label("m_sources", w.fetch("m_address"))}"

    private_class_method def destination(w, tables) =
      if w.fetch("dest_a_select") == 1 then "A memory"
      else "#{tables.label("functional_destinations", w.fetch("dest_functional"))}, M memory"
      end

    private_class_method def class_features(w, klass, tables)
      case klass
      in "ALU"
        function = w.fetch("alu_conditional") == 1 ? format("conditional %02d", w.fetch("alu_function")) : tables.label("alu_functions", w.fetch("alu_function"))
        [["ALU function", function], ["output bus", tables.label("output_bus", w.fetch("output_bus"))],
         ["Q control", tables.label("q_control", w.fetch("q_control"))], ["carry in", w.fetch("carry_in").to_s],
         ["destination", destination(w, tables)], ["destination bit 24", w.fetch("dest_unused_24").to_s],
         ["ALU bit 9", w.fetch("alu_unused_9").to_s]]
      in "BYTE"
        [["byte mode", tables.byte_mode(w.fetch("byte_mr"), w.fetch("byte_sr"))],
         ["destination", destination(w, tables)], ["destination bit 24", w.fetch("dest_unused_24").to_s]]
      in "JUMP"
        test = w.fetch("jump_test_kind").zero? ? "bit test" : "condition #{tables.label("jump_conditions", w.fetch("jump_test"))}"
        [["jump condition", "#{test}, invert #{w.fetch("jump_invert")}"],
         ["jump transfer", "#{tables.transfer(w.fetch("jump_r"), w.fetch("jump_p"), "JUMP")}, n #{w.fetch("jump_n")}"]]
      in "DISPATCH"
        [["dispatch options", %w[dispatch_map dispatch_push_own_address dispatch_advance_stream dispatch_unused_23]
          .map { "#{_1.delete_prefix("dispatch_")} #{w.fetch(_1)}" }.join(", ")],
         ["dispatch length", w.fetch("dispatch_length").to_s]]
      end
    end

    private_class_method def unverified_section(decoded, checks, tables, names)
      rows = checks.map do |check|
        hits = names.to_h { |name| [name, decoded.fetch(name).select { |_, w| check.test.call(w) }.map(&:first)] }
        table, name = check.entry
        status = name ? tables.status(table, name) : "unlisted"
        [check, status, hits]
      end
      header = "| cadr.dl entry | status | form | #{names.join(" | ")} | first addresses |\n|#{"---|" * (names.size + 4)}\n"
      body = rows.map do |check, status, hits|
        addresses = names.filter_map { |n| "#{n} #{hits[n].first(ADDRESSES_SHOWN).join(" ")}" unless hits[n].empty? }.join("; ")
        "| #{check.entry.compact.join(" / ")} | #{status} | #{check.form} | #{names.map { hits[_1].size }.join(" | ")} | #{addresses} |\n"
      end.join
      unused, used = rows.partition { |_, _, hits| hits.values.all?(&:empty?) }
      list = ->(selected) { selected.map { |check, _, _| "* #{check.entry.compact.join(" / ")}: #{check.form}\n" }.join }
      "\n## Unverified and stop forms\n\nAddresses are decimal control-store addresses.\n\n#{header}#{body}" \
        "\n### Forms no word of #{names.join(" or ")} has\n\n#{list.(unused)}" \
        "\n### Forms some word has\n\n#{list.(used)}"
    end

    private_class_method def dimension_sections(decoded, tables, names)
      tallies = names.to_h { |name| [name, decoded.fetch(name).flat_map { |_, w| features(w, tables) }.tally] }
      dimensions = tallies.values.flat_map(&:keys).map(&:first).uniq
      dimensions.map do |dimension|
        values = tallies.values.flat_map(&:keys).select { _1.first == dimension }.uniq.sort
        rows = values.map { |key| "| #{key.last} | #{names.map { tallies[_1].fetch(key, 0) }.join(" | ")} |\n" }.join
        "\n## #{dimension}\n\n| value | #{names.join(" | ")} |\n|#{"---|" * (names.size + 1)}\n#{rows}"
      end.join
    end

    private_class_method def dmem_section(cadr, dmem)
      fields = cadr.dispatch_memory.fields.to_h { [_1.name, [_1.low, (1 << (_1.high - _1.low + 1)) - 1]] }
      bit = ->(word, name) { fields.fetch(name).then { |low, mask| (word >> low) & mask } }
      tally = dmem.map { |word| %w[r p n].map { "#{_1} #{bit.(word, _1)}" }.join(", ") }.tally.sort
      rows = tally.map { |key, count| "| #{key} | #{count} |\n" }.join
      "\n## MCR1 dispatch memory\n\nAll #{dmem.size} entries by transfer bits.\n\n| entry | count |\n|---|---|\n#{rows}"
    end

    # A word's form: its class and every other dimension, without the class
    # prefix the POPJ and misc-function values carry.
    private_class_method def form(w, tables)
      klass = w.fetch("class")
      parts = features(w, tables).drop(1).map { |dimension, value| "#{dimension}: #{value.delete_prefix("#{klass} ")}" }
      "#{klass}; #{parts.join("; ")}"
    end

    private_class_method def forms_section(decoded, tables, names)
      forms = names.to_h { |name| [name, decoded.fetch(name).map { |_, w| form(w, tables) }.tally] }
      total = ->(key) { forms.values.sum { _1.fetch(key, 0) } }
      rows = forms.values.flat_map(&:keys).uniq.sort_by { |key| [-total.(key), key] }
                  .map { |key| "| #{names.map { forms[_1].fetch(key, 0) }.join(" | ")} | #{key} |\n" }
      "\n## Forms by count\n\nEvery distinct combination of the dimensions above, most frequent first.\n\n" \
        "| #{names.join(" | ")} | form |\n|#{"---|" * (names.size + 1)}\n#{rows.join}"
    end
  end
end
