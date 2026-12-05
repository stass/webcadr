# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/cadr"
require_relative "../../tools/lib/lm/uasm"

# The microassembler (tools/lib/lm/uasm.rb, tools/uasm) and the microload
# writer it uses (tools/lib/lm/microload.rb). The field cases are generated
# from profiles/100/strata/cadr.dl, so every field it defines is encoded at the
# bit range it states.
class TestUasm < Minitest::Test
  ROOT = File.expand_path("../..", __dir__)
  TABLE = LM::Cadr.profile
  SET = LM::Uasm::InstructionSet.new(TABLE)
  Microload = LM::Microload
  Uasm = LM::Uasm

  def assemble(text) = Uasm.assemble(text, set: SET)
  def word(text) = assemble(text).imem.fetch(0)
  def class_names = TABLE.code_tables.fetch("classes").map(&:name)
  def table_fields(klass) = TABLE.fields.select { _1.classes.include?(klass) && _1.name != "opcode" }
  def opcode_bits(klass) =
    TABLE.code_tables.fetch("classes").find { _1.name == klass }.code << TABLE.fields.find { _1.name == "opcode" }.low
  def ones(high, low) = ((1 << (high - low + 1)) - 1) << low

  # The default bits the table gives class klass's fields, leaving out the
  # fields that touch a bit of mask.
  def default_bits(klass, mask: 0)
    table_fields(klass).map do |field|
      next 0 if (ones(field.high, field.low) & mask).nonzero?

      field.class_defaults.fetch(klass, field.default_value) << field.low
    end.reduce(0, :|)
  end

  def test_every_field_of_every_class_is_encoded_at_its_bit_range
    class_names.each do |klass|
      table_fields(klass).each do |field|
        high, low = field.high, field.low
        all = (1 << (high - low + 1)) - 1
        rest = opcode_bits(klass) | default_bits(klass, mask: ones(high, low))
        [1, all].each do |value|
          assert_equal rest | (value << low), word("#{klass} #{field.name}=#{value}"), "#{klass} #{field.name}=#{value}"
        end
        assert_equal ones(high, low), word("#{klass} #{field.name}=#{all}") ^ rest, field.name
      end
    end
  end

  def test_every_class_sets_its_code_in_the_opcode_field_and_its_defaults
    class_names.each { assert_equal opcode_bits(_1) | default_bits(_1), word(_1.downcase) }
  end

  def test_every_dispatch_memory_field_is_encoded_with_odd_parity
    fields = TABLE.dispatch_memory.fields
    parity = fields.find { _1.name == "parity" }.low
    fields.reject { _1.name == "parity" }.each do |field|
      data = ones(field.high, field.low)
      expected = data | ((data.digits(2).sum.even? ? 1 : 0) << parity)
      assert_equal expected, assemble(".dmem 3 #{field.name}=#{data >> field.low}").dmem.fetch(3), field.name
    end
    assert_equal 1 << parity, assemble(".dmem 0 target=0").dmem.fetch(0)
  end

  def test_code_table_entries_and_labels_resolve_to_numbers
    image = assemble(<<~SRC)
      alu alu_function=alu_functions.SETM q_control=q_control.LOAD-Q
      jump jump_new_pc=there jump_test_kind=1 jump_test=jump_conditions.JUMP-ALWAYS
      .org 0o100
      there: dispatch misc=misc_functions.INSTRUCTION-STREAM
    SRC
    assert_equal opcode_bits("ALU") | (1 << 12) | (3 << 3) | 3, image.imem.fetch(0)
    assert_equal opcode_bits("JUMP") | (64 << 12) | (1 << 5) | 7, image.imem.fetch(1)
    assert_equal opcode_bits("DISPATCH") | (1 << 45) | (3 << 10), image.imem.fetch(64)
  end

  def test_unset_fields_take_the_assemblers_defaults
    assert_equal opcode_bits("ALU") | (1 << 12), word("alu")
    assert_equal opcode_bits("ALU"), word("alu output_bus=0")
    assert_equal opcode_bits("ALU") | (2 << 12), word("alu output_bus=output_bus.OUTPUT-SELECTOR-RIGHTSHIFT-1")
    assert_equal opcode_bits("BYTE") | (2 << 32) | (1 << 12), word("byte")
    assert_equal opcode_bits("BYTE") | (2 << 32) | (3 << 12), word("byte byte_mode=byte_modes.DPB")
    assert_equal opcode_bits("BYTE") | (2 << 32) | (3 << 12), word("byte byte_mr=1")
    assert_equal opcode_bits("BYTE") | (7 << 32) | (2 << 12), word("byte a_source=7 byte_mr=1 byte_sr=0")
    assert_equal opcode_bits("DISPATCH") | (1 << 45), word("dispatch")
    assert_equal opcode_bits("DISPATCH"), word("dispatch ilong=0")
  end

  def test_every_code_table_name_resolves_in_the_fields_linked_to_it
    alu = opcode_bits("ALU") | (1 << 12)
    assert_equal alu | (31 << 3), word("alu alu_function=alu_functions.M+M")
    assert_equal alu | (9 << 3), word("alu alu_function=conditional_alu.DIVIDE-FIRST-STEP alu_conditional=1") & ~(1 << 8)
    assert_equal opcode_bits("JUMP") | (3 << 8), word("jump jump_transfer=transfer_types.WRITE-I-MEM")
    assert_equal opcode_bits("ALU") | (1 << 12) | (1 << 31) | (13 << 26), word("alu m_functional=1 m_address=m_sources.reserved_13")
  end

  def test_dispatch_parity_follows_the_tables_rule
    assert_equal (1 << 17) | 3, assemble(".dmem 0 target=3").dmem.fetch(0)
    assert_equal 7, assemble(".dmem 0 target=7").dmem.fetch(0)
  end

  # The committed PROM image, listed by --read and written back by the
  # microload writer, gives the same bytes.
  def test_prom_image_reencodes_to_the_same_bytes
    prom = File.join(ROOT, "tests/fixtures/100/microload/promh.mcr")
    listing, err, status = Open3.capture3(File.join(ROOT, "tools/uasm"), "--read", prom)
    assert status.success?, err

    memories = listing.lines.map(&:split).group_by(&:first)
                      .transform_values { |rows| rows.to_h { |_, address, word| [Integer(address, 8), Integer(word, 8)] } }
    image = Microload::Image.new(**%i[imem dmem amem main].to_h { [_1, memories.fetch(_1.to_s, {})] })
    assert_equal File.binread(prom), Microload.file_bytes(Microload.stream(image))
  end

  def test_program_round_trips_through_both_microload_encodings
    image = assemble(<<~SRC)
      start: alu a_source=0x3ff m_source=63 dest_a_select=1 dest_a_address=1023 alu_function=25
             jump jump_new_pc=start jump_r=1 jump_p=1 jump_n=1
             .org 200
      far:   byte byte_mr=1 byte_sr=1 byte_length_minus_1=31 rotation=31 statistics=1 ilong=1
             .dmem 2047 target=far r=1 p=1
             .dmem 0 target=start
             .a 1023 0xffffffff
             .a 32 7 8 9
             .mem 0o1377 1 2
             .mem 4096 3
    SRC
    [%i[file_bytes file_words], %i[partition_bytes partition_words]].each do |write, read|
      loaded = Microload.image(Microload.public_send(read, Microload.public_send(write, Microload.stream(image))))
      image.to_h.each do |kind, memory|
        assert_equal memory, loaded.public_send(kind).slice(*memory.keys), "#{write} #{kind}"
        assert loaded.public_send(kind).except(*memory.keys).values.all?(&:zero?), "#{write} #{kind} padding"
      end
    end
  end

  def test_stream_ends_with_the_a_section_and_carries_main_blocks_after_it
    image = assemble(".mem 256 5\n")
    words = Microload.stream(image)
    sections = Microload.sections(words)
    assert_equal [Microload::MainSection.new(blocks: 1, first_block: 1, address: 256),
                  Microload::Section.new(kind: :amem, address: 0, words: [])], sections
    assert_equal 512, words.size
    assert_equal 5, words[256]
  end

  def test_errors_name_their_line
    cases = {
      "alu\nalu nonsense=1" => [Uasm::FieldError, 2, /unknown field nonsense/],
      "jump dest_a_select=1" => [Uasm::FieldError, 1, /not a JUMP field/],
      "frob a_source=1" => [Uasm::FieldError, 1, /unknown class frob/],
      "alu carry_in=2" => [Uasm::ValueError, 1, /does not fit 1 bits/],
      "alu opcode=0" => [Uasm::OverlapError, 1, /opcode overlaps opcode/],
      "alu m_source=1 m_address=1" => [Uasm::OverlapError, 1, /m_address overlaps m_source/],
      "alu q_control=1 q_control=2" => [Uasm::OverlapError, 1, /q_control overlaps/],
      "\njump jump_new_pc=nowhere" => [Uasm::ValueError, 2, /unknown label nowhere/],
      "alu alu_function=alu_functions.NOPE" => [Uasm::ValueError, 1, /no single entry NOPE/],
      "alu output_bus=q_control.LOAD-Q" => [Uasm::ValueError, 1, /output_bus takes no code from table q_control/],
"jump jump_transfer=transfer_types.FALL-THROUGH" => [Uasm::ValueError, 1, /transfer_types.FALL-THROUGH is not a JUMP code/],
"alu\njump jump_test=jump_conditions.JUMP-ALWAYS" => [Uasm::ValueError, 2, /jump_test needs jump_test_kind=1/],
"alu alu_function=conditional_alu.DIVIDE-FIRST-STEP" => [Uasm::ValueError, 1, /alu_function needs alu_conditional=1/],
"alu alu_function=alu_functions.ADD alu_conditional=1" => [Uasm::ValueError, 1, /alu_function needs alu_conditional=0/],
      ".mem 4194304 1" => [Uasm::AddressError, 1, /main address 4194304/],
      "alu alu_function=12x" => [Uasm::ParseError, 1, /bad number 12x/],
      "alu a_source" => [Uasm::ParseError, 1, /expected field=value/],
      "x: alu\nx: alu" => [Uasm::AddressError, 2, /bound twice/],
      ".org 5\nalu\n.org 5\nalu" => [Uasm::AddressError, 4, /loaded twice/],
      ".org 16384\nalu" => [Uasm::AddressError, 2, /outside/],
      ".a 1024 1" => [Uasm::AddressError, 1, /amem address 1024/],
      ".a 3 0x100000000" => [Uasm::ValueError, 1, /32 bits/],
      ".a 3" => [Uasm::ParseError, 1, /no words/],
      ".dmem 2048 target=1" => [Uasm::AddressError, 1, /dmem address 2048/],
      ".dmem 1 parity=1" => [Uasm::FieldError, 1, /computed/],
      ".dmem 1 rotation=1" => [Uasm::FieldError, 1, /unknown dispatch-memory field/],
      ".bogus 1" => [Uasm::ParseError, 1, /unknown directive/],
      "9x: alu" => [Uasm::ParseError, 1, /bad label/]
    }
    cases.each do |source, (error, line, message)|
      raised = assert_raises(error, source) { assemble(source) }
      assert_equal line, raised.line, source
      assert_match message, raised.message, source
      assert_match(/\Aline #{line}: /, raised.message, source)
    end
  end

  # The table's own checks are strata/rules/cadr.dl's; the assembler refuses a
  # table whose words the microload writer cannot hold, or without the
  # fields it fills itself.
  def test_a_table_the_assembler_cannot_use_is_refused
    wider = TABLE.memories.map { _1.name == "control_store" ? _1.with(word_bits: 64) : _1 }
    assert_raises(Uasm::TableError) { Uasm::InstructionSet.new(TABLE.with(memories: wider)) }
    assert_raises(Uasm::TableError) { Uasm::InstructionSet.new(TABLE.with(fields: TABLE.fields.reject { _1.name == "opcode" })) }
    no_parity = TABLE.dispatch_memory.fields.reject { _1.name == "parity" }
    assert_raises(Uasm::TableError) do
      Uasm::InstructionSet.new(TABLE.with(dispatch_memory: TABLE.dispatch_memory.with(fields: no_parity)))
    end
  end

  def test_label_on_an_org_line_names_the_address_after_the_org
    image = assemble("there: .org 100\nalu\njump jump_new_pc=there\n")
    assert_equal opcode_bits("JUMP") | (100 << 12), image.imem.fetch(101)
  end

  def test_non_ascii_line_is_refused_with_its_line
    raised = assert_raises(Uasm::ParseError) { assemble("alu\nalu ; \xFF\n".b) }
    assert_equal 2, raised.line
  end

  def test_writer_refuses_a_stream_the_reader_would_refuse
    pages = (Microload::MAX_STREAM_WORDS / Microload::BLOCK_WORDS)
    main = (0...pages).to_h { [_1 * 2 * Microload::BLOCK_WORDS, 1] }
    image = Microload::Image.new(imem: {}, dmem: {}, amem: {}, main:)
    assert_raises(Microload::FormatError) { Microload.stream(image) }
  end

  def test_writer_refuses_a_word_too_wide_for_its_memory
    image = Microload::Image.new(imem: {}, dmem: { 0 => 1 << 18 }, amem: {}, main: {})
    assert_raises(Microload::FormatError) { Microload.stream(image) }
  end

  def test_command_assembles_and_lists_a_program
    Dir.mktmpdir do |dir|
      source = File.join(dir, "p.uasm")
      output = File.join(dir, "p.mcr")
      File.write(source, "alu popj=1 ; return\n.a 5 0o17\n")
      _, err, status = Open3.capture3(File.join(ROOT, "tools/uasm"), "-o", output, source)
      assert status.success?, err

      listing, err, status = Open3.capture3(File.join(ROOT, "tools/uasm"), "--read", output)
      assert status.success?, err
      assert_equal ["imem 0 #{((1 << 42) | (1 << 12)).to_s(8)}", "amem 5 17"], listing.lines.map(&:chomp)

      File.write(source, "alu popj=2\n")
      _, err, status = Open3.capture3(File.join(ROOT, "tools/uasm"), "-o", output, source)
      refute status.success?
      assert_match(/uasm: line 1: popj=2/, err)
    end
  end
end
