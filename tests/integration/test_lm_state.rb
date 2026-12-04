# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

require "minitest/autorun"
require "open3"
require "tmpdir"

# lm state's handling of an input that is not a regular file: it refuses
# it at once and never waits on it.
class TestLmState < Minitest::Test
  LM = ENV.fetch("LM")
  PATIENCE = 10 # seconds; a refusal takes milliseconds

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
end
