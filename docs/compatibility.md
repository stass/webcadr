# Compatibility

What the runtime is shown to do against the reference, the original
microcode 323 running in the pinned `usim` fork (`docs/reference.md`),
and what no comparison can show. Each workload names the make target
that checks it. Catalog status lives in `profiles/100/catalog/`; open
work in `TODO.md`.

## Tested workloads

Every workload starts from power-on with the release disk and the boot
PROM and runs deterministic time (engine 9.1), and a session is a log
of keys due at boundaries, so both machines see the same events at the same
boundaries. In `check-replay-screen` and `check-g2` the reference records
the log while it replays the script and T0 replays that log; `check-g2w`
replays the committed log `tests/fixtures/100/typed-session.events`,
the keys the reference delivered. None is part of `make check`. Each
needs what `LM_REF` holds, the reference build
(`reference/build-usim.sh`) or, for `check-g2w`, the release disk and
Node, and prints a skip message without it.

| Workload | What is equal | Target | Gate |
|---|---|---|---|
| The PROM's whole run, 1,352,365 steps from power-on | T0's micro record and the reference's, step by step (`tools/micro-lockstep`) | `check-micro-lockstep` | G1p |
| The cold boot to the date prompt in Lisp Listener 1 | The screen at boundary 150,000,000, byte for byte (`tests/integration/test_boot_screen.rb`) | `check-boot-screen` | |
| The typed session: a date typed and confirmed at the prompt, then `(expt 2 10)` at the Listener (`tests/integration/typed_session.rb`) | The screen at boundary 250,000,000, with the form's value on it, byte for byte; every logged key delivered; the same run without the form's keys gives a different screen (`tests/integration/test_replay_screen.rb`) | `check-replay-screen` | |
| The typed session | The whole version 3 state image at boundaries 1, 160,010,000, 160,060,000 and 250,000,000, byte for byte; `lm state-diff` reports any difference (`tests/integration/test_g2_images.rb`) | `check-g2` | G2 |
| The error-handler session: from the typed session's date, `(car 5)` inspected with Control-B and proceeded with a replacement argument, `foo` proceeded with a value, `(cons 1)` aborted, each in the debugger (`tests/integration/test_s4_errors.rb`) | The whole version 3 state image at boundaries 225,000,000, 272,000,000 and 305,000,000, one after each error's handling, and the screen at the last, byte for byte; `lm state-diff` reports any difference | `check-s4-errors` | S4.1 |
| The collector session: from the typed session's date, `(gc-on)` (its two questions answered y and n, keeping it incremental; it flips at once), `(gc-status)`, an allocating loop, a flip forced with `(si:gc-flip-now)`, `(gc-status)`, a second allocating loop and `(gc-status)` (`tests/integration/test_s4_gc.rb`) | The whole version 3 state image at boundaries 192,000,000, 218,000,000, 238,000,000 and 300,000,000, after the first flip and its status, the first loop, the forced flip and the last status, and the screen at the last, byte for byte; `lm state-diff` reports any difference | `check-s4-gc` | S4.3 |
| The window-system session: from the typed session's date, System E selects the editor, `(defun two (x) (list x x))` is typed into its buffer and evaluated with Control-Shift-E, System P selects Peek, a space dismisses its help and p selects its process display, and System L returns to Lisp Listener 1, where `(two 12)` prints `(12 12)` (`tests/integration/test_s4_windows.rb`) | The whole version 3 state image at boundaries 188,000,000, 199,000,000, 218,000,000 and 245,000,000, on the editor with the definition evaluated, Peek's help, Peek's process display and the Listener with the value, and the screen at the last, byte for byte; `lm state-diff` reports any difference. The keyboard only: the pointer half of S4.2 is the pointer session's row | `check-s4-windows` | S4.2 |
| The pointer session: from the typed session's date, `(si:setup-cpt)` at the Listener, `mouse` lines that push the cursor to the top left corner and move it six steps to (480, 432), and the right button double-clicked, which brings up the System menu (`tests/integration/test_s4_pointer.rb`) | The whole version 3 state image at boundaries 170,090,000, 170,300,000 and 172,000,000, with the cursor at (0, 0), at (480, 432) and on the menu, and the screen at the last, byte for byte; `lm state-diff` reports any difference | `check-s4-pointer` | S4.2 |
| The peer session: the reference, with its `udp` backend, against `lm peer --chudp` (start time 2026-12-03 00:00:00): the date from the peer's TIME answer, `LOCAL-FILE` loaded from the peer, `FILE` formatted, then a file written in `FILE`, read back and the text read written, reversed, to a second file (`tests/integration/test_s4_peer_lockstep.rb`); the recording is made anew each run | The recording's first packet is the TIME answer, the peer opened the four QFASL files, the reference's disk gives `FILE` the comment `LM File System` and holds the written text and the reversed readback; the recording replayed in the reference and on T0 gives the same whole version 3 state image at boundaries 250,000,000, 335,000,000 and 420,000,000, and the same screen at the last, byte for byte | `check-s4-peer-lockstep` | S4.4 |
| Mouse events: from the typed session's date, four `mouse` lines at the idle Listener, both counters wrapped below 0 and the head switch pressed and released (`tests/integration/test_mouse_lockstep.rb`) | The whole version 3 state image at boundary 172,000,000, after the mouse lines, byte for byte, the I/O board's counters, switches and CSR included; the screen is not compared: without `(si:setup-cpt)` the guest does not read the counters at an idle Listener (`profiles/100/evidence/E12.md`, Idle mouse tracking) | `check-mouse-lockstep` | |
| The Wasm core under Node against native T0 on the typed session's log | The state images, the final screen and the record digest over every boundary, byte for byte (`tests/integration/test_g2w_images.rb`). By default the checkpoints are boundaries 1 and 2,000,000 and the log's first keys are moved to fall due from boundary 1,000,000; `LM_G2W_FULL=1` replays the log unchanged to `check-g2`'s checkpoints | `check-g2w` | G2w |

`check-g2w` compares the Wasm core with native T0, and `check-g2` native
T0 with the reference. With `LM_G2W_FULL=1` the checkpoints are the same
and the committed log is the one `check-g2` records, so together they
make the Wasm core's images the reference's; the default run shares only
boundary 1 with `check-g2`.

Behaviour outside these workloads is not compared: anything after a
session's last checkpoint, any input other than the sessions', and any
device use the sessions do not make (the mouse beyond the device state
above, Chaosnet traffic other than the peer session's, the serial
interface, and disk transfers other than the boot's and the sessions').

## A boot signal on a running machine

The reference's adapter numbers boundaries from one power-on and is given
no boot signal inside a run (engine 5.2). A session that contains a boot
signal is compared in lockstep up to the signal and not after it. No
reference state exists for the machine after the signal: main memory is
not cleared and time carries over, so it is not the machine a power-on
boot gives, and its screen need not match one. After a signal the only
check is functional: the machine reaches the Listener and runs the
scripted session. No tested workload above contains a boot signal.

## Warm boot

`lm_boot_signal` takes cold or warm and presents usim's keyboard word to
the I/O board: 077600046 for cold, 077600062 for warm. The release
microcode reads bits 5-0 of the word and takes the cold boot (reload the
current band) for octal 046 or for no word, and the warm boot (no band
reload) for any other code (`profiles/100/evidence/H20.md`). A warm boot
keeps main memory except physical word 777, which the microcode
overwrites with a channel command word, and except any main-memory
section of the microload, which the PROM loads on both paths (whether
the 323 microload has one is unchecked; `showmcr` output answers it). The
microcode does not check that the kept memory holds a valid world.

The warm boot is unsupported while H20 is open: `lm_boot_signal` accepts
it and the machine runs the microcode's warm path, but no comparison
covers it and nothing here claims it matches usim or the CADR. The
reference cannot restore a state and export images in one run, and the
adapter is given no boot signal inside a run. The cold boot is the
supported way to restart, and how the user recovers a machine stuck in a
loop.

## The display and the mouse after a cold boot

Every host is to show the polarity TV mode bit 2 selects, as the CADR's
monitor does: a 1 bit white on black with the bit clear, black on white
with it set (device contract 8.3). Power-on clears mode bits 3-0 and no
boot of System 100 writes bits 3 or 2 (E12, TV frame interrupt: the
schematics), so a machine started from power-on, on the page or
natively, shows white text on a black screen, and at an idle Listener
tracks the mouse only at disk completions (device contract 7.3). This is
the CADR's behaviour with this band, not a fault. `(si:setup-cpt)` sets
both bits (black on white, frame interrupt enabled). design.md 11.2 has
the shipped Listener checkpoint taken after it, so that a page that
resumes the checkpoint needs nothing typed. A boot signal is not a power
reset: the bus reset it causes clears only mode bit 4, so a cold boot
signalled on a running machine keeps the bits it had (device contract 5,
8.3).

The page ends a cold boot of the release disk as the shipped
checkpoint's build does, when the Chaosnet peer is attached
(web/login.ts COLD_BOOT_SETUP). It has no signal that the Listener
reads, so at boundary 161,000,000, where the build types it, it types
`(si:setup-cpt)` and Return; 19,000,000 boundaries later
`(progn (send terminal-io ':clear-screen) (print-herald) (values))` and
Return, so the Listener shows only the boot banner black on white with the mouse tracked; and then the
automatic login when it is on. The page's own typing goes through the
soft keyboard's text path (web/typing.ts), and a key the user types
first drops what is not yet typed, with a notice. Without the peer the
boot asks for the date, and on a disk the user picked the page cannot
know what reads, so it types nothing; a session the machine checkpointed
before the setup was typed resumes without it.

A state image keeps the mode it was saved with. A host checkpoint saved
from a machine that never ran `(si:setup-cpt)`, after a native cold boot,
a cold boot whose setup the user's key dropped, or from any state image
taken without it, resumes white on black with the mouse idle. Running
`(si:setup-cpt)`, or resetting the disk's overlay, changes it.

The page's status line says when it resumed a saved session rather
than the shipped checkpoint, with the date the session was saved, and
says that an older version of the page made it when the session descends
from another shipped checkpoint or was saved without a record of its
origin (web/checkpoint.ts startedText); Reset discards the session.

A session is saved every two minutes while the machine runs, when the tab
is hidden (a machine the user has typed into or clicked, or one resumed),
and by Pause or Suspend when hidden (web/autosuspend.ts), which
then hold the machine; a held machine keeps its memory, since freeing it
would mean repeating the whole start. A machine continued after a hold
leaves the held checkpoint as the resume point until the next save, so a
reload within two minutes of continuing, with no disk write since,
resumes the older state. The disk overlay is saved by its own
write-behind pass, so a guest's disk write after the last checkpoint keeps
that checkpoint from loading and the next load cold boots. A machine
started from the shipped checkpoint, whose image holds the blocks its
build wrote, is checkpointed before its first slice, so those blocks are
saved with a checkpoint beside them and a reload resumes the session.
A tab that ends while a checkpoint's own blocks are saved and before its
image is (at the start, while the shipped image's blocks and then the
image are written, or a hide save after a guest's disk write) still leaves a saved disk with no checkpoint that
loads, and the next load cold boots. The question on
closing is the browser's own, shown only after the user interacted with
the page and mostly not on phones. A machine whose disk's changes are kept
in memory only cannot be paused or suspended.

## System 304

Observed on T0 only (profiles/304/evidence/site.md); the reference has
not run this disk.

**Display.** The System 304 band sets TV mode bits 3 and 2 during its
boot, so a cold boot is black on white with the frame interrupt enabled
before anything is typed, and `(si:setup-cpt)` is not needed (result
11). With the Chaosnet peer attached the boot does not ask for the date
and its Listener shows the banner and the Listener's two lines on its
package and readtable, so nothing but the login is typed after a cold
boot. Only the shipped checkpoint holds the banner alone.

**Files.** With System 304's pack the band logs in, reads files under
`SYS:` (`/sys/`) and `SYS: SITE;` (`/ams/site/`), and copies files from
`/upload/` to `/download/` (`make check-world WORLD=304`). The pack
serves the check-ins' sources, which hold no compiled site files, and the
peer takes writes only under `/download/` and the disk has no `FILE`
partition, so `(load-patches)` stops at a file-not-found error for
`/ams/site/hsttbl.qfasl` that the user can abort (evidence result 6), and
`make-system` has nowhere to compile what it would load.

**Summer time.** The band keeps the USA's daylight saving rule
(`sys` `io1/time.lisp` 220-238) with the site's zone of one hour east. In July
it shows UT+2, Central European summer time. From the last Sunday in
March to the first Sunday in April it shows UT+1, an hour behind
Central European summer time, and on the last Sunday in October it returns to
UT+1 at 00:00 UT instead of 01:00 (result 10). The peer sends UT and
does not correct the display.

**The checkpoint's clock.** The Listener checkpoint is built with no
peer, so its time of day is the date its event log types,
`2026-12-08 12:00` local time (11:00 UT), plus its seconds of virtual
time, as System 100's is (design.md 11.2); a cold boot with the peer
gives the current time.

**Versions.** The source archive's files are the ones the band records:
every source file of System 304.0 and ZWEI 130.0 the band records is an
unversioned file of the archive, and the definitions sampled are the
archive's (result 8). The band records no file versions, and no build
record ties the band to the check-in.

## Microloads other than the release's

The microload record (engine 3.6), and with it the macroinstruction
boundary, deterministic mode, lockstep at boundaries and any compiled
tier, exists only for the control store the release's `MCR1` gives,
identified by its SHA-256 digest. Under any other control store the
lookup finds no record and no compiled code:

* The machine runs on T0, every step interpreted.
* There are no macroinstruction boundaries, so nothing that counts or
  compares at boundaries applies; only comparisons indexed by step, such
  as the micro record (`lm micro`) or a state exported at a micro-PC
  (engine 4.3), compare with the reference.
* With the PROM disabled, deterministic mode stops `UNIMPLEMENTED` at the
  first step of the new generation, so such a microload runs in
  interactive mode only (engine 9.1).

This covers a microprogram experiment (engine 4.3), another microload
partition, and microcompiled functions the world loads into the control
store. The PROM, while it is enabled, also runs on T0 with no record and
no boundaries, in either mode; G1p compares its run by the micro record.

## System 100 behaviour that looks like a fault

Some of what a user meets in the release world is System 100's own
behaviour, which the machine reproduces as it should.

### The Inspector traps as it starts

System I brings up an Inspect Frame whose typeout pane
shows `>>TRAP 3036 (ARGTYP CONS M-T T CAR CAR)` in
`TV::INSPECT-PRINTER`, called from `(:METHOD
TV:FUNCTION-TEXT-SCROLL-WINDOW :PRINT-ITEM)` with `LINE` the symbol
`TV::INSPECT-PRINTER`, `ARG` `NIL` and `ITEM-NO` 0. The cause is in the
release's `FUNCTION-TEXT-SCROLL-WINDOW :SETUP` (`sys/window/tscrol.lisp`
lines 225-239): its argument is the list (print function, print
function argument, items, top item, label, item generator), and with no
item generator it pushes every element of that list into the items
array, not the elements of the items, its third. Item 0 is therefore the
print function's name, and `INSPECT-PRINTER`, which takes each item as a
list of things to print (`sys/window/inspct.lisp` lines 148-160), takes
its `CAR`. The Inspector's display lists reach `:SETUP` in that shape
(`inspct.lisp` lines 92-100, 121-138), so every inspection without an
item generator fails the same way. No System 98, 99 or 100 patch in the
release changes the method.

Evidence: the reference (usim fork, `LM_REF` the `ref-chudp` build),
booted from power-on with the typed session's date and System I typed
at boundary 170,000,000, shows the same trap with the same arguments and
the same panes at boundary 200,000,000, without a login or the
Chaosnet peer; T0 from the shipped Listener checkpoint shows the same
screen. At the Listener, `(send w :setup (list 'foo 'bar (list 1 2) 0))`
on a fresh `TV:INSPECT-WINDOW` leaves the items `(FOO BAR (1 2) 0)`, not
`(1 2)`.

### The mouse is idle until `(si:setup-cpt)`

After a boot the cursor does not follow the mouse and the buttons do
nothing at an idle Listener. The microcode reads the mouse only in the
60-cycle work of its Xbus interrupt, which at an idle Listener only the
TV's frame interrupt enters, and System 100 enables that interrupt (TV
mode bit 3) only in `SI:SETUP-CPT`, which a boot does not call
(`docs/device-contract.md` 7.3 and 8.2; `profiles/100/evidence/E12.md`,
Idle mouse tracking). `(si:setup-cpt)` at the Listener writes the main
TV's mode as 14 octal (interrupt enable and black on white, clock mode
0), loads the default CPT sync program into the sync RAM and writes the
vertical spacing register; it changes no keyboard or console state.
After it the mouse is tracked for the rest of the session, and bit 2
turns the display, the page's included, to black on white
(`docs/device-contract.md` 8.3).

Upstream usim tracks the mouse without the call: it raises the Xbus
interrupt at every tick whatever mode bit 3 holds
(`usim/tv.c` lines 23-27 and 135-146 in `usim-2023-03-24.tar.gz`,
`profiles/100/sources.lock`). The CADR's TV board requests the interrupt only with bit 3 set
(E12, TV frame interrupt: the schematics); the machine and the
reference fork follow the board.

## Facts whose only source is usim

A profile entry with status `oracle-only` takes its fact from usim's
source alone. T0 agrees with the reference on it by derivation, so that
agreement says nothing about the CADR (engine 4.2). Each is listed below
with what would confirm it: the experiment its `confirm` field names, and
the schematic sheet or other document that shows the hardware.

Sheets are named by their file in the CADR schematics index
(`https://tumbleweed.nu/lm-3/schematics.html`, design.md reference 3) as
`board/sheet`: `cadr` the processor, `cadr1` the CADR bus interface,
`cadrio` the I/O board, `cadrdc` the disk controller, `cadrtv` the TV,
`chaos` the Chaosnet interface. The index gives no sheet titles, so a
sheet is chosen by its name and by the sheets usim's source cites; reading
it confirms the choice along with the fact.

### `profiles/100/strata/cadr.dl`

| Entry | Experiment | Sheet |
|---|---|---|
| `conditional_alu` `decode` | H2, H3 | `cadr/source`, the 74S139 at 3D04 that decodes the multiply and divide steps (usim's citation); `cadr/aluc4` |
| `conditional_alu` `divide_bits_6_and_5` | H3 | `cadr/aluc4` |
| `conditional_alu` `carry` | H3 | `cadr/aluc4`, `cadr/alucry`; `cadr/ob` for the right-shift sign |
| `bus_access` `unclaimed_unibus` | H11 for the value read; H19 for whether the boot reaches one | `cadr1/ubcyc`, `cadr1/reqtim`, `cadr1/ubd` |
| `unibus_addresses` `tape_controller` | H19: the boot never reaches it | None: the index has no tape controller |
| `xbus_io_devices` `tv_memory` | H11, H19 | `cadrtv/xbadr`, `cadrtv/nxbctl` |
| `xbus_io_devices` `color_tv_memory` | H19 with the color TV off | None: the index identifies no color TV board; usim's `colortv.c` cites `cadrtv` sheets (`ntvinc`, `nsyadr`, `ramcol`, `synmod`) |
| `xbus_io_devices` `color_tv_control` | H19, as `color_tv_memory` | None, as `color_tv_memory` |
| `xbus_io_devices` `tv_control` | H11 | `cadrtv/nxbctl`, `cadrtv/synmod` (usim's citation) |
| `xbus_io_devices` `prom_parity_fix_word` | H19: the only unclaimed Xbus I/O address the boot reaches | `cadr1/cxbus`, `cadr1/xa`, `cadr1/reqerr` for the value read |
| `reset_and_boot` `reset_fault_flag` | H9b: a boot signal raised on a running oracle, with the micro record across it | `cadr/vctl2`, `cadr/init`, `cadr/flag` |

### `profiles/100/strata/devices.dl`

| Entry | Experiment | Sheet |
|---|---|---|
| `disk_controller` `power_on` | None: both engines start from the same state | `cadrdc/dcreg`, `cadrdc/dccmd`, `cadrdc/dcsts` |
| `disk_controller` `reset_condition` | None: no release code issues the reset | `cadrdc/dccmd`, `cadrdc/dcreg` |
| `disk_controller` `transfer_memory_width` | None: the observed CCW lists name pages below 2^22, which cannot show the width | `cadrdc/dcxbsa`, `cadrdc/dcxbus` (the width of the Xbus address) |
| `disk_controller` `transfer_bad_start` | None | `cadrdc/dctrid`, `cadrdc/dcsts`; the Trident drive's documentation, not in the pinned sources |
| `disk_controller` `transfer_order` | None | `cadrdc/dcccw`, `cadrdc/dcchan` |
| `iob` `unassigned_low` | H19 | `cadrio/iobadr` |
| `iob` `beeper` | H11 | `cadrio/iobkbd`, `cadrio/iobadr` |
| `iob` `unassigned_114` | H19 | `cadrio/iobadr` |
| `iob` `unassigned_130` | H19 | `cadrio/iobadr` |
| `iob` `serial` | H19 | `cadrio/iobser` |
| `iob` `unassigned_high` | H19 | `cadrio/iobadr` |
| `iob` `read_only_writes` | H11 | `cadrio/iobadr`, `cadrio/iobkbd`, `cadrio/iobmse`, `cadrio/iobclk` |
| `tv` `memory` | H11, H19, as `cadr.dl` `tv_memory` | `cadrtv/xbadr`, `cadrtv/nxbctl` |
| `tv` `sync_data` | H11 | `cadrtv/ntvinc`, `cadrtv/nsyadr` (usim's citations), `cadrtv/nsyram` |
| `tv` `power_on` | H11 | `cadrtv/nsyreg`, `cadrtv/ntvinc`; the frame buffer's power-on contents are random on real memory |
| `tv` `display` | H11; a frame dump of the CADR at the Listener | `cadrtv/nrashf`, `cadrtv/synmod` |
| `chaosnet` `obsolete_150` | H19 | `chaos/qadadr` |
| `chaosnet` `obsolete_154` | H19 | `chaos/qadadr` |
| `chaosnet` `chaos_interrupt` | H11 | `chaos/qadint` |

### Defaults taken from usim until an experiment answers

These `cadr.dl` entries have status `unverified`; their default is
usim's behaviour, marked oracle-only, and T0 runs it. The experiment
named settles each; if it cannot, the entry becomes oracle-only and the
sheet is what remains.

| Entry | Experiment | Sheet |
|---|---|---|
| `memory_interface` `cycle_timing` | H6a | `cadr/vctl1`, `cadr/vctl2`, `cadr/md` |
| `memory_interface` `refused_cycle` | H6b | `cadr/vctl2`, `cadr/mds` |
| `map` `map_data_fault_bits` | H6c | `cadr/vmemdr` |
| `map` `map_data_bit_29` | H6c | `cadr/vmemdr`, the sheet that drives source 9 bit 29 (usim: tied high) |
| `bus_access` `nonexistent_memory` | H6d | `cadr1/reqtim`, `cadr1/reqerr` |
| `spy_registers` `Flag Register 1` | H19 | `cadr1/dbgin`, `cadr1/diag` |
| `spy_registers` `Flag Register 2` | H19, then H11 | `cadr1/dbgin`, `cadr1/diag` |
| `bus_interface_registers` `error_status` | H11, H6d | `cadr1/reqerr` |
