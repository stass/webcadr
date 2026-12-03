# Lockstep: trace, compare and replay

Describes the retired macroinstruction runtime; design.md references are to design.md at 52fa4de.

The lockstep differential (design.md 13.1) runs the T0 interpreter beside
the reference and finds the first macroinstruction at which they part. The
reference side is the `usim` fork's adapter (`docs/reference.md`, Trace
adapter): a trace of boundary records and digests, an event log, and state
images. This document defines the engine side: how `lm` loads a state
image, takes the same record at the same boundaries, and compares; the
three commands `lm run`, `lm trace` and `lm compare`; how a divergence is
narrowed to one instruction; and how a fixture (`docs/fixtures.md`) runs.

The reference is reached through its files only. `lm` never starts `usim`,
and nothing here reads the fork's code.

## 1. The construction

There is **one run loop and one boundary record**. A run starts from a
state image at boundary N (the image's `icount` is N - 1) and ends at a
boundary M > N:

```
load the image                      machine at boundary N
b = N
loop:
    take the record of boundary b   reads the machine, changes nothing
    hand it to the observer         none, the trace writer, or the comparer
    if b == M: end
    lm_run(vm, 1)                   instruction b; a stop ends the run
    b = b + 1
```

The record is the adapter's: `pc`, `inst`, `sp`, `tos`, `fp`, and the
digest folded over them (section 3). The three commands are this loop with
three observers. The interpreter has no trace hook and no option that a
trace or a comparison turns on: the loop is a caller of `lm_run` with a
budget of one, and taking a record only reads.

Three properties follow and need no further mechanism:

- **A traced run is the untraced run.** The observer cannot change the
  machine, so a run under `lm trace` or `lm compare` follows the path of
  `lm run`, as a `usim` run with a trace follows the one without.
- **Any boundary can be reached again.** A run is a function of its image
  (and, with events, its log), so the engine returns to a boundary by
  running again from the image. Narrowing a divergence (section 6) needs
  no engine snapshots and no reverse execution.
- **A fixture test is a comparison.** A fixture is a trace, the image at
  its first boundary and the image at its last, which are exactly the
  inputs of `lm compare` (section 7).

## 2. Loading an image

`lm_load` (`include/lm/load.h`) fills a freshly initialized core and an
`lm_t` from a version 2 state image, through the validating reader
(`include/lm/state_image.h`) and nothing else. It lives with the image
code in `src/image`, because
boot and host checkpoints load the same way (design.md 10.3). It does, in
order:

1. Read the image with a sink that accepts partial images. A rejected
   image loads nothing.
2. Configure the store for `configured_frames` and write each recorded
   frame. For a partial image every other frame is absent (below).
3. Declare the page hash table to the funnel (`lm_mem_set_page_table`)
   from the image's A-memory registers `A-V-PAGE-TABLE-AREA`,
   `A-PHT-INDEX-MASK` and `A-PHT-INDEX-LIMIT` and the wired size in the
   system communication area, the frames `docs/fixtures.md` section 3
   calls L; the table is located as the fixture builder locates it
   (`tools/lm/fixture_set.c`). Each register's pointer field is taken;
   the limit must be a whole number of entries and the wired size, in
   words, a whole number of pages. The table's frames need not all be
   present (section 2.1). The translation table starts empty.
4. Copy the AMEM words of the A-memory window and the compared words
   (state contract 1.2) into the machine's A-memory (`lm_t` `a_memory`), install the A-memory window's device on
   it (`include/lm/a_memory.h`; state contract 1), and copy the MACH
   fields into `lm_state_t`.
   Keep beside the machine what the image holds that no layer owns yet:
   its identity and its disk section. A comparison needs them (section
   5.3).
5. Set the facts `lm_t` holds that are not machine state
   (`include/lm/interp.h`): the regular and special PDLs' bounds, the
   constants origin, `NIL` and `T`. Provisional (open decision 1): they
   are taken from the image's A-memory words `A-QLPDLO`, `A-QLPDLH`,
   `A-QLBNDO`, `A-QLBNDH`, `A-V-CONSTANTS-AREA` (its pointer field),
   `A-V-NIL` and `A-V-TRUE` (`layout.json` `state_registers`,
   `LM_A_MEM_*`), which an oracle image holds as the microcode left them
   and an image the runtime writes holds as state contract 6.2 says. The
   paging partition is declared to the pager from `A-DISK-OFFSET` and
   `A-DISK-MAXIMUM` the same way (state contract 6.2).
   A zero constants origin, `NIL` or `T` leaves that fact unknown, and the
   interpreter stops `UNIMPLEMENTED` at the first instruction that needs
   it. The loaded machine must pass `lm_run`'s entry check, so regular
   PDL bounds that do not bracket `ap`, `ipmark` and `sp`, or a special
   PDL origin above `sb` + 1 (zero bounds included), refuse the image. `localp_known` is set when the image's
   `A-LOCALP` equals the local block the interpreter derives from the
   frame at `ap` (state contract D7): both are PDL-buffer indexes, so
   `A-LOCALP` less `M-AP` (M 21, the A-memory word of that number),
   modulo the buffer's 1024 words, must equal the frame's local block
   origin, read by `lm_mem_peek`; a frame that cannot be peeked leaves it
   unknown.

A load failure is the reader's error, the funnel's report or a register
out of range, reported as a `FAULT` stop, and leaves no machine to run.

### 2.1 What loading requires of the memory layer

**Absent frames.** A partial image's unrecorded frames are absent (state
contract 6.2): an engine that reaches one, by any access, stops with
`FAULT` naming the frame. The store owns this, and the loader needs three
things of it:

| Need | Interface |
|---|---|
| Start a store in which every frame is absent, and make a frame present with its contents | a partial variant of `lm_mem_init`, and a load call only `lm_load` uses |
| An access to an absent frame, read or write, stops | a status `LM_MEM_ABSENT` with the frame in the report; `lm_run` turns it into `LM_STOP_FAULT` |
| Ask whether a frame is present | a query, for the comparison (section 5.3) and the image writer |

The check sits in the one place every access already passes, the routine
that turns a physical address into a store word and checks its bound
(`include/lm/mem.h`, Single writer, and its read counterpart). Raw, typed,
code and physical accesses, a device handler's and the pager's then stop
there without each being taught about absence. Presence never changes
after the load: no operation makes a frame present or absent. So a machine
loaded from a partial image stays partial, and "partial" is not a flag
anyone keeps but the fact that some frame is absent.

Disk blocks follow the same rule in the disk layer (state contract 6.2),
which arrives with the devices (plan S3). A run of this document makes no
disk transfer (section 4).

**Resident pages.** A miss on a page the page hash table holds fills the
translation from its entry, and a wired page's from the wired size,
without disk traffic (design.md 8.2). A fixture window relies on it for
every page it uses, since the table starts empty. A miss on a page the
table does not hold needs the disk and is the pager's stop. A partial
image records only the table frames its window's lookups read (set P of
`docs/fixtures.md` section 3), so the table may lie partly in absent
frames: a lookup that reads a table word there stops like any other
access to an absent frame. The table must start at a whole entry, so no
entry spans two frames. An entry whose map status halts the microcode's
map reload (0, 1 or 7, `layout.json` `map_loads`) stops the access, the
peek included, with the funnel's halt status.

**A read that changes nothing.** `lm_mem_peek(va, &word)` reads the word
of a wired or resident page through the guest's table and leaves the
translation table, the page hash table, the meters and the funnel's report
as they were. A page that is not resident, an absent frame, a device page
or an address outside the paged space returns a status and no word. The
record (section 3), the divergence report (section 5.4) and the comparison
use it; nothing that executes guest code does.

### 2.2 Saving an image

`lm_save` (`include/lm/save.h`) is `lm_load`'s inverse: it writes a
machine as a complete image that `lm_load` reads back with the same MACH
fields, facts, A-memory, page hash table declaration and store, reading
the machine and changing nothing. What an image does not carry stays
behind (section 2): the disk layer and paging partition, the device
record and the band's name, so a run from a saved boot stops at its
first page-in, TV access or `%DISK-OP`.
It refuses a machine whose last unit stopped at the work or service
limit (instruction contract 3.2), whose state is for inspection only.
`lm boot --state` uses it (section 5.5).

* PMEM records every frame of the store that is not all zero; a store
  with an absent frame is not saved.
* DISK records the disk layer's overlay blocks in increasing order, its
  write generation and a zero overlay identifier: the recorded blocks
  are every block written since the base image.
* MACH is `lm_state_t`; flags bit 0 is set when `next_tick` is nonzero,
  which the reader allows only with deterministic time, and bit 1 is
  clear.
* AMEM is the machine's A-memory, which holds the window and compared
  words and zero elsewhere, with the registers of steps 3 and 5 written
  from what they describe: the declared page hash table, its origin a
  fixnum and its index mask and limit untyped; the PDL bounds, untyped; the constants origin as a fixnum, `NIL` and `T`,
  each zero while unknown; `M-AP`, `ap`'s offset from `A-QLPDLO` modulo
  the buffer's 1024 words, and `A-LOCALP`, `M-AP` plus the frame's local
  block origin while `localp_known`, else `M-AP` plus 0400, which no
  8-bit origin equals, so the loader reads it back as unknown (state
  contract D7). The loader uses only the difference of the two, so this
  choice of `M-AP` is unobservable to it; it gives the S0.7 export's
  `M-AP` 3 at the first instruction of a boot (`docs/boot-contract.md` section 9). Each tag is the CADR's
  in both S0.7 exports (`docs/state-contract.md` 6.2, loader words); the
  loader takes only the pointers of the page-table registers.

## 3. The boundary record and the digest

At a boundary the engine has finished the previous instruction and run
nothing of the next. The record's fields are computed from `lm_state_t`
and two peeks, and equal the adapter's definitions (`docs/reference.md`,
State and digest):

| Field | From the engine | Why it equals the adapter's |
|---|---|---|
| `count` | `icount` + 1 | The adapter numbers boundaries from 1; an image at boundary N has N - 1 instructions completed |
| `pc` | the low 26 bits of `4 * pointer(fef) + 2 * pc` | The byte address of state contract section 2, `LOCATION-COUNTER` minus 2. The adapter masks it to the location counter's 26 bits; the record is taken before the fetch checks `pc` against the FEF, so the mask keeps it defined for every state |
| `sp` | `sp` | Both are the virtual address of the top valid word of the regular PDL (state contract 3, 6.1 "converted") |
| `fp` | `ap` | `M-AP` converted the same way |
| `tos` | the word at virtual address `sp`, all 32 bits, by `lm_mem_peek` | The adapter reads the PDL buffer word at the pointer; the runtime's PDL is guest memory (state contract 4), where an export puts that word |
| `inst` | the halfword `pc` of the FEF: word `pointer(fef) + (pc >> 1)`, its high half when `pc` is odd, by `lm_mem_peek` | The adapter takes the halfword the microcode fetched for this dispatch |
| `upc` | 0 | The microinstruction address of the dispatch. No engine without the microcode has one; it is written as 0 and never compared |

The digest is FNV-1a 64-bit, offset basis `cbf29ce484222325`, prime
`100000001b3`, folded over the 16 bytes `pc`, `sp`, `tos`, `fp` of each
boundary in order, each as a 32-bit little-endian value. `inst` and `upc`
are not in it.

**The seed.** The digest after count n covers boundaries 1 to n, so a run
that starts at boundary N > 1 cannot compute it alone. FNV-1a's 64-bit
value is its entire running state, so a run can continue from the
reference's value after N - 1 boundaries: the `D` line whose count equals
the image's `icount`. `lm compare` finds that line in its trace. A run
from `icount` 0 starts from the offset basis. A run with no seed has no
digest: it writes and checks no `D` line, and says so, instead of
producing digests that look comparable and are not. `lm run` and
`lm trace` take no seed, so they have a digest only from `icount` 0.

**A word the record cannot read.** When either peek returns no word the
run ends with `FAULT`, naming the address and the peek's status. The
reference always has both words: `tos` in its buffer, `inst` already
fetched. The engine's boundary follows the fetch as the CADR's does:
`lm_run` reads the word holding the next instruction through the funnel
before it returns at a boundary, so a page that word misses is brought
in by the pager there, and a fetch that stops stops the run at that
boundary, the instruction before it counted, with the engine's report,
which the record's `FAULT` does not replace. That fetch checks no FEF
bound, as the CADR's checks none; the instruction's own fetch checks
them. A run's first boundary is the image's, which follows no fetch of
this run.

**Trace text.** `lm trace` writes the adapter's format: `I count upc pc
inst sp tos fp` (decimal count, the rest octal) and `D count digest`
(decimal, 16 lower-case hex digits). The first line is `# lm trace 2`; 2
is the record format's version, which the adapter's `# usim adapter trace
2` shares. The other header lines name the digest and the line formats and
hold no host path. The engine writes no `X` lines. Against an adapter
trace of the same boundaries and the same digest interval, the `I` and
`D` lines differ only in the `upc` column:

```sh
awk '/^[#X]/ { next } $1 == "I" { $3 = 0 } { print }' reference.txt >ref.txt
grep -v '^#' engine.txt | diff ref.txt -
```

## 4. Time and events

An image at a boundary is taken after that boundary's deliveries (design.md
10.3), so the engine's state at a boundary must also be the state after
its deliveries. The order
inside `lm_run` is: execute the instruction, count it, advance virtual
time by one microsecond when time is deterministic (`next_tick` is nonzero
exactly then, by the reader's rule), then deliver what is due at the new
boundary. A slice therefore always ends after a boundary's deliveries, and
the loop of section 1 sees each boundary as an export would show it.

Three things can be due at a boundary (design.md 11.1):

| Due | When |
|---|---|
| a 60 Hz tick | virtual time has reached `next_tick` |
| the interval timer | `timer_due` is nonzero and virtual time has reached it |
| an input from the log | the next undelivered event's count is at most `icount` |

**A due event with no device to take it stops the run** `UNIMPLEMENTED`,
naming what was due and the boundary. Nothing is skipped and no time
field is adjusted. A run with no device model therefore completes exactly
when nothing becomes due, which is the case for the runs the reference
made without events: fixtures, and windows whose trace holds no `X` line
(`docs/fixtures.md` section 2).

**`--replay LOG`.** All three commands accept an event log
(`docs/reference.md`, Deterministic mode). The log is parsed and checked
whole before the run starts (section 9), the image must be deterministic,
and reading starts at the image's `events_delivered`: the events before
that position must have counts at most `icount`, or the log does not
belong to the image and the run is refused. Provisional: the position's
unit is the adapter's count of delivered events, and whether a `type` line
counts once or per key is fixed by the event package (plan S3.4) against a
recorded log; until then a log is accepted only for an image whose
`events_delivered` is 0.

**Where delivery plugs in.** The event layer has two parts:

- an *event source*: a reader that yields the log's events in order
  (count, kind, payload), which `lm_t` points to, null for a run with no
  log;
- the *delivery step* inside `lm_run`, described above, which finds what
  is due.

A device model (plan S3.4) takes over the delivery of its kind from the
`UNIMPLEMENTED` stop. The commands, the loop and the record are the same
with and without devices.

## 5. The commands

```
lm boot    DISK [--state OUT] [--compare REF]
lm run     [--replay LOG] [--disk DISK] [--dump FILE] IMAGE M
lm trace   [--replay LOG] [--disk DISK] [--full] IMAGE M
lm compare [--replay LOG] TRACE IMAGE [CHECKPOINT...]
```

`IMAGE` is a deterministic version 2 state image, whole or partial, such
as the one `lm boot` writes (section 5.5). `--disk DISK` attaches the
image's disk over the base image `DISK` (`lm_load_disk`,
`include/lm/load.h`): `DISK` must be the base IDNT names (its SHA-256 and
those of the band and microload), the image's DISK section is applied
over it, and an image naming a persistent overlay is refused; `DISK` is
only read, and the run's writes stay in memory. Without it no disk is
attached, and a page-in or `%DISK-OP` stops. `M` is a decimal boundary
above the image's. Exit status is 0 for a run that
reached M (and, for `lm compare`, agreed everywhere), 1 for an engine
result (a stop before M, or a divergence), 2 for input the command
refuses (section 8).

### 5.1 `lm run`

Runs from the image to boundary M with no observer but the digest. It
prints the boundary reached, the stop report when the run stopped early
(`lm_stop_t`: reason, what, the instruction and its catalog row, the
address, the funnel's report), and the `D` line for the last boundary
when the run has a digest.

### 5.2 `lm trace`

The same run, writing the trace to standard output: a `D` line whenever
the count is a multiple of 1000000, the adapter's default interval, and
one after the last record, as the adapter writes at exit, both only when
the run has a digest; with `--full`, an
`I` record for every boundary N to M. A stop before M ends the trace at
the last boundary reached, with its `D` line, and the report goes to
standard error. A trace holds guest words; like the reference's traces it
is run data and stays outside the repository.

### 5.3 `lm compare`

`TRACE` is the reference's trace or a fixture's `trace.txt`; `IMAGE` is
the reference's state at the boundary the comparison starts from; each
`CHECKPOINT` is a reference image at a later boundary. Every image must
carry the same IDNT, byte for byte.

The trace is read as a stream. Lines whose count is below the image's
boundary N are skipped, except the `D` line at N - 1, which is the seed.
M is the count of the trace's last line. From N on, each line is checked
when the engine reaches its count:

| Line | Check |
|---|---|
| `I b ...` | `pc`, `inst`, `sp`, `tos`, `fp` equal the engine's record of boundary b |
| `D c h` | h equals the engine's digest after boundary c. Without a seed the line is skipped and counted as unchecked |
| `X c kind` | none with `--replay`. Without it, an `X` line with a checked line before it and another after it refuses the comparison: the reference took an input the engine is not given. This is the clean-window rule of `docs/fixtures.md` section 2 |

A checkpoint is compared when the engine stands at its boundary, after
the record: **the full state**, the engine's against the image's, bit for
bit, less the exclusions of the state contract (section 5) and nothing
else. In order: every field of contract 6.1, from MACH or, for
`catch_count` and `catch_action`, from AMEM; the paging partition the
pager holds, against `A-DISK-OFFSET` and `A-DISK-MAXIMUM` as `lm_save`
writes them (contract 6.2: 0 and 0 when none is declared); the
Lisp-visible and device-model A-memory words (contract 1.2); every frame the image
records, word by word, and for a whole image every other frame against
zero; the disk write generation and the blocks it records; and, when
the image holds a device record (DEVS), every field of it, as state
contract 6.3 says. The A-memory
words are the machine's, which the A-memory window's device reads and
writes; the disk is the one `lm_load` kept (section 2) until a layer owns
it (the disk with the devices). The engine cannot change what no layer
owns, since an instruction that would stops, so a difference there means
the reference changed it during the run. The A-memory words outside the
window set are such words: the window refuses them (state contract D4).

A partial checkpoint covers the frames it records, which is all of memory
for an engine loaded from a partial image with the same frames, since
that engine stops at any other (`docs/fixtures.md` section 1); the
comparison refuses a checkpoint whose present frames differ from the
engine's.

A comparison that reaches M with no `I` or `D` line checked above N and
no checkpoint compared has shown nothing, and is refused rather than
passed: a trace of `D` lines read without its seed is the usual case.

Each exclusion is one predicate, named X1 to X8 as in the contract, that
decides from the reference image whether a location is excluded. The
words that select the excluded locations (`sp` for X8, the page hash
table's dummy entries for X6, the table's place in A-memory and the wired
size for both) are themselves compared and never excluded, so an engine
that disagrees about what is excluded fails on those words. The
predicates read the table at the place the engine declared from its
entry, so a checkpoint cannot point them at a frame they would then
hide. A predicate is
asked only about a location that differs, and the summary counts the
differences each exclusion absorbed, which for X4 is the evidence the
contract's open decision D2 waits for. A difference no predicate claims is a
divergence. There is no tolerance and no option that widens an exclusion.

Provisional: X4 and the second half of X8 concern stack groups that are
not running, and the comparison finds them through the stack-group layout
that stack-group switching brings into the core (plan S3.7). Until then
those two predicates claim nothing, so a difference there is reported
rather than absorbed. A window with no switch never asks them: the
reference did not write those words, and an engine started from the
reference's image has no instruction that does.

The comparison continues past a full-state divergence only to count: it
reports the first 16 differing locations in the order above, with both
values in octal, and the total.

### 5.4 The divergence report

`lm compare` stops at the first line that fails and prints:

- the failing line, and each field that differs with the reference's and
  the engine's value in octal;
- the bracket (g, b]: b is the failing line's count, g the count of the
  last line that agreed (for a failing `D` line, the last agreeing `D`
  line or the seed);
- when b = g + 1, the located instruction: the one dispatched at boundary
  g, from the engine's record there, with its `pc`, its FEF and
  FEF-relative pc, `inst`, disassembly (branch targets FEF-relative, as
  in the stop report) and catalog row. It is the first instruction after which a record
  differs; section 6 tells a wrong instruction from one handed wrong
  state;
- the engine's state at b: the `lm_state_t` fields and the current
  frame's words from `ap` to `sp` (at most 64), read by peek;
- the reference's state at b: its record, which is all a trace holds, and
  the windows-file line `g b NAME` (`docs/reference.md`, Fixture
  windows; from 1 when g is 0) that makes the reference write full
  records over the bracket and its whole state at both ends, the entry
  image being the state at the last boundary that agreed.

A failing first record (b = N) is not a divergence: the image does not
belong to the trace, and the command refuses with status 2.

A second mode that compares two trace files was weighed and left out.
Two traces from one producer compare with `cmp`; an engine trace against
a reference trace is this command, since the engine's trace is a function
of the image, and only this command can show the machine's state at the
difference.

### 5.5 `lm boot`

Boots `DISK`, a raw disk image, with `lm_boot` (`docs/boot-contract.md`)
and deterministic time, and prints the image's size, the band and
microload booted, the boundary the machine stands at and its `fef` and
`pc`. When the boot stops it prints `boot stopped` and the stop report
of section 5.1 instead, with status 1. The disk is read only: the boot's
writes go to an overlay in memory, sized for block 1 and one write per
block of the current band.

With `--state OUT` it writes the booted machine to `OUT` as a complete
version 2 state image (section 2.2), readable by its owner only and
replacing `OUT` only when whole, which `lm run`, `lm trace` and
`lm compare` load; without a paging partition a run from it stops at
its first page-in (section 2.2). Its DISK section records every block the
boot wrote, its IDNT the SHA-256 digests of the image and of the band
and microload partitions in it. A disk refused as the other disk
commands refuse one (not a regular file, not whole blocks, larger than
the largest pack) and a failed write are status 2; a disk `lm_boot`
refuses is reported as its stop, with status 1. The image holds guest words; like a trace it
is run data and stays outside the repository.

With `--compare REF` it compares the booted machine with `REF`, a
reference state image of the same disk at the same boundary (a `usim`
export at boundary 1), under `docs/boot-contract.md` section 8. It is
section 5.3's checkpoint comparison with the booted machine as the
engine and the image `--state` would write as its entry: every MACH
field; every A-memory word, those outside the compared set absorbed by
X5 and the X2 words by X2, except the page hash table's registers
(`A-V-PAGE-TABLE-AREA`, `A-PHT-INDEX-MASK`, `A-PHT-INDEX-LIMIT`), which
are compared whole as section 5.3's selector words, so the image `lm_save`
writes carries the CADR's tags for them (`docs/state-contract.md` 6.2,
loader words), and the paging partition's (`A-DISK-OFFSET`,
`A-DISK-MAXIMUM`), compared as section 5.3 says; every word of every frame, the X3 words of
frame 1 absorbed, the free frames (a dummy entry of the reference's page
hash table holds them; at boundary 1 every frame from the findcore scan
pointer on) by X6, and regular-PDL words above `sp` by X8; and the disk
section, its write generation, overlay identifier, recorded block
numbers and contents. It prints `compare REF: agrees` or
`compare REF: differs in N locations; the first K:` and the first 16
differences in section 5.3's form (where, the reference's value, then
the boot's as the engine's), then what each exclusion absorbed. Status
is 0 when they agree and 1 when they differ. A reference the state
image reader refuses, one whose IDNT differs from the boot's (another
disk, band or microload) or that stands at another boundary, and one
with other configured memory are status 2. `REF` is read whole before
the boot and before `OUT` is written, so with both options the
comparison is with `REF` as it was, even when `OUT` names the same file.

## 6. Narrowing a divergence

A comparison point is a place where the reference says something the
engine can be checked against. There are three kinds, of increasing
strength and cost:

| Point | Says | The reference writes it |
|---|---|---|
| `D` line | the four digest fields of every boundary so far agree | every `trace_interval` |
| `I` record | the four fields and the instruction at this boundary | in a window, or for the leading `trace_full` |
| checkpoint image | the whole state at this boundary | at a window's two ends, or at `export_at` |

A divergence always lies between the last point that agreed and the first
that did not. **Narrowing is asking the reference for denser or stronger
points inside that bracket and comparing again**; it ends when the
bracket is one instruction. The engine side is always the same command
from the same image; the reference side is a new run with a windows file,
which `usim` makes from the boot since it cannot load an image.

| Found | Next reference run | Ends when |
|---|---|---|
| A `D` line fails: bracket (g, b] of one interval | one window `g b`, which gives an `I` record per boundary | the first failing record b' names instruction b' - 1 |
| Records agree but a checkpoint fails: the state differs outside the four fields | up to 256 windows spread over the bracket; each window's two images are checkpoints | adjacent boundaries are checkpoints, the first failing one names the instruction before it |
| A record fails at b' | none needed to locate it. To tell an instruction that is wrong from one that was handed wrong state, compare the window's trace from the window's own entry image | the engine fails at b' again (the instruction is wrong on correct input) or agrees (the state at the entry already differed: compare it as a checkpoint) |

One reference run narrows a bracket at least 256-fold by checkpoints, so a boot of
3.45 * 10^8 instructions (`docs/fixtures.md` section 11) reaches adjacent
boundaries in four runs. A window that ends the search and is clean is
the input of `lm fixture`, so a located divergence becomes a committed
regression fixture with no further work.

The steps are run by hand; open decision 2 is whether a script sequences
them.

## 7. Running a fixture

A fixture directory holds `entry.lmstate`, `trace.txt` and `exit.lmstate`
(`docs/fixtures.md` section 1). Its test is

```sh
lm compare DIR/trace.txt DIR/entry.lmstate DIR/exit.lmstate
```

and passes on status 0. This is the harness function of `docs/fixtures.md`
section 8, step for step: the entry image is loaded into a fresh core;
each record N to M - 1 is compared and one instruction run; any stop
fails with its report, so an absent frame is named and an unimplemented
operation names its row; record M is compared; and the exit image is the
one checkpoint, whose `icount` field holds the instruction count M - 1.

The fixture test (`tests/integration`, Ruby) runs that command for every
directory under `tests/fixtures/100`, and checks beforehand what belongs
to a fixture and not to a comparison: that both images are partial and
that the directory matches its `run.json` entry. It fails a fixture that
stops on an absent frame, whatever its pinned outcome: the builder records
every frame the engine reads (`docs/fixtures.md` section 3, set E), so
such a stop usually means the engine reads more than when the fixture was
built, and the fixture is rebuilt. A stop that survives the rebuild is an
engine bug. The unit tests call the
same C function on synthetic fixtures (section 10).

## 8. Stops, refusals and results

| Status | Case | Printed |
|---|---|---|
| 0 | The run reached M; every checked line and checkpoint agreed | A summary: boundaries run, lines checked by kind, whether digests were checked, differences absorbed per exclusion |
| 1 | The engine stopped before M (`HALT`, `UNIMPLEMENTED`, `FAULT`) | The boundary and the stop report (section 5.1) |
| 1 | A line or a checkpoint failed | The divergence report (section 5.4), or the differing locations (section 5.3) |
| 2 | An image the reader rejects, or one that is not deterministic | The reader's error |
| 2 | Images with different IDNT; a checkpoint at or below N, above M, or two at one boundary; a checkpoint whose present frames differ from the engine's | Which image and why |
| 2 | A malformed trace or log (section 9); a trace whose last line is not above N; a first record that does not match the image; an `X` line between checked lines without `--replay`; a log that does not belong to the image | The file, the line number and the rule |
| 2 | A comparison with nothing checked (section 5.3) | The counts of lines skipped |
| 2 | M not above the image's boundary; a file that cannot be read | The argument |

A refusal is decided before the engine runs wherever the input allows
(images, arguments, the log), and otherwise at the line that shows it.
`BUDGET` is the only stop the loop continues from, and `IDLE` cannot
occur without events.

## 9. Limits and untrusted input

Images, traces and logs are untrusted to these commands, though the
project produced them.

- Images go through the validating reader only, with its limits
  (`LM_STATE_IMAGE_MAX_BYTES`). At most 512 checkpoints are accepted, the
  two ends of a run's 256 windows; they are read one at a time, when the
  engine reaches each.
- A trace is parsed as a stream in constant memory. A line is at most 128
  bytes and ends in LF. The first line is `# usim adapter trace 2` or
  `# lm trace 2`; other `#` lines are skipped. Only `D`, `I` and `X`
  lines with exactly their fields are accepted: counts decimal within 64
  bits, without sign or leading zero; octal fields within 32 bits, and
  `pc` within 26, `sp` and `fp` within 24, `inst` within 16; a digest of
  exactly 16 lower-case hex digits; an `X` kind from the six of
  `docs/reference.md`. Counts never decrease, and `I` counts increase.
- An event log is read whole before the run: at most 64 MB and 4096 bytes
  per line, the header line as `docs/reference.md` gives it or none, the
  four line kinds only, counts decimal and not decreasing, key codes
  within 24 bits and packet words within 16. Provisional: the bounds on
  one packet's words and the set of key names come from the event package
  (plan S3.4); here every `key NAME` and `type` line is accepted in form
  and stops the run when due, like any event.
- Paths come from the command line only, never from a trace, a log or an
  image. Output goes to standard output and standard error; the commands
  create no file, so a redirected trace gets the mode the caller's shell
  gives it. A message about a malformed line gives the file, the line
  number and the rule, never the line's bytes.
- The run is as long as M or the trace asks. There is no other budget:
  these are development commands, and the committed inputs are bounded by
  the fixture limits (1000 instructions, 64 frames).
- A report prints guest words (the stack, differing memory). For a run
  made from the public disk and a hand-written script that is public
  data; for a recorded session it is as private as the record.

## 10. Tests

The tests use a synthetic fixture the test writes: a few frames, a small
page hash table, a FEF of a few instructions, and a hand-written trace.
It needs no System 100 bytes. Each passing case has a seeded failure that
shows the check ran.

| Passing case | Seeded failure |
|---|---|
| The synthetic fixture compares equal; the summary reports M - N instructions and one checkpoint | **The gate case.** One word of the entry image that instruction j pushes is changed (the image rewritten with a valid digest): the engine itself computes a different `tos`, and the comparison names boundary j + 1, the field, and instruction j as located |
| Each record field is compared | One of `pc`, `inst`, `sp`, `tos`, `fp` changed in record k of the trace: fails at k naming that field; `upc` changed: still passes |
| A trace with `D` lines and the seed line agrees | One `D` line's digest changed: fails with the bracket from the last agreeing `D` line; the seed line removed: passes on its records with the `D` lines counted as unchecked; the same trace cut down to its `D` lines and read without the seed: refused, nothing checked |
| Narrowing in two steps: the `D`-line trace of a run with the gate case's seeded word fails with a bracket and prints the windows line; the full-record trace of that bracket then locates instruction j | The full-record trace with the unseeded entry image: agrees through the bracket |
| `lm trace --full` of the entry image equals the fixture's trace from the first record on, but for `upc` | The same with the seeded entry word: the two differ from record j + 1 |
| The digest of a hand-computed two-boundary run equals the FNV-1a value worked out in the test | One byte of one field changed: the digest differs |
| The exit checkpoint agrees | One word changed in an exit frame, one MACH field, one Lisp-visible A-memory word: each fails naming the location and both values |
| A difference seeded in each excluded place passes and is counted under its name: X1's bit, an X2 meter, an X3 word, an X5 word, a free frame (X6), a word above `sp` (X8) | The same difference moved one bit, word or frame outside the exclusion fails |
| A word changed in a frame the window writes but never reads back: records agree, the checkpoint names the word | (this is the seeded case of the checkpoint; its passing twin is the first row) |
| A partial fixture runs | One frame the window uses left out of both images: `FAULT` naming the frame, status 1, where a zero read would have passed |
| A run with no event due completes | The entry image's `vtime` set one microsecond before its `next_tick`: stops `UNIMPLEMENTED` at the tick, naming the missing device record (device contract 8); a log with an event inside the window: stops naming it; a trace with an `X` line: refused |
| Each row of section 8's refusals accepts a correct input | One input per row seeded with its fault (differing IDNT, a checkpoint above M, a 129-byte line, a decreasing count, a 17-digit digest, a first record that does not match) is refused with that row's message and status 2 |
| `lm_mem_peek` reads a wired word and a resident word, and returns a status and no word for a page the table lacks, an absent frame and a device page, leaving the page hash table words and the funnel's report as they were | An ordinary read of the same missing page sets the report; a word changed in the frame changes what the peek returns |

The trace and log parsers get a libFuzzer target each; the state image
target already covers the images. Committed fixtures run through
`lm compare` as section 7 says.

## 11. Provisional

| Value | Closed by | Until then |
|---|---|---|
| The facts of `lm_t` come from the image's A-memory words (section 2) | For a boot, `docs/boot-contract.md` section 7 gives them, from guest memory and the microload | A zero word leaves the fact unknown and the first use stops |
| A boundary follows the fetch of the instruction about to run, as on the CADR, where `inst` is the fetched halfword: `lm_run` reads its word through the funnel before it returns at the boundary (section 3), so the engine's image there, like the reference's, holds whatever that fetch changed: a page hash table word when the fetch is the first reference to its page, and with a pager the page itself and two clock reads | A window whose last boundary's instruction is the first reference to its page, compared at exit | A difference there is a reported divergence on that table word, and the fixture is set aside, not loosened (`docs/fixtures.md` section 8) |
| The fetch follows the boundary's deliveries (section 4), and a delivery that stops the run skips it. With deterministic time a page-in's clock reads can make a tick due, which this order delivers one boundary later than a fetch-first order would | A window in which the fetch's page-in makes the 60 Hz tick due, compared boundary by boundary | The order stands, and a tick one boundary off is a reported divergence; a stopped delivery's boundary follows no fetch, as a run's first boundary does (section 3) |
| The unit of `events_delivered` as a log position (section 4) | A recorded log and its export, in plan S3.4 | A log is accepted only with `events_delivered` 0 |
| The predicates for X4 and for X8's stack groups that are not running (section 5.3) | The stack-group layout in the core (plan S3.7) | They claim nothing; a difference there is reported |

## 12. Open decisions

1. **Where `lm_t`'s facts come from before the boot contract exists.**
   Recommended: the image's A-memory words, as section 2 says. It reads
   A-memory words the state contract does not compare (the loader words
   of its section 6.2: the facts, `A-LOCALP`, and `M-AP`, read only to
   locate `A-LOCALP`), which an oracle image holds as the microcode
   left them and an image the runtime writes holds as state contract 6.2
   specifies, and stops precisely when they are missing. The alternative, a
   file of facts beside each fixture, adds a format and a way for it to
   disagree with the image.
2. **A script for narrowing.** Section 6 is three commands and a windows
   file per round. Recommended: run it by hand until the boot work (plan
   S3) meets its first long-run divergence, then write `tools/lockstep`
   in Ruby beside `tools/fixture-run`, sequencing exactly those steps.
3. **Engine checkpoints.** The engine could write its own image at M and
   later runs start there. Recommended: no. Returning to a boundary by
   running again costs engine time only, and an engine image is one more
   thing a comparison would have to trust. Revisit if a measured T0 run
   to the Listener makes narrowing slow.
4. **The `upc` column.** Recommended: write 0 and never compare it. The
   three addresses the adapter writes name the microcode's loop (main,
   debug, single step), which no engine state selects in a way the
   contract defines; reproducing them would be a guess.
