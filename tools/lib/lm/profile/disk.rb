# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../profile"
require_relative "disk_band"

module LM
  module Profile
    # The disk table: block size, pack geometry, the disk label and its
    # partition table, and the words of a band's header block, read from the
    # release's disk tools (docs/source-map.md):
    #
    # * block: words per disk block, PAGE-SIZE in sys/cold/qcom.lisp.
    # * word_encoding: how the disk tools address a label word in a request
    #   buffer: GET-DISK-FIXNUM joins halfwords 2w (low) and 2w+1 (high),
    #   GET-DISK-STRING reads characters from byte 4w. The order of the
    #   characters within a word is derived from the label check below.
    # * geometry: each pack type of PACK-TYPES (sys/io/dledit.lisp).
    # * label: the blocks READ-DISK-LABEL reads the label from, the check
    #   word WRITE-DISK-LABEL demands and the halfwords READ-DISK-LABEL
    #   tests, the label words the boot PROM sees, and the label fields:
    #   each word LE-INITIALIZE-LABEL writes, with the name the label
    #   editor's printer (PRINT-DISK-LABEL-FROM-RQB) shows it under.
    # * partition_table: where the descriptors start and the fields of one,
    #   from the printer, checked against the initializer.
    # * band: the block of a band DESCRIBE-PARTITION reads (sys/io/disk.lisp),
    #   the system-communication words it reads there (indexes from
    #   SYSTEM-COMMUNICATION-AREA-QS in qcom), the band formats it tests, and
    #   the page-number rule of SYS-COM-PAGE-NUMBER.
    #
    # field names (the "field" keys) are this table's reading of what a
    # word holds; the release's own names are kept alongside.
    module Disk
      CONSTANTS = "sys/cold/qcom.lisp"
      DISK = "sys/io/disk.lisp"
      EDITOR = "sys/io/dledit.lisp"
      # The release files extract reads, each with its reader options.
      SOURCES = { CONSTANTS => {}, DISK => {}, EDITOR => {}, **DiskBand::SOURCES }.freeze
      ORDER = %w[block word_encoding geometry label partition_table band].freeze

      # What a label field holds, by the name the label editor shows it
      # under. The check word, the version and the blocks per cylinder have
      # no editor name and are recognized by their role (field_name).
      EDITOR_FIELDS = {
        "N-CYLINDERS" => "cylinders", "N-HEADS" => "heads", "N-BLOCKS-PER-TRACK" => "blocks_per_track",
        "CURRENT-MICROLOAD" => "current_microload", "CURRENT-BAND" => "current_band",
        "DRIVE-NAME" => "drive_name", "PACK-NAME" => "pack_name", "COMMENT" => "comment",
        "N-PARTITIONS" => "partition_count", "WORDS-PER-PART" => "words_per_partition"
      }.freeze
      # What a partition descriptor field holds, by its editor name.
      PARTITION_FIELDS = { "PARTITION-NAME" => "name", "PARTITION-START" => "start", "PARTITION-SIZE" => "size",
                           "PARTITION-COMMENT" => "comment" }.freeze
      READERS = %w[GET-DISK-FIXNUM GET-DISK-STRING].freeze
      WRITERS = %w[PUT-DISK-FIXNUM PUT-DISK-STRING].freeze
      KINDS = { "GET-DISK-FIXNUM" => "fixnum", "GET-DISK-STRING" => "string",
                "PUT-DISK-FIXNUM" => "fixnum", "PUT-DISK-STRING" => "string" }.freeze
      # The variables the partition loops step through the descriptors.
      ENTRY = "LOC"
      STRIDE = "WORDS-PER-PART"
      # Bounds a hostile source must not exceed.
      LABEL_WORDS = (0..0o7777)
      MAX_GEOMETRY = 1 << 16
      # A page-number mask within a 32-bit word, the n of a (1- n) giving one,
      # and the largest right shift of a word.
      MASKS = (0..((1 << 32) - 1))
      MASK_BOUNDS = (1..(1 << 32))
      MAX_SHIFT = 31
      BYTE_ORDER_CONFIRM = "E11: the release disk image's word 0 reads as the check word with " \
                           "the first character in the low byte"

      module_function

      # The table's sections, in a fixed order, from the read files.
      def extract(*files)
        by_path = files.to_h { [_1.path, _1] }
        file = ->(path) { by_path.fetch(path) { raise ExtractError, "#{path} was not read" } }
        constants, disk, editor = file[CONSTANTS], file[DISK], file[EDITOR]
        microcode = DiskBand::SOURCES.keys.map { file[_1] }
        halfwords = halfwords(disk)
        label = label(disk, editor, halfwords: halfwords.fetch("halfwords_per_word"))
        encoding = { **halfwords, **characters_per_word(disk), "character_order" => character_order(label) }
        # In ORDER.
        { "block" => block(constants), "word_encoding" => encoding, "geometry" => geometry(editor), "label" => label,
          "partition_table" => partition_table(editor, label:), "band" => band(disk, constants, microcode) }
      end

      def block(file)
        call = Profile.single_call(file, heads: ["DEFCONST"], name: "PAGE-SIZE", top_level: true)
        { "words" => Profile.expect_integer(call.items[2], file:, list: "PAGE-SIZE"), "citation" => file.cite(call) }
      end

      # GET-DISK-FIXNUM is (DPB high-halfword ppss low-halfword) over the
      # halfword buffer, the low one at n*w and the high one at n*w+1.
      def halfwords(file)
        fixnum = defun(file, "GET-DISK-FIXNUM")
        halfwords, spec = case fixnum.items.last
                          in LispReader::List[items: [LispReader::Sym[name: "DPB"],
                                                      LispReader::List[items: [LispReader::Sym[name: "AREF"], _,
                                                                               LispReader::List[items: [LispReader::Sym[name: "1+"], high]]]],
                                                      LispReader::Int[value: spec],
                                                      LispReader::List[items: [LispReader::Sym[name: "AREF"], _, low]]]]
                            [halfword_scale(high, low, file:), spec]
                          else raise ExtractError, "#{file.path}:#{fixnum.line}: GET-DISK-FIXNUM is not (DPB high ppss low)"
                          end
        placed = Profile.byte_spec(spec)
        { "halfwords_per_word" => halfwords, "high_halfword" => { "position" => placed.position, "size" => placed.size },
          "halfword_citation" => file.cite(fixnum) }
      end

      def halfword_scale(high, low, file:)
        scales = [high, low].map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "*"], LispReader::Int[value: scale], LispReader::Sym]] then scale
          else raise ExtractError, "#{file.path}:#{node.line}: GET-DISK-FIXNUM halfword index is not (* n word)"
          end
        end
        raise ExtractError, "#{file.path}: GET-DISK-FIXNUM halfword indexes differ" unless scales.uniq.size == 1

        scales.first
      end

      def characters_per_word(file)
        string = defun(file, "GET-DISK-STRING")
        scales = nodes(string).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "*"], LispReader::Int[value: scale],
                                      LispReader::Sym[name: "WORD-ADDRESS"]]] then scale
          else nil
          end
        end
        raise ExtractError, "#{file.path}:#{string.line}: GET-DISK-STRING byte indexes differ" unless scales.uniq.size == 1

        { "characters_per_word" => scales.first, "character_citation" => file.cite(string) }
      end

      # READ-DISK-LABEL tests the label's first halfwords against numbers
      # built from characters; they spell the check word when each
      # halfword's low byte comes first.
      def character_order(label)
        checks = label.fetch("read_checks")
        text = checks.select { _1.key?("high") }.sort_by { _1.fetch("halfword") }
                     .flat_map { _1.values_at("low", "high") }.join
        status = text == label.dig("check", "value") ? "derived" : "unverified"
        { "status" => status, "value" => "low_byte_first",
          "rule" => "the characters of READ-DISK-LABEL's halfword tests, low byte first, spell the check word",
          "derived_from" => [label.fetch("check").slice("value", "citation"), *checks.map { _1.slice("halfword", "citation") }],
          "confirm" => BYTE_ORDER_CONFIRM }
      end

      # PACK-TYPES is a quoted list of (name cylinders heads blocks-per-track
      # partitions); the label initializer writes heads * blocks-per-track as
      # the blocks per cylinder.
      def geometry(file)
        call = Profile.single_call(file, heads: ["DEFVAR"], name: "PACK-TYPES", top_level: true)
        list = case call.items[2]
               in LispReader::Prefixed[kind: :quote, form: LispReader::List[tail: nil] => list] then list
               else raise ExtractError, "#{file.path}:#{call.line}: PACK-TYPES is not a quoted list"
               end
        entries = list.items.map { pack_type(_1, file:) }
        { "list" => "PACK-TYPES", "citation" => file.cite(call), "entries" => entries }
      end

      def pack_type(node, file:)
        name, *numbers = case node
                         in LispReader::List[items: [LispReader::Sym => name, LispReader::Int => c, LispReader::Int => h,
                                                     LispReader::Int => b, LispReader::List], tail: nil]
                           [name.name, c.value, h.value, b.value]
                         else raise ExtractError, "#{file.path}:#{node.line}: PACK-TYPES entry is not (name c h b parts)"
                         end
        unless numbers.all? { (1..MAX_GEOMETRY).cover?(_1) }
          raise ExtractError, "#{file.path}:#{node.line}: #{name}: geometry outside 1..#{MAX_GEOMETRY}"
        end

        cylinders, heads, blocks = numbers
        { "name" => name, "cylinders" => cylinders, "heads" => heads, "blocks_per_track" => blocks,
          "blocks_per_cylinder" => heads * blocks, "blocks" => cylinders * heads * blocks,
          "rule" => "blocks_per_cylinder = heads * blocks_per_track (LE-INITIALIZE-LABEL); " \
                    "blocks = cylinders * blocks_per_cylinder",
          "citation" => file.cite(node) }
      end

      def label(disk, editor, halfwords:)
        written = label_writes(editor).reject { _1.fetch("word").nil? }
        read = label_reads(editor).reject { _1.fetch("word").nil? }
        words = written.map { _1.fetch("word") }
        raise ExtractError, "#{editor.path}: LE-INITIALIZE-LABEL writes a word twice" unless words.uniq.size == words.size
        unless read.map { _1.fetch("word") }.uniq.sort == words.sort
          raise ExtractError, "#{editor.path}: PRINT-DISK-LABEL-FROM-RQB reads other words than are written"
        end

        check, checks = check_word(disk), read_checks(disk)
        fields = written.map { label_field(_1, read:) }
        roles = { check: check.fetch("word"), version: version_word(checks, halfwords:, file: disk),
                  product: product_of(written, fields, %w[heads blocks_per_track]) }
        named = fields.zip(written).map { |field, write| { "field" => field_name(field, write, roles:, file: editor), **field } }
        names = named.map { _1.fetch("field") }
        raise ExtractError, "#{editor.path}: two label fields mean #{names.tally.select { _2 > 1 }.keys.join(", ")}" unless names.uniq.size == names.size

        { **label_location(disk), "prom_words" => prom_words(editor), "check" => check,
          "read_checks" => checks, "fields" => named }
      end

      # What a label word holds: the check word and the version by the words
      # WRITE-DISK-LABEL and READ-DISK-LABEL test, the blocks per cylinder
      # as the word the initializer writes heads * blocks per track to, and
      # the rest by editor name.
      def field_name(field, write, roles:, file:)
        word = field.fetch("word")
        return "check" if word == roles.fetch(:check)
        return "version" if word == roles.fetch(:version)
        return "blocks_per_cylinder" if roles.fetch(:product)&.then { same_form?(_1, write.fetch("value")) }

        EDITOR_FIELDS.fetch(field["editor_name"]) do
          raise ExtractError, "#{file.path}:#{write.dig("citation", "line")}: label word #{word} has no known meaning"
        end
      end

      # The label word whose low halfword READ-DISK-LABEL tests against a
      # number: the version.
      def version_word(checks, halfwords:, file:)
        numbers = checks.reject { _1.key?("high") }
        unless numbers.size == 1 && (numbers.first.fetch("halfword") % halfwords).zero?
          raise ExtractError, "#{file.path}: READ-DISK-LABEL does not test one low halfword against a number"
        end

        numbers.first.fetch("halfword") / halfwords
      end

      # The form (* a b), a and b the values written to the named fields.
      def product_of(written, fields, names)
        values = names.map do |name|
          index = fields.index { EDITOR_FIELDS[_1["editor_name"]] == name }
          index && written[index].fetch("value")
        end
        return nil if values.any?(&:nil?)

        LispReader::List.new(items: [LispReader::Sym.new(package: nil, name: "*", line: 0), *values], tail: nil, line: 0)
      end

      # Whether two forms are the same apart from their line numbers.
      def same_form?(one, other) = unlined(one) == unlined(other)

      def unlined(node)
        case node
        in LispReader::List then [node.items.map { unlined(_1) }, node.tail && unlined(node.tail)]
        in LispReader::Prefixed then [node.kind, unlined(node.form)]
        else node.respond_to?(:line) ? node.with(line: 0) : node
        end
      end

      # The blocks READ-DISK-LABEL reads, in order: block i holds label words
      # from i * block words.
      def label_location(file)
        pages = Profile.single_call(file, heads: ["DEFCONST"], name: "DISK-LABEL-RQB-PAGES", top_level: true)
        reader = defun(file, "READ-DISK-LABEL")
        blocks = nodes(reader).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "DISK-READ"], _, _, LispReader::Int[value: block]]] then block
          else nil
          end
        end
        count = Profile.expect_integer(pages.items[2], file:, list: "DISK-LABEL-RQB-PAGES")
        raise ExtractError, "#{file.path}:#{reader.line}: READ-DISK-LABEL reads #{blocks.size} blocks, not #{count}" unless blocks.size == count

        { "blocks" => blocks, "blocks_citation" => file.cite(reader), "pages" => count, "pages_citation" => file.cite(pages) }
      end

      # SET-CURRENT-BAND refuses a microload whose descriptor index passes
      # (- words 3): the boot PROM reads only the label's first block.
      def prom_words(file)
        test = nodes(defun(file, "SET-CURRENT-BAND")).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: ">"], LispReader::Sym[name: "LABEL-INDEX"],
                                      LispReader::List[items: [LispReader::Sym[name: "-"], LispReader::Int[value: words],
                                                               LispReader::Int[value: 3]]]]]
            { "words" => words, "citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}: SET-CURRENT-BAND has #{test.size} label index bounds, expected 1" unless test.size == 1

        test.first
      end

      # WRITE-DISK-LABEL refuses a label whose first characters are not the
      # check word: (STRING-EQUAL (GET-DISK-STRING RQB word n) "text").
      def check_word(file)
        writer = defun(file, "WRITE-DISK-LABEL")
        found = nodes(writer).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "STRING-EQUAL"],
                                      LispReader::List[items: [LispReader::Sym[name: "GET-DISK-STRING"], _,
                                                               LispReader::Int[value: word], LispReader::Int[value: size]]],
                                      LispReader::Str[value:]]]
            { "word" => word, "characters" => size, "value" => value, "citation" => file.cite(node) }
          else nil
          end
        end
        unless found.size == 1 && found.first.fetch("value").match?(/\A[A-Z]{1,4}\z/)
          raise ExtractError, "#{file.path}:#{writer.line}: WRITE-DISK-LABEL has no single check word of 1-4 letters"
        end

        found.first
      end

      # READ-DISK-LABEL's (= (AREF BFR halfword) value) tests, where value
      # is n or (+ (LSH #/high 8) #/low).
      def read_checks(file)
        reader = defun(file, "READ-DISK-LABEL")
        nodes(reader).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "="],
                                      LispReader::List[items: [LispReader::Sym[name: "AREF"], _, LispReader::Int[value: halfword]]],
                                      test]]
            { "halfword" => halfword, **halfword_value(test, file:), "citation" => file.cite(node) }
          else nil
          end
        end
      end

      def halfword_value(node, file:)
        case node
        in LispReader::Int[value:] then { "value" => value }
        in LispReader::List[items: [LispReader::Sym[name: "+"],
                                    LispReader::List[items: [LispReader::Sym[name: "LSH"], LispReader::Char[char: high],
                                                             LispReader::Int[value: 8]]],
                                    LispReader::Char[char: low]]]
          { "value" => (high.ord << 8) | low.ord, "high" => high, "low" => low }
        else raise ExtractError, "#{file.path}:#{node.line}: unexpected label halfword test"
        end
      end

      # One label field: what the initializer writes and the printer's name
      # for it. A printer read of another kind or size marks it unverified.
      def label_field(write, read:)
        word = write.fetch("word")
        named = read.select { _1.fetch("word") == word }
        field = { "word" => word, **write.slice("kind", "characters", "written") }
        editor_name = named.filter_map { _1["editor_name"] }.first
        field["editor_name"] = editor_name if editor_name
        conflicts = named.reject { _1.slice("kind", "characters") == write.slice("kind", "characters") }
        unless conflicts.empty?
          field.merge!("status" => "unverified", "conflicts_with" => conflicts.map { { "line" => _1.dig("citation", "line") } },
                       "confirm" => "E11: read the field from the release disk's label")
        end
        field.merge("citation" => write.fetch("citation"))
      end

      def partition_table(file, label:)
        printer = defun(file, "PRINT-DISK-LABEL-FROM-RQB")
        first = nodes(printer).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: ENTRY], LispReader::Int[value: first],
                                      LispReader::List[items: [LispReader::Sym[name: "+"], LispReader::Sym[name: ENTRY],
                                                               LispReader::Sym[name: STRIDE]]]]]
            { "word" => first, "citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}:#{printer.line}: #{first.size} descriptor loops, expected 1" unless first.size == 1

        start = first.first
        last = label.fetch("fields").map { _1.fetch("word") }.max
        raise ExtractError, "#{file.path}: descriptors start at #{start["word"]}, inside the label fields" if start.fetch("word") <= last

        { "first_word" => start, "count_field" => "partition_count", "stride_field" => "words_per_partition",
          "fields" => partition_fields(file) }
      end

      # The descriptor fields the printer names, checked against the words
      # the initializer writes for each partition.
      def partition_fields(file)
        read = label_reads(file).select { _1.key?("offset") && !_1.key?("next_entry") && _1.key?("editor_name") }
        written = label_writes(file).filter_map { _1["offset"] }.uniq.sort
        offsets = read.map { _1.fetch("offset") }
        names = read.map { _1.fetch("editor_name") }
        unless offsets.uniq.size == offsets.size && names.sort == PARTITION_FIELDS.keys.sort && written == offsets.sort
          raise ExtractError, "#{file.path}: descriptor fields #{names} at offsets #{offsets} (written #{written}), " \
                              "expected #{PARTITION_FIELDS.keys} at distinct offsets"
        end

        partial = read.find { _1.key?("to_end") && _1.dig("to_end", "from_offset") != _1.fetch("offset") }
        raise ExtractError, "#{file.path}:#{partial.dig("citation", "line")}: string does not run from its own word" if partial

        read.sort_by { _1.fetch("offset") }.map do |entry|
          { "field" => PARTITION_FIELDS.fetch(entry.fetch("editor_name")), **entry.slice("offset", "kind", "characters", "to_end"),
            "editor_name" => entry.fetch("editor_name"), "citation" => entry.fetch("citation") }
        end
      end

      # Every PUT-DISK-* call in LE-INITIALIZE-LABEL: (PUT-DISK-FIXNUM RQB
      # value address) or (PUT-DISK-STRING RQB string address characters).
      # An integer address is a label word; a descriptor address an offset.
      def label_writes(file)
        nodes(defun(file, "LE-INITIALIZE-LABEL")).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "PUT-DISK-FIXNUM"], _, value, address]]
            { **address(address, file:), "kind" => "fixnum", **written(value), "value" => value, "citation" => file.cite(node) }
          in LispReader::List[items: [LispReader::Sym[name: "PUT-DISK-STRING"], _, value, address, LispReader::Int[value: size]]]
            { **address(address, file:), "kind" => "string", "characters" => size, "value" => value, "citation" => file.cite(node) }
          in LispReader::List[items: [LispReader::Sym[name: head], *]] if WRITERS.include?(head)
            raise ExtractError, "#{file.path}:#{node.line}: unexpected #{head} form"
          else nil
          end
        end
      end

      def written(value) = value.is_a?(LispReader::Int) ? { "written" => value.value } : {}

      # Every GET-DISK-* read in PRINT-DISK-LABEL-FROM-RQB, named when it is
      # the value (or the value of a SETQ) shown by (LE-OUT 'name value ...).
      def label_reads(file)
        printer = defun(file, "PRINT-DISK-LABEL-FROM-RQB")
        names = nodes(printer).each_with_object({}.compare_by_identity) do |node, out|
          next unless node in LispReader::List[items: [LispReader::Sym[name: "LE-OUT"],
                                                       LispReader::Prefixed[kind: :quote, form: LispReader::Sym[name:]], value, *]]

          value = value.items[2] if value in LispReader::List[items: [LispReader::Sym[name: "SETQ"], _, _]]
          out[value] = name
        end
        nodes(printer).filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: head], _, address, *rest]] if READERS.include?(head)
            { **address(address, file:), "kind" => KINDS.fetch(head), **read_size(rest, file:, node:),
              **(names.key?(node) ? { "editor_name" => names[node] } : {}), "citation" => file.cite(node) }
          else nil
          end
        end
      end

      # A label word: an integer, or LOC, (1+ LOC) or (+ LOC n) within a
      # descriptor, or (+ LOC n WORDS-PER-PART) within the next one.
      def address(node, file:)
        case node
        in LispReader::Int[value: LABEL_WORDS => word] then { "word" => word }
        in LispReader::Sym[name: ENTRY] then { "word" => nil, "offset" => 0 }
        in LispReader::List[items: [LispReader::Sym[name: "1+"], LispReader::Sym[name: ENTRY]]] then { "word" => nil, "offset" => 1 }
        in LispReader::List[items: [LispReader::Sym[name: "+"], LispReader::Sym[name: ENTRY], LispReader::Int[value: LABEL_WORDS => offset]]]
          { "word" => nil, "offset" => offset }
        in LispReader::List[items: [LispReader::Sym[name: "+"], LispReader::Sym[name: ENTRY],
                                    LispReader::Int[value: LABEL_WORDS => offset], LispReader::Sym[name: STRIDE]]]
          { "word" => nil, "offset" => offset, "next_entry" => true }
        else raise ExtractError, "#{file.path}:#{node.line}: unexpected label address"
        end
      end

      # The character count of a string read: an integer, or (* c (- STRIDE
      # n)), the rest of the descriptor from word n.
      def read_size(rest, file:, node:)
        case rest
        in [] then {}
        in [LispReader::Int[value: size]] then { "characters" => size }
        in [LispReader::List[items: [LispReader::Sym[name: "*"], LispReader::Int[value: per_word],
                                     LispReader::List[items: [LispReader::Sym[name: "-"], LispReader::Sym[name: STRIDE],
                                                              LispReader::Int[value: from]]]]]]
          { "characters" => nil, "to_end" => { "from_offset" => from, "characters_per_word" => per_word } }
        else raise ExtractError, "#{file.path}:#{node.line}: unexpected string length"
        end
      end

      # The header DESCRIBE-PARTITION reads, then the layout of the band's
      # data that DISK-RESTORE reads it by (DiskBand).
      def band(disk, constants, microcode)
        com = Profile.enumeration(constants, "SYSTEM-COMMUNICATION-AREA-QS")
        index = com.fetch("entries").to_h { [_1.fetch("name"), _1] }
        describe = defun(disk, "DESCRIBE-PARTITION")
        all = nodes(describe)
        formats = band_formats(all, file: disk)
        { "header_block" => header_block(all, file: disk, describe:), "words" => band_words(all, file: disk, index:),
          "formats" => formats, "page_number" => page_number(disk, constants),
          "valid_size_floor" => valid_size_floor(all, file: disk),
          **DiskBand.extract(constants, *microcode, com: index, formats:) }
      end

      # The one (DISK-READ RQB UNIT (1+ PART-BASE)): the block of the band
      # holding the system-communication words.
      def header_block(all, file:, describe:)
        reads = all.select { _1 in LispReader::List[items: [LispReader::Sym[name: "DISK-READ"], *]] }
        case reads
        in [LispReader::List[items: [_, _, _, LispReader::List[items: [LispReader::Sym[name: "1+"],
                                                                         LispReader::Sym[name: "PART-BASE"]]]]] => read]
          { "block" => 1, "citation" => file.cite(read) }
        else raise ExtractError, "#{file.path}:#{describe.line}: DESCRIBE-PARTITION does not read one block (1+ PART-BASE)"
        end
      end

      # The system-communication words DESCRIBE-PARTITION reads from the
      # header block: (AREF BUF (* 2 name)) reads the word's low halfword,
      # (SYS-COM-PAGE-NUMBER BUF name) its page number.
      def band_words(all, file:, index:)
        reads = all.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "AREF"], _,
                                      LispReader::List[items: [LispReader::Sym[name: "*"], LispReader::Int[value: 2],
                                                               LispReader::Sym[name:]]]]]
            [name, "low_halfword", node]
          in LispReader::List[items: [LispReader::Sym[name: "SYS-COM-PAGE-NUMBER"], _, LispReader::Sym[name:]]]
            [name, "page_number", node]
          else nil
          end
        end
        reads = reads.uniq { _1.take(2) }
        twice = reads.map(&:first).tally.find { _2 > 1 }
        raise ExtractError, "#{file.path}: #{twice.first} is read both as a halfword and as a page number" if twice

        reads.map do |name, read, node|
          entry = index.fetch(name) { raise ExtractError, "#{file.path}:#{node.line}: #{name} is not a system-communication word" }
          { "name" => name, "word" => entry.fetch("code"), "read" => read, "citation" => file.cite(node),
            "word_citation" => entry.fetch("citation") }
        end
      end

      # (SETQ flag (= value (AREF BUF (* 2 %SYS-COM-BAND-FORMAT)))).
      def band_formats(all, file:)
        all.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: "SETQ"], LispReader::Sym[name: flag],
                                      LispReader::List[items: [LispReader::Sym[name: "="], LispReader::Int[value:],
                                                               LispReader::List[items: [LispReader::Sym[name: "AREF"], _,
                                                                                        LispReader::List[items: [LispReader::Sym[name: "*"], LispReader::Int[value: 2], LispReader::Sym[name: "%SYS-COM-BAND-FORMAT"]]]]]]]]]
            { "value" => value, "flag" => flag, "citation" => file.cite(node) }
          else nil
          end
        end.tap { raise ExtractError, "#{file.path}: DESCRIBE-PARTITION tests no band format" if _1.empty? }
      end

      # SYS-COM-PAGE-NUMBER: (LSH (LOGAND (SELECT-PROCESSOR (:CADR mask) ...)
      # word) (- field)): the word masked for the CADR, shifted right by the
      # value of the byte specifier field (qcom's Q-FIELD-VALUES).
      def page_number(file, constants)
        form = defun(file, "SYS-COM-PAGE-NUMBER")
        mask, field = case form.items.last
                      in LispReader::List[items: [LispReader::Sym[name: "LSH"],
                                                  LispReader::List[items: [LispReader::Sym[name: "LOGAND"],
                                                                           LispReader::List[items: [LispReader::Sym[name: "SELECT-PROCESSOR"], *clauses]], _]],
                                                  LispReader::List[items: [LispReader::Sym[name: "-"], LispReader::Sym[name: field]]]]]
                        [cadr_mask(clauses, file:, form:), field]
                      else raise ExtractError, "#{file.path}:#{form.line}: SYS-COM-PAGE-NUMBER is not (LSH (LOGAND mask word) (- field))"
                      end
        spec = Profile.alternating(constants, "Q-FIELD-VALUES").fetch("entries").find { _1.fetch("name") == field }
        raise ExtractError, "#{constants.path}: #{field} is not in Q-FIELD-VALUES" unless spec
        unless (0..MAX_SHIFT).cover?(spec.fetch("value")) && MASKS.cover?(mask)
          raise ExtractError, "#{file.path}:#{form.line}: page-number shift or mask is outside a 32-bit word"
        end

        { "mask" => mask, "shift_field" => field, "shift" => spec.fetch("value"), "citation" => file.cite(form),
          "shift_citation" => spec.fetch("citation") }
      end

      # The CADR clause's mask: an integer or (1- integer).
      def cadr_mask(clauses, file:, form:)
        clause = clauses.find { _1 in LispReader::List[items: [LispReader::Sym[name: "CADR"], _]] }
        case clause&.items&.last
        in LispReader::Int[value:] then value
        in LispReader::List[items: [LispReader::Sym[name: "1-"], LispReader::Int[value: MASK_BOUNDS => value]]] then value - 1
        else raise ExtractError, "#{file.path}:#{form.line}: SYS-COM-PAGE-NUMBER has no CADR mask"
        end
      end

      # (> VALID-SIZE n): a band's valid size at most n is taken as unset.
      def valid_size_floor(all, file:)
        found = all.filter_map do |node|
          case node
          in LispReader::List[items: [LispReader::Sym[name: ">"], LispReader::Sym[name: "VALID-SIZE"], LispReader::Int[value:]]]
            { "value" => value, "citation" => file.cite(node) }
          else nil
          end
        end
        raise ExtractError, "#{file.path}: #{found.size} valid-size bounds, expected 1" unless found.size == 1

        found.first
      end

      def defun(file, name) = Profile.single_call(file, heads: ["DEFUN"], name:, top_level: true)

      # Every node of form, outermost first.
      def nodes(form) = [].tap { |out| Profile.each_node(form) { |node, _| out << node } }

      private_class_method :block, :halfwords, :halfword_scale, :characters_per_word, :character_order,
                           :geometry, :pack_type, :label, :field_name, :version_word, :product_of, :same_form?,
                           :unlined, :label_location, :prom_words, :check_word, :read_checks, :halfword_value,
                           :label_field, :partition_table, :partition_fields, :label_writes, :written, :label_reads,
                           :address, :read_size, :band, :header_block, :band_words, :band_formats, :page_number,
                           :cadr_mask, :valid_size_floor, :defun, :nodes
    end
  end
end
