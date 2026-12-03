# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "json"
require "minitest/autorun"
require_relative "../../tools/lib/lm/gen/transport_table"

# The committed profile table is the valid base; each refusal edits a copy.
class TestGenTransportTable < Minitest::Test
  PATH = File.expand_path("../../profiles/100/transport.json", __dir__)
  TABLE = JSON.parse(File.read(PATH), symbolize_names: true).freeze

  def generate(table = TABLE) = LM::Gen::TransportTable.call(table, profile: "100")

  def edited = Marshal.load(Marshal.dump(TABLE)).tap { yield _1 }

  def assert_refused(pattern, &edit)
    error = assert_raises(LM::Error) { generate(edited(&edit)) }
    assert_match pattern, error.message
  end

  def kind_actions(table, name) = table[:actions][:entries].find { _1[:access] == name }[:entries]

  def test_entries_are_indexed_as_data_type_times_two_plus_map_bit
    header = generate
    assert_includes header, %([2] = { LM_ACTION_TRANSPORT, false, "TRANS-OLD", NULL }, /* DTP-NULL, map bit 0 */)
    assert_includes header, %([3] = { LM_ACTION_TRAP, false, "TRANS-TRAP", "TRANS-TRAP" }, /* DTP-NULL, map bit 1 */)
    assert_includes header, "#define LM_TRANSPORT_ENTRIES 64"
  end

  def test_access_kinds_carry_their_i_arg_and_map_bit
    header = generate
    assert_includes header, "LM_KIND_TRANSPORT_WRITE, /* I-ARG 51: bits 0 1 4 5 */"
    assert_includes header, %([LM_KIND_GC_WRITE_TEST] = { "GC-WRITE-TEST", LM_D_GC_WRITE_TEST, 18, true, 0 },)
    assert_includes header, "#define LM_ACCESS_KIND_COUNT 14"
  end

  def test_unverified_outcomes_and_bits_are_marked
    header = generate
    assert_includes header, %({ LM_ACTION_SELF_REFERENCE, true, "TRANS-SRP", NULL }, /* DTP-SELF-REF-POINTER, map bit 0, UNVERIFIED */)
    marked = edited do |t|
      t[:i_arg_bits].find { _1[:family] == "transport" && _1[:bit] == 5 }.merge!(status: "unverified", confirm: "c")
    end
    assert_includes generate(marked), "transport bit 5 UNVERIFIED:"
  end

  def test_classes_and_read_barriers_follow_the_table
    header = generate
    assert_includes header, "[5] = LM_CLASS_RETURNED, /* DTP-FIX */"
    assert_includes header, "[27] = (1u << LM_D_TRANSPORT_NO_EVCP),"
  end

  def test_header_is_ascii = assert(generate.ascii_only?)

  def test_refuses_a_dispatch_without_every_entry
    assert_refused(/63 entries, not 64/) { _1[:dispatches][0][:entries].pop }
  end

  def test_refuses_dispatch_entries_out_of_index_order
    assert_refused(/not code \* 2 \+ map bit/) { |t| t[:dispatches][1][:entries][3][:map_bit] = 0 }
  end

  def test_refuses_an_action_list_without_every_data_type
    assert_refused(/31 action entries/) { kind_actions(_1, "TRANSPORT").pop }
  end

  def test_refuses_an_index_other_than_the_data_type_over_one_bit
    assert_refused(/dispatch index/) { _1[:dispatch_index][:dispatch_field][:size] = 7 }
    assert_refused(/not the data type over one bit/) { _1[:dispatch_index][:dispatch_field][:position] = 23 }
  end

  def test_refuses_unknown_actions_and_forwards
    assert_refused(/unknown action "teleport"/) { kind_actions(_1, "TRANSPORT")[5][:map_bit_set][:action] = "teleport" }
    assert_refused(/unknown action "forward" "sideways"/) do
      kind_actions(_1, "TRANSPORT")[10][:map_bit_set][:forward] = "sideways"
    end
  end

  def test_refuses_an_action_the_kinds_word_cannot_take
    assert_refused(/extra_pdl_check is not an outcome for a word read/) do
      kind_actions(_1, "TRANSPORT")[5][:map_bit_set][:action] = "extra_pdl_check"
    end
    assert_refused(/trap is not an outcome for a word written/) do
      kind_actions(_1, "GC-WRITE-TEST")[5][:map_bit_set].merge!(action: "trap", error: "TRANS-TRAP")
    end
  end

  def test_refuses_unknown_and_duplicate_names
    assert_refused(/duplicate access kind: TRANSPORT/) { _1[:access_kinds][:entries][1][:name] = "TRANSPORT" }
    assert_refused(/duplicate handler label: TRANS-OLD/) { _1[:handlers][:entries][1][:label] = "TRANS-OLD" }
    assert_refused(/duplicate dispatch/) { _1[:dispatches][1][:dispatch] = "D-TRANSPORT" }
    assert_refused(/one per access kind/) { _1[:actions][:entries][0][:access] = "TRANSPORT-ELSEWHERE" }
    assert_refused(/unknown dispatch/) { _1[:access_kinds][:entries][0][:dispatch] = "D-NOWHERE" }
    assert_refused(/map bits/) { _1[:map_bits][0][:name] = "MAP-OTHER-META-BIT" }
  end

  def test_refuses_an_i_arg_that_disagrees_with_its_bits_or_family
    assert_refused(/I-ARG 3 is not its bits/) { _1[:access_kinds][:entries][0][:i_arg] = 3 }
    assert_refused(/write_test family does not define/) do |t|
      t[:access_kinds][:entries].find { _1[:name] == "GC-WRITE-TEST" }.merge!(i_arg: 8, i_arg_bits: [3])
    end
  end

  def test_refuses_a_second_write_test
    assert_refused(/write-test kinds/) { _1[:access_kinds][:entries][0][:word] = "written" }
  end

  def test_refuses_an_outcome_whose_handler_is_not_the_dispatch_target
    assert_refused(/not the dispatch's target/) { kind_actions(_1, "TRANSPORT")[3][:map_bit_set][:handler] = "TRANS-OLD" }
  end

  def test_refuses_traps_without_an_error_and_errors_without_a_trap
    assert_refused(/error-table name/) { kind_actions(_1, "TRANSPORT")[0][:map_bit_set].delete(:error) }
    assert_refused(/error-table name/) { kind_actions(_1, "TRANSPORT")[5][:map_bit_set][:error] = "TRANS-TRAP" }
  end

  def test_refuses_malformed_status_and_unknown_keys
    assert_refused(/malformed status/) { kind_actions(_1, "TRANSPORT")[5][:map_bit_set][:status] = "guessed" }
    assert_refused(/unknown keys/) { kind_actions(_1, "TRANSPORT")[5][:map_bit_set][:note] = "x" }
  end

  def test_refuses_a_map_bit_outside_zero_and_one
    assert_refused(/not code \* 2 \+ map bit/) { |t| t[:dispatches][0][:entries][3].merge!(code: 0, map_bit: 3) }
  end

  def test_refuses_an_entry_that_drops_through_without_returning
    assert_refused(/drops through must return/) do |t|
      kind_actions(t, "TRANSPORT")[5][:map_bit_set].merge!(action: "trap", error: "TRANS-TRAP")
    end
  end

  def test_refuses_a_pair_alike_but_for_unverified
    assert_refused(/alike but for unverified/) do |t|
      kind_actions(t, "TRANSPORT")[27][:map_bit_set].delete(:status)
      kind_actions(t, "TRANSPORT")[27][:map_bit_set].delete(:confirm)
    end
  end

  def test_refuses_more_dispatches_than_the_barrier_mask_holds
    assert_refused(/do not fit/) do |t|
      t[:dispatches].concat((1..6).map { |n| t[:dispatches][0].merge(dispatch: "D-EXTRA-#{n}") })
    end
  end

  def test_refuses_a_missing_section
    assert_refused(/malformed transport table/) { _1.delete(:data_type_classes) }
  end

  def forward(table, name) = table[:forward_addresses][:entries].find { _1[:forward] == name }

  def test_forwards_carry_their_address_rule
    header = generate
    assert_includes header, "[LM_ACTION_FORWARD_ONE_Q] = LM_FORWARD_POINTER, /* the forwarding word's pointer field */"
    assert_match(/\[LM_ACTION_FORWARD_BODY\] = LM_FORWARD_THROUGH_HEADER, \/\* the body-forward's pointer is/, header)
    assert_includes header, "#define LM_ACTION_COUNT 11"
  end

  def test_direct_addresses_take_map_bit_set
    header = generate
    assert_includes header, "#define LM_DIRECT_MAP_BIT 1"
    assert_match(%r{/\* direct_addresses \(derived\): GET-MAP-BITS gives}, header)
  end

  def test_refuses_a_forward_without_an_address_rule
    assert_refused(/no entry for forward one_q/) { |t| t[:forward_addresses][:entries].delete(forward(t, "one_q")) }
    assert_refused(/duplicate forward address: body/) do |t|
      t[:forward_addresses][:entries] << forward(t, "body")
    end
  end

  def test_refuses_an_address_rule_the_funnel_does_not_implement
    assert_refused(/forward_addresses header: address "next" is not one the funnel implements/) do |t|
      forward(t, "header")[:address] = "next"
    end
    assert_refused(/forward_addresses body: steps .*, not \["address"\]/) do |t|
      forward(t, "body")[:address] = "pointer"
    end
    assert_refused(/forward_addresses body: steps \["header", "offset", "address"\]/) do |t|
      forward(t, "body")[:steps].reject! { _1[:name] == "header_check" }
    end
  end

  def test_refuses_a_forward_whose_handler_is_not_the_outcomes
    assert_refused(/forward_addresses one_q: outcome handlers \["TRANS-OQF"\] are not its handlers/) do |t|
      forward(t, "one_q")[:handlers] = ["TRANS-HFWD"]
    end
  end

  def test_refuses_a_direct_address_rule_other_than_map_bit_set
    %i[outcome meta_bits lowest].zip(["map_bit_clear", "clear", "A-SOMETHING-ELSE"]).each do |key, value|
      assert_refused(/direct_addresses: not the map-bit-set outcome/) { _1[:direct_addresses][key] = value }
    end
    assert_refused(/direct_addresses: not the map-bit-set outcome/) { _1[:direct_addresses][:status] = "unverified" }
    assert_refused(/direct_addresses: not the map-bit-set outcome/) { _1[:direct_addresses][:except] = "gap" }
    assert_refused(/direct_addresses: steps .*, not \["lowest"/) { _1[:direct_addresses][:steps].pop }
    assert_refused(/malformed transport table/) { _1.delete(:direct_addresses) }
  end
end
