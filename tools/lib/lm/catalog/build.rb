# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require_relative "decoder"
require_relative "histogram"

module LM
  module Catalog
    # Builds the operation catalog (design.md 3.2) from the profile: one row
    # per macroinstruction form and per misc number, with the dynamic counts
    # of a traced run and the hand-written contract fields merged in.
    #
    # Rows come from decoding every 16-bit word with Decoder: each distinct
    # form is a row, so the rows cover exactly what the isa table can name.
    # A misc instruction is a row per number that the misc table defines;
    # below its lowest number, the disassembler's case name groups the
    # numbers (the array references). A word that decodes to Undefined, or
    # to a misc number the misc table lacks, is in no row; its counts are
    # reported as undecoded with the reason.
    module Build
      STATUSES = %w[unverified specified implemented reference-tested].freeze

      # The fields design 3.2 gives a row that no table states. They are
      # null until profiles/*/catalog/contracts.json gives them; status is
      # unverified until then.
      HAND_FIELDS = %w[contract stack_effect state_read state_written traps allocates external_effects handler test
                       status].freeze
      PHASES = %w[boot listener].freeze
      WORDS = 1 << 16

      Row = Data.define(:id, :form, :misc_entries)

      # isa, misc, contracts: parsed tables (string keys); histogram: a
      # Histogram; digests: {input file => SHA-256}. Returns the catalog as
      # a Hash in output order.
      def self.call(isa:, misc:, contracts:, histogram:, digests:)
        decoder = Decoder.new(isa)
        misc = misc_by_number(misc)
        word_forms = Array.new(WORDS) { decoder.decode(_1) }
        word_ids = word_forms.map { identify(_1, misc) }
        rows = rows(word_forms, word_ids, misc)
        check_contracts(contracts, rows)
        counts = row_counts(histogram, word_ids)
        {
          "table" => "catalog",
          "archive" => isa.fetch("archive"),
          "inputs" => digests.map { |input, sha256| {"input" => input, "sha256" => sha256} },
          "counts" => summary(histogram, word_ids),
          "rows" => rows.values.sort_by { order(_1) }
                        .map { row(_1, contracts.fetch("rows").fetch(_1.id, {}), counts.fetch(_1.id, zero)) }
        }
      end

      # A word's row id, or Undefined.
      def self.identify(form, misc)
        return form if form.is_a?(Undefined)
        return "#{form.group} #{form.name}" unless form.misc
        return "MISC #{form.misc}" if misc.key?(form.misc)
        return "MISC #{form.name}" if form.name

        Undefined.new(reason: "misc #{form.misc} has no misc table entry (microcode dispatch: #{form.group})")
      end

      # The rows by id. Every word of a row must agree on what the row
      # states (its encoding, operands and evidence), and every misc number
      # the misc table defines must be some word's row.
      def self.rows(word_forms, word_ids, misc)
        rows = word_forms.zip(word_ids).reject { _2.is_a?(Undefined) }.group_by(&:last).to_h do |id, pairs|
          forms = pairs.map(&:first)
          raise TableError, "#{id}: words disagree on its encoding" unless
            forms.map { [_1.encoding, _1.operands, _1.citation] }.uniq.one?

          [id, Row.new(id:, form: forms.first, misc_entries: misc[forms.first.misc])]
        end
        missing = misc.keys - rows.values.filter_map { _1.form.misc if _1.misc_entries }
        raise TableError, "misc numbers no word encodes: #{missing}" unless missing.empty?

        rows
      end

      def self.misc_by_number(misc) = misc.fetch("instructions").fetch("entries").group_by { _1.fetch("number") }

      # Instructions by opcode and selecting values, then misc numbers; the
      # id breaks any tie.
      def self.order(row)
        form = row.form
        selectors = form.encoding.values_at("index", "when").compact.flatten.map { _1["value"] }
        [form.misc ? 1 : 0, form.misc || form.encoding.fetch("opcode"), selectors, row.id]
      end

      def self.check_contracts(contracts, rows)
        raise TableError, "contracts: table must be catalog-contracts" unless
          contracts.is_a?(Hash) && contracts["table"] == "catalog-contracts"
        raise TableError, "contracts: rows must be an object" unless contracts["rows"].is_a?(Hash)

        contracts.fetch("rows").each do |id, fields|
          raise TableError, "contracts: no row #{id}" unless rows.key?(id)
          raise TableError, "contracts: #{id}: fields must be an object" unless fields.is_a?(Hash)

          unknown = fields.keys - HAND_FIELDS
          raise TableError, "contracts: #{id}: unknown fields #{unknown}" unless unknown.empty?
          if fields.key?("status") && !STATUSES.include?(fields["status"])
            raise TableError, "contracts: #{id}: bad status #{fields['status']}"
          end
        end
      end

      def self.zero = PHASES.to_h { [_1, 0] }

      # Each row's counts: the sum over the executed words it owns.
      def self.row_counts(histogram, word_ids)
        histogram.words.each_with_object({}) do |(word, counts), sums|
          id = word_ids.fetch(word)
          next if id.is_a?(Undefined)

          sum = sums[id] ||= zero
          PHASES.each { sum[_1] += counts.fetch(_1) }
        end
      end

      def self.row(row, hand, counts)
        form = row.form
        entries = row.misc_entries
        generated = {
          "id" => row.id,
          "kind" => form.misc ? "misc" : "instruction",
          "name" => entries ? entries.first.fetch("name") : form.name,
          "dispatch" => form.group,
          "encoding" => form.encoding,
          "operands" => form.operands,
          **(entries ? misc_fields(row.id, entries) : {})
        }
        fields = HAND_FIELDS.to_h { [_1, nil] }.merge("status" => "unverified", **hand)
        generated.merge(fields.except("status"))
                 .merge("evidence" => [form.citation, *entries&.map { _1.fetch("citation") }].compact,
                        "status" => fields.fetch("status"), "counts" => counts)
      end

      # The misc table's facts for a number: every name defined there (the
      # first is the row's name), its argument counts, whether it is also a
      # function (a DEFMIC with lisp-function-p true gets a DTP-U-ENTRY
      # function cell that reaches the same microcode entry,
      # sys/cold/coldut.lisp), and any conflict the misc table records.
      # Aliases must agree on the argument counts.
      def self.misc_fields(id, entries)
        arguments = entries.map { _1.values_at("arguments", "rest_arguments") }.uniq
        raise TableError, "#{id}: aliases disagree on arguments" unless arguments.one?

        conflicts = entries.flat_map { _1.fetch("conflicts_with", []) }.map { _1.fetch("name") }.uniq
        {"names" => entries.map { _1.fetch("name") }.uniq,
         "arguments" => arguments.first.first, "rest_arguments" => arguments.first.last,
         "call_entry" => entries.any? { _1.fetch("lisp_function") },
         **(conflicts.empty? ? {} : {"conflicts_with" => conflicts})}
      end

      def self.summary(histogram, word_ids)
        undecoded = histogram.words.filter_map do |word, counts|
          id = word_ids.fetch(word)
          {"word" => format("%06o", word), "reason" => id.reason, **counts} if id.is_a?(Undefined)
        end
        {"listener_from" => histogram.listener_from, "digest" => histogram.digest,
         "phases" => PHASES.to_h { |phase| [phase, histogram.words.values.sum { _1.fetch(phase) }] },
         "undecoded" => undecoded}
      end
      private_class_method :identify, :rows, :misc_by_number, :order, :check_contracts, :zero, :row_counts, :row,
                           :misc_fields, :summary
    end

    # The frequency-ordered list of a built catalog: rows by total count,
    # most executed first, ties and unexecuted rows by id. Plain text, one
    # row per line, so two runs' lists diff line by line.
    module Frequency
      def self.call(catalog)
        rows = catalog.fetch("rows").sort_by { [-total(_1), _1.fetch("id")] }
        phases = catalog.fetch("counts").fetch("phases")
        header = [
          "# Operation catalog rows by dynamic count (tools/gen-catalog --frequency).",
          "# Instructions executed: boot #{phases.fetch('boot')}, listener #{phases.fetch('listener')}.",
          format("# %-5s %11s %11s %11s  %-10s  %-32s %s", "rank", "total", "boot", "listener", "status", "id", "name")
        ]
        lines = rows.each_with_index.map do |row, i|
          counts = row.fetch("counts")
          rank = total(row).zero? ? "-" : (i + 1).to_s
          format("  %-5s %11d %11d %11d  %-10s  %-32s %s", rank, total(row), counts.fetch("boot"),
                 counts.fetch("listener"), row.fetch("status"), row.fetch("id"), row.fetch("name")).rstrip
        end
        (header + lines).join("\n") << "\n"
      end

      def self.total(row) = row.fetch("counts").values.sum
      private_class_method :total
    end

    # JSON text in a fixed layout (two-space indent, one member or element
    # per line, `[]` and `{}` when empty), written here so that the
    # committed catalog does not depend on the json gem's pretty printer,
    # which lays out empty arrays differently across versions.
    module JsonText
      def self.call(value, indent = "")
        inner = "#{indent}  "
        case value
        when Hash
          return "{}" if value.empty?

          "{\n#{value.map { |k, v| "#{inner}#{JSON.generate(k.to_s)}: #{call(v, inner)}" }.join(",\n")}\n#{indent}}"
        when Array
          return "[]" if value.empty?

          "[\n#{value.map { "#{inner}#{call(_1, inner)}" }.join(",\n")}\n#{indent}]"
        else JSON.generate(value)
        end
      end
    end
  end
end
