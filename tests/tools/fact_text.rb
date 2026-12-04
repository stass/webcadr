# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../../tools/lib/lm/datalog/facts_text"

# A facts file as the rule tests edit it: every fact on a line of its own
# with its arguments in column order, unnamed, and every comment and blank
# line where it stands. A block's facts are written out with the block's
# id, and a string's adjacent literals as one, so the facts state the same
# rows in the same order (docs/profile-datalog.md section 7). A rule
# test's text edit then names a fact by one line whatever the file's
# layout, and the edited text loads as it is.
module FactText
  # The columns of every relation the files at paths declare, in order.
  def self.columns(paths) =
    paths.flat_map { File.read(_1).gsub(/%.*$/, "").scan(/^#decl\s+(\w+)\(([^)]*)\)/) }
         .to_h { |name, list| [name, list.split(",").map { _1.split(":").first.strip }] }

  # The declared columns of the profile's rules files.
  def self.profile_columns(profile) = columns(Dir[File.join(profile, "rules", "*.dl")].sort)

  # text with every fact positional on a line of its own; columns gives
  # the column order of every relation a fact names its arguments for.
  def self.flatten(text, columns:)
    LM::Datalog::FactsText.read(text).map do |item|
      item.is_a?(LM::Datalog::FactsText::Line) ? item.text : positional(item, columns)
    end.join("\n").then { "#{_1}\n" }
  end

  def self.positional(fact, columns)
    unnamed, named = fact.arguments.partition { _1.name.nil? }
    rest = named.empty? ? [] : columns.fetch(fact.relation).drop(unnamed.size)
    unless named.map(&:name).sort == rest.sort
      raise ArgumentError, "#{fact.relation} at line #{fact.line} names #{named.map(&:name)}, not #{rest}"
    end

    values = [*unnamed.map(&:text), *rest.map { |column| named.find { _1.name == column }.text }]
    values.empty? ? "#{fact.relation}." : "#{fact.relation}(#{values.join(', ')})."
  end
  private_class_method :positional
end
