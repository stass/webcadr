# Lockstep: commands, records and narrowing

Lockstep runs the reference ([`reference.md`](reference.md), usim with the
project's adapter) and T0 on the same disk and the same inputs and compares
what each leaves. The reference is the oracle: agreement between T0 and
itself proves nothing. This document defines the commands, the boundary
trace and the way a divergence is narrowed to one step. The micro record is
defined in [`micro-record.md`](micro-record.md), the state image in
[`state-contract.md`](state-contract.md), and what is compared and where in
[the engine design](microcode-engine.md) section 7.

Both machines run deterministic time ([`reference.md`](reference.md),
Deterministic mode): every input arrives at a macroinstruction boundary and
the run is a function of the disk, the PROM and the event log. A comparison
of runs under uncontrolled time or input is not a lockstep.

## 1. What is compared

| Level | Record | Reference writes it | T0 writes it | Compared by |
|---|---|---|---|---|
| Whole machine, at a checkpoint | version 3 state image | `[adapter]` state export (`reference.md`, State image export) | `lm boot --save-state`, `lm dev boot --save-state-at` | `lm state-diff` |
| Macroinstruction boundary | boundary trace (section 3) | `trace` in `[adapter]` | `lm dev trace` | `lm dev trace-compare` |
| Microinstruction step | micro record | `micro` in `[adapter]` | `lm dev micro-record` | `lm dev micro-compare` |
| Screen | PBM of the TV's raster | `usim.pbm` at exit | `lm boot --screen` | byte equality |

The finer the level, the shorter the window it can cover, so a divergence
is bracketed at a coarse level and then re-run at a finer one (section 5).

## 2. Commands

`lm` is `build/native/lm` (`make native`). A count is decimal. Every output
file is created owner-only (mode 0600) and never replaces an existing file
or link. The inputs are untrusted: the PROM, an event log and a state image
are read whole and checked before use; the disk is opened read-only and
read by block as the run needs it; the two compare commands stream their
records and refuse a malformed line with its number. T0's disk writes go to
an overlay that a saved state image records and `--load-state` restores.

| Command | Does | Exit |
|---|---|---|
| `lm boot [--steps N] [--boundaries B] [--screen OUT] [--events LOG \| --interactive] [--load-state IN] [--save-state OUT] PROM DISK` | Powers T0 on (or loads `IN`) and runs until N steps, boundary B, or a stop; prints the stop, the step, `icount`, virtual time and event counts, and the TV mode register | 0 N or B ended the run; 1 the machine stopped first; 2 refused, or a save or the screen failed to write |
| `lm dev boot` *(`lm boot`'s options)* `[--save-state-at B:OUT ...] [--measure OUT]` | `lm boot` that also saves images at earlier boundaries and writes a measurement file | As `lm boot`; 1 also when a `--save-state-at` boundary was not reached; 2 also when the measurement failed to write |
| `lm dev micro-record [--start N] --steps N [--digest K] [--events LOG] PROM DISK OUT` | Writes T0's micro record of a window from power-on | 0 window complete; 1 T0 stopped first; 2 refused |
| `lm dev micro-compare [--start N] REFERENCE T0` | Compares two micro records and reports the first difference | 0 same; 1 differ or incomplete; 2 refused |
| `lm dev trace [--full N] [--interval K] [--events LOG] --count N PROM DISK OUT` | Writes T0's boundary trace to boundary `N` | 0 boundary reached; 1 stopped first; 2 refused |
| `lm dev trace-compare REFERENCE T0` | Compares two boundary traces over their `I` and `D` lines | 0 same; 1 differ or one ends first; 2 refused |
| `lm state IMAGE` / `lm dev state --rewrite IN OUT` | Prints an image's facts and summary; or writes the image again through the codec (a test compares the bytes) | 0; 1 the image is refused or the rewrite failed; 2 usage |
| `lm state-diff [--max N] A B` | Prints every field in which two images differ (first N, default 50), then `differences COUNT` | 0 identical; 1 differ; 2 refused |
| `lm dev cut [--start N] --steps N [--events LOG] [--load-state IN] PROM DISK` | The cut-at-every-step harness: over a window that starts `--start` steps after the run's start, a run cut at each step (save, load, step) must equal the uncut run | 0 every step agreed; 1 a step differed; 2 refused, or the run stopped before the window |

Notes on `lm boot` and `lm dev boot`:

* `--boundaries B` counts from power-on, also after `--load-state`; `--steps`
  counts from the run's start. At least one is required, and `--steps`
  bounds a run to a boundary it never reaches.
* A boundary is numbered as the reference's `stop_at` counts it: the
  boundary that dispatches macroinstruction number `icount + 1`. The run
  stops before the boundary's work, with the DISPATCH as the next step
  (engine 7.1), which is the state the reference exports at the same stop.
* `--save-state OUT` saves the machine where the run stopped.
  `--save-state-at B:OUT` saves it at boundary B on the way; the options
  repeat (at most 16) with B increasing and below `--boundaries`, and no
  two output files share a path. After `--load-state` the event log resumes
  at the image's `events_delivered`, the count of every input the saving
  run delivered, logged or from the Chaosnet peer: the right position in
  that run's record, or in the log a run without the peer replayed
  ([`chaosnet-peer.md`](chaosnet-peer.md) 3.1). A log whose position
  does not fit the image is refused. With `--peer-pack` as well, the log
  is a continuation script read from its start, and an entry due before
  the image's `icount` is refused. A boundary the run never
  reached is reported.
* `--events LOG` replays the keyboard words, mouse events and received
  Chaosnet packets of an event log
  ([`reference.md`](reference.md), Deterministic mode) under deterministic
  time. `--interactive` uses the host's clock and is not a lockstep.
  `lm dev trace` and `lm dev micro-record` take `--events` too.
* `--screen OUT` writes the screen as a PBM, the format of the reference's
  `usim.pbm`, whatever ended the run.
* Output paths are compared as written: two spellings of one file (`out`
  and `./out`) pass the check, and the second output to be created is
  refused when it is created: the screen and the measurement before the
  run, an image when it is saved. No file is overwritten.
* `--measure OUT` writes the run's H18 count, total and by executing
  address, and H19 bus histogram
  ([engine](microcode-engine.md) 4.5), and its steps by executing
  address (H13) and its H14 counts of OA modification and of control-store
  and dispatch-memory writes, as the measurement file below, whatever ended
  the run. No count is machine state and no step reads
  one, so the run's output lines, screen and images are those of the
  unmeasured run.

**The measurement file.** ASCII, one record per line, fields separated by
one space, counts in decimal:

| Line | Record |
|---|---|
| 1 | `# lm-measure 4` |
| 2 | `steps FROM TO`: the step counts from power-on where the measurement starts and where the run stopped; it covers steps `FROM` to `TO - 1`. A step that stops before it completes is not in the step count, but its access is counted (`h19`). `FROM` is 0 from power-on and the image's step count after `--load-state` |
| 3 | `h18 COUNT`: the H18 count over that span: the reads of a PDL-buffer or SPC location the previous step wrote, and the map uses in the step after a map write (machine contract 2.4, 8.11) |
| 4 on | `h18 SPACE ADDRESS COUNT`, one for each executing address the span counted, `SPACE` `prom` for a word fetched from the PROM and `control` for one from the control store, `ADDRESS` (`this`) as five octal digits, the `prom` records first, each space in increasing address order. The counts sum to the `h18 COUNT` of line 3. Addresses with a count of 0 have no record |
| then | `h13 SPACE ADDRESS COUNT`: the steps the span executed at each address, `SPACE` and `ADDRESS` as for `h18`, an inhibited step at the address it would have executed, in the same order. The counts sum to `TO - FROM`. Addresses with a count of 0 have no record |
| then | `h14 executed COUNT`, `h14 oa-low COUNT`, `h14 oa-high COUNT` and `h14 after-load COUNT`, in that order: the steps the span executed (`TO - FROM` less the inhibited steps), the executed words that wrote OA-REG-LOW and OA-REG-HIGH, and the control-store and dispatch-memory writes by words fetched from the control store, which follow the PROM's load |
| then | `h14 oa-write SPACE ADDRESS COUNT`: the executed words that wrote either OA half, at their address; the counts sum to the two totals. Then `h14 oa SPACE ADDRESS COUNT`: the executed words OA modification was in effect on (OA not 0 when the word was fetched), at their address. Then `h14 control-write SPACE ADDRESS COUNT`: the control-store writes (JUMP words whose transfer is WRITE-I-MEM, counted at the step that requests the write), at the address written, `SPACE` the writing word's. Then `h14 dispatch-write SPACE ADDRESS COUNT`, the same for dispatch-memory writes, `ADDRESS` four octal digits. Each kind in the order of `h18`; inhibited steps count nothing; addresses with a count of 0 have no record |
| then | `h14 write STEP MEMORY ADDRESS WRITER`, one for each logged write in step order, up to the first 4,096 (`LM_CADR_H14_LOG_ENTRIES`): `STEP` the writing step counted from power-on, `MEMORY` `control` (`ADDRESS` five octal digits) or `dispatch` (four), `WRITER` the writing word's address (`this`, five octal digits) |
| then | `h19 ADDRESS READS WRITES`, one for each physical bus address at or above Xbus I/O (17000000) the span reached, in increasing address order, `ADDRESS` as eight octal digits; an access that stopped the run is counted. Addresses the span never reached have no record |
| last | `end`; a file without it was cut short and is not a measurement |

S4.8 closes H18 and H19 from these files. Each S4 session (and the boot
and session of gate G2) runs its `lm dev boot` with `--measure`, to
the last boundary, and keeps the file with the session's other run
data outside the repository: the lockstep tests make that run as the
session's own `lm dev boot` (no extra run), require the file to end with
`end`, and, when the environment variable `LM_MEASURE_DIR` names a
directory outside the repository, copy it there as `NAME.measure` once
the session passes (NAME is the `name:` the test passes to
`assert_lockstep_session`: `g2-images`, `s4-errors`, `s4-gc`,
`s4-windows`, `s4-pointer`, `s4-peer` or `mouse`; an existing file is replaced). S4.8 collects that
directory and reads the `h18 COUNT` record (H18 holds where it is 0;
a count that is not is attributed by the `h18 SPACE ADDRESS COUNT`
records, as `profiles/100/evidence/H18.md` does, and engine 4.5 gives
what T0 does)
and takes the union of the `h19` addresses, which H19 needs to lie
within the addresses engine section 8 lists. The file holds addresses and
counts, no guest
words. Files of one session whose spans do not overlap may be added record
by record; a file names its span, so an overlap is visible. A load clears
the previous step's write marks, so the first step after `--load-state`
counts no H18 read of what the image's last step wrote: a sum of files
split at an image can miss such a read, which one file over the whole run
counts. A file after `--load-state` therefore gives a lower bound for
H18, and S4.8 closes H18 from files that start at power-on.

An event log the run loop cannot deliver (a key given by name, `type`
text, a boot word) is refused before the run: the reference
replays a script and records each key it delivers as `key CODE`, and that
recording is what T0 replays. The log is read whole, at most 64 MB with
lines of at most 4096 printable ASCII bytes, with non-decreasing counts and,
when it has a header, exactly the version 2 header. A `chaos` line holds
1 to 255 (decimal) words of 16 bits, the most the microcode reads of one
packet (device contract 9.2). The run loop offers each event at the first
boundary at or after its count at which its device can take it: a key
while the keyboard is free, a packet while the Chaosnet interface's
`receive_empty` is set, a mouse event at once. Events whose devices are
free are taken together at one boundary; an event at the log's head that
its device cannot take holds back every later one (device contract 7.2),
so a packet waits behind a key the guest has not read and a key behind
such a packet.

The keyboard is free again once the guest reads the key, which it does
at about every boundary. A long line typed at one count can still lose
keys: in T0, a form of 82 characters typed at one count reached the
Listener without its last 22, every key having been delivered and
recorded, so the loss is past the device, where the run loop cannot see
it. That the guest loses them in its own buffer, rather than through a
T0 defect, is **provisional** until the reference replays the same keys
(a `key` log of the 82-character line at one count, in usim) and shows
the same line; until then a script types a line longer than 30
characters in pieces at separate counts
(`tests/integration/test_s4_peer_files.rb`), which holds either way.

## 3. The boundary trace

A boundary is the execution of a DISPATCH whose dispatch address is the
opcode table `OPDTB` (engine 7.1; `reference.md`, Trace adapter). At each
boundary the record holds, from the microcode's registers:

| Field | Meaning |
|---|---|
| `count` | the boundary number: macroinstructions dispatched before it, plus 1 |
| `upc` | the DISPATCH's microinstruction address |
| `pc`, `inst` | the byte address of the instruction and its 16-bit halfword |
| `sp`, `tos`, `fp` | the stack pointer and its word and the frame pointer, as virtual addresses |

The definitions of `pc`, `sp`, `tos`, `fp` and `inst` are in
`reference.md`, Trace adapter, and are the same for both machines. The
digest is FNV-1a 64 (offset basis `cbf29ce484222325`, prime
`100000001b3`) over `pc`, `sp`, `tos` and `fp` of every boundary in order,
each a 32-bit little-endian value. It is defined over virtual addresses so
that an engine without a PDL buffer computes it.

The trace is text, ASCII, LF line ends, lines of at most 128 bytes. The
first line is the header, `# lm dev trace 3` from `lm dev trace` and
`# usim adapter trace 3` from the reference with `trace_steps = 1`
(version 2, without the step, is read as well); other `#` lines are
comments. Then:

```
I count upc pc inst sp tos fp step
D count digest step
X count kind
```

`count` and `step` are decimal; the other `I` fields are octal; `digest` is
16 lower-case hex digits; `step` is the microinstruction steps completed
since power-on when the line was written, which on an `I` line is the
number of the dispatch step itself (`micro-record.md` section 1). A `D`
line gives the digest of the boundaries up to `count`.

`lm dev trace` writes an `I` line for each of the first `--full` boundaries
(default all), a `D` line every `--interval` boundaries (default 1000000)
and one at the end unless a `D` line for the last count was already
written, and stops at boundary `--count`. It stops with a report naming
the step and the word at a boundary whose DISPATCH lacks the adapter's
five-condition shape (engine 7.1), as the adapter does.

A `D` line every `--interval` boundaries carries the boundary's dispatch
step, as its `I` line does. The end line carries the `step` the
reference's line written at exit has ([`reference.md`](reference.md),
Trace file):

* at boundary `--count`, one more than the boundary's dispatch step,
  because the reference completes and counts that DISPATCH before it
  exits;
* at a boundary refused for its shape, the boundary's dispatch step;
* after any other stop, the steps completed, the step of a halt
  included.

`lm dev trace` writes
no `X` lines: those mark the events the reference delivered (`disk`,
`device`, `tick`, `timer`, `input`, `pending`) and the readers skip them.

`lm dev trace-compare` reads both traces as streams in constant memory, refuses
a malformed line with its number, and compares `I` and `D` lines field by
field, the step included. Counts never decrease and `I` counts increase. It
reports the first line that differs with both values, or which trace ended
first. A trace holds guest addresses and memory words and is run data: keep it
outside the repository.

## 4. The micro record

[`micro-record.md`](micro-record.md) defines the record: `S` lines with the
processor's state after each step, `D` lines with a digest per K steps, `E`
at the end of a complete window. `lm dev micro-record` writes T0's from power-on
(`# lm micro record 1`), the reference's adapter writes the other
(`reference.md`, Micro record), and `lm dev micro-compare` compares the `S`,
`D` and `E` lines of two. It reports:

* `the records are the same`;
* a differing `S` line: the step, the `upc`, each differing field with both
  values, both lines, and the executed word with its fields as `cadr.dl`
  decodes them (a number report: no listing and no symbol);
* with digests, the first window of K steps whose digests differ, and the
  second pass that records it with `S` lines on both sides;
* a record that ends with no `E` is never the same as another: the report
  says which one is incomplete and the step to which the records agree.

## 5. Narrowing a divergence

Narrowing goes from the coarse level to the fine one and ends at a step
and a field. Each pass re-runs both machines from power-on (or, for step 4,
from a saved image) with the same disk and log; determinism makes the
divergence reappear at the same place.

1. **A checkpoint.** `lm dev boot --save-state-at` saves T0's image at each
   chosen boundary; the reference exports at the same boundaries. The first
   checkpoint at which `lm state-diff` reports a difference brackets the
   divergence between it and the previous one. The G2 test does this at
   four checkpoints of a typed session and prints `lm state-diff`'s report
   for each image that differs.
2. **A boundary.** `lm dev trace` and the reference's trace, compared with
   `lm dev trace-compare`, name the first line that differs. The two traces
   must be one version and agree in what they write: the reference runs
   with `trace_steps = 1`, `trace_full` equal to `--full`, `trace_interval`
   equal to `--interval` and `stop_at` at `--count`, and `lm dev trace` has no
   start option, so both run from power-on. With `I` lines up to the
   boundary the divergence is one boundary; with digests it is a window of
   `--interval` boundaries, which a second run with `I` lines narrows.
3. **A step.** `tools/micro-lockstep` records one window on both machines
   from power-on and compares:

   ```sh
   LM_REF=/path/to/reference-build tools/micro-lockstep \
     [--start N] [--steps N] [--digest K] [--stop-at B] RUNDIR
   ```

   The window is `--start` (default 0) and `--steps` (default 1352365, the
   PROM's whole run, gate G1p); `--digest` (default 4096, 0 for `S` lines)
   is the digest interval; the reference stops at boundary `--stop-at`
   (default 1), so a window past that boundary needs a larger one. `RUNDIR`
   must not exist; it receives the reference's run, its record
   `usim/micro.txt`, and T0's `t0.txt`. The exit status is
   `lm dev micro-compare`'s, or 2 when the reference run or `lm dev micro-record`
   fails. With a digest interval the comparison names the
   first K steps that differ and prints the second pass: run the tool again
   with `--start FIRST --steps COUNT --digest 0`, and the comparison names
   the first differing step and its fields. `RUNDIR` belongs under
   `LM_REF` and outside the repository (section 6).
4. **A state before the step.** The step's state can be reached by
   `lm boot --load-state` of a saved image and checked at every step by
   `lm dev cut --load-state`, which finds a state the image does not hold (a
   pending write dropped by the save or load) rather than a wrong step.

`make check-micro-lockstep` runs step 3 over the PROM's whole run (gate
G1p); `make check-g2` runs the checkpoints of step 1 (gate G2).
Both need `LM_REF` and are not part of `make check`.

## 6. Who reads the result

[Engine](microcode-engine.md) 4.4 splits the work on a divergence by role,
and the commands above are the first part of it.

* **Locating** is mechanical, open to both roles. `lm state-diff` and
  `lm dev trace-compare` bracket the divergence (a field of an image, a
  boundary's record); `lm dev micro-compare` gives the step, its address, the
  executed 48-bit word and its decoded fields, and the values that differ.
  The reports are numbers only: no microcode source, listing or symbolic
  name.
* **Diagnosing** is specification-role work: it reads the microcode source
  at the address and the hardware documents, names the cause and returns a
  vector that fails on the engine as it stands, with a change to
  `cadr.dl` or the machine contract, or the clause the contract already
  holds.
* **Fixing** is implementation-role work, from that output alone.

The implementation role does not assemble executed words into a listing.

Run data stays out of the repository and out of shared logs. A micro record
holds microcode words and memory words (and typed input when T0 replayed an
event log); a state image holds all of physical memory, the microcode and
the guest's disk writes; a trace holds guest addresses and words; an event
log holds every typed key; a screen holds what the guest displayed. The
reports of `lm dev micro-compare` and `lm state-diff` print such words on
standard output, so a test log or CI output that carries them is run data
too. The tools create their outputs owner-only, but `tools/micro-lockstep`
takes any `RUNDIR`: keep it under `LM_REF`, as `make check-micro-lockstep`
and the tests do.

## 7. Tests

Every command and record above has a test, listed here. The tests run in
`make check-unit`; those marked (reference) or needing the release disk skip,
with a message, when `LM_REF` holds no usim or no release disk. The reference
tests also run through `make check-micro-lockstep`, `check-boot-screen`,
`check-replay-screen` and `check-g2`.

| Subject | Test |
|---|---|
| Boundary digest, trace line parse, reader checks, version 3 lines, one swapped field found by `lm dev trace-compare`'s library | `tests/unit/test_lockstep.c` (`lockstep_digest_is_fnv1a_over_pc_sp_tos_fp_little_endian`, `lockstep_trace_lines_parse_within_their_widths`, `lockstep_trace_reader_checks_header_length_and_order`, `lockstep_trace_version_3_lines_end_in_the_step`, `lockstep_trace_compare_finds_one_swapped_field`) |
| Event log checks, keys, packets, refusals | `tests/unit/test_lockstep.c` (`lockstep_event_log_*`); `tests/unit/test_cadr_boundary.c` (`cadr_boundary_*packet*`); `tests/integration/test_time_replay.rb`, `make check-time-replay` (reference); `tests/integration/test_lm_micro.rb` (`test_a_recorded_log_of_keys_and_a_packet_is_taken_by_each_command`, `test_an_event_log_the_run_loop_cannot_deliver_is_refused_before_the_run`) |
| Micro record writer, digest, reader refusals, compare outcomes, the second pass | `tests/unit/test_micro_record.c` (`micro_writer_*`, `micro_digest_equals_the_ruby_readers`, `micro_reader_refuses_malformed_records`, `micro_compare_*`) |
| `lm dev micro-record`, `lm dev micro-compare` on the PROM | `tests/integration/test_lm_micro.rb` (`test_record_of_the_first_steps_is_complete_and_owner_only`, `test_digest_record_compares_same_with_itself`, `test_a_t0_record_cut_short_compares_incomplete`, `test_an_existing_file_or_link_is_never_overwritten`, `test_another_prom_image_and_bad_usage_are_refused`) |
| `lm boot`: budget, screen, interactive time, saves, loads, refusals | `tests/integration/test_lm_micro.rb` (`test_boot_*`; the saves at boundaries need the release disk) |
| `lm dev boot --measure`: the file's records, the start after a load, a run and its images unchanged, refusals | `tests/unit/test_micro_machine.c` (`micro_measure_file_lists_the_counted_bus_addresses_in_order`, `micro_machine_measure_counts_from_its_start`), `tests/unit/test_cadr_step.c` (`cadr_step_h18_counts_by_the_executing_address_and_its_space`); `tests/integration/test_lm_micro.rb` (`test_boot_measure_*`; the images need the release disk) |
| `lm state-diff` | `tests/integration/test_lm_state_diff.rb` |
| `lm state IMAGE` summary and refusals, `lm dev state --rewrite`, refusal of a non-regular file | `tests/integration/test_lm_state.rb` |
| The cut harness (the library `lm dev cut` runs) | `tests/unit/test_state_core.c`; `make check-seeded` shows it catches a state left out of the image |
| `lm dev trace`: the lines it writes (needs the release disk in `LM_REF`) and its refusals; `lm dev cut`: a window from power-on and from an image (needs the release disk) and its refusals | `tests/integration/test_lm_micro.rb` (`test_trace_*`, `test_cut_*`) |
| `lm dev trace-compare` as a command: same, a changed field, a trace that ends first, malformed input, usage | `tests/integration/test_lm_trace_compare.rb` |
| `lm dev trace` against the reference's trace from power-on | `tests/integration/test_lm_trace_compare.rb` (reference; three boundaries) |
| `tools/micro-lockstep`: T0's record equals the reference's from power-on | `tests/integration/test_micro_lockstep.rb` (reference; the first steps), `make check-micro-lockstep` (the whole PROM, gate G1p) |
| The cold boot's screen against the reference's, and `lm boot`'s `vtime` against the reference log's | `tests/integration/test_boot_screen.rb` (reference) |
| A typed session replayed to the reference's screen | `tests/integration/test_replay_screen.rb` (reference) |
| The whole images at four checkpoints, `--save-state-at`, `lm state-diff` | `tests/integration/test_g2_images.rb`, `make check-g2` (reference) |
| The error-handler session's whole images at three checkpoints and its last screen | `tests/integration/test_s4_errors.rb`, `make check-s4-errors` (reference) |
| The collector session's whole images at four checkpoints across two flips and its last screen | `tests/integration/test_s4_gc.rb`, `make check-s4-gc` (reference) |
| The window-system session's whole images at four checkpoints, one on each screen it shows, and its last screen | `tests/integration/test_s4_windows.rb`, `make check-s4-windows` (reference) |
| The pointer session's whole images at three checkpoints, the cursor homed, moved and the right button double-clicked, and its last screen, with the System menu | `tests/integration/test_s4_pointer.rb`, `make check-s4-pointer` (reference) |
| The peer session's recording (the reference against `lm peer --chudp`: the date from the peer, `LOCAL-FILE` loaded, `FILE` formatted, a file written and read back) replayed in both machines: whole images at three checkpoints and the last screen | `tests/integration/test_s4_peer_lockstep.rb`, `make check-s4-peer-lockstep` (reference) |
| Mouse events' whole image (the I/O board's counters, switches and CSR) at a checkpoint after them | `tests/integration/test_mouse_lockstep.rb`, `make check-mouse-lockstep` (reference) |

