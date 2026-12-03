# Reference simulator

The oracle is the original microcode 323 running in `usim` (design 2,
13.1). This document says how to build and run it. The simulator is a
development tool: it is never linked into or shipped with the runtime, and
the implementation role does not read its sources.

## The usim fork

The project runs its own fork of usim, kept in a separate git repository
(`lispm-usim`, by default a sibling of this checkout). The fork is a git
conversion, with history, of the upstream fossil repository
<https://tumbleweed.nu/r/usim>, trunk check-in `577e7adeb8ec` (git
`d4711b93cb3f`). On top of it are the fork's own commits:

| Commit | Effect |
|---|---|
| Add the chaos tree | A snapshot of <https://tumbleweed.nu/r/chaos> trunk `db2953fde68d`, so the fork builds without a sibling `../chaos` |
| Use the in-tree chaos directory | `Makefile.usim` points `CHAOSDIR` at it |
| Remove the Chaosnet FILE and MINI servers | See Host exposure |
| Join the machine thread before writing state at quit | The state file and screenshot written at exit are taken after the machine's last microinstruction, never during one |
| Keep a host quit request across guest resets | A guest reset between a quit request and the join cannot restart the machine and hang the quit |
| Bound guest-controlled Chaosnet lengths | A guest packet cannot overrun usim's buffers |
| Add a macroinstruction trace | The trace adapter below (`adapter.c`), off unless configured |
| Record and replay inputs | Deterministic mode below (`adapter-events.c`), off unless configured |
| Add a state image export | State image export below (`adapter-export.c`, `sha256.c`), off unless configured |
| Say what this fork changes, .gitignore | A note at the top of `README.md`; build output ignored |

The fork has no public URL yet; `reference/usim.pin` records its upstream
revisions and licenses.

`reference/usim.pin` names the fork commit the project builds. Changes to
the oracle are made as commits in the fork and adopted by updating the pin.

usim is BSD-2-Clause (`COPYING.md` in the fork). The release README states
AGPL-3.0-or-later for the whole release; usim's own license is the more
specific grant for usim, and `profiles/100/sources.lock` records the
conflict. The chaos tree has no package license: its Linux driver declares
GPL, its ini parser is BSD-3-Clause, and the rest, including the NCP
utilities and host-table code usim links, states none. None of it is
linked into the runtime.

Upstream fossil's HTTPS endpoint rejects the TLS 1.3 handshake of OpenSSL
4.x, so cloning it with a fossil built against OpenSSL 4 needs TLS capped at
1.2, for example with an `OPENSSL_CONF` whose `system_default` section sets
`MaxProtocol = TLSv1.2`.

## Build and run

```sh
export LM_SOURCES=/Volumes/Optaine/lispm/sources   # default: ./var/sources
export LM_REF=/Volumes/Optaine/lispm/ref           # default: ./var/ref
export LM_USIM_REPO=~/projects/lispm-usim          # default: ../lispm-usim

tools/fetch                                  # download and verify the release
reference/build-usim.sh                      # build the pinned fork commit
reference/run-usim.sh "$LM_REF/runs/boot" 90 # boot headless for 90 s
tools/pbm2png "$LM_REF/runs/boot/usim.pbm" boot.png
```

`build-usim.sh` exports the pinned commit from the fork repository, builds
its SDL3 variant (Homebrew `sdl3` and `pkg-config` are needed, but no
display), and prepares the release files usim runs on: the `sys/` tree from
`sys-100-0.tar.gz` (PROM, microcode symbol table, hosts table) and the disk
image from `disk-sys-100-0.img.gz`, both digest-checked against
`profiles/100/sources.lock`. `$LM_REF` must not contain spaces, because the
usim Makefile uses `$(PWD)` unquoted.

`run-usim.sh` creates a new run directory, copies the disk into it (usim
writes to the disk), writes `usim.ini` and runs usim headless. After the
given wall time it sends SIGTERM: usim stops after its current
microinstruction, writes `usim.state` and `usim.pbm` (the screen), and
exits. The script fails if usim exits early or leaves either file missing.
The run directory also holds `usim.log`.

## Configuration

`run-usim.sh` writes the release's `usim-100-0.ini` settings that matter
headless, in the fork's configuration format (the fork names disks
`disk0 =` rather than `disk0_filename =`, and ignores the old name). It
leaves out the release's keyboard-mapping, keyboard-grab and mouse-tracking
settings, which only affect a window, and adds headless operation, fixed
output names and the memory size (the fork's default, which the release
boots also report):

| Setting | Value |
|---|---|
| PROM | `sys/ubin/promh.mcr`, symbols `sys/ubin/promh.sym` |
| Microcode symbols | `sys/ubin/ucadr.sym` |
| Memory | 2048K words |
| Disk | `disk-sys-100-0.img` as unit 0, a Trident T-300 |
| Keyboard | Space Cadet; headless runs have no keyboard |
| Monitor | `other`: 768 x 963 |
| Chaosnet | local backend; the machine is MIT-LISPM-1 (03050), the server MIT-OZ (03060); hosts from `sys/site/hosts.text` |
| Chaosnet services | The local backend implements STATUS, TIME and UPTIME (see Observed boot for TIME); FILE and MINI are removed |

## Host exposure

Upstream usim's local Chaosnet backend runs FILE and MINI servers in
process. They resolve guest pathnames against the real host file system,
accept any login without a password, and offer write, delete and rename,
so anything the guest runs could read or change any file the host user
can. The reference never needs them: the boot uses neither, and the local
file system experiment (E11, which must load the file system from a file
server) and self-hosting (plan S7) use a confined peer serving only the
release tree or the project's own files. The fork therefore
removes both servers rather than confining their paths.

Other paths out of the machine are configuration choices that
`run-usim.sh` does not make: the `daemon` and `udp` Chaosnet backends
forward guest traffic to whatever bridge is configured, which may itself
serve files, and the built-in lashup debugger opens a UDP socket when
`lashup_target_port` is set (off by default).

## Observed boot

A 90-second headless run reaches `Lisp Listener 1` with the status line
`Cold-booted`, and stops at the prompt `Please type the date and time:`:
the fork's usim, like unmodified upstream trunk, sets no date, and no
Chaosnet traffic appears in its log at notice level. The time request is
never sent: in the fork the guest's Chaosnet interrupt is never delivered
and no packet leaves the machine (`profiles/100/evidence/E12.md`,
`TODO.md`). (The release's own 2023 usim package answered it from the
host clock, printed the banner "Experimental System 100.0", "Microcode
323", "2048K physical memory, 16127K virtual memory", and continued.)

In deterministic mode (above) the date comes from recorded keyboard
input, the 60 Hz interrupt from the instruction count, and Chaosnet
traffic from the event log.

## Trace adapter

The fork's adapter (`adapter.c`, design 13.1) observes the machine at every
macroinstruction boundary. It is off unless an `[adapter]` section names a
trace file; off, it costs one test of a flag per microinstruction. Give
`run-usim.sh` a file holding the section as its third argument:

```sh
cat >adapter.ini <<'EOF'
[adapter]
trace = trace.txt
trace_interval = 100000
trace_full = 0
stop_at = 1000000
EOF
reference/run-usim.sh "$LM_REF/runs/trace" 120 adapter.ini
```

`trace` is the trace file, relative to the run directory; `trace_interval`
(default 1000000) how often a digest line is written; `trace_full`
(default 0) how many leading instructions get a full record; `stop_at`
(default 0, never) the instruction count at which the adapter stops the
machine, which then writes its state file and screenshot as at SIGTERM.

**Boundary.** Microcode 323 dispatches every macroinstruction with one
microinstruction: a DISPATCH on the opcode field of `M-INST-BUFFER` through
the dispatch table `OPDTB` (D-memory 2300). The main loop has it at `QMLP+2`
(I-memory 166), the debug loop at `DMLP-1` (207), single stepping at
`SINGLE-STEP+4` (224). A boundary is the execution of any DISPATCH whose
dispatch address is `OPDTB`; the previous instruction has finished and
nothing of the next has run. `profiles/100/evidence/E3.md` has the
derivation and the continuity check.

**State and digest.** At each boundary the adapter takes, from the
microcode's registers (addresses from `sys/ubin/ucadr.sym`, octal):

| Value | Definition |
|---|---|
| `pc` | `LOCATION-COUNTER` minus 2: the virtual byte address of the instruction being dispatched (word `pc >> 2`, halfword `(pc >> 1) & 1`) |
| `sp` | `PDL-BUFFER-POINTER` as a virtual address: `A-PDL-BUFFER-VIRTUAL-ADDRESS` (A 431) + ((pointer - `A-PDL-BUFFER-HEAD` (A 432)) mod 1024), 24-bit pointer field, as the microcode's `CONVERT-PDL-BUFFER-ADDRESS` computes it |
| `tos` | the PDL buffer word at `PDL-BUFFER-POINTER`, 32 bits |
| `fp` | `M-AP` (M 21), the current frame's PDL buffer index, converted like `sp` |

The digest is FNV-1a 64-bit (offset basis `cbf29ce484222325`, prime
`100000001b3`) over the 16 bytes `pc`, `sp`, `tos`, `fp` of every boundary
in order, each a 32-bit little-endian value. It is defined over virtual
addresses so that an engine without a PDL buffer can compute it.

**Trace file.** Text; `#` lines are a header naming the symbols used.
`D count digest` (decimal, 16 hex digits) is written every `trace_interval`
instructions and at exit; `I count upc pc inst sp tos fp` (decimal count,
the rest octal; `upc` is the dispatch's microinstruction address, `inst`
the 16-bit instruction) for each of the first `trace_full` instructions.
Traces are run data: keep them outside the repository
(`/Volumes/Optaine/lispm/traces` on the development machine).

### Deterministic mode: record and replay

`record = FILE` or `replay = FILE` in the `[adapter]` section (with or
without `trace`) puts usim in deterministic mode, which makes a run a
function of the disk, the configuration and the event log
(`profiles/100/evidence/E14.md` lists every input and how it is held):

- **Time is the instruction count.** One microsecond per macroinstruction:
  the IOB microsecond clock reads the count, the 60 Hz TV interrupt and
  60-cycle counter tick at every multiple of 16667, and the interval timer
  interrupt (vector 274) comes 16 v instructions after the guest writes v.
  No host timer runs, and idling is off.
- **Inputs arrive at boundaries.** Keyboard codes and received Chaosnet
  packets are delivered just before a macroinstruction is dispatched,
  when the device can take them (keyboard buffer or receive buffer empty).
  Disk transfers are synchronous in usim and are not inputs. The mouse is
  not handled: live mouse input is ignored. Record and replay require
  `[chaos] backend = local` (the `daemon` and `udp` backends change the
  receive buffer in ways the log does not capture, and reach real hosts).
- **The record is private data.** It holds every keystroke and received
  packet, and is created readable by its owner only.
- **record** writes each delivered input with the count it was delivered
  at. **replay** delivers a log's events and ignores live input. With both,
  the record holds the replay's inputs as delivered, which turns a script
  into a plain log.

The event log is text, one event per line, `#` comment lines; counts are
decimal and do not decrease:

| Line | Event |
|---|---|
| `N key CODE` | the 24-bit keyboard code `CODE` (octal), when `CODE` is not a key name (`0`-`9` are) |
| `N key NAME` | press and release the Space Cadet key `NAME` (`return`, `space`, `a`, ...; the fork's `sdl3-keyboard-cadet-scancodes.defs`) |
| `N type TEXT` | press and release the key for each character of `TEXT`, up to the end of the line (letters, with Shift for capitals; digits; space and the punctuation that has its own key) |
| `N chaos W...` | a received packet: the receive buffer's 16-bit words, octal |

An event waits at or after its count until its device can take it, and
later events wait behind it. A recorded log therefore replays each event at
exactly its count; a script only needs counts late enough. To boot to the
Listener with a fixed date (the prompt is up by instruction 150000000):

```sh
cat >date.txt <<'EOF'
150000000 type 12/2/86 12:00
150000000 key return
160000000 type y
EOF
cat >adapter.ini <<EOF
[adapter]
trace = trace.txt
stop_at = 260000000
replay = $PWD/date.txt
record = events.log
EOF
reference/run-usim.sh "$LM_REF/runs/date" 600 adapter.ini
```

Two runs with the same disk, configuration and log give the same trace.

The keyboard device takes a character as soon as the guest has moved the
previous one to its own buffer, so a long `type` line arrives faster than
the Listener reads it. A 200-character line typed at once reached the
reader with only its first four bindings (characters were lost, most
likely in the guest's keyboard buffer), while one word or one
`key space` every 500000 instructions read completely
(`profiles/100/evidence/E10.md`). Pace long input.

### State image export

`export_at = N` and `export_file = FILE` in the `[adapter]` section (set
together) write a design 10.3 state image at boundary N: the Nth
macroinstruction is about to be dispatched and N - 1 have completed, so
`export_at = 1` is the first macroinstruction of the boot. The run
continues; add `stop_at = N` to stop there. The export only reads the
machine, so the trace of a run with an export equals one without
(`profiles/100/evidence/S0.7.md`).

The image holds the identity (profile, `%MICROCODE-VERSION-NUMBER`, SHA-256
of the disk before its first write and of the band and microload the label
names as current), the macro registers, all of A- and M-memory, every
non-zero physical frame with the live PDL buffer words written into their
frames (found through the guest's page hash table; the machine's own buffer
and tables are untouched), and every disk block written since the run
started. One disk, unit 0, is supported, and a warm boot is refused. The
file is written as `FILE.tmp`, created readable by its owner only because
memory holds what was typed, and renamed to `FILE` when complete; a run
that ends before boundary N exits 1 saying no image was written. The
`usim.state` dump `run-usim.sh` also asks for holds the same memory but is
created with usim's default mode (0644 under the usual umask); treat run
directories as private. Like traces, images
are run data: keep them outside the repository.

```sh
cat >adapter.ini <<EOF
[adapter]
export_at = 1
export_file = first.lmstate
stop_at = 1
EOF
reference/run-usim.sh "$LM_REF/runs/first" 60 adapter.ini
tools/state-image "$LM_REF/runs/first/first.lmstate"
```

`tools/state-image` validates an image (header, section order, every
length, count and reserved field, record order, geometry against the
profile, the closing SHA-256) and prints a summary; a malformed image exits
1 with the first problem found.

## Known issues

The release README lists one known bug: the blinker that shows the point
does not work. It is a System bug, not a simulator one, and it affects what
the screen shows, so screen comparisons near the cursor must expect it in
both machines.
