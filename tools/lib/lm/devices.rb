# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"

module LM
  # The device table, read with the vendored Strata from the facts
  # profiles/100/strata/devices.dl and the documents it cites,
  # profiles/100/strata/documents.dl (docs/device-contract.md;
  # docs/profile-datalog.md is the design). strata/rules/metadata.dl and
  # strata/rules/devices.dl check them: the citations, the marks, the
  # register ranges and the device record; those files list every check.
  # A table with findings raises Strata::Rejected, which carries them.
  # Strata reads the files with its own parser and never evaluates their
  # text as Ruby, and refuses a facts file holding anything but facts, or
  # a row of a relation the rules derive or do not declare (the relations
  # of strata/rules/extracted.dl among them, which this program does not
  # load).
  #
  # The model holds what the Ruby checks, the ones Datalog does not make,
  # read: each device's registers with their address ranges and io.json
  # names, and the cadr.dl ranges they lie in, the cited entries by id,
  # and the citation and mark relations of StrataTable::METADATA
  # (tests/tools/test_profile_devices.rb compares them with io.json,
  # cadr.dl, the usim pin, TODO.md and docs/compatibility.md). The device
  # record is read by LM::StateLayout, whose program loads these files too.
  # Strata hands out every relation's rows in the order of their columns
  # (LANGUAGE.md R11), so devices come by name and a device's cadr ranges
  # and io devices sorted.
  module Devices
    # A register's addresses, first to last, and the io.json names that place it.
    Register = Data.define(:id, :name, :first, :last, :io) do
      def range = first..last
    end
    # A cadr.dl address range: the name of the entry in its section.
    CadrRange = Data.define(:section, :name)
    Device = Data.define(:name, :bus, :cadr, :io_devices, :registers)
    # A cited entry: section is its device's name, or interrupts or bus_reset.
    Entry = Data.define(:id, :section, :name)
    Model = Data.define(:archive, :devices, :entries, :metadata) do
      def entry(id) = entries.fetch(id)
    end

    module_function

    def rules(profile_dir) = %w[metadata.dl devices.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl devices.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a table with findings raises Strata::Rejected,
    # which carries them.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    def build(model)
      StrataTable.check_ids_are_facts(model)
      Model.new(archive: model.fetch(:archive).to_h, devices: devices(model), entries: entries(model),
                metadata: StrataTable::METADATA.to_h { [_1, model.rows(_1.to_sym).map(&:to_h)] })
    end

    # The devices by name, each with its registers in address order.
    def devices(model)
      model.rows(:device).map do |device|
        Device.new(
          name: device.name, bus: device.bus,
          cadr: model.rows(:device_cadr, device: device.name).map { CadrRange.new(section: _1.section, name: _1.name) },
          io_devices: model.rows(:device_io, device: device.name).map(&:io_device),
          registers: model.rows(:register, device: device.name).map { register(model, _1) }.sort_by(&:first)
        )
      end
    end

    def register(model, row)
      range = model.fetch(:register_range, register: row.id)
      Register.new(id: row.id, name: row.name, first: range.first, last: range.last,
                   io: model.rows(:register_io, register: row.id).map(&:io))
    end

    # Every cited entry by id: section is its device's name, or interrupts
    # or bus_reset.
    def entries(model)
      [*%i[register behaviour].flat_map { |name| model.rows(name).map { [_1.id, _1.device.to_s, _1.name] } },
       *model.rows(:interrupt).map { [_1.id, "interrupts", _1.name] },
       *model.rows(:bus_reset).map { [_1.id, "bus_reset", _1.name] }]
        .sort.to_h { |id, section, name| [id, Entry.new(id:, section:, name:)] }
    end

    private_class_method :devices, :register, :entries
  end
end
