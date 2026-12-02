#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
#
# Builds the reference simulator from the project's usim fork at the commit
# pinned in reference/usim.pin, and prepares the release files it runs on:
# the System 100.0 sys/ tree (PROM, microcode symbols, hosts table) and the
# release disk image. Run tools/fetch first.
#
#   reference/build-usim.sh
#
# $LM_USIM_REPO  git repository of the usim fork (default ../lispm-usim)
# $LM_SOURCES    directory tools/fetch filled (default ./var/sources)
# $LM_REF        build directory (default ./var/ref); no spaces, because the
#                usim Makefile does not quote paths
#
# Afterwards $LM_REF holds usim/usim, sys/ and disk-sys-100-0.img, and
# reference/run-usim.sh runs them. Needs SDL3 (Homebrew sdl3) and pkg-config.

set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
repo=${LM_USIM_REPO:-$root/../lispm-usim}
sources=${LM_SOURCES:-$root/var/sources}
work=${LM_REF:-$root/var/ref}

commit=$(sed -n 's/^commit=//p' "$root/reference/usim.pin")
[ -n "$commit" ] || { echo "build-usim: no commit in reference/usim.pin" >&2; exit 1; }
git -C "$repo" cat-file -e "$commit^{commit}" 2>/dev/null ||
  { echo "build-usim: $repo does not have commit $commit" >&2; exit 1; }

# The archives' digests were checked when they were fetched; check again so
# a file changed since then is not used.
verify() {
  expected=$(ruby -rjson -e '
    entry = JSON.parse(File.read(ARGV[0])).fetch("artifacts").find { _1["name"] == ARGV[1] }
    abort "build-usim: #{ARGV[1]} is not in the lock" unless entry
    puts entry.fetch("sha256")' "$root/profiles/100/sources.lock" "$1")
  [ -f "$sources/$1" ] || { echo "build-usim: $sources/$1 missing; run tools/fetch" >&2; exit 1; }
  actual=$(shasum -a 256 "$sources/$1" | cut -d' ' -f1)
  [ "$expected" = "$actual" ] || { echo "build-usim: $sources/$1 does not match the lock" >&2; exit 1; }
}
verify sys-100-0.tar.gz
verify disk-sys-100-0.img.gz

mkdir -p "$work"
rm -rf "${work:?}/usim" "${work:?}/sys" "${work:?}/disk-sys-100-0.img"
mkdir "$work/usim"
git -C "$repo" archive "$commit" | tar -x -C "$work/usim"
tar -xzf "$sources/sys-100-0.tar.gz" -C "$work"
gunzip -c "$sources/disk-sys-100-0.img.gz" >"$work/disk-sys-100-0.img"

# CHAOSDIR is passed explicitly so a value in the environment cannot
# substitute another chaos tree for the pinned one.
log=$work/build-usim.log
if ! (cd "$work/usim" && make sdl3 CHAOSDIR="$(pwd)/chaos") >"$log" 2>&1; then
  echo "build-usim: build failed; see $log" >&2
  exit 1
fi
echo "built $work/usim/usim from $commit (log: $log)"
