# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
# frozen_string_literal: true

# tools/package-lm over a stand-in binary: the archive is named
# TAG-OS-ARCH.tar.gz and holds one directory of the same name with the
# executable lm and the project's LICENSE, and names that could make a
# path or an option are refused with nothing written.

require "minitest/autorun"
require "open3"
require "tmpdir"

class TestPackageLm < Minitest::Test
  TOOL = File.expand_path("../../tools/package-lm", __dir__)
  LICENSE = File.expand_path("../../LICENSE", __dir__)

  def test_archive_holds_the_executable_and_the_licence
    in_tmp do |dir|
      out, status = package("lm-v1.2.3", "linux", "x86_64", fake_lm(dir), File.join(dir, "dist"))
      archive = File.join(dir, "dist", "lm-v1.2.3-linux-x86_64.tar.gz")
      assert status.success?
      assert_equal archive, out.chomp
      listing, = Open3.capture2("tar", "-tzf", archive)
      assert_equal %w[lm-v1.2.3-linux-x86_64/ lm-v1.2.3-linux-x86_64/LICENSE lm-v1.2.3-linux-x86_64/lm], listing.split.sort
      system("tar", "-xzf", archive, "-C", dir, exception: true)
      unpacked = File.join(dir, "lm-v1.2.3-linux-x86_64")
      assert File.executable?(File.join(unpacked, "lm"))
      assert_equal File.binread(LICENSE), File.binread(File.join(unpacked, "LICENSE"))
    end
  end

  def test_refuses_a_name_that_could_make_a_path_or_option
    in_tmp do |dir|
      lm = fake_lm(dir)
      ["../x", "-x", "a;b", "a b", ""].each do |bad|
        _, status = package(bad, "linux", "x86_64", lm, File.join(dir, "dist"))
        assert_equal 2, status.exitstatus, bad.inspect
        _, status = package("lm-v1", bad, "x86_64", lm, File.join(dir, "dist"))
        assert_equal 2, status.exitstatus, bad.inspect
      end
      refute File.exist?(File.join(dir, "dist"))
    end
  end

  def test_refuses_a_missing_binary
    in_tmp do |dir|
      _, status = package("lm-v1", "linux", "x86_64", File.join(dir, "absent"), File.join(dir, "dist"))
      assert_equal 1, status.exitstatus
    end
  end

  private

  def package(*args) = Open3.capture2e(TOOL, *args)

  def fake_lm(dir)
    File.join(dir, "lm").tap do |path|
      File.write(path, "#!/bin/sh\n")
      File.chmod(0o755, path)
    end
  end

  def in_tmp(&) = Dir.mktmpdir("package-lm", &)
end
