# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require_relative "strata_table"

module LM
  # The layout table, read with the vendored Strata from the facts
  # profiles/100/strata/layout.dl, which profiles/100/extract writes, and
  # the documents file profiles/100/strata/documents.dl
  # (profiles/100/README.md says what each section holds;
  # docs/profile-datalog.md is the design). strata/rules/metadata.dl,
  # extracted.dl and layout.dl check them: the citations, the marks and
  # the address layout; those files list every check. A table with
  # findings raises Strata::Rejected, which carries them. Strata reads the
  # files with its own parser and never evaluates their text as Ruby, and
  # refuses a facts file holding anything but facts, or a row of a
  # relation the rules derive or do not declare. No column is listed here:
  # the declarations of strata/rules/layout.dl are the table's one list of
  # columns, and the extractor writes the facts by them
  # (StrataTable.schema).
  #
  # The model holds every section as typed values, each cited thing with
  # its fact id, so a reader finds its citations and marks in the
  # exported metadata (citation(id), and the relations of EXPORTED).
  # A section whose header names a release list holds that header as a
  # Source; the release name a sub-object names is a Source too.
  module Layout
    class Error < LM::Error; end

    # A named source (strata/rules/extracted.dl source): the release's name of
    # kind kind (list, name, block, dispatch).
    Source = Data.define(:id, :kind, :name)
    # A DEFCONST or list entry: a release name and its integer value.
    Constant = Data.define(:id, :name, :value)
    Constants = Data.define(:form, :entries)
    Space = Data.define(:id, :page_size, :page_bits, :pointer_bits, :mapped_bits, :pages)
    # An AREA-LIST entry. pages and region_size are nil when the cold-load
    # lists leave the area out; sets are the cold-load lists it is on.
    Area = Data.define(:id, :number, :name, :pages, :region_size, :fixed, :sets)
    # sets maps each cold-load list's key (wired, read_only, ...) to its Source.
    Areas = Data.define(:source, :last_fixed, :sizes, :region_sizes, :sets, :entries)
    # A fixed area's place: its words from origin.
    Place = Data.define(:number, :name, :origin, :words)
    AreaLayout = Data.define(:id, :places, :dynamic_origin)
    Assignment = Data.define(:id, :shift, :init, :delta)
    Word = Data.define(:id, :name, :code, :value)
    SystemCommunication = Data.define(:source, :assignment, :entries)
    # A scratch-pad word; offset is nil where nothing places it (the temps).
    ScratchWord = Data.define(:id, :name, :index, :offset)
    ScratchList = Data.define(:source, :entries)
    ScratchPad = Data.define(:id, :pointers, :parameters, :temps)
    # A byte field: size bits from bit position.
    Byte = Data.define(:position, :size)
    # A cited byte field of its own (physical_page_data's pht_index, gc_data).
    Field = Data.define(:id, :position, :size)
    # A list entry whose value may be a byte specifier (byte non-nil).
    RegionBit = Data.define(:id, :name, :value, :byte)
    RegionBits = Data.define(:source, :entries)
    # A microcode DEF-DATA-FIELD.
    MicrocodeField = Data.define(:id, :name, :position, :size)
    # A PAGE-VALUES entry, with its microcode counterpart when it has one.
    PageValue = Data.define(:id, :name, :value, :byte, :microcode)
    PageHashFields = Data.define(:source, :entries, :microcode_only)
    # A cited integer of its own (probe_stride, no_entry, a hash constant).
    Value = Data.define(:id, :value)
    # A hash byte field: its size is size, or the assembler value
    # size_less.name less size_less.minus.
    HashByte = Data.define(:id, :position, :size, :size_less)
    SizeLess = Data.define(:name, :minus)
    PageHash = Data.define(:source, :byte_fields, :constants, :registers)
    LookupEnd = Data.define(:id, :value, :delete, :rule)
    # A ucadr.sym symbol: its memory and its address there.
    MemorySymbol = Data.define(:id, :name, :memory, :value)
    PageHashTable = Data.define(:id, :entry_words, :probe_stride, :cold_load_pages, :cold_load_entries, :page_hash, :end,
                                :registers)
    PhysicalPageData = Data.define(:id, :pht_index, :no_entry, :gc_data, :cold_load_pages, :cold_load_frames,
                                   :cold_load_memory_words)
    MapReload = Data.define(:source, :swap_statuses, :dispatch, :verify, :halting_map_statuses, :word, :map_bits,
                            :entry_bits)
    ByteValue = Data.define(:field, :value, :position)
    WiredMap = Data.define(:source, :byte_values, :map_bits, :access_code, :status_code, :meta_bits,
                           :representation_type, :extra_pdl_meta_bit, :oldspace_meta_bit, :wired_size, :rule)
    # A microcode ASSIGN of name to value.
    Assign = Data.define(:id, :name, :value)
    # A direct window; microcode and internal are nil for a window the
    # microcode does not assign.
    Window = Data.define(:id, :window, :name, :address, :literal, :position, :size, :microcode, :internal)
    LowestDirect = Data.define(:symbol, :initial, :initial_form)
    AddressWindows = Data.define(:id, :form, :entries, :lowest_direct)
    AMemoryArrays = Data.define(:source, :entries)
    Model = Data.define(:archive, :constants, :address_space, :areas, :area_layout, :system_communication,
                        :scratch_pad, :region_bits, :page_hash_fields, :page_hash_table, :physical_page_data,
                        :map_reload, :wired_map, :address_windows, :state_registers, :mouse_registers, :a_memory_arrays,
                        :metadata) do
      # "file:line" of the one citation of fact id.
      def citation(id)
        rows = metadata.fetch("cite_line").select { _1[:fact] == id }
        raise Error, "#{id} has #{rows.size} citations, not 1" unless rows.size == 1

        "#{rows.first[:file]}:#{rows.first[:line]}"
      end
    end

    # The relations the model's metadata holds: the shared relations an
    # extracted table states, the documents' titles and release files, and
    # the value a named source in a conflicts_with gives.
    EXPORTED = [*StrataTable::EXTRACTED_METADATA, "document", "release_file", "layout_source_value"].freeze

    # The header of strata/layout.dl.
    ABOUT = ["The layout table, written by profiles/100/extract from the System 100",
             "release; do not edit. strata/rules/layout.dl, extracted.dl and",
             "metadata.dl say what must hold of these facts; docs/profile-datalog.md",
             "is the design."].freeze

    module_function

    def rules(profile_dir) = %w[metadata.dl extracted.dl layout.dl].map { File.join(profile_dir, "strata", "rules", _1) }

    def facts(profile_dir) = %w[documents.dl layout.dl].map { File.join(profile_dir, "strata", _1) }

    # The program of the rules files, built once per process by a caller
    # that checks several databases.
    def program(profile_dir) = Strata.program(files: rules(profile_dir))

    def database(profile_dir, program: program(profile_dir)) = program.database(files: facts(profile_dir))

    # The model of the table; a table with findings raises Strata::Rejected,
    # which carries them.
    def load(profile_dir, database: database(profile_dir)) = build(database.check!)

    # The model of a checked database; the reader takes each relation's
    # rows by name, each row as its to_h.
    def build(model)
      StrataTable.check_ids_are_facts(model)
      Reader.new(model.program.relations.keys.to_h { [_1.to_s, model.rows(_1).map(&:to_h)] }).model
    end

    # Builds the model from the checked relations. Each section's reader
    # follows the relations the extractor writes for it
    # (strata/rules/layout.dl declares them).
    class Reader
      def initialize(relations)
        @relations = relations
        @sources = rows("source").to_h { [_1[:id], Source.new(**_1)] }
        @parts = rows("layout_part").to_h { [[_1[:owner], _1[:key]], _1[:part]] }
      end

      def model
        Model.new(archive: rows("archive").first, constants:, address_space:, areas:, area_layout:,
                  system_communication:, scratch_pad:, region_bits:, page_hash_fields:, page_hash_table:,
                  physical_page_data:, map_reload:, wired_map:, address_windows:, state_registers:, mouse_registers:,
                  a_memory_arrays:, metadata: EXPORTED.to_h { [_1, rows(_1)] })
      end

      private

      def rows(name) = @relations.fetch(name)

      def one(name)
        found = rows(name)
        raise Error, "layout: #{found.size} #{name} rows, not 1" unless found.size == 1

        found.first
      end

      def source(id) = @sources.fetch(id) { raise Error, "layout: no source #{id}" }

      # The fact owner's key names.
      def part(owner, key) = @parts.fetch([owner, key]) { raise Error, "layout: #{owner} has no #{key}" }

      # The source heading the section whose entries, relation's rows, name
      # it in their list column.
      def section_of(relation)
        lists = rows(relation).map { _1[:list] }.uniq
        raise Error, "layout: #{relation} names #{lists.size} lists, not 1" unless lists.size == 1

        source(lists.first)
      end

      def by(name, key) = rows(name).to_h { [_1.fetch(key), _1] }

      def constants
        Constants.new(form: one("layout_constants")[:form],
                      entries: rows("layout_constant").map { Constant.new(**_1) }.sort_by(&:name))
      end

      def address_space = Space.new(**one("layout_address_space"))

      def areas
        pages, sizes = by("layout_area_pages", :area), by("layout_area_region_size", :area)
        fixed = rows("layout_fixed_area").map { _1[:area] }
        sets = rows("layout_area_in_set").group_by { _1[:area] }
        entries = rows("layout_area").sort_by { _1[:number] }.map do |a|
          Area.new(id: a[:id], number: a[:number], name: a[:name], pages: pages[a[:id]]&.fetch(:pages),
                   region_size: sizes[a[:id]]&.fetch(:words), fixed: fixed.include?(a[:id]),
                   sets: sets.fetch(a[:id], []).map { _1[:set] }.sort)
        end
        list = section_of("layout_area")
        Areas.new(source: list, last_fixed: source(part(list.id, :last_fixed)), sizes: source(part(list.id, :sizes)),
                  region_sizes: source(part(list.id, :region_sizes)),
                  sets: rows("layout_area_set").to_h { [_1[:set], source(_1[:list])] }.sort.to_h, entries:)
      end

      def area_layout
        areas = rows("layout_area").to_h { [_1[:id], _1] }
        places = rows("layout_area_place").map do |p|
          area = areas.fetch(p[:area])
          Place.new(number: area[:number], name: area[:name], origin: p[:origin], words: p[:words])
        end
        AreaLayout.new(**one("layout_area_layout"), places: places.sort_by(&:number))
      end

      def system_communication
        list = section_of("layout_sys_com_word")
        SystemCommunication.new(source: list, assignment: Assignment.new(**by("layout_assignment", :id)
                                                                             .fetch(part(list.id, :assignment))),
                                entries: rows("layout_sys_com_word").map { Word.new(**_1.except(:list)) }
                                                                    .sort_by(&:code))
      end

      def scratch_pad
        pad = one("layout_scratch_pad")[:id]
        offsets = by("layout_scratch_offset", :word)
        words = rows("layout_scratch_word").group_by { _1[:list] }
        list = lambda do |key|
          header = source(part(pad, key))
          ScratchList.new(source: header,
                          entries: words.fetch(header.id, []).map do |w|
                            ScratchWord.new(**w.except(:list), offset: offsets[w[:id]]&.fetch(:offset))
                          end.sort_by(&:index))
        end
        ScratchPad.new(id: pad, pointers: list.(:pointers), parameters: list.(:parameters), temps: list.(:temps))
      end

      def bytes = @bytes ||= rows("layout_byte_spec").to_h { [_1[:entry], Byte.new(**_1.except(:entry))] }

      def microcode_fields = @microcode_fields ||= rows("layout_microcode_field").to_h { [_1[:id], MicrocodeField.new(**_1)] }

      def region_bits
        RegionBits.new(source: section_of("layout_region_bit"),
                       entries: rows("layout_region_bit").sort_by { _1[:ordinal] }.map do |r|
                         RegionBit.new(id: r[:id], name: r[:name], value: r[:value], byte: bytes[r[:id]])
                       end)
      end

      def page_hash_fields
        list = section_of("layout_page_value")
        entries = rows("layout_page_value").map do |v|
          PageValue.new(id: v[:id], name: v[:name], value: v[:value], byte: bytes[v[:id]],
                        microcode: @parts[[v[:id], :microcode]]&.then { microcode_fields.fetch(_1) })
        end
        only = rows("layout_microcode_only").select { _1[:list] == list.id }.map { microcode_fields.fetch(_1[:field]) }
        PageHashFields.new(source: list, entries: entries.sort_by(&:name), microcode_only: only.sort_by(&:name))
      end

      def values = @values ||= rows("layout_value").to_h { [_1[:id], Value.new(**_1)] }

      def symbols = @symbols ||= rows("layout_memory_symbol").to_h { [_1[:id], MemorySymbol.new(**_1)] }

      def page_hash_table
        table = one("layout_page_hash_table")
        id = table[:id]
        PageHashTable.new(**table, probe_stride: values.fetch(part(id, :probe_stride)), page_hash: page_hash(part(id, :hash)),
                                   end: lookup_end(part(id, :end)),
                                   registers: rows("layout_pht_register").select { _1[:table] == id }
                                                                         .sort_by { _1[:ordinal] }
                                                                         .map { symbols.fetch(_1[:symbol]) })
      end

      def page_hash(id)
        sizes, less = by("layout_hash_byte_size", :byte), by("layout_hash_byte_size_less", :byte)
        fields = rows("layout_hash_byte").select { _1[:page_hash] == id }.sort_by { _1[:ordinal] }.map do |b|
          HashByte.new(id: b[:id], position: b[:position], size: sizes[b[:id]]&.fetch(:size),
                       size_less: less[b[:id]]&.then { SizeLess.new(name: _1[:name], minus: _1[:minus]) })
        end
        constants = rows("layout_hash_constant").select { _1[:page_hash] == id }.sort_by { _1[:ordinal] }
                                               .map { Value.new(id: _1[:id], value: _1[:value]) }
        registers = rows("layout_hash_register").select { _1[:page_hash] == id }.sort_by { _1[:ordinal] }.map { _1[:name] }
        PageHash.new(source: source(id), byte_fields: fields, constants:, registers:)
      end

      def lookup_end(id)
        ending = by("layout_lookup_end", :id).fetch(id)
        LookupEnd.new(id:, value: ending[:ending], delete: source(part(id, :delete)), rule: ending[:rule])
      end

      def physical_page_data
        data = one("layout_physical_page_data")
        fields = rows("layout_field").to_h { [_1[:id], Field.new(**_1)] }
        PhysicalPageData.new(**data, pht_index: fields.fetch(part(data[:id], :pht_index)),
                                     no_entry: values.fetch(part(data[:id], :no_entry)),
                                     gc_data: fields.fetch(part(data[:id], :gc_data)))
      end

      def map_reload
        id = one("layout_map_reload")[:reload]
        verify = part(id, :verify)
        statuses = ->(name, key, owner) { rows(name).select { _1[key] == owner }.map { _1[:status] }.sort }
        MapReload.new(source: source(id), swap_statuses: statuses.("layout_swap_status", :reload, id),
                      dispatch: source(part(id, :dispatch)), verify: source(verify),
                      halting_map_statuses: statuses.("layout_halting_map_status", :verify, verify),
                      **%i[word map_bits entry_bits].to_h { [_1, microcode_fields.fetch(part(id, _1))] })
      end

      def wired_map
        wired = one("layout_wired_map")
        id = wired[:wired]
        WiredMap.new(**wired.except(:wired), source: source(id), wired_size: source(part(id, :wired_size)),
                     byte_values: rows("layout_wired_byte_value").select { _1[:wired] == id }
                                                                 .map { ByteValue.new(**_1.except(:wired)) }
                                                                 .sort_by(&:field))
      end

      def address_windows
        section = one("layout_address_windows")
        assigns = rows("layout_assign").to_h { [_1[:id], Assign.new(**_1)] }
        windows = rows("layout_window").select { _1[:section] == section[:id] }.map do |w|
          Window.new(**w.except(:section), **%i[microcode internal].to_h { [_1, @parts[[w[:id], _1]]&.then { |a| assigns.fetch(a) }] })
        end
        lowest = one("layout_lowest_direct")
        AddressWindows.new(**section, entries: windows.sort_by { [_1.address, _1.window] },
                                      lowest_direct: LowestDirect.new(symbol: symbols.fetch(lowest[:symbol]),
                                                                      initial: lowest[:initial],
                                                                      initial_form: source(lowest[:initial_form])))
      end

      def state_registers = rows("layout_state_register").sort_by { _1[:ordinal] }.map { symbols.fetch(_1[:symbol]) }

      def mouse_registers = rows("layout_mouse_register").map { symbols.fetch(_1[:symbol]) }

      def a_memory_arrays
        AMemoryArrays.new(source: section_of("layout_a_memory_array"),
                          entries: rows("layout_a_memory_array").map { Constant.new(**_1.except(:list)) }
                                                                 .sort_by(&:name))
      end
    end

    private_constant :Reader
  end
end
