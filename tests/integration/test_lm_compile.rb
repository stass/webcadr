# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"

# lm dev compile's control-store form (docs/design-ucode-compiler.md 6.5): a
# store of zeros and MCR1's committed contents give modules that
# `wasm-tools validate` accepts as WebAssembly 1.0, the same bytes twice;
# a capacity below the module's size fails and writes no file; malformed
# files and a capacity above the bound are refused. `make check-unit` runs
# it with LM and WASM_TOOLS set.
#
#   LM=build/native/lm WASM_TOOLS=wasm-tools ruby tests/integration/test_lm_compile.rb
class TestLmCompile < Minitest::Test
  LM = ENV.fetch("LM")
  WASM_TOOLS = ENV.fetch("WASM_TOOLS", "wasm-tools")
  IMEM = File.expand_path("../fixtures/100/microload/mcr1.imem", __dir__)
  WORDS = 16_384
  BOUND = 8 * 1024 * 1024

  def compile(*args) = Open3.capture3(LM, "dev", "compile", *args)

  def with_store(bytes)
    Dir.mktmpdir do |dir|
      path = File.join(dir, "store.imem")
      File.binwrite(path, bytes)
      yield dir, path
    end
  end

  def validates?(path) = system(WASM_TOOLS, "validate", "--features=-all,wasm1", path, err: File::NULL)

  def test_a_zero_store_and_mcr1_emit_modules_that_validate_the_same_twice
    with_store("\0".b * 8 * WORDS) do |dir, zero|
      [zero, IMEM].each_with_index do |store, i|
        outs = %w[a b].map { File.join(dir, "#{i}#{_1}.wasm") }
        outs.each { |out| assert_equal 0, compile("--control-store", store, "-o", out).last.exitstatus }
        assert_equal File.binread(outs[0]), File.binread(outs[1])
        assert validates?(outs[0]), "#{store}: module does not validate"
      end
    end
  end

  # MCR1 compiled with and without inline forms: both validate and differ,
  # and the report names each compiled address with its word and the
  # operations its step calls; without inline forms every step calls
  # READ_SOURCES, WRITE_DESTINATION and its class's operation, which the
  # report lists in operation order.
  def test_the_report_and_no_inline_forms_on_mcr1
    Dir.mktmpdir do |dir|
      runs = [[], ["--no-inline-forms"]].map do |extra|
        out, report = %w[wasm txt].map { File.join(dir, "#{extra.size}.#{_1}") }
        stdout, _, status = compile(*extra, "--report", report, "--control-store", IMEM, "-o", out)
        assert_equal 0, status.exitstatus
        assert validates?(out), "#{extra}: module does not validate"
        lines = File.readlines(report, chomp: true)
        assert_match(/, #{lines.size} words compiled/, stdout)
        lines.each { assert_match(/\A[0-7]{5} [0-7]{16}( [A-Z_]+)+\z|\A[0-7]{5} [0-7]{16} -\z/, _1) }
        [File.binread(out), lines]
      end
      refute_equal runs[0][0], runs[1][0]
      assert_equal runs[0][1].map { _1[0, 22] }, runs[1][1].map { _1[0, 22] }
      every_call = / READ_SOURCES (WRITE_DESTINATION( RETURN)? (ALU|BYTE)|JUMP_CONDITION JUMP_TRANSFER( RETURN)?|DISPATCH)\z/
      runs[1][1].each { assert_match(every_call, _1) }
      assert_operator runs[0][1].count { _1.end_with?(" -") }, :>, 0
    end
  end

  def test_a_capacity_below_the_module_fails_and_writes_no_file
    with_store("\0".b * 8 * WORDS) do |dir, store|
      fits = File.join(dir, "fits.wasm")
      assert_equal 0, compile("--control-store", store, "-o", fits).last.exitstatus
      size = File.size(fits)
      exact = File.join(dir, "exact.wasm")
      assert_equal 0, compile("--capacity", size.to_s, "--control-store", store, "-o", exact).last.exitstatus
      out = File.join(dir, "over.wasm")
      _, err, status = compile("--capacity", (size - 1).to_s, "--control-store", store, "-o", out)
      refute status.success?
      assert_match(/does not fit #{size - 1} bytes/, err)
      refute File.exist?(out)
    end
  end

  def test_a_capacity_above_the_bound_is_refused
    with_store("\0".b * 8 * WORDS) do |dir, store|
      out = File.join(dir, "m.wasm")
      _, err, status = compile("--capacity", (BOUND + 1).to_s, "--control-store", store, "-o", out)
      assert_equal 2, status.exitstatus
      assert_match(/usage/, err)
      refute File.exist?(out)
    end
  end

  def test_malformed_control_store_files_are_refused
    wide = ("\0".b * 8 * WORDS).tap { _1[8 * 5 + 6] = "\x01" }
    [["\0".b * (8 * WORDS - 1), /holds 131071 bytes/], ["\0".b * (8 * WORDS + 1), /over 131072 bytes/],
     [wide, /at 00005 is wider than 48 bits/]].each do |bytes, reason|
      with_store(bytes) do |dir, store|
        out = File.join(dir, "m.wasm")
        _, err, status = compile("--control-store", store, "-o", out)
        refute status.success?
        assert_match reason, err
        refute File.exist?(out)
      end
    end
  end

  def test_both_forms_or_neither_is_a_usage_error
    with_store("\0".b * 8 * WORDS) do |dir, store|
      [["--control-store", store, "--prom", store, "-o", File.join(dir, "m.wasm")],
       ["--control-store", store], ["-o", File.join(dir, "m.wasm")]].each do |args|
        assert_equal 2, compile(*args).last.exitstatus, args.inspect
      end
    end
  end
end
