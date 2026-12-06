# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"

module LM
  # The io table, read with the vendored Strata from the facts
  # profiles/100/strata/io.dl, which profiles/100/extract writes from the
  # release, and the documents it cites (docs/profile-datalog.md is the
  # design). strata/rules/io.dl checks them, with metadata.dl and
  # extracted.dl: the windows, the device placement, and the device
  # table's registers against that placement, for which the program also
  # loads the cadr and device tables' rules and facts. A table with
  # findings raises Strata::Rejected, which carries them.
  #
  # The model holds what the generators read: the windows, by address,
  # and the device addresses, by name.
  module Io
    # A window of word addresses [first, limit), also reached with
    # alias_bit set.
    Window = Data.define(:name, :first, :limit, :alias_bit)
    # An ASSIGN that places device at word address in window.
    Device = Data.define(:name, :device, :address, :window)
    Model = Data.define(:archive, :windows, :devices)

    ABOUT = ["The io table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/io.dl, extracted.dl and metadata.dl",
             "say what must hold of these facts; docs/profile-datalog.md is the design."].freeze

    module_function

    def rules(profile_dir) =
      %w[metadata.dl extracted.dl cadr.dl devices.dl io.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl cadr.dl devices.dl io.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a table with findings raises Strata::Rejected,
    # which carries them.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    def build(model)
      StrataTable.check_ids_are_facts(model)
      Model.new(archive: model.fetch(:extracted_from).to_h,
                windows: model.rows(:io_window).map { Window.new(name: _1.window, first: _1.first, limit: _1.limit,
                                                                 alias_bit: _1.alias_bit) }.sort_by(&:first),
                devices: model.rows(:io_device).map { Device.new(name: _1.name, device: _1.device, address: _1.address,
                                                                 window: _1.window) }.sort_by(&:name))
    end
  end
end
