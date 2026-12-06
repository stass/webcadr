# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/state_samples"

# lm state's summary of an image, its handling of an input that is not a
# regular file, which it refuses at once and never waits on, and of the file
# --rewrite writes, which never replaces a file and never leaves a partial
# one behind.
class TestLmState < Minitest::Test
  LM = ENV.fetch("LM")
  PATIENCE = 10 # seconds; a refusal takes milliseconds
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  # Images every reader accepts (tests/fuzz/state-image-seeds): V, complete;
  # Vp, partial (IMEM and DMEM omitted); Vt, with icount 7 and vtime 6.
  IMAGES = ::LM::StateSamples
           .base_images(::LM::StateLayout.load(PROFILE), ::LM::StateSamples.prom_sha256(PROFILE))
           .to_h.transform_values { _1.bytes.freeze }.freeze
  IMAGE = IMAGES.fetch("V")

  # Runs lm with args; the status, or nil when it was still running after PATIENCE.
  def lm_within_patience(*args)
    Open3.popen3(LM, *args) do |stdin, _out, _err, wait|
      stdin.close
      next wait.value if wait.join(PATIENCE)

      Process.kill("KILL", wait.pid)
      wait.join
      nil
    end
  end

  # lm state NAME's image: the summary lines, standard error and exit status.
  def summary(name, dir)
    path = File.join(dir, "#{name}.lmstate")
    File.binwrite(path, IMAGES.fetch(name))
    out, err, status = Open3.capture3(LM, "state", path)
    [out.lines.map(&:chomp), err, status.exitstatus]
  end

  def test_state_summarises_a_complete_image_line_by_line
    Dir.mktmpdir do |dir|
      lines, err, status = summary("V", dir)
      assert_equal [0, ""], [status, err], err
      assert_equal ["version 3", "file size #{IMAGE.bytesize}", "complete image", "imem present", "dmem present",
                    "disk blocks 8"], lines.first(6)
      assert_match(/\Adisk sha256 \h{64}\z/, lines[6])
      assert_equal ["band LOD1 first 4 length 2", "microload MCR1 first 6 length 2"],
                   lines.grep(/\A(band|microload) /)
      assert_equal 2, lines.grep(/\A  sha256 \h{64}\z/).size
      assert_equal %w[prom imem dmem], lines.grep(/\A(prom|imem|dmem) sha256 \h{64}\z/).map { _1.split.first }
      assert_includes lines, "frames 4 configured, 2 recorded"
      assert_includes lines, "disk write generation 2, 2 blocks recorded"
      assert_includes lines, "overlay #{'0' * 32}"
      assert_equal ["steps 0", "icount 0", "vtime 0", "events 0", "upc 00000", "halted no", "mode 000"], lines.last(7)
    end
  end

  def test_state_summary_names_a_partial_image_and_the_counters_it_holds
    Dir.mktmpdir do |dir|
      lines, err, status = summary("Vp", dir)
      assert_equal [0, ""], [status, err]
      assert_equal ["partial image", "imem omitted", "dmem omitted"], lines[2, 3]
      lines, = summary("Vt", dir)
      assert_equal ["icount 7", "vtime 6"], lines.grep(/\A(icount|vtime) /)
    end
  end

  def test_state_refuses_a_damaged_image_with_its_rule_and_bad_usage_with_exit_2
    Dir.mktmpdir do |dir|
      damaged = File.join(dir, "damaged.lmstate")
      File.binwrite(damaged, IMAGE.byteslice(0, IMAGE.bytesize - 1))
      out, err, status = Open3.capture3(LM, "state", damaged)
      assert_equal [1, ""], [status.exitstatus, out]
      assert_match(/\Alm state: .*damaged\.lmstate: .+ \(rule F\d+\)\n\z/, err)
      _, err, status = Open3.capture3(LM, "state")
      assert_equal 2, status.exitstatus
      assert_match(/^usage: lm state IMAGE/, err)
    end
  end

  def test_state_refuses_a_fifo_without_waiting_for_a_writer
    Dir.mktmpdir do |dir|
      fifo = File.join(dir, "image.lmstate")
      File.mkfifo(fifo)
      status = lm_within_patience("state", fifo)
      refute_nil status, "lm state waited on a FIFO"
      refute status.success?
    end
  end

  def test_rewrite_writes_the_image_it_read
    Dir.mktmpdir do |dir|
      input, output = write_input(dir), File.join(dir, "out.lmstate")
      assert system(LM, "dev", "state", "--rewrite", input, output, err: File::NULL)
      assert_equal IMAGE, File.binread(output)
      assert_equal 0o600, File.stat(output).mode & 0o777
    end
  end

  def test_rewrite_refuses_an_existing_target_and_leaves_it_untouched
    Dir.mktmpdir do |dir|
      input, output = write_input(dir), File.join(dir, "out.lmstate")
      File.binwrite(output, "kept")
      refute system(LM, "dev", "state", "--rewrite", input, output, err: File::NULL)
      assert_equal "kept", File.binread(output)
      assert_equal %w[in.lmstate out.lmstate], Dir.children(dir).sort
    end
  end

  # A file-size limit below the image's size fails the write part way.
  def test_a_failed_rewrite_leaves_neither_the_target_nor_a_temporary
    Dir.mktmpdir do |dir|
      input, output = write_input(dir), File.join(dir, "out.lmstate")
      limited = 'trap "" XFSZ; ulimit -f 4; exec "$0" "$@"'
      refute system("/bin/sh", "-c", limited, LM, "dev", "state", "--rewrite", input, output, err: File::NULL)
      assert_equal %w[in.lmstate], Dir.children(dir)
    end
  end

  private

  def write_input(dir) = File.join(dir, "in.lmstate").tap { File.binwrite(_1, IMAGE) }
end
