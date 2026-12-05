# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require "stringio"
require "zlib"
require_relative "../../tools/lib/lm/disk"
require_relative "../../tools/lib/lm/microload"
require_relative "../../tools/lib/lm/microload_fixtures"
require_relative "../../tools/lib/lm/sources"

# The microload reader (tools/lib/lm/microload.rb), the fixture builder
# (tools/lib/lm/microload_fixtures.rb) and the committed fixtures of
# tests/fixtures/100/microload.
class TestMicroload < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  DISK_TABLE = LM::Disk.load(File.join(ROOT, "profiles/100")).table
  Microload = LM::Microload
  Fixtures = LM::MicroloadFixtures

  # imem 2 words at 5, dmem 1 entry at 7, main 1 block from block 1 at 768,
  # amem 1 word at 3: 21 words, padded to two 256-word blocks.
  STREAM = [1, 5, 2, 0x0800, 0x0000_04a7, 0x1234, 0xdead_beef,
            2, 7, 1, 0x2_0005,
            3, 1, 1, 768,
            4, 3, 1, 42].freeze

  def padded(words, blocks: 2) = words + Array.new((blocks * 256) - words.size, 0)
  def partition_bytes(words = STREAM) = padded(words).pack("V*")
  def file_bytes(words) = words.flat_map { [_1 >> 16, _1 & 0xffff] }.pack("v*")
  def sections(words) = Microload.sections(padded(words))
  def refuse(pattern, words) = assert_match(pattern, assert_raises(Microload::FormatError) { sections(words) }.message)

  def test_sections_decode_each_type_in_load_order
    assert_equal [Microload::Section.new(kind: :imem, address: 5, words: [0x0800_0000_04a7, 0x1234_dead_beef]),
                  Microload::Section.new(kind: :dmem, address: 7, words: [0x2_0005]),
                  Microload::MainSection.new(blocks: 1, first_block: 1, address: 768),
                  Microload::Section.new(kind: :amem, address: 3, words: [42])], sections(STREAM)
  end

  def test_a_file_holds_each_word_as_two_halves_high_first_each_low_byte_first
    assert_equal "\x00\x00\x01\x00".b, file_bytes([1])
    assert_equal Microload.partition_words(partition_bytes), Microload.file_words(file_bytes(padded(STREAM)))
  end

  def test_memories_are_dense_with_unloaded_locations_zero_and_later_sections_winning
    overlapping = [1, 5, 1, 0, 1, 1, 6, 1, 0, 2, 1, 5, 1, 0, 3, 4, 0, 0]
    image = Microload.control_store(sections(overlapping))

    assert_equal Microload::IMEM_WORDS, image.size
    assert_equal [0, 3, 2, 0], image[4, 4]
    assert_equal Microload::DMEM_WORDS, Microload.dispatch_memory(sections(STREAM)).size
    assert_equal 0x2_0005, Microload.dispatch_memory(sections(STREAM))[7]
  end

  def test_rejects_a_stream_that_ends_inside_a_section
    error = assert_raises(Microload::FormatError) { Microload.sections([1, 0, 1, 0, 0, 4, 3, 2, 42]) }
    assert_match(/word 8: 2 words wanted, 1 left/, error.message)
  end

  def test_rejects_unknown_types_and_out_of_range_addresses_and_values
    refuse(/unknown section type 5/, [5, 0, 0])
    refuse(/imem section of 2 words at 16383 exceeds 16384/, [1, 16_383, 2, 0, 0, 0, 0, 4, 0, 0])
    refuse(/dmem section of 1 words at 2048/, [2, 2048, 1, 0, 4, 0, 0])
    refuse(/amem section of 2 words at 1023/, [4, 1023, 2, 0, 0])
    refuse(/high half 65536 exceeds 16 bits/, [1, 0, 1, 0x1_0000, 0, 4, 0, 0])
    refuse(/dispatch word 262144 exceeds 18 bits/, [2, 0, 1, 1 << 18, 4, 0, 0])
    refuse(/main-memory blocks 1\+2 lie outside the 2-block stream/, [3, 2, 1, 0, 4, 0, 0])
    refuse(/main-memory blocks 1 at 4194049 exceed 4194304 words/, [3, 1, 1, 4_194_049, 4, 0, 0])
    assert_equal 4_194_048, sections([3, 1, 1, 4_194_048, 4, 0, 0]).first.address
    assert_kind_of Microload::MainSection, sections([3, 0, 0, 0xffffffff, 4, 0, 0]).first
  end

  def test_a_huge_count_fails_without_allocating_it
    refuse(/4294967295 words wanted/, [2, 0, 0xffff_ffff])
  end

  def test_bounds_the_number_of_sections_and_the_stream
    endless = Array.new(Microload::MAX_SECTIONS + 1) { [2, 0, 0] }.flatten
    refuse(/no A-memory section within 64 sections/, endless)
    too_long = "\0".b * 4 * (Microload::MAX_STREAM_WORDS + 1)
    assert_raises(Microload::FormatError) { Microload.partition_words(too_long) }
    assert_raises(Microload::FormatError) { Microload.file_words("abc") }
  end

  def test_files_hold_the_prom_verbatim_and_the_partition_as_dense_images
    files = Fixtures.files(prom: file_bytes(padded(STREAM)), partition: partition_bytes, partition_input: "partition MCR1, blocks 8-9")
    by_name = files.to_h { [_1.name, _1] }

    assert_equal %w[promh.mcr mcr1.imem mcr1.dmem mcr1.sections], files.map(&:name)
    assert_equal file_bytes(padded(STREAM)), by_name["promh.mcr"].bytes
    assert_equal [0x0800_0000_04a7, 0x1234_dead_beef], by_name["mcr1.imem"].bytes.unpack("Q<*")[5, 2]
    assert_equal 131_072, by_name["mcr1.imem"].bytes.bytesize
    assert_equal 8192, by_name["mcr1.dmem"].bytes.bytesize
    assert_equal "imem address 5 count 2\ndmem address 7 count 1\nmain blocks 1 first_block 1 address 768\namem address 3 count 1\n",
                 by_name["mcr1.sections"].bytes
  end

  def test_files_refuse_a_prom_that_does_not_parse
    assert_raises(Microload::FormatError) { Fixtures.files(prom: file_bytes([9, 0, 0]), partition: partition_bytes, partition_input: "x") }
  end

  def test_lock_entries_record_input_and_output_digests
    files = Fixtures.files(prom: file_bytes(padded(STREAM)), partition: partition_bytes, partition_input: "partition MCR1, blocks 8-9")
    imem = Fixtures.lock_entries(files).find { _1.path.end_with?("mcr1.imem") }

    assert_equal "tests/fixtures/100/microload/mcr1.imem", imem.path
    assert_equal ["disk-sys-100-0.img.gz", "partition MCR1, blocks 8-9"], [imem.source, imem.input]
    assert_equal Digest::SHA256.hexdigest(partition_bytes), imem.input_sha256
    assert_equal [131_072, "AGPL-3.0-or-later"], [imem.size, imem.license]
  end

  def test_partition_is_found_through_the_disk_label
    bytes, input = Fixtures.partition(gzip(disk), table: DISK_TABLE)

    assert_equal partition_bytes, bytes
    assert_equal "partition MCR1, blocks 8-9", input
  end

  def test_partition_refuses_a_missing_partition_a_short_image_and_a_bad_stream
    assert_match(/no partition "MCR2"/, assert_raises(Fixtures::FixtureError) { Fixtures.partition(gzip(disk), table: DISK_TABLE, name: "MCR2") }.message)
    assert_match(/ends inside partition/, assert_raises(Fixtures::FixtureError) { Fixtures.partition(gzip(disk.byteslice(0, 9 * 1024)), table: DISK_TABLE) }.message)
    assert_raises(Fixtures::FixtureError) { Fixtures.partition("not gzip".b, table: DISK_TABLE) }
  end

  def test_partition_refuses_one_past_the_decompression_bound
    far = disk(start: Fixtures::MAX_DISK_PREFIX / 1024)
    assert_match(/past the .*-byte bound/, assert_raises(Fixtures::FixtureError) { Fixtures.partition(gzip(far), table: DISK_TABLE) }.message)
  end

  def test_committed_fixtures_match_their_lock_entries
    lock = LM::Sources.parse_lock(File.read(File.join(ROOT, "profiles/100/sources.lock")))
    entries = lock.fixtures.select { _1.path.start_with?("#{Fixtures::DIR}/") }

    assert_equal %w[promh.mcr mcr1.imem mcr1.dmem mcr1.sections], entries.map { File.basename(_1.path) }
    entries.each do |entry|
      bytes = File.binread(File.join(ROOT, entry.path))
      assert_equal [entry.size, entry.sha256], [bytes.bytesize, Digest::SHA256.hexdigest(bytes)], entry.path
      assert_equal "AGPL-3.0-or-later", entry.license
    end
  end

  def test_committed_prom_parses_and_the_mcr1_images_have_their_memory_sizes
    dir = File.join(ROOT, Fixtures::DIR)
    prom = Microload.sections(Microload.file_words(File.binread(File.join(dir, "promh.mcr"))))

    assert_equal [:imem, 0, 454], prom.first.then { [_1.kind, _1.address, _1.words.size] }
    assert_equal Microload::IMEM_WORDS * 8, File.size(File.join(dir, "mcr1.imem"))
    assert_equal Microload::DMEM_WORDS * 4, File.size(File.join(dir, "mcr1.dmem"))
  end

  private

  def gzip(bytes) = StringIO.new.tap { |io| Zlib::GzipWriter.wrap(io) { _1.write(bytes) } }.string

  # A 1024-byte-block image with the label of profiles/100/strata/disk.dl in
  # block 0 and one partition, MCR1, of two blocks at start holding STREAM.
  def disk(start: 8)
    label = Array.new(256, 0)
    label[0] = "LABL".unpack1("V")
    label[1] = 1
    label[128] = 1
    label[129] = 7
    label[130] = "MCR1".unpack1("V")
    label[131] = start
    label[132] = 2
    image = "\0".b * (start + 2) * 1024
    image[0, 1024] = label.pack("V*")
    image[start * 1024, 2048] = partition_bytes
    image
  end
end
