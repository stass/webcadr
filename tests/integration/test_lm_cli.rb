# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"
require "zlib"

# The lm command line itself: the help, printed from main.c's command
# table, the lm dev group, --license and the messages for the common
# mistakes. The commands are read from `lm help` and `lm help dev`, so
# every row of the table is covered. `make check-unit` runs it with LM set.
#
#   LM=build/native/lm ruby tests/integration/test_lm_cli.rb
class TestLmCli < Minitest::Test
  LM = ENV.fetch("LM")
  ROOT = File.expand_path("../..", __dir__)
  FIXTURES = File.join(ROOT, "tests/fixtures/100/microload")
  PROM = File.join(FIXTURES, "promh.mcr")
  IMEM = File.join(FIXTURES, "mcr1.imem")

  def lm(*args) = Open3.capture3(LM, *args)

  # The command names a command list prints: its indented lines up to the blank line.
  def listed(*help) =
    lm("help", *help).first.lines.drop_while { _1 != "Commands:\n" && !_1.start_with?("Developer") }
      .drop(1).take_while { _1 != "\n" }.map { _1.split.first }

  def test_help_and_its_spellings_print_the_usage_on_stdout_and_exit_0
    expected = lm("help").first
    assert_match(/^usage: lm COMMAND/, expected)
    [["--help"], ["-h"]].each do |args|
      out, err, status = lm(*args)
      assert_equal [expected, "", 0], [out, err, status.exitstatus], args.inspect
    end
  end

  def test_no_arguments_prints_the_usage_on_stderr_and_exits_2
    out, err, status = lm
    assert_equal ["", 2], [out, status.exitstatus]
    assert_match(/^usage: lm COMMAND/, err)
  end

  def test_the_top_level_help_lists_the_user_commands_and_lm_help_dev_the_others
    assert_equal %w[label band census disasm boot state state-diff peer], listed
    assert_equal %w[boot state trace trace-compare micro-record micro-compare cut ucensus compile], listed("dev")
  end

  def test_every_command_has_help_with_synopsis_options_and_example_in_80_columns
    [[[], listed], [["dev"], listed("dev")]].each do |prefix, names|
      names.each do |name|
        out, err, status = lm("help", *prefix, name)
        assert_equal ["", 0], [err, status.exitstatus], name
        assert_match(/\Ausage: lm #{prefix.map { "#{_1} " }.join}#{Regexp.escape(name)} /, out, name)
        assert_match(/^Example:\n  lm /, out, name)
        assert_empty out.lines.select { _1.chomp.length > 79 }, name
        assert_equal out, lm(*prefix, name, "--help").first, name
        # Every option a synopsis names is among the options the help explains.
        flags = out.lines.take_while { _1 != "\n" }.join.scan(/(?<=\s)--?[a-z][-a-z]*/)
        flags.each { assert_match(/^  #{Regexp.escape(_1)}\b/, out, "#{name}: #{_1}") }
      end
    end
  end

  def test_developer_commands_run_only_under_lm_dev
    _, err, status = lm("trace", "--count", "1", "a", "b", "c")
    assert_equal 2, status.exitstatus
    assert_match(/lm: no command trace; run 'lm help'/, err)
    _, err, status = lm("dev", "label", "x")
    assert_equal 2, status.exitstatus
    assert_match(/no developer command label/, err)
    _, err, status = lm("help", "boot", "extra")
    assert_equal [2, "lm help: one command at a time\n"], [status.exitstatus, err]
  end

  def test_boot_refuses_the_developer_options_that_lm_dev_boot_takes
    %w[--measure --save-state-at].each do |option|
      _, err, status = lm("boot", "--steps", "1", option, "x", PROM, PROM)
      assert_equal 2, status.exitstatus
      assert_match(/\Alm boot: unknown option #{option}\nusage: lm boot /, err)
      assert_match(/^  #{option} /, lm("help", "dev", "boot").first)
    end
  end

  def test_a_usage_error_a_command_finds_prints_its_synopsis_from_the_table
    _, err, status = lm("dev", "cut", "--start", "1", PROM, PROM)
    assert_equal 2, status.exitstatus
    assert_equal "usage: lm dev cut [OPTIONS] --steps N PROM DISK\nRun 'lm help dev cut' for the options.\n", err
  end

  def test_license_prints_the_mit_licence_and_names_the_agpl_release
    out, _, status = lm("--license")
    assert_equal 0, status.exitstatus
    licence = File.read(File.join(ROOT, "LICENSE"))[/^Copyright.*?^SOFTWARE\.\n/m]
    assert_includes out, licence
    assert_match(/Affero General Public License, version 3 or later/, out)
    assert_match(%r{tests/fixtures/COPYING\.AGPL-3\.0}, out)
  end

  def test_a_gzip_compressed_disk_is_named_as_such
    Dir.mktmpdir do |dir|
      path = File.join(dir, "disk.img.gz")
      Zlib::GzipWriter.open(path) { _1.write("\0" * 4096) }
      _, err, status = lm("label", path)
      assert_equal 1, status.exitstatus
      assert_match(/this looks gzip-compressed; gunzip it first/, err)
    end
  end

  def test_a_disk_given_as_the_prom_is_named_as_such
    _, err, status = lm("boot", "--steps", "1", IMEM, PROM)
    assert_equal 2, status.exitstatus
    assert_match(/not the profile's PROM image: it is larger than a PROM; is it the disk\?/, err)
  end

  def test_an_output_that_exists_is_named_as_such
    Dir.mktmpdir do |dir|
      out = File.join(dir, "t1.wasm")
      File.write(out, "")
      _, err, status = lm("dev", "compile", "--control-store", IMEM, "-o", out)
      refute_equal 0, status.exitstatus
      assert_match(/t1\.wasm: it exists; lm does not overwrite files/, err)
    end
  end

  def test_a_state_refusal_says_why_in_words_and_names_the_rule
    _, err, status = lm("state", IMEM)
    refute_equal 0, status.exitstatus
    assert_match(/mcr1\.imem: .*state image.* \(rule [A-Z]\d+\)\n\z/, err)
  end
end
