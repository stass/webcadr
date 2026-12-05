# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "error"

module LM
  # The H16 spike (engine 4.5, 11.3): two Wasm modules of T1's shape and
  # size with no microcode content. `core` stands in for the core: it owns
  # the linear memory, seeded with fixed pseudo-random words, and the
  # function table; it puts one operation, a bus read, in table slot 0;
  # and its exported `run(budget)` is the dispatcher: it reads upc from
  # memory and calls slot BASE_SLOT + upc through call_indirect until the
  # instructions executed reach the budget, so each dispatch crosses from
  # the core's instance into T1's, as in the product. `t1` imports that
  # memory and table only, as T1 does, and fills slots BASE_SLOT to
  # BASE_SLOT + WORDS - 1, one for each control-store address, with its
  # functions: one function per instruction, or one per straight-line
  # block of instructions with the block's other slots held by a stub that
  # traps.
  #
  # Each instruction is synthetic data-path code from a seeded generator:
  # two scratchpad loads, an ALU operation, a rotate for some, a store,
  # and for one in CALL_EVERY a bus read through the core's operation.
  # A block ends by counting itself in a step counter and storing its
  # successor in upc, one of two chosen by a bit of its last result mixed
  # with the counter, so the path wanders over the hot region. The first HOT_WORDS addresses branch only
  # among themselves, so a run from upc 0 executes a small working set,
  # like the idle Listener's steady loop (H13); the rest is never run.
  module T1Spike
    class SpikeError < LM::Error; end

    WORDS = 16_384
    BASE_SLOT = 1
    HOT_WORDS = 512
    CALL_EVERY = 8
    MEMORY_PAGES = 64
    # Byte offsets of the stand-in machine state in linear memory.
    UPC_AT = 0x1_0000
    COUNTER_AT = 0x1_0004
    MIX = -0x61c8_864f # 0x9e3779b1 as an i32, a multiplicative hash constant
    SEEDED_AT = 0x1_0100 # M, A and the bus region hold seeded words from here
    M_AT = 0x1_0100
    A_AT = 0x1_0200
    BUS_AT = 0x2_0000
    BUS_WORDS = 0x1_0000
    SEED = 1

    SHAPES = %i[block instruction].freeze
    # Where a block is entered: at its first address only, the other slots
    # holding the stub; or at any of its addresses through a br_table on
    # upc (T1's design 4.3, P4), every slot of the block holding its function.
    ENTRIES = %i[first any].freeze
    Options = Data.define(:shape, :weight, :entry) do
      def initialize(shape: :block, weight: 1, entry: :first)
        raise SpikeError, "shape #{shape} is not one of #{SHAPES.join(', ')}" unless SHAPES.include?(shape)
        raise SpikeError, "entry #{entry} is not one of #{ENTRIES.join(', ')}" unless ENTRIES.include?(entry)
        raise SpikeError, "weight #{weight} is not 1 to 8" unless (1..8).cover?(weight)

        super
      end
    end

    I32 = 0x7f
    FUNCREF = 0x70
    # Opcodes (WebAssembly core 1.0, 5.4).
    OP = { unreachable: 0x00, block: 0x02, loop: 0x03, if: 0x04, else: 0x05, end: 0x0b, br_if: 0x0d, call_indirect: 0x11,
           local_get: 0x20, local_set: 0x21, local_tee: 0x22, load: 0x28, store: 0x36, const: 0x41, br_table: 0x0e, return: 0x0f,
           lt_u: 0x49, add: 0x6a, sub: 0x6b, mul: 0x6c, and: 0x71, or: 0x72, xor: 0x73, shl: 0x74, rotl: 0x77 }.freeze
    ALU = %i[add sub and or xor].freeze
    VOID = 0x40
    # Types: 0 a slot function, () -> executed; 1 the bus read and run, (i32) -> i32.
    SLOT_TYPE = 0
    UNARY_TYPE = 1

    module_function

    def uleb(n) = n < 0x80 ? [n].pack("C") : [(n & 0x7f) | 0x80].pack("C") + uleb(n >> 7)

    def sleb(n)
      byte = n & 0x7f
      rest = n >> 7
      done = (rest.zero? && byte.nobits?(0x40)) || (rest == -1 && byte.anybits?(0x40))
      done ? [byte].pack("C") : [byte | 0x80].pack("C") + sleb(rest)
    end

    def vec(items) = uleb(items.size) + items.join.b
    def name(text) = uleb(text.bytesize) + text.b
    def section(id, body) = [id].pack("C") + uleb(body.bytesize) + body
    def module_bytes(sections) = "\0asm".b + [1].pack("V") + sections.join.b

    def op(name, *immediates) = [OP.fetch(name)].pack("C") + immediates.join.b
    def const(n) = op(:const, sleb(n))
    def load(offset) = const(0) + op(:load, uleb(2), uleb(offset))
    # Stores value, code that leaves an i32, at offset.
    def store(offset, value) = const(0) + value + op(:store, uleb(2), uleb(offset))

    def types
      section(1, vec([[0x60, 0, 1, I32].pack("C*"), [0x60, 1, I32, 1, I32].pack("C*")]))
    end

    # A function body: its locals, each [type, count], and its code.
    def body(locals, code)
      function = vec(locals.map { |type, count| uleb(count) + [type].pack("C") }) + code + op(:end)
      uleb(function.bytesize) + function
    end

    # The core's stand-in: memory, table, and the bus read in slot 0.
    def core
      read = body([], op(:local_get, uleb(0)) + const(BUS_WORDS - 1) + op(:and) + const(2) + op(:shl) +
                      op(:load, uleb(2), uleb(BUS_AT)))
      random = Random.new(SEED + 1)
      seeded = Array.new(BUS_AT + 4 * BUS_WORDS - SEEDED_AT) { random.rand(256) }.pack("C*")
      module_bytes([types,
                    section(3, vec([uleb(UNARY_TYPE), uleb(UNARY_TYPE)])),
                    section(4, vec([[FUNCREF, 0].pack("C*") + uleb(BASE_SLOT + WORDS)])),
                    section(5, vec([[0].pack("C") + uleb(MEMORY_PAGES)])),
                    section(7, vec([name("memory") + [2].pack("C") + uleb(0),
                                    name("table") + [1].pack("C") + uleb(0),
                                    name("run") + [0].pack("C") + uleb(1)])),
                    section(9, vec([uleb(0) + const(0) + op(:end) + vec([uleb(0)])])),
                    section(10, vec([read, run])),
                    section(11, vec([uleb(0) + const(SEEDED_AT) + op(:end) + uleb(seeded.bytesize) + seeded]))])
    end

    # T1's stand-in for options: the module bytes and what they hold.
    Spike = Data.define(:bytes, :functions, :blocks)

    def t1(options = Options.new)
      random = Random.new(SEED)
      blocks = cut(random, options.shape)
      regions = blocks.map(&:first).partition { _1 < HOT_WORDS }
      functions = blocks.map { slot_function(random, _1, regions, options) }
      stub = body([], op(:unreachable))
      slots = slot_functions(blocks, stub_index: functions.size, entry: options.entry)
      bytes = module_bytes([types,
                            section(2, vec([name("core") + name("memory") + [2, 0].pack("C*") + uleb(MEMORY_PAGES),
                                            name("core") + name("table") + [1, FUNCREF, 0].pack("C*") +
                                              uleb(BASE_SLOT + WORDS)])),
                            section(3, vec([*functions.map { uleb(SLOT_TYPE) }, uleb(SLOT_TYPE)])),
                            section(9, vec([uleb(0) + const(BASE_SLOT) + op(:end) +
                                            vec(slots.map { uleb(_1) })])),
                            section(10, vec([*functions, stub]))])
      Spike.new(bytes:, functions: functions.size + 1, blocks: blocks.size)
    end

    # The control store cut into blocks, each [first address, length]: one
    # instruction each, or runs of 2 to 10, cut short where the hot region
    # or the control store ends.
    def cut(random, shape)
      block_at = lambda do |first|
        limit = first < HOT_WORDS ? HOT_WORDS : WORDS
        [first, [shape == :instruction ? 1 : random.rand(2..10), limit - first].min]
      end
      Enumerator.produce(block_at.(0)) { |first, length| block_at.(first + length) }
                .take_while { |first, _| first < WORDS }
    end
    
    # The slot of every control-store address: its block's function at the
    # block's first address and, entered anywhere, at its other addresses;
    # the stub elsewhere.
    def slot_functions(blocks, stub_index:, entry: :first)
      blocks.each_with_index.flat_map do |(_, length), index|
        [index, *Array.new(length - 1, entry == :any ? index : stub_index)]
      end
    end

    # A block's function. Entered anywhere, it begins with the prologue,
    # local 1 holding the entry's index, and returns the instructions it ran.
    def slot_function(random, block, regions, options)
      first, length = block
      steps = Array.new(length) { |i| instruction(random, options.weight, call: ((first + i) % CALL_EVERY).zero?) }
      code = options.entry == :any ? entry_prologue(first, steps) : steps.join
      fall, branch = successors(random, block, regions)
      bit = 1 << random.rand(31)
      count = store(COUNTER_AT, load(COUNTER_AT) + const(1) + op(:add))
      mixed = op(:local_get, uleb(0)) + load(COUNTER_AT) + const(MIX) + op(:mul) + op(:xor)
      ending = count + mixed + const(bit) + op(:and) + op(:if, [VOID].pack("C")) +
               store(UPC_AT, const(branch)) + op(:else) + store(UPC_AT, const(fall)) + op(:end) + const(length)
      return body([[I32, 1]], code + ending) if options.entry == :first

      body([[I32, 2]], code + ending + op(:local_get, uleb(1)) + op(:sub))
    end

    # T1's entry at any address (design 4.3): one block for each step and
    # one innermost. The br_table on upc minus the first address branches
    # out of block i + 1, so step i's code follows and the later steps fall
    # through; an index outside the block reaches the innermost block's
    # end, which returns 0, nothing done.
    def entry_prologue(first, steps)
      index = load(UPC_AT) + const(first) + op(:sub) + op(:local_tee, uleb(1))
      table = op(:br_table, vec((1..steps.size).map { uleb(_1) }), uleb(0))
      opened = op(:block, [VOID].pack("C")) * (steps.size + 1)
      opened + index + table + op(:end) + const(0) + op(:return) + steps.map { op(:end) + _1 }.join
    end

    # The fall-through and branch addresses of a block: block starts in
    # the hot region for a hot block, in the cold one for a cold block.
    def successors(random, (first, length), (hot_starts, cold_starts))
      hot = first < HOT_WORDS
      region = hot ? hot_starts : cold_starts
      fall = first + length
      fall = region.first if fall >= WORDS || (hot && fall >= HOT_WORDS)
      [fall, region[random.rand(region.size)]]
    end

    # One instruction's data path: local 0 gets the ALU result, which is
    # stored back to A memory; a calling instruction also stores a bus
    # read at the result's address to M memory. Weight repeats the ALU step.
    def instruction(random, weight, call:)
      alu = Array.new(weight) do
        rotate = random.rand(2).zero? ? const(random.rand(1..31)) + op(:rotl) : "".b
        load(A_AT + 4 * random.rand(1024)) + load(M_AT + 4 * random.rand(32)) + op(ALU[random.rand(ALU.size)]) + rotate
      end
      combined = alu.first + alu.drop(1).map { _1 + op(:xor) }.join
      code = combined + op(:local_set, uleb(0)) + store(A_AT + 4 * random.rand(1024), op(:local_get, uleb(0)))
      return code unless call

      read = op(:local_get, uleb(0)) + const(0) + op(:call_indirect, uleb(UNARY_TYPE), uleb(0))
      code + store(M_AT + 4 * random.rand(32), read)
    end

    # The core's run(budget): call the slot at upc until the executed count reaches the budget.
    def run
      dispatch = op(:local_get, uleb(1)) + load(UPC_AT) + const(BASE_SLOT) + op(:add) +
                 op(:call_indirect, uleb(SLOT_TYPE), uleb(0)) + op(:add) + op(:local_tee, uleb(1)) +
                 op(:local_get, uleb(0)) + op(:lt_u) + op(:br_if, uleb(0))
      body([[I32, 1]], op(:loop, [VOID].pack("C")) + dispatch + op(:end) + op(:local_get, uleb(1)))
    end
  end
end
