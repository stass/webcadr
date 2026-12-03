# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../error"
require_relative "emit"

module LM
  module Gen
    # Turns a profile's transport table (profiles/*/transport.json, parsed
    # with symbolized keys) into the C header include/lm/transport_table.h,
    # which the access funnel's typed read and write (src/core/mem.c) run
    # on.
    #
    # The header gives the dispatch index, the map meta bits, the access
    # kinds with their I-ARG, each kind's outcome for every dispatch entry
    # (data type * 2 + map bit), and each data type's class and read
    # barrier. The funnel implements a closed set of outcomes (ACTIONS), so
    # the generator refuses a table it could not run exactly: an index that
    # is not five data-type bits over one map bit, a map bit the funnel has
    # no xlate flag for, an unknown or duplicate name, an action outside
    # ACTIONS or not allowed for the word its kind dispatches on, an I-ARG
    # that disagrees with its bits or sets a bit its family lacks, a
    # dispatch or action list that does not cover every entry exactly once,
    # and an outcome whose handler is not the dispatch's target.
    module TransportTable
      DATA_TYPE_BITS = 5
      INDEX_BITS = DATA_TYPE_BITS + 1
      CODES = 1 << DATA_TYPE_BITS
      ENTRIES = 1 << INDEX_BITS

      # The map meta bits, each of which the funnel reads from an xlate flag
      # (include/lm/mem.h).
      MAP_BITS = %w[MAP-OLDSPACE-META-BIT MAP-EXTRA-PDL-META-BIT].freeze

      # The I-ARG family of a kind, by the word its dispatch reads.
      FAMILIES = {"read" => "transport", "written" => "write_test"}.freeze

      # The write test the typed write runs on the stored word.
      WRITE_TEST = "GC-WRITE-TEST"

      # The outcomes the funnel implements: the table's action and forward,
      # the C name, and the words a kind may take it for.
      Action = Data.define(:action, :forward, :c_name, :words)
      ACTIONS = [
        Action.new(action: "return", forward: nil, c_name: "LM_ACTION_RETURN", words: %w[read written]),
        Action.new(action: "transport", forward: nil, c_name: "LM_ACTION_TRANSPORT", words: %w[read]),
        Action.new(action: "forward", forward: "external_value_cell",
                   c_name: "LM_ACTION_FORWARD_EXTERNAL_VALUE_CELL", words: %w[read]),
        Action.new(action: "forward", forward: "one_q", c_name: "LM_ACTION_FORWARD_ONE_Q", words: %w[read]),
        Action.new(action: "forward", forward: "header", c_name: "LM_ACTION_FORWARD_HEADER", words: %w[read]),
        Action.new(action: "forward", forward: "body", c_name: "LM_ACTION_FORWARD_BODY", words: %w[read]),
        Action.new(action: "trap", forward: nil, c_name: "LM_ACTION_TRAP", words: %w[read]),
        Action.new(action: "illegal", forward: nil, c_name: "LM_ACTION_ILLEGAL", words: %w[read]),
        Action.new(action: "self_reference", forward: nil, c_name: "LM_ACTION_SELF_REFERENCE", words: %w[read]),
        Action.new(action: "extra_pdl_check", forward: nil, c_name: "LM_ACTION_EXTRA_PDL_CHECK", words: %w[written]),
        Action.new(action: "stack_closure_check", forward: nil, c_name: "LM_ACTION_STACK_CLOSURE_CHECK",
                   words: %w[written])
      ].freeze

      CLASSES = {"pointer" => "LM_CLASS_POINTER", "returned" => "LM_CLASS_RETURNED",
                 "other" => "LM_CLASS_OTHER"}.freeze

      # The ways the funnel finds a forward's new address (forward_addresses
      # `address`), each with the steps its code takes, in the table's order:
      # the word's pointer, or the body-forward's arithmetic through its
      # object's header-forward (src/core/mem.c body_forward).
      Address = Data.define(:address, :c_name, :steps)
      ADDRESSES = [
        Address.new(address: "pointer", c_name: "LM_FORWARD_POINTER", steps: %w[address]),
        Address.new(address: "through_header", c_name: "LM_FORWARD_THROUGH_HEADER",
                    steps: %w[header header_check offset address])
      ].freeze

      # The direct-address rule the funnel implements (direct_addresses): a
      # word pointing at or above A-LOWEST-DIRECT-VIRTUAL-ADDRESS, in its
      # 24-bit form, takes its kind's outcome for map bit set.
      DIRECT_LOWEST = "A-LOWEST-DIRECT-VIRTUAL-ADDRESS"
      DIRECT_STEPS = %w[lowest meta_bits written fault fault_map invalid].freeze

      # A dispatch on data type and map bit: each entry's target label (nil
      # when it drops through) and data type name (nil for an unused code).
      Dispatch = Data.define(:name, :map_bit, :targets, :data_types)
      Kind = Data.define(:name, :dispatch, :map_bit, :word, :i_arg, :i_arg_bits)
      Outcome = Data.define(:action, :unverified, :handler, :error)

      extend self

      def call(table, profile:)
        raise LM::Error, "bad profile name #{profile.inspect}" unless profile.is_a?(String) && profile.match?(Emit::PROFILE_NAME)

        index = check_index(table.fetch(:dispatch_index))
        map_bits = map_bits(table.fetch(:map_bits))
        dispatches = dispatches(table.fetch(:dispatches), map_bits:)
        labels = unique(table.fetch(:handlers).fetch(:entries).map { _1.fetch(:label) }, "handler label")
        families = i_arg_bits(table.fetch(:i_arg_bits))
        kinds = kinds(table.fetch(:access_kinds).fetch(:entries), dispatches:, families:)
        types = data_types(dispatches)
        outcomes = outcomes(table.fetch(:actions).fetch(:entries), kinds:, dispatches:, labels:, types:)
        classes = classes(table.fetch(:data_type_classes), kinds:, types:)
        forwards = forward_addresses(table.fetch(:forward_addresses).fetch(:entries), outcomes:)
        direct = direct_addresses(table.fetch(:direct_addresses))
        render(profile:, index:, map_bits:, dispatches:, families:, kinds:, outcomes:, classes:, types:, forwards:,
               direct:)
      rescue KeyError => e
        raise LM::Error, "malformed transport table: #{e.message}"
      end

      private

      # The index: the data type over the bit below it, which the map bit fills.
      def check_index(index)
        case index
        in {data_type_field: {size: DATA_TYPE_BITS, position: Integer => type_pos},
            dispatch_field: {size: INDEX_BITS, position: Integer => index_pos}, rule: String, confirm: String}
          raise LM::Error, "the dispatch field is not the data type over one bit" unless index_pos == type_pos - 1

          index
        else
          raise LM::Error, "dispatch index is not #{DATA_TYPE_BITS} data-type bits over one map bit"
        end
      end

      # MAP_BITS name => bit number.
      def map_bits(list)
        bits = list.to_h { [_1.fetch(:name), _1.fetch(:bit)] }
        raise LM::Error, "map bits are #{bits.keys.inspect}, not #{MAP_BITS.inspect}" unless bits.keys.sort == MAP_BITS.sort && bits.size == list.size
        raise LM::Error, "map bits are not distinct small integers" unless bits.values.all?(Integer) && bits.values.uniq.size == bits.size && bits.values.all? { (0..31).cover?(_1) }

        bits
      end

      # Dispatch name => Dispatch, each with one entry per index value.
      def dispatches(list, map_bits:)
        unique(list.map { _1.fetch(:dispatch) }, "dispatch")
        raise LM::Error, "#{list.size} dispatches do not fit lm_read_barriers' uint8_t" if list.size > 8

        list.to_h do |d|
          name = d.fetch(:dispatch)
          raise LM::Error, "#{name}: not a #{INDEX_BITS}-bit dispatch on a map bit" unless d.fetch(:bits) == INDEX_BITS && map_bits.value?(d.fetch(:map_bit))

          entries = d.fetch(:entries)
          raise LM::Error, "#{name}: #{entries.size} entries, not #{ENTRIES}" unless entries.size == ENTRIES

          entries.each_with_index do |e, value|
            unless e.fetch(:value) == value && [0, 1].include?(e.fetch(:map_bit)) && e.fetch(:code) * 2 + e.fetch(:map_bit) == value
              raise LM::Error, "#{name}: entry #{value} is not code * 2 + map bit in order"
            end
          end
          [name, Dispatch.new(name:, map_bit: d.fetch(:map_bit), targets: entries.map { _1.fetch(:target) },
                              data_types: entries.map { _1.fetch(:data_type) })]
        end
      end

      # [family, bit] => meaning entry.
      def i_arg_bits(list)
        keys = list.map { [_1.fetch(:family), _1.fetch(:bit)] }
        unique(keys.map { _1.join(" bit ") }, "I-ARG bit")
        raise LM::Error, "an I-ARG bit has an unknown family or number" unless keys.all? { |f, b| FAMILIES.value?(f) && (0..7).cover?(b) }

        keys.zip(list).to_h
      end

      def kinds(list, dispatches:, families:)
        unique(list.map { _1.fetch(:name) }, "access kind")
        kinds = list.map do |k|
          name = k.fetch(:name)
          family = FAMILIES.fetch(k.fetch(:word)) { raise LM::Error, "#{name}: unknown word #{k[:word].inspect}" }
          dispatch = dispatches.fetch(k.fetch(:dispatch)) { raise LM::Error, "#{name}: unknown dispatch #{k[:dispatch].inspect}" }
          bits = k.fetch(:i_arg_bits)
          raise LM::Error, "#{name}: map bit is not its dispatch's" unless k.fetch(:map_bit) == dispatch.map_bit
          raise LM::Error, "#{name}: I-ARG #{k[:i_arg].inspect} is not its bits #{bits.inspect}" unless bits.uniq == bits && k.fetch(:i_arg) == bits.sum { 1 << _1 }
          raise LM::Error, "#{name}: I-ARG sets a bit the #{family} family does not define" unless bits.all? { families.key?([family, _1]) }

          Kind.new(name:, dispatch: dispatch.name, map_bit: dispatch.map_bit, word: k.fetch(:word), i_arg: k.fetch(:i_arg),
                   i_arg_bits: bits)
        end
        written = kinds.select { _1.word == "written" }.map(&:name)
        raise LM::Error, "the write-test kinds are #{written.inspect}, not [#{WRITE_TEST}]" unless written == [WRITE_TEST]

        kinds.each { Emit.c_name(_1.name) }
        kinds
      end

      # The data type name of each code, which every dispatch must agree on.
      def data_types(dispatches)
        names = dispatches.values.map { _1.data_types.each_slice(2).map(&:first) }.uniq
        raise LM::Error, "the dispatches disagree on the data types" unless names.size == 1 &&
                                                                          dispatches.values.all? { _1.data_types.each_slice(2).all? { |a, b| a == b } }

        names.first
      end

      # Kind name => ENTRIES outcomes, indexed as the dispatch is.
      def outcomes(list, kinds:, dispatches:, labels:, types:)
        unique(list.map { _1.fetch(:access) }, "action list")
        by_name = list.to_h { [_1.fetch(:access), _1] }
        raise LM::Error, "the action lists are not one per access kind" unless by_name.keys.sort == kinds.map(&:name).sort

        kinds.to_h do |kind|
          actions = by_name.fetch(kind.name)
          raise LM::Error, "#{kind.name}: action list map bit is not the kind's" unless actions.fetch(:map_bit) == kind.map_bit

          rows = actions.fetch(:entries)
          raise LM::Error, "#{kind.name}: #{rows.size} action entries, not #{CODES}" unless rows.size == CODES

          targets = dispatches.fetch(kind.dispatch).targets
          entries = rows.each_with_index.flat_map do |row, code|
            unless row.fetch(:code) == code && row.fetch(:data_type) == types[code]
              raise LM::Error, "#{kind.name}: action entry #{code} is not data type #{types[code].inspect}"
            end

            pair = %i[map_bit_clear map_bit_set].each_with_index.map do |side, bit|
              outcome(row.fetch(side), kind:, target: targets[code * 2 + bit], labels:, where: "#{kind.name} code #{code} #{side}")
            end
            check_pair(pair, where: "#{kind.name} code #{code}")
            pair
          end
          [kind.name, entries]
        end
      end

      def outcome(entry, kind:, target:, labels:, where:)
        extra = entry.keys - %i[handler action forward error status confirm]
        raise LM::Error, "#{where}: unknown keys #{extra.inspect}" unless extra.empty?

        action = ACTIONS.find { _1.action == entry[:action] && _1.forward == entry[:forward] }
        raise LM::Error, "#{where}: unknown action #{entry[:action].inspect} #{entry[:forward].inspect}" unless action
        raise LM::Error, "#{where}: #{action.action} is not an outcome for a word #{kind.word}" unless action.words.include?(kind.word)
        raise LM::Error, "#{where}: handler #{entry[:handler].inspect} is not the dispatch's target" unless entry[:handler] == target
        raise LM::Error, "#{where}: unknown handler #{target}" unless target.nil? || labels.include?(target)
        raise LM::Error, "#{where}: an entry that drops through must return" unless target || action.action == "return"

        error = entry[:error]
        raise LM::Error, "#{where}: a trap needs an error-table name, and only a trap has one" unless (action.action == "trap") == error.is_a?(String) && (error.nil? || Emit.c_name(error))

        Outcome.new(action: action.c_name, unverified: unverified?(entry, where:), handler: target, error:)
      end

      # The funnel takes either entry of a pair whose action and error agree
      # without reading the map bit (src/core/mem.c dispatch), so such a pair
      # must agree on whether it is unverified too.
      def check_pair(pair, where:)
        clear, set = pair
        same = clear.action == set.action && clear.error == set.error
        raise LM::Error, "#{where}: entries alike but for unverified" if same && clear.unverified != set.unverified
      end

      def unverified?(entry, where:)
        case entry
        in {status: "unverified", confirm: String} then true
        in {status: status} then raise LM::Error, "#{where}: malformed status #{status.inspect}"
        else false
        end
      end

      # Per code: [C class, the dispatches whose read barrier covers it].
      def classes(list, kinds:, types:)
        raise LM::Error, "#{list.size} data-type classes, not #{CODES}" unless list.size == CODES

        read = kinds.select { _1.word == "read" }.map(&:dispatch).uniq
        list.each_with_index.map do |entry, code|
          raise LM::Error, "class #{code} is not data type #{types[code].inspect}" unless entry.fetch(:code) == code && entry.fetch(:data_type) == types[code]

          c_class = CLASSES.fetch(entry.fetch(:class)) { raise LM::Error, "code #{code}: unknown class #{entry[:class].inspect}" }
          barrier = entry.fetch(:read_barrier)
          unknown = barrier.keys.map(&:to_s) - read
          raise LM::Error, "code #{code}: read barrier names unknown dispatches #{unknown.inspect}" unless unknown.empty? && barrier.values.all? { [true, false].include?(_1) }

          [c_class, barrier.select { _2 }.keys.map(&:to_s)]
        end
      end

      # Forward action C name => [Address, the table's rule]. Every forward
      # the funnel implements needs an entry whose address it implements and
      # whose handlers include each outcome's handler for that forward. An
      # entry for a forward no action has (TRANS-MONITOR's following word)
      # is not an outcome the funnel can meet: outcome() refuses its action.
      def forward_addresses(list, outcomes:)
        unique(list.map { _1.fetch(:forward) }, "forward address")
        handlers = outcomes.values.flatten.group_by(&:action).transform_values { _1.map(&:handler).uniq }
        ACTIONS.select(&:forward).to_h do |action|
          entry = list.find { _1.fetch(:forward) == action.forward } or
            raise LM::Error, "forward_addresses: no entry for forward #{action.forward}"
          [action.c_name, [forward_address(entry, handlers: handlers.fetch(action.c_name, [])), entry.fetch(:rule)]]
        end
      end

      def forward_address(entry, handlers:)
        where = "forward_addresses #{entry.fetch(:forward)}"
        address = ADDRESSES.find { _1.address == entry.fetch(:address) } or
          raise LM::Error, "#{where}: address #{entry[:address].inspect} is not one the funnel implements"
        steps = entry.fetch(:steps).map { _1.fetch(:name) }
        raise LM::Error, "#{where}: steps #{steps.inspect}, not #{address.steps.inspect}" unless steps == address.steps
        missing = handlers - entry.fetch(:handlers)
        raise LM::Error, "#{where}: outcome handlers #{missing.inspect} are not its handlers" unless missing.empty?

        address
      end

      def direct_addresses(direct)
        case direct
        in {status: "derived", lowest: DIRECT_LOWEST, meta_bits: "set", outcome: "map_bit_set", rule: String,
            confirm: String, derived_from: Array, steps: Array, **nil}
          steps = direct[:steps].map { _1.fetch(:name) }
          raise LM::Error, "direct_addresses: steps #{steps.inspect}, not #{DIRECT_STEPS.inspect}" unless steps == DIRECT_STEPS

          direct
        else
          raise LM::Error, "direct_addresses: not the map-bit-set outcome at or above #{DIRECT_LOWEST}"
        end
      end

      def unique(names, what)
        duplicates = names.tally.select { _2 > 1 }.keys
        raise LM::Error, "duplicate #{what}: #{duplicates.join(", ")}" unless duplicates.empty?
        raise LM::Error, "a #{what} is not a name" unless names.all? { _1.is_a?(String) && !_1.empty? }

        names
      end

      def c_string(text)
        raise LM::Error, "text unfit for a C string: #{text.inspect}" unless text.match?(/\A[ -~]*\z/) && !text.match?(/["\\]/)

        "\"#{text}\""
      end

      def c_opt(text) = text.nil? ? "NULL" : c_string(text)

      def kind_name(kind) = "LM_KIND_#{Emit.c_name(kind.name).delete_prefix("LM_")}"

      def render(profile:, index:, map_bits:, dispatches:, families:, kinds:, outcomes:, classes:, types:, forwards:,
                 direct:)
        <<~C
          /* SPDX-License-Identifier: MIT */
          /* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */
          /* Generated by tools/gen-transport-table from profiles/#{profile}/transport.json; do not edit. */
          /* Run `make generate` after changing the profile tables. */

          /*
           * The transport table as C data, for the access funnel's typed read
           * and write (src/core/mem.c). A read access kind dispatches on the
           * word read, the write test on the word to be stored; each looks up
           * lm_transport_actions[kind][data type * 2 + map bit], the map bit
           * being bit map_bit of the map entry of the page the word points to.
           * An entry the table leaves unverified has unverified set; grep for
           * UNVERIFIED to list the bits still awaiting evidence.
           */

          #ifndef LM_TRANSPORT_TABLE_H
          #define LM_TRANSPORT_TABLE_H

          #include <stdbool.h>
          #include <stdint.h>

          #{Emit.comment("Dispatch index (derived): #{index.fetch(:rule)}")}
          #{Emit.comment("confirm: #{index.fetch(:confirm)}")}
          #define LM_TRANSPORT_DATA_TYPE_POS #{index.dig(:data_type_field, :position)}
          #define LM_TRANSPORT_DATA_TYPE_SIZE #{DATA_TYPE_BITS}
          #define LM_TRANSPORT_INDEX_POS #{index.dig(:dispatch_field, :position)}
          #define LM_TRANSPORT_INDEX_SIZE #{INDEX_BITS}
          #define LM_TRANSPORT_CODES #{CODES}
          #define LM_TRANSPORT_ENTRIES #{ENTRIES}

          /* Map meta bits, by number. */
          #{map_bits.map { "#define #{Emit.c_name(_1)} #{_2}" }.join("\n")}

          /* The outcomes of a dispatch entry. */
          typedef enum lm_transport_action {
          #{ACTIONS.map { "\t#{_1.c_name}," }.join("\n")}
          } lm_transport_action_t;

          #define LM_ACTION_COUNT #{ACTIONS.size}

          /* How a forward outcome finds its new address (forward_addresses); LM_FORWARD_NONE for the others. */
          typedef enum lm_forward_address {
          \tLM_FORWARD_NONE,
          #{ADDRESSES.map { "\t#{_1.c_name}," }.join("\n")}
          } lm_forward_address_t;

          static const uint8_t lm_forward_addresses[LM_ACTION_COUNT] = {
          #{forwards.map { |action, (address, rule)| "\t[#{action}] = #{address.c_name}, #{Emit.comment(rule)}" }.join("\n")}
          };

          #{Emit.comment("direct_addresses (#{direct.fetch(:status)}): #{direct.fetch(:rule)}")}
          #{Emit.comment("confirm: #{direct.fetch(:confirm)}")}
          #define LM_DIRECT_MAP_BIT 1

          /* The dispatches on data type and map bit. */
          typedef enum lm_transport_dispatch {
          #{dispatches.keys.map { "\t#{Emit.c_name(_1)}," }.join("\n")}
          } lm_transport_dispatch_t;

          #{i_arg_comment(families)}
          typedef enum lm_access_kind {
          #{kinds.map { "\t#{kind_name(_1)}, #{Emit.comment(i_arg_note(_1))}" }.join("\n")}
          } lm_access_kind_t;

          #define LM_ACCESS_KIND_COUNT #{kinds.size}

          typedef struct lm_access_kind_info {
          \tconst char *name;  /* the microcode's name */
          \tuint8_t dispatch;  /* lm_transport_dispatch_t */
          \tuint8_t map_bit;   /* the map meta bit the dispatch fills in */
          \tbool written;      /* a write test: dispatches on the word to be stored */
          \tuint8_t i_arg;
          } lm_access_kind_info_t;

          static const lm_access_kind_info_t lm_access_kinds[LM_ACCESS_KIND_COUNT] = {
          #{kinds.map { "\t[#{kind_name(_1)}] = { #{c_string(_1.name)}, #{Emit.c_name(_1.dispatch)}, #{_1.map_bit}, #{_1.word == "written"}, #{_1.i_arg} }," }.join("\n")}
          };

          typedef struct lm_transport_entry {
          \tuint8_t action;       /* lm_transport_action_t */
          \tbool unverified;      /* the table marks the outcome UNVERIFIED */
          \tconst char *handler;  /* the dispatch's target, NULL when it drops through */
          \tconst char *error;    /* a trap's error-table entry, else NULL */
          } lm_transport_entry_t;

          /* derived: the access kind's dispatch entry, then its handler's I-ARG rules */
          static const lm_transport_entry_t lm_transport_actions[LM_ACCESS_KIND_COUNT][LM_TRANSPORT_ENTRIES] = {
          #{kinds.map { actions_block(_1, entries: outcomes.fetch(_1.name), types:) }.join("\n")}
          };

          /* Data-type classes (derived), and the dispatches whose read barrier covers each type. */
          typedef enum lm_data_type_class {
          #{CLASSES.values.map { "\t#{_1}," }.join("\n")}
          } lm_data_type_class_t;

          static const uint8_t lm_data_type_classes[LM_TRANSPORT_CODES] = {
          #{classes.each_with_index.map { |(c_class, _), code| "\t[#{code}] = #{c_class}, #{Emit.comment(types[code] || "unused")}" }.join("\n")}
          };

          static const uint8_t lm_read_barriers[LM_TRANSPORT_CODES] = {
          #{classes.each_with_index.map { |(_, barrier), code| "\t[#{code}] = #{barrier_mask(barrier)}," }.join("\n")}
          };

          #endif
        C
      end

      def i_arg_comment(families)
        lines = families.map do |(family, bit), entry|
          note = entry[:status] == "unverified" ? " UNVERIFIED" : ""
          " * #{family} bit #{bit}#{note}: #{entry.fetch(:meaning)}"
        end
        text = ["/*", " * The access kinds. The I-ARG bits mean:", *lines, " */"].join("\n")
        raise LM::Error, "I-ARG meanings unfit for a C comment" unless text.match?(/\A[ -~\n]*\z/) && !text[2..-3].include?("*/")

        text
      end

      def actions_block(kind, entries:, types:)
        rows = entries.each_with_index.map do |o, index|
          type = types[index / 2] || "unused code #{index / 2}"
          "\t\t[#{index}] = { #{o.action}, #{o.unverified}, #{c_opt(o.handler)}, #{c_opt(o.error)} }, " \
            "#{Emit.comment("#{type}, map bit #{index % 2}#{o.unverified ? ", UNVERIFIED" : ""}")}"
        end
        ["\t[#{kind_name(kind)}] = {", *rows, "\t},"].join("\n")
      end

      def i_arg_note(kind) =
        kind.i_arg_bits.empty? ? "I-ARG 0" : "I-ARG #{kind.i_arg}: bits #{kind.i_arg_bits.join(" ")}"

      def barrier_mask(dispatches) =
        dispatches.empty? ? "0" : dispatches.map { "(1u << #{Emit.c_name(_1)})" }.join(" | ")
    end
  end
end
