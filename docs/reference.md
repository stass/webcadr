# Reference simulator

Describes the retired macroinstruction runtime; design.md references are to design.md at 52fa4de.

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
| Raise the Chaosnet interrupt as a level | See Chaosnet interrupt below |
| Let deterministic time pass at clock reads; deterministic TIME | Deterministic mode below: clock reads advance virtual time, the local TIME server answers `start_time`, TIME and UPTIME answers are 4 bytes |
| Check the event log header, tighten start_time, name the accepted bit | Deterministic mode below: replay refuses a recorded log whose header differs from this build's, `start_time` is parsed exactly and ignored with a warning in live mode |
| Say what this fork changes, .gitignore | A note at the top of `README.md`; build output ignored |
| Add fixture windows | Fixture windows below (`adapter-windows.c`) |
| Write state image version 2 | State image export below |
| Count microinstruction steps; put them on D and I trace lines | Trace file below: `trace_steps` |
| Add the micro record | Micro record below (`adapter-micro.c`) |
| Export a state image at the first arrival at a micro-PC | State image export below: `export_upc` |
| Tighten the micro record's ends, modes and description | Micro record below; the trace and the record are created owner-only |
| Record no word for an inhibited step; mask IC and SPC to the hardware | Micro record below |
| Stub usim.c's adapter symbols in the unit-test link | The fork's unit tests (`make -f Makefile.talu`) link without `usim.c` |
| Clear a pending OA modification at the boot signal | The word at PROM location 0 executes as stored whatever step the boot signal falls on (machine contract 12.3) |
| Wrap LC modulo 2^26 when the instruction stream advances | An advance past the last unit of the address space wraps LC to 0 and leaves the interrupt-control bits held above it alone (machine contract 10.2) |
| Wrap the micro-PC modulo 2^14 for a call's return address | A call with N pushes its return address reduced modulo 2^14, with bits 18-14 zero; a DISPATCH with bit 25 and N reduces the decremented next-fetch address, so a FALL-THROUGH fetches inside the control store (machine contract 7.2, 7.4) |
| Declare the unit-test stubs from usim.h | The stubs take their declarations from the header they replace |
| Take boundary images before the boundary's deliveries | The state image export and the fixture windows' images are the machine before the boundary's deliveries (State image export, Fixture windows below); the window table is searched by binary search |
| Write state image version 3 at an export | State image export below: the export and the fixture windows write version 3, the machine between two steps with its pending group, PDL buffer and device registers (`adapter-devs.c`), and `export_upc` exports before the first boundary; reset clears, and a mode-register write records, the whole mode byte |
| Set the TV vertical flag at every tick, as the CADR does | The TV sets mode bit 4 at every 60 Hz tick whatever bit 3 holds and raises the Xbus interrupt only with bit 3 set; a bus reset clears bit 4 (device contract 8.2, 8.3). The microcode's 60-cycle work (the Chaosnet retry, the disk idle count, mouse tracking, the sequence-break clock) runs at the first Xbus interrupt entry after a tick |
| Apply mouse events to the I/O board's counters; log and replay them | Every backend turns host pointer motion and button changes into mouse events applied to the counters and switches (switch 1 when pressed), and nothing writes A memory (device contract 7.3); the SDL3 backend queues them for the CPU thread, and deterministic mode takes, records and replays `mouse` lines (Deterministic mode below) |
| Confine and check the `udp` Chaosnet backend; record and replay with it; one rule for the interface's own packets | The `udp` backend binds and connects only to 127.0.0.1 (`bridgeip` must be an IPv4 address equal to it; `bridgeport_local` defaults to 42043 and must differ from `bridgeport`), takes a well-formed datagram addressed to this machine or broadcast only into an empty receive buffer, and sends only a packet that fits its datagram; record runs with it, a replay with it plays a script's keys while polling the peer, and a replay with the local backend runs with no backend; every backend receives a looped-back packet or one whose header destination is this host in `uch11_xmit_pkt`, as device contract 9.4 says (`docs/chaosnet-peer.md` section 9) |
| Advance the instruction stream at the end of the step after a main-loop return, as the CADR does | A return through an SPC word with bit 14 forces bit 1 of its target from need-fetch at the pop and makes the advance due; the next step, executed or inhibited, makes it at its end from the LC, need-fetch and byte mode it began with, and the fetch's VMA replaces a VMA that step wrote. A DISPATCH with bit 24 advances at the end of its own step, a step advances at most once, and reset clears a due advance, which the CPU record carries as `bits` bit 4. A due step that writes LC, or starts a memory cycle while the advance fetches, exits with a report (machine contract 7.2 rule 3, 10.2; `profiles/100/evidence/H17.md`) |
| Derive interrupt-status bit 14 as the Xbus line instead of latching it | Bit 14 is not stored: it is the OR of the disk controller's request (command bit 11 outside the reset condition) and the TV's (mode bits 3 and 4), computed at a read of 766040 and at the interrupt check; a disk command write clears nothing, and the export's `interrupt_status` mask is 137775 (device contract 4; `profiles/100/evidence/E12.md`) |
| Write A memory at IR bits 23-14 for a destination with bit 25 set | `writeDest` indexes the 1,024-word A memory with the destination masked to 1777 (octal), so bit 24 no longer takes the index outside the array; microcode 323 builds such a word at run time in TV-DRAW-CHAR (control store 22405 and 22434), and the memo makes the A write address bits 23-14 (machine contract 4.2 and decision 3; `fields` `dest_unused_24`) |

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
`MaxProtocol = TLSv1.2`. `tools/fetch` runs Fossil with such a
configuration of its own for the check-ins the locks pin.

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

`usim.pbm` is a plain PBM (P1) of the TV memory's first 963 lines
(observed in the fork's output, 750160 bytes): the header `P1\n768 963\n`,
then one character per pixel in display order, `1` where the memory bit
is 1, with a newline after pixel i (from 0) whenever i is a positive
multiple of 70 and none after the last. `lm boot --screen` writes the same
text from T0's TV (`lm_cadr_tv_pbm`), and `tests/integration/test_boot_screen.rb`
requires the two to be byte-identical at a boundary the reference reaches
with `stop_at`. The characters are the memory's bits. Nothing in the
cold boot writes the TV mode register except the microcode's Xbus
interrupt entry, which writes back what it read with bit 4 (the
vertical flag the TV sets at every tick) clear, so mode bit 2 stays
clear at least to boundary 150,000,000 and whether the fork's file
inverts with it set is unverified; a run that sets the bit would show
it.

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
| Chaosnet services | The local backend implements STATUS, TIME (the host clock; in deterministic mode `start_time`, below) and UPTIME (always 0); FILE and MINI are removed |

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
`run-usim.sh` does not make. The `daemon` Chaosnet backend forwards
guest traffic to whatever bridge is configured, which may itself serve
files. The `udp` backend reaches whatever process holds its peer's port
on this host: the peer of `docs/chaosnet-peer.md` section 9, or any
local user while the peer is not running. The built-in lashup debugger
opens a UDP socket when `lashup_target_port` is set (off by default).

## Running with the Chaosnet peer

The reference reaches the peer of `docs/chaosnet-peer.md` section 9
through its `udp` backend: the recording run of the S4.4 session and E11
part 3. Start the peer first, on this host:

```sh
make pack                                  # build/pack/sys-100-0.lmpk
build/native/lm peer --chudp --peer-pack build/pack/sys-100-0.lmpk \
    --start-time '2026-12-03 00:00:00'     # or no start time: the host clock
```

It serves on 127.0.0.1:42042 for usim at 127.0.0.1:42043
(`--bridgeport`, `--bridgeport-local`) until SIGINT or SIGTERM or
`--seconds N`, then prints what it queued, sent and dropped.
`--peer-trace` prints every packet. Then run usim with the `[chaos]`
section's `backend = local` replaced by:

```ini
backend = udp
bridgeip = 127.0.0.1
bridgeport = 42042
bridgeport_local = 42043
bridgechaos = 3060
```

with `bridgeport_local` equal to the peer's `--bridgeport-local`
(42043 by default) and `udp_local_hybrid` left off. `bridgechaos` is
the bridge's Chaosnet address, in octal; it must be 3060, MIT-OZ, and
its default is 3040 (`ucfg.defs` 34). `run-usim.sh` writes
`backend = local` and has no option for these settings.

## Chaosnet interrupt

The Chaosnet interface requests its Unibus interrupt (vector 270) for as
long as receive-done and receive-enable, or transmit-done and
transmit-enable, are both set. The microcode depends on this: Lisp queues
a packet and executes `%CHAOS-WAKEUP`, which only recomputes the two
enables from the transmit and free lists, and the interrupt that follows,
with transmit-done already set, sends the packet; the interrupt exit stops
a request by clearing an enable (`sys/ucadr/uc-chaos.lisp`, `CHAOS-WAKEUP`,
`CHAOS-INTR-EXIT`, `CHAOS-XMT-INTR`; `sys/network/chaos/chsncp.lisp`, the
callers of `%CHAOS-WAKEUP`). Upstream usim sets transmit-done when
transmit-enable is written but raises no interrupt for it:

- Upstream before its check-in "Read back LOCAL ENABLE at 0766040" (git
  conversion `8c844b9`) reads LOCAL ENABLE (bit 1 of the interrupt status
  register, 766040) as 0. The microcode's interrupt handler then takes its
  non-local path, which polls the Chaosnet CSR on every interrupt that
  reaches it and enters `CHAOS-INTR` when a done bit and its enable are
  both set (`uc-interrupt.lisp`, `INTR`, `INNL0`). That packets moved this
  way is inferred from the source; no run on such a build was made.
- From that check-in on, including the upstream base of this fork, usim
  reads LOCAL ENABLE as 1, as on a standalone CADR, the microcode leaves
  that path, and without a level interrupt no packet leaves the machine
  (E12, fork commit `66d15bf`).

The fork therefore presents the request whenever the bus interface holds
no accepted Unibus interrupt: after every CSR write, on receive and
transmit completion, and after the microcode's writes to 766040 and 766042 that free the bus interface at
the end of every Unibus interrupt (`uc-interrupt.lisp`, `UB-INTR-RET-0`).
Other devices raise their interrupts as single events that overwrite the
latched vector (`TODO.md`).

## Observed boot

A 90-second headless run reaches `Lisp Listener 1` with the status line
`Cold-booted`. The boot's TIME request reaches the local backend, which
answers from the host clock, so the machine sets its date without asking
and prints the banner ("MIT System, band 2 of MIT-LISPM-1", "Experimental
System 100.0", "Microcode 323", "2048K physical memory, 16127K virtual
memory", "MIT Lisp Machine One, with associated machine OZ").

In deterministic mode (below) the date comes from `start_time` through the
same TIME request, or, without `start_time`, from recorded keyboard input
at the prompt `Please type the date and time:`; the 60 Hz interrupt comes
from virtual time and Chaosnet traffic from the event log.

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
machine, which then writes its state file and screenshot as at SIGTERM;
`trace_steps` (default 0) set to 1 adds step counts (Trace file, below).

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
| `pc` | `LOCATION-COUNTER` minus 2: the virtual byte address of the instruction being dispatched (word `pc >> 2`, halfword `(pc >> 1) & 1`); no stream advance is due at a boundary (machine contract 10.2) |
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
the 16-bit instruction) for each of the first `trace_full` instructions
and for every instruction of a fixture window. The header's first line is
`# usim adapter trace 2`. Wherever the next record is full, an externally
caused event is written as `X count kind`, `count` being the boundaries
dispatched so far: `disk` (a block read or write), `device` (a bus access
outside main memory), `tick` (one per 60 Hz tick delivered), `timer` (the
interval timer's interrupt), `input` (a key or Chaosnet packet delivered),
and `pending` (an interrupt request is pending after the boundary just
dispatched). An `X` line belongs to the gap between records it sits in,
not to its count: events of the instruction before `I N` sit just before
`I N` with count N - 1.

With `trace_steps = 1` the trace is version 3: the header's first line is
`# usim adapter trace 3`, and each `D` and `I` line ends in one more
decimal field, `step`, the microinstruction steps completed since power-on
when the line was written (`docs/micro-record.md` section 1 defines the
step). On an `I` line that is the number of the dispatch step itself,
and so it is on a `D` line written every `trace_interval` instructions,
which the adapter writes at the boundary before its DISPATCH executes.
At exit the adapter writes one more `D` line unless the last count
already has one, after the machine stopped (`adapter_quit`). Its `step`
depends on where the run stopped (the fork's `adapter_boundary`,
`adapter_step` and `ucode_run`):

- at `stop_at`, the boundary's DISPATCH completes and is counted before
  the exit, so the step is one more than that DISPATCH's;
- at a dispatch of unexpected shape, the DISPATCH completes too, but the
  adapter has stopped counting steps, so the step is that DISPATCH's own;
- at any other stop (a halt, the wall-time limit), it is the steps
  completed.

A trace whose `stop_at` is a multiple of `trace_interval` ends instead
with the boundary's own `D` line. The rest of the trace is as in version
2, which is what a run without the setting writes. The lines are complete only in deterministic mode. Traces are run data: keep them outside the repository
(`/Volumes/Optaine/lispm/traces` on the development machine).

### Deterministic mode: record and replay

`record = FILE` or `replay = FILE` in the `[adapter]` section (with or
without `trace`) puts usim in deterministic mode, which makes a run a
function of the disk, the configuration and the event log
(`profiles/100/evidence/E14.md` lists every input and how it is held):

- **Time is virtual.** Virtual time advances one microsecond for each
  macroinstruction completed, at the boundary after it (the virtual time
  at a boundary counts the instructions before it, so the first boundary
  adds nothing), and one microsecond at each read of the IOB
  microsecond clock (its low word, 764120, which latches the high one).
  The reads let time pass inside a macroinstruction, so a microcode loop
  that waits on the clock (`BEEP-WAIT` in `%BEEP`,
  `INTR-OUTDEV-BUSY-WAIT`) ends, after a time that depends only on what it
  waits for: `%BEEP` with duration d >= 1 advances the clock by d + 1 however
  many microinstructions its loop costs. The clock reads virtual time; the
  60 Hz TV tick (the vertical flag, and the interrupt when mode bit 3 is
  set) and 60-cycle counter tick at each multiple of 16667 us, at the
  first boundary that reaches it (several ticks due at one boundary
  advance the counter several times, and the repeated TV ticks have the effect of one);
  the interval timer interrupt (vector 274) comes 16 v microseconds after
  the guest writes v. No host timer runs, and idling is off. At exit the
  log says `adapter: virtual time T us at count N, R clock reads`. N is
  the count before the last boundary dispatched (`stop_at` - 1 at a
  `stop_at` stop), and T is read after that boundary's work, which
  counts the microsecond of the macroinstruction before it: T is N + R
  (the fork's `adapter_events_at_boundary`, which `adapter_boundary`
  calls after the boundary's export and before its `stop_at` test, and
  `adapter_events_quit`). An image exported at that boundary, and T0
  stopped at it, are before the boundary's work, so their `vtime` is
  R + N - 1, or R when N is 0. After a `stop_at` stop the line therefore
  says one microsecond more than the stopped machine's `vtime` whenever
  N is not 0, and a comparison subtracts it.
- **Time of day is configured.** `start_time = YYYY-MM-DD HH:MM:SS` (GMT,
  1900-2035) in the `[adapter]` section is the time the local TIME server
  reports at virtual time 0; it answers `start_time` plus the virtual
  seconds since. The value is exactly that shape (two-digit fields, a
  four-digit year, no signs or blanks); with record or replay anything
  else stops usim. The TIME answer is 32 bits of seconds since 1900, so it
  wraps at 2036-02-07 06:28:16 GMT: a start_time late in 2035 followed by
  a long run answers a time near 1900. Without `start_time` the TIME
  server does not answer and the boot asks for the date. In
  deterministic mode the host clock never reaches the machine. The
  answer is a received packet and goes into the record like any other, so a replay
  needs no `start_time`. A replay configured with the local backend runs
  with none and polls nothing, so a replayed script gets no TIME answer:
  copy the `chaos` line of the answer from a record run into the script (the boot's request and its connection index
  are the same in every run). In live mode `start_time` is ignored with a
  warning, and TIME answers the host clock.
- **Inputs arrive at boundaries.** Keyboard codes, mouse events and
  received Chaosnet packets are delivered just before a macroinstruction
  is dispatched, when the device can take them (keyboard buffer or
  receive buffer empty; the mouse counters take every event). Live mouse
  input is queued and applied at a boundary like a live key. Disk
  transfers are synchronous in usim and are not inputs. Record and replay require
  `[chaos] backend = local` or `udp` with `udp_local_hybrid` off. The
  `udp` backend reaches only a process on this host (Host exposure) and takes a packet only
  into an empty receive buffer, so each packet it delivers is a change of
  the buffer from empty to full and is recorded as a `chaos` event. The
  `daemon` backend is refused: it changes the receive buffer in ways the
  log does not capture, and reaches real hosts.
- **The record is private data.** It holds every keystroke, mouse event
  and received packet (mouse events reveal menu choices as keystrokes
  reveal text), and is created readable by its owner only.
- **record** writes each delivered input with the count it was delivered
  at. **replay** delivers a log's events and ignores live keys and mouse
  events. A replay configured with the local backend runs with none: its packets
  come from the log and what the machine sends goes to no one. With the
  `udp` backend a replay plays a script's keys and mouse events while
  polling the peer every 1024 counts, as record does; the peer is its
  only packet source, so a script holding a `chaos` event is refused.
  With both record and replay, the record holds the replay's inputs as
  delivered, the peer's packets included, which turns a script into a
  plain log that replays with the local backend.

The event log is text, one event per line, `#` comment lines; counts are
decimal and do not decrease:

| Line | Event |
|---|---|
| `N key CODE` | the 24-bit keyboard code `CODE` (octal), when `CODE` is not a key name (`0`-`9` are) |
| `N key NAME` | press and release the Space Cadet key `NAME` (`return`, `space`, `a`, ...; the fork's `sdl3-keyboard-cadet-scancodes.defs`) |
| `N type TEXT` | press and release the key for each character of `TEXT`, up to the end of the line (letters, with Shift for capitals; digits; space and the punctuation that has its own key) |
| `N chaos W...` | a received packet: the receive buffer's 16-bit words, octal |
| `N mouse DX DY B` | mouse motion `DX`, `DY` (decimal, -2048 to 2047) added to the I/O board's counters and the switches pressed `B` (0-7: 1 `MOUSE-L`, 2 middle, 4 `MOUSE-R`); `docs/device-contract.md` 7.3 gives its form and meaning |

T0 (`src/core/events.c`) and the fork (`adapter-events.c` 372-383) take
a `mouse` line, and the fork records each delivered mouse event as one
with single spaces. The header stays at version 2, since a reader without the
kind refuses a log that has it rather than misreading it.

The guest reads the mouse only when `TRACK-MOUSE` runs, at an Xbus
interrupt entry after a 60 Hz tick (device contract 7.3), so a script
spaces mouse changes: events 16667 counts apart have a tick between
them, since each count is at least one microsecond of virtual time, but
whether an interrupt entry also falls between them depends on what the
guest is doing (`profiles/100/evidence/E12.md`), and a recorded run
shows what the guest saw.

An event waits at or after its count until its device can take it, and
later events wait behind it. A recorded log therefore replays each event at
exactly its count; a script only needs counts late enough. To boot to the
Listener with a date typed at the prompt (no `start_time`; the prompt is up
by instruction 150000000, E14 run 9):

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

With `start_time = 2026-12-03 00:00:00` instead of the typed date, the
same boot reaches the Listener by instruction 200000000 with the status
line clock at `12/02/26 19:03:19` (the site's time zone is US Eastern;
E14 run 8).

Two runs with the same disk, configuration and log give the same trace.
The record's first line is a header naming the event log version and the
time rule: `# usim adapter events 2: virtual time 1 us per
macroinstruction and per clock read, 60 Hz tick every 16667 us`. Replay
refuses a log whose first line starts with `# usim adapter events ` but
is not exactly that line (a version-1 log, one microsecond per
macroinstruction only, or any other rule or tick); such a log must be
recorded again. A script written by hand may omit the header.

`lm boot`, `lm dev trace` and `lm dev micro-record` replay a log on T0 with
`--events LOG`, delivering each `key CODE` word, each `mouse` event and
each `chaos` packet at its boundary as the reference does
(`microcode-engine.md` 9.1; device contract 7.2, 7.3, 9.2). They refuse
a log that holds a key name, `type` text or a boot word, so a script is
first replayed and recorded by the reference, which writes each key it
delivers as `key CODE` (`tests/integration/test_replay_screen.rb` types a
date and a form this way). A `start_time` run's recording holds the TIME
answer as a `chaos` line, so T0 replays the date without the prompt
(`tests/integration/test_time_replay.rb`).

The keyboard device takes a character as soon as the guest has moved the
previous one to its own buffer, so a long `type` line arrives faster than
the Listener reads it. A 200-character line typed at once reached the
reader with only its first four bindings (characters were lost, most
likely in the guest's keyboard buffer), while one word or one
`key space` every 500000 instructions read completely
(`profiles/100/evidence/E10.md`). Pace long input.

### State image export

`export_at = N` and `export_file = FILE` in the `[adapter]` section (set
together) write a state image, version 3 ([state
contract](state-contract.md), [device contract](device-contract.md)
section 2, `profiles/100/strata/state-image.dl`), at boundary N: the Nth
macroinstruction is about to be dispatched and N - 1 have completed, so
`export_at = 1` is the first macroinstruction of the boot. The image is
the machine between two steps: the one before the step that executes the
boundary's `OPDTB` DISPATCH. The adapter learns of the boundary inside
that step, so the image takes the pending group (micro-PC and the
address after it, OA, a due MD word, a control-store write, a due stream
advance) the step found as it started. The run continues; add
`stop_at = N` to stop there. The export only reads the machine, so in deterministic
mode a run with an export takes the same path as one without (compared
for the version 2 exporter, `profiles/100/evidence/S0.7.md`); in live
mode the export's wall time shifts the host clock.

At a boundary the adapter writes its images (this export and the fixture
windows' entry and exit images) and marks the windows' touch logs
first, and only then makes the boundary's deliveries (the 60 Hz tick,
the interval timer, logged input; Deterministic mode above). An image is
therefore the machine before any of the boundary's work, the one T0
stops at with `BOUNDARY` (machine contract decision 9), and a run
resumed from it makes that boundary's deliveries itself.

The image has the eleven sections of the state contract, in order: IDNT
(the identity, state contract 3.1), CPU (the registers, the pending
group, the counts, the SPC stack and M-memory), AMEM, PDLB (the PDL
buffer as the machine holds it, not flushed into memory), MAPS, IMEM,
DMEM, PMEM (every nonzero physical frame as the machine holds it), DISK
(every block written since the run started, as it is at the export),
DEVS (the device registers of the device contract) and END (the SHA-256
of everything before it). The disk's base identity is taken before its
first write. Fields usim has no counterpart for hold the contract's
stated value: OPC slots 1-7 are 0, since usim keeps one OPC register.
The mode register is kept whole for the image (the byte last written to
766012, 0 after a reset); usim itself uses only its PROM-disable bit.
Bits usim keeps that the hardware register does not hold are dropped:
LC's copies of interrupt control and need-fetch (fields of their own),
interrupt control outside bits 29-26, SPC bits above 18 and
dispatch-memory bits above 16.

In deterministic mode `vtime` is the virtual time of the rule above as it
stands before the boundary's own advance: the clock reads plus the
instruction count less one, or the clock reads alone at instruction
count 0, and `next_tick`, `timer_due` and `events_delivered` come from the
event layer. Live mode keeps no virtual time, so its image holds the
power-on values: `vtime` 0, `next_tick` 16667, no timer due and no events
delivered.

The export refuses the following, exiting 1 with a report and writing no
file:

* a usim built without SDL3: only that build has the I/O board registers
  DEVS records;
* a warm boot: only a cold boot has a base disk and a count that starts
  at boot;
* a disk in a unit other than 0, or no disk in unit 0;
* a disk image whose size is not a whole number of blocks, whose block 0
  is not a label, or whose label lists a partition running past the disk
  or names as current a partition it does not list;
* a device field with a bit set outside its mask in the device contract:
  a Unibus-map error in error-status bit 5, a disk fault in flags bit 6, a
  keyboard code above 24 bits;
* a nonzero Unibus map register, or a disk transfer in progress;
* no memory or more than 15360 frames (memory lies below the Xbus I/O
  space at 17000000), or a disk of more than 421000 blocks.

The file is written as `FILE.tmp`, created readable by its owner only because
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

`export_upc = ADDR` (octal, an I-memory address below 40000) replaces
`export_at`: the image is written between steps, the first time in the
run that the next step to execute is I-memory word ADDR, a step the
inhibit flag skips not counting, with the boundaries dispatched so far as
its instruction count. A version 3 image holds any state between steps,
so states before the first boundary export and validate; the trigger is
an I-memory word, so a state of the PROM run cannot be chosen. At the `OPDTB`
dispatch (`export_upc = 166`) the image is byte-identical to the
`export_at = 1` image of the same run: the state between steps and the
state the DISPATCH's step found as it started agree. A run that never
reaches ADDR exits 1 saying no image was written.

`tools/state-image IMAGE` validates a version 3 image (state contract
sections 2 to 4: framing, every section's layout and rules, the closing
SHA-256) and prints a summary; a malformed image exits 1 with the first
problem found.

`lm state-diff [--max N] A B` compares two images, each checked by the
reader first, and lists every field they differ in, one line each (the
first N, 50 by default): the section, the field (a CPU register, an
A-memory, M-memory or map address, a physical frame and word, a disk
block and byte, a device field) and both values. It exits 0 when the
images are byte-identical, 1 when they differ and 2 when either is
refused. `lm dev boot --save-state-at B:OUT`, repeatable, saves T0's image at
boundary B on the way to the run's stop (B below `--boundaries`;
`--save-state` saves the stop), the same machine an export at
`export_at = B` takes; `make check-g2` compares the two at gate G2's
checkpoints. `lm boot` folds the record of every boundary it passes into
the digest of State and digest (`lm_cadr_run_to`), and prints, after
its stop line and counts, `boundary B digest H records N` for each image
saved on the way, in boundary order, then `digest H records N` for the
stop: from power-on, with every boundary of the adapter's shape, N is
the boundary count and H the digest of the D line for that count. After
`--load-state` the digest covers only the boundaries run since the load,
since a state image does not carry it.
`tools/wasm-boot.mjs` prints the same lines, which `make check-g2w`
compares.

### Fixture windows

`windows = FILE` in the `[adapter]` section names the fixture windows of
`docs/fixtures.md` and needs record or replay and a `trace` file. FILE
is relative to the run directory (with `run-usim.sh`, give an absolute
path), and the outputs are written there. Each line of FILE is
`N M NAME`: decimal boundaries with 1 <= N < M, each window after the last
one's M, at most 256 windows, NAME of 1 to 40 characters from `a-z`, `0-9`
and `-`, used once; single spaces, LF line ends, nothing else. A malformed
file stops usim at start, naming the line where one is at fault. For each window the adapter
writes full records for boundaries N to M, `NAME.entry.lmstate` at N,
`NAME.exit.lmstate` at M (version 3 images, both taken before the
boundary's deliveries, like
`export_at`), and `NAME.frames`: the header `# usim adapter frames 1`, a
line `window N M`, then the decimal number of every physical frame
`main_memory_read` or `main_memory_write` reached from N to M, increasing.
Since both images and both edges of the touch log come before their
boundary's deliveries, a window's frames span boundary N's deliveries
up to boundary M's, M's own excluded: exactly the run from the entry
image to the exit image.
Disk transfers and the export's own copy do not mark frames; a window with
a disk transfer is not clean anyway. Files are written owner-only under a
`.tmp` name and renamed when complete. A window the run does not finish is
reported at exit, which then has status 1. Each window writes two whole
exports of 22.7 to 23.6 MB (the DISK section grows with the blocks
written), so 256 windows take about 12 GB until `lm fixture` cuts them
down.

### Micro record

`micro = FILE` in the `[adapter]` section writes the micro record of
`docs/micro-record.md`, version 1: the processor's state after each
microinstruction step of a window. `micro_start` (default 0, power-on) is
the window's first step, `micro_steps` (default 0, to the end of the run)
its length, and `micro_digest` (default 0) replaces the `S` lines by a
digest line every that many steps. A window the run does not finish (a
bounded one cut short, or one whose start the run never reaches) is
reported at exit, which then has status 1. The record, like the trace, is
created owner-only. The record only
reads the machine; in deterministic mode two runs write byte-identical
records (`tests/tools/test_micro_record.rb` checks the first 300 steps
when `LM_REF` holds a build). The record carries the executed microcode words, so like
traces it is run data, kept outside the repository.

```sh
cat >adapter.ini <<EOF
[adapter]
record = events.log
micro = micro.txt
micro_steps = 2035604
stop_at = 1
EOF
reference/run-usim.sh "$LM_REF/runs/prom" 60 adapter.ini
```

In the deterministic System 100 cold boot (PROM `promh.mcr`, the release
disk) this records:

| Step | Event |
|---|---|
| 0 | power-on: inhibited, `upc` 0, `word` 0, `fault` set |
| 1 | the PROM's first instruction, at 0 |
| 1352363 | the PROM writes PROM-disable (`promdisabled` first set; the step is PROM 523) |
| 1352364 | the last PROM step: the word already fetched from the PROM (at 6) still executes |
| 1352365 | the first I-memory step, at 7 |
| 2035603 | the first boundary, the `OPDTB` dispatch at 166 (`I 1` of a version 3 trace) |

The PROM thus runs 1352365 steps, 0 to 1352364, and the microcode it
loads then runs 683238 steps to the first macroinstruction.

## Known issues

The release README lists one known bug: the blinker that shows the point
does not work. It is a System bug, not a simulator one, and it affects what
the screen shows, so screen comparisons near the cursor must expect it in
both machines.
