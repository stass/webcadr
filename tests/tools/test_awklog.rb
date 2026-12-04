# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# The vendored awklog (vendor/awklog) runs under the build's awk, is the
# upstream copy its README pins, and refuses what the profile tables'
# standard invocation (docs/profile-datalog.md section 4) must refuse.

require "digest"
require "minitest/autorun"
require "open3"

class TestAwklog < Minitest::Test
  VENDOR = File.expand_path("../../vendor/awklog", __dir__)
  # Always the vendored wrapper, by its own path, never an ambient AWKLOG
  # or a PATH lookup: the digest test checks the very files run here. AWK
  # is a trusted toolchain input like the compiler: make check-tools
  # passes $(AWK), and run directly the test takes the awk on PATH.
  AWKLOG = File.join(VENDOR, "awklog")
  AWKLOG_AWK = File.join(VENDOR, "awklog.awk")
  AWK = ENV.fetch("AWK", "awk")
  # The profile tables' standard invocation.
  STANDARD = %w[-T -W -E -F tsv].freeze

  # The wrapper takes its engine and its error stream from the
  # environment; pin the engine and clear the rest, so the run is the
  # vendored one whatever the caller's environment holds.
  ENVIRONMENT = { "AWK" => AWK, "AWKLOG_AWK" => AWKLOG_AWK,
                  "AWKLOG_LIBEXEC" => nil, "AWKLOG_STDERR" => nil }.freeze

  # [path, argv0] so Ruby never word-splits the path through a shell.
  def run_awklog(program, *args) = Open3.capture3(ENVIRONMENT, [AWKLOG, AWKLOG], *args, stdin_data: program)

  def test_tsv_query_reads_octal_and_computes_bitwise_masks
    program = <<~DL
      field(opcode, 0o13, 5).
      field(dest, 0o0, 0o13).
      mask(F, shl(shl(1, W) - 1, P)) :- field(F, P, W).
    DL
    out, err, status = run_awklog(program, "-s", "-F", "tsv", "-q", "mask(F, M)?")
    assert status.success?, err
    assert_equal "dest\t2047\nopcode\t63488\n", out
  end

  def test_violated_labelled_constraint_fails_with_its_label
    program = <<~DL
      field(a, 0, 4).
      field(b, 2, 4).
      overlap :: :- field(X, P, W), field(Y, Q, _), X != Y, P <= Q, Q < P + W.
    DL
    out, err, status = run_awklog(program)
    assert_equal [1, ""], [status.exitstatus, out]
    assert_match(/constraint overlap violated: X=a, P=0, W=4, Y=b, Q=2/, err)
  end

  # Without -W a rule's misspelt predicate is only a warning and reads as
  # empty, so the constraint can never fire and the export succeeds.
  def test_standard_invocation_fails_a_constraint_on_a_misspelt_predicate
    program = <<~DL
      #decl field(name: symbol, offset: 0..100, width: 1..32).
      field(a, 0, 4).
      field(b, 2, 4).
      overlap :: :- feild(X, P, W), field(Y, Q, _), X != Y, P <= Q, Q < P + W.
    DL
    out, err, status = run_awklog(program, *STANDARD)
    assert_equal [1, ""], [status.exitstatus, out]
    assert_match(%r{error: undefined predicate feild/3}, err)
  end

  # Uniqueness is declared on each id-bearing relation's own id column:
  # two rows with one id would project to a single fact(Id, Relation) row.
  def test_lone_per_id_on_the_relation_itself_fails_two_rows_with_one_id
    program = <<~DL
      #decl item(id: symbol, address: 0..100) lone per id.
      item(irq, 1).
      item(irq, 2).
    DL
    out, err, status = run_awklog(program, *STANDARD)
    assert_equal [1, ""], [status.exitstatus, out]
    assert_match(/item: 2 rows for id=irq \(lone per id\)/, err)
  end

  def test_the_files_run_are_the_vendored_ones_the_readme_pins
    pinned = File.read(File.join(VENDOR, "README")).scan(/^(\h{64})  (\S+)$/).to_h { [File.join(VENDOR, _2), _1] }
    assert_equal [File.join(VENDOR, "LICENSE"), AWKLOG, AWKLOG_AWK].sort, pinned.keys.sort
    pinned.each { |path, digest| assert_equal digest, Digest::SHA256.file(path).hexdigest, path }
  end
end
