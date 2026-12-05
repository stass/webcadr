# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "minitest/autorun"
require "stringio"
require_relative "../../tools/lib/lm/band"
require_relative "../../tools/lib/lm/disk_label"
require_relative "../../tools/lib/lm/profile/disk"
require_relative "../../tools/lib/lm/profile/disk_facts"

# Runs the disk extractor on invented miniatures of the constants file, the
# disk tools and the label editor: the function and list names are the ones
# the extractor looks for, the contents, words and values are made up. Then
# reads a synthetic image with the table extracted from them.
class TestProfileDisk < Minitest::Test
  P = LM::Profile
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFCONST Q-FIELD-VALUES '(%%Q-OTHER 0610 %%Q-POINTER-WITHIN-PAGE 0006 %%Q-POINTER 0020))
    (DEFCONST SYSTEM-COMMUNICATION-AREA-QS '(
      %SYS-COM-A %SYS-COM-BAND-FORMAT %SYS-COM-VALID-SIZE %SYS-COM-B %SYS-COM-DESIRED-MICROCODE-VERSION
      %SYS-COM-AREA-ORIGIN-PNTR %SYS-COM-HIGHEST-VIRTUAL-ADDRESS))
    (DEFCONST AREA-LIST '(LOW-AREA SYSTEM-COMMUNICATION-AREA MICRO-CODE-SYMBOL-AREA REGION-ORIGIN REGION-LENGTH
      REGION-BITS REGION-FREE-POINTER OTHER-AREA))
    (DEFCONST Q-REGION-BITS-VALUES '(%%REGION-SPACE-TYPE 0603 %REGION-SPACE-FREE 0 %REGION-SPACE-PLAIN 1
      %REGION-SPACE-OTHER 2 %%REGION-SPARE 0001))
    (DEFCONST PAGE-SIZE 100)
    (DEFUN ASSIGN-THEM () (SI::ASSIGN-VALUES SYSTEM-COMMUNICATION-AREA-QS 0))
  LISP

  DISK = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:T -*-
    (DEFCONST DISK-LABEL-RQB-PAGES 2)
    (DEFUN READ-DISK-LABEL (RQB UNIT)
      (DISK-READ RQB UNIT 0)
      (DISK-READ RQB UNIT 3)
      (AND (= (AREF BFR 0) (+ (LSH #/Y 8) #/X))
           (= (AREF BFR 1) (+ (LSH #/W 8) #/Z))
           (= (AREF BFR 4) 3)))
    (DEFUN WRITE-DISK-LABEL (RQB UNIT)
      (OR (STRING-EQUAL (GET-DISK-STRING RQB 0 4) "XYZW") (FERROR NIL "no")))
    (DEFUN GET-DISK-STRING (RQB WORD-ADDRESS N)
      (CHARS-AT B (* 4 WORD-ADDRESS) N))
    (DEFUN GET-DISK-FIXNUM (RQB WORD-ADDRESS)
      (DPB (AREF B (1+ (* 2 WORD-ADDRESS))) 2020 (AREF B (* 2 WORD-ADDRESS))))
    (DEFUN SYS-COM-PAGE-NUMBER (BUF INDEX)
      (LSH (LOGAND (SELECT-PROCESSOR (:OTHER 7) (:CADR (1- 1_20.))) (AREF BUF INDEX))
           (- %%Q-POINTER-WITHIN-PAGE)))
    (DEFUN DESCRIBE-PARTITION (PART)
      (DISK-READ RQB UNIT (1+ PART-BASE))
      (SETQ FLAT-P (= 700 (AREF BUF (* 2 %SYS-COM-BAND-FORMAT))))
      (SETQ STACKED-P (= 701 (AREF BUF (* 2 %SYS-COM-BAND-FORMAT))))
      (SYS-COM-PAGE-NUMBER BUF %SYS-COM-HIGHEST-VIRTUAL-ADDRESS)
      (SETQ VALID-SIZE (SYS-COM-PAGE-NUMBER BUF %SYS-COM-VALID-SIZE))
      (IF (> VALID-SIZE 4) VALID-SIZE 0)
      (AREF BUF (* 2 %SYS-COM-DESIRED-MICROCODE-VERSION)))
  LISP

  EDITOR = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8 -*-
    (DEFVAR PACK-TYPES '#o((|Drum A| 12. 3. 10 ((X 1)))))
    (DEFUN SET-CURRENT-BAND (BAND) (WHEN (> LABEL-INDEX (- 200 3)) NIL))
    (DEFUN LE-INITIALIZE-LABEL (RQB PACK-TYPE)
      (PUT-DISK-STRING RQB "XYZW" 0 4)
      (PUT-DISK-FIXNUM RQB (CADR PACK-TYPE) 1)
      (PUT-DISK-FIXNUM RQB 3 2)
      (PUT-DISK-FIXNUM RQB (CADDR PACK-TYPE) 3)
      (PUT-DISK-FIXNUM RQB (CADDDR PACK-TYPE) 4)
      (PUT-DISK-FIXNUM RQB (* (CADDR PACK-TYPE) (CADDDR PACK-TYPE)) 5)
      (PUT-DISK-STRING RQB "M" 6 4)
      (PUT-DISK-STRING RQB "B" 7 4)
      (PUT-DISK-STRING RQB "D" 10 10)
      (PUT-DISK-STRING RQB "P" 12 10)
      (PUT-DISK-STRING RQB "C" 14 20)
      (PUT-DISK-FIXNUM RQB 2 40)
      (PUT-DISK-FIXNUM RQB 5 41)
      (DO ((LOC 42 (+ LOC 5))) ((NULL PARTS))
        (PUT-DISK-STRING RQB "" LOC 4)
        (PUT-DISK-FIXNUM RQB BLOCK (1+ LOC))
        (PUT-DISK-FIXNUM RQB SZ (+ LOC 2))
        (PUT-DISK-STRING RQB "" (+ LOC 3) 8.)))
    (DEFUN PRINT-DISK-LABEL-FROM-RQB (STREAM RQB)
      (LE-OUT 'PACK-NAME (GET-DISK-STRING RQB 12 10) STREAM)
      (LE-OUT 'DRIVE-NAME (GET-DISK-STRING RQB 10 10) STREAM)
      (LE-OUT 'COMMENT (GET-DISK-STRING RQB 14 20) STREAM)
      (FORMAT STREAM "~A ~D" (GET-DISK-STRING RQB 0 4) (GET-DISK-FIXNUM RQB 2))
      (LE-OUT 'N-CYLINDERS (GET-DISK-FIXNUM RQB 1) STREAM)
      (LE-OUT 'N-HEADS (GET-DISK-FIXNUM RQB 3) STREAM)
      (LE-OUT 'N-BLOCKS-PER-TRACK (GET-DISK-FIXNUM RQB 4) STREAM)
      (FORMAT STREAM "~D" (GET-DISK-FIXNUM RQB 5))
      (LE-OUT 'CURRENT-MICROLOAD (SETQ M (GET-DISK-STRING RQB 6 4)) STREAM)
      (LE-OUT 'CURRENT-BAND (GET-DISK-STRING RQB 7 4) STREAM)
      (LE-OUT 'N-PARTITIONS (SETQ N (GET-DISK-FIXNUM RQB 40)) STREAM)
      (LE-OUT 'WORDS-PER-PART (SETQ WORDS-PER-PART (GET-DISK-FIXNUM RQB 41)) STREAM)
      (DO ((LOC 42 (+ LOC WORDS-PER-PART))) ((= I N))
        (LE-OUT 'PARTITION-NAME (GET-DISK-STRING RQB LOC 4) STREAM)
        (LE-OUT 'PARTITION-START (GET-DISK-FIXNUM RQB (1+ LOC)) STREAM)
        (LE-OUT 'PARTITION-SIZE (GET-DISK-FIXNUM RQB (+ LOC 2)) STREAM)
        (LE-OUT 'PARTITION-COMMENT (GET-DISK-STRING RQB (+ LOC 3) (* 4 (- WORDS-PER-PART 3))) STREAM)
        (GET-DISK-FIXNUM RQB (+ LOC 1 WORDS-PER-PART))))
  LISP

  # Miniatures of the band-restore microcode, its parameters and the page
  # fault file: the labels and instruction shapes the extractor looks for,
  # with made-up values (64-word pages, two low pages, the region tables
  # in pages 3 to 7).
  COLD_DISK = <<~LISP
    ;-*-MIDAS-*-
    (SETQ UC-COLD-DISK '(
    RESTORE-START
      ((VMA) (A-CONSTANT (PLUS 100 (EVAL %SYS-COM-BAND-FORMAT))))
      (JUMP-EQUAL MD (A-CONSTANT 700) DISK-RESTORE-REGIONWISE)
      (JUMP-EQUAL MD (A-CONSTANT 701) DISK-RESTORE-INCREMENTAL)
      ((VMA) (A-CONSTANT (PLUS 100 (EVAL %SYS-COM-VALID-SIZE))))
    DISK-RESTORE-REGIONWISE
      ((M-I) ADD M-I (A-CONSTANT 2))
    DISK-RESTORE-REGIONWISE-SUBR
      ((M-AP) (A-CONSTANT 2))
    DISK-RR-1
      ((M-TEM) LDB (LISP-BYTE %%REGION-SPACE-TYPE) MD)
      ((M-Q) LDB VMA-PAGE-ADDR-PART MD)
      ((MD) ADD MD (A-CONSTANT 77))
      ((M-J) LDB VMA-PAGE-ADDR-PART MD)
    DISK-RESTORE-INCREMENTAL
    (ASSIGN INC-BAND-BASE-DATA-PAGE 4)
    (ASSIGN INC-BAND-BITMAP-SIZE-INDEX 3)
    (ASSIGN INC-BAND-BASE-FREE-POINTERS-PAGE 5)
    (ASSIGN INC-BAND-BITMAP-PAGE 6)
    (ASSIGN INC-BAND-BITMAP-BUFFER-PAGE-ORIGIN 10)
    ))
  LISP
  PARAMETERS = "(SETQ UC-PARAMETERS '(\n(ASSIGN END-OF-MICRO-CODE-SYMBOL-AREA 3)\n))\n"
  PAGE_FAULT = "(SETQ UC-PAGE-FAULT '(\n(DEF-DATA-FIELD VMA-PAGE-ADDR-PART 10. 6)\n))\n"

  def file(path, text) = P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)),
                                **P::Disk::SOURCES.fetch(path))

  def table(constants: CONSTANTS, disk: DISK, editor: EDITOR, cold_disk: COLD_DISK, parameters: PARAMETERS,
            page_fault: PAGE_FAULT) =
    P::Disk.extract(file(P::Disk::CONSTANTS, constants), file(P::Disk::DISK, disk), file(P::Disk::EDITOR, editor),
                    file(P::DiskBand::COLD_DISK, cold_disk), file(P::DiskBand::PARAMETERS, parameters),
                    file(P::DiskBand::PAGE_FAULT, page_fault))

  def refuse(pattern, **texts)
    error = assert_raises(P::ExtractError) { table(**texts) }
    assert_match pattern, error.message
  end

  def field(name, section: "label") = table.dig(section, "fields").find { _1.fetch("field") == name }

  def test_sections_come_in_a_fixed_order
    assert_equal P::Disk::ORDER, table.keys
  end

  # The Strata program the written facts are read by, and the columns it
  # declares, which the writer takes (profiles/100/extract).
  PROGRAM = LM::Disk.program(File.expand_path("../../profiles/100", __dir__))
  SCHEMA = LM::StrataTable.schema(PROGRAM)
  FORMAT = { schema: SCHEMA, about: LM::Disk::ABOUT, syntax: LM::Profile::Facts::STRATA }.freeze

  # The extractor writes the record as facts (profiles/100/extract); a
  # value no fact holds would fail the write.
  def test_the_record_is_written_as_facts
    facts = PROGRAM.database(text: LM::Profile::DiskFacts.write(written_record, **FORMAT))
    assert_includes facts.rows(:disk_value).map(&:to_h), { id: :disk_block_words, value: 64 }
    assert_includes facts.rows(:status).map(&:to_h), { fact: :disk_character_order, status: :derived }
  end

  def written_record = JSON.parse(JSON.generate({ "table" => "disk",
                                                  "archive" => { "name" => "a.tar.gz", "sha256" => "0" * 64 }, **table }))

  def test_a_key_inside_a_citation_no_fact_holds_fails_the_write
    record = written_record.tap { _1.dig("block", "citation")["note"] = "dropped" }
    error = assert_raises(P::ExtractError) { LM::Profile::DiskFacts.write(record, **FORMAT) }
    assert_match(/no fact holds block\.citation\.note/, error.message)
  end

  def test_a_key_inside_to_end_no_fact_holds_fails_the_write
    record = written_record
    record.dig("partition_table", "fields").find { _1.key?("to_end") }.fetch("to_end")["note"] = "dropped"
    assert_raises(P::ExtractError) { LM::Profile::DiskFacts.write(record, **FORMAT) }
  end

  def test_a_record_of_another_table_fails_the_write
    record = written_record.merge("table" => "word")
    assert_raises(P::ExtractError) { LM::Profile::DiskFacts.write(record, **FORMAT) }
  end

  def test_block_size_is_page_size
    assert_equal 64, table.dig("block", "words")
  end

  def test_label_fields_are_named_by_role_and_editor_name
    fields = table.dig("label", "fields").map { _1.values_at("field", "word", "kind", "characters") }
    assert_equal [["check", 0, "string", 4], ["cylinders", 1, "fixnum", nil], ["version", 2, "fixnum", nil],
                  ["heads", 3, "fixnum", nil], ["blocks_per_track", 4, "fixnum", nil],
                  ["blocks_per_cylinder", 5, "fixnum", nil], ["current_microload", 6, "string", 4],
                  ["current_band", 7, "string", 4], ["drive_name", 8, "string", 8], ["pack_name", 10, "string", 8],
                  ["comment", 12, "string", 16], ["partition_count", 32, "fixnum", nil],
                  ["words_per_partition", 33, "fixnum", nil]], fields
    assert_equal 3, field("version").fetch("written")
    assert_equal "N-HEADS", field("heads").fetch("editor_name")
    refute field("blocks_per_cylinder").key?("editor_name")
  end

  def test_label_location_check_and_prom_bound
    label = table.fetch("label")
    assert_equal [[0, 3], 2], label.values_at("blocks", "pages")
    assert_equal({ "word" => 0, "characters" => 4, "value" => "XYZW" }, label.fetch("check").except("citation"))
    assert_equal 128, label.dig("prom_words", "words")
    assert_equal [0x5958, 0x575a, 3], label.fetch("read_checks").map { _1.fetch("value") }
  end

  def test_character_order_is_derived_from_the_halfword_tests
    order = table.dig("word_encoding", "character_order")
    assert_equal %w[derived low_byte_first], order.values_at("status", "value")
    swapped = table(disk: DISK.sub("(LSH #/Y 8) #/X", "(LSH #/X 8) #/Y"))
    assert_equal "unverified", swapped.dig("word_encoding", "character_order", "status")
  end

  def test_word_encoding_reads_halfwords_and_characters
    encoding = table.fetch("word_encoding")
    assert_equal [2, { "position" => 16, "size" => 16 }, 4],
                 encoding.values_at("halfwords_per_word", "high_halfword", "characters_per_word")
  end

  def test_partition_descriptor_fields
    partitions = table.fetch("partition_table")
    assert_equal 34, partitions.dig("first_word", "word")
    assert_equal [["name", 0, 4], ["start", 1, nil], ["size", 2, nil], ["comment", 3, nil]],
                 partitions.fetch("fields").map { _1.values_at("field", "offset", "characters") }
    assert_equal({ "from_offset" => 3, "characters_per_word" => 4 }, partitions.fetch("fields").last.fetch("to_end"))
  end

  def test_geometry_reads_pack_types_in_the_list_radix
    drum = table.dig("geometry", "entries").first
    assert_equal ["Drum A", 12, 3, 8, 24, 288],
                 drum.values_at("name", "cylinders", "heads", "blocks_per_track", "blocks_per_cylinder", "blocks")
  end

  def test_band_header_words_formats_and_page_number
    band = table.fetch("band")
    assert_equal 1, band.dig("header_block", "block")
    assert_equal [["%SYS-COM-BAND-FORMAT", 1, "low_halfword"], ["%SYS-COM-HIGHEST-VIRTUAL-ADDRESS", 6, "page_number"],
                  ["%SYS-COM-VALID-SIZE", 2, "page_number"],
                  ["%SYS-COM-DESIRED-MICROCODE-VERSION", 4, "low_halfword"]],
                 band.fetch("words").map { _1.values_at("name", "word", "read") }
    assert_equal [[448, "FLAT-P"], [449, "STACKED-P"]], band.fetch("formats").map { _1.values_at("value", "flag") }
    assert_equal [(1 << 20) - 1, "%%Q-POINTER-WITHIN-PAGE", 6],
                 band.fetch("page_number").values_at("mask", "shift_field", "shift")
    assert_equal 4, band.dig("valid_size_floor", "value")
  end

  def test_a_printer_read_of_another_size_marks_the_field_unverified
    pack = table(editor: EDITOR.sub("'PACK-NAME (GET-DISK-STRING RQB 12 10)", "'PACK-NAME (GET-DISK-STRING RQB 12 4)"))
           .dig("label", "fields").find { _1.fetch("field") == "pack_name" }
    assert_equal "unverified", pack.fetch("status")
    assert_equal 1, pack.fetch("conflicts_with").size
  end

  def test_refuses_label_words_without_a_meaning_or_a_reader
    refuse(/label word 24 has no known meaning/,
           editor: EDITOR.sub("(PUT-DISK-FIXNUM RQB 2 40)", "(PUT-DISK-FIXNUM RQB 2 40) (PUT-DISK-FIXNUM RQB 9 30)")
                         .sub("(FORMAT STREAM \"~D\"", "(GET-DISK-FIXNUM RQB 30) (FORMAT STREAM \"~D\""))
    refuse(/reads other words than are written/, editor: EDITOR.sub("(PUT-DISK-STRING RQB \"B\" 7 4)", ""))
  end

  def test_refuses_malformed_sources
    refuse(/geometry outside/, editor: EDITOR.sub("12. 3.", "0 3."))
    refuse(/no CADR mask/, disk: DISK.sub("(:CADR (1- 1_20.))", ""))
    refuse(/reads 1 blocks, not 2/, disk: DISK.sub("(DISK-READ RQB UNIT 3)", ""))
    refuse(/shift or mask is outside/, constants: CONSTANTS.sub("%%Q-POINTER-WITHIN-PAGE 0006", "%%Q-POINTER-WITHIN-PAGE 0077"))
    refuse(/read both as a halfword and as a page number/,
           disk: DISK.sub("(AREF BUF (* 2 %SYS-COM-DESIRED-MICROCODE-VERSION))", "(AREF BUF (* 2 %SYS-COM-VALID-SIZE))"))
    refuse(/not a system-communication word/, disk: DISK.sub("%SYS-COM-VALID-SIZE))", "%SYS-COM-NONE))"))
    refuse(/descriptor fields/, editor: EDITOR.sub("(PUT-DISK-FIXNUM RQB SZ (+ LOC 2))", ""))
  end

  # The synthetic image: 64-word blocks, the label in blocks 0 and 3, two
  # partitions; block 6 is the first block of the second, so its header is
  # block 7.
  def image(count: 2, check: "XYZW")
    words = Array.new(10 * 64, 0)
    put = ->(word, value) { words[word] = value }
    text = ->(word, string) { string.ljust(4, "\0").unpack("V*").each_with_index { put[word + _2, _1] } }
    text[0, check]
    { 1 => 12, 2 => 3, 3 => 3, 4 => 8, 5 => 24, 32 => count, 33 => 5 }.each { put[_1, _2] }
    text[6, "MC"]
    [["AA", 2, 3, "one"], ["BB", 6, 4, "twelve chars"]].each_with_index do |(name, start, size, comment), index|
      base = 34 + (index * 5)
      text[base, name]
      put[base + 1, start]
      put[base + 2, size]
      text[base + 3, comment[0, 4]]
      text[base + 4, comment[4, 4].to_s]
    end
    words[(7 * 64) + 1] = 448
    words[(7 * 64) + 2] = (5 << 6) | (3 << 20)
    words[(7 * 64) + 4] = 0x1_0007
    words.pack("V*")
  end

  def read(bytes) = LM::DiskLabel.read(StringIO.new(bytes), size: bytes.bytesize, table: JSON.parse(JSON.generate(table)))

  def test_reader_reads_label_and_partitions_with_the_table
    label = read(image)
    assert_equal ["XYZW", 3, 12, "MC", 2, 5], label.fields.values_at("check", "version", "cylinders", "current_microload",
                                                                    "partition_count", "words_per_partition")
    assert_equal [LM::DiskLabel::Partition.new(name: "AA", start: 2, size: 3, comment: "one"),
                  LM::DiskLabel::Partition.new(name: "BB", start: 6, size: 4, comment: "twelve c")], label.partitions
    assert_equal 10, label.image_blocks
  end

  def test_reader_reads_a_band_header_with_the_table
    bytes = image
    parsed = JSON.parse(JSON.generate(table))
    io = StringIO.new(bytes)
    label = LM::DiskLabel.read(io, size: bytes.bytesize, table: parsed)
    header = LM::DiskLabel.band_header(io, label.partitions.last, image_blocks: label.image_blocks, table: parsed)
    assert_equal({ "%SYS-COM-BAND-FORMAT" => 448, "%SYS-COM-HIGHEST-VIRTUAL-ADDRESS" => 0, "%SYS-COM-VALID-SIZE" => 5,
                   "%SYS-COM-DESIRED-MICROCODE-VERSION" => 7 },
                 header)
    short = label.partitions.last.with(size: 1)
    assert_raises(LM::DiskLabel::LabelError) { LM::DiskLabel.band_header(io, short, image_blocks: 10, table: parsed) }
  end

  def test_reader_refuses_hostile_images
    [[image(check: "QQQQ"), /check word/], [image(count: 1 << 30), /do not fit/], [image.byteslice(0, 200), /whole number/],
     [image.byteslice(0, 2 * 256), /block 3 is past/], ["", /whole number/]].each do |bytes, pattern|
      error = assert_raises(LM::DiskLabel::LabelError) { read(bytes) }
      assert_match pattern, error.message
    end
  end

  # The version is tested as READ-DISK-LABEL tests it: its low halfword.
  def test_reader_ignores_the_version_high_halfword_and_tests_the_low_one
    bytes = image.dup
    bytes[(2 * 4) + 2, 2] = [1].pack("v")
    assert_equal 0x1_0003, read(bytes).fields.fetch("version")
    bytes[2 * 4, 2] = [4].pack("v")
    assert_match(/halfword 4 is 4, not 3/, assert_raises(LM::DiskLabel::LabelError) { read(bytes) }.message)
  end

  def test_reader_refuses_a_malformed_table_before_reading
    good = JSON.parse(JSON.generate(table))
    broken = [
      ->(t) { t["block"]["words"] = 0 },
      ->(t) { t["band"]["page_number"]["shift"] = -5 },
      ->(t) { t["partition_table"]["fields"].pop },
      ->(t) { t["partition_table"]["count_field"] = "nothing" },
      ->(t) { t["label"]["fields"].first["characters"] = "four" },
      ->(t) { t["word_encoding"]["character_order"]["status"] = "unverified" },
      ->(t) { t.delete("band") }
    ]
    broken.each do |damage|
      damaged = JSON.parse(JSON.generate(good)).tap { damage.call(_1) }
      bytes = image
      assert_raises(LM::DiskLabel::LabelError) { LM::DiskLabel.read(StringIO.new(bytes), size: bytes.bytesize, table: damaged) }
    end
  end

  def test_band_layout_comes_from_the_restore_microcode
    band = table.fetch("band")
    assert_equal 64, band.dig("system_communication_address", "value")
    assert_equal [[448, "regionwise"], [449, "incremental"]], band.fetch("layouts").map { _1.values_at("value", "layout") }
    assert_equal [2, 2, 63], [band.dig("low_pages", "value"), band.dig("first_region", "value"), band.dig("page_round", "value")]
    assert_equal [6, 10], band.fetch("page_field").values_at("position", "size")
    assert_equal [0, 16], band.fetch("pointer_field").values_at("position", "size")
    assert_equal [3, 8], band.fetch("table_window").values_at("first_page", "end_page")
    assert_equal({ "system_communication" => 1, "microcode" => 2, "origin" => 3, "length" => 4, "bits" => 5, "free_pointer" => 6 },
                 band.fetch("areas").to_h { _1.values_at("role", "region") })
    assert_equal 5, band.dig("origin_pointer", "word")
    assert_equal [6, 3, 0, %w[%REGION-SPACE-FREE %REGION-SPACE-PLAIN %REGION-SPACE-OTHER]],
                 [*band.fetch("space_type").values_at("position", "size", "free"), band.dig("space_type", "kinds").map { _1.fetch("name") }]
    assert_equal({ "base_data_block" => 4, "bitmap_size_word" => 3, "base_free_pointers_block" => 5, "bitmap_block" => 6 },
                 band.fetch("incremental").transform_values { _1.fetch("value") })
  end

  def test_refuses_a_malformed_restore
    refuse(/format 450 is not one DESCRIBE-PARTITION tests/, cold_disk: COLD_DISK.sub("(A-CONSTANT 701)", "(A-CONSTANT 702)"))
    refuse(/does not dispatch once/, cold_disk: COLD_DISK.sub(" DISK-RESTORE-INCREMENTAL)", " ELSEWHERE)"))
    refuse(/system-communication addresses/,
           cold_disk: COLD_DISK.sub("(PLUS 100 (EVAL %SYS-COM-VALID-SIZE))", "(PLUS 200 (EVAL %SYS-COM-VALID-SIZE))"))
    refuse(/rounded by 62, not 63/, cold_disk: COLD_DISK.sub("(A-CONSTANT 77)", "(A-CONSTANT 76)"))
    refuse(/takes 1 page fields/, cold_disk: COLD_DISK.sub("((M-Q) LDB VMA-PAGE-ADDR-PART MD)", ""))
    refuse(/does not test %%REGION-SPACE-TYPE/, cold_disk: COLD_DISK.sub("%%REGION-SPACE-TYPE", "%%REGION-SPARE"))
    refuse(/0 low-page skips/, cold_disk: COLD_DISK.sub("((M-I) ADD M-I (A-CONSTANT 2))", ""))
    refuse(/window 3...3 is empty/, cold_disk: COLD_DISK.sub("PAGE-ORIGIN 10)", "PAGE-ORIGIN 3)"))
    refuse(/AREA-LIST names REGION-BITS 0 times/, constants: CONSTANTS.sub("REGION-BITS REGION-FREE", "REGION-FREE"))
    refuse(/lies outside a word/, page_fault: PAGE_FAULT.sub("10. 6", "30. 6"))
    refuse(/0 \(ASSIGN END-OF-MICRO-CODE-SYMBOL-AREA/, parameters: "(SETQ UC-PARAMETERS '(\n))\n")
  end

  # A regionwise band for the miniature table: 64-word blocks, the
  # system-communication area at address 64 (block 1), the four region
  # tables in pages 3-6 (blocks 2-5), then region 7 (virtual pages 20-22)
  # and region 9 (page 12); region 8 has no pages. REGIONS maps a region
  # number to [origin, length, space type, free pointer]; the rest are free.
  REGIONS = { 0 => [0, 64, 1, 10], 1 => [64, 64, 1, 30], 2 => [128, 64, 1, 0], 3 => [192, 64, 1, 64],
              4 => [256, 64, 1, 64], 5 => [320, 64, 1, 64], 6 => [384, 64, 1, 64], 7 => [1280, 192, 2, 130],
              8 => [640, 64, 1, 0], 9 => [768, 64, 1, 64] }.freeze

  # tables: the block holding the first table (block 3 for a page image).
  def band(regions: REGIONS, format: 448, valid: 10, origin_table: 192, tables: 2)
    words = Array.new(12 * 64, 0)
    { 1 => format, 2 => valid << 6, 4 => 7, 5 => origin_table, 6 => 23 << 6 }.each { words[64 + _1] = _2 }
    regions.each do |number, (origin, length, type, free)|
      [origin, length, type << 6, free].each_with_index { |value, table| words[((tables + table) * 64) + number] = value }
    end
    words[(6 * 64) + 5] = 0o777 # virtual address 1285, in region 7's first page
    words.pack("V*")
  end

  def decode(bytes) = LM::Band.decode(bytes, table: JSON.parse(JSON.generate(table)))

  def test_decoder_places_the_low_pages_then_each_region_in_order
    image = decode(band)
    assert_equal "regionwise", image.layout
    assert_equal({ 0 => 0, 1 => 1, 3 => 2, 4 => 3, 5 => 4, 6 => 5, 20 => 6, 21 => 7, 22 => 8, 12 => 9 }, image.page_blocks)
    assert_equal 10, image.blocks_used
    assert_equal [448, 10, 23, 7], image.header.values_at("%SYS-COM-BAND-FORMAT", "%SYS-COM-VALID-SIZE",
                                                         "%SYS-COM-HIGHEST-VIRTUAL-ADDRESS", "%SYS-COM-DESIRED-MICROCODE-VERSION")
    assert_equal (0..9).to_a, image.regions.map(&:number)
    assert_equal [20, 3, 23, 2], image.regions[7].to_h.values_at(:origin_page, :pages, :end_page, :space_type)
    assert_equal 0o777, image.find_address(1285)
    assert_nil image.find_address(64 * 30)
  end

  def test_decoder_reads_an_unrecognized_format_as_a_page_image
    image = decode(band(format: 0, valid: 7, tables: 3))
    assert_equal "page_image", image.layout
    assert_equal (0..6).to_h { [_1, _1] }, image.page_blocks
  end

  def test_decoder_refuses_an_incremental_band
    assert_match(/incremental band/, assert_raises(LM::Band::BandError) { decode(band(format: 449)) }.message)
  end

  def test_decoder_refuses_hostile_bands
    [[band(regions: REGIONS.merge(7 => [1280, 192, 2, 400])), /run past the band/],
     [band(regions: REGIONS.merge(9 => [1344, 64, 1, 64])), /virtual page 21 is placed twice/],
     [band(regions: REGIONS.merge(9 => [65_472, 64, 1, 128])), /pass the address space/],
     [band(regions: REGIONS.merge(9 => [768, 64, 1, 65_535])), /1024 pages is wider than the page field/],
     [band(format: 0, valid: 7, tables: 3, regions: REGIONS.merge(9 => [65_472, 64, 1, 128])), /pass the address space/],
     [band(origin_table: 64 * 9), /not in the band's pages/],
     [band(regions: REGIONS.merge(3 => [200, 64, 1, 64])), /does not point at its own table/],
     [band(regions: REGIONS.merge(4 => [192 + 4000, 64, 1, 64])), /regions is outside/],
     [band(regions: REGIONS.merge(2 => [128, 64, 1, 64])), /region-table page 3 is placed at block 3, not at block 2/],
     [band.byteslice(0, 100), /whole number/], [band.byteslice(0, 256), /no header block/], ["", /whole number/]]
      .each do |bytes, pattern|
        error = assert_raises(LM::Band::BandError) { decode(bytes) }
        assert_match pattern, error.message
      end
  end

  def test_decoder_refuses_a_malformed_table_before_reading
    good = JSON.parse(JSON.generate(table))
    [->(t) { t["band"]["page_round"]["value"] = 62 }, ->(t) { t["band"]["page_field"]["size"] = 40 },
     ->(t) { t["band"]["areas"].pop }, ->(t) { t["band"]["layouts"].first["layout"] = "other" },
     ->(t) { t["band"]["low_pages"]["value"] = 9 }, ->(t) { t["band"].delete("table_window") },
     ->(t) { t["band"]["words"].shift }].each do |damage|
      damaged = JSON.parse(JSON.generate(good)).tap { damage.call(_1) }
      assert_raises(LM::Band::BandError) { LM::Band.decode(band, table: damaged) }
    end
  end
end
