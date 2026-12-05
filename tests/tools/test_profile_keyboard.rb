# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/datalog"

# The Space Cadet keyboard table (profiles/100/keyboard.dl) against the
# reference's recording of every key (tests/fixtures/100/cadet-all-keys.events,
# made from cadet-all-keys-input.events as the table's kbd_recording rule
# says, each recorded word paired with the replay line that made it) and
# the older recording of
# the typed characters (cadet-keys.events), which cross-check usim's key
# names and word format (the recording holds inputs only, not the
# guest's response); and checks of rules/keyboard.dl, drawn by
# hand-broken copies of the table.
class TestProfileKeyboard < Minitest::Test
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  FIXTURES = File.expand_path("../fixtures/100", __dir__)
  STATED = %w[archive document release_file commit pin document_note cites_by
              cite_lines cite_section cite_file cite_bytes status confirm default default_basis safety census
              discrepancy rule derived_from statement note
              keyboard_rule cadet_key cadet_key_name cadet_key_raw cadet_key_char cadet_shift_key
              cadet_key_usim].freeze
  COLUMNS = {
    "cadet_key" => { id: Symbol, code: Integer, label: String, press: Integer, release: Integer },
    "cadet_shift_key" => { key: Symbol, bit: Integer, hand: Symbol },
    "cadet_key_usim" => { key: Symbol, name: String }
  }.freeze

  def self.load(keyboard: File.join(PROFILE, "keyboard.dl")) =
    LM::Datalog.load(facts: [File.join(PROFILE, "documents.dl"), keyboard],
                     rules: %w[metadata.dl keyboard.dl].map { File.join(PROFILE, "rules", _1) },
                     stated: STATED, columns: COLUMNS)

  TABLE = load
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
    table = edited(["code: 0o114, label: \"B\",\n    press: 0o76200114, release: 0o76200514",
                    "code: 0o123, label: \"B\",\n    press: 0o76200123, release: 0o76200523"],
                   ["code: 0o123, label: \"A\",\n    press: 0o76200123, release: 0o76200523",
                    "code: 0o114, label: \"A\",\n    press: 0o76200114, release: 0o76200514"]) { self.class.load(keyboard: _1) }
    assert_equal [%w[b press], %w[b release], %w[a press], %w[a release]],
                 replay_mismatches(table).map { |(arg, part), _| [arg, part.to_s] }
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

  def test_a_release_word_without_bit_8_is_refused
    assert_violates("cadet_release", ["release: 0o76200423", "release: 0o76200023"])
  end

  def test_a_press_word_of_another_key_is_refused
    assert_violates("cadet_press", ["press: 0o76200023,", "press: 0o76200024,"])
  end

  def test_a_shifting_key_with_no_partner_is_refused
    assert_violates("cadet_pair_no_right", ["  cadet_shift_key(bit: 0, hand: right).\n", ""])
  end

def test_a_key_with_two_kinds_of_meaning_is_refused
    assert_violates(/cadet_meaning.*lone per key/m, ["  cadet_key_raw(char: 0o33).\n", "  cadet_key_raw(char: 0o33).\n  cadet_key_char(shift: 0, char: 0o33).\n"])
  end

  def test_a_key_with_no_meaning_is_refused
    assert_violates("cadet_meaningless", ["  cadet_key_raw(char: 0o33).\n", ""])
  end

  def test_an_uncited_key_is_refused
    assert_violates("cited", ["  cite_lines(doc: kbd_cold, first: 796, last: 796).\n", ""],
                    ["  cite_file(doc: usim, file: \"sdl3-keyboard-cadet-scancodes.defs\",\n      first: 77, last: 77).\n", ""])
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

  def assert_violates(label, *edits)
    message = edited(*edits) { |path| assert_raises(LM::Datalog::Error) { self.class.load(keyboard: path) }.message }
    assert_match(label.is_a?(Regexp) ? label : /constraint #{label} violated/, message)
  end

  # Yields the path of a copy of keyboard.dl with each [from, to] edit made.
  def edited(*edits)
    text = edits.reduce(File.read(File.join(PROFILE, "keyboard.dl"))) do |t, (from, to)|
      assert_includes t, from
      t.sub(from, to)
    end
    Dir.mktmpdir do |dir|
      path = File.join(dir, "keyboard.dl")
      File.write(path, text)
      yield path
    end
  end
end
