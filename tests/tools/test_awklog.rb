# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# The vendored awklog (vendor/awklog) runs under the build's awk and is the
# upstream copy its README pins.

require "digest"
require "minitest/autorun"
require "open3"

class TestAwklog < Minitest::Test
  VENDOR = File.expand_path("../../vendor/awklog", __dir__)
  # make check-tools passes $(AWKLOG) and $(AWK); run directly, the test
  # takes the vendored wrapper and the awk on PATH.
  AWKLOG = ENV.fetch("AWKLOG", File.join(VENDOR, "awklog"))
  AWK = ENV.fetch("AWK", "awk")

  # The wrapper takes its engine and its error stream from the
  # environment; pin the engine and clear the rest, so the run is the
  # vendored one whatever the caller's environment holds.
  ENVIRONMENT = { "AWK" => AWK, "AWKLOG_AWK" => File.join(VENDOR, "awklog.awk"),
                  "AWKLOG_LIBEXEC" => nil, "AWKLOG_STDERR" => nil }.freeze

  def run_awklog(program, *args) = Open3.capture3(ENVIRONMENT, AWKLOG, *args, stdin_data: program)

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

  def test_vendored_files_match_the_pinned_digests
    pinned = File.read(File.join(VENDOR, "README")).scan(/^(\h{64})  (\S+)$/).to_h { [_2, _1] }
    assert_equal %w[LICENSE awklog awklog.awk], pinned.keys.sort
    pinned.each { |name, digest| assert_equal digest, Digest::SHA256.file(File.join(VENDOR, name)).hexdigest, name }
  end
end
