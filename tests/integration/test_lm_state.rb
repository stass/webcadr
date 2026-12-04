# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"
require_relative "../../tools/lib/lm/state_samples"

# lm state's handling of an input that is not a regular file, which it
# refuses at once and never waits on, and of the file --rewrite writes,
# which never replaces a file and never leaves a partial one behind.
class TestLmState < Minitest::Test
  LM = ENV.fetch("LM")
  PATIENCE = 10 # seconds; a refusal takes milliseconds
  PROFILE = File.expand_path("../../profiles/100", __dir__)
  # A complete image every reader accepts (tests/fuzz/state-image-seeds).
  IMAGE = ::LM::StateSamples
          .base_images(::LM::StateLayout.load(PROFILE), ::LM::StateSamples.prom_sha256(PROFILE))
          .to_h.fetch("V").bytes.freeze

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
      assert system(LM, "state", "--rewrite", input, output, err: File::NULL)
      assert_equal IMAGE, File.binread(output)
      assert_equal 0o600, File.stat(output).mode & 0o777
    end
  end

  def test_rewrite_refuses_an_existing_target_and_leaves_it_untouched
    Dir.mktmpdir do |dir|
      input, output = write_input(dir), File.join(dir, "out.lmstate")
      File.binwrite(output, "kept")
      refute system(LM, "state", "--rewrite", input, output, err: File::NULL)
      assert_equal "kept", File.binread(output)
      assert_equal %w[in.lmstate out.lmstate], Dir.children(dir).sort
    end
  end

  # A file-size limit below the image's size fails the write part way.
  def test_a_failed_rewrite_leaves_neither_the_target_nor_a_temporary
    Dir.mktmpdir do |dir|
      input, output = write_input(dir), File.join(dir, "out.lmstate")
      limited = 'trap "" XFSZ; ulimit -f 4; exec "$0" "$@"'
      refute system("/bin/sh", "-c", limited, LM, "state", "--rewrite", input, output, err: File::NULL)
      assert_equal %w[in.lmstate], Dir.children(dir)
    end
  end

  private

  def write_input(dir) = File.join(dir, "in.lmstate").tap { File.binwrite(_1, IMAGE) }
end
