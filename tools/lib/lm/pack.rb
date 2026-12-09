# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require_relative "error"

module LM
  # The release pack: the pinned release tree's files as one file the
  # Chaosnet peer serves read-only at the root (docs/chaosnet-peer.md
  # section 6.2, docs/worlds.md 3.4; the binary layout is in
  # include/lm/pack.h, whose reader is src/peer/pack.c). An entry's name is
  # the guest's whole path without its leading /: the world's tree says
  # where each archive directory is served, so sys/file/fs.lisp becomes
  # tree/file/fs.lisp for System 100. The builder reads only the archive's
  # member list and bytes and the tree, and its output depends on nothing
  # else: entries are sorted, nothing records the time of the build.
  module Pack
    class PackError < Error; end

    MAGIC = "LMPK"
    VERSION = 3
    # Name offset and length, time, data offset and length, flags, 32 zero bits.
    ENTRY_LAYOUT = "VVQ<VVVV"
    # The one flag: the data starts with the QFASL check words 143150 and
    # 71660, low byte first (section 5.4).
    FLAG_QFASL = 1
    QFASL_CHECK = [0o143150, 0o71660].pack("v2").freeze
    # First components no name may have, ASCII case ignored: the peer's
    # mounts and the LOGIN home directory (section 6.1).
    RESERVED = %w[upload download user].freeze
    # Limits shared with the reader (include/lm/store.h, include/lm/pack.h).
    NAME_MAX = 255
    COMPONENTS_MAX = 8
    ENTRIES_MAX = 4096
    ENTRY_SIZE_MAX = 16 * 1024 * 1024
    PACK_SIZE_MAX = 64 * 1024 * 1024
    # 2100-01-01 GMT in seconds since 1970: times are kept in 1970-2099.
    MTIME_LIMIT = 4_102_444_800
    NAME_BYTES = (0o41..0o176)
    # A version suffix: the last component ends in a dot and decimal digits,
    # an older version kept as name.type.N. A UNIX pathname carries no
    # version, so the guest never asks for one (docs/worlds.md 3.4).
    VERSION_SUFFIX = /\.[0-9]+\z/
    FORBIDDEN_COMPONENTS = ["", ".", ".."].freeze

    # The bytes the census counts (section 5.5): the four formatting
    # characters the peer translates, and 015 and 177, which it passes.
    COUNTED = [0o10, 0o11, 0o12, 0o14, 0o15, 0o177].freeze
    # Of these, the shortlist the report names files for. 010 is common as
    # a graphic and as a backspace, so a translated 010 may misread a
    # graphic; 015 and 177 pass unchanged, so a host return or rubout would
    # reach the guest as a graphic. 011, 012 and 014 are left out because
    # they are everywhere as formatting.
    AMBIGUOUS = [0o10, 0o15, 0o177].freeze
    # File types counted as binary: compiled code, microcode, fonts,
    # drawings and the other types whose files hold NUL bytes in the
    # archive at this pin, picked by hand from its byte survey. Every other
    # file counts as text, and the census reports each file's counts either
    # way.
    BINARY_TYPES = %w[qfasl fasl qbin bin mcr kst drw idx 9rom points ncp exe].freeze

    # One entry of a world's tree (profiles/<world>/world.json): the archive
    # directory and the guest path it is served at, both relative and
    # ending in /.
    Tree = Data.define(:directory, :served_at)
    Entry = Data.define(:name, :mtime, :bytes)
    # A member the pack leaves out, and why: :outside_tree, :not_regular,
    # :versioned, :bad_name or :bad_mtime.
    Dropped = Data.define(:path, :reason)
    Built = Data.define(:bytes, :entries, :dropped)
    CensusRow = Data.define(:name, :text, :counts)

    module_function

    # The pack of the archive members items (LM::SourceArchive::Item),
    # served where tree (from parse_tree) puts them.
    def build(items, tree:)
      kept, dropped = items.map { classify(_1, tree) }.partition { _1.is_a?(Entry) }
      entries = kept.sort_by { sort_key(_1.name) }
      check_entries(entries)
      bytes = layout(entries)
      raise PackError, "pack is #{bytes.bytesize} bytes, over #{PACK_SIZE_MAX}" if bytes.bytesize > PACK_SIZE_MAX

      Built.new(bytes:, entries:, dropped:)
    end

    # The store's name rules (include/lm/store.h).
    def name_valid?(name) =
      name.bytesize.between?(1, NAME_MAX) && name.each_byte.all? { NAME_BYTES.cover?(_1) } &&
      components_valid?(name.split("/", -1))

    # The order of names in a pack: bytes, with ASCII letters as lower case.
    def sort_key(name) = name.downcase(:ascii)

    # Whether name's first component is reserved, ASCII case ignored.
    def reserved?(name) = RESERVED.include?(sort_key(name.split("/", 2).first.to_s))

    # The tree of a world record's "tree" field, a list of objects with a
    # directory and a served_at. Each is a relative path ending in / within
    # the name rules; no served_at has a reserved first component; no
    # directory lies in another and no served_at in another, ASCII case
    # ignored, so each archive file has at most one name and no two
    # directories are served at one path.
    def parse_tree(fields)
      raise PackError, "tree: not a non-empty list" unless fields.is_a?(Array) && !fields.empty?

      tree = fields.map { tree_entry(_1) }
      reserved = tree.find { reserved?(_1.served_at) }
      raise PackError, "tree: #{reserved.served_at} has a reserved first component" if reserved

      check_disjoint(tree.map(&:directory), &:itself)
      check_disjoint(tree.map(&:served_at)) { sort_key(_1) }
      tree
    end

    # Per entry, whether it is text and how often it holds each COUNTED byte.
    def census(entries) =
      entries.map do |entry|
        CensusRow.new(name: entry.name, text: text?(entry.name),
                      counts: COUNTED.to_h { [_1, entry.bytes.count(_1.chr)] })
      end

    # The census as a report: a summary, then one tab-separated row per file.
    def census_report(rows)
      text = rows.select(&:text)
      ambiguous = text.select { |row| AMBIGUOUS.any? { row.counts[_1].positive? } }
      totals = COUNTED.map { |byte| text.sum { _1.counts[byte] } }
      header = ["name", "kind", *COUNTED.map { format("%03o", _1) }].join("\t")
      [
        "# Character census of the release pack (docs/chaosnet-peer.md 5.5)",
        "text files: #{text.size}",
        "binary files: #{rows.size - text.size}",
        ["total text", *totals].join("\t"),
        "files holding 010, 015 or 177: #{ambiguous.map(&:name).join(" ")}",
        header,
        *rows.map { [_1.name, _1.text ? "text" : "binary", *_1.counts.values].join("\t") }
      ].join("\n") + "\n"
    end

    private_class_method def tree_entry(field)
      case field
      in { directory: String => directory, served_at: String => served_at, **nil }
        [directory, served_at].each do |path|
          raise PackError, "tree: #{path.inspect} is not a relative directory ending in /" unless directory?(path)
        end
        Tree.new(directory:, served_at:)
      else
        raise PackError, "tree: #{field.inspect} is not {directory, served_at}"
      end
    end

    private_class_method def directory?(path) = path.end_with?("/") && name_valid?(path.delete_suffix("/"))

    # Refuses paths of which one, under key, begins another (or equals it).
    private_class_method def check_disjoint(paths, &key)
      paths.combination(2).each do |a, b|
        ka, kb = key.call(a), key.call(b)
        raise PackError, "tree: #{a} and #{b} overlap" if ka.start_with?(kb) || kb.start_with?(ka)
      end
    end

    # The entry for item, or the reason it is dropped.
    private_class_method def classify(item, tree)
      served = tree.find { item.path.start_with?(_1.directory) }
      name = served && (served.served_at + item.path.delete_prefix(served.directory))
      reason = find_drop_reason(item, name)
      reason ? Dropped.new(path: item.path, reason:) : Entry.new(name:, mtime: item.mtime, bytes: item.bytes)
    end

    # Why item, served as name (nil outside the tree), is dropped, or nil when it is kept.
    private_class_method def find_drop_reason(item, name)
      if name.nil? then :outside_tree
      elsif item.type != :file then :not_regular
      elsif VERSION_SUFFIX.match?(name) then :versioned
      elsif !name_valid?(name) then :bad_name
      elsif !(0...MTIME_LIMIT).cover?(item.mtime) then :bad_mtime
      end
    end

    # Limits the reader enforces, and names it would find equal.
    private_class_method def check_entries(entries)
      raise PackError, "#{entries.size} entries, over #{ENTRIES_MAX}" if entries.size > ENTRIES_MAX

      large = entries.find { _1.bytes.bytesize > ENTRY_SIZE_MAX }
      raise PackError, "#{large.name} is over #{ENTRY_SIZE_MAX} bytes" if large

      equal = entries.each_cons(2).find { sort_key(_1.name) == sort_key(_2.name) }
      raise PackError, "#{equal.map(&:name).join(" and ")} are equal ignoring case" if equal
    end

    private_class_method def layout(entries)
      names = entries.map(&:name)
      data = entries.map(&:bytes)
      table = entries.zip(starts(names), starts(data)).map do |entry, name_at, data_at|
        [name_at, entry.name.bytesize, entry.mtime, data_at, entry.bytes.bytesize, flags(entry.bytes), 0]
          .pack(ENTRY_LAYOUT)
      end
      digests = data.map { Digest::SHA256.digest(_1) }
      header = [MAGIC, VERSION, entries.size, names.sum(&:bytesize), data.sum(&:bytesize)].pack("a4V4")
      [header, *table, *names, *digests, *data].map(&:b).join.b
    end

    private_class_method def flags(bytes) = bytes.b.start_with?(QFASL_CHECK) ? FLAG_QFASL : 0

    # Where each of strings starts when they are laid end to end from 0.
    private_class_method def starts(strings) =
      strings.each_with_object([0]) { |s, at| at << (at.last + s.bytesize) }.take(strings.size)

    private_class_method def components_valid?(parts) =
      parts.size <= COMPONENTS_MAX && parts.none? { FORBIDDEN_COMPONENTS.include?(_1) }

    private_class_method def text?(name) =
      !BINARY_TYPES.include?(File.extname(name).delete_prefix(".").downcase)
  end
end
