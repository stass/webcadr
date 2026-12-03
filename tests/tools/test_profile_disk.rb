# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "json"
require "minitest/autorun"
require "stringio"
require_relative "../../tools/lib/lm/disk_label"
require_relative "../../tools/lib/lm/profile/disk"

# Runs the disk extractor on invented miniatures of the constants file, the
# disk tools and the label editor: the function and list names are the ones
# the extractor looks for, the contents, words and values are made up. Then
# reads a synthetic image with the table extracted from them.
class TestProfileDisk < Minitest::Test
  P = LM::Profile
  Member = Data.define(:path, :bytes, :sha256)

  CONSTANTS = <<~LISP
    ;-*- Mode:LISP; Package:SYSTEM-INTERNALS; Base:8; Readtable:ZL -*-
    (DEFCONST Q-FIELD-VALUES '(%%Q-OTHER 0610 %%Q-POINTER-WITHIN-PAGE 0006))
    (DEFCONST SYSTEM-COMMUNICATION-AREA-QS '(
      %SYS-COM-A %SYS-COM-BAND-FORMAT %SYS-COM-VALID-SIZE %SYS-COM-B %SYS-COM-DESIRED-MICROCODE-VERSION))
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

  def file(path, text) = P.read(Member.new(path:, bytes: text, sha256: Digest::SHA256.hexdigest(text)))

  def table(constants: CONSTANTS, disk: DISK, editor: EDITOR) =
    P::Disk.extract(file(P::Disk::CONSTANTS, constants), file(P::Disk::DISK, disk), file(P::Disk::EDITOR, editor))

  def refuse(pattern, **texts)
    error = assert_raises(P::ExtractError) { table(**texts) }
    assert_match pattern, error.message
  end

  def field(name, section: "label") = table.dig(section, "fields").find { _1.fetch("field") == name }

  def test_sections_come_in_a_fixed_order
    assert_equal P::Disk::ORDER, table.keys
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
    assert_equal [["%SYS-COM-BAND-FORMAT", 1, "low_halfword"], ["%SYS-COM-VALID-SIZE", 2, "page_number"],
                  ["%SYS-COM-DESIRED-MICROCODE-VERSION", 4, "low_halfword"]],
                 band.fetch("words").map { _1.values_at("name", "word", "read") }
    assert_equal [[448, "FLAT-P"]], band.fetch("formats").map { _1.values_at("value", "flag") }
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
    assert_equal({ "%SYS-COM-BAND-FORMAT" => 448, "%SYS-COM-VALID-SIZE" => 5, "%SYS-COM-DESIRED-MICROCODE-VERSION" => 7 },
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
end
