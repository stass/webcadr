# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"

module LM
  module Gen
    # Turns a profile's layout table (profiles/*/layout.json) and the
    # instruction-fetch rule of its fef table (profiles/*/fef.json), both
    # parsed with symbolized keys, into the C header include/lm/address_layout.h
    # that the access funnel (src/core/mem.c) routes with.
    #
    # The virtual address space it describes (design.md sections 4.3, 4.4):
    #
    #   [0, paged limit)            paged space, translated through xlate
    #   [paged limit, window base)  the gap, which E4 has not settled
    #   [window base, 2^pointer)    the direct windows, one after another
    #
    # The paged limit is the lowest window address the microcode assigns
    # below mapped_bits (`internal`); the window base is the lowest window
    # address. A window with no microcode counterpart (the Multibus window)
    # is not routed. Everything is validated before anything is written:
    # the page geometry agrees with itself and with PAGE-SIZE, each routed
    # window's constant, microcode and internal addresses agree, windows are
    # page aligned, distinct and inside the pointer, and the halfword rule
    # selects the two 16-bit halves of a word.
    module AddressLayout
      Space = Data.define(:page_bits, :page_size, :mapped_bits, :pointer_bits, :pages, :status, :confirm)
      Window = Data.define(:name, :address, :limit, :sources)
      Fetch = Data.define(:even, :odd, :size, :per_word, :citation)

      MAX_POINTER_BITS = 31
      HALFWORD_BITS = 16
      WINDOW_NAME = /\A[a-z][a-z0-9_]*\z/
      PROFILE_NAME = /\A[A-Za-z0-9_-][A-Za-z0-9._-]*\z/
      CITATION_FILE = %r{\A[A-Za-z0-9_.-]+(?:/[A-Za-z0-9_.-]+)*\z}
      COMMENT_WIDTH = 72

      module_function

      def call(layout, fef, profile:)
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(PROFILE_NAME)

        check_table(layout, "layout")
        check_table(fef, "fef")
        space = address_space(layout)
        section = hash(layout[:address_windows], "address_windows")
        routed = routed_windows(section, space)
        unrouted = section[:entries].select { _1[:microcode].nil? }.map { _1[:window] }
        render(profile:, space:, windows: routed, unrouted:, confirm: text(section[:confirm], "address_windows confirm"),
               fetch: instruction_fetch(fef))
      end

      def check_table(table, name)
        raise LM::Error, "#{name}: not a table" unless table.is_a?(Hash)
        raise LM::Error, "#{name}: table is #{table[:table].inspect}, not #{name.inspect}" unless table[:table] == name
      end

      def address_space(layout)
        space = hash(layout[:address_space], "address_space")
        page_bits = int(space, :page_bits, within: 1..16)
        pointer_bits = int(space, :pointer_bits, within: (page_bits + 2)..MAX_POINTER_BITS)
        mapped_bits = int(space, :mapped_bits, within: (page_bits + 1)...pointer_bits)
        expect(int(space, :page_size, within: 1..), wanted: 1 << page_bits, what: "address_space page_size")
        expect(int(space, :pages, within: 1..), wanted: 1 << (mapped_bits - page_bits), what: "address_space pages")
        expect(page_size_constant(layout), wanted: 1 << page_bits, what: "PAGE-SIZE")
        Space.new(page_bits:, page_size: 1 << page_bits, mapped_bits:, pointer_bits:, pages: 1 << (mapped_bits - page_bits),
                  status: text(space[:status], "address_space status"),
                  confirm: text(space[:confirm], "address_space confirm"))
      end

      def page_size_constant(layout)
        entries = hash(layout[:constants], "constants")[:entries]
        raise LM::Error, "constants: entries is not a list" unless entries.is_a?(Array)

        entry = entries.find { _1.is_a?(Hash) && _1[:name] == "PAGE-SIZE" } or raise LM::Error, "constants: no PAGE-SIZE"
        int(entry, :value, within: 1..)
      end

      # The routed windows in ascending address order, each running to the
      # next one's address and the last to the end of the pointer. A window the
      # microcode does not assign must share a routed window's address, so
      # leaving it out drops no address.
      def routed_windows(section, space)
        entries = section[:entries]
        raise LM::Error, "address_windows: entries is not a list" unless entries.is_a?(Array)

        routed, unrouted = entries.map { hash(_1, "address_windows entry") }.partition { !_1[:microcode].nil? }
        windows = routed.map { window(_1, space) }.sort_by(&:address)
        raise LM::Error, "address_windows: no window has a microcode address" if windows.empty?

        check_distinct(windows)
        unrouted.each { check_unrouted(_1, windows) }
        limits = windows.drop(1).map(&:address) + [1 << space.pointer_bits]
        windows.zip(limits).map { |w, limit| w.with(limit:) }
      end

      def window(entry, space)
        name = window_name(entry)
        address = int(entry, :address, within: (1 << space.mapped_bits)...(1 << space.pointer_bits))
        microcode = hash(entry[:microcode], "#{name} microcode")
        internal = hash(entry[:internal], "#{name} internal")
        expect(int(microcode, :value, within: 0..), wanted: address, what: "#{name} microcode address")
        expect(int(internal, :value, within: 0..), wanted: address - (1 << space.mapped_bits), what: "#{name} internal address")
        raise LM::Error, "#{name}: address #{address} is not page aligned" unless (address % space.page_size).zero?

        Window.new(name:, address:, limit: nil,
                   sources: [entry, microcode, internal].map { source(_1, name) })
      end

      def check_unrouted(entry, windows)
        name = window_name(entry)
        raise LM::Error, "#{name}: an internal address without a microcode one" unless entry[:internal].nil?
        return if windows.any? { _1.address == entry[:address] }

        raise LM::Error, "#{name}: a window the microcode does not assign must share a routed window's address"
      end

      def window_name(entry)
        name = entry[:window]
        raise LM::Error, "address_windows: bad window name #{name.inspect}" unless name.is_a?(String) && name.match?(WINDOW_NAME)

        name
      end

      def check_distinct(windows)
        dup = windows.map(&:name).tally.find { _2 > 1 }
        raise LM::Error, "address_windows: window #{dup.first} appears twice" if dup

        shared = windows.each_cons(2).find { _1.address == _2.address }
        raise LM::Error, "address_windows: #{shared[0].name} and #{shared[1].name} share address #{shared[0].address}" if shared
      end

      # "NAME file:line" for a window's cited constant or assignment.
      def source(entry, window)
        name = text(entry[:name], "#{window} name")
        "#{name} #{citation(entry[:citation], window)}"
      end

      def citation(value, owner)
        cite = hash(value, "#{owner} citation")
        file = cite[:file]
        raise LM::Error, "#{owner}: bad citation file #{file.inspect}" unless file.is_a?(String) && file.match?(CITATION_FILE)

        "#{file}:#{int(cite, :line, within: 1..)}"
      end

      def instruction_fetch(fef)
        fetch = hash(fef[:instruction_fetch], "instruction_fetch")
        expect(int(fetch, :halfwords_per_word, within: 1..), wanted: 2, what: "instruction_fetch halfwords_per_word")
        even, odd = %i[even_pc odd_pc].map { half(fetch, _1) }
        raise LM::Error, "instruction_fetch: even and odd PCs select the same half" if even == odd

        Fetch.new(even:, odd:, size: HALFWORD_BITS, per_word: 2, citation: citation(fetch[:citation], "instruction_fetch"))
      end

      def half(fetch, key)
        field = hash(fetch[key], "instruction_fetch #{key}")
        expect(int(field, :size, within: 1..), wanted: HALFWORD_BITS, what: "instruction_fetch #{key} size")
        position = int(field, :position, within: 0..)
        raise LM::Error, "instruction_fetch #{key}: position #{position} is not a half" unless [0, HALFWORD_BITS].include?(position)

        position
      end

      def hash(value, what)
        raise LM::Error, "#{what}: not an object" unless value.is_a?(Hash)

        value
      end

      def int(entry, key, within:)
        value = entry[key]
        raise LM::Error, "#{key}: #{value.inspect} is not an integer in #{within}" unless value.is_a?(Integer) && within.cover?(value)

        value
      end

      def expect(actual, wanted:, what:)
        raise LM::Error, "#{what} is #{actual}, not #{wanted}" unless actual == wanted
      end

      # Free text for a C comment: printable ASCII that cannot end it.
      def text(value, what)
        raise LM::Error, "#{what}: not printable ASCII text" unless value.is_a?(String) && value.match?(/\A[ -~]*\z/)
        raise LM::Error, "#{what}: contains a comment delimiter" if value.include?("*/") || value.include?("/*")

        value
      end

      def wrap(prose) =
        prose.split.each_with_object([+""]) { |word, lines|
          lines << +"" if !lines.last.empty? && lines.last.size + word.size + 1 > COMMENT_WIDTH
          lines.last << (lines.last.empty? ? word : " #{word}")
        }

      def comment(prose) = ["/*", *wrap(prose).map { " * #{_1}" }, " */"]

      def define(name, value) = "#define #{name} #{value}"

      def render(profile:, space:, windows:, unrouted:, confirm:, fetch:)
        lines = [
          "/* SPDX-License-Identifier: MIT */",
          "/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */",
          "/* Generated by tools/gen-address-layout from profiles/#{profile}/layout.json and */",
          "/* profiles/#{profile}/fef.json; do not edit. Run `make generate` after changing them. */",
          "",
          *comment("The virtual address layout the access funnel routes with (design.md sections 4.3 and 4.4): " \
                   "the paged space [0, LM_PAGED_LIMIT) is translated through xlate, the gap " \
                   "[LM_PAGED_LIMIT, LM_WINDOW_BASE) stops with a report, and the windows from LM_WINDOW_BASE " \
                   "to LM_VADDR_LIMIT go to their handlers. Addresses count words."),
          "",
          "#ifndef LM_ADDRESS_LAYOUT_H",
          "#define LM_ADDRESS_LAYOUT_H",
          "",
          *comment("address_space (#{space.status}): pages of LM_PAGE_SIZE words, numbered by the pointer bits " \
                   "from LM_PAGE_BITS below LM_MAPPED_BITS. Confirm: #{space.confirm}"),
          define("LM_PAGE_BITS", space.page_bits),
          define("LM_PAGE_SIZE", "#{space.page_size}u"),
          define("LM_MAPPED_BITS", space.mapped_bits),
          define("LM_POINTER_BITS", space.pointer_bits),
          define("LM_VIRTUAL_PAGES", "#{space.pages}u"),
          define("LM_VADDR_LIMIT", "#{1 << space.pointer_bits}u"),
          "",
          *comment("PROVISIONAL (E4): the paged space ends at the lowest window address the microcode assigns " \
                   "below LM_MAPPED_BITS (#{windows.first.sources.last}). Until E4 settles what an address " \
                   "between it and the windows reaches, such an access stops with a report."),
          define("LM_PAGED_LIMIT", "#{windows.first.address - (1 << space.mapped_bits)}u"),
          define("LM_WINDOW_BASE", "#{windows.first.address}u"),
          "",
          *comment("address_windows, ascending: X(NAME, lowest address, address past the end). Each window runs " \
                   "to the next one. A window with no microcode counterpart is not routed: " \
                   "#{unrouted.empty? ? "none" : unrouted.join(", ")}. Confirm: #{confirm}"),
          *windows.flat_map { comment("#{_1.name}: #{_1.sources.join("; ")}") },
          "#define LM_WINDOWS(X) \\",
          *windows.each_with_index.map { |w, i|
            "\tX(#{w.name.upcase}, #{w.address}u, #{w.limit}u)#{i == windows.size - 1 ? '' : ' \\'}"
          },
          define("LM_WINDOW_COUNT", windows.size),
          "",
          *comment("fef instruction_fetch (#{fetch.citation}): the halfword at PC is in word PC / " \
                   "LM_FEF_HALFWORDS_PER_WORD of the FEF, at LM_FEF_EVEN_PC_POS when PC is even and " \
                   "LM_FEF_ODD_PC_POS when it is odd, LM_FEF_HALFWORD_SIZE bits wide."),
          define("LM_FEF_HALFWORDS_PER_WORD", "#{fetch.per_word}u"),
          define("LM_FEF_HALFWORD_SIZE", fetch.size),
          define("LM_FEF_EVEN_PC_POS", fetch.even),
          define("LM_FEF_ODD_PC_POS", fetch.odd),
          "",
          "#endif"
        ]
        "#{lines.join("\n")}\n"
      end
    end
  end
end
