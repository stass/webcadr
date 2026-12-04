# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/ucode"

# Runs the ucode extractor on invented miniatures of its six files: the
# names the extractor looks for are kept, every other name, value, layout
# and form order is made up to exercise one rule.
class TestProfileUcode < Minitest::Test
  P = LM::Profile
  U = LM::Profile::Ucode
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFCONST SIZE-OF-HARDWARE-CONTROL-MEMORY 1000)
    (DEFCONST SIZE-OF-HARDWARE-DISPATCH-MEMORY 200)
    (DEFCONST SIZE-OF-HARDWARE-A-MEMORY 100)
    (DEFCONST SIZE-OF-HARDWARE-M-MEMORY #+lambda 77 #+cadr 20)
    (DEFCONST A-MEMORY-VIRTUAL-ADDRESS (%P-LDB-OFFSET 0031 3000 1))
    (DEFCONST SYSTEM-COMMUNICATION-AREA-QS '(%COM-ZERO %COM-ONE %COM-TWO))
    (DEFCONST M-MEMORY-LOCATION-NAMES '(%REG-Q))
    (DEFCONST A-MEMORY-LOCATION-NAMES '(
      %VAR-P
      %COUNTER-BLOCK-A-MEM-ADDRESS
      %VAR-R))
    (PUTPROP '%REG-Q (+ A-MEMORY-VIRTUAL-ADDRESS 3) 'FORWARDING-VIRTUAL-ADDRESS)
    (DEFCONST A-MEMORY-COUNTER-BLOCK-NAMES '(%METER-A %METER-B))
    (DEFUN NUMBER-THEM () (SI::ASSIGN-VALUES SYSTEM-COMMUNICATION-AREA-QS 0 4))
  LISP

  COLD_LOAD = <<~LISP
    ; -*- Mode:LISP; Package:COLD; Base:8 -*-
    (DEFUN STORE-A-MEM-LOCATION-NAMES ()
      (STORE-MEM-LOCATION 'SYM:%SPARE (+ 100 SYM:%COM-TWO))
      (DO M SYM:M-MEMORY-LOCATION-NAMES (CDR M) (NULL M)
        (STORE-MEM-LOCATION (CAR M) (GET (CAR M) 'SYM:FORWARDING-VIRTUAL-ADDRESS)))
      (DO ((V SYM:A-MEMORY-LOCATION-NAMES (CDR V))
           (AT (+ 20 SYM:A-MEMORY-VIRTUAL-ADDRESS) (1+ AT)))
          ((NULL V))
        (STORE-MEM-LOCATION (CAR V) AT)))
    (DEFUN STORE-MEM-LOCATION (WHO WHERE)
      (STOREIN-Q-VALUE-CELL WHO (VMAKE-POINTER SYM:DTP-SOME-FORWARD WHERE)))
  LISP

  # Octal, read in base 8 as SOURCES says.
  SYMBOLS = <<~SYM

    -4
    (I-MEM-LOC 30 A-MEM-LOC 25)
    -2 VERSION-NUMBER NUMBER 12
    A-PEE A-MEM 20
    LOWEST-A-MEM-VIRTUAL-ADDRESS NUMBER 3000
    A-PEE-TOO A-MEM 20
    QMLP I-MEM 7
    A-COUNTER-BLOCK-BASE A-MEM 30
    A-QUE A-MEM 21
    M-QUE M-MEM 3
    A-QUE-SHADOW A-MEM 3
    A-M1 A-MEM 30
    A-M2 A-MEM 31
    M-ZED M-MEM 5
    XFIRST I-MEM 40
    -1
  SYM

  ERRORS = <<~TBL
    (SETQ MICROCODE-ERROR-TABLE-VERSION-NUMBER 12)
    (SETQ MICROCODE-ERROR-TABLE '(
    (41 WRONG-THING M-ZED (PP 1) NIL)
    (42 RESTART XFIRST)
    (43 CALLS-SUB UNKNOWN-NAME)
    (44 WRONG-THING (+ (LSH M-ZED 6) 7))
      ))
  TBL

  LOADER = <<~LISP
    ;;; -*- Mode: LISP; Package: UA; Base:8 -*-
    (DEFUN READ-OCTAL (S) (SCAN S))
    (DEFUN SYM-HEADER-DISPATCH (I S) (WALK I S))
  LISP

  ASSEMBLER = <<~LISP
    ;; -*- Mode:LISP; Package:UA; Base:8 -*-
    (DEFUN WRITE-ERROR-TABLE (F) (EMIT F))
  LISP

  TEXTS = { U::CONSTANTS => CONSTANTS, U::COLD_LOAD => COLD_LOAD, U::SYMBOLS => SYMBOLS, U::ERRORS => ERRORS,
            U::LOADER => LOADER, U::ASSEMBLER => ASSEMBLER }.freeze

  TOKENS = [U::Token.new(label: "QMLP", offset: 0, address: 0o7, contract: "docs/microcode-notes/instruction-contract.md 17.3"),
            U::Token.new(label: "XFIRST", offset: 0o11, address: 0o51,
                         contract: "docs/microcode-notes/instruction-contract.md 17.10")].freeze

  # The symbols a microload record names, in place of the file's closing -1.
  WITH_BOUNDARY = SYMBOLS.sub(/^-1\n\z/, <<~SYM)
    OPDTB D-MEM 140
    M-INST-BUFFER M-MEM 7
    M-AP M-MEM 6
    A-PDL-BUFFER-VIRTUAL-ADDRESS A-MEM 41
    A-PDL-BUFFER-HEAD A-MEM 42
    -1
  SYM
  # A DISPATCH through dispatch address 140 that takes its byte from M 7,
  # the halfword chosen by LC (miscellaneous function 3), rotation 27:
  # the shape of a boundary dispatch under WITH_BOUNDARY.
  DISPATCH = (2 << 43) | (0o7 << 26) | (0o140 << 12) | (3 << 10) | 0o27
  # Invented control-store contents, 1000 (octal) words, with the words
  # given at their addresses and 0 elsewhere, and the digest a lock would
  # record for them.
  def self.store(words = { 0o166 => DISPATCH, 0o224 => DISPATCH })
    bytes = Array.new(0o1000) { words.fetch(_1, 0) }.pack("Q<*")
    U::Contents.new(path: "tests/fixtures/invented/store.imem", sha256: Digest::SHA256.hexdigest(bytes), bytes:)
  end
  STORE = store
  ROOT = File.expand_path("../..", __dir__)

  def table(tokens: TOKENS, contents: {}, **changes)
    texts = TEXTS.merge(changes.transform_keys { U.const_get(_1) })
    files = U::SOURCES.map do |path, options|
      text = texts.fetch(path)
      P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **options)
    end
    U.extract(*files.reverse, tokens:, contents:)
  end

  def entries(section, **changes) = table(**changes).fetch(section).fetch("entries")

  def names(list) = list.map { _1.fetch("name") }

  def refuse(pattern, **changes)
    error = assert_raises(P::ExtractError) { table(**changes) }
    assert_match pattern, error.message
  end

  def test_sections_come_in_a_fixed_order
    assert_equal %w[version symbol_file a_memory_virtual_address forwarding a_memory_variables
                    m_memory_variables other_forwarded meters symbols continuation_tokens microloads error_table],
                 table.keys
  end

  def test_a_microload_record_has_its_contents_digest_its_boundary_and_the_registers_read
    record = table(contents: { "MCRX" => STORE }, SYMBOLS: WITH_BOUNDARY).fetch("microloads").fetch("entries").fetch(0)
    assert_equal ["MCRX", STORE.path, STORE.sha256], record.values_at("name", "contents", "control_store_sha256")
    assert_equal ["OPDTB", "D-MEM", 0o140, U::SYMBOLS],
                 [*record.fetch("boundary").values_at("name", "memory", "value"), record.dig("boundary", "citation", "file")]
    assert_equal [["M-INST-BUFFER", "M-MEM", 0o7, %w[inst]], ["M-AP", "M-MEM", 0o6, %w[fp]],
                  ["A-PDL-BUFFER-VIRTUAL-ADDRESS", "A-MEM", 0o41, %w[sp fp]],
                  ["A-PDL-BUFFER-HEAD", "A-MEM", 0o42, %w[sp fp]]],
                 record.fetch("registers").map { _1.values_at("name", "memory", "value", "gives") }
  end

  def test_without_committed_contents_there_is_no_record_and_no_symbol_is_needed
    assert_empty table.fetch("microloads").fetch("entries")
  end

  def refuse_store(pattern, store, symbols: WITH_BOUNDARY) = refuse(pattern, contents: { "MCRX" => store }, SYMBOLS: symbols)

  def test_contents_must_be_the_file_the_lock_records
    refuse_store(/store\.imem: SHA-256 #{STORE.sha256} is not the #{"ab" * 32} of/, STORE.with(sha256: "ab" * 32))
  end

  def test_contents_that_are_not_the_whole_control_store_are_refused
    short = STORE.bytes.byteslice(8..)
    refuse_store(/store\.imem: 4088 bytes, the control store is 4096/,
                 STORE.with(bytes: short, sha256: Digest::SHA256.hexdigest(short)))
  end

  def test_contents_must_dispatch_through_the_boundary_table
    refuse_store(/no DISPATCH goes through OPDTB \(140\)/, self.class.store({}))
    # The same word as a JUMP (opcode 1) is not a dispatch.
    refuse_store(/no DISPATCH goes through OPDTB/, self.class.store({ 0o166 => DISPATCH ^ (3 << 43) }))
  end

  def test_every_dispatch_through_the_boundary_table_must_have_the_boundary_shape
    { "another M source" => DISPATCH ^ (1 << 26), "a functional M source" => DISPATCH | (1 << 31),
      "a dispatch-memory write" => DISPATCH ^ (1 << 10), "no miscellaneous function" => DISPATCH ^ (3 << 10),
      "rotation below 20" => DISPATCH ^ (1 << 4) }.each do |what, word|
      store = self.class.store({ 0o166 => DISPATCH, 0o224 => word })
      error = assert_raises(P::ExtractError, what) { table(contents: { "MCRX" => store }, SYMBOLS: WITH_BOUNDARY) }
      assert_match(/the DISPATCH through OPDTB at 224 does not take a halfword of M-INST-BUFFER \(7\) chosen by LC/,
                   error.message, what)
    end
  end

  def test_a_boundary_symbol_must_be_in_its_memory
    refuse_store(/OPDTB is not a symbol in D-MEM/, STORE, symbols: WITH_BOUNDARY.sub("OPDTB D-MEM", "OPDTB I-MEM"))
    refuse_store(/M-AP is not a symbol in M-MEM/, STORE, symbols: WITH_BOUNDARY.sub("M-AP M-MEM 6\n", ""))
  end

  def test_the_field_positions_are_the_cadr_tables
    cadr = JSON.parse(File.read(File.join(ROOT, "profiles/100/cadr.json")))
    bits = cadr.fetch("fields").to_h { [_1.fetch("name"), _1.fetch("bits")] }
    assert_equal bits.values_at("opcode", "m_source", "dispatch_address", "misc").map(&:reverse),
                 [U::OPCODE, U::M_SOURCE, U::DISPATCH_ADDRESS, U::MISC].map(&:minmax)
    assert_equal [bits.fetch("rotation").first] * 2, U::ROTATION_TOP.minmax
    assert_equal U::DISPATCH, cadr.fetch("classes").find { _1.fetch("name") == "DISPATCH" }.fetch("code")
  end

  def committed_record
    entries = JSON.parse(File.read(File.join(ROOT, "profiles/100/ucode.json"))).fetch("microloads").fetch("entries")
    assert_equal U::MICROLOADS.keys, entries.map { _1.fetch("name") }
    entries.fetch(0)
  end

  def test_the_mcr1_record_is_keyed_by_the_digest_of_the_committed_contents
    record = committed_record
    contents = File.binread(File.join(ROOT, record.fetch("contents")))
    assert_equal Digest::SHA256.hexdigest(contents), record.fetch("control_store_sha256")
    assert_equal U.committed_contents.fetch("MCR1").sha256, record.fetch("control_store_sha256")
    # MCR1 loads 12,449 words (mcr1.sections); the rest of the store is 0.
    assert contents.unpack("Q<*").drop(12_449).all?(&:zero?)
  end

  def test_the_mcr1_record_names_the_dispatches_and_registers_of_the_committed_contents
    record = committed_record
    words = File.binread(File.join(ROOT, record.fetch("contents"))).unpack("Q<*")
    assert_equal [0o2300, 0o31, 0o21, 0o431, 0o432],
                 [record.fetch("boundary"), *record.fetch("registers")].map { _1.fetch("value") }
    through = words.each_with_index.select { |word, _| (word >> 43) & 3 == 2 && (word >> 12) & 0o3777 == 0o2300 }
    # QMLP+2, DMLP-1 and SINGLE-STEP+4 (docs/reference.md, Boundary).
    assert_equal [0o166, 0o207, 0o224], through.map(&:last)
    # Each: M source, miscellaneous function (bits 11-10), rotation bit 4.
    assert_equal [[0o31, 3, 1]] * 3, through.map { |word, _| [(word >> 26) & 0o77, (word >> 10) & 3, (word >> 4) & 1] }
  end

  def test_continuation_tokens_are_a_label_plus_an_octal_offset
    tokens = entries("continuation_tokens")
    assert_equal [["QMLP", 0o7], ["XFIRST+11", 0o51]], tokens.map { _1.values_at("name", "value") }
    assert_equal ["docs/microcode-notes/instruction-contract.md 17.10", U::SYMBOLS],
                 [tokens.last.fetch("contract"), tokens.last.fetch("citation").fetch("file")]
  end

  def test_continuation_tokens_need_an_i_memory_label_and_distinct_addresses
    refuse(/XNONE is not a symbol in I-MEM/, tokens: [TOKENS.first.with(label: "XNONE")])
    refuse(/XFIRST\+1000 is past I-MEM/, tokens: [TOKENS.last.with(offset: 0o1000, address: 0o1040)])
    refuse(/continuation tokens repeat 7/, tokens: [TOKENS.first, TOKENS.first])
  end

  def test_continuation_tokens_must_resolve_to_their_stated_address
    refuse(/XFIRST\+11 is 51, not the stated 50/, tokens: [TOKENS.last.with(address: 0o50)])
  end

  # The registry against the profile generated from the real symbol file:
  # every token, in order, resolved to the address it states.
  def test_registry_tokens_resolve_to_their_stated_addresses_in_the_profile
    path = File.expand_path("../../profiles/100/ucode.json", __dir__)
    entries = JSON.parse(File.read(path)).fetch("continuation_tokens").fetch("entries")
    assert_equal U::CONTINUATION_TOKENS.map { [_1.label, _1.offset, _1.address, _1.contract] },
                 entries.map { _1.values_at("label", "offset", "value", "contract") }
  end

  def test_versions_that_agree_have_no_status
    version = table.fetch("version")
    assert_equal [10, 10], version.values_at("microcode", "error_table")
    refute version.key?("status")
    assert_equal [U::SYMBOLS, 4], version.fetch("citation").values_at("file", "line")
  end

  def test_versions_that_disagree_are_unverified
    version = table(ERRORS: ERRORS.sub("NUMBER 12", "NUMBER 13")).fetch("version")
    assert_equal "unverified", version.fetch("status")
    assert_match(/E1/, version.fetch("confirm"))
  end

  def test_symbol_file_counts_symbols_by_memory
    file = table.fetch("symbol_file")
    assert_equal 13, file.fetch("symbols")
    assert_equal({ "A-MEM" => 7, "I-MEM" => 2, "M-MEM" => 2, "NUMBER" => 2 }, file.fetch("memories"))
    assert_equal [-4, -2, -1], file.fetch("blocks").map { _1.fetch("header") }
    assert_equal [U::LOADER, 3], file.fetch("reader").values_at("file", "line")
  end

  def test_base_address_is_the_microcode_value_when_the_literal_agrees
    base = table.fetch("a_memory_virtual_address")
    assert_equal [0o3000, 0o3000, "derived"], base.values_at("value", "literal", "status")
    refute base.key?("conflicts_with")
  end

  def test_base_literal_agrees_in_its_low_25_bits
    base = table(CONSTANTS: CONSTANTS.sub("0031 3000 1", "0031 200003000 1")).fetch("a_memory_virtual_address")
    assert_equal "derived", base.fetch("status")
  end

  def test_base_literal_that_disagrees_is_unverified
    base = table(CONSTANTS: CONSTANTS.sub("0031 3000 1", "0031 3400 1")).fetch("a_memory_virtual_address")
    assert_equal [0o3000, 0o3400, "unverified"], base.values_at("value", "literal", "status")
    assert_equal ["A-MEMORY-VIRTUAL-ADDRESS"], base.fetch("conflicts_with")
  end

  def test_forwarding_reads_the_forward_type_and_first_index_from_the_cold_load
    forwarding = table.fetch("forwarding")
    assert_equal ["DTP-SOME-FORWARD", 0o20], forwarding.values_at("forward", "a_memory_first")
    assert_equal 6, forwarding.dig("citation", "line")
    assert_equal 4, forwarding.dig("m_memory_citation", "line")
  end

  def test_listed_variables_follow_first_with_the_microcode_symbols_there
    variables = entries("a_memory_variables")
    assert_equal %w[%VAR-P %COUNTER-BLOCK-A-MEM-ADDRESS %VAR-R], names(variables)
    assert_equal [0o20, 0o21, 0o22], variables.map { _1.fetch("a_memory") }
    assert_equal [0o3020, 0o3021, 0o3022], variables.map { _1.fetch("virtual_address") }
    assert_equal [%w[A-PEE A-PEE-TOO], %w[A-QUE], []], variables.map { names(_1.fetch("microcode")) }
    assert_equal [10, 11, 12], variables.map { _1.dig("citation", "line") }
  end

  def test_microcode_symbols_are_a_cross_reference_not_a_status
    assert(entries("a_memory_variables").none? { _1.key?("status") })
    assert_equal "derived", table.dig("a_memory_variables", "status")
  end

  def test_meters_start_at_the_microcode_counter_base_and_name_their_pointer
    meters = table.fetch("meters")
    assert_equal [0o30, "A-COUNTER-BLOCK-BASE"], [meters.fetch("first"), meters.dig("first_symbol", "name")]
    assert_equal ["%COUNTER-BLOCK-A-MEM-ADDRESS", 0o21], meters.values_at("pointer", "pointer_a_memory")
    assert_equal [[0o30, %w[A-COUNTER-BLOCK-BASE A-M1]], [0o31, %w[A-M2]]],
                 meters.fetch("entries").map { [_1.fetch("a_memory"), names(_1.fetch("microcode"))] }
    assert_match(/read %COUNTER-BLOCK-A-MEM-ADDRESS/, meters.fetch("confirm"))
  end

  def test_meters_need_their_pointer_variable
    refuse(/%COUNTER-BLOCK-A-MEM-ADDRESS is not in A-MEMORY-LOCATION-NAMES/,
           CONSTANTS: CONSTANTS.sub("%COUNTER-BLOCK-A-MEM-ADDRESS", "%VAR-Q"))
  end

  def test_m_memory_variables_take_their_putprop_address
    reg = entries("m_memory_variables").first
    assert_equal ["%REG-Q", 3, 0o3003], reg.values_at("name", "a_memory", "virtual_address")
    assert_equal %w[M-QUE A-QUE-SHADOW], names(reg.fetch("microcode"))
    assert_equal 13, reg.dig("citation", "line")
  end

  def test_other_stores_resolve_a_communication_area_word
    store = entries("other_forwarded").first
    assert_equal ["%SPARE", 0o100, "%COM-TWO", 6, 0o106], store.values_at("name", "origin", "word", "index", "virtual_address")
  end

  def test_other_stores_add_the_word_value_under_a_shift
    store = entries("other_forwarded", CONSTANTS: CONSTANTS.sub("QS 0 4))", "QS 1 0 4))")).first
    # Shift 1, init 0, delta 4: %COM-TWO has code 8 and value 16.
    assert_equal [16, 0o100 + 16], store.values_at("index", "virtual_address")
  end

  def test_error_entries_keep_address_name_kind_and_arguments_as_data
    errors = entries("error_table")
    assert_equal [0o41, 0o42, 0o43, 0o44], errors.map { _1.fetch("address") }
    assert_equal %w[error annotation annotation error], errors.map { _1.fetch("kind") }
    assert_equal [["M-ZED", ["PP", 1], "NIL"], ["XFIRST"], ["UNKNOWN-NAME"], [["+", ["LSH", "M-ZED", 6], 7]]],
                 errors.map { _1.fetch("arguments") }
    assert_equal [3, 4, 5, 6], errors.map { _1.dig("citation", "line") }
  end

  def test_a_restart_names_the_next_address
    assert_equal [nil, 0o43, nil, nil], entries("error_table").map { _1["restart_address"] }
  end

  def test_symbols_name_trace_labels_then_error_table_mentions_but_not_restart_names
    symbols = entries("symbols")
    assert_equal [%w[QMLP trace], %w[M-ZED error_table]], symbols.map { [_1.fetch("name"), *_1.fetch("uses")] }
    assert_equal ["I-MEM", 7], symbols.first.values_at("memory", "value")
  end

  def test_memory_sizes_take_the_cadr_alternative
    refuse(/M-ZED: 17 is not an address in M-MEM/, SYMBOLS: SYMBOLS.sub("M-ZED M-MEM 5", "M-ZED M-MEM 21"))
    refuse(/SIZE-OF-HARDWARE-M-MEMORY is not one positive integer/,
           CONSTANTS: CONSTANTS.sub("#+cadr 20", "#+explorer 20"))
    refuse(/feature is not a name/, CONSTANTS: CONSTANTS.sub("#+cadr 20", "#+(or cadr) 20"))
  end

  def test_malformed_symbol_files_are_refused
    refuse(/A-QUE: 64 is not an address in A-MEM/, SYMBOLS: SYMBOLS.sub("A-QUE A-MEM 21", "A-QUE A-MEM 100"))
    refuse(/A-PEE is defined twice/, SYMBOLS: SYMBOLS.sub("A-PEE-TOO", "A-PEE"))
    refuse(/is not an address in B-MEM/, SYMBOLS: SYMBOLS.sub("XFIRST I-MEM", "XFIRST B-MEM"))
    refuse(/is not -4 state -2/, SYMBOLS: SYMBOLS.sub(/^-1\n/, ""))
    refuse(/QMLP is not a symbol in I-MEM/, SYMBOLS: SYMBOLS.sub("QMLP I-MEM 7", "QMLP A-MEM 7"))
  end

  def test_malformed_error_tables_are_refused
    refuse(/512 is not an address in I-MEM/, ERRORS: ERRORS.sub("(44 WRONG", "(1000 WRONG"))
    refuse(/not \(address name argument/, ERRORS: ERRORS.sub("(42 RESTART", "(RESTART 42"))
    refuse(/is not \(SETQ MICROCODE-ERROR-TABLE/, ERRORS: ERRORS.sub("(SETQ MICROCODE-ERROR-TABLE '", "(SETQ OTHER '"))
    refuse(/does not start with \(SETQ/, ERRORS: ERRORS.sub("VERSION-NUMBER 12", "VERSION-NUMBER X"))
  end

  def test_cold_load_shapes_are_required
    refuse(/expected one loop over A-MEMORY-LOCATION-NAMES/, COLD_LOAD: COLD_LOAD.sub("(1+ AT)", "(1- AT)"))
    refuse(/expected one loop over A-MEMORY-LOCATION-NAMES/, COLD_LOAD: COLD_LOAD.sub("((NULL V))", "((NULL (CDR V)))"))
    refuse(/expected one loop over M-MEMORY-LOCATION-NAMES/, COLD_LOAD: COLD_LOAD.sub("(NULL M)", "(ATOM M)"))
    refuse(/STORE-MEM-LOCATION does not store one forward/, COLD_LOAD: COLD_LOAD.sub("WHERE)))", "WHO)))"))
    refuse(/%COM-NINE is not in SYSTEM-COMMUNICATION-AREA-QS/, COLD_LOAD: COLD_LOAD.sub("SYM:%COM-TWO", "SYM:%COM-NINE"))
  end

  def test_every_store_call_must_be_of_a_known_kind
    elsewhere = "(DEFUN ELSEWHERE () (STORE-MEM-LOCATION 'SYM:%LATE (+ 100 SYM:%COM-ONE)))\n"
    assert_equal %w[%SPARE %LATE], names(entries("other_forwarded", COLD_LOAD: COLD_LOAD + elsewhere))
    refuse(/:3: STORE-MEM-LOCATION call is neither in a list loop nor of a quoted name/,
           COLD_LOAD: COLD_LOAD.sub("'SYM:%SPARE", "SYM:%SPARE"))
    refuse(/:3: unexpected Conditional form/, COLD_LOAD: COLD_LOAD.sub("'SYM:%SPARE (+", "'SYM:%SPARE #+CADR (+"))
  end

  def test_each_m_memory_variable_needs_one_top_level_putprop
    second = "(PUTPROP '%REG-Q (+ A-MEMORY-VIRTUAL-ADDRESS 4) 'FORWARDING-VIRTUAL-ADDRESS)\n"
    refuse(/FORWARDING-VIRTUAL-ADDRESS for %REG-Q is not the one top-level PUTPROP/, CONSTANTS: CONSTANTS + second)
    refuse(/is not the one top-level PUTPROP/, CONSTANTS: "#{CONSTANTS}(PROGN #{second})")
    refuse(/%REG-Q is not forwarded into M memory/, CONSTANTS: CONSTANTS.sub("ADDRESS 3)", "ADDRESS 20)"))
    refuse(/FORWARDING-VIRTUAL-ADDRESS given for %OTHER/, CONSTANTS: CONSTANTS + second.sub("%REG-Q", "%OTHER"))
  end

  def test_a_name_may_be_listed_once
    refuse(/listed more than once: %VAR-P/, CONSTANTS: CONSTANTS.sub("%METER-A", "%VAR-P"))
  end

  def test_a_listed_name_must_lie_in_a_memory
    refuse(/%VAR-P lies outside A memory/, COLD_LOAD: COLD_LOAD.sub("(+ 20 SYM", "(+ -20 SYM"))
  end
end
