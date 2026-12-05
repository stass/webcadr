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

  # Each edit gives another version: an operation's text, a field's
  # width, and the code that emits.
  def test_one_edit_in_the_directory_changes_the_version
    base = A.version(JIT)
    edits = [["interface.json", '"t0": "call"', '"t0": "call with N"'],
             ["interface.json", '"name": "UPC", "member": "upc", "offset": 29008, "width": 4',
              '"name": "UPC", "member": "upc", "offset": 29008, "width": 8'],
             ["emit.c", "put(w, OP_I32_AND);", "put(w, OP_I32_OR);"]]
    versions = edits.map do |file, from, to|
      with_copy do |copy|
        edit(File.join(copy, file), from, to)
        A.version(copy)
      end
    end
    assert_equal edits.size + 1, [base, *versions].uniq.size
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

  def test_a_malformed_table_is_refused
    [['"value": 2, "meaning": "the bus', '"value": 4, "meaning": "the bus'],
     ['"offset": 29008, "width": 4', '"offset": 29010, "width": 4'],
     ['"params": ["i32"]', '"params": ["i64"]'],
     ['"params": ["i32"]', '"params": ["i32", "i32"]'],
     ['"params": ["i32", "i32", "i32", "i32"]', '"params": ["i32", "i32", "i32"]'],
     ['"results": ["i32"], "meaning": "a block', '"results": [], "meaning": "a block'],
     ['{ "index": 8, "name": "ROTATE"', '{ "index": 8, "name": "ALU"'],
     ['{ "index": 8, "name": "ROTATE"', '{ "index": 9, "name": "ROTATE"'],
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
