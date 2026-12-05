# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/profile/objects"
require_relative "../../tools/lib/lm/profile/objects_facts"

# Runs the objects extractor on invented miniatures of its six release
# files. Only the identifiers the extractor looks for are real: the file
# paths, the list, constant, data-field, label and dispatch-table names,
# the dispatch flags, the symbols a checked instruction must name, the
# registers a constant is read from, and the one print-name read whose
# shape is checked. The instructions' heads (FAKE-...), their order and
# shape, the label order, the type names and their codes, which code goes
# to which target, the table widths, the field sizes and positions, the
# constants and the cell words are made up.
class TestProfileObjects < Minitest::Test
  P = LM::Profile
  X = P::Objects
  Member = Data.define(:path, :bytes, :sha256)
  ARCHIVE = Data.define(:name, :sha256).new(name: "a.tar.gz", sha256: "0" * 64)

  CONSTANTS = <<~LISP
    ; -*- Base:8 -*-
    (DEFCONST LENGTH-OF-ATOM-HEAD 7)
    (DEFCONST ARRAY-ELEMENTS-PER-Q '((ART-WORDS . 2) (ART-STRING . 3) (ART-BITS . 20)))
    (DEFCONST Q-HEADER-TYPES '(%H-LEAD %H-RAT %H-BAD %H-CODE %H-BIG %H-FLO))
    (DEFCONST AREA-LIST '(AREA-REGION-LIST SOME-AREA OTHER-AREA YET-ANOTHER REGION-LIST-THREAD))
    (DEFCONST FEFH-CONSTANT-VALUES '(%%FEFH-PC-IN-WORDS 0217))
    (DEFCONST Q-DATA-TYPES '(DTP-BAG DTP-OOPS DTP-ARR DTP-NAMEPLATE DTP-HEAD))
    (DEFCONST ARRAY-TYPES '(ART-STRING ART-WORDS ART-NONE ART-BITS))
    (DEFCONST Q-CDR-CODES '(CDR-STOP CDR-GO))
    (DEFCONST FEFHI-INDEXES '(%FEFHI-STUFF %FEFHI-MORE %FEFHI-STORAGE-LENGTH))
    (DEFCONST INSTANCE-DESCRIPTOR-OFFSETS '(%INSTANCE-DESCRIPTOR-JUNK %INSTANCE-DESCRIPTOR-SIZE))
    (DEFCONST ARRAY-LEADER-FIELD-VALUES '(%%ARRAY-LEADER-LENGTH 0014))
    (DEFCONST Q-REGION-BITS-VALUES '(%REGION-REPRESENTATION-TYPE-STRUCTURE 0 %REGION-REPRESENTATION-TYPE-LIST 1))
    (ASSIGN-VALUES FEFHI-INDEXES)
    (ASSIGN-VALUES ARRAY-TYPES)
    (ASSIGN-VALUES Q-DATA-TYPES)
    (ASSIGN-VALUES INSTANCE-DESCRIPTOR-OFFSETS)
    (ASSIGN-VALUES Q-HEADER-TYPES)
    (ASSIGN-VALUES Q-CDR-CODES)
  LISP

  PARAMETERS = <<~LISP
    (SETQ FAKE-PARAMETERS '(
    (DEF-DATA-FIELD BOXED-SIGN-BIT 1 21)
    (FAKE-ASSIGN SOMETHING 12)
    (DEF-DATA-FIELD Q-POINTER 36 0)
    (ASSIGN-EVAL FILL-TYPES (EVAL (- 10 (LENGTH Q-DATA-TYPES))))
    (ASSIGN-EVAL FILL-HEADERS (EVAL (- 10 (LENGTH Q-HEADER-TYPES))))
    ))
  LISP

  ARITHMETIC = <<~LISP
    (SETQ FAKE-ARITHMETIC '(
    (FAKE-ASSIGN OTHER 3)
    (DEF-DATA-FIELD BIGNUM-HEADER-LENGTH 15 3)
    (DEF-DATA-FIELD BIGNUM-HEADER-SIGN 1 22)
    (DEF-DATA-FIELD HEADER-FLONUM-EXPONENT 13 10)
    (DEF-DATA-FIELD HEADER-FLONUM-HIGH-MANTISSA 10 0)
    (DEF-DATA-FIELD FLONUM-HEADER-HIGH-MANTISSA 10 30)
    (DEF-DATA-FIELD FLONUM-HEADER-LOW-MANTISSA 30 0)
    (DEF-DATA-FIELD SMALL-FLONUM-EXPONENT 10 21)
    (DEF-DATA-FIELD FLONUM-SMALL-MANTISSA-FIELD 21 16)
    (ASSIGN FLONUM-EXPONENT-EXCESS 2000)
    (ASSIGN SMALL-FLONUM-EXPONENT-OFFSET 1600)
    (ASSIGN SMALL-FLONUM-MAX-EXPONENT 377)
    ))
  LISP

  # Labels and tables in an invented order; two size dispatches fill
  # their unused codes with REPEAT.
  def allocation(array_dispatch: ARRAY_DISPATCH, symbol_words: 7, header_entries: "(SINF-BRAT)",
                 type_fill: "FILL-TYPES", header_fill: "FILL-HEADERS")
    <<~LISP
      (SETQ FAKE-STORAGE '(
      (START-DISPATCH 3 0)
      D-SINFS (SINFSI INHIBIT-XCT-NEXT-BIT)
        (ILLOP P-BIT INHIBIT-XCT-NEXT-BIT)
        (SINFSA INHIBIT-XCT-NEXT-BIT)
        (R-BIT)
        (SINFSH INHIBIT-XCT-NEXT-BIT)
        (REPEAT #{type_fill} (INHIBIT-XCT-NEXT-BIT P-BIT ILLOP))
      (END-DISPATCH)
      SINFS (FAKE-OP (M-3) (A-CONSTANT #{symbol_words}))
      SINF-BIG (FAKE-OP (M-4) ADD M-4 (A-CONSTANT 2))
      RCONS0 (FAKE-LOOP BOXED-SIGN-BIT JUMP-IF-BIT-CLEAR-XCT-NEXT)
      SINFSI (FAKE-READ %INSTANCE-DESCRIPTOR-SIZE)
      (START-DISPATCH 1 0)
      D-SINF (SINFS)
        (SINFL)
      (END-DISPATCH)
      SINF-AL (FAKE-READ %%ARRAY-LEADER-LENGTH)
      SINFL (FAKE-COMPARE DTP-HEADER-FORWARD)
      SINFL0 (FAKE)
      LCONS0 (FAKE-TEST BOXED-SIGN-BIT JUMP-IF-BIT-SET)
      SINF-FEF (FAKE-READ %FEFHI-STORAGE-LENGTH %%FEFH-PC-IN-WORDS)
      SINF-FLO (FAKE-OP (M-4) (A-CONSTANT 3))
      SINFSA1 (FAKE)
      (START-DISPATCH 1 INHIBIT-XCT-NEXT-BIT)
      D-SINFL (R-BIT)
        (SINFL0)
      (END-DISPATCH)
      SINFSA-8B (FAKE)
      SINFSH (FAKE)
      SINF-BRAT (FAKE-OP (M-3) (A-CONSTANT 4))
      SINFSA-1B (FAKE)
      SINFSA (FAKE)
      (START-DISPATCH 3 0)
      D-SINFSH (SINF-AL) #{header_entries} (ILLOP P-BIT) (SINF-FEF) (SINF-BIG) (SINF-FLO)
        (REPEAT #{header_fill} (ILLOP P-BIT))
      (END-DISPATCH)
      (START-DISPATCH 2 0)
      D-SINFSA #{array_dispatch}
      (END-DISPATCH)
      ))
    LISP
  end

  ARRAY_DISPATCH = "(SINFSA-1B INHIBIT-XCT-NEXT-BIT) (R-BIT) (ILLOP INHIBIT-XCT-NEXT-BIT P-BIT) " \
                   "(SINFSA-8B INHIBIT-XCT-NEXT-BIT)"

  FUNCTIONS = <<~LISP
    (SETQ FAKE-FUNCTIONS '(
    XPACKAGE-CELL-LOCATION (FAKE-OP (A-TEM1) (A-CONSTANT 2))
    XGPN ((VMA-START-READ) Q-TYPED-POINTER PDL-POP)
    XPRPCL (FAKE-OP (A-TEM1) (A-CONSTANT 4))
    XVCL (FAKE-OP (A-TEM1) (A-CONSTANT 3))
    XFCL (FAKE-JUMP)
      (FAKE-OP (A-TEM1) (A-CONSTANT 1))
    ))
  LISP

  BUILDER = <<~LISP
    ; -*- Base:8 -*-
    (DEFUN STORE-SYMBOL-VECTOR (X) (FAKE X))
    (DEFUN CREATE-AREAS () (FAKE))
    (DEFUN STORE-STRING (Y Z) (FAKE Z Y))
  LISP

  def file(path, text, base: nil) = P.read(Member.new(path:, bytes: text.b, sha256: Digest::SHA256.hexdigest(text)), base:)

  def extract(allocation_text = allocation)
    X.extract(file(X::CONSTANTS, CONSTANTS), file(X::PARAMETERS, PARAMETERS, base: 8),
              file(X::ALLOCATION, allocation_text, base: 8), file(X::FUNCTIONS, FUNCTIONS, base: 8),
              file(X::ARITHMETIC, ARITHMETIC, base: 8), file(X::BUILDER, BUILDER))
  end

  def sizes(table) = table.dig("sizes", "entries").to_h { [[_1.fetch("dispatch"), _1.fetch("target")], _1] }

  def test_region_lists_name_their_areas_and_end_field
    lists = extract.fetch("region_lists")
    assert_equal [0, 4], [lists.dig("area_table", "area"), lists.dig("thread_table", "area")]
    assert_equal [17, 1], lists.fetch("end_bit").values_at("position", "size")
    assert_equal [0, 30], lists.fetch("number").values_at("position", "size")
    assert_equal %w[LCONS0 RCONS0], lists.fetch("sites").map { _1.fetch("label") }
    assert_equal 21, lists.dig("sites", 0, "citation", "line")
  end

  def test_repeat_fills_the_codes_past_the_named_ones_as_illegal
    entries = extract.dig("first_word", "entries")
    assert_equal 8, entries.size
    assert_equal({ "value" => 3, "name" => "DTP-NAMEPLATE", "action" => "return", "executes_next" => true },
                 entries[3].except("citation"))
    assert_equal [nil, "illegal"], entries[6].values_at("name", "action")
  end

  def test_dispatch_default_inhibits_the_next_instruction
    entry = extract.dig("list_words", "entries", 1)
    assert_equal ["CDR-GO", "SINFL0", false], entry.values_at("name", "target", "executes_next")
  end

  def test_representations_are_named_from_the_region_bits
    assert_equal %w[%REGION-REPRESENTATION-TYPE-STRUCTURE %REGION-REPRESENTATION-TYPE-LIST],
                 extract.dig("representation", "entries").map { _1.fetch("name") }
  end

  def test_sizes_read_their_values_from_the_constants_and_the_microcode
    found = sizes(extract)
    assert_equal 7, found.fetch(["D-SINFS", nil]).fetch("words")
    assert_equal 3, found.fetch(%w[D-SINFSH SINF-FLO]).fetch("unboxed")
    assert_equal 4, found.fetch(%w[D-SINFSH SINF-BRAT]).fetch("boxed")
    assert_equal [2, 13], found.fetch(%w[D-SINFSH SINF-BIG]).then { [_1.fetch("plus"), _1.dig("length_field", "size")] }
    assert_equal [2, 2, 15], found.fetch(%w[D-SINFSH SINF-FEF])
                                  .then { [_1.dig("length_word", "word"), *_1.fetch("pc_field").values_at("position", "size")] }
    assert_equal 1, found.fetch(%w[D-SINFS SINFSI]).dig("size_word", "word")
    assert_equal 12, found.fetch(%w[D-SINFSH SINF-AL]).dig("length_field", "size")
    assert_equal "end", found.fetch(["D-SINFL", nil]).fetch("kind")
  end

  def test_numbers_read_their_fields_and_constants_from_the_arithmetic_file
    numbers = extract.fetch("numbers")
    fields = numbers.fetch("fields").to_h { [_1.fetch("name"), _1.values_at("position", "size")] }
    assert_equal [[18, 1], [8, 11], [14, 17]],
                 fields.values_at("BIGNUM-HEADER-SIGN", "HEADER-FLONUM-EXPONENT", "FLONUM-SMALL-MANTISSA-FIELD")
    assert_equal [1024, 896, 255], numbers.fetch("constants").map { _1.fetch("value") }
  end

  def test_number_constant_defined_twice_is_refused
    once = "(ASSIGN SMALL-FLONUM-MAX-EXPONENT 377)"
    text = ARITHMETIC.sub(once, "#{once} (ASSIGN SMALL-FLONUM-MAX-EXPONENT 1)")
    error = assert_raises(P::ExtractError) do
      X.extract(file(X::CONSTANTS, CONSTANTS), file(X::PARAMETERS, PARAMETERS, base: 8),
                file(X::ALLOCATION, allocation, base: 8), file(X::FUNCTIONS, FUNCTIONS, base: 8),
                file(X::ARITHMETIC, text, base: 8), file(X::BUILDER, BUILDER))
    end
    assert_match(/2 \(ASSIGN SMALL-FLONUM-MAX-EXPONENT/, error.message)
  end

  def test_array_types_carry_their_word_kind_and_elements_per_q
    entries = extract.dig("array_types", "entries")
    assert_equal [%w[ART-STRING unboxed], %w[ART-WORDS boxed]], entries[0..1].map { _1.values_at("name", "words") }
    assert_equal [3, 2, 16], entries.values_at(0, 1, 3).map { _1.fetch("elements_per_q") }
  end

  def test_symbol_cells_take_their_words_from_the_cell_entries
    symbol = extract.fetch("symbol")
    assert_equal 7, symbol.fetch("words")
    assert_equal({ "print_name" => 0, "value" => 3, "function" => 1, "property_list" => 4, "package" => 2 },
                 symbol.fetch("cells").to_h { [_1.fetch("name"), _1.fetch("word")] })
    assert_equal 3, extract.dig("strings", "elements_per_q")
  end

  def test_symbol_size_other_than_the_atom_head_length_is_refused
    assert_raises(P::ExtractError) { extract(allocation(symbol_words: 6)) }
  end

  def test_target_without_a_size_kind_is_refused
    error = assert_raises(P::ExtractError) { extract(allocation(header_entries: "(SINF-ODD)")) }
    assert_match(/SINF-ODD/, error.message)
  end

  def test_repeat_after_more_entries_than_named_codes_is_refused
    assert_raises(P::ExtractError) { extract(allocation(header_entries: "(SINF-BRAT) (ILLOP P-BIT)")) }
  end

  def test_repeat_count_is_resolved_from_its_assign_eval
    assert_equal 8, extract.dig("header_types", "entries").size
    assert_equal 8, extract(allocation(header_fill: "2")).dig("header_types", "entries").size
  end

  def test_repeat_count_without_an_assign_eval_is_refused
    error = assert_raises(P::ExtractError) { extract(allocation(type_fill: "FILL-ELSEWHERE")) }
    assert_match(/FILL-ELSEWHERE/, error.message)
  end

  def test_repeat_count_other_than_the_unnamed_codes_is_refused
    error = assert_raises(P::ExtractError) { extract(allocation(header_fill: "FILL-TYPES")) }
    assert_match(/D-SINFSH's REPEAT count is 3, not the 2 codes past/, error.message)
  end

  def test_types_sharing_a_target_with_different_counts_are_refused
    dispatch = "(SINFSA-8B INHIBIT-XCT-NEXT-BIT) (R-BIT) (ILLOP INHIBIT-XCT-NEXT-BIT P-BIT) " \
               "(SINFSA-8B INHIBIT-XCT-NEXT-BIT)"
    assert_raises(P::ExtractError) { extract(allocation(array_dispatch: dispatch)) }
  end

  # ---- The record written as facts ----

  # The extractor writes its record as the facts strata/objects.dl
  # (profiles/100/extract, LM::Profile::ObjectsFacts), reading the record
  # as its JSON text holds it: plain values.
  def written_record = JSON.parse(P.dump(P.document(table: "objects", archive: ARCHIVE, sections: extract)))

  # The Strata program the written facts are read by, and how the
  # extractor writes them: the columns it declares, the header, the syntax.
  PROGRAM = LM::ObjectsTable.program(File.expand_path("../../profiles/100", __dir__))
  FORMAT = { schema: LM::StrataTable.schema(PROGRAM), about: LM::ObjectsTable::ABOUT,
             syntax: LM::Profile::Facts::STRATA }.freeze

  def write(record) = LM::Profile::ObjectsFacts.write(record, **FORMAT)

  def test_the_record_is_written_as_facts
    facts = PROGRAM.database(text: write(written_record))
    assert_includes facts.rows(:objects_dispatch).map(&:to_h), { source: :objects_first_word, section: :first_word, bits: 3 }
    assert_includes facts.rows(:objects_executes_next).map(&:to_h), { entry: :objects_first_word_3 }
    assert_includes facts.rows(:objects_symbol_words).map(&:to_h), { id: :objects_symbol_words, words: 7 }
  end

  def test_a_key_no_rule_takes_fails_the_write
    record = written_record.tap { _1["strings"]["packing"] = 4 }
    error = assert_raises(P::ExtractError) { write(record) }
    assert_match(/strings: no rule takes packing/, error.message)
  end

  def test_executes_next_on_an_illegal_entry_fails_the_write
    record = written_record
    record.dig("first_word", "entries").find { _1["action"] == "illegal" }["executes_next"] = false
    error = assert_raises(P::ExtractError) { write(record) }
    assert_match(/executes_next goes with a legal action/, error.message)
  end

  def test_a_legal_entry_whose_executes_next_is_null_fails_the_write
    record = written_record.tap { _1.dig("list_words", "entries", 1)["executes_next"] = nil }
    error = assert_raises(P::ExtractError) { write(record) }
    assert_match(/executes_next is nil, not true or false/, error.message)
  end

  def test_dispatch_entries_out_of_value_order_fail_the_write
    record = written_record.tap { _1.dig("list_words", "entries").reverse! }
    error = assert_raises(P::ExtractError) { write(record) }
    assert_match(/list_words: entry 0 is .*, not value 0/, error.message)
  end

  def test_array_words_without_elements_per_q_fail_the_write
    record = written_record
    record.dig("array_types", "entries").find { _1.key?("words") }.delete("elements_per_q")
    error = assert_raises(P::ExtractError) { write(record) }
    assert_match(/words and elements_per_q go together/, error.message)
  end
end
