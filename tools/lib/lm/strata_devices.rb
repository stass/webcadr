# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "../../../vendor/strata/lib/strata"
require_relative "devices"

module LM
  # The device table read with the vendored Strata, for the Strata trial
  # (docs/strata-trial.md): the facts profiles/100/strata/devices.dl and
  # documents.dl, checked by strata/rules/metadata.dl and
  # strata/rules/devices.dl, which list every check. It builds the same
  # LM::Devices::Model as LM::Devices, which reads the awklog copy of the
  # table; tests/tools/test_strata_devices.rb requires the two models to
  # be equal.
  #
  # Strata reads the files with its own parser and never evaluates their
  # text as Ruby. It also refuses what the awklog loader's list of stated
  # relations refuses: a facts file holding anything but facts, or a row
  # of a relation the rules state or derive or do not declare (the
  # relations of strata/rules/extracted.dl, which this program does not
  # load).
  #
  # Strata hands out every relation's rows in the order of their columns
  # (LANGUAGE.md R11), so devices come by name and a device's cadr ranges
  # and io devices sorted, as LM::Devices sorts them.
  module StrataDevices
    class Error < LM::Error; end

    # The relations the model's metadata holds (rules/metadata.dl).
    METADATA = %w[archive document release_file commit pin document_note cites_by
                  cite_lines cite_section cite_file cite_bytes status confirm default default_basis safety census
                  discrepancy rule derived_from statement note].freeze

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
      check_ids_are_facts(model)
      Devices::Model.new(archive: model.fetch(:archive).to_h, devices: devices(model), entries: entries(model),
                         metadata: METADATA.to_h { [_1, model.rows(_1.to_sym).map(&:to_h)] })
    end

    # Every row of a relation whose first column is named id is a fact: it
    # has the row fact(name: id, relation:) (docs/profile-datalog.md
    # section 2), so a cited relation a rules file leaves out of fact,
    # which would escape every constraint over fact, fails here.
    def check_ids_are_facts(model)
      model.program.relations.each_value.select { _1.column_names.first == :id }.each do |relation|
        missing = model.rows(relation.name).find { !model.find(:fact, name: _1.id, relation: relation.name) }
        raise Error, "#{relation.name}(id: :#{missing.id}) has no row fact(name: :#{missing.id})" if missing
      end
    end

    # The devices by name, each with its registers in address order.
    def devices(model)
      model.rows(:device).map do |device|
        Devices::Device.new(
          name: device.name, bus: device.bus,
          cadr: model.rows(:device_cadr, device: device.name).map { Devices::CadrRange.new(section: _1.section, name: _1.name) },
          io_devices: model.rows(:device_io, device: device.name).map(&:io_device),
          registers: model.rows(:register, device: device.name).map { register(model, _1) }.sort_by(&:first)
        )
      end
    end

    def register(model, row)
      range = model.fetch(:register_range, register: row.id)
      Devices::Register.new(id: row.id, name: row.name, first: range.first, last: range.last,
                            io: model.rows(:register_io, register: row.id).map(&:io))
    end

    # Every cited entry by id: section is its device's name, or interrupts
    # or bus_reset.
    def entries(model)
      [*%i[register behaviour].flat_map { |name| model.rows(name).map { [_1.id, _1.device.to_s, _1.name] } },
       *model.rows(:interrupt).map { [_1.id, "interrupts", _1.name] },
       *model.rows(:bus_reset).map { [_1.id, "bus_reset", _1.name] }]
        .sort.to_h { |id, section, name| [id, Devices::Entry.new(id:, section:, name:)] }
    end

    private_class_method :check_ids_are_facts, :devices, :register, :entries
  end
end
