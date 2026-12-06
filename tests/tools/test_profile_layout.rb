# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require_relative "../../tools/lib/lm/layout"
require_relative "../../tools/lib/lm/profile/layout"

# Runs the layout extractor on invented miniatures of its seven source files:
# the list, constant, function, field and label names are the ones the
# extractor looks for; the areas, words, values and order are made up to
# exercise each rule.
class TestProfileLayout < Minitest::Test
  P = LM::Profile
  L = LM::Profile::Layout
  Member = Data.define(:path, :bytes, :sha256)
  # How profiles/100/extract writes strata/layout.dl.
  FORMAT = { schema: LM::StrataTable.schema(LM::Layout.program(File.expand_path("../../profiles/100", __dir__))),
             about: LM::Layout::ABOUT }.freeze

  HARDWARE = %w[CONTROL-MEMORY DISPATCH-MEMORY A-MEMORY PDL-BUFFER MICRO-STACK LEVEL-1-MAP LEVEL-2-MAP UNIBUS-MAP]
             .each_with_index.map { |name, index| "(DEFCONST SIZE-OF-HARDWARE-#{name} #{(index + 1) * 10})" }.join("\n")

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFCONST Q-FIELD-VALUES '(%%Q-CDR-CODE 3602 %%Q-POINTER 0026))
    (DEFCONST Q-REGION-BITS-VALUES '(%%REGION-ALPHA 0403 %REGION-ALPHA-ONE 1))
    (DEFCONST SYSTEM-COMMUNICATION-AREA-QS '(%SYS-COM-ONE %SYS-COM-TWO %SYS-COM-THREE))
    (DEFCONST AREA-LIST '(FIRST-AREA SYSTEM-COMMUNICATION-AREA PAGE-TABLE-AREA PHYSICAL-PAGE-DATA
                          LAST-FIXED-AREA ONE-DYNAMIC-AREA))
    (DEFCONST COLD-LOAD-AREA-SIZES '(PAGE-TABLE-AREA 3 PHYSICAL-PAGE-DATA 2 LAST-FIXED-AREA 2 ONE-DYNAMIC-AREA 5))
    (DEFCONST A-MEMORY-VIRTUAL-ADDRESS (%P-LDB-OFFSET 0026 17760000 1))
    (DEFCONST IO-SPACE-VIRTUAL-ADDRESS (%P-LDB-OFFSET 0026 17770000 1))
    (DEFCONST UNIBUS-VIRTUAL-ADDRESS (%P-LDB-OFFSET 0026 17774000 1))
    (DEFCONST MULTIBUS-VIRTUAL-ADDRESS (%P-LDB-OFFSET 0026 17774000 1))
    (DEFCONST PAGE-SIZE 20)
    (DEFCONST SIZE-OF-AREA-ARRAYS 77)
    (DEFCONST %ADDRESS-SPACE-MAP-BYTE-SIZE 10)
    (DEFCONST %ADDRESS-SPACE-QUANTUM-SIZE #o200)
    (DEFCONST MICRO-CODE-SYMBOL-AREA-SIZE 100)
    #{HARDWARE}
    (DEFCONST SIZE-OF-HARDWARE-M-MEMORY #+lambda 7 #+cadr 3)
    (DEFCONST PAGE-VALUES '(%%PHT1-VIRTUAL-PAGE-NUMBER 0412 %PHT-DUMMY 7777 %%PHT1-VALID-BIT 0001
                            %%PHT2-PHYSICAL-PAGE-NUMBER 0010 %%PHT2-META 1004))
    (DEFCONST A-MEMORY-ARRAY-LOCATIONS '(SOME-ARRAY 100))
    (DEFUN ASSIGN-MINI () (SI::ASSIGN-VALUES SYSTEM-COMMUNICATION-AREA-QS 0))
  LISP

  COLD_LOAD = <<~LISP
    ; -*- Mode:LISP; Base:8; Readtable:T -*-
    (DEFCONST PDL-BUFFER-AREA-LIST '(ONE-DYNAMIC-AREA))
    (DEFCONST WIRED-AREA-LIST '(FIRST-AREA SYSTEM-COMMUNICATION-AREA PAGE-TABLE-AREA))
    (DEFCONST READ-ONLY-AREA-LIST '(LAST-FIXED-AREA))
    (DEFCONST COLD-LOAD-REGION-SIZES '(ONE-DYNAMIC-AREA #o1000))
    (DEFCONST LIST-STRUCTURED-AREAS '(SYSTEM-COMMUNICATION-AREA))
    (DEFCONST STATIC-AREAS '(LAST-FIXED-AREA))
    (DEFCONST SCRATCH-PAD-POINTERS '(PTR-A PTR-B))
    (DEFCONST SCRATCH-PAD-PARAMETER-OFFSET 4)
    (DEFCONST SCRATCH-PAD-PARAMETERS '(PARM-A PARM-B PARM-C))
    (DEFCONST SCRATCH-PAD-TEMP-OFFSET 4)
    (DEFCONST SCRATCH-PAD-TEMPS '(TMP-A))
  LISP

  BUILDER = <<~LISP
    ; -*- Mode:LISP; Package:COLD; Base:8; Lowercase:T; Readtable:T -*-
    (defun create-areas () (loop for area in sym:area-list when (eq area 'sym:last-fixed-area) do (bump)))
    (defun get-area-size (area) (or (get area 'area-size) 1))
    (defun scratch-store-q (name data) (list name data))
    (defun store-words (adr)
      (vwrite (+ 40 sym:other-place) 0)
      (vwrite (+ adr sym:%sys-com-one) 0)
      (vwrite (+ 20 sym:%sys-com-two) 0))
  LISP

  PAGE_FAULT = <<~LISP
    ;-*-MIDAS-*-
    (SETQ UC-MINI '(
    (DEF-DATA-FIELD PHT1-VIRTUAL-PAGE-NUMBER 10. 4)
    (DEF-DATA-FIELD PHT1-VALID-BIT 1 0)
    (DEF-DATA-FIELD PHT2-PHYSICAL-PAGE-NUMBER 10 0)
    (DEF-DATA-FIELD PHT2-EXTRA 2 11)
    (DEF-DATA-FIELD OTHER-FIELD 3 0)
    SPHT1 ((M-T) ADD M-T (A-CONSTANT 2))
    SPHT2 (POPJ-IF-BIT-CLEAR PHT1-VALID-BIT READ-MEMORY-DATA)
      (CALL-NOT-EQUAL M-B A-ZERO SPHT1)
    COMPUTE-PAGE-HASH
      ((A-TEM1) (BYTE-FIELD 5 11) M-T)
      ((M-T) (BYTE-FIELD (DIFFERENCE Q-POINTER-WIDTH 3) 3) M-T)
      ((M-T) ANDCA M-T (A-CONSTANT 7))
      ((M-T) AND M-T A-PHT-INDEX-MASK)
      (POPJ-LESS-THAN M-T A-PHT-INDEX-LIMIT)
    FINDCORE1
      ((M-B) ADD M-B (A-CONSTANT 1))
      ((M-TEM) (BYTE-FIELD 12 0) READ-MEMORY-DATA)
      (JUMP-EQUAL M-TEM (A-CONSTANT 1777) FINDCORE1)
    PHTDEL3 (ILLOP-IF-PAGE-FAULT)
      (JUMP-IF-BIT-CLEAR PHT1-VALID-BIT READ-MEMORY-DATA DONE)
    PHTDEL6 ((WRITE-MEMORY-DATA) SELECTIVE-DEPOSIT READ-MEMORY-DATA (BYTE-FIELD 14 12) A-TEM)
    DONE (POPJ)
    (DEF-DATA-FIELD MAP-WRITE-SECOND-LEVEL-MAP 20 0)
    (DEF-DATA-FIELD MAP-ACCESS-STATUS-AND-META-BITS 6 12)
    (DEF-DATA-FIELD MAP-META-BITS 3 12)
    (DEF-DATA-FIELD MAP-REPRESENTATION-TYPE 1 12)
    (DEF-DATA-FIELD MAP-EXTRA-PDL-META-BIT 1 13)
    (DEF-DATA-FIELD MAP-OLDSPACE-META-BIT 1 14)
    (DEF-DATA-FIELD MAP-STATUS-CODE 3 15)
    (DEF-DATA-FIELD MAP-ACCESS-CODE 1 17)
    (DEF-DATA-FIELD MAP-WRITE-ENABLE-SECOND-LEVEL-WRITE 1 20)
    (DEF-DATA-FIELD PHT2-ACCESS-STATUS-AND-META-BITS 6 12)
    (START-DISPATCH 1)
    D-PGF-PHT (SWAPIN)
      (PGF-RL)
    (END-DISPATCH)
    PGF-RL ((MD) A-PGF-VMA)
      (DISPATCH PHT2-MAP-STATUS-CODE READ-MEMORY-DATA D-SWAPAR)
      ((VMA) MAP-WRITE-SECOND-LEVEL-MAP READ-MEMORY-DATA (A-CONSTANT 1))
      (POPJ)
    (START-DISPATCH 2 INHIBIT-XCT-NEXT-BIT)
    D-SWAPAR (P-BIT ILLOP)
      (P-BIT R-BIT)
      (P-BIT R-BIT)
      (P-BIT ILLOP)
    (END-DISPATCH)
    ))
  LISP

  MACHINE = <<~LISP
    ;-*-Mode:Midas-*-
    (SETQ UC-MINI-CADR '(
    (ASSIGN LOWEST-A-MEM-VIRTUAL-ADDRESS 17760000)
    (ASSIGN LOWEST-IO-SPACE-VIRTUAL-ADDRESS 17770000)
    (ASSIGN LOWEST-UNIBUS-VIRTUAL-ADDRESS 17774000)
    (ASSIGN INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS 20000)
    (ASSIGN INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS 30000)
    (ASSIGN INTERNAL-LOWEST-UNIBUS-VIRTUAL-ADDRESS 34000)
    ))
  LISP

  PARAMETERS = <<~LISP
    ;-*-MIDAS-*-
    (SETQ UC-MINI-PARAMETERS '(
    (LOCALITY A-MEM)
    A-SOMETHING (0)
    A-LOWEST-DIRECT-VIRTUAL-ADDRESS (INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS)
    ))
  LISP

  # The wired map at boot: access code 1 and meta bits 6, with the write
  # enable above the 16-bit map word (MAP-WRITE-SECOND-LEVEL-MAP).
  COLD_DISK = <<~LISP
    ;-*-MIDAS-*-
    (SETQ UC-MINI-COLD-DISK '(
    INITIAL-MAP ((M-A) Q-POINTER MD)
    INIMAP3 ((VMA-WRITE-MAP) VMA-PHYS-PAGE-ADDR-PART MD
              (A-CONSTANT (PLUS (BYTE-VALUE MAP-ACCESS-CODE 1) (BYTE-VALUE MAP-META-BITS 6)
                                (BYTE-VALUE MAP-WRITE-ENABLE-SECOND-LEVEL-WRITE 1))))
      (POPJ)
    ))
  LISP

  # The assembled symbols, in base 8: A-memory holds 30 (octal) words.
  SYMBOLS = <<~SYM
    -4
    (MINI-STATE)
    -2
    SOME-LABEL I-MEM 1
    A-LOWEST-DIRECT-VIRTUAL-ADDRESS A-MEM 2
    A-PHT-INDEX-MASK A-MEM 5
    A-V-PAGE-TABLE-AREA A-MEM 4
    A-PHT-INDEX-LIMIT A-MEM 6
    A-QLPDLO A-MEM 7
    A-QLPDLH A-MEM 10
    A-QLBNDO A-MEM 11
    A-QLBNDH A-MEM 12
    A-V-CONSTANTS-AREA A-MEM 13
    A-V-NIL A-MEM 14
    A-V-TRUE A-MEM 15
    A-LOCALP A-MEM 16
    A-MOUSE-CURSOR-STATE A-MEM 17
    A-MOUSE-X A-MEM 20
    A-MOUSE-Y A-MEM 21
    A-MOUSE-LAST-H1 A-MEM 22
    A-MOUSE-LAST-H2 A-MEM 23
    -1
  SYM

  TEXTS = { L::CONSTANTS => CONSTANTS, L::COLD_LOAD => COLD_LOAD, L::BUILDER => BUILDER,
            L::PAGE_FAULT => PAGE_FAULT, L::MACHINE => MACHINE, L::PARAMETERS => PARAMETERS,
            L::COLD_DISK => COLD_DISK, L::SYMBOLS => SYMBOLS }.freeze

  def files(changes = {})
    TEXTS.merge(changes).map do |path, text|
      P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)), **L::SOURCES.fetch(path))
    end
  end

  def table(changes = {}) = L.extract(*files(changes))

  def named(entries, name) = entries.find { _1.fetch("name") == name }

  def refuse(changes, pattern)
    error = assert_raises(P::ExtractError) { table(changes) }
    assert_match pattern, error.message
  end

  def edit(path, from, to) = { path => TEXTS.fetch(path).sub(from, to).tap { refute_equal TEXTS.fetch(path), _1 } }

  # The facts of strata/layout.dl for sections, as [relation, values],
  # once the writer has checked them against the schema.
  def facts(sections)
    found = L.facts(sections)
    files = found.flat_map(&:facts).filter_map { _1.values[:file] if _1.relation == "cite_line" }.to_h { [_1, "0" * 64] }
    LM::Profile::Facts.write(table: "layout", archive: Data.define(:name, :sha256).new(name: "a", sha256: "0" * 64),
                             files:, sections: found, **FORMAT)
    found.flat_map(&:facts).map { [_1.relation, _1.values] }
  end


  def test_sections_come_in_a_fixed_order
    assert_equal L::ORDER, table.keys
  end

  def test_a_constant_written_as_conditionals_takes_its_cadr_value
    constants = table.fetch("constants").fetch("entries")
    assert_equal 3, named(constants, "SIZE-OF-HARDWARE-M-MEMORY").fetch("value")
    assert_equal 128, named(constants, "%ADDRESS-SPACE-QUANTUM-SIZE").fetch("value")
    refuse(edit(L::CONSTANTS, "#+cadr 3", "#+cadr FOO"), /SIZE-OF-HARDWARE-M-MEMORY has no single integer/)
    refuse(edit(L::CONSTANTS, "(DEFCONST PAGE-SIZE 20)", "(DEFCONST PAGE-SIZE (* 2 10))"), /PAGE-SIZE is not an integer/)
  end

  def test_address_space_is_numbered_by_the_virtual_page_field
    space = table.fetch("address_space")
    assert_equal({ "status" => "derived", "page_size" => 16, "page_bits" => 4, "pointer_bits" => 22,
                   "mapped_bits" => 14, "pages" => 1024 }, space.slice(*%w[status page_size page_bits pointer_bits mapped_bits pages]))
    assert_equal %w[PAGE-SIZE %%Q-POINTER PHT1-VIRTUAL-PAGE-NUMBER], space.fetch("derived_from").map { _1.fetch("name") }
    refuse(edit(L::PAGE_FAULT, "PAGE-NUMBER 10. 4", "PAGE-NUMBER 10. 5"), /does not start at the page offset/)
    refuse(edit(L::CONSTANTS, "(DEFCONST PAGE-SIZE 20)", "(DEFCONST PAGE-SIZE 21)"), /PAGE-SIZE 17 is not a power of two/)
  end

  def test_areas_are_numbered_in_order_with_their_sizes_and_sets
    areas = table.fetch("areas")
    assert_equal "LAST-FIXED-AREA", areas.dig("last_fixed", "name")
    first, system, *, last, dynamic = areas.fetch("entries")
    assert_equal({ "name" => "FIRST-AREA", "number" => 0, "pages" => nil, "region_size" => nil, "fixed" => true,
                   "wired" => true, "read_only" => false, "pdl_buffer" => false, "list_structured" => false,
                   "static" => false }, first.except("citation"))
    assert system.fetch("list_structured")
    assert_equal [2, true, true], last.values_at("pages", "fixed", "static")
    assert_equal [5, 5, 512, false, true], dynamic.values_at("number", "pages", "region_size", "fixed", "pdl_buffer")
  end

  def test_area_lists_must_name_known_areas_once
    refuse(edit(L::COLD_LOAD, "'(LAST-FIXED-AREA))\n(DEFCONST SCRATCH", "'(NO-SUCH-AREA))\n(DEFCONST SCRATCH"),
           /STATIC-AREAS names unknown area NO-SUCH-AREA/)
    refuse(edit(L::CONSTANTS, "'(FIRST-AREA SYSTEM", "'(FIRST-AREA FIRST-AREA SYSTEM"), /names FIRST-AREA twice/)
    refuse(edit(L::CONSTANTS, "PAGE-TABLE-AREA 3", "PAGE-TABLE-AREA 0"), /PAGE-TABLE-AREA is not an area with a positive/)
    refuse(edit(L::BUILDER, "'sym:last-fixed-area", "'sym:nowhere"), /does not compare AREA with one area name/)
  end

  def test_fixed_areas_are_laid_out_in_pages_and_padded_to_a_quantum
    layout = table.fetch("area_layout")
    assert_equal "derived", layout.fetch("status")
    assert_equal [["FIRST-AREA", 0, 16], ["SYSTEM-COMMUNICATION-AREA", 16, 16], ["PAGE-TABLE-AREA", 32, 48],
                  ["PHYSICAL-PAGE-DATA", 80, 32], ["LAST-FIXED-AREA", 112, 144]],
                 layout.fetch("entries").map { _1.values_at("name", "origin", "words") }
    assert_equal 256, layout.fetch("dynamic_origin")
    assert_equal %w[PAGE-SIZE %ADDRESS-SPACE-QUANTUM-SIZE AREA-LIST COLD-LOAD-AREA-SIZES CREATE-AREAS GET-AREA-SIZE],
                 layout.fetch("derived_from").map { _1["name"] || _1["list"] }
  end

  def test_a_builder_address_at_another_system_communication_origin_is_unverified
    layout = table(edit(L::BUILDER, "(+ 20 sym:%sys-com-two)", "(+ 21 sym:%sys-com-two)")).fetch("area_layout")
    assert_equal "unverified", layout.fetch("status")
    assert_equal [17], layout.fetch("conflicts_with").map { _1.fetch("value") }
    found = facts(table(edit(L::BUILDER, "(+ 20 sym:%sys-com-two)", "(+ 21 sym:%sys-com-two)")))
    origin = :layout_area_layout_conflict0
    assert_equal [["source", { id: origin, kind: :name, name: "SYSTEM-COMMUNICATION-AREA" }],
                  ["layout_source_value", { source: origin, value: 17 }],
                  ["conflicts_with", { fact: :layout_area_layout, other: origin }]],
                 found.select { |relation, values| relation != "cite_line" && values.values.include?(origin) }
    refuse(edit(L::BUILDER, "(+ adr sym:%sys-com-one)", "(+ 20 sym:%sys-com-one)"), /2 system-communication origins/)
  end

  def test_system_communication_words_are_indexed_from_the_area_origin
    section = table.fetch("system_communication")
    assert_equal [["%SYS-COM-ONE", 0], ["%SYS-COM-TWO", 1], ["%SYS-COM-THREE", 2]],
                 section.fetch("entries").map { _1.values_at("name", "value") }
    refuse(edit(L::CONSTANTS, "AREA-QS 0)", "AREA-QS 1)"), /not numbered by word index/)
  end

  def test_scratch_pad_pointers_and_parameters_are_placed_and_temps_are_unverified
    pad = table.fetch("scratch_pad")
    assert_equal [["PTR-A", 0], ["PTR-B", 1]], pad.dig("pointers", "entries").map { _1.values_at("name", "offset") }
    assert_equal [4, 5, 6], pad.dig("parameters", "entries").map { _1.fetch("offset") }
    assert_equal "unverified", pad.dig("temps", "status")
    refute pad.dig("temps", "entries").first.key?("offset")
    refuse(edit(L::COLD_LOAD, "'(PTR-A PTR-B)", "'(PTR-A PTR-B PTR-C PTR-D PTR-E)"), /overflow their offset/)
    refuse(edit(L::COLD_LOAD, "'(PARM-A PARM-B", "'(PTR-A PARM-B"), /named twice/)
  end

  def test_page_hash_fields_are_compared_with_the_microcode
    section = table.fetch("page_hash_fields")
    valid = named(section.fetch("entries"), "%%PHT1-VALID-BIT")
    assert_equal [0, 1], valid.fetch("microcode").values_at("position", "size")
    refute valid.key?("status")
    refute named(section.fetch("entries"), "%%PHT2-META").key?("microcode")
    assert_equal %w[PHT2-EXTRA PHT2-ACCESS-STATUS-AND-META-BITS], section.fetch("microcode_only").map { _1.fetch("name") }

    moved = table(edit(L::PAGE_FAULT, "PHT1-VALID-BIT 1 0", "PHT1-VALID-BIT 1 3")).fetch("page_hash_fields")
    assert_equal "unverified", named(moved.fetch("entries"), "%%PHT1-VALID-BIT").fetch("status")
    valid_id = :layout_page_hash_fields_pht1_valid_bit
    found = facts(table(edit(L::PAGE_FAULT, "PHT1-VALID-BIT 1 0", "PHT1-VALID-BIT 1 3")))
    assert_includes found, ["status", { fact: valid_id, status: :unverified }]
    assert_includes found, ["confirm", { fact: valid_id, text: L::FIELD_CONFIRM }]
    assert_includes found, ["conflicts_with", { fact: valid_id, other: :"#{valid_id}_microcode" }]
    assert_includes found, ["layout_microcode_field", { id: :"#{valid_id}_microcode", name: "PHT1-VALID-BIT", position: 3, size: 1 }]
    refuse(edit(L::PAGE_FAULT, "OTHER-FIELD 3 0", "OTHER-FIELD 3 36"), /OTHER-FIELD passes bit 32/)
  end

  def test_page_hash_table_geometry_and_hash_come_from_its_fields_and_blocks
    pht = table.fetch("page_hash_table")
    assert_equal ["derived", 2, 2, 3, 24], pht.values_at("status", "entry_words").push(
      pht.dig("probe_stride", "value"), pht.fetch("cold_load_pages"), pht.fetch("cold_load_entries")
    )
    assert_equal [[9, 5], [3, { "name" => "Q-POINTER-WIDTH", "minus" => 3 }]],
                 pht.dig("hash", "byte_fields").map { _1.values_at("position", "size") }
    assert_equal [7], pht.dig("hash", "constants").map { _1.fetch("value") }
    assert_equal %w[A-PHT-INDEX-MASK A-PHT-INDEX-LIMIT], pht.dig("hash", "registers")
    assert_equal %w[PAGE-VALUES SPHT1 COMPUTE-PAGE-HASH], pht.fetch("derived_from").map { _1["name"] || _1["list"] }
    unlimited = table(edit(L::PAGE_FAULT, "(POPJ-LESS-THAN M-T A-PHT-INDEX-LIMIT)", "(POPJ)")).fetch("page_hash_table")
    assert_equal "unverified", unlimited.fetch("status")

    strided = table(edit(L::PAGE_FAULT, "ADD M-T (A-CONSTANT 2)", "ADD M-T (A-CONSTANT 3)"))
    odd = strided.fetch("page_hash_table")
    assert_equal ["unverified", ["probe_stride"], 3],
                 [odd.fetch("status"), odd.fetch("conflicts_with"), odd.dig("probe_stride", "value")]
    assert_includes facts(strided),
                    ["conflicts_with", { fact: :layout_page_hash_table, other: :layout_page_hash_table_probe_stride }]
    refuse(edit(L::PAGE_FAULT, "(BYTE-FIELD 5 11)", "(BYTE-FIELD FOO 11)"), /malformed BYTE-FIELD/)
  end

  def test_page_hash_lookup_ends_at_the_first_invalid_entry
    ending = table.dig("page_hash_table", "end")
    assert_equal ["first-invalid", "PHTDEL3"], [ending.fetch("value"), ending.dig("delete", "name")]
    assert_equal [9, 22], [ending.dig("citation", "line"), ending.dig("delete", "citation", "line")]
    refuse(edit(L::PAGE_FAULT, "SPHT2 (POPJ-IF-BIT-CLEAR", "SPHT2 (POPJ-IF-BIT-SET"), /SPHT2 and PHTDEL3 do not both stop/)
    refuse(edit(L::PAGE_FAULT, "(JUMP-IF-BIT-CLEAR PHT1-VALID-BIT", "(JUMP-IF-BIT-CLEAR OTHER-FIELD"),
           /do not both stop at an entry whose PHT1-VALID-BIT is clear/)
    refuse(edit(L::PAGE_FAULT, "SPHT2 (POPJ-IF", "SPHT2 (NO-OP) (POPJ-IF"), /do not both stop/)
  end

  def test_physical_page_data_fields_come_from_the_findcore_and_delete_blocks
    ppd = table.fetch("physical_page_data")
    assert_equal [[0, 10], 1023, [10, 12]],
                 [ppd.fetch("pht_index").values_at("position", "size"), ppd.dig("no_entry", "value"),
                  ppd.fetch("gc_data").values_at("position", "size")]
    assert_equal [2, 32, 512], ppd.values_at("cold_load_pages", "cold_load_frames", "cold_load_memory_words")
    refuse(edit(L::PAGE_FAULT, "(A-CONSTANT 1777)", "(A-CONSTANT 1776)"), /never compares with 1023/)
  end

  def test_address_windows_agree_with_the_microcode_below_the_mapped_bits
    windows = table.fetch("address_windows").fetch("entries")
    a_memory = windows.first
    assert_equal ["a_memory", 0o17760000, 0o17760000, 0o20000],
                 [a_memory.fetch("window"), a_memory.fetch("address"), a_memory.dig("microcode", "value"),
                  a_memory.dig("internal", "value")]
    refute a_memory.key?("status")
    assert_nil windows.last.fetch("microcode")

    off = table(edit(L::MACHINE, "IO-SPACE-VIRTUAL-ADDRESS 30000", "IO-SPACE-VIRTUAL-ADDRESS 31000"))
    io = off.fetch("address_windows").fetch("entries")[1]
    assert_equal ["unverified", ["internal"], "INTERNAL-LOWEST-IO-SPACE-VIRTUAL-ADDRESS"],
                 [io.fetch("status"), io.fetch("conflicts_with"), io.dig("internal", "name")]
    io_id = :layout_address_windows_io_space_virtual_address
    found = facts(off)
    assert_includes found, ["confirm", { fact: io_id, text: L::WINDOW_CONFIRM }]
    assert_includes found, ["conflicts_with", { fact: io_id, other: :"#{io_id}_internal" }]
    refuse(edit(L::CONSTANTS, "0026 17760000 1", "0026 17760000 2"), /is not \(%P-LDB-OFFSET ppss literal 1\)/)
    refuse(edit(L::MACHINE, "(ASSIGN LOWEST-UNIBUS-VIRTUAL-ADDRESS 17774000)", ""), /no ASSIGN LOWEST-UNIBUS/)
    refuse(edit(L::MACHINE, "(ASSIGN INTERNAL-LOWEST-UNIBUS-VIRTUAL-ADDRESS 34000)", "(ASSIGN LOWEST-UNIBUS-VIRTUAL-ADDRESS 1)"),
           /LOWEST-UNIBUS-VIRTUAL-ADDRESS is assigned twice/)
  end

  def test_page_hash_table_registers_are_the_symbol_file_a_memory_addresses
    registers = table.dig("page_hash_table", "registers")
    assert_equal [["A-V-PAGE-TABLE-AREA", "A-MEM", 4, 7], ["A-PHT-INDEX-MASK", "A-MEM", 5, 6],
                  ["A-PHT-INDEX-LIMIT", "A-MEM", 6, 8]],
                 registers.map { [*_1.values_at("name", "memory", "value"), _1.dig("citation", "line")] }
    assert_equal [L::SYMBOLS], registers.map { _1.dig("citation", "file") }.uniq
    refuse(edit(L::SYMBOLS, "A-PHT-INDEX-MASK A-MEM 5", "A-PHT-INDEX-MASK M-MEM 1"), /A-PHT-INDEX-MASK is not a symbol in A-MEM/)
    refuse(edit(L::SYMBOLS, "A-V-PAGE-TABLE-AREA A-MEM 4\n", ""), /A-V-PAGE-TABLE-AREA is not a symbol in A-MEM/)
    refuse(edit(L::SYMBOLS, "A-PHT-INDEX-LIMIT A-MEM 6", "A-PHT-INDEX-LIMIT A-MEM 30"), /24 is not an address in A-MEM/)
  end

  def test_lowest_direct_address_starts_at_the_window_assign_its_parameter_names
    lowest = table.dig("address_windows", "lowest_direct")
    assert_equal ["A-LOWEST-DIRECT-VIRTUAL-ADDRESS", "A-MEM", 2, 0o20000, "INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS"],
                 lowest.values_at("name", "memory", "value", "initial", "initial_form")
    assert_equal [L::PARAMETERS, 5], lowest.fetch("initial_citation").values_at("file", "line")
    refuse(edit(L::PARAMETERS, "(INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS)", "(1234)"), /is not followed by \(name\)/)
    other = edit(L::MACHINE, "))", "(ASSIGN OTHER-ADDRESS 1)\n))")
    refuse(other.merge(edit(L::PARAMETERS, "(INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS)", "(OTHER-ADDRESS)")),
           /OTHER-ADDRESS is not a window ASSIGN/)
    refuse(edit(L::PARAMETERS, "(INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS)", "(A-SOMETHING)"),
           /A-SOMETHING is not a window ASSIGN/)
    refuse(edit(L::PARAMETERS, "(INTERNAL-LOWEST-A-MEM-VIRTUAL-ADDRESS)", "(1 2)"), /is not followed by \(name\)/)
    refuse(edit(L::PARAMETERS, "A-LOWEST-DIRECT-VIRTUAL-ADDRESS (", "A-OTHER ("), /0 labels A-LOWEST-DIRECT/)
  end

  def test_state_registers_are_the_symbol_file_a_memory_addresses
    registers = table.dig("state_registers", "entries")
    assert_equal L::STATE_REGISTERS, registers.map { _1.fetch("name") }
    assert_equal [7, 8, 9, 10, 11, 12, 13, 14], registers.map { _1.fetch("value") }
    assert_equal [[L::SYMBOLS, 9]], [registers.first.fetch("citation").values_at("file", "line")]
    refuse(edit(L::SYMBOLS, "A-V-NIL A-MEM 14", "A-V-NIL NUMBER 14"), /A-V-NIL is not a symbol in A-MEM/)
  end

  def test_map_reload_writes_the_entry_second_word_whole
    reload = table.dig("map_loads", "reload")
    assert_equal "derived", reload.fetch("status")
    assert_equal [0, 3], reload.dig("verify", "halting_map_statuses")
    assert_equal [1], reload.fetch("swap_statuses")
    assert_equal [L::PAGE_FAULT, 41], reload.fetch("citation").values_at("file", "line")
    assert_equal "D-PGF-PHT", reload.dig("dispatch", "dispatch")
    assert_equal [0, 16], reload.fetch("word").values_at("position", "size")
    assert_equal L::MAP_CONFIRM, reload.fetch("confirm")
    found = facts(table)
    sources = found.filter_map { |relation, values| values[:source] if relation == "derived_from" && values[:fact] == :layout_map_loads_reload }
    assert_equal L::RELOAD_PARTS.map { :"layout_map_loads_reload_#{_1}" }, sources
    sources.each { |part| assert(found.any? { |relation, values| relation != "derived_from" && values[:id] == part }, part) }

    moved = table(edit(L::PAGE_FAULT, "PHT2-ACCESS-STATUS-AND-META-BITS 6 12", "PHT2-ACCESS-STATUS-AND-META-BITS 6 11"))
    assert_equal "unverified", moved.dig("map_loads", "reload", "status")
    short = table(edit(L::PAGE_FAULT, "MAP-WRITE-SECOND-LEVEL-MAP 20 0", "MAP-WRITE-SECOND-LEVEL-MAP 17 1"))
    assert_equal "unverified", short.dig("map_loads", "reload", "status")
    refuse(edit(L::PAGE_FAULT, "MAP-WRITE-SECOND-LEVEL-MAP READ-MEMORY-DATA", "MAP-WRITE-SECOND-LEVEL-MAP M-T"),
           /PGF-RL is not a D-PGF-PHT entry that checks/)
    refuse(edit(L::PAGE_FAULT, "(DISPATCH PHT2-MAP-STATUS-CODE", "(DISPATCH PHT2-OTHER"), /PGF-RL is not a D-PGF-PHT entry/)
    refuse(edit(L::PAGE_FAULT, "(DEF-DATA-FIELD OTHER-FIELD 3 0)", "(DEF-DATA-FIELD MAP-META-BITS 3 0)"),
           /DEF-DATA-FIELD MAP-META-BITS is defined twice/)
    refuse(edit(L::PAGE_FAULT, "MAP-OLDSPACE-META-BIT 1 14", "MAP-OLDSPACE-META-BIT 1 20"),
           /MAP-OLDSPACE-META-BIT lies outside MAP-WRITE-SECOND-LEVEL-MAP/)
    refuse(edit(L::PAGE_FAULT, "  (PGF-RL)\n", "  (SWAPIN)\n"), /PGF-RL is not a D-PGF-PHT entry/)
    refuse(edit(L::PAGE_FAULT, "(DEF-DATA-FIELD MAP-ACCESS-STATUS-AND-META-BITS 6 12)\n", ""),
           /no DEF-DATA-FIELD MAP-ACCESS-STATUS-AND-META-BITS/)
  end

  def test_wired_pages_map_to_their_own_frame_with_the_boot_constant_bits
    wired = table.dig("map_loads", "wired")
    assert_equal 0o114000, wired.fetch("map_bits")
    assert_equal({ "access_code" => 1, "status_code" => 4, "meta_bits" => 6, "representation_type" => 0,
                   "extra_pdl_meta_bit" => 1, "oldspace_meta_bit" => 1 },
                 wired.slice(*L::MAP_FIELDS.keys))
    assert_equal [L::COLD_DISK, 4], wired.fetch("citation").values_at("file", "line")
    assert_equal [L::COLD_DISK, 3], wired.dig("wired_size", "citation").values_at("file", "line")
    refuse(edit(L::COLD_DISK, "(BYTE-VALUE MAP-META-BITS 6)", "(BYTE-VALUE MAP-META-BITS 10)"),
           /8 does not fit MAP-META-BITS/)
    refuse(edit(L::COLD_DISK, "(BYTE-VALUE MAP-META-BITS 6)", "6"), /constant term is not \(BYTE-VALUE field n\)/)
    refuse(edit(L::COLD_DISK, "VMA-PHYS-PAGE-ADDR-PART MD", "M-ZERO MD"), /INIMAP3 does not start by mapping a page/)
  end
end
