# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require_relative "json_text"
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
    # The calls that number an enumerated list (sys/sys/qmisc.lisp).
    ASSIGNERS = %w[ASSIGN-VALUES ASSIGN-VALUES-INIT-DELTA].freeze
    # Bound on an ASSIGN-VALUES shift: values live in a 32-bit word, and a
    # hostile shift must not build a huge number.
    MAX_SHIFT = 31
    # Bound on a microcode dispatch table's field width.
    MAX_DISPATCH_BITS = 8

    # Whether each feature a microcode conditional may test is present
    # when assembling for the CADR.
    MICROCODE_FEATURES = { "CADR" => true, "LAMBDA" => false }.freeze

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

    # The section for an enumerated list (DEFCONST name '(A B C ...)) numbered
    # by its ASSIGN-VALUES call: the i-th symbol has code init + i*delta and
    # value code << shift. Callers check the range their use allows.
    def enumeration(file, name)
      list = defconst_list(file, name)
      assignment = assignment(file, name)
      entries = list.items.each_with_index.map do |item, index|
        symbol = expect_symbol(item, file:, list: name)
        code = assignment.fetch("init") + (index * assignment.fetch("delta"))
        { "name" => symbol.name, "code" => code, "value" => code << assignment.fetch("shift"),
          "citation" => file.cite(symbol) }
      end
      { "list" => name, "citation" => file.cite(list), "assignment" => assignment, "entries" => entries }
    end

    # The one ASSIGN-VALUES call for list name, as shift, init, delta and
    # citation. ASSIGN-VALUES takes up to three of them, defaulting the
    # rest; ASSIGN-VALUES-INIT-DELTA takes all three.
    def assignment(file, name)
      call = single_call(file, heads: ASSIGNERS, name:)
      args = call.items.drop(2)
      arity = call.items.first.name == "ASSIGN-VALUES" ? (0..3) : (3..3)
      unless arity.cover?(args.size) && call.tail.nil?
        raise ExtractError, "#{file.path}:#{call.line}: unexpected ASSIGN-VALUES arguments for #{name}"
      end

      shift, init, delta = args.map { expect_integer(_1, file:, list: name) }
      unless (0..MAX_SHIFT).cover?(shift || 0)
        raise ExtractError, "#{file.path}:#{call.line}: #{name}: shift #{shift} is outside 0..#{MAX_SHIFT}"
      end

      { "shift" => shift || 0, "init" => init || 0, "delta" => delta || 1, "citation" => file.cite(call) }
    end

    # The section for an alternating list (DEFCONST name '(key value ...)).
    # A key starting with "%%" is a byte specifier and is also decoded into
    # position and size.
    def alternating(file, name)
      list = defconst_list(file, name)
      raise ExtractError, "#{file.path}:#{list.line}: #{name} has an odd length" if list.items.size.odd?

      entries = list.items.each_slice(2).map do |key, value|
        symbol = expect_symbol(key, file:, list: name)
        number = expect_integer(value, file:, list: name)
        { "name" => symbol.name, "value" => number, **byte_fields(symbol.name, number),
          "citation" => file.cite(symbol) }
      end
      { "list" => name, "citation" => file.cite(list), "entries" => entries }
    end

    def byte_fields(name, value)
      return {} unless name.start_with?("%%")

      byte_spec(value).then { { "position" => _1.position, "size" => _1.size } }
    end

    def expect_symbol(node, file:, list:)
      return node if node.is_a?(LispReader::Sym)

      raise ExtractError, "#{file.path}:#{node.line}: #{list}: expected a symbol"
    end

    def expect_integer(node, file:, list:)
      return node.value if node.is_a?(LispReader::Int)

      raise ExtractError, "#{file.path}:#{node.line}: #{list}: expected an integer"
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

    # The items of a microcode file's assembly list, as the microcode
    # assembler (CONS-LAP-PASS1 in sys/sys/cadrlp.lisp) takes them for the
    # CADR. The file is one (SETQ name '(...)); a feature conditional item
    # keeps its form when the feature is CADR (present) or LAMBDA (absent),
    # any other feature is refused, and everything from a (BEGIN-COMMENT
    # ...) through the next (END-COMMENT) is dropped. Conditionals inside an
    # item are left as they are.
    def microcode_items(file)
      items = assembly_list(file).items.filter_map { decide(_1, file:) }
      kept = items.each_with_object({ out: [], commenting: false }) do |item, state|
        if state[:commenting]
          state[:commenting] = !(item in LispReader::List[items: [LispReader::Sym[name: "END-COMMENT"]], tail: nil])
        elsif item in LispReader::List[items: [LispReader::Sym[name: "BEGIN-COMMENT"], *]]
          state[:commenting] = true
        else
          state[:out] << item
        end
      end
      raise ExtractError, "#{file.path}: ends inside a (BEGIN-COMMENT)" if kept[:commenting]

      kept[:out]
    end

    # The dispatch table labelled label among a microcode file's items. A
    # table is (START-DISPATCH bits [default]), its label, then 2**bits entry
    # forms up to (END-DISPATCH); the i-th entry is taken for dispatch value
    # i and recorded as the symbols it holds (its target and dispatch
    # flags). default, the symbols the microcode assembler adds to every
    # entry (CONS-LAP-PASS1 in sys/sys/cadrlp.lisp), is [] when absent or 0.
    # Callers check bits against the field they dispatch on.
    def dispatch(file, items, label:)
      at = label_index(file, items, label:)
      start = at.positive? ? items[at - 1] : nil
      bits, default = case start
                      in LispReader::List[items: [LispReader::Sym[name: "START-DISPATCH"],
                                                  LispReader::Int[value: ^(1..MAX_DISPATCH_BITS) => bits]], tail: nil]
                        [bits, []]
                      in LispReader::List[items: [LispReader::Sym[name: "START-DISPATCH"],
                                                  LispReader::Int[value: ^(1..MAX_DISPATCH_BITS) => bits],
                                                  LispReader::Int[value: 0] | LispReader::Sym => default], tail: nil]
                        [bits, default.is_a?(LispReader::Sym) ? [default.name] : []]
                      else raise ExtractError, "#{file.path}: #{label} does not follow (START-DISPATCH bits [default])"
                      end
      rest = items.drop(at + 1)
      entries = rest.take_while { !(_1 in LispReader::List[items: [LispReader::Sym[name: "END-DISPATCH"], *]]) }
      unless entries.size == 1 << bits && entries.size < rest.size
        raise ExtractError, "#{file.path}: #{label} is not #{1 << bits} entries closed by (END-DISPATCH)"
      end

      { "dispatch" => label, "bits" => bits, "default" => default, "citation" => file.cite(items[at]),
        "entries" => entries.each_with_index.map { |entry, value| dispatch_entry(file, entry, value:, label:) } }
    end

    # The index of the one label (a symbol item) named label among a
    # microcode file's items.
    def label_index(file, items, label:)
      at = items.each_index.select { items[_1] in LispReader::Sym[name: ^label] }
      raise ExtractError, "#{file.path}: #{at.size} labels #{label}, expected 1" unless at.size == 1

      at.first
    end

    def dispatch_entry(file, entry, value:, label:)
      unless (entry in LispReader::List[items: [_, *] => symbols, tail: nil]) && symbols.all?(LispReader::Sym)
        raise ExtractError, "#{file.path}:#{entry.line}: #{label} entry is not a list of symbols"
      end

      { "value" => value, "entry" => symbols.map(&:name), "citation" => file.cite(entry) }
    end

    def assembly_list(file)
      case file.forms
      in [LispReader::List[items: [LispReader::Sym[name: "SETQ"], LispReader::Sym,
                                   LispReader::Prefixed[kind: :quote, form: LispReader::List[tail: nil] => list]],
                           tail: nil]]
        list
      else raise ExtractError, "#{file.path}: is not one (SETQ name '(...)) form"
      end
    end

    # item with its feature conditionals decided for the CADR; nil when
    # a conditional drops it.
    def decide(item, file:)
      return item unless item.is_a?(LispReader::Conditional)

      present = case item.feature
                in LispReader::Sym[name:] if MICROCODE_FEATURES.key?(name) then MICROCODE_FEATURES.fetch(name)
                else
                  raise ExtractError, "#{file.path}:#{item.line}: feature is not one of #{MICROCODE_FEATURES.keys.join(", ")}"
                end
      decide(item.form, file:) if present == item.if_present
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
    # whether it is plain: reached through lists alone. Every reader node
    # class is named, so a new one fails here until its children are walked.
    def each_node(form, plain: true, &)
      yield form, plain
      case form
      in LispReader::List then [*form.items, form.tail].compact.each { each_node(_1, plain:, &) }
      in LispReader::Prefixed then each_node(form.form, plain: false, &)
      in LispReader::Conditional then [form.feature, form.form].each { each_node(_1, plain: false, &) }
      in LispReader::Instance then [form.flavor, *form.forms].each { each_node(_1, plain: false, &) }
      in LispReader::CharBits then each_node(form.char, plain: false, &)
      in LispReader::Sym | LispReader::Int | LispReader::NumberText | LispReader::Str | LispReader::Char |
         LispReader::CharName then nil
      end
    end

    # The table document: a header naming the archive, then the sections.
    def document(table:, archive:, sections:) =
      { "table" => table, "archive" => { "name" => archive.name, "sha256" => archive.sha256 } }.merge(sections)

    def dump(document) = "#{JsonText.call(document)}\n"

    private_class_method :assignment, :byte_fields, :expect_symbol, :dispatch_entry, :assembly_list, :decide
  end
end
