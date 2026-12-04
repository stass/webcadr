# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "datalog"

module LM
  # The device table, read from the facts profiles/100/devices.dl and the
  # documents it cites, profiles/100/documents.dl (docs/device-contract.md;
  # docs/profile-datalog.md is the design). Loading runs
  # rules/metadata.dl and rules/devices.dl over them (LM::Datalog), whose
  # declarations and constraints check the citations, the marks, the
  # register ranges and the device record; those files list every check.
  #
  # The model holds what the Ruby checks, the ones Datalog does not make,
  # read: each
  # device's registers with their address ranges and io.json names, and
  # the cadr.json ranges they lie in, the cited entries by id, and the
  # exported citation and mark relations (tests/tools/test_profile_devices.rb
  # compares them with io.json, cadr.json, the usim pin, TODO.md and
  # docs/compatibility.md). The device record is read by LM::StateLayout,
  # whose run names these files too.
  module Devices
    # A register's addresses, first to last, and the io.json names that place it.
    Register = Data.define(:id, :name, :first, :last, :io) do
      def range = first..last
    end
    # A cadr.json address range: the entry name of its section.
    CadrRange = Data.define(:section, :name)
    Device = Data.define(:name, :bus, :cadr, :io_devices, :registers)
    # A cited entry: section is its device's name, or interrupts or bus_reset.
    Entry = Data.define(:id, :section, :name)
    Model = Data.define(:archive, :devices, :entries, :metadata) do
      def entry(id) = entries.fetch(id)
    end

    # The citation and mark relations, with the documents they cite, as
    # the model's metadata holds them (rules/metadata.dl).
    METADATA = {
      "archive" => { name: String, sha256: String },
      "document" => { doc: Symbol, title: String },
      "release_file" => { doc: Symbol, file: String, sha256: String },
      "commit" => { doc: Symbol, commit: String },
      "pin" => { doc: Symbol, file: String },
      "document_note" => { doc: Symbol, note: String },
      "cites_by" => { doc: Symbol, form: Symbol },
      "cite_lines" => { fact: Symbol, doc: Symbol, first: Integer, last: Integer },
      "cite_section" => { fact: Symbol, doc: Symbol, section: String, first: Integer, last: Integer },
      "cite_file" => { fact: Symbol, doc: Symbol, file: String, first: Integer, last: Integer },
      "cite_bytes" => { fact: Symbol, doc: Symbol, first: Integer, last: Integer },
      "status" => { fact: Symbol, status: Symbol },
      **%w[confirm default safety census discrepancy rule statement note].to_h { [_1, { fact: Symbol, text: String }] },
      "default_basis" => { fact: Symbol, basis: Symbol },
      "derived_from" => { fact: Symbol, source: Symbol }
    }.freeze

    # The relations the model is built from, besides METADATA.
    COLUMNS = {
      "device" => { name: Symbol, bus: Symbol },
      "device_cadr" => { device: Symbol, section: String, name: String },
      "device_io" => { device: Symbol, io_device: String },
      "register" => { id: Symbol, device: Symbol, name: Symbol, address: Integer, width: Integer, read: String,
                      write: String, power_on: String, bus_reset: String },
      "register_range" => { register: Symbol, bus: Symbol, first: Integer, last: Integer },
      "register_io" => { register: Symbol, io: String },
      "behaviour" => { id: Symbol, device: Symbol, name: Symbol },
      "interrupt" => { id: Symbol, name: Symbol },
      "bus_reset" => { id: Symbol, name: Symbol },
      **METADATA
    }.freeze

    # The relations documents.dl and devices.dl state; every other
    # relation is derived by the rules, so the facts cannot hold its rows.
    STATED = %w[archive document release_file commit pin document_note cites_by
                cite_lines cite_section cite_file cite_bytes status confirm default default_basis safety census
                discrepancy rule derived_from statement note
                devs_record devs_block device device_cadr device_io devs_field devs_reserved devs_bit devs_bound
                register register_last register_io register_layout register_devs behaviour interrupt bus_reset].freeze

    module_function

    # The facts files of the table, devices.dl with the documents it
    # cites, and its rules files. A test passes edited copies.
    def facts(profile_dir, devices: File.join(profile_dir, "devices.dl"),
              documents: File.join(profile_dir, "documents.dl")) = [documents, devices]

    def rules(profile_dir) = %w[metadata.dl devices.dl].map { File.join(profile_dir, "rules", _1) }

    def load(profile_dir, **files)
      relations = Datalog.load(facts: facts(profile_dir, **files), rules: rules(profile_dir), stated: STATED,
                               columns: COLUMNS)
      build(relations)
    end

    def build(relations)
      Model.new(archive: relations.fetch("archive").first, devices: devices(relations), entries: entries(relations),
                metadata: METADATA.keys.to_h { [_1, relations.fetch(_1)] })
    end

    # The devices by name, each with its registers in address order.
    def devices(relations)
      cadr, io = %w[device_cadr device_io].map { |name| relations.fetch(name).group_by { _1[:device] } }
      registers = registers(relations).group_by(&:first)
      relations.fetch("device").sort_by { _1[:name] }.map do |d|
        name = d[:name]
        Device.new(name:, bus: d[:bus],
                   cadr: cadr.fetch(name, []).map { CadrRange.new(section: _1[:section], name: _1[:name]) }
                             .sort_by { [_1.section, _1.name] },
                   io_devices: io.fetch(name, []).map { _1[:io_device] }.sort,
                   registers: registers.fetch(name, []).map(&:last).sort_by(&:first))
      end
    end

    # [device, Register] for every register.
    def registers(relations)
      ranges = relations.fetch("register_range").to_h { [_1[:register], _1] }
      io = relations.fetch("register_io").group_by { _1[:register] }
      relations.fetch("register").map do |r|
        range = ranges.fetch(r[:id])
        [r[:device], Register.new(id: r[:id], name: r[:name], first: range[:first], last: range[:last],
                                  io: io.fetch(r[:id], []).map { _1[:io] }.sort)]
      end
    end

    # Every cited entry by id.
    def entries(relations)
      listed = %w[register behaviour].flat_map { |name| relations.fetch(name).map { [_1[:id], _1[:device].to_s, _1[:name]] } } +
               %w[interrupt bus_reset].zip(%w[interrupts bus_reset]).flat_map do |name, section|
                 relations.fetch(name).map { [_1[:id], section, _1[:name]] }
               end
      listed.sort.to_h { |id, section, name| [id, Entry.new(id:, section:, name:)] }
    end

    private_class_method :devices, :registers, :entries
  end
end
