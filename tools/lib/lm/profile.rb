# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require_relative "lisp_reader"

module LM
  # Shared pieces of the profile extractors (profiles/100/extract): reading
  # a release file, finding its constant definitions, citing them, and
  # writing a table. profiles/100/README.md describes the table format.
  module Profile
    class ExtractError < Error; end

    # A release file read for extraction: its archive path, digest and forms;
    # nodes, every node of every form, outermost first; and plain_nodes, those
    # reached from a top-level form through lists alone (not under a feature
    # conditional, a quote or a backquote).
    SourceFile = Data.define(:path, :sha256, :forms, :nodes, :plain_nodes) do
      def cite(node) = { "file" => path, "line" => node.line, "sha256" => sha256 }
    end

    # A byte specifier written as octal PPSS: position*64 + size.
    ByteSpec = Data.define(:position, :size)

    MAX_BYTE_SPEC = 0o7777

    module_function

    # Reads member (an LM::SourceArchive::Member or anything with path,
    # bytes and sha256) as Lisp source; base is the reader's base for a
    # file without a Base attribute.
    def read(member, base: nil)
      forms = LispReader.read(member.bytes, file: member.path, base:).forms
      located = forms.each_with_object([]) { |form, out| each_node(form) { |node, plain| out << [node, plain] } }
      SourceFile.new(path: member.path, sha256: member.sha256, forms:,
                     nodes: located.map(&:first), plain_nodes: located.select(&:last).map(&:first))
    end

    def byte_spec(value)
      raise ExtractError, "byte specifier #{value.inspect} out of range" unless value.is_a?(Integer) && (0..MAX_BYTE_SPEC).cover?(value)

      ByteSpec.new(position: value >> 6, size: value & 0o77)
    end

    # The list quoted by the one top-level (DEFCONST name '(...)) in file,
    # or (HEAD name '(...)) for another HEAD in heads.
    def defconst_list(file, name, heads: ["DEFCONST"])
      call = single_call(file, heads:, name:, top_level: true)
      value = call.items[2]
      return value.form if value in LispReader::Prefixed[kind: :quote, form: LispReader::List[tail: nil]]

      raise ExtractError, "#{file.path}:#{call.line}: #{name} is not a quoted proper list"
    end

    # The one form (HEAD name ...) in file with HEAD in heads. Every node is
    # searched, so a second one under a conditional or in quoted data is
    # refused; the one found must itself be a plain node (a top-level form
    # when top_level), so that it is neither feature-dependent nor data.
    def single_call(file, heads:, name:, top_level: false)
      found = file.nodes.select { call_of?(_1, heads:, name:) }
      raise ExtractError, "#{file.path}: #{found.size} #{heads.first} forms for #{name}, expected 1" unless found.size == 1

      call = found.first
      allowed = top_level ? file.forms : file.plain_nodes
      return call if allowed.any? { _1.equal?(call) }

      raise ExtractError, "#{file.path}:#{call.line}: #{heads.first} for #{name} is conditional, quoted or nested"
    end

    # Every node of file the block accepts. Each must be a top-level form,
    # so that none is feature-dependent or quoted data; what names the
    # forms in the error.
    def top_level_forms(file, what:, &accept)
      top_level = file.forms.each_with_object({}.compare_by_identity) { |form, set| set[form] = true }
      forms = file.nodes.select(&accept)
      stray = forms.find { !top_level.key?(_1) }
      raise ExtractError, "#{file.path}:#{stray.line}: #{what} is conditional, quoted or nested" if stray

      forms
    end

    def call_of?(node, heads:, name:)
      case node
      in LispReader::List[items: [LispReader::Sym[name: head], LispReader::Sym[name: ^name], *]] then heads.include?(head)
      else false
      end
    end

    # Yields form and every node inside it, outermost first, each with
    # whether it is plain: reached through lists alone.
    def each_node(form, plain: true, &)
      yield form, plain
      case form
      in LispReader::List then [*form.items, form.tail].compact.each { each_node(_1, plain:, &) }
      in LispReader::Prefixed then each_node(form.form, plain: false, &)
      in LispReader::Conditional then [form.feature, form.form].each { each_node(_1, plain: false, &) }
      else nil
      end
    end

    # The table document: a header naming the archive, then the sections.
    def document(table:, archive:, sections:) =
      { "table" => table, "archive" => { "name" => archive.name, "sha256" => archive.sha256 } }.merge(sections)

    def dump(document) = "#{JSON.pretty_generate(document)}\n"
  end
end
