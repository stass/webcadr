# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require_relative "../../tools/lib/lm/keyboard"
require_relative "strata_findings"

# The Space Cadet keyboard table (profiles/100/strata/keyboard.dl) against
# the reference's recording of every key
# (tests/fixtures/100/cadet-all-keys.events, made from
# cadet-all-keys-input.events as the table's kbd_recording rule says, each
# recorded word paired with the replay line that made it) and the older
# recording of the typed characters (cadet-keys.events), which
# cross-check usim's key names and word format (the recording holds
# inputs only, not the guest's response); and the checks of
# strata/rules/keyboard.dl, each drawn by an edit made in memory to the
# table's database that names the complete list of findings it draws.
class TestProfileKeyboard < Minitest::Test
  include StrataFindings

  PROFILE = File.expand_path("../../profiles/100", __dir__)
  FIXTURES = File.expand_path("../fixtures/100", __dir__)
  PROGRAM = LM::Keyboard.program(PROFILE)
  DATABASE = LM::Keyboard.database(PROFILE, program: PROGRAM)

  TABLE = LM::Keyboard.load(PROFILE, database: DATABASE)
  KEYS = TABLE.fetch("cadet_key").sort_by { _1[:code] }.freeze

  # The argument of each `key` line of a usim event file.
  def self.keys_of(name) = File.readlines(File.join(FIXTURES, name)).grep_v(/\A#/).map { _1.split.fetch(2) }

  # The argument of each replay line, paired with each word the line made,
  # in order: a raw word its one word, a usim key name the named key's press
  # and then its release.
  REPLAYED = keys_of("cadet-all-keys-input.events")
             .flat_map { /\A[0-7]{8}\z/.match?(_1) ? [[_1, :raw]] : [[_1, :press], [_1, :release]] }.freeze

  def words(name) = self.class.keys_of(name).map { Integer(_1, 8) }

  def test_the_replay_made_every_recorded_word
    assert_equal REPLAYED.size, words("cadet-all-keys.events").size
  end

  def test_each_recorded_word_is_the_table_word_of_the_key_its_replay_line_names
    assert_empty replay_mismatches(TABLE)
  end

  # A's and B's codes, press and release words swapped; their legends and
  # usim names kept.
  def test_two_keys_with_their_codes_and_words_swapped_disagree_with_the_replay
    a = stated(:cadet_key, id: :key_a)
    b = stated(:cadet_key, id: :key_b)
    swap = %i[code press release]
    database = DATABASE.replace(a, a.with(**b.to_h.slice(*swap))).replace(b, b.with(**a.to_h.slice(*swap)))
    assert_equal [%w[b press], %w[b release], %w[a press], %w[a release]],
                 replay_mismatches(LM::Keyboard.load(PROFILE, database:)).map { |(arg, part), _| [arg, part.to_s] }
  end

  def test_the_recording_holds_each_keys_press_then_release_in_key_number_order
    assert_equal KEYS.flat_map { [_1[:press], _1[:release]] }, words("cadet-all-keys.events")
  end

  def test_the_recording_has_the_reference_event_log_header
    header = File.foreach(File.join(FIXTURES, "cadet-keys.events")).first
    assert_equal header, File.foreach(File.join(FIXTURES, "cadet-all-keys.events")).first
  end

  def test_every_typed_word_is_a_key_of_the_table
    known = KEYS.flat_map { [_1[:press], _1[:release]] }
    assert_empty words("cadet-keys.events") - known
  end

  def test_each_shifting_pair_has_a_left_and_a_right_key
    hands = TABLE.fetch("cadet_shift_key").group_by { _1[:bit] }.transform_values { |rows| rows.map { _1[:hand] }.sort }
    assert_equal [%i[left right]] * 7, hands.values_at(0, 1, 2, 4, 5, 6, 7)
    assert_equal [[:single]] * 4, hands.values_at(3, 8, 9, 10)
  end

  # ---- The checks of the rules ----

  def test_a_release_word_without_bit_8_is_refused = assert_finds [:cadet_release], changed(rubout, release: 0o76200023)

  # Both words of the next key, so that the release rule still holds.
  def test_a_press_word_of_another_key_is_refused =
    assert_finds [:cadet_press], changed(rubout, press: 0o76200024, release: 0o76200424)

  # A key of the pair is given a name in place of its shift, so that it
  # keeps one kind of meaning.
  def test_a_left_shifting_key_with_no_partner_is_refused =
    assert_finds [:cadet_pair_no_right], unshifted(:key_right_shift, "RIGHT-SHIFT")

  def test_a_right_shifting_key_with_no_partner_is_refused =
    assert_finds [:cadet_pair_no_left], unshifted(:key_left_shift, "LEFT-SHIFT")

  # Repeat moved to the Shift keys' bit: it shares it with each of them.
  def test_a_single_key_sharing_its_bit_is_refused =
    assert_finds %i[cadet_single cadet_single], changed(repeat_shift, bit: 0)

  # Repeat moved to Mode lock's bit.
  def test_two_single_keys_on_one_bit_are_refused =
    assert_finds [[:duplicate, :cadet_shift_key, { bit: 9, hand: :single }]], changed(repeat_shift, bit: 9)

  def test_a_key_with_two_kinds_of_meaning_is_refused =
    assert_finds [[:duplicate, :cadet_meaning, { key: :key_alt_mode }]],
                 DATABASE.with(fresh(:cadet_key_char, key: :key_alt_mode, shift: 0, char: 0o33))

  def test_a_key_with_no_meaning_is_refused =
    assert_finds [:cadet_meaningless], DATABASE.without(stated(:cadet_key_raw, key: :key_alt_mode))

  def test_an_uncited_key_is_refused =
    assert_finds [:cited], uncited(:key_rubout)

  def test_two_keys_with_one_id_are_refused =
    assert_finds [[:duplicate, :cadet_key, { id: :key_rubout }]],
                 DATABASE.with(rubout.with(code: 0o177, press: 0o76200177, release: 0o76200577))

  # Left Shift given Rubout's number and words.
  def test_two_keys_with_one_number_are_refused =
    assert_finds [[:duplicate, :cadet_key, { code: 0o23 }]],
                 changed(stated(:cadet_key, id: :key_left_shift), code: 0o23, press: 0o76200023, release: 0o76200423)

  def test_two_keys_with_one_usim_name_are_refused =
    assert_finds [[:duplicate, :cadet_key_usim, { name: "rubout" }]],
                 changed(stated(:cadet_key_usim, key: :key_left_shift), name: "rubout")

  def test_a_shift_of_no_hand_is_refused =
    assert_finds [[:dangling, :cadet_shift_key, :hand]], changed(repeat_shift, hand: :middle)

  def test_a_usim_name_of_no_key_is_refused =
    assert_finds [[:dangling, :cadet_key_usim, :key]], changed(stated(:cadet_key_usim, key: :key_rubout), key: :key_none)

  def test_a_key_number_past_seven_bits_is_refused =
    assert_finds [[:misfit, :cadet_key, :code]], changed(rubout, code: 0o200, press: 0o76200200, release: 0o76200600)

  def test_a_word_past_24_bits_is_refused =
    assert_finds [[:misfit, :cadet_key, :press]], changed(rubout, press: 0o176200023)

  def test_a_release_word_past_24_bits_is_refused =
    assert_finds [[:misfit, :cadet_key, :release]], changed(rubout, release: 0o176200423)

  def test_two_rules_with_one_id_are_refused =
    assert_finds [[:duplicate, :keyboard_rule, { id: :kbd_word }]],
                 DATABASE.with(fresh(:keyboard_rule, id: :kbd_word, name: :other))

  def test_two_rules_with_one_name_are_refused =
    assert_finds [[:duplicate, :keyboard_rule, { name: :word }]],
                 DATABASE.with(fresh(:keyboard_rule, id: :kbd_other, name: :word))

  # A rule with a key's id: two facts of one name.
  def test_a_rule_and_a_key_with_one_id_are_refused =
    assert_finds [[:duplicate, :keyboard_fact, { name: :key_rubout }]],
                 DATABASE.with(fresh(:keyboard_rule, id: :key_rubout, name: :other))

  def test_a_key_with_two_names_is_refused =
    assert_finds [[:duplicate, :cadet_key_name, { key: :key_rubout }]],
                 DATABASE.with(fresh(:cadet_key_name, key: :key_rubout, name: "DELETE"))

  def test_a_key_with_two_raw_characters_is_refused =
    assert_finds [[:duplicate, :cadet_key_raw, { key: :key_alt_mode }]],
                 DATABASE.with(fresh(:cadet_key_raw, key: :key_alt_mode, char: 0o34))

  def test_a_raw_character_past_eight_bits_is_refused =
    assert_finds [[:misfit, :cadet_key_raw, :char]], changed(stated(:cadet_key_raw, key: :key_alt_mode), char: 0o400)

  def test_a_key_with_two_characters_for_one_shift_is_refused =
    assert_finds [[:duplicate, :cadet_key_char, { key: :key_four, shift: 0 }]],
                 DATABASE.with(fresh(:cadet_key_char, key: :key_four, shift: 0, char: 0o65))

  def test_a_character_for_a_third_shift_is_refused =
    assert_finds [[:misfit, :cadet_key_char, :shift]], changed(four_unshifted, shift: 2)

  def test_a_character_past_eight_bits_is_refused =
    assert_finds [[:misfit, :cadet_key_char, :char]], changed(four_unshifted, char: 0o400)

  # Repeat given a second shift, on a bit and hand no key holds.
  def test_a_key_with_two_shifts_is_refused =
    assert_finds [[:duplicate, :cadet_shift_key, { key: :key_repeat }]],
                 DATABASE.with(fresh(:cadet_shift_key, key: :key_repeat, bit: 3, hand: :left))

  def test_a_shift_bit_past_the_all_keys_up_word_is_refused =
    assert_finds [[:misfit, :cadet_shift_key, :bit]], changed(repeat_shift, bit: 11)

  def test_a_key_with_two_usim_names_is_refused =
    assert_finds [[:duplicate, :cadet_key_usim, { key: :key_rubout }]],
                 DATABASE.with(fresh(:cadet_key_usim, key: :key_rubout, name: "rubout2"))

  # Every constraint of strata/rules/keyboard.dl, as the built program
  # holds it, is the label of a case above; and every label a case names
  # is a constraint of the program (the shared metadata rules' included).
  def test_every_constraint_has_a_case
    rules = File.join(PROFILE, "strata", "rules", "keyboard.dl")
    program = PROGRAM.constraints.map { _1.statement.label.to_s }
    labels = PROGRAM.constraints.select { _1.statement.at.file == rules }.map { _1.statement.label.to_s }
    refute_empty labels
    cases = File.read(__FILE__).scan(/assert_finds (?:\[:(\w+)\]|%i\[([^\]]*)\])/).flatten.compact.flat_map(&:split)
    assert_equal [], labels - cases, "a constraint without a case"
    assert_equal [], cases - program, "a case of no constraint"
  end

  private

  # The recorded words whose replay line the table does not answer, each
  # with the line's argument and part: a usim key name must be the
  # cadet_key_usim name of the key whose press (release) word was recorded;
  # a raw word must be a word of a key with no usim name. A raw key gets no
  # evidence of its identity from the recording (the input holds its words,
  # not its name): its number rests on the cited sources.
  def replay_mismatches(table)
    keys = table.fetch("cadet_key").to_h { [_1[:id], _1] }
    named = table.fetch("cadet_key_usim").to_h { [_1[:name], keys.fetch(_1[:key])] }
    unnamed = (keys.values - named.values).flat_map { _1.values_at(:press, :release) }
    REPLAYED.zip(words("cadet-all-keys.events")).reject do |(arg, part), word|
      case part
      in :raw then Integer(arg, 8) == word && unnamed.include?(word)
      in :press | :release then named[arg]&.fetch(part) == word
      end
    end
  end

  # The one stated row of relation with the key's values.
  def stated(relation, **key) = DATABASE.fetch(relation, **key)

  # A row of relation, built from Ruby values.
  def fresh(relation, **values) = PROGRAM[relation].row.new(**values)

  # The table with row's columns changed.
  def changed(row, **columns) = DATABASE.replace(row, row.with(**columns))

  def rubout = stated(:cadet_key, id: :key_rubout)
  def repeat_shift = stated(:cadet_shift_key, key: :key_repeat)
  def four_unshifted = stated(:cadet_key_char, key: :key_four, shift: 0)

  # The table without fact's citations.
  def uncited(fact) = DATABASE.without(*%i[cite_lines cite_file].flat_map { DATABASE.rows(_1, fact:).to_a })

  # The table with key's shift replaced by the name name.
  def unshifted(key, name) = DATABASE.replace(stated(:cadet_shift_key, key:), fresh(:cadet_key_name, key:, name:))
end
