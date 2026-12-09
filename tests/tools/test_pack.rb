# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "minitest/autorun"
require "rubygems/package"
require "stringio"
require "zlib"
require_relative "../../tools/lib/lm/pack"
require_relative "../../tools/lib/lm/source_archive"

# The release pack builder (tools/lib/lm/pack.rb) and the archive listing it
# reads (LM::SourceArchive#items), on hand-made archives.
class TestPack < Minitest::Test
  Pack = LM::Pack
  Item = LM::SourceArchive::Item

  # System 100's tree (profiles/100/world.json): the archive's sys/ at /tree/.
  TREE = LM::Pack.parse_tree([{ directory: "sys/", served_at: "tree/" }])

  def file(path, bytes = "x", mtime: 1000) = Item.new(path:, type: :file, mtime:, bytes: bytes.b)
  def build(items, tree: TREE) = Pack.build(items, tree:)

  def built(items = [file("sys/b.lisp", "bb"), file("sys/A.lisp", "a", mtime: 7)]) = build(items)

  # The fields of entry i of a pack, decoded straight from its bytes.
  def entry_fields(bytes, index) = bytes.byteslice(20 + (32 * index), 32).unpack("VVQ<VVVV")

  def test_build_lays_out_header_entries_names_digests_and_data
    bytes = built.bytes
    assert_equal ["LMPK", 3, 2, 22, 3], bytes.unpack("a4V4")
    assert_equal [0, 11, 7, 0, 1, 0, 0], entry_fields(bytes, 0)
    assert_equal [11, 11, 1000, 1, 2, 0, 0], entry_fields(bytes, 1)
    assert_equal "tree/A.lisptree/b.lispabb".b, (bytes.byteslice(20 + 64, 22) + bytes.byteslice(20 + 64 + 22 + 64, 3))
    assert_equal Digest::SHA256.digest("a") + Digest::SHA256.digest("bb"), bytes.byteslice(20 + 64 + 22, 64)
    assert_equal 20 + 64 + 22 + 64 + 3, bytes.bytesize
    assert_equal Encoding::BINARY, bytes.encoding
  end

  def test_build_flags_files_that_start_with_the_qfasl_check_words
    qfasl = "\x68\xc6\xb0\x73rest".b
    bytes = build([file("sys/a.qfasl", qfasl), file("sys/b.qfasl", qfasl.byteslice(0, 3)),
                        file("sys/c.lisp", "\x68\xc6\xb0\x74")]).bytes
    assert_equal [1, 0, 0], (0..2).map { entry_fields(bytes, _1)[5] }
  end

  def test_build_sorts_names_ignoring_ascii_case
    names = build(%w[sys/b sys/_ sys/C sys/a/z sys/a].map { file(_1) }).entries.map(&:name)
    assert_equal %w[tree/_ tree/a tree/a/z tree/b tree/C], names
  end

  def test_build_is_independent_of_archive_order
    items = [file("sys/x/y", "1"), file("sys/a", "2"), file("sys/m", "3")]
    assert_equal build(items).bytes, build(items.reverse).bytes
  end

  def test_two_builds_are_byte_identical
    assert_equal built.bytes, built.bytes
  end

  def test_empty_archive_gives_header_only_pack
    assert_equal ["LMPK", 3, 0, 0, 0].pack("a4V4"), build([]).bytes
  end

  def test_build_drops_and_lists_what_it_cannot_serve
    items = [file("sys/ok"), file("other/x"), Item.new(path: "sys/link", type: :other, mtime: 0, bytes: nil),
             file("sys/bad\u0016name"), file("sys/a b"), file("sys/a//b"), file("sys/.."),
             file("sys/#{"a/" * 6}b"), file("sys/#{"a/" * 7}b"), file("sys/#{"n" * 251}"), file("sys/old", mtime: -1),
             file("sys/late", mtime: Pack::MTIME_LIMIT), file("sys/last", mtime: Pack::MTIME_LIMIT - 1),
             file("sys/fs.lisp.12"), file("sys/v.3/x.4a"), file("sys/notes.3")]
    result = build(items)
    assert_equal ["tree/#{"a/" * 6}b", "tree/last", "tree/ok", "tree/v.3/x.4a"], result.entries.map(&:name)
    assert_equal({ "other/x" => :outside_tree, "sys/link" => :not_regular, "sys/bad\u0016name" => :bad_name,
                   "sys/a b" => :bad_name, "sys/a//b" => :bad_name, "sys/.." => :bad_name,
                   "sys/#{"a/" * 7}b" => :bad_name, "sys/#{"n" * 251}" => :bad_name,
                   "sys/old" => :bad_mtime, "sys/late" => :bad_mtime, "sys/fs.lisp.12" => :versioned,
                   "sys/notes.3" => :versioned },
                 result.dropped.to_h { [_1.path, _1.reason] })
  end

  def test_name_rules_match_the_store
    assert Pack.name_valid?("#{"a/" * 7}b")
    assert Pack.name_valid?("n" * 255)
    assert Pack.name_valid?("..a/.b/!~")
    ["", "a/", "/a", "a//b", ".", "a/./b", "a/../b", "a\x7f", "a\x80", "a\x00"].each do
      refute Pack.name_valid?(_1), _1.inspect
    end
  end

  def test_build_refuses_names_equal_ignoring_case
    error = assert_raises(Pack::PackError) { build([file("sys/Fs.lisp"), file("sys/fs.LISP")]) }
    assert_match(/fs\.lisp/i, error.message)
  end

  def test_build_refuses_more_entries_than_a_store_holds
    items = Array.new(Pack::ENTRIES_MAX + 1) { file("sys/f#{_1}") }
    assert_raises(Pack::PackError) { build(items) }
  end

  def test_build_refuses_an_entry_over_the_size_limit
    error = assert_raises(Pack::PackError) { build([file("sys/big", "\0" * (Pack::ENTRY_SIZE_MAX + 1))]) }
    assert_match(/big is over/, error.message)
  end

  def test_build_refuses_a_pack_over_the_size_limit
    chunk = "\0" * Pack::ENTRY_SIZE_MAX
    items = Array.new(4) { file("sys/f#{_1}", chunk) }
    error = assert_raises(Pack::PackError) { build(items) }
    assert_match(/over #{Pack::PACK_SIZE_MAX}/, error.message)
  end

  def test_build_refuses_equal_paths
    error = assert_raises(Pack::PackError) { build([file("sys/a"), file("sys/a")]) }
    assert_match(/equal ignoring case/, error.message)
  end

  def test_census_counts_formatting_bytes_of_text_files
    items = [file("sys/a.lisp", "(a\n\tb\x08\x0c\r\x7f\n)"), file("sys/a.qfasl", "\n\n\x7f")]
    census = Pack.census(build(items).entries)
    assert_equal [Pack::CensusRow.new(name: "tree/a.lisp", text: true,
                                      counts: { 0o10 => 1, 0o11 => 1, 0o12 => 2, 0o14 => 1, 0o15 => 1, 0o177 => 1 }),
                  Pack::CensusRow.new(name: "tree/a.qfasl", text: false,
                                      counts: { 0o10 => 0, 0o11 => 0, 0o12 => 2, 0o14 => 0, 0o15 => 0, 0o177 => 1 })],
                 census
  end

  def test_census_report_sums_text_files_and_lists_ambiguous_bytes
    items = [file("sys/a.lisp", "\x08\n"), file("sys/b.text", "\n\n"), file("sys/c.QFASL", "\x08\r")]
    report = Pack.census_report(Pack.census(build(items).entries))
    assert_includes report, "text files: 2"
    assert_includes report, "tree/a.lisp\ttext\t1\t0\t1\t0\t0\t0\n"
    assert_includes report, "tree/c.QFASL\tbinary\t1\t0\t0\t0\t1\t0\n"
    assert_match(/^total text\t1\t0\t3\t0\t0\t0$/, report)
    assert_match(%r{^files holding 010, 015 or 177: tree/a\.lisp$}, report)
  end

  # A gzipped tar written in memory, as tools/fetch would leave the release.
  def archive(entries)
    tar = StringIO.new("".b)
    Gem::Package::TarWriter.new(tar) do |writer|
      entries.each do |path, body|
        if body
          writer.add_file_simple(path, 0o644, body.bytesize) { _1.write(body) }
        else
          writer.mkdir(path, 0o755)
        end
      end
    end
    gz = StringIO.new("".b)
    Zlib::GzipWriter.wrap(gz) { _1.write(tar.string) }
    gz.string
  end

  # The archive of one file whose header's type flag is replaced by type,
  # with the header checksum recomputed.
  def archive_with_type(type)
    tar = StringIO.new("".b)
    Gem::Package::TarWriter.new(tar) { |w| w.add_file_simple("sys/a", 0o644, 1) { _1.write("a") } }
    header = tar.string.byteslice(0, 512).b
    header[156] = type
    header[148, 8] = " " * 8
    header[148, 8] = format("%06o\0 ", header.sum(0))
    gz = StringIO.new("".b)
    Zlib::GzipWriter.wrap(gz) { _1.write(header + tar.string.byteslice(512..)) }
    gz.string
  end

  def test_archive_items_refuse_tar_extension_headers
    %w[L K x g].each do |type|
      archive = LM::SourceArchive.new(name: "t.tar.gz", sha256: "0", bytes: archive_with_type(type))
      error = assert_raises(LM::SourceArchive::ArchiveError, type) { archive.items }
      assert_match(/extension header/, error.message)
    end
  end

  def test_archive_items_list_every_member_in_order
    bytes = archive([["sys/a.lisp", "abc"], ["sys/dir", nil], ["sys/dir/b", ""]])
    items = LM::SourceArchive.new(name: "t.tar.gz", sha256: "0", bytes:).items
    assert_equal [["sys/a.lisp", :file, "abc"], ["sys/dir", :other, nil], ["sys/dir/b", :file, ""]],
                 items.map { [_1.path, _1.type, _1.bytes] }
    assert(items.all? { _1.mtime.is_a?(Integer) })
  end

  # System 304's shape: two directories of one archive, one of them two
  # components deep, each served at its own path (docs/worlds.md 3.4).
  def test_build_serves_each_tree_directory_at_its_path
    tree = Pack.parse_tree([{ directory: "sys/", served_at: "sys/" }, { directory: "ams/site/", served_at: "ams/site/" }])
    bytes = archive([["sys/sys/qcom.lisp", "q"], ["sys/site/", nil], ["sys/site/hsttbl.lisp", "mit"],
                     ["ams/site/", nil], ["ams/site/hsttbl.lisp", "ams"], ["ams/other.lisp", "o"]])
    result = build(LM::SourceArchive.new(name: "t.tar.gz", sha256: "0", bytes:).items, tree:)
    assert_equal({ "ams/site/hsttbl.lisp" => "ams", "sys/site/hsttbl.lisp" => "mit", "sys/sys/qcom.lisp" => "q" },
                 result.entries.to_h { [_1.name, _1.bytes] })
    assert_equal({ "sys/site/" => :not_regular, "ams/site/" => :not_regular, "ams/other.lisp" => :outside_tree },
                 result.dropped.to_h { [_1.path, _1.reason] })
  end

  def test_build_serves_a_directory_at_another_path
    tree = Pack.parse_tree([{ directory: "src/lisp/", served_at: "uploads/" }])
    assert_equal ["uploads/x"], build([file("src/lisp/x"), file("src/y")], tree:).entries.map(&:name)
  end

  def test_parse_tree_refuses_each_bad_tree
    entry = ->(directory, served_at) { { directory:, served_at: } }
    {
      /not a non-empty list/ => [nil, [], {}],
      /is not \{directory, served_at\}/ => [[{ directory: "sys/" }], [entry.("sys/", "tree/").merge(extra: 1)],
                                            [entry.("sys/", 3)]],
      /is not a relative directory ending in/ => [
        [entry.("/sys/", "tree/")], [entry.("sys/", "/tree/")], [entry.("sys", "tree/")], [entry.("sys/", "tree")],
        [entry.("../sys/", "tree/")], [entry.("sys/../", "tree/")], [entry.("sys/", "./tree/")],
        [entry.("sys//", "tree/")], [entry.("sys/", "a b/")]
      ],
      /has a reserved first component/ => [[entry.("sys/", "upload/")], [entry.("sys/", "Download/")],
                                          [entry.("sys/", "USER/site/")]],
      /overlap/ => [[entry.("sys/", "sys/"), entry.("ams/site/", "SYS/site/")], [entry.("sys/", "a/"), entry.("ams/", "a/")],
                    [entry.("sys/", "a/"), entry.("sys/site/", "b/")]]
    }.each do |message, cases|
      cases.each do |fields|
        error = assert_raises(Pack::PackError, fields.inspect) { Pack.parse_tree(fields) }
        assert_match message, error.message, fields.inspect
      end
    end
  end

  def test_reserved_first_components_ignore_case_and_need_the_whole_component
    assert(%w[upload/x Download/x USER/lispm.init user].all? { Pack.reserved?(_1) })
    refute(%w[uploads/x tree/user/x users downloadx/y].any? { Pack.reserved?(_1) })
  end
end
