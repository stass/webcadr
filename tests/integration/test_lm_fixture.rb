# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# Runs `lm fixture` (docs/fixtures.md section 6) on a synthetic window: two
# complete exports written here in the layout of tests/fuzz/state-image-seeds,
# with a small page hash table, a touch report and a trace. The passing case
# checks that both outputs are partial, hold exactly the frame set F and no
# disk blocks, and that trace.txt is the header and records N to M; each
# seeded failure checks that its check ran and left nothing behind. The page
# hash is computed here from the rule's constants in
# include/lm/address_layout.h, independently of the core's. `make
# check-unit` runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_fixture.rb

require "digest"
require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/state_image"

class TestLmFixture < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  HEADER = File.read(File.join(ROOT, "include/lm/address_layout.h"))
  def self.define(name, header = HEADER) =
    Integer(header[/^#define #{name} ((?:0x)?\h+)u?$/, 1] || raise("no #{name}"))
  def self.layout(file) = File.read(File.join(ROOT, "include/lm", file))

  FRAME_WORDS = 256
  A_WORDS = 1024
  A_WINDOW = 33_291_264
  DETERMINISTIC = 1
  PARTIAL = 2
  FEF_POINTER = 16 << 25
  FIX_323 = (5 << 25) | 323

  PAGE_POS = define("LM_PHT_VIRTUAL_PAGE_POS")
  VALID_POS = define("LM_PHT_VALID_POS")
  FRAME_POS = define("LM_PHT_FRAME_POS")
  FRAME_WORD = define("LM_PHT_FRAME_WORD")
  # Every entry is resident (swap status normal, map status read/write)
  # and its meta bits all set, as the wired map's are: not old space.
  SWAP_NORMAL = define("LM_PHT_SWAP_NORMAL") << define("LM_PHT_SWAP_STATUS_POS")
  MAP_READ_WRITE = (define("LM_PHT_MAP_READ_WRITE") << define("LM_PHT_MAP_STATUS_POS")) |
                   (((1 << define("LM_PHT_META_BITS_SIZE")) - 1) << define("LM_PHT_META_BITS_POS"))
  WORDS = layout("word_table.h")
  FEF_LAYOUT = layout("fef_layout.h")
  START_PC = 0o40 # instruction N, the first of the FEF's code
  # A FEF header word: DTP-HEADER, header type FEF, no ADL, code from START_PC.
  FEF_HEADER = (define("LM_DTP_HEADER", WORDS) << define("LM_Q_DATA_TYPE_POS", WORDS)) |
               (define("LM_HEADER_TYPE_FEF", WORDS) << define("LM_HEADER_TYPE_FIELD_POS", WORDS)) |
               define("LM_FEFH_NO_ADL_MASK", FEF_LAYOUT) | (START_PC << define("LM_FEF_START_PC_POS", FEF_LAYOUT))
  LIST = define("LM_DTP_LIST", WORDS)
  SYMBOL = define("LM_DTP_SYMBOL", WORDS)
  DATA_TYPE_POS = define("LM_Q_DATA_TYPE_POS", WORDS)
  FEF_LENGTH_WORD = define("LM_FEF_LENGTH_WORD", FEF_LAYOUT)
  FEF_LENGTH_POS = define("LM_FEF_LENGTH_POS", FEF_LAYOUT)
  FEF_ODD_PC_POS = define("LM_FEF_ODD_PC_POS", FEF_LAYOUT)
  HASH = %w[HIGH_POS HIGH_SIZE LOW_POS LOW_SIZE CLEAR].to_h { [_1, define("LM_PHT_HASH_#{_1}")] }
  WIRED_SIZE_WORD = define("LM_SYS_COM_WIRED_SIZE")

  # The table: 512 words at word 02000, frames 4 and 5.
  TABLE = 0o2000
  LIMIT = 512
  MASK = 0o776

  # The A-memory words lm_load reads: the table's registers, the paged
  # limit, and PDL bounds bracketing the stack pages (the builder loads and
  # runs the entry image).
  A_REGISTERS = {
    "LM_A_MEM_V_PAGE_TABLE_AREA" => TABLE, "LM_A_MEM_PHT_INDEX_MASK" => MASK,
    "LM_A_MEM_PHT_INDEX_LIMIT" => LIMIT,
    "LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS" => define("LM_PAGED_LIMIT"),
    "LM_A_MEM_QLPDLO" => 0o400 << 8, "LM_A_MEM_QLPDLH" => 0o402 << 8,
    "LM_A_MEM_QLBNDO" => 0o1000001, "LM_A_MEM_QLBNDH" => 0o1000100,
    "LM_A_MEM_V_NIL" => (SYMBOL << DATA_TYPE_POS) | 0o1000, "LM_A_MEM_V_TRUE" => (SYMBOL << DATA_TYPE_POS) | 0o1005
  }.to_h { [define(_1), _2] }
    .merge(define("LM_AM_A_QLBNDRH", layout("state_layout.h")) => 0o1000100).freeze

  N = 100
  M = 103
  CODE_PAGE = 0o37 # the FEF's page, in the touched frame 7; its entry is in frame 5
  FEF = (CODE_PAGE << 8) + 0o100
  STACK_PAGES = [0o400, 0o401].freeze # in frames 10 and 11
  ENTRY_SP = (0o400 << 8) + 0o40
  EXIT_SP = (0o401 << 8) + 5
  FP = (0o400 << 8) + 0o20

  # A world: frame number => words (complete images record nonzero frames).
  World = Data.define(:configured, :frames, :sp, :icount, :flags, :disk_byte)

  def self.hash_index(page)
    address = page << 8
    field = ->(pos, size) { (address >> pos) & ((1 << size) - 1) }
    index = (field.(HASH["HIGH_POS"], HASH["HIGH_SIZE"]) ^
             (field.(HASH["LOW_POS"], HASH["LOW_SIZE"]) & ~HASH["CLEAR"])) & MASK
    index < LIMIT ? index : index - LIMIT
  end

  Result = Data.define(:out, :err, :status)

  def test_builds_a_partial_fixture_of_exactly_the_frame_set
    Dir.mktmpdir do |dir|
      result, out = build(dir)
      assert result.status.success?, result.err
      assert_empty result.err
      assert_equal 0o700, File.stat(out).mode & 0o777
      assert_equal %w[entry.lmstate exit.lmstate trace.txt], Dir.children(out).sort
      Dir.children(out).each { assert_equal 0o600, File.stat(File.join(out, _1)).mode & 0o777 }
      # L, the two table frames, T, and the stack frames.
      want = [1, 4, 5, 7, 10, 11]
      { "entry.lmstate" => ENTRY_SP, "exit.lmstate" => EXIT_SP }.each do |name, sp|
        image = LM::StateImage.parse(File.binread(File.join(out, name)), geometry:)
        assert image.machine.partial
        assert_equal sp, image.machine.sp
        assert_equal want, image.memory.frames.keys.sort
        assert_empty image.overlay.blocks
        assert_equal 7, image.overlay.generation
        source = world(sp:).frames
        want.each { assert_equal source.fetch(_1, [0] * FRAME_WORDS), image.memory.frames.fetch(_1) }
      end
      assert_equal [*trace_header, *records.values_at(N, N + 1, N + 2, M)].join("\n") + "\n",
                   File.read(File.join(out, "trace.txt"))
    end
  end

  def test_refuses_an_event_inside_the_window
    assert_refused(/line \d+: an X disk event inside the window/,
                   trace: trace_lines.insert(trace_lines.index(records[N + 1]) + 1, "X #{N + 1} disk"))
  end

  def test_an_event_before_the_window_is_outside_it
    Dir.mktmpdir do |dir|
      result, = build(dir, trace: trace_lines.insert(trace_lines.index(records[N]), "X #{N - 1} tick"))
      assert result.status.success?, result.err
    end
  end

  def test_refuses_a_gap_and_unknown_lines
    assert_refused(/record #{N + 2} where #{N + 1} is due/, trace: trace_lines - [records[N + 1]])
    assert_refused(/line 4: not a D, I or X line/, trace: trace_lines.insert(3, "Q 1 2"))
    assert_refused(/line 4: an X line's kind is not one of the six/, trace: trace_lines.insert(3, "X 5 earthquake"))
    assert_refused(/line 4: a line is longer than 128 bytes/, trace: trace_lines.insert(3, "D #{'1' * 130}"))
    assert_refused(/the trace ends before record #{M}/, trace: trace_lines.take(trace_lines.index(records[M])))
    assert_refused(/line 1: the first line is not/, trace: trace_lines.drop(1))
    assert_refused(/the header is not "# usim adapter trace 2"/, trace: ["# lm trace 2", *trace_lines.drop(1)])
  end

  # The builder reads the trace with lm compare's reader, so a trace it
  # takes is one lm compare takes.
  def test_refuses_a_trace_lm_compare_refuses
    interior = records[N + 1]
    assert_refused(/not a decimal count/, trace: trace_lines.map { _1 == interior ? _1.sub(/^I /, "I 00") : _1 })
    assert_refused(/within their widths/,
                   trace: trace_lines.map { _1 == interior ? _1.sub(/^(I \d+ \d+) \d+/, '\1 400000000') : _1 })
    assert_refused(/a count decreases/, trace: trace_lines.insert(trace_lines.index(records[N]), "D #{M + 5} 0123456789abcdef"))
  end

  def test_refuses_records_that_disagree_with_the_images
    assert_refused(/record #{N}: sp /, trace: trace_lines.map { _1 == records[N] ? record(N, sp: ENTRY_SP + 1) : _1 })
    assert_refused(/record #{M}: tos /, trace: trace_lines.map { _1 == records[M] ? record(M, sp: EXIT_SP, tos: 1) : _1 })
    assert_refused(/record #{N}: pc /, trace: trace_lines.map { _1 == records[N] ? record(N, pc: 2) : _1 })
  end

  def test_refuses_differing_identities_and_counts
    assert_refused(/identities differ/, exit_world: world(sp: EXIT_SP, icount: M - 1, disk_byte: 0x3d))
    assert_refused(/instructions completed are #{N - 1} and #{M}, not/, exit_world: world(sp: EXIT_SP, icount: M))
    assert_refused(/window 100 to 1101 is not 1 to 1000/, report: report(n: N, m: 1101))
  end

  def test_refuses_partial_and_nondeterministic_exports
    assert_refused(/entry.lmstate: the image is partial/, entry_world: world(sp: ENTRY_SP, flags: DETERMINISTIC | PARTIAL))
    assert_refused(/exit.lmstate: time is not deterministic/, exit_world: world(sp: EXIT_SP, icount: M - 1, flags: 0))
  end

  def test_refuses_touched_frames_out_of_range_or_order
    assert_refused(/frame 32 is not below the 32 configured/, report: report(frames: [7, 32]))
    assert_refused(/frame 7 does not increase/, report: report(frames: [7, 7]))
    assert_refused(/line 3 is not a frame number/, report: report(frames: ["x"]))
  end

  def test_refuses_a_probe_that_misses_its_entry
    # A valid entry for the code page ahead of the one in the touched frame.
    page = CODE_PAGE
    frames = with_entry(world(sp: ENTRY_SP).frames, hash_index(page), page, 20)
    frames = with_entry(frames, hash_index(page) + 2, page, 7)
    assert_refused(/entry image's probe for page 37 does not reach its entry/,
                   entry_world: world(sp: ENTRY_SP).with(frames: frames.merge(20 => [1] * FRAME_WORDS)))
  end

  # The window's stack peaks on page 0401 (the exit's sp); the entry's
  # table, whose sp is on page 0400, loses that page's entry.
  def test_refuses_a_stack_page_without_a_frame
    entry = world(sp: ENTRY_SP)
    index = TABLE + hash_index(0o401)
    table = entry.frames.fetch(index >> 8).dup.tap { _1[(index & 255)..(index & 255) + 1] = [0, 0] }
    assert_refused(/stack page 401 has no frame in the entry image/,
                   entry_world: entry.with(frames: entry.frames.merge(index >> 8 => table)))
  end

  # The reference fetched instruction N before the touch report starts, so
  # a report without the code frame 7 still yields it, through the entry
  # image's pc.
  def test_the_frame_of_instruction_n_joins_f_untouched
    Dir.mktmpdir do |dir|
      result, out = build(dir, report: report(frames: [12]))
      assert result.status.success?, result.err
      image = LM::StateImage.parse(File.binread(File.join(out, "entry.lmstate")), geometry:)
      assert_equal [1, 4, 5, 7, 10, 11, 12], image.memory.frames.keys.sort
    end
  end

  def test_refuses_an_instruction_page_without_a_frame
    entry = world(sp: ENTRY_SP)
    index = TABLE + hash_index(CODE_PAGE)
    # The entry stays, marked invalid, so its table frame is not all zero.
    table = entry.frames.fetch(index >> 8).dup.tap { _1[index & 255] &= ~(1 << VALID_POS) }
    assert_refused(/the entry image's instruction page 37 has no frame/,
                   entry_world: entry.with(frames: entry.frames.merge(index >> 8 => table)),
                   report: report(frames: [12]))
  end

  # Opening the running FEF reads its last word, on the untouched page 040
  # (frame 13), which the reference need not read at a boundary inside the
  # function; its frame and its table entry's frame join F.
  def test_the_frames_the_running_fef_open_reads_join_f
    Dir.mktmpdir do |dir|
      result, out = build(dir, entry_world: with_long_fef(world(sp: ENTRY_SP)))
      assert result.status.success?, result.err
      image = LM::StateImage.parse(File.binread(File.join(out, "entry.lmstate")), geometry:)
      want = [1, 4, 5, 7, 10, 11, 13, (TABLE + hash_index(0o40)) >> 8].uniq.sort
      assert_equal want, image.memory.frames.keys.sort
    end
  end

  # Instruction N takes the CAR of a list in frame 12, which the reference
  # never touched: the builder's run of the window reads it, so it joins F
  # with the table frame of its page's lookup. The word read traps, which
  # stops the run early; F keeps what the run read up to the stop.
  def test_a_frame_the_engine_reads_outside_the_touch_log_joins_f
    Dir.mktmpdir do |dir|
      result, out = build(dir, entry_world: with_car_of_page_050(with_long_fef(world(sp: ENTRY_SP))))
      assert result.status.success?, result.err
      image = LM::StateImage.parse(File.binread(File.join(out, "entry.lmstate")), geometry:)
      want = [1, 4, 5, 7, 10, 11, 12, 13, *[0o40, 0o50].map { (TABLE + hash_index(_1)) >> 8 }].uniq.sort
      assert_equal want, image.memory.frames.keys.sort
    end
  end

  def test_refuses_a_running_fef_word_without_a_frame
    entry = with_long_fef(world(sp: ENTRY_SP))
    index = TABLE + hash_index(0o40)
    table = entry.frames.fetch(index >> 8).dup.tap { _1[index & 255] &= ~(1 << VALID_POS) }
    assert_refused(/the entry image's FEF word at 20003 has no frame/,
                   entry_world: entry.with(frames: entry.frames.merge(index >> 8 => table)))
  end

  def test_refuses_more_than_64_frames
    big = ->(sp, icount) { world(sp:, icount:).with(configured: 128) }
    assert_refused(/the frame set has 67 frames, more than 64/,
                   entry_world: big.(ENTRY_SP, N - 1), exit_world: big.(EXIT_SP, M - 1),
                   report: report(frames: [7, *32...96]))
  end

  def test_refuses_an_existing_directory
    Dir.mktmpdir do |dir|
      Dir.mkdir(File.join(dir, "out"))
      result, = build(dir)
      refute result.status.success?
      assert_match(/exists/, result.err)
    end
  end

  private

  def hash_index(page) = self.class.hash_index(page)

  def geometry = LM::StateImage.geometry(File.join(ROOT, "profiles/100"))

  def lm = ENV.fetch("LM") { skip "LM is not set (make check-unit sets it)" }

  def assert_refused(message, **inputs)
    Dir.mktmpdir do |dir|
      result, out = build(dir, **inputs)
      refute result.status.success?, "built where #{message.inspect} was due"
      assert_match message, result.err
      refute File.exist?(out)
      assert_equal %w[entry.lmstate exit.lmstate frames.txt trace.txt], Dir.children(dir).sort
    end
  end

  def build(dir, entry_world: world(sp: ENTRY_SP), exit_world: world(sp: EXIT_SP, icount: M - 1),
            report: self.report, trace: trace_lines)
    paths = %w[entry.lmstate exit.lmstate frames.txt trace.txt].map { File.join(dir, _1) }
    File.binwrite(paths[0], image(entry_world))
    File.binwrite(paths[1], image(exit_world))
    File.write(paths[2], report)
    File.write(paths[3], trace.join("\n") + "\n")
    out = File.join(dir, "out")
    stdout, stderr, status = Open3.capture3(lm, "fixture", *paths, out)
    [Result.new(out: stdout, err: stderr, status:), out]
  end

  def report(n: N, m: M, frames: [7]) = ["# usim adapter frames 1", "window #{n} #{m}", *frames].join("\n") + "\n"

  def trace_header = ["# usim adapter trace 2", "# symbols for the test"]

  # Record k: the entry's state at N, the exit's at M, a stack between.
  def record(k, sp: k == M ? EXIT_SP : ENTRY_SP, tos: nil, pc: 4 * FEF + 2 * (START_PC + k - N))
    tos ||= tos_at(sp)
    format("I %d 166 %o %o %o %o %o", k, pc, 0o1234, sp, tos, FP)
  end

  def tos_at(sp) = 0o7000000 + (sp & 0o777)

  def records = (N - 2..M + 1).to_h { [_1, record(_1)] }

  def trace_lines =
    [*trace_header, "D 0 cbf29ce484222325", records[N - 2], records[N - 1], records[N], records[N + 1],
     "D #{N + 1} 0123456789abcdef", records[N + 2], records[M], records[M + 1]]

  def with_entry(frames, index, page, frame)
    address = TABLE + index
    words = frames.fetch(address >> 8, [0] * FRAME_WORDS).dup
    words[address & 255] = (page << PAGE_POS) | (1 << VALID_POS) | SWAP_NORMAL
    words[(address & 255) + FRAME_WORD] = (frame << FRAME_POS) | MAP_READ_WRITE
    frames.merge(address >> 8 => words)
  end

  # Frame 1 the communication area, with a wired size of 0 (lm_load and the
  # builder refuse one that is not whole pages); 7 the code; 10 and 11 the
  # stack, with each word naming its address so tos is the word at sp; 12 an
  # untouched page whose entry joins no probe. The table maps them.
  def world(sp:, icount: N - 1, flags: DETERMINISTIC, disk_byte: 0x3c)
    stack = ->(page) { (0...FRAME_WORDS).map { tos_at((page << 8) + _1) } }
    frames = {1 => (0...FRAME_WORDS).map { _1 == WIRED_SIZE_WORD ? 0 : 0o100 + _1 }, 7 => [0o4444] * FRAME_WORDS,
              10 => stack.(0o400), 11 => stack.(0o401), 12 => [0o5555] * FRAME_WORDS}
    frames = [[CODE_PAGE, 7], [0o400, 10], [0o401, 11], [0o50, 12]].reduce(frames) do |acc, (page, frame)|
      with_entry(acc, hash_index(page), page, frame)
    end
    World.new(configured: 32, frames:, sp:, icount:, flags:, disk_byte:)
  end

  # The world with a FEF at FEF of 196 words, whose last word, its odd half
  # nonzero, is word 3 of page 040, in frame 13.
  def with_long_fef(w)
    code = w.frames.fetch(7).dup.tap do
      _1[FEF & 255] = FEF_HEADER
      _1[(FEF & 255) + FEF_LENGTH_WORD] = 196 << FEF_LENGTH_POS
    end
    last = [0] * FRAME_WORDS
    last[3] = 1 << FEF_ODD_PC_POS
    w.with(frames: with_entry(w.frames.merge(7 => code, 13 => last), hash_index(0o40), 0o40, 13))
  end

  # The world with instructions from START_PC CAR D-PDL FEF|030, and FEF
  # word 030 a list pointer to word 3 of page 050, in frame 12.
  def with_car_of_page_050(w)
    # Main-op fields (tests/unit/test_interp.c main_op): destination D-PDL
    # (1) at bit 14, opcode CAR (3) at bit 9, register FEF (0) at bit 6.
    d_pdl, op_car, offset = 1, 3, 0o30
    car = (d_pdl << 14) | (op_car << 9) | offset
    code = w.frames.fetch(7).dup.tap do
      _1[(FEF & 255) + START_PC / 2] = (car << 16) | car
      _1[(FEF & 255) + 0o30] = (LIST << DATA_TYPE_POS) | ((0o50 << 8) + 3)
    end
    # The frame at FP names the FEF (LM_LP_FEF is its word 0).
    stack = w.frames.fetch(10).dup.tap { _1[FP & 255] = FEF_POINTER | FEF }
    w.with(frames: w.frames.merge(7 => code, 10 => stack))
  end

  def pad(bytes, size) = bytes.b.ljust(size, "\0")

  def section(tag, payload) = [pad(tag, 4), [0, payload.bytesize].pack("VQ<"), payload, pad("", -payload.bytesize % 8)].join

  def partition(name, first, blocks) = [pad(name, 4), [first, blocks, 0].pack("V3"), "\xa5".b * 32].join

  def idnt(w) =
    [pad("100", 16), [FIX_323, 1024, 1000, 0].pack("V4"), w.disk_byte.chr.b * 32,
     partition("LOD2", 500, 100), partition("MCR1", 17, 148)].join

  def mach(w) =
    [[w.icount, *(w.flags.anybits?(DETERMINISTIC) ? [w.icount + 55, 16_667, 0, 2] : [0, 0, 0, 0])].pack("Q<5"),
     [w.flags, FEF_POINTER | FEF, START_PC + w.icount + 1 - N, FP, FP + 1, w.sp, 0o1000000, 0, 0, 0,
      *Array.new(10, 0), 16, 0, *Array.new(6, 0), 7, 0].pack("V*")].join

  def amem =
    [[A_WINDOW, A_WORDS, 0, 0].pack("V4"),
     Array.new(A_WORDS) { A_REGISTERS.fetch(_1, 0) }.pack("V*")].join

  def pmem(w) =
    [[FRAME_WORDS, w.configured, w.frames.size, 0].pack("V4"),
     *w.frames.sort.map { |n, words| [n, 0].pack("V2") + words.pack("V*") }].join

  # Two blocks written since the base and the generation of 7: a complete
  # export records its written blocks, which the fixture drops.
  def disk = [[1024, 2, 7].pack("VVQ<"), pad("", 16), *[3, 9].map { [_1, 0].pack("V2") + ("\x11".b * 1024) }].join

  def image(w)
    body = [section("IDNT", idnt(w)), section("MACH", mach(w)), section("AMEM", amem),
            section("PMEM", pmem(w)), section("DISK", disk)].join
    size = 32 + body.bytesize + 16 + 32
    before_end = [pad("LMSTATE", 8), [2, 6, size, 0].pack("VVQ<Q<"), body].join
    before_end + section("END", Digest::SHA256.digest(before_end))
  end
end
