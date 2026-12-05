# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "digest"
require "stringio"
require "zlib"
require_relative "disk_label"
require_relative "microload"
require_relative "sources"

module LM
  # The microload fixtures of tests/fixtures/100/microload, built from the
  # pinned release (tests/fixtures/100/microload/README.md describes the
  # files):
  #
  #   promh.mcr      the boot PROM, sys/ubin/promh.mcr of sys-100-0.tar.gz,
  #                  byte for byte
  #   mcr1.imem      the 16,384 control-store words partition MCR1 of the
  #                  release disk loads, each a little-endian 64-bit value
  #   mcr1.dmem      the 2,048 dispatch-memory words it loads, each a
  #                  little-endian 32-bit value
  #   mcr1.sections  the partition's sections, one line each, in load order
  #
  # Every function here is pure: inputs are byte strings, outputs are the
  # files' bytes and their sources.lock entries.
  module MicroloadFixtures
    class FixtureError < Error; end

    DIR = "tests/fixtures/100/microload"
    ARCHIVE = "sys-100-0.tar.gz"
    PROM_MEMBER = "sys/ubin/promh.mcr"
    DISK = "disk-sys-100-0.img.gz"
    PARTITION = "MCR1"
    LICENSE = "AGPL-3.0-or-later"
    # Bound on the disk prefix decompressed to reach the partition: the
    # label is in the first blocks and MCR1 ends at block 165.
    MAX_DISK_PREFIX = 16 * 1024 * 1024

    # One file to commit: its name in DIR, bytes, and what it was cut from.
    Output = Data.define(:name, :bytes, :source, :input, :input_sha256, :role)

    module_function

    # The files, from the PROM member's bytes and the MCR1 partition's
    # bytes; partition_input says where the partition lies on the disk.
    def files(prom:, partition:, partition_input:)
      Microload.sections(Microload.file_words(prom)) # the PROM must parse
      sections = Microload.sections(Microload.partition_words(partition))
      prom_digest = Digest::SHA256.hexdigest(prom)
      disk_digest = Digest::SHA256.hexdigest(partition)
      mcr1 = ->(name, bytes, role) { Output.new(name:, bytes:, source: DISK, input: partition_input, input_sha256: disk_digest, role:) }
      [
        Output.new(name: "promh.mcr", bytes: prom.b, source: ARCHIVE, input: PROM_MEMBER, input_sha256: prom_digest,
                  role: "test fixture: the boot PROM image, the release file unchanged"),
        mcr1.call("mcr1.imem", Microload.control_store(sections).pack("Q<*"),
                  "test fixture: MCR1 control-store contents, 16384 words as little-endian 64-bit values"),
        mcr1.call("mcr1.dmem", Microload.dispatch_memory(sections).pack("V*"),
                  "test fixture: MCR1 dispatch-memory contents, 2048 words as little-endian 32-bit values"),
        mcr1.call("mcr1.sections", sections_text(sections), "test fixture: MCR1 section list, one line per section")
      ]
    end

    # The sources.lock fixture entries for files.
    def lock_entries(files) =
      files.map do |file|
        Sources::Fixture.new(path: "#{DIR}/#{file.name}", source: file.source, input: file.input,
                             input_sha256: file.input_sha256, sha256: Digest::SHA256.hexdigest(file.bytes),
                             size: file.bytes.bytesize, license: LICENSE, role: file.role)
      end

    # One line per section: "imem address A count N", "dmem ...", "amem ...",
    # or "main blocks N first_block B address P".
    def sections_text(sections) =
      sections.map do |section|
        case section
        in Microload::Section[kind:, address:, words:] then "#{kind} address #{address} count #{words.size}\n"
        in Microload::MainSection[blocks:, first_block:, address:]
          "main blocks #{blocks} first_block #{first_block} address #{address}\n"
        end
      end.join

    # The bytes of the partition named name of the gzip-compressed raw disk
    # image disk_gz, and a description of where they lie. table is the
    # disk table LM::Disk loads (profiles/100/strata/disk.dl).
    def partition(disk_gz, table:, name: PARTITION)
      layout = DiskLabel::Layout.new(table)
      label_end = (layout.blocks.max + 1) * layout.block_bytes
      label = DiskLabel.read(StringIO.new(gunzip_prefix(disk_gz, label_end)), size: label_end, table:)
      found = label.partitions.find { _1.name == name } or raise FixtureError, "the disk label has no partition #{name.inspect}"
      first = found.start * layout.block_bytes
      length = found.size * layout.block_bytes
      raise FixtureError, "partition #{name} ends past the #{MAX_DISK_PREFIX}-byte bound" if first + length > MAX_DISK_PREFIX

      bytes = gunzip_prefix(disk_gz, first + length).byteslice(first, length)
      raise FixtureError, "the disk image ends inside partition #{name}" unless bytes&.bytesize == length

      [bytes, "partition #{name}, blocks #{found.start}-#{found.start + found.size - 1}"]
    end

    # The first length bytes of the decompressed stream (fewer if it ends).
    private_class_method def gunzip_prefix(gz, length)
      Zlib::GzipReader.wrap(StringIO.new(gz)) { _1.read(length) }.to_s
    rescue Zlib::Error => e
      raise FixtureError, "the disk image does not decompress: #{e.message}"
    end
  end
end
