# Fixtures

Describes the retired macroinstruction runtime; design.md references are to design.md at 52fa4de.

A fixture is a short stretch of the reference's run, cut out so that an
engine can replay it alone: the machine state before one macroinstruction
boundary, the boundary records up to a later one, and the state there. The
T0 interpreter (design.md section 6) is tested against fixtures from plan
S2.3 on; design.md 13.2 names them. This document defines the files, the
changes the `usim` fork needs to produce their inputs, the two tools that
select and build them, and how a test runs one.

## 1. The construction

A fixture is **a copy of what the oracle wrote, restricted to a set of
frames**. For a window of boundaries N to M of one deterministic run it
holds three files:

| File | Content |
|---|---|
| `entry.lmstate` | the oracle's state image at boundary N, restricted to a frame set F |
| `trace.txt` | the oracle's `I` records for boundaries N through M (docs/reference.md, Trace file) |
| `exit.lmstate` | the oracle's state image at boundary M, restricted to the same F |

The builder computes no expected value. It chooses F, drops the frames and
disk blocks outside it, and sets the image's *partial* flag. The flag is
the state contract's (section 6.2): a frame the image does not record is
absent, not zero, and an engine that reaches one stops with `FAULT` naming
the frame. Three properties follow from that and need no further
mechanism:

- **F need not be proven complete.** A frame missing from F cannot make a
  test pass or fail quietly; it stops the run and names itself. So F is
  chosen by a simple rule (section 3), and an error in the rule shows up as
  a named frame on the first run.
- **The exit comparison is whole.** An engine cannot change a frame outside
  F without stopping, so comparing the frames of F at M compares all of
  memory.
- **"Reachable" is what the reference touched.** Plan S2.2 speaks of a FEF
  and its reachable literals. Following a FEF's pointers statically has no
  natural end (a symbol leads to its value, property list and package), and
  still misses what the function reaches through its arguments. The set of
  frames the microcode touched while it ran the window is the exact answer
  for this execution, and the fork can record it at the one place every
  memory access passes.

A window is any interval that is *clean* (section 2). The fork and the
builder know nothing about its shape; the selector (section 5) offers two:

- **body**: N is the first boundary of an activation and M its last, where
  the returning instruction is about to be dispatched. The frame pointer is
  the same at every boundary. Nothing is called into and nothing returns,
  so the stages before S2.7 can run it to the end and compare full state.
- **call**: N is the caller's boundary whose instruction activates the
  callee, and M the first boundary back at the caller's frame pointer. It
  holds activation, entry binding, the body, any nested calls, and the
  return with its result delivery (S2.7, S2.8). When the callee's value
  is the last argument of a call the caller opened before it (`D-LAST`),
  its return activates that call, and the window holds both calls.

## 2. Clean windows

An engine replaying a fixture has no disk, no devices and no clock. A
window is clean when the reference needed none of them either:

| Excluded | Why |
|---|---|
| a disk block read or written | a partial image carries no disk blocks; a page fault that brings a page in is a disk read |
| a bus access outside main memory (X-bus I/O, Unibus) | device state is not in the image (S0.7, What remains) |
| a 60 Hz tick, an interval-timer interrupt or an input delivered at boundaries N+1 to M | the entry state does not hold them; delivery at N precedes the entry export and is part of it |
| an interrupt request pending at any boundary N to M-1 | the microcode would service it inside the window |

The fork writes each of these into the trace as it happens (section 4,
`X` lines), so cleanliness is a property of the text: **a window is clean
when the trace from line `I N` to line `I M` holds the M - N + 1 `I` lines
in order and no `X` line.** Digest (`D`) lines there are skipped. The
selector applies that rule to choose, and the builder applies it again to
refuse.

With no delivery, no device access and no pending request, nothing inside
the window can raise an interrupt, since in deterministic mode every
external cause arrives at a boundary (`adapter-events.c`,
`adapter_events_at_boundary`). Provisional: that these four line kinds
catch every asynchronous effect is unproven until S2.3 replays the first
fixtures. A fixture that an engine cannot reproduce for a reason outside
the instruction set is dropped and another window chosen; candidates are
plentiful (the S0.11 run executes 4.6 million `CALL` and `CALL0`
instructions).

Faults that stay in memory are not excluded: a hardware-map reload, a PDL
buffer refill and a first write to a page change only memory and A-memory,
and the touch log holds their frames. How the page-table words they change
compare is the state contract's rule (section 4).

## 3. The frame set

F is the union of five sets, all found in the exports and the fork's touch
report, the last by running the engine over the window:

| Set | Frames |
|---|---|
| T | those the reference read or wrote between boundaries N and M (the touch report), and those holding instruction N: the entry image's halfword at pc (word `pointer(fef) + pc / 2` of the function) and, when that halfword makes the instruction two halfwords long, the next one, each page's frame found in the entry image as an engine finds it (below). The reference fetched instruction N before boundary N, where the touch report starts (section 4), so the report holds its frame only when a later fetch reads the same page; an engine reads it at boundary N. A page of the instruction the image gives no frame is refused. T also holds the frames of the words an engine reads to open the running function's FEF at boundary N, when the `fef` register is a FEF pointer (its header words, its last word and its ADL), which the reference need not read at a boundary inside the function. The builder finds them by running the engine's FEF reader, `lm_fef_open` (`include/lm/fef.h`), over the entry image with a word reader that records each word's frame, so the set follows the reader; a FEF the reader rejects contributes the words read up to the rejection. A word of the FEF on a page the image gives no frame is refused |
| S | those of the stack pages the window uses: every page from the lowest frame pointer (`fp`) up to the highest `sp` among records N to M. The microcode keeps these words in the buffer, so it need not touch their frames; the export writes the live ones into their frames, found as an engine finds them (below; design.md 10.3) |
| P | for every virtual page above the wired size that the entry or exit image's page hash table maps to a frame of T or S: the frames holding the table words a lookup of that page reads in each image's table, from the hash's first slot to where the lookup ends (`layout.json` `page_hash_table` `end`): the page's entry, or the first invalid entry, the hole, when that image lacks the page. A table in which the lookup reaches neither is refused, since an engine stops there with `FAULT`. An engine starts with an empty translation table (design.md 4.3) and looks up each page on first reference, where the microcode mostly hit its hardware map |
| L | those an engine reads while loading an image: the system communication area, for the wired size (`layout.json` `system_communication`) |
| E | those the engine reads or writes running the window: the builder loads the entry fixture image holding T, S, P, L and E so far, exactly as `lm compare` loads it (`lm_load`), and runs it with `lm_run` for M - N instructions. A load or run that stops on a frame the image lacks (`LM_MEM_ABSENT`, which names the frame) adds that frame, and the window is loaded and run again from the start; the run is deterministic and each round adds a frame, so the rounds end within the frame cap. The pass ends when the run reaches boundary M or stops for another reason: an operation the engine does not implement yet, or a trap. E then holds what the engine read up to that stop, which is what `lm compare` reads before it stops at the same place, but for its record of each boundary: `lm compare` also peeks the word at sp and the instruction at pc there (docs/lockstep.md 3), which lie in S and in pages the run fetches from. A load the engine refuses for another reason is refused |

An engine finds a page's frame by one rule (`include/lm/wired.h`): a page
below the image's wired size (`%SYS-COM-WIRED-SIZE`, read from L) is the
frame of its own number and is never looked up, and any other page is
looked up in the image's page hash table. The builder applies the same
rule wherever it needs a page's frame.

The builder finds a page's entry twice: by scanning the table for the
entries that name frames of T and S, and by probing from the page's hash
with the core's own hash and search (`layout.json` `page_hash_table`). It
refuses the window when the probe does not arrive at the scanned entry, so
every build checks the hash against real tables. The hash is `derived` in
the profile until E15 confirms it; S0.7 found the stack page's entry by
the same rule in two exports.

The table's place and size are in three A-memory registers,
`A-V-PAGE-TABLE-AREA`, `A-PHT-INDEX-MASK` and `A-PHT-INDEX-LIMIT`, which
the image carries in AMEM. Their A-memory addresses come from
`sys/ubin/ucadr.sym` (`layout.json` `page_hash_table` `registers`), and
the builder and the engine's pager read them as the generated constants
`LM_A_MEM_V_PAGE_TABLE_AREA`, `LM_A_MEM_PHT_INDEX_MASK` and
`LM_A_MEM_PHT_INDEX_LIMIT` (`include/lm/address_layout.h`).

Whole-table inclusion was weighed and rejected: the table is 128 pages
(`cold_load_pages`; E15 confirms the running size), 132 KB per image
against a few kilobytes of probe paths, and the lookup is code the engine
needs anyway.

T, S, P and L hold what the reference touched and what an engine needs
to start; E holds whatever else the engine reads, so a frame the engine
reads and the reference never touched (a FEF a CALL opens, a table word of
a map-bit lookup) is in F by construction, with no rule per class of frame
and no per-fixture list. The engine's reads change as handlers land: a
window that stopped early reads more once the operation it stopped at is
implemented, so its fixture is rebuilt (`tools/fixture-run --rebuild`)
when `lm compare` stops on an absent frame. A frame of E holds each
export's contents; one the reference did not touch holds the same words in
both, so a write the engine makes there and the reference did not is
reported as a divergence.

A stack page of S that the table gives no frame is a page the engine would
fault on, so the builder refuses the window. A frame of F that is all zero
in an export is recorded as zeros, which the partial flag permits.

## 4. The fork's part

The adapter of docs/reference.md gives full `I` records for a run's
leading `trace_full` boundaries (`adapter.c`, `adapter_boundary`) and one
state image per run, at `export_at` (`adapter-export.c`,
`adapter_export_write`). A whole export is 22.7 to 23.6 MB, of which the
21340 disk blocks written before the first macroinstruction are 22 MB
(S0.7). Windows need three more things from it, listed below as one fork
package. The fork is oracle code and the package is specification-role
work: it uses the microcode's symbols and registers.

Main memory is reached at physical addresses through one file. The CPU's
accesses and the disk controller's command-list reads go through
`main_memory_read` and `main_memory_write` (`bus-adaptor.c`,
`bus_adaptor_xbus_rw`; `disk-controller.c`); disk data transfers and the
export's own copy use `main_memory_read_page` and `main_memory_write_page`.
Stack words in the PDL buffer (`uexec.c`, `pdl[]`) never reach it.

Nothing below changes what the microcode can observe, so a run with
windows follows the same path as one without; the package's test compares
the two runs' digests, as S0.7 did for the export.

1. **Event lines.** Wherever full records are on, the trace also gets a
   line `X count kind`, written when the event happens, `count` being the
   boundaries dispatched so far. Kinds: `disk` (a block transfer,
   `disk-unit.c` `disk_unit_read` and `disk_unit_write`), `device` (an
   access `bus-adaptor.c` routes anywhere but main memory), `tick`, `timer`
   and `input` (the three deliveries of `adapter_events_at_boundary`, which
   run before the boundary's `I` record), and `pending` (written after a
   boundary's `I` record when an interrupt request is pending there:
   `ucode.c` `set_interrupt_status_reg` keeps the flag). The trace header's
   version line changes with the format.
2. **Windows.** `windows = FILE` in the `[adapter]` section names a text
   file of lines `N M NAME`, N < M, in increasing order and not
   overlapping (N above the previous M), at most 256 of them, NAME matching
   `[a-z0-9-]{1,40}` and used once. For each window the adapter writes full
   records and event lines for boundaries N through M whatever `trace_full`
   says, an entry image `NAME.entry.lmstate` at N, an exit image
   `NAME.exit.lmstate` at M, and a touch report `NAME.frames`. The images
   are in the state contract's version, so the builder converts nothing.
   Images and reports are created like the export: under a temporary name,
   readable by the owner only, renamed when complete. A malformed file
   stops usim at start; a window whose M the run never reaches is reported
   at exit like an unreached export. `export_at` keeps its meaning.
3. **Touch log.** One bit per frame, set in `main_memory_read` and
   `main_memory_write`. It is cleared at boundary N and written at
   boundary M, in both cases after the boundary's deliveries, so it holds
   what the microcode touched while it ran instructions N to M - 1. The
   report is text: a header naming N and M, then the frame numbers in
   increasing order. Disk data transfers are not marked; a window that
   has one is not clean.

The images are whole exports and stay outside the repository with the
trace, like all run data (docs/reference.md).

## 5. The selector

`tools/fixture-select` (Ruby, beside `tools/trace-histogram`, whose trace
reader and row classification it shares) reads a full-record trace as a
stream and prints a windows file of candidates. It is an
implementation-role tool: its inputs are the trace and the catalog.

It keeps a stack of open activations. A boundary whose frame pointer is
above the previous boundary's opens one and remembers the previous frame
pointer as its caller's, and the previous boundary as the one whose
instruction made the call. A boundary whose frame pointer falls is taken
by the first rule that fits:

- back at the caller frame pointer of an activation on the stack, it
  closes the highest such one and every one above it. A plain return
  closes the top one; a call whose value its caller returns (`D-RETURN`)
  returns through several frames at one boundary, and a throw to a frame
  on the stack leaves several at once. Only the lowest one closed gives
  windows, since the callers of the others never reach a boundary again;
- between the top activation's frame pointer and its caller's, it
  replaces the top activation with one opened there, with the same caller
  and the same calling boundary: a call whose value is the last argument
  of an open call (`D-LAST`) returns and activates that call, whose frame
  lies between, at one boundary. The returning activation gives no
  window;
- below every caller frame pointer on the stack, it empties the stack.

Nothing else is recognised: a stack-group switch is a rise or a fall by
its frame pointer like any other boundary. A closed activation with no
nested one gives a body window from its first boundary, and any closed
activation a call window from its calling boundary. A candidate is kept
when

- it is clean (section 2) and M - N is from 1 to 1000;
- every instruction it executes (the `inst` of records N to M - 1; record
  M's is not run) decodes to a catalog row in the *allowed* set, a file of
  row identifiers naming what the engine stage under test implements.

A window's *rows* are those of the instructions it executes. The selector
cannot know a window's frame count, which only the window pass gives, so
selection has two steps around the build. First, for each row of a
*required* set it keeps the four shortest candidates that hold the row and
overlap no window already kept, up to the run's 256; rows are taken in the
order of the required file, a tie goes to the lower N, and a row keeps at
most its 1024 shortest candidates in memory, so it can end with fewer than
four (the selector reports each such row). After the build, the
fixtures that built are chosen greedily: the one that adds the most
required rows not yet covered, the shorter on a tie, then the lower N,
until every required row is covered or none adds one. If fewer than
twenty are chosen (the floor of section 11), the choice continues with
the remaining fixtures that built holding the most distinct rows, the
shorter on a tie, then the lower N, until twenty are chosen or none
remains; a window adding no required row then still adds the most
instructions to compare.
The rest are deleted, and a required row left uncovered is reported. Both steps are
functions of their inputs, so the choice is reproducible.

A purpose-made session targets code rather than rows: given `--pc
FIRST-LAST` (octal virtual byte addresses), the selector keeps every
candidate whose instruction N lies in that range, in increasing N, but
for one overlapping a window kept before, and reports the required rows
as above. Candidates are taken in increasing N, the longer first on a
tie. The selector makes this choice as it reads the trace, over every
candidate: a candidate starting at N closes by record N + 1001 at the
latest (a body window of 1000 instructions, closed by the return after
its M), so once that record is read no later candidate can start at or
before N, and the candidates up to N are decided. A session that
calls the functions under test from one driver function names the
driver's code and gets a call window for each of its calls. The address
of the driver's FEF and its size are read from the session's own
Listener, which prints them after the run's windows; `tools/fixture-run
--pc` records the range in `run.json` (section 7), so repeating the
selection needs nothing past the run's `stop_at`.

Seven instruction forms were never executed in the S0.11 run (`ND1-UNUSED`,
`BIND-OBSOLETE?`, `BR-ILL-7`, three stack-closure forms of `QIND4`,
`UNUSED-AREFI`); no window can hold them, and synthetic cases cover them
(design.md 13.2).

## 6. The builder

`lm fixture ENTRY EXIT FRAMES TRACE DIR` (C, in `tools/lm`) builds one
fixture. It is in `lm` because design 10.3 gives `lm` the one validating
reader and the one writer of state images; the Ruby library only reads.
It reads exports, a touch report and a trace, and nothing from the release
sources.

It validates before it writes, and refuses with the first problem found:

| Check | Refusal |
|---|---|
| both images pass the reader, are deterministic and not partial | the reader's error, or which flag |
| IDNT is byte-identical in both; the disk write generation is equal | identity or disk differs |
| instructions completed are N - 1 and M - 1 for the report's N and M, and M - N is from 1 to 1000 | count mismatch or window length |
| the trace from `I N` to `I M` is those records in order with no `X` line between them (`D` lines are skipped), each line at most 128 bytes with every field in range | the `X` line's kind, the gap or the bad field |
| record N equals the entry image's pc, sp and frame pointer, and its `tos` the word at sp in the image; likewise record M and the exit image | the field that differs |
| every touch-report frame is below the configured frame count, strictly increasing | the frame |
| the page table registers describe a table inside memory; instruction N's pages, the words the running FEF's open reads and every stack page of S have a frame; each probe reaches its scanned entry, and every lookup of P ends at an entry or a hole, within the table's length | the register, page, FEF word or entry |
| the engine loads the entry image of T, S, P and L (section 3, E) | the engine's refusal |
| F has at most 64 frames | the count |

Then it writes each image with the fixed sections copied unchanged but for
the partial flag, PMEM holding exactly the frames of F, and DISK holding
the same identifier and write generation and no block records; the writer
checks its output with the reader. `trace.txt` is the adapter's header
lines and the `I` records N through M. The three files are written into a
new directory that is renamed into place when all are complete; a refused
or failed build leaves nothing.

`tools/fixture-run` (Ruby) drives a run: it starts `reference/run-usim.sh`
with the candidates' windows file, calls `lm fixture` for each window,
makes the final choice of section 5 among those that built, and writes the
run record. A candidate the builder refuses is reported with the refusal
and costs nothing else.

## 7. Files, provenance and size

```
tests/fixtures/README.md          licence and provenance notice
tests/fixtures/COPYING.AGPL-3.0   the licence text of the fixture data
tests/fixtures/100/RUN/run.json   the run record
tests/fixtures/100/RUN/events.txt the replayed event script
tests/fixtures/100/RUN/required.txt the required rows the choice covers
tests/fixtures/100/RUN/uncovered.txt required rows no window holds (optional)
tests/fixtures/100/RUN/NAME/      entry.lmstate, trace.txt, exit.lmstate
```

`tools/fixture-run --stop-at COUNT WINDOWS WORKDIR RUNDIR` reads
`events.txt` and `required.txt` from RUNDIR, runs the reference and the
builds in WORKDIR (outside the repository), and copies the chosen
fixtures and `run.json` into RUNDIR. With `--reuse` after COUNT,
WORKDIR is an earlier run's with the same windows and events, and the
choice is made again over its builds without running the reference.
With `--rebuild` in its place, WORKDIR is likewise an earlier run's, and
every window is built again from that run's exports before the choice,
so a change to the builder needs no new reference run. A run records in
WORKDIR's `producer.json` the fork commit and adapter configuration its
exports came from, and `run.json` takes them from there under either
option, so advancing `reference/usim.pin` cannot relabel earlier exports.
A WORKDIR without `producer.json` is refused unless `--current-pin`
follows the option; the tool then records the current pin and
configuration and says so. When the windows were selected by a pc range,
`--pc FIRST-LAST` after COUNT names it, and `run.json` records it as
`select_pc`. The tool refuses, before writing anything to RUNDIR, a
fixture it built whose instruction N lies outside that range, the
audit's rule.

`uncovered.txt` lists, with the reason in comments, the required rows
that the run executes but no clean window of it holds; another run
covers them (section 11). The audit does not require them of this run
and reports a listed row that a fixture does hold.

`100` is the profile; RUN names one reference run; NAME is the window's
name, which the selector forms from the shape and N (`body-265001234`).

**Provenance.** A fixture is a function of the disk, the fork, the usim
configuration, the event script and the window. `run.json` (written with
the repository's fixed JSON layout) records them in the manner of
`profiles/100/sources.lock`: the disk's artifact name there and the SHA-256
of the image booted, the fork commit, the memory size and adapter settings,
the SHA-256 of `events.txt`, the run's last `D` line, the licence of the
data, the pc range the windows were selected by (`select_pc`, octal
`FIRST-LAST`, only for a run selected by one), and each window's name, N
and M. It holds values and file names
relative to the run, never a host path. Every image repeats the disk and
band digests in IDNT and its boundary in MACH, and ends in its own SHA-256.
What a fixture covers is not recorded: it is decoded from the `inst` fields
of its trace when asked.

**Licence.** The images hold words of the System 100 world, and the
A-memory section words of its microcode's state: data under
AGPL-3.0-or-later, not project code. `tests/fixtures/README.md` says so,
names the release and its `sources.lock` entry, points at the licence
text `tests/fixtures/COPYING.AGPL-3.0` (pinned in `sources.lock` as
`agpl-3.0.txt`), and states that nothing
under `tests/fixtures` is linked into or shipped with the runtime.

**No private data.** A fixture run replays a committed script and takes no
live input (docs/reference.md: replay ignores it, time is virtual, the
local Chaosnet backend is not polled), so every byte is a function of the
public disk, the script and the fork. `events.txt` is written by hand; a
recording of a live session is never used.

**Size.** An image is about 4.7 KB of fixed sections (A-memory is 4.2 KB of
it) plus 1032 bytes per frame; a trace record is about 56 bytes (S0.11).
The limits of 64 frames and 1000 instructions bound a fixture at about
198 KB. The twenty fixtures of the S0.11 run take 25 to 87 KB each,
896 KB in all with the run files. The limits hold whatever a run
finds: the selector enforces the length and the builder the frame count.

## 8. Running a fixture

One harness function runs a fixture directory on an engine. It is
`lm compare` of the fixture's trace from its entry image, with the exit
image as the one checkpoint (`docs/lockstep.md` section 7):

1. Read `entry.lmstate` with the validating reader into a freshly
   initialized core. The image must be partial and deterministic, and
   `exit.lmstate` must carry the same IDNT.
2. For each boundary k from N to M - 1: compare the engine's pc, sp, top of
   stack and frame pointer with record k, and the instruction halfword at
   pc with its `inst`; then run one instruction. A stop other than `BUDGET`
   fails the fixture with the stop's report, so an absent frame is named
   and an unimplemented operation names its catalog row.
3. At M: compare the same fields with record M, the instruction count with
   M - 1, and then the full state with `exit.lmstate`: the registers,
   A-memory and every recorded frame, word for word, less the fields the
   state contract excludes by name. There is no tolerance.

A failure names the fixture, the boundary and the first field or word that
differs, with both values in octal.

Fixtures require four things of the state contract
(`docs/state-contract.md`), which owns the image format from version 2:

- **The partial flag.** MACH flag bit 1 marks an image whose unrecorded
  frames are absent; such an image records every frame it holds, all-zero
  ones included; an engine that reaches an absent frame, to read or to
  write, stops with `FAULT` naming it.
- **Partial covers the disk.** In a partial image the overlay identifier
  is zero and a disk block that is not recorded is absent, like a frame;
  an engine that starts a transfer, read or write, touching an absent
  block stops with `FAULT` naming it. A fixture records no blocks, so any
  transfer stops. Without this the DISK section's rule (a zero overlay
  identifier means every written block is recorded) would force 22 MB of
  blocks into every fixture.
- **Stack words above sp are not state.** The export flushes only the live
  buffer words, so a frame's words above sp hold what memory last held,
  while an engine without a buffer leaves its popped values there.
- **Paging words have a defined equivalence.** The microcode updates page
  hash table words and map status as it reloads its map (design.md 10.3
  marks the PDL-buffer status provisional); the contract says which of
  those words compare.

The last two are provisional until S2.3 runs the first fixture. Where the
contract states no rule, the affected words are compared like any others,
and a fixture that fails on them is set aside, not loosened.

## 9. Limits and untrusted input

Exports, touch reports, traces and committed fixtures are untrusted to
every tool that reads them, though the project produced them. Images go
through the validating, fuzzed reader only. The trace and report parsers
bound line length, field width (32 bits, or 64 for counts) and line count,
and accept only the line kinds they know. The limits are the ones stated
above: 64 frames and 1000 instructions per fixture, 256 windows per run,
names of 40 characters from `[a-z0-9-]`, and the reader's own bounds on
configured memory. Paths come from the command line and the windows file's
checked names, never from an image.

## 10. Tests

Builder, selector and harness tests use synthetic exports written by the
test (a few frames and a small page hash table), so they need no System 100
bytes. Each passing case has a seeded failure showing that the check ran:

| Passing case | Seeded failure |
|---|---|
| A synthetic export pair builds; both images pass the reader, are partial and hold exactly T, S, P and L | The same pair with one touched frame left out of the report: the harness stops with `FAULT` naming that frame, where a zero read would have passed |
| Each row of the builder's check table accepts a correct input | One input per row seeded with that row's fault (an `X` line inside the window, a record that disagrees with MACH, a differing IDNT, 65 frames, a probe that misses its entry) is refused with that row's message |
| A window whose stack peaks in a page above the live words of both images builds with that page's frame in F | The same window with that page given no frame in the synthetic table is refused naming the page |
| A window whose instruction N lies on a page no other frame of T holds builds with that page's frame in F, and with the next page's too when a two-halfword instruction ends there | The same window with that page given no frame in the entry table is refused naming the page |
| A window whose running FEF's last word lies on a page no frame of T holds builds with that page's frame in F | The same window with that page given no frame in the entry table is refused naming the word |
| A window whose instruction N reads a list in a frame outside T builds with that frame in F, though the read traps and stops the run (E) | A committed fixture's frames less the one its run reads: the engine's pass adds it back; padded to 64 frames, the pass is refused |
| The harness passes a synthetic fixture on an engine and reports M - N instructions run | One `tos` changed in record k fails at boundary k naming the field; one word changed in an exit frame fails naming frame and word; a fixture with N = M is refused |
| The selector finds the body and call windows of a hand-written trace | The trace with an `X` line inside an activation, with a frame pointer that returns below the caller's, and with an instruction outside the allowed set: none is selected |
| The coverage test decodes every committed trace and finds every required row not in `uncovered.txt` | With one fixture directory removed from a copy, it names the rows that lost their only fixture; a row a fixture holds, added to `uncovered.txt`, is reported |
| Every committed fixture passes the reader, matches its `run.json` entry (N, M, disk digest, instruction N inside `select_pc`) and the size limits | A copy with one byte changed fails the image's digest; a fixture missing from `run.json` is reported; a `select_pc` excluding a fixture's instruction N is reported |

Rebuilding a run's fixtures from its record and comparing bytes is a
reference step, not part of `make test`: it needs the fork and the disk.
The state image fuzz target covers partial images.

## 11. Settled choices

1. **Coverage for the S2.2 gate.** The required set is the 49 forms the
   S0.11 run executed plus at least one misc row; twenty fixtures is a
   floor, not a target, which the choice fills (section 5). The forms
   S0.11 executed but no clean window of it holds are listed in the
   run's `uncovered.txt` and covered by a second, purpose-made run,
   `tests/fixtures/100/s27`, whose session compiles and calls small
   functions that use them, from one driver whose calls are its windows
   (`--pc`, section 5). The committed-fixture test checks that another
   run holds every row of a run's `uncovered.txt`. Misc rows gain fixtures as S3 implements them
   (plan S3.10). The catalog has 56 forms under 15 dispatch entries; the
   seven forms the run never executed are covered by synthetic cases
   (design 13.2) when an S2 package implements them.
2. **Where the fixture bytes live.** In the repository, under
   `tests/fixtures` with the notice of section 7. A run's directory is
   capped at 2 MB, checked by the committed-fixture test; a run over the
   cap is answered with shorter windows, not a larger cap.
3. **Which run.** The S0.11 session script (boot, date, six Listener
   forms, stopped at 345000000): its dynamic counts exist, it is
   hand-written, and it costs one traced pass (594 s) and one window pass.
