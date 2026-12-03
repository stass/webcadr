#!/bin/sh
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com>
#
# Runs the reference simulator built by reference/build-usim.sh, headless,
# on a fresh copy of the release disk for SECONDS of wall time. It then
# sends SIGTERM; usim stops after its current microinstruction, writes its
# state file and a screenshot, and exits.
#
#   reference/run-usim.sh RUNDIR [SECONDS [ADAPTER_INI]]
#
# The build is found in $LM_REF (else ./var/ref). RUNDIR must not exist; it
# receives usim.ini, the disk copy, usim.log, usim.pbm and usim.state.
# ADAPTER_INI, if given, is a file holding an [adapter] section (trace,
# event log, replay; see docs/reference.md) that is appended to usim.ini;
# the file names in it are relative to RUNDIR. A run that the adapter's
# stop_at ends before SECONDS have passed is a success.

set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
work=${LM_REF:-$root/var/ref}
run=${1:?usage: run-usim.sh RUNDIR [SECONDS [ADAPTER_INI]]}
seconds=${2:-120}
adapter=${3:-}

# At most six digits, so the shell's arithmetic and tests cannot overflow.
case $seconds in
  '' | 0 | *[!0-9]* | ???????*) echo "run-usim: SECONDS must be a whole number from 1 to 999999" >&2; exit 1 ;;
esac
[ -x "$work/usim/usim" ] || { echo "run-usim: build usim first (reference/build-usim.sh)" >&2; exit 1; }
[ -z "$adapter" ] || [ -f "$adapter" ] || { echo "run-usim: no adapter settings file $adapter" >&2; exit 1; }
# Absolute, because usim runs from inside RUNDIR.
work=$(cd "$work" && pwd)

mkdir -p -- "$(dirname -- "$run")"
mkdir -- "$run" || { echo "run-usim: $run exists" >&2; exit 1; }
run=$(cd -- "$run" && pwd)

# usim writes to the disk, so each run gets its own copy. sys/ is only read.
ln -s "$work/sys" "$run/sys"
cp "$work/disk-sys-100-0.img" "$run/"

# The release's usim-100-0.ini settings that matter headless, in the
# configuration format of the fork's usim (its [kbd], grab_keyboard and
# track_mouse settings only affect a window). Added: headless operation,
# fixed output names and the memory size, 2048K words, which is the fork's
# default and what the release boots report. The release disk is a
# Trident T-300 (the default unit type).
cat >"$run/usim.ini" <<'EOF'
[usim]
headless = true
state_filename = usim.state
screenshot_filename = usim.pbm
monitor = other
kbd = cadet

[ucode]
prommcr_filename = sys/ubin/promh.mcr
promsym_filename = sys/ubin/promh.sym
mcrsym_filename = sys/ubin/ucadr.sym

[chaos]
backend = local
hosts = sys/site/hosts.text
myname = MIT-LISPM-1
servername = MIT-OZ

[memory]
size = 2048

[disk]
disk0 = disk-sys-100-0.img
EOF
[ -z "$adapter" ] || cat -- "$adapter" >>"$run/usim.ini"

(cd "$run" && exec "$work/usim/usim" -c usim.ini) >"$run/usim.log" 2>&1 &
usim=$!
trap 'kill "$usim" 2>/dev/null || true' EXIT
trap 'echo "run-usim: interrupted" >&2; exit 130' INT TERM HUP

alive() { kill -0 "$usim" 2>/dev/null; }

# Wait out the run, noticing an early exit instead of signalling a stale PID.
elapsed=0
reaped=no
while [ "$elapsed" -lt "$seconds" ]; do
  if ! alive; then
    status=0; wait "$usim" || status=$?
    # The adapter's stop_at ends the run on its own; that is not an error.
    if [ "$status" -eq 0 ] && grep -q '^adapter: stopping after' "$run/usim.log"; then
      reaped=yes
      break
    fi
    echo "run-usim: usim exited early with status $status; see $run/usim.log" >&2
    exit 1
  fi
  sleep 1
  elapsed=$((elapsed + 1))
done

if [ "$reaped" = no ]; then
  kill -TERM "$usim" 2>/dev/null || true  # usim may have exited; wait reports it
  # usim normally exits within a second of SIGTERM; give up after 30.
  waited=0
  while alive && [ "$waited" -lt 30 ]; do sleep 1; waited=$((waited + 1)); done
  if alive; then
    kill -KILL "$usim" 2>/dev/null || true
    echo "run-usim: usim did not stop after SIGTERM; see $run/usim.log" >&2
    exit 1
  fi
  status=0; wait "$usim" || status=$?
fi
trap - EXIT
[ "$status" -eq 0 ] || { echo "run-usim: usim exited with status $status; see $run/usim.log" >&2; exit 1; }
# An illegal operation halts the machine; the files are written but the
# run did not do what was asked.
if grep -q 'illop' "$run/usim.log"; then
  echo "run-usim: the machine halted on an illegal operation; see $run/usim.log" >&2
  exit 1
fi
for f in usim.pbm usim.state; do
  [ -s "$run/$f" ] || { echo "run-usim: usim wrote no $f; see $run/usim.log" >&2; exit 1; }
done
echo "run-usim: $run/usim.pbm $run/usim.state"
