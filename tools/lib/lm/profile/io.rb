# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"
require_relative "io_facts"

module LM
  module Profile
    # The io table: the Xbus and Unibus windows of the virtual address space,
    # the device registers the microcode names, the Unibus input channel the
    # interrupt microcode fills, the keyboard's wired channel, the interrupt
    # dispatch, the Chaosnet registers and buffer leader, what the display
    # profile can settle, and which device inputs reach Lisp through
    # microcode buffers (experiment E12), from six release files
    # (docs/source-map.md).
    #
    # * The microcode (sys/ucadr/uc-cadr.lisp, uc-interrupt.lisp), read as
    #   the assembler takes it for the CADR (Profile.microcode_items):
    #   - assigns: each (ASSIGN name value) of ASSIGNS. A name assigned more
    #     than once must get the same value every time.
    #   - windows (derived): the Xbus I/O and Unibus windows from the
    #     INTERNAL- bases, which the microcode compares with addresses whose
    #     sign bit (bit 24) is cleared; the LOWEST- bases must be the same
    #     windows with that bit set.
    #   - devices: each device-address assign placed in its window, with its
    #     word offset in the Xbus window or its Unibus byte address.
    #   - interrupts: the interrupt-status bits the handler INTR tests, the
    #     Unibus vectors it dispatches on before searching the channel list,
    #     and the Xbus sources INTRX0 to INTRX2 poll: the TV flag bit, what
    #     the TV (frame clock) interrupt calls, and the disk request bit.
    # * The constants file (sys/cold/qcom.lisp): channel_words and
    #   channel_csr_bits (UNIBUS-CHANNEL-QS, UNIBUS-CSR-BIT-VALUES),
    #   chaos_hardware and chaos_buffer_leader, the Lisp definitions of the
    #   two window bases, and the names of the keyboard character fields
    #   (whose values are in the word table).
    # * The cold-load window code (sys/window/cold.lisp): the Lisp side of
    #   the Unibus window (VIRTUAL-UNIBUS-ADDRESS), the keyboard's wired
    #   channel (INITIALIZE-WIRED-KBD-BUFFER) and the keyboard CSR values
    #   SET-MOUSE-MODE writes.
    # * The window definitions (sys/window/tvdefs.lisp): a screen's default
    #   bits per pixel.
    module Io
      CONSTANTS = "sys/cold/qcom.lisp"
      CADR = "sys/ucadr/uc-cadr.lisp"
      INTERRUPT = "sys/ucadr/uc-interrupt.lisp"
      COLD_WINDOW = "sys/window/cold.lisp"
      TV_DEFS = "sys/window/tvdefs.lisp"
      # The release files extract reads, each with its reader options.
      SOURCES = { CONSTANTS => {}, CADR => { base: 8 }, INTERRUPT => { base: 8 }, COLD_WINDOW => {},
                  TV_DEFS => {} }.freeze

      WINDOW_BASES = %w[LOWEST-IO-SPACE-VIRTUAL-ADDRESS LOWEST-UNIBUS-VIRTUAL-ADDRESS
                        INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS INTERNAL-LOWEST-UNIBUS-VIRTUAL-ADDRESS].freeze
      # Each microcode name for a device address, with the device it serves.
      DEVICE_ADDRESSES = {
        "TV-REGS-ADDRESS-BASE" => "tv", "DISK-REGS-ADDRESS-BASE" => "disk",
        "DISK-RUN-LIGHT-VIRTUAL-ADDRESS" => "run_lights", "CHAOS-CSR-ADDRESS" => "chaosnet",
        "MICROSECOND-CLOCK-HARDWARE-VIRTUAL-ADDRESS" => "clock",
        "MICROSECOND-CLOCK-PHYSICAL-ADDRESS" => "clock", "MOUSE-HARDWARE-VIRTUAL-ADDRESS" => "mouse",
        "BEEP-HARDWARE-VIRTUAL-ADDRESS" => "beeper",
        "INTERRUPT-STATUS-HARDWARE-VIRTUAL-ADDRESS" => "unibus_interface",
        "CLEAR-INTERRUPT-HARDWARE-VIRTUAL-ADDRESS" => "unibus_interface",
        "INTERRUPT-CONTROL-HARDWARE-VIRTUAL-ADDRESS" => "unibus_interface",
        "UNIBUS-MAP-VIRTUAL-BASE-ADDRESS" => "unibus_interface"
      }.freeze
      # Assigns whose value is already a Unibus address or vector.
      UNIBUS_ASSIGNS = %w[INTERVAL-TIMER-VECTOR INTERVAL-TIMER-UNIBUS-ADDRESS
                          MICROSECOND-CLOCK-UNIBUS-ADDRESS].freeze
      ASSIGNS = [*WINDOW_BASES, *DEVICE_ADDRESSES.keys, *UNIBUS_ASSIGNS].freeze
      # The address bit the CADR map ignores (uc-cadr.lisp), which the
      # LOWEST- window bases set and the INTERNAL- ones clear.
      SIGN_BIT = 24
      # The keyboard's character fields, in the word table's q_fields.
      KBD_FIELD_PREFIX = "%%KBD-"
      # The handlers the E12 classification looks for.
      CHAOS_HANDLER = "CHAOS-INTR"
      TIMER_HANDLER = "INTR-INTERVAL-TIMER"
      MOUSE_ROUTINE = "TRACK-MOUSE"
      ORDER = %w[assigns windows devices channel_words channel_csr_bits keyboard_channel keyboard_modes
                 keyboard_fields interrupts chaos_hardware chaos_buffer_leader display e12].freeze
      WINDOW_CONFIRM = "E9: read IO-SPACE-VIRTUAL-ADDRESS and UNIBUS-VIRTUAL-ADDRESS in the booted LOD2 world " \
                       "and compare a Unibus register read through %UNIBUS-READ with one through its address"
      DISPLAY_CONFIRM = "S4.2: frame dumps of the booted world; MAIN-SCREEN-WIDTH, -HEIGHT and " \
                        "-LOCATIONS-PER-LINE are defined in sys/window/shwarm.lisp, which the profile " \
                        "reader does not read (TODO.md)"
      E12_CONFIRM = "E12: trace the device interrupt paths in usim and compare the guest-visible buffers"

      module_function

      # The table's facts, for strata/io.dl (IoFacts).
      def facts(sections) = IoFacts.call(sections)

      # The table's sections, in a fixed order, from the files in SOURCES.
      def extract(constants, cadr, interrupt, cold_window, tv_defs)
        items = { cadr => Profile.microcode_items(cadr), interrupt => Profile.microcode_items(interrupt) }
        assigns = assigns(items)
        windows = windows(assigns, constants:, cold_window:)
        keyboard = keyboard_channel(cold_window)
        interrupts = interrupts(interrupt, items.fetch(interrupt), assigns:)
        sections = {
          "assigns" => { "form" => "ASSIGN", "entries" => assigns.values },
          "windows" => windows, "devices" => devices(assigns, windows),
          "channel_words" => Profile.enumeration(constants, "UNIBUS-CHANNEL-QS"),
          "channel_csr_bits" => Profile.alternating(constants, "UNIBUS-CSR-BIT-VALUES"),
          "keyboard_channel" => keyboard, "keyboard_modes" => keyboard_modes(cold_window),
          "keyboard_fields" => keyboard_fields(constants), "interrupts" => interrupts,
          "chaos_hardware" => Profile.alternating(constants, "CHAOS-HARDWARE-VALUES"),
          "chaos_buffer_leader" => Profile.enumeration(constants, "CHAOS-BUFFER-LEADER-QS"),
          "display" => display(tv_defs), "e12" => e12(keyboard:, interrupts:)
        }
        ORDER.to_h { [_1, sections.fetch(_1)] }
      end

      # Each name in ASSIGNS with its value and every (ASSIGN name value)
      # giving it; a name assigned twice must get one value.
      def assigns(items)
        found = items.flat_map do |file, list|
          list.filter_map do |item|
            next unless item in LispReader::List[items: [LispReader::Sym[name: "ASSIGN"], LispReader::Sym[name:], value],
                                                 tail: nil]
            next unless ASSIGNS.include?(name)

            [name, Profile.expect_integer(value, file:, list: name), file.cite(item)]
          end
        end
        ASSIGNS.to_h do |name|
          given = found.select { _1.first == name }
          raise ExtractError, "microcode: #{name} is not assigned" if given.empty?
          raise ExtractError, "microcode: #{name} is assigned different values" if given.map { _1[1] }.uniq.size > 1

          [name, { "name" => name, "value" => given.first[1], "citations" => given.map(&:last) }]
        end
      end

      # The Xbus I/O window runs from the I/O base to the Unibus base, and
      # the Unibus window from there to the top of the 24-bit space the map
      # translates. Lisp's own definitions must agree.
      def windows(assigns, constants:, cold_window:)
        value = ->(name) { assigns.fetch(name).fetch("value") }
        io, unibus = %w[IO-SPACE UNIBUS].map { value.("INTERNAL-LOWEST-#{_1}-VIRTUAL-ADDRESS") }
        %w[IO-SPACE UNIBUS].each do |space|
          next if value.("LOWEST-#{space}-VIRTUAL-ADDRESS") == value.("INTERNAL-LOWEST-#{space}-VIRTUAL-ADDRESS") |
                                                                (1 << SIGN_BIT)

          raise ExtractError, "#{CADR}: LOWEST-#{space}-VIRTUAL-ADDRESS is not its INTERNAL- base with bit #{SIGN_BIT} set"
        end
        raise ExtractError, "#{CADR}: the window bases are out of order" unless 0 <= io && io < unibus &&
                                                                                unibus < (1 << SIGN_BIT)

        lisp = lisp_window_bases(constants, assigns)
        unibus_address = lisp_unibus_address(cold_window, unibus:)
        { "status" => "derived",
          "xbus_io" => { "first" => io, "limit" => unibus, "alias_bit" => SIGN_BIT },
          "unibus" => { "first" => unibus, "limit" => 1 << SIGN_BIT, "alias_bit" => SIGN_BIT,
                        "byte_address" => "2 * (address - first)" },
          "rule" => "word addresses; the map ignores bit #{SIGN_BIT}, so each window is also reached with it set " \
                    "(the LOWEST- bases); a Unibus byte address is twice the word offset, as Lisp's " \
                    "VIRTUAL-UNIBUS-ADDRESS computes",
          "derived_from" => assigns.values_at(*WINDOW_BASES).map { _1.slice("name", "citations") },
          "lisp" => [*lisp, unibus_address], "confirm" => WINDOW_CONFIRM }
      end

      # (DEFCONST name (%P-LDB-OFFSET ppss address offset)) for the two Lisp
      # window bases: the address must be the microcode's LOWEST- base. What
      # the form yields at cold load is not settled here (WINDOW_CONFIRM).
      def lisp_window_bases(constants, assigns)
        { "IO-SPACE-VIRTUAL-ADDRESS" => "LOWEST-IO-SPACE-VIRTUAL-ADDRESS",
          "UNIBUS-VIRTUAL-ADDRESS" => "LOWEST-UNIBUS-VIRTUAL-ADDRESS" }.map do |name, microcode|
          call = Profile.single_call(constants, heads: ["DEFCONST"], name:, top_level: true)
          unless call.items[2] in LispReader::List[items: [LispReader::Sym[name: "%P-LDB-OFFSET"],
                                                           LispReader::Int[value: ppss], LispReader::Int[value: address],
                                                           LispReader::Int[value: offset]], tail: nil]
            raise ExtractError, "#{constants.path}:#{call.line}: #{name} is not (%P-LDB-OFFSET ppss address offset)"
          end
          unless address == assigns.fetch(microcode).fetch("value")
            raise ExtractError, "#{constants.path}:#{call.line}: #{name} disagrees with #{microcode}"
          end

          spec = Profile.byte_spec(ppss)
          { "name" => name, "status" => "unverified", "address" => address, "offset" => offset, "confirm" => WINDOW_CONFIRM,
            "byte" => { "position" => spec.position, "size" => spec.size }, "citation" => constants.cite(call) }
        end
      end

      # The CADR clause of VIRTUAL-UNIBUS-ADDRESS: (%MAKE-POINTER-OFFSET
      # DTP-FIX (LSH base shift) (LSH ADR -1)), the base being the Unibus
      # window's and the offset half the byte address.
      def lisp_unibus_address(file, unibus:)
        clause = cadr_clause(file, "VIRTUAL-UNIBUS-ADDRESS")
        unless clause in [LispReader::List[items: [LispReader::Sym[name: "%MAKE-POINTER-OFFSET"], LispReader::Sym,
                                                   LispReader::List[items: [LispReader::Sym[name: "LSH"],
                                                                            LispReader::Int[value: high],
                                                                            LispReader::Int[value: 0..31 => shift]]],
                                                   LispReader::List[items: [LispReader::Sym[name: "LSH"], LispReader::Sym,
                                                                            LispReader::Int[value: -1]]]],
                                           tail: nil] => form]
          raise ExtractError, "#{file.path}: VIRTUAL-UNIBUS-ADDRESS's CADR clause has an unexpected shape"
        end
        raise ExtractError, "#{file.path}:#{form.line}: VIRTUAL-UNIBUS-ADDRESS disagrees with the Unibus window" \
          unless high << shift == unibus

        { "name" => "VIRTUAL-UNIBUS-ADDRESS", "first" => high << shift, "byte_address_shift" => 1,
          "citation" => file.cite(form) }
      end

      # The forms after CADR-TYPE-CODE in the one clause of DEFUN name that
      # starts with it.
      def cadr_clause(file, name)
        defun = Profile.single_call(file, heads: ["DEFUN"], name:, top_level: true)
        clauses = nodes(defun).filter_map do |node|
          node.items.drop(1) if node in LispReader::List[items: [LispReader::Sym[name: "CADR-TYPE-CODE"], *], tail: nil]
        end
        raise ExtractError, "#{file.path}:#{defun.line}: #{name} has #{clauses.size} CADR clauses, expected 1" \
          unless clauses.size == 1

        clauses.first
      end

      def devices(assigns, windows)
        xbus, unibus = windows.values_at("xbus_io", "unibus")
        entries = DEVICE_ADDRESSES.map do |name, device|
          address = assigns.fetch(name).fetch("value")
          place = if (xbus.fetch("first")...xbus.fetch("limit")).cover?(address)
                    { "window" => "xbus_io", "offset" => address - xbus.fetch("first") }
                  elsif (unibus.fetch("first")...unibus.fetch("limit")).cover?(address)
                    { "window" => "unibus", "unibus_address" => 2 * (address - unibus.fetch("first")) }
                  else raise ExtractError, "#{CADR}: #{name} is in neither window"
                  end
          { "name" => name, "device" => device, "address" => address, **place,
            "citations" => assigns.fetch(name).fetch("citations") }
        end
        { "status" => "derived", "rule" => "placed by windows", "derived_from" => %w[assigns windows],
          "confirm" => WINDOW_CONFIRM, "entries" => entries }
      end

      # INITIALIZE-WIRED-KBD-BUFFER's (%P-DPB value field (+ channel word))
      # forms, at the top of its body: the channel it builds at address
      # channel for the keyboard, then the system-communication word it
      # links the channel list from.
      def keyboard_channel(file)
        defun = Profile.single_call(file, heads: ["DEFUN"], name: "INITIALIZE-WIRED-KBD-BUFFER", top_level: true)
        body = defun.items.drop(3)
        stores = body.filter_map { channel_store(file, _1) }
        raise ExtractError, "#{file.path}:#{defun.line}: no channel stores" if stores.empty?
        raise ExtractError, "#{file.path}:#{defun.line}: channel stores use more than one address" \
          unless stores.map { _1.fetch("channel") }.uniq.size == 1

        channel = stores.first.fetch("channel")
        link = body.find do
          _1 in LispReader::List[items: [LispReader::Sym[name: "SETF"],
                                         LispReader::List[items: [LispReader::Sym[name: "SYSTEM-COMMUNICATION-AREA"],
                                                                  LispReader::Sym]],
                                         LispReader::Int[value: ^channel]], tail: nil]
        end
        raise ExtractError, "#{file.path}:#{defun.line}: the channel is not linked into the interrupt list" unless link

        { "function" => "INITIALIZE-WIRED-KBD-BUFFER", "channel" => channel,
          "list_head" => { "word" => link.items[1].items[1].name, "citation" => file.cite(link) },
          "entries" => stores.map { _1.except("channel") } }
      end

      # One (%P-DPB value field (+ channel word)) form as an entry; value is
      # an integer or (VIRTUAL-UNIBUS-ADDRESS unibus-address). nil for any
      # other form.
      def channel_store(file, form)
        case form
        in LispReader::List[items: [LispReader::Sym[name: "%P-DPB"], value, LispReader::Sym[name: field],
                                    LispReader::List[items: [LispReader::Sym[name: "+"], LispReader::Int[value: channel],
                                                             LispReader::Sym[name: word]], tail: nil]], tail: nil]
          stored = case value
                   in LispReader::Int[value: number] then { "value" => number }
                   in LispReader::List[items: [LispReader::Sym[name: "VIRTUAL-UNIBUS-ADDRESS"],
                                               LispReader::Int[value: number]], tail: nil]
                     { "unibus_address" => number }
                   else return nil
                   end
          { "channel" => channel, "word" => word, "field" => field, **stored, "citation" => file.cite(form) }
        else nil
        end
      end

      # SET-MOUSE-MODE's CADR clause: (SELECTQ MODE (mode (%UNIBUS-WRITE
      # address value)) ...), the keyboard CSR value for each mode.
      def keyboard_modes(file)
        clause = cadr_clause(file, "SET-MOUSE-MODE")
        unless clause in [LispReader::List[items: [LispReader::Sym[name: "SELECTQ"], LispReader::Sym, *cases], tail: nil]]
          raise ExtractError, "#{file.path}: SET-MOUSE-MODE's CADR clause is not a SELECTQ"
        end

        entries = cases.filter_map do |item|
          next unless item in LispReader::List[items: [LispReader::Sym[name: mode],
                                                       LispReader::List[items: [LispReader::Sym[name: "%UNIBUS-WRITE"],
                                                                                LispReader::Int[value: address],
                                                                                LispReader::Int[value:]], tail: nil]],
                                               tail: nil]

          { "mode" => mode, "unibus_address" => address, "value" => value, "citation" => file.cite(item) }
        end
        raise ExtractError, "#{file.path}: SET-MOUSE-MODE writes no CSR values" if entries.empty?

        { "function" => "SET-MOUSE-MODE", "entries" => entries }
      end

      def keyboard_fields(constants)
        names = Profile.alternating(constants, "Q-FIELD-VALUES").fetch("entries")
                       .map { _1.fetch("name") }.select { _1.start_with?(KBD_FIELD_PREFIX) }
        raise ExtractError, "#{constants.path}: no #{KBD_FIELD_PREFIX} fields" if names.empty?

        { "table" => "word", "list" => "word_q_fields", "names" => names }
      end

      # The interrupt handler's tests, read from three spans of its code:
      # INTR (the interrupt-status register), INTRX0 (the TV interrupt and
      # the frame-clock work it does) and INTRX1 (the disk).
      def interrupts(file, items, assigns:)
        status = span(file, items, from: "INTR", to: "INTR-0")
        tv = span(file, items, from: "INTRX0", to: "INTRX1")
        disk = span(file, items, from: "INTRX1", to: "INTRX2")
        status_address = assigns.fetch("INTERRUPT-STATUS-HARDWARE-VIRTUAL-ADDRESS").fetch("value")
        read = one(file, status, "a read of the interrupt-status register") do
          _1 in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: "VMA-START-READ"]]],
                                         LispReader::List[items: [LispReader::Sym[name: "A-CONSTANT"],
                                                                  LispReader::Int[value: ^status_address]]]]]
        end
        { "status_register" => { "name" => "INTERRUPT-STATUS-HARDWARE-VIRTUAL-ADDRESS", "citation" => file.cite(read) },
          "status_fields" => status_fields(file, status),
          "unibus_vectors" => unibus_vectors(file, status, assigns:),
          "tv_flag" => bit_test(file, tv, head: "JUMP-IF-BIT-CLEAR", source: "READ-MEMORY-DATA"),
          "tv_calls" => tv.filter_map { call_target(file, _1) },
          "disk_request" => bit_test(file, disk, head: "CALL-IF-BIT-SET", source: "READ-MEMORY-DATA") }
      end

      # The interrupt-status fields INTR extracts: the local-Unibus-mode
      # bit it saves, the bit that says the interrupt came from the Unibus
      # (clear: the Xbus) and the vector address field.
      def status_fields(file, status)
        mode = one(file, status, "the local-Unibus-mode bit") do
          _1 in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: "A-INTR-LOCAL-UNIBUS-MODE"]]],
                                         LispReader::List[items: [LispReader::Sym[name: "BYTE-FIELD"], *]],
                                         LispReader::Sym[name: "MD"]]]
        end
        vector = one(file, status, "the vector field") do
          _1 in LispReader::List[items: [LispReader::List[items: [LispReader::Sym[name: "M-B"]]],
                                         LispReader::Sym[name: "SELECTIVE-DEPOSIT"], LispReader::Sym[name: "MD"],
                                         LispReader::List[items: [LispReader::Sym[name: "BYTE-FIELD"], *]], *]]
        end
        [["local_unibus_mode", mode, mode.items[1]],
         ["unibus_interrupt", *bit_test_form(file, status, head: "JUMP-IF-BIT-CLEAR", source: "MD")],
         ["vector", vector, vector.items[3]]].map do |name, form, field|
          { "name" => name, **byte_field(file, field), "citation" => file.cite(form) }
        end
      end

      # INTR's (JUMP-EQUAL M-B (A-CONSTANT vector) handler) forms: the
      # vectors with their own handler; the rest go to the channel list.
      def unibus_vectors(file, status, assigns:)
        status.filter_map do |item|
          next unless item in LispReader::List[items: [LispReader::Sym[name: "JUMP-EQUAL"], LispReader::Sym[name: "M-B"],
                                                       LispReader::List[items: [LispReader::Sym[name: "A-CONSTANT"], value]],
                                                       LispReader::Sym[name: handler]], tail: nil]

          vector = case value
                   in LispReader::Int[value:] then value
                   in LispReader::Sym[name:] if assigns.key?(name) then assigns.fetch(name).fetch("value")
                   else raise ExtractError, "#{file.path}:#{item.line}: vector is not a number or an assigned name"
                   end
          { "vector" => vector, "handler" => handler, "citation" => file.cite(item) }
        end
      end

      def bit_test(file, span, head:, source:)
        form, field = bit_test_form(file, span, head:, source:)
        { **byte_field(file, field), "target" => form.items[3].name, "citation" => file.cite(form) }
      end

      # The one (head (BYTE-FIELD 1 bit) source target) in span, and its
      # byte field.
      def bit_test_form(file, span, head:, source:)
        form = one(file, span, "a #{head} test of #{source}") do
          _1 in LispReader::List[items: [LispReader::Sym[name: ^head],
                                         LispReader::List[items: [LispReader::Sym[name: "BYTE-FIELD"],
                                                                  LispReader::Int[value: 1], *]],
                                         LispReader::Sym[name: ^source], LispReader::Sym], tail: nil]
        end
        [form, form.items[1]]
      end

      def byte_field(file, node)
        unless node in LispReader::List[items: [LispReader::Sym[name: "BYTE-FIELD"], LispReader::Int[value: 1..32 => size],
                                                LispReader::Int[value: 0..31 => position]], tail: nil]
          raise ExtractError, "#{file.path}:#{node.line}: expected (BYTE-FIELD size position) within a 32-bit word"
        end
        raise ExtractError, "#{file.path}:#{node.line}: byte field passes bit 31" if position + size > 32

        { "position" => position, "size" => size }
      end

      def call_target(file, item)
        return unless item in LispReader::List[items: [LispReader::Sym[name: "CALL" | "CALL-XCT-NEXT"],
                                                       LispReader::Sym[name: target]], tail: nil]

        { "routine" => target, "citation" => file.cite(item) }
      end

      # The items after label from up to label to.
      def span(file, items, from:, to:)
        first = Profile.label_index(file, items, label: from)
        last = Profile.label_index(file, items, label: to)
        raise ExtractError, "#{file.path}: label #{to} does not follow #{from}" unless first < last

        items[(first + 1)...last]
      end

      # The one item of span the block accepts.
      def one(file, span, what, &accept)
        found = span.select(&accept)
        raise ExtractError, "#{file.path}: #{found.size} forms for #{what}, expected 1" unless found.size == 1

        found.first
      end

      # How each device's input reaches Lisp (experiment E12), from the
      # handlers the interrupt sections name. A path is microcode_buffer
      # (the interrupt microcode stores the input in guest memory Lisp
      # reads), microcode_polled (the frame-clock interrupt reads the
      # registers and updates guest memory), registers (Lisp reads the
      # device's registers) or memory (the device is guest memory).
      def e12(keyboard:, interrupts:)
        vectors = interrupts.fetch("unibus_vectors")
        stored = keyboard.fetch("entries").select { _1.fetch("word") == "%UNIBUS-CHANNEL-VECTOR-ADDRESS" }
        keyboard_vector = stored.first
        unless stored.size == 1 && keyboard_vector.fetch("value", nil).is_a?(Integer)
          raise ExtractError, "#{COLD_WINDOW}: the keyboard channel does not store one numeric vector"
        end
        if vectors.any? { _1.fetch("vector") == keyboard_vector.fetch("value") }
          raise ExtractError, "#{INTERRUPT}: the keyboard vector has its own handler"
        end

        chaos = vectors.find { _1.fetch("handler") == CHAOS_HANDLER }
        timer = vectors.find { _1.fetch("handler") == TIMER_HANDLER }
        mouse = interrupts.fetch("tv_calls").find { _1.fetch("routine") == MOUSE_ROUTINE }
        raise ExtractError, "#{INTERRUPT}: no #{CHAOS_HANDLER} vector" unless chaos
        raise ExtractError, "#{INTERRUPT}: no #{TIMER_HANDLER} vector" unless timer
        raise ExtractError, "#{INTERRUPT}: the TV interrupt does not call #{MOUSE_ROUTINE}" unless mouse

        entries = [
          ["keyboard", "derived", "microcode_buffer", "the keyboard vector has no handler of its own, so INTR finds the " \
                                           "keyboard_channel on the channel list and stores each character in its " \
                                           "buffer, which Lisp reads; Lisp writes the keyboard CSR (keyboard_modes)",
           [keyboard_vector, *vectors]],
          ["chaosnet", "derived", "microcode_buffer", "#{CHAOS_HANDLER} moves packets between the hardware and the wired " \
                                           "buffers (chaos_buffer_leader) on the system-communication lists; Lisp " \
                                           "also reaches the Chaosnet registers (sys/network/chaos/chsncp.lisp, " \
                                           "which the profile reader does not read: unverified)", [chaos]],
          ["mouse", "derived", "microcode_polled", "the Xbus interrupt entry, finding the TV vertical flag, calls #{MOUSE_ROUTINE}, which reads the " \
                                        "mouse registers and updates the mouse variables and buttons buffer in " \
                                        "A-memory; Lisp also reads the button bits (sys/window/mouse.lisp, which " \
                                        "the profile reader does not read: unverified)", [mouse]],
          ["clock", "unverified", "registers", "Lisp reads the microsecond clock registers (sys/io1/time.lisp, which the " \
                                 "profile reader does not read: unverified); the sequence-break clock counts the TV " \
                                 "vertical flag (tv_flag), and the interval-timer vector serves timed Unibus " \
                                 "output only", [interrupts.fetch("tv_flag"), timer]],
          ["tv", "unverified", "memory", "the frame buffer is guest memory (its address is defined in " \
                                         "sys/window/shwarm.lisp, which the profile reader does not read); the " \
                                         "microcode clears the TV " \
                           "vertical flag (tv_flag)", [interrupts.fetch("tv_flag")]]
        ]
        entries.map do |device, status, path, rule, evidence|
          { "device" => device, "status" => status, "path" => path, "rule" => rule,
            "derived_from" => evidence.map { _1.fetch("citation") }.uniq, "confirm" => E12_CONFIRM }
        end
      end

      # Every node of form, outermost first.
      def nodes(form) = [].tap { |out| Profile.each_node(form) { |node, _| out << node } }

      # A screen's default bits per pixel, from the SCREEN flavor's instance
      # variables; the main screen's geometry is not read (DISPLAY_CONFIRM).
      def display(tv_defs)
        flavor = Profile.single_call(tv_defs, heads: ["DEFFLAVOR"], name: "SCREEN", top_level: true)
        defaults = flavor.items[2].is_a?(LispReader::List) ? flavor.items[2].items : []
        bits = defaults.find { _1 in LispReader::List[items: [LispReader::Sym[name: "BITS-PER-PIXEL"], LispReader::Int]] }
        raise ExtractError, "#{tv_defs.path}:#{flavor.line}: SCREEN has no BITS-PER-PIXEL default" unless bits

        unread = %w[width height locations_per_line buffer_words].to_h do
          [_1, { "status" => "unverified", "value" => nil, "confirm" => DISPLAY_CONFIRM }]
        end
        { "bits_per_pixel" => { "value" => bits.items[1].value, "flavor" => "SCREEN", "citation" => tv_defs.cite(bits) },
          **unread, "bit_order" => { "status" => "unverified", "value" => nil,
                                     "confirm" => "S4.2: frame dumps of the booted world" } }
      end

      private_class_method :assigns, :windows, :lisp_window_bases, :lisp_unibus_address, :cadr_clause, :devices,
                           :keyboard_channel, :channel_store, :keyboard_modes, :keyboard_fields, :interrupts,
                           :status_fields, :unibus_vectors, :bit_test, :bit_test_form, :byte_field, :call_target,
                           :span, :one, :e12, :nodes, :display
    end
  end
end
