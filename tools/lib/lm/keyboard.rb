# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "datalog"

module LM
  # The Space Cadet keyboard table, read from the facts
  # profiles/100/keyboard.dl and the documents it cites,
  # profiles/100/documents.dl. Loading runs rules/metadata.dl and
  # rules/keyboard.dl over them (LM::Datalog), whose constraints check the
  # citations, the word format, each key's one kind of meaning and the
  # shifting pairs. The keymap generator (tools/gen-keymap) and the
  # table's test read it.
  module Keyboard
    PROFILE = File.expand_path("../../../profiles/100", __dir__)

    # The relations documents.dl and keyboard.dl state; every other
    # relation is derived by the rules, so the facts cannot hold its rows.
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

    module_function

    # The table's relations (COLUMNS) as rows of hashes. A test passes an
    # edited copy of keyboard.dl.
    def load(profile_dir = PROFILE, keyboard: File.join(profile_dir, "keyboard.dl")) =
      Datalog.load(facts: [File.join(profile_dir, "documents.dl"), keyboard],
                   rules: %w[metadata.dl keyboard.dl].map { File.join(profile_dir, "rules", _1) },
                   stated: STATED, columns: COLUMNS)
  end
end
