# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "fileutils"
require "minitest/autorun"
require "tmpdir"
require_relative "../../tools/lib/lm/t1_abi"

# T1's code ABI (tools/lib/lm/t1_abi.rb; docs/design-ucode-compiler.md
# 6.2): the committed header is the generator's output for src/jit, and
# the version, run over a copy of src/jit, changes with any one edit to
# the interface table or the emitter's code.
class TestT1Abi < Minitest::Test
  A = LM::T1Abi
  ROOT = File.expand_path("../..", __dir__)
  JIT = File.join(ROOT, "src/jit")

  def with_copy
    Dir.mktmpdir do |dir|
      copy = File.join(dir, "jit")
      FileUtils.cp_r(JIT, copy)
      yield copy
    end
  end

  def edit(path, from, to)
    text = File.read(path)
    raise "#{from} not in #{path}" unless text.include?(from)

    File.write(path, text.sub(from, to))
  end

  def test_the_committed_header_is_the_generators_output
    assert_equal File.read(File.join(ROOT, "include/lm/t1_abi.h")), A.header(JIT)
  end

  def test_the_version_is_the_sha256_of_each_file_named_and_sized_in_name_order
    Dir.mktmpdir do |dir|
      File.write(File.join(dir, "b.h"), "yz")
      File.write(File.join(dir, "a.c"), "x")
      assert_equal Digest::SHA256.digest("a.c\x001\x00xb.h\x002\x00yz"), A.version(dir)
    end
  end

  # An edit to each of an operation's text and argument row, a field's
  # width, an inline row and the code that emits a step.
  EDITS = [["interface.json", '"t0": "transfer_return"', '"t0": "transfer_return with N"'],
           ["interface.json", '"t0": "lm_cadr_alu_word", "arguments": ["M", "A"]',
            '"t0": "lm_cadr_alu_word", "arguments": ["A", "M"]'],
           ["interface.json", '"name": "UPC", "member": "upc", "offset": 29008, "width": 4',
            '"name": "UPC", "member": "upc", "offset": 29008, "width": 8'],
           ["forms.c", "[LM_CADR_ALU_AND] = { false, { 0x8,", "[LM_CADR_ALU_AND] = { false, { 0x9,"],
           ["emit.c", "(start.unpc + 1u) & ADDRESS_MASK", "(start.unpc + 2u) & ADDRESS_MASK"]].freeze

  # The versions `version` gives src/jit and each edited copy, distinct ones only.
  def distinct_versions(version)
    edited = EDITS.map do |file, from, to|
      with_copy do |copy|
        edit(File.join(copy, file), from, to)
        version.call(copy)
      end
    end
    [version.call(JIT), *edited].uniq.size
  end

  # The seeded generator of section 11's Key and ABI row: one that hashes
  # only the table's offsets and function types.
  def offsets_and_types(dir) =
    Digest::SHA256.digest(File.read(File.join(dir, "interface.json")).scan(/"offset": \d+|"types": \{[^}]*\}/).join)

  def test_one_edit_in_the_directory_changes_the_version
    assert_equal EDITS.size + 1, distinct_versions(A.method(:version))
  end

  def test_the_edits_catch_a_generator_that_hashes_only_offsets_and_types
    assert_operator distinct_versions(method(:offsets_and_types)), :<, EDITS.size + 1
  end

  def test_a_comment_a_new_file_or_a_rename_changes_the_version
    base = A.version(JIT)
    changed = [->(c) { File.write(File.join(c, "emit.c"), "/* */\n", mode: "a") },
               ->(c) { File.write(File.join(c, "notes.h"), "") },
               ->(c) { File.rename(File.join(c, "jit.h"), File.join(c, "jit2.h")) }]
    versions = changed.map do |change|
      with_copy do |copy|
        change.(copy)
        A.version(copy)
      end
    end
    assert_equal changed.size + 1, [base, *versions].uniq.size
  end

  # Anything but a regular source file in the directory is refused, so a
  # stray file cannot change the version unseen.
  def test_a_directory_link_or_stray_file_inside_is_refused
    [->(c) { Dir.mkdir(File.join(c, "sub")) }, ->(c) { File.symlink("emit.c", File.join(c, "link.c")) },
     ->(c) { File.write(File.join(c, ".DS_Store"), "") }, ->(c) { File.write(File.join(c, "emit.c~"), "") },
     ->(c) { File.write(File.join(c, "notes"), "") }].each do |change|
      with_copy do |copy|
        change.(copy)
        assert_raises(A::AbiError) { A.version(copy) }
      end
    end
  end

  def test_a_link_in_place_of_the_table_is_refused_unread
    with_copy do |copy|
      File.rename(File.join(copy, "interface.json"), File.join(copy, "table.json"))
      File.symlink("emit.c", File.join(copy, "interface.json"))
      assert_raises(A::AbiError) { A.header(copy) }
    end
  end

  def test_the_header_lists_each_operation_with_its_arguments_and_yields
    header = A.header(JIT)
    ["X(READ_SOURCES, 0, 0, 0, 0, LM_T1_YIELDS_SOURCES)",
     "X(WRITE_DESTINATION, 1, LM_T1_VALUE_RESULT, 0, 0, LM_T1_YIELDS_NOTHING)",
     "X(JUMP_CONDITION, 2, LM_T1_VALUE_M, LM_T1_VALUE_A, 0, LM_T1_YIELDS_RESULT)",
     "X(DISPATCH, 5, LM_T1_VALUE_M, LM_T1_VALUE_A, 0, LM_T1_YIELDS_NOTHING)",
     "X(BYTE, 7, LM_T1_VALUE_M, LM_T1_VALUE_A, 0, LM_T1_YIELDS_RESULT)",
     "#define LM_T1_OPERATIONS 8",
     "#define LM_T1_WORKING_RESULT_OFFSET 28"].each { assert_includes header, _1 }
  end

  def test_a_malformed_table_is_refused
    [['"value": 2, "meaning": "the bus', '"value": 4, "meaning": "the bus'],
     ['"offset": 29008, "width": 4', '"offset": 29010, "width": 4'],
     ['"params": ["i32"]', '"params": ["i64"]'],
     ['"params": ["i32"]', '"params": ["i32", "i32"]'],
     ['"params": ["i32", "i32", "i32", "i32"]', '"params": ["i32", "i32", "i32"]'],
     ['"results": ["i32"], "meaning": "a block', '"results": [], "meaning": "a block'],
     ['{ "index": 7, "name": "BYTE"', '{ "index": 7, "name": "ALU"'],
     ['{ "index": 7, "name": "BYTE"', '{ "index": 8, "name": "BYTE"'],
     ['"lm_cadr_alu_word", "arguments": ["M", "A"]', '"lm_cadr_alu_word", "arguments": ["M", "Q"]'],
     ['"lm_cadr_alu_word", "arguments": ["M", "A"]', '"lm_cadr_alu_word", "arguments": ["M", "A", "A", "RESULT"]'],
     ['"transfer_return", "arguments": [], "yields": []', '"transfer_return", "arguments": [], "yields": ["M_VALUE"]'],
     ['"transfer_return", "arguments": [], "yields": []', '"transfer_return", "arguments": [], "yields": "RESULT"'],
     ['"name": "RESULT", "member": "result"', '"name": "RESULTS", "member": "result"'],
     ['{ "index": 1, "name": "OPERATION"', '{ "index": 0, "name": "OPERATION"'],
     ['"name": "SLOT_BASE", "value": 1', '"name": "SLOT_BASE", "value": 0'],
     ['"name": "BLOCK_STEPS", "value": 32', '"name": "BLOCK_STEPS", "value": "32"']].each do |from, to|
      with_copy do |copy|
        edit(File.join(copy, "interface.json"), from, to)
        assert_raises(A::AbiError, from) { A.header(copy) }
      end
    end
  end
end
