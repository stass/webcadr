# The Inside view: the running machine, shown beside its screen

The page shows the machine's screen and, in the who-line, one figure of its
speed. This document designs the Inside view, which shows what the machine
is doing while it runs: the Lisp function running, where the microcode
spends its steps, the processor's registers, physical memory and paging,
the garbage collector at work, the disassembly of a function, and speed
over time. On a wide window a slim front panel, the rail, stands beside
the monitor. The full view is a pop-up window over the console, as Help
is. On the page the view is called the Monitor: the command bar's item,
the view's title and the rail's name plate all read Monitor.

[design.md](../design.md) section 10.3 describes the worker and the page
the view belongs to. The machine facts the view reads are not designed
here. A specification-role note,
[machine-observe.md](../profiles/100/evidence/machine-observe.md) (cited
below as *the note*), records where each value lives, its format, when it
means something and which of its findings are provisional;
[`ucode-labels.txt`](../profiles/100/ucode-labels.txt) is the generated
table of the microcode's routine names. Code that reads guest structures
is implementation-role work from the note and the profile tables.

The view is a toy and an instrument, not part of the machine. Three rules
bound it:

* The view never changes machine state, and a run that is watched executes
  the same steps as one that is not. The one thing it does to the machine
  is type a form when the user presses a button that says so (Type it,
  section 3.5), which is the user typing.
* It costs nothing when nothing is shown, and under 1% of the machine's
  speed when the rail is shown (section 10).
* The page draws and the worker counts. Neither reads a guest structure:
  every such reading is made in the core (section 3.3), because the
  browser host provides platform services only (design.md section 2).

## 1. What it rests on

| Fact | Where |
|---|---|
| The worker runs the machine in chunks of 50,000 steps, in slices of 10 ms, and posts a `RunStatus` at most every 500 ms | [`web/machine.ts`](../web/machine.ts), `RunOptions` and its defaults |
| `RunStatus` carries `steps`, `icount`, `vtime`, `tier` and `compiledSteps` | `web/machine.ts` `RunStatus` |
| `lm_run(steps, boundary)` runs until the steps are taken (`BUDGET`), until the machine stands at the boundary numbered `boundary` (`BOUNDARY`), or until it stops; a boundary's number is `icount` + 1, and 0 names none | `lm_wasm_run` in `src/host/wasm.c`; `Status.BOUNDARY` in [`web/core.ts`](../web/core.ts) |
| The stop record of a `BUDGET` stop is empty: `lm_stop_upc` is 0 after one | `src/cadr/run.c`, both `BUDGET` returns |
| Function, macro PC, frame and page tables are consistent only at a `BOUNDARY` stop; counters are meaningful at either stop | the note, "When a sample means something" |
| At a `BOUNDARY` stop the micro-PC is one of three fixed addresses, so it says nothing about where steps go | the note, section 2 |
| A native T0 run can count the steps taken at every address exactly | `measure->steps_by_address`, `src/cadr/step.c` |
| A microload record, keyed by the control store's digest, gives the boundary's address and the homes of the microcode's variables | `src/cadr/microload_table.h`; [engine](microcode-engine.md) 3.6 |
| The core has a FEF reader and a macroinstruction disassembler over a word reader | `src/isa/fef.c`: `lm_fef_open`, `lm_fef_format_line`, `lm_fef_disassemble` |
| The shipped Listener runs with the collector off | the note, section 4a |
| The screen is 768 by 963, taller than wide, and one function fits it to the screen area | [`web/main.ts`](../web/main.ts) `fit`, [`web/screen.ts`](../web/screen.ts) `screenScale` |
| On a window at least 1180 px wide and 4:3 or wider, the Space Cadet key clusters stand on both sides of the monitor | [`web/style.css`](../web/style.css), "With room beside the screen" |
| At 560 px and narrower the command bar is one row of four (Keys, Demos, Help, Menu) and Menu opens the other commands as a sheet | `web/style.css`, the phone rules |
| A panel is a `.window.panel` section shown while the address names it (`:target`) | `web/style.css` `.panel`; [`web/index.html`](../web/index.html) |
| The page types a form into the machine for the user through `Page.typeText`, then closes the panel and gives the screen the focus | [`web/page.ts`](../web/page.ts); the Help panel's buttons in `web/main.ts` |

One consequence shapes the layout. The room beside the monitor is used: on
every window wide enough to have room, the key clusters stand in it. What
is left is the room beyond the clusters, and only windows about 16:9 or
wider have enough of it for the rail (section 5.2).

## 2. The page without the view

With the view closed and the rail hidden, the page shows one thing of the
machine's inside: its speed against a CADR in the who-line
([`web/speed.ts`](../web/speed.ts)), the steps of the last five seconds
from `RunStatus` divided by a CADR's 5.56 million a second. The worker
reads from the core only the counts (`lm_steps`, `lm_icount`, `lm_vtime`,
`lm_t1_compiled_steps`), the framebuffer and, after a stop, the stop
record. A slice is a loop of chunks: each calls `lm_run(chunk, 0)` after
the step limit's check, the clock and the queued input, and any status but
`BUDGET` ends the run with its report (`web/machine.ts` `runChunks`). That
loop is what runs whenever nothing is watched.

## 3. The design

### 3.1 The central construction

There is one path from the machine to the view, and it has three parts.

**One module reads the guest.** A core module, `src/observe/`, makes every
reading of the processor structure, of physical memory and of the guest's
structures: the page hash table search, the function and symbol decoding,
the registers, the regions. It is tool code: the machine does not call it
and does not depend on it. One export, `lm_observe`, calls it and fills
one compact snapshot (section 3.3).

**Samples are taken where the run loop stops, and only while something is
watched.** The page tells the worker one thing: what is on screen. While
nothing is, the run loop is section 2's. While something is, each chunk's
`BUDGET` stop gives a micro-PC, and each slice ends with one short call to
the next macroinstruction boundary, where the snapshot is taken (section
3.2). A machine that is paused, held or stopped runs no slices and so
takes no samples.

**The worker only aggregates; the page only draws.** The worker turns
samples into decayed counts and posts them, with the snapshot's other
parts, as one `inside` message a few times a second (section 4). Graphs of
speed are drawn from the `RunStatus` the worker posts anyway, so they cost
no sampling and have history from the moment the page loads.

What follows from it:

| Requirement | How it holds |
|---|---|
| Nothing writes machine state | `src/observe/` only reads; a test compares the state image before and after every reading (section 13) |
| A watched run is the same run | A sample only chooses where one `lm_run` call ends and the next begins. The steps, their order and their effects are the machine's own |
| Sampling stops when nothing is visible | The worker samples exactly while the page's watch is not null, and the page computes the watch in one function from what is shown and whether the document is visible (section 4.1) |
| Sampling stops when the machine is paused | Samples are taken at chunk and slice ends, and a held machine runs neither |
| The cost is a small, fixed share of run time on any host | One export call per chunk and one short run with a snapshot per slice, against 50,000 steps and 10 ms of running (section 10) |
| The host does not implement Lisp semantics | The worker and the page receive names, numbers and listing lines as values and text |
| A reading is never made of a half-changed structure | Guest structures are read only at a `BOUNDARY` stop |

The module takes the machine through pointers to `const` wherever the code
allows, but that is a help to the reader and not the guard. `const` in C
does not reach through the structure's own pointers, and the run loop's
test for a boundary fills a cache as it answers, so the module needs a
variant of that test which does not. The guard is the test that saves the
state image before and after every part and compares the two.

### 3.2 The two samples

**The micro-PC, at each chunk's `BUDGET` stop.** A chunk ends when its
steps are taken, at an arbitrary step of the microcode. The stop record
is empty there, so the worker asks the core for the micro-PC of the next
step and whether it is fetched from the PROM (`lm_micro_pc`, section 3.3),
and adds one to that word's count. A chunk that ends any other way gives
no sample.

How well this sample stands for the steps taken is provisional in two
ways, each with an exact reference to measure it against: a native T0 run
that counts every step by address (`steps_by_address`).

* *Fixed chunk length.* A guest loop whose period divides 50,000 steps is
  sampled at one phase. I2 compares the sampled map of the idle Listener
  with the exact counts of the same window. If they differ, a watched
  chunk's length varies by a pseudo-random amount.
* *Compiled microcode.* Under T1 a chunk can end only where compiled code
  hands control back to T0, so samples may cluster at those words. I7
  compares the samples taken under T1 with T0's exact counts over one
  window, and also asserts that the sampled micro-PCs are not zero and
  vary. If the samples cluster, the map stays under T1 with a caption
  that says it is a sample of where compiled code hands back, and names
  `?tier=0` as the way to the unbiased map. Showing the map under T0 only
  would leave nearly every visitor without it, since the page runs T1. If
  I7 is not run, the map carries the note's fallback label: a sample, not
  a profile.

**The Lisp function, at each slice's end.** After a slice's chunks, the
run loop makes one tail call, `lm_run(tail, lm_icount() + 1)`: run to the
next boundary, or for `tail` steps (provisional: 4,096; I5; the note gives
a macroinstruction as tens to a few thousand steps). The tail call is one
more turn of the chunk loop and passes through the same handling:

| The tail call returns | The run loop |
|---|---|
| `BOUNDARY` | takes the snapshot (section 3.3): one function sample |
| `BUDGET` | counts the slice as missed: no function is sampled |
| any other status | ends the run with its report, as a chunk's does |

Its steps count as the slice's: they are within the step limit (a limit
with fewer than `tail` steps left shortens the call, and one with none
left skips it, counted neither as a sample nor as missed), and they are in
the count the idle policy paces. A slice is missed when the PROM is
running, when the control store has no microload record, or when the
microcode works past `tail` steps without finishing an instruction. The
view shows the missed share as a row of its own, "(microcode)", and never
guesses a function.

Two properties of the Lisp sample are stated in the view, not hidden:

* It is one a slice, about a hundred a second, and slices are cut by host
  time. The Lisp profile is a profile in host time: a function whose steps
  are slow for the host gets more samples per step. The micro-PC map is in
  steps.
* The function sampled is the one about to run its next instruction, so
  the steps of a call are credited to the callee and those of a return to
  the caller.

In deterministic mode a watched run reaches the same state at the same
step count as an unwatched one (section 13 tests it). In interactive mode,
which is the page's, where a call ends depends on host time in any case.

### 3.3 The snapshot

`lm_observe(parts, selected, out, capacity)` fills a compact record in a
buffer the worker supplies. `parts` selects what is read. The fields are
named here by what they hold; where each lives and how it is decoded is
the note's.

| Part | Holds | Valid | Read |
|---|---|---|---|
| Function | The running function's kind and address, the macro PC as the disassembler prints it, and the name as text or "not resident" | at a boundary | every sampled slice |
| Counts | The words of the guest's counter block the note lists, raw | at any stop | every message |
| Collector | Whether scavenging is inhibited, whether a flip is ready, the generation number, and for each region its origin, length, bits, free pointer and scavenger pointer | at a boundary | every message |
| Macro registers | The registers the note marks as facts of the macro machine at a boundary | at a boundary | every message, Registers open |
| Processor registers | The CPU record's single-valued registers and the micro stack | at any stop | at a chunk's `BUDGET` stop, every message, Registers open |
| Frames | One state per physical frame, from a scan of the page hash table | at a boundary | at most once a second, Memory open |
| Areas | Each area's name and its chain of regions | at a boundary | at most once a second, Memory open |
| Listing | The disassembly of the function at `selected`, with that function's name | at a boundary | every message, Lisp open |

The core writes the record field by field into a buffer it first clears,
in a fixed little-endian layout, so no byte of the buffer is left
uninitialised and no structure padding is copied out. A part asked for
where it is not valid is absent, and so is any field whose reading fails
a check. The record never exceeds `capacity`: a part that does not fit is
cut at a whole row and marked cut.

The record is made of 32-bit little-endian words (`include/lm/observe.h`).
Its head is four words: the record's length in bytes, the parts present,
the parts cut, and the page hash table probes the call spent. A section
follows for each present part, in the order of the parts' bits: the part's
bit number, the body's length in bytes, then the body. Numbers are octal
where they name guest addresses.

| Part (bit) | Body |
|---|---|
| Function (0) | kind (the function word's data type); address (its low 24 bits, or a U-entry's index); flags (bit 0: the macro PC is present, bit 1: the name was cut); macro PC in halfwords from the FEF; name status (0 absent, 1 text, 2 not resident); name length; 64 bytes of name, unused bytes 0 |
| Counts (1) | the 39 words A 146 to A 214, raw |
| Collector (2) | flags (bit 0: A 64 is not NIL, scavenging inhibited; bit 1: A 73 is not NIL, a flip is ready; bit 2: the generation word is a fixnum); the generation number; the number of rows; then a row per region from region 0: origin, length, bits, free pointer, GC pointer, each the word's 25-bit pointer field. The rows end, and the part is marked cut, at the first region not all of whose words can be read or that does not fit |
| Macro registers (3) | LC, interrupt control, PDL pointer, M-AP, M-INST-BUFFER, M-FLAGS, A-QCSTKG, and the frame's virtual address from M-AP |
| Processor registers (4) | `upc`, LC, interrupt control, PDL pointer, PDL index, SPC pointer, VMA, MD, Q, then the 32 words of the SPC stack |
| Frames (5) | the number of rows; then a row per physical frame from frame 0: word 1 of the page hash table entry that names the frame, its bits 23-8 (the virtual page, 177777 a free frame), 6 (valid) and 4-0 (age, swap status), with bit 5 the frame's dirty mark, the entry's modified bit or its map status 4. A frame no entry names has the row 0. The rows come from one pass over the table, a probe an entry, charged before it begins; an entry naming a frame past the rows is skipped. The rows end, and the part is marked cut, at what fits; the part is also cut when an entry lies in a frame a partial image does not record |
| Areas (6) | the number of region rows; a row per region from region 0, the area its `REGION-LIST-THREAD` chain ends in (the chain's end is a negative fixnum, the area its pointer's low 24 bits; the note, 4a), or all ones where the chain cannot be followed (a word that cannot be read or is not a fixnum, a free region slot, a region past the tables, an area past the 256 the tables hold, a loop); then the number of area rows and, for each area the region rows name, in the order they first name it: its number, flags (bit 0: the name was cut), name status and length as in the Function part, and 64 bytes of name, read from the `AREA-NAME` word at the area's number. The rows end, and the part is marked cut, at what fits; where a read fails with the budget spent, what it would have given is unknown or absent and the part is marked cut |
| Listing (7) | the selected address; flags (bit 0: the name was cut); how the walk ended (0 every instruction to the limit PC, or the rows that fit; 1 a halfword could not be read; 2 the address is not a FEF that passes the FEF reader's checks, with no rows and both PCs 0; 3 the last instruction is truncated); the start PC; the limit PC; name status and length as in the Function part, and 64 bytes of the FEF's name; the number of rows; then a row per instruction from the start PC: its PC, the PC after the instruction (the limit PC for a truncated last instruction), the line's length in bytes, and the line as `lm_fef_format_line` prints it with the Listing part's namer (below), printable ASCII padded with zeros to a whole word. A row spans one or two halfwords, and a walk that ends complete and is not cut reaches the limit PC; the page refuses a record that does neither. Every word is read through the call's budgeted reader, so nothing is fetched from the disk. The rows end, and the part is marked cut, at a row that does not fit or after 512 rows |

**Callee names in the listing.** `lm_fef_format_line` and
`lm_fef_disassemble` take an optional namer (`lm_fef_namer_t`: a
callback and its context). For each FEF operand whose word it reads,
the formatter passes the namer that word and a buffer of 64 bytes
(`LM_FEF_NAME_MAX`); the namer writes at most that many printable ASCII
characters and returns how many, or 0 for no name, and a count above
the buffer's size is also no name. With a name the annotation reads
`FEF|61: NAME`, the name in place of the word's data type and pointer;
without one it keeps the slot form, `FEF|61: dtp 11 pointer 2016220`.
A namer of NULL, as `lm disasm` passes, gives the slot form for every
operand, so the disassembler by itself reads no word but the FEF's. A
named line stays below `LM_FEF_LINE_MAX` (256): at most 9 PC digits,
two spaces, an instruction under 128 bytes, ` ; FEF|`, then either a
fixed header word's index (1 digit) and name (at most 21 characters
with its space) or an index of at most 4 digits, then `: ` and the name
come to at most 234 bytes; a line longer than its buffer would be cut
there, as every line is.

The Listing part's namer names an operand whose word is a
`DTP-EXTERNAL-VALUE-CELL-POINTER` to a symbol's function cell, word 2
of the symbol (`objects.dl` `objects_symbol_cells_function`), as a
call's operand is, and no other word. It reads the print name of the
symbol two words before the cell with the Function part's name reader
(3.4's rules), which refuses a word 0 that is not a
`DTP-SYMBOL-HEADER`, and gives no name where a word is not resident, a
check fails or the name is longer than 64 characters. In the release
band (`LOD2`) every `CALL` operand of
`MAKE-COLOR-FONT` (FEF 27500000, `lm disasm`) is such a pointer, with a
symbol header two words before it; a pointer to word 1, the value
cell, as a `MOVE` of a special variable has, is not named.

The namer's searches are charged to the call's probe budget like every
other, and also to a budget of their own: 4,096 probes for one listing
(`LM_OBSERVE_LISTING_NAME_PROBES`; provisional, I6), so callees whose
pages must be searched for cannot spend the probes the rows need. The
names read through their own copy of the call's reader, made when the
listing starts: they remember their own pages (3.4) and never displace
the rows'. A name's search stops at whichever bound it meets first, and
the operand keeps the slot form; once the names' budget is spent, every
later operand of the listing keeps it.

The Function, Collector, Macro registers, Frames, Areas and Listing parts need
the next step to be a boundary, and the Frames part a page hash table
that passes the checks of 3.4; the Counts part needs a microload record; the Processor
registers part is valid at any stop. The core decides both with the
lookup's held answer: it never computes the control-store digest, so a
control store changed since the run loop's last lookup has no record for
the reader. A fixed-size part that does not fit is absent and marked cut.

A part that is absent from a snapshot does not blank the view: the latest
valid reading of each part carries over, and a part more than two seconds
old is marked with its age.

The host interface gains two entry points and no option:

| Entry point | Effect | Refuses |
|---|---|---|
| `lm_micro_pc` | Returns the micro-PC of the next step, with one more bit that says the PROM is the fetch source | |
| `lm_observe` | Fills the snapshot's selected parts; changes nothing | A buffer too small for the record's fixed head |

`lm_run` is used as it stands. design.md 10.1 lists both entry points, and
8.4 lists `BOUNDARY` among the stops.

### 3.4 Reading guest memory

Guest memory is untrusted input (design.md section 14), and the words that
bound the guest's tables are themselves guest-writable.

The observation reader reads the core's physical memory array and nothing
else. It never routes an address to the bus or a device, and it never asks
the guest to fetch a page. It resolves a virtual address in two places, in
order, as the note's section 1 gives them:

1. the map memories;
2. the guest's page hash table, which lists the pages in physical memory.

A word in neither is "not resident". A physical address at or above the
configured memory is unavailable, and so is a frame that a partial state
image does not record (state contract 3.6): the reader answers without
touching it. The copy of a page on disk is not read.

Every walk is bounded:

* The table bounds the guest holds are checked against physical memory
  before use: A 306, the table's length in words, even, nonzero and at
  most two entries a configured frame; A 305, the hash mask, even and
  below twice the length, so one subtraction brings a hash inside the
  table; the table from A 376 inside physical memory. A search of the
  page hash table stops at the note's cap of 16,384 probes.
* One `lm_observe` call has a budget of probes for all its searches
  together (provisional: 32,768; I6). When it is spent, what is left
  unread is absent.
* Within one call the reader remembers the pages it has resolved, so a
  walk that returns to a page costs one search. The memory ends with the
  call, so no translation outlives the map it came from.
* A name is at most 64 characters; a name that is a list is formatted to
  at most 3 levels and 8 elements; a chain of pointers is followed at most
  8 times; the regions are at most 256, the image's table size; every tag
  is checked before a pointer is followed.

An absent name is shown as the function's kind and its address in octal,
as `FEF 12330075`; a microcoded function as its kind and index; the
package prefix is omitted. Characters are mapped to printable text in the
core. The page inserts them as text nodes only, never as markup.

The note observed that the running function's print name was not resident
in the idle Listener, so this case is common, not rare. The worker
therefore keeps a name once it has been read for an address (section 4.2),
and I3 measures how many of the top functions are named.

For the release disk the page also ships a function-name table, page
material beside the page (`function-names-sys-100-0.json`), not a
manifest asset: `make web-release` walks every live
structure region of the disk's current band with the object walker
(`tools/gen-function-names`, `tools/lib/lm/function_names.rb`) and records
each FEF's name by its address, formatted by the rules above (list bounds,
`?` for unprintable characters, 64 bytes). It is JSON: the format, the
AGPL notice, the SHA-256 of the release disk's file it was made from,
the band's name, the addresses ascending and one name each (about
18 000 entries, 690 KB, 150 KB gzipped), and the band's area names: a
pair of the area number and the name of the `AREA-NAME` entry's symbol
for each area in use (the note, 4a; 56 in the release band), which the
Memory tab uses for an area whose name the reading finds not resident,
as the checkpoint's are (an area the guest makes later under a freed
number below the band's last shows the band's name, as a function the
guest redefines in place would). The same disk gives the same
bytes; the release-build test walks the disk a second time and compares.
The worker fetches it the first time the view is watched, only when the
machine boots the release disk, and checks it whole as untrusted input
(`web/function-names.ts`: at most 16 MiB, the format, the recorded disk
digest against the manifest's release disk, ascending 25-bit addresses,
1 to 64 printable characters per name, at most 65 536 entries, area
numbers ascending below 256); a table
that is missing or fails is said once and not used. It is not kept in
the asset cache, so with the network gone the view shows the kind and
address for a paged-out name, as on any other disk. A function whose
reading is "not resident" and has no name read before is then named
from the table, shown like a read name; so is one whose list name was
read with an element shown as "..." (an element not resident), since
the table's name is the whole one. FEF addresses in the band are the
addresses a cold boot or the shipped checkpoint runs them at. The table
is keyed by the release disk, not by the band the machine runs: a band
the user saves over the release band and boots, or a FEF the collector
moves and another FEF later placed at a listed address, can be shown
under the wrong name. Neither happens in the shipped Listener, which
runs with the collector off; carrying the FEF's name word in the
reading, and keeping it in the table, would rule it out.

### 3.5 The collector

The shipped Listener runs with the collector off (the note, section 4a).
The view shows that, shows the regions as they are, and shows a
collection's progress once the user has turned the collector on.

From the Collector part the worker derives, in one pure function:

* **Off**: scavenging is inhibited.
* **In progress**: a flip is not ready, or a region is of old space.
* **A flip**: the generation number differs between two readings. Only
  where the generation word is not a fixnum (the part's flag bit 2
  clear) does a collection coming to be in progress between two readings
  stand in for it. Each flip is marked once. The generation number is
  the test because it sees every flip however far apart the readings
  are: a reading can fall after the scavenger is done but before
  oldspace is reclaimed (A 73 T, oldspace present), so the next flip
  does not show as a collection coming to be in progress; and a reading
  can fall between `%GC-FLIP` and the increment, which a rule taking
  either change would mark twice (the note, section 4a). A region's
  type changing is not a flip: a free region becomes new or copy on
  ordinary consing and scavenging.
* **Progress**: over the regions whose scavenge-enable bit is set, the
  sum of their scavenger pointers over the sum of their free pointers.
* **Consing**: the words allocated since the last reading, the sum of the
  regions' free-pointer increases, a decrease counting as nothing.

The state shown is one of four: unknown (no reading, or a control store
the note does not cover), off, idle, scavenging. Scavenger work and cons
work are the guest's counters and are graphed as rates. They are not
wrapping counters: a flip sets both to 0, and the scavenger sets
scavenger work to 2^31 - 1 when it has nothing left (the note, 4a). An
interval over which either decreases, over which the generation number
read with the counters changed (a flip reset them, though they may have
climbed past where they were), or at either end of which scavenger work
reads 2^31 - 1, draws no point for that counter.

The note's flip-time behaviour is confirmed by its run (I8): the view
shows the flip marks and the progress figure.

The view never turns the collector on. While it is off, the view offers a
button, Type it, beside the form it will type, `(si:gc-on)`. Pressing it
types the form into the Listener through `Page.typeText`, closes the view
and gives the screen the focus, as Help's buttons do, so the user sees the
machine take it. The form may ask questions before it acts, when free
space is short, and the user answers them in the Listener. The button is
enabled when Help's buttons are.

### 3.6 What is provisional in the note, and what the view does

| The note's finding | Standing | The view |
|---|---|---|
| A page in neither the map nor the page hash table is on disk | provisional | Shows "not resident" either way |
| The string decode and the long-length rule in this image | provisional | A name that fails its checks is absent |
| The package prefix; a microcoded function's name | provisional | Omits the prefix; shows kind and index |
| A frame's own table word as the offset of its page hash table entry | provisional | Not used: the Frames part scans the page hash table, whose format is verified |
| `BUDGET`-stop micro-PCs as a profile | provisional (I2, I7) | Section 3.2's caption |

The note does not say where the guest keeps the number of regions. The
reader takes 256, the size of the image's tables, as a host constant.

## 4. The worker: messages and aggregation

### 4.1 What the page says

```ts
/* Page to worker: what is on screen. Null stops sampling. */
type Tab = "lisp" | "microcode" | "registers" | "memory" | "speed";
type Watch = { tab: Tab | null; selected: number | null; slow: boolean };
type WatchMessage = { type: "watch"; watch: Watch | null };
```

`tab` is the open tab, or null when only the rail is shown. `selected` is
the address of the function whose listing the Lisp tab shows, or null to
list the heaviest. `slow` asks for one message a second, for a user who
prefers reduced motion. The page computes the watch in one pure function
of five inputs: whether the rail is shown, whether the view is open and on
which tab, the pinned function, whether the document is visible, and the
motion preference. It sends the message when the result changes. A hidden
document's watch is null.

The worker checks the message as it checks every page message
([`web/protocol.ts`](../web/protocol.ts)): an unknown tab or a `selected`
that is not a 32-bit number is refused. A worker starts with a null watch,
so a new machine samples nothing until the page says what it shows. A
watch message that is not null is answered with one `inside` message at
once, read where the machine stands, so a view opened on a paused machine
is filled and a reopened view starts from the count it closed on.

While the watch is not null the worker takes both samples and reads the
Counts and Collector parts. The open tab adds its own parts.

### 4.2 What the worker keeps

The worker keeps decayed counts in one module with no DOM and no core
calls ([`web/inside-profile.ts`](../web/inside-profile.ts)), so it is
unit-tested alone:

* `micro`: one weight per control-store word, 16,384 of them, plus one
  for the PROM;
* `functions`: a map from function address to weight, kind, name and one
  weight per macro PC its samples read, plus the missed weight. Every
  sampled function keeps its PC weights, so a listing pinned to any row
  of the table has its bars at once; the PC weights decay with the
  function's and one under the drop floor is dropped;
* the last Collector reading, to derive section 3.5's values.

Each sample adds 1 to its entries. Decay follows the machine's running
time, which is the host time spent inside slices. Before a message is
built, every weight is multiplied by one half to the power of the running
time since the last decay over the half-life (provisional: 4 seconds, set
by eye on the page). Running time does not pass while the machine is
held, so a pause does not fade the profile. It does pass while nothing is
watched, so a profile is not stale when the view reopens. A share is a
weight over the sum of weights. A function whose weight falls under a
thousandth of the sum is dropped, and the map holds at most 4,096
functions, the lightest dropped first.

A function's name is kept from the first sample that reads it. A later
sample that reads a different name for the address replaces it, and a
flip clears every kept name, since a collection can move a function.

**How much the samples resolve.** With a 4-second half-life the weights
hold about 5.8 seconds' worth of samples.

* The Lisp profile has about 580 samples' weight. A function with a 10%
  share is known to about one point; the top five are steady; rows under
  1% come and go. The listing's bars are coarser still: a function with a
  30% share spreads about 170 samples over its instructions.
* The map has between 4,000 and 17,000 samples' weight over 16,384 words,
  depending on the machine's speed. It shows which routines are hot, and a
  single cell under about a ten-thousandth of the steps is noise. The
  table of routines sums cells and is steadier than the cells.

### 4.3 What the worker posts

```ts
type InsideMessage = {
  type: "inside";
  at: number;            /* the worker's clock, in milliseconds */
  samples: number;       /* slices sampled since this machine started */
  weight: number;        /* the functions' weights and the missed weight together: a share's whole */
  missed: number;        /* weight of slices that reached no boundary */
  micro: Float32Array;   /* 16,384 weights, by control-store address */
  prom: number;          /* weight of chunks that ended in the PROM */
  now: FunctionRow | null;
  functions: FunctionRow[];   /* heaviest first: 5 for the rail, 32 for Lisp */
  counts: Count[];            /* the guest's counters, raw 32-bit values */
  countsAt: number | null;    /* the worker's clock at the counters' reading, null before one */
  collector: Collector;
  listing?: Listing;
  registers?: Registers;      /* Registers open */
  frames?: Uint32Array;       /* Memory open: the Frames part's row for each physical frame */
  framesAt?: number;          /* the worker's clock at the Frames reading */
  framesCut?: boolean;        /* the core cut the Frames part */
  regions?: Region[];         /* Memory open: the regions that are not free slots, with their areas from the Areas part */
  areasAt?: number;           /* the worker's clock at the Areas reading, absent before one */
};
type FunctionRow = { address: number; kind: string; name: string | null; weight: number };
type Count = { name: string; value: number };
type Collector = {
  state: "unknown" | "off" | "idle" | "scavenging";
  progress: number | null;    /* 0 to 1 while a collection is in progress */
  flipped: boolean;           /* a flip was first seen in this message */
  consed: number;             /* words allocated since the last message */
  at: number | null;          /* the worker's clock at the Collector reading, null before one */
  generation: number | null;  /* that reading's generation number, null when not read */
};
type Listing = { address: number; name: string | null;
  weight: number;             /* the function's whole weight: what a line's share is of */
  lines: { pc: number; text: string; weight: number }[];   /* weight: the samples at the PCs of the line's instruction */
  at: number | null;          /* the PC of the line the latest sample falls on; null after a run the page did not watch */
  end: "cut" | "not read" | "not a FEF" | "truncated" | null };   /* why the lines stop short */
type Register = { name: string; bits: number; value: number };
type Board = { at: number; rows: Register[] };   /* the latest valid reading and the worker's clock at it */
type Registers = { macro: Board | null; processor: (Board & { stack: number[] }) | null };
type Region = { number: number; origin: number; length: number; free: number; scavenged: number; space: string;
  area: number | null; areaName: string | null };
```

A message is posted every 250 ms while the watch is not null, or every
1,000 ms when it is `slow`. It falls due at a slice's end, and its parts
are read once, at the stop the tail call left: when the call reached a
boundary, the Function sample and the message's parts come from one
reading there; after a missed slice they are read where the machine
stands, so a part that needs a boundary is absent and its latest reading
carries over. While Registers is open, the processor's registers are read
at the `BUDGET` stop of each chunk that ends once the message is due.
The page places a reading on its own clock as far before the message's
arrival as the worker read it before posting. It is at most about 140 KB: the weights are
64 KB, the page map's rows 32 KB at 8,192 frames, a listing is capped at 512 lines and the regions at 256. The page
checks the message's shape and bounds as it checks a frame, and drops one
that fails with a notice.

`RunStatus` is unchanged.

### 4.4 The timeline

The page keeps one timeline of the last five minutes
([`web/inside-timeline.ts`](../web/inside-timeline.ts)): a set of series
on one time axis, and the times of the flips seen.

* Steps per second, macroinstructions per second and the tier's share
  come from `RunStatus`, two points a second, whether or not the view is
  open.
* Paging, disk and collector rates come from the guest's own counters in
  `inside` messages: map reloads, disk pages read and written, disk
  operations, cons work and scavenger work (the note, section 4). The
  counters are raw 32-bit words that wrap, so a rate is the difference of
  two readings modulo 2^32 over the time between them.
* The consing rate is `consed` over the time between messages.

A series is broken, never joined, across a time with no points: a hold, a
hidden document, a time when nothing was watched. The timeline is cleared
only when a new machine starts. The first reading after a break gives a
level to difference from and no point.

Every graph in the view draws from this timeline on the same axis, and
every graph draws the flips as vertical marks. A slowdown on the Speed
graph therefore lines up with the flip that caused it.

Every graph's time axis spans from the time the timeline began (its first
point after a new machine) to now until that is its full span (two minutes on
the rail's sparkline, five on the Speed tab's graphs), so a young graph fills
its width from the left; from then on the axis is the fixed sliding window of
that span. Gaps break the line whether the axis is growing or sliding.

## 5. Layout

### 5.1 Two presentations

| Presentation | When | What it is |
|---|---|---|
| The rail | The window has spare room for it (5.2) and the user has not hidden it | A column of the console's grid, 248 px wide (provisional; I4), to the right of the screen area, holding the front panel (section 6) |
| The view | The address names it (`#inside`) | A pop-up window over the console, a `.window.panel` as Help and Settings are, `min(72em, 100vw - 48px)` wide, with the tab row under its label bar |

The view opens and closes as the other panels do, so Back closes it and a
link can open it. The command bar has an item, Monitor, in the group with
Help. On a phone the bar's rule puts it in the Menu sheet with the other
commands, beside the bar's four (Keys, Demos, Help, Menu). The open tab
and whether the rail is hidden are kept in the origin's local storage, as
the rendering choice is.

The view covers the screen while it is open. The monitor itself never has
tabs or overlays of its own: it is the machine's display. Watching the
machine while typing to it is the rail's job.

### 5.2 Spare room

The rail must not cost the screen a pixel or the keys their place. One
pure function in `web/screen.ts` computes the spare room:

> spare = the console's content width, less the room the key clusters take
> when they stand, less the width of the monitor at the size the full
> width gives it.

The rail is shown when the spare room holds its width and the grid's gap,
and the monitor at the size the full width gives it is at least
`--rail-min-height` (`web/style.css`) tall, since the rail stands as tall
as the monitor. That value, 755 px, is the rail's content height (the
label, the four fixed-height instruments, their gaps, the padding and the
border) measured on the built page in Chromium; the monitor there is
788 px tall at 1600 by 900 and 968 px at 1920 by 1080. The test is on the
monitor, not the screen area: sharp rendering draws a whole number of
device pixels a screen pixel and can leave the monitor well short of the
area. The monitor and the clusters then stand exactly as they do without
it, moved left by half its width and the gap. Every input is a property of the window (its
size, the housing, the stylesheet's side room, whether the clusters'
rule applies) or of the settings (the rendering, the screen size), and
none is a property of the rail, so showing the rail cannot change the answer and the layout cannot
oscillate. Under the Actual size setting the monitor is never smaller
than one CSS pixel a screen pixel; where that leaves no spare room the
rail is not shown, so it never stands where the page scrolls sideways. In full
screen (the command bar's Full screen) the rail is not shown either: the
screen stands alone on the display, fitted to it whatever the screen size
setting. The console
carries the answer as one attribute, and no other layout rule of the page
changes.

A breakpoint in the stylesheet could not state this. On a wide window the
screen is limited by the window's height, so the width the rail needs
grows with the height, and the keycaps grow with it too. For a window
h px tall with keycaps k px wide (k is 6% of h, held between 60 and 84),
the built page in Chromium takes 112 px of the height for the bar, the
who-line and the gaps, and its housing is 94 px taller and 62 px wider
than the screen, so the screen is h - 206 px tall where the height
limits it:

> width needed = 0.7975 (h - 206) + 8 k + 508

| Window | Width needed | Rail |
|---|---|---|
| 1280 by 900 (the browser tests' desktop) | about 1540 | no |
| 1440 by 900 | about 1540 | no |
| 1600 by 900 | about 1540 | yes |
| 1920 by 1080 | about 1725 | yes |
| 1920 by 1200 | about 1875 | yes |
| 2560 by 1440 | about 2165 | yes |

The rail appears on windows about 16:9 and wider. A narrower window has
no rail and loses only the glance: Monitor opens the view there as
anywhere.

### 5.3 Phone and narrow windows

At 560 px and narrower there is no rail, and the view takes nearly the
whole window under the panels' phone rule. The five full tab names do not
fit one row at 375 px (33 characters of 13 px type are about 257 px, and
their five boxes and gaps about 106 px more, against about 340 px of
room). At this width the tabs carry short labels, Lisp, Micro, Regs,
Memory and Speed (24 characters, about 293 px with their boxes), and keep
their full names as accessible names. The row never scrolls sideways.

## 6. The rail

The rail is a front panel: four instruments, top to bottom, each a button
that opens the view on its tab.

1. **Speed.** The who-line's figure in large type ("19.4x a CADR"), from
   the same `SpeedMeter`, so the two never disagree; under it a sparkline
   of steps per second over the last two minutes with the flips marked,
   and the share of steps run in compiled microcode ("T1 96%"). Opens
   Speed. The who-line keeps its own figure: it is the one place that is
   always there.
2. **Now running.** The name of the latest sample's function on one line,
   cut with an ellipsis; under it the five heaviest functions, each a
   name, a bar and a percentage, in five rows whether or not five are
   named. Opens Lisp.
3. **Collector.** One line with a lamp, drawn as the run light is: "GC
   off" or "GC idle" with the lamp dark, "GC scavenging 42%" with it lit
   amber. Blank while the state is unknown. Opens Memory.
4. **Microcode.** The control store as a small map, 64 by 64 cells of four
   words each, about 3 px a cell, drawn as the full map is (section 7.2),
   with the heaviest routine and its share under it. Opens Microcode.

A label bar at the top carries the word Monitor, Expand and Hide. Expand
opens the view, as the command bar's Monitor does. Hide removes the rail
and gives the screen the focus; the view's label bar carries the switch
that brings the rail back ("Front panel beside the screen"). A rail
shorter than its instruments drops whole instruments from the bottom.

The rail is as tall as the monitor, and each instrument keeps one height
whatever it shows: every line has a fixed height and ends in an ellipsis,
the five rows of Now running stand even when fewer functions are named,
and the collector's line is blank rather than absent. Nothing in the rail,
and nothing beside it, moves as readings come and go.

Where it fits, the rail is shown by default, provided I1 finds its cost
under 1%.

## 7. The tabs

The tabs are, in order: Lisp, Microcode, Registers, Memory, Speed.

### 7.1 Lisp

A sampling profiler of Lisp functions.

* **Top functions.** A table of the 32 heaviest: share, bar, name, kind.
  The missed share is a row of its own, "(microcode)". The latest sample's
  function is named above the table. A caption says the shares are of host
  time and gives the number of samples behind them.
* **Listing.** The disassembly of one function, each line with its macro
  PC, the instruction's text and a bar for the share of the function's
  samples at that instruction's PCs. A share is of all the function's
  samples, so a listing cut short does not inflate the shares of the lines
  it shows. The listing follows the heaviest compiled function of the
  whole profile, not only of the rows the table shows, which changes
  slowly. A listing carries the time it was read, apart from the PC of the
  latest sample, and its note gives the age once the reading is more than
  two seconds old (section 3.3). A click on a compiled function's row,
  or Enter or Space on it focused, pins the listing to that function, and
  a click on the pin releases it; a focused row keeps the focus while its
  function stays in the table; a new machine starts with no pin. The line of the latest sample, when it falls in the listed
  function, is drawn inverse. A run the page did not watch took no sample,
  so after one no line is drawn inverse until the next sample.

A pin is an address, and a collection can put another function there. Each
message's listing carries the name read at that address. If it is not the
name the pin was made with, the pin is released and the view says so. A
name read in part (a list name with an element it could not read, "...")
is not compared, since the same function's name can read whole later.

The listing does not follow the running function sample by sample. The
running function changes thousands of times a second, and a listing that
followed it would be unreadable. The bars show where in the function the
time goes, which is what a moving highlight would be trying to show.

A machine paused while it is watched stands at a boundary whenever its
last slice was sampled, and the tab then shows the state exactly: the
function and the instruction at which the machine is held, one line
inverse. Otherwise the tab says the machine is between instructions and
keeps the last profile.

On a wide window the table and the listing stand side by side; otherwise
the listing is under the table.

### 7.2 Microcode

* **The map.** The control store's 16,384 words as 128 by 128 cells, in
  address order, 0200 words a row, so a row's first address is a round
  octal number; the rows are labelled in octal every 16 rows. A cell's
  colour is its weight on a logarithmic scale (section 8). A word that is
  not loaded is drawn in the case colour. Above the map, one bar shows the
  share of chunks that ended in the PROM, whose addresses are not
  control-store addresses. Under the map stands section 3.2's caption.
* **Hover or touch** names the cell: its address in octal, the routine
  and offset, its share, and whether it is compiled.
* **Top routines.** Beside the map, the 16 heaviest routines by summed
  weight, as a table. A click on a routine selects it and the rest of the
  map fades; a click on a cell selects its routine in the table.
* **Tiers.** Under T1, the words T1's module does not compile, which
  the emulator runs, are outlined on the map: each has a ring one CSS
  pixel wide just outside its cell, in blue, so the word's own heat stays
  visible inside it and the ring reads on the paper, the amber and the
  dark end of the ramp alike. Almost every word is compiled, so a tint
  for the compiled words would show nothing; the words left over are the
  few that carry information. Under the map, a count line counts the
  set ("T1 compiles N of 16384 words.") and a line lists the others
  ("Run by the emulator: 5 words: 01234 NAME+3, ..."), each with its
  address and, when the routine names are loaded, its routine and offset;
  the map outlines and the list names at most 32 of them, and the list
  counts the rest. The readout ends each word with "compiled by T1" or
  "run by the emulator", which with the list and the map's label is the
  text alternative. The marks are always drawn once the set is loaded, they
  change at once, with no transition, so reduced motion changes nothing. The caption under the map names the tier and, under T1, the
  share of steps run in compiled microcode.

The compiled set comes from the module's build. `lm dev compile
--report` writes a line for each compiled word (the module's element
segment has one slot a control-store word, a compiled word's holding its
block), and `tools/gen-t1-words` turns the report of the control-store
compile, whose module is byte for byte the one served, into
`ucode-compiled-323.bin`, page material beside `ucode-labels-323.txt`:
the magic `LMT1SET1`, the module's SHA-256, then one bit a word, word a
at byte a / 8, bit a % 8, 2,088 bytes in all. The page asks for the set
once the machine has run steps in compiled microcode, which the core
does only when it holds the module for the loaded control store, and, as
untrusted input, uses it only when it is exactly that long, starts with
the magic and names the SHA-256 the asset manifest pins for the module,
the bytes the worker checked and loaded. Under T0 (a failed load,
`?tier=0`, a control store the module was not compiled for), and for a
new machine until it runs compiled microcode, the marks, the count
line and the list are absent; a set that fails its checks leaves them
absent, and the count line says why. The file is derived from the
release's microcode, so the licences page gives it the release's
notice and corresponding source beside the routine names'.

A micro-PC is named by the label with the greatest address not above it
in `ucode-labels.txt`, which the page serves beside itself as
`ucode-labels-323.txt` and fetches the first time the tab or the rail's
map is shown. It is untrusted input, checked whole before any use: its
first line names microcode 323, its labels start at address 0 and
ascend within the control store, and each name is 1 to 64 printable
characters, set as text. The table belongs to one microload's digest,
microcode 323's, the release disk's MCR1. Under any other control store,
or when the table fails its checks, the map shows addresses only, and the routines' table lists the
heaviest runs of adjacent hot words.

A click on a cell, or Enter on the focused map, selects its routine; the
rest of the map then fades toward the case colour, so the routine's
words keep their heat. The focused map's arrow keys move a cursor a word
or a row at a time, and the word under the cursor or the pointer is
named in a line under the map.

### 7.3 Registers

Two boards, each headed by where it was read, because a register means
different things at the two kinds of stop.

* **The macro machine, at an instruction boundary.** The registers the
  note marks as facts at a boundary: the macro PC, the frame, the stack
  pointer, the instruction word, the macro machine's flags, interrupt
  control and the current stack group. Each is a name and a value in
  octal; a tagged word is also shown decoded (data type, cdr code,
  pointer) by the core's word table.
* **The processor, between two microinstructions.** The CPU record's
  single-valued registers (the micro-PC, the memory address and data
  registers, Q, the location counter, the stack buffer's pointer and
  index, the micro stack's pointer) and the micro stack, top first, with
  routine names. The list is generated from the state contract's layout
  ([state contract](state-contract.md) 3.2), so the board cannot name a
  register the machine does not have. It is read at a chunk's `BUDGET`
  stop, where these values are the microcode's work in progress; at a
  boundary they are fixed or stale, as the note's section 3 shows.

The main registers have a row of lamps, one per bit. A value that changed
since the last message is drawn inverse for that message. The micro-PC's
lamps are lit by duty: each lamp's brightness is the share of recent chunk
ends in which its bit was set, computed from the message's weights, so the
row glows as a real panel's did. Other lamps show the latest value.

### 7.4 Memory

Two maps, one of physical memory and one of the Lisp world, with the
collector between them.

* **The page map.** Physical memory, one cell per 256-word frame, in
  address order, coloured by the page's swap status (normal, flushable,
  prepaged, age trap, wired, or free), with a mark on a frame that is
  dirty. Hover names the frame: its number, its status, its age and the
  virtual page it holds. A legend lists the statuses with their counts,
  as text, and says when the reading was cut: its frames with no entry
  then include any whose entry the core did not read. A new machine
  clears the map.
* **The collector.** A line of state, as on the rail, and while a
  collection is in progress a bar of the scavenger's progress with its
  figure. While the collector is off, the line says so and Type it stands
  beside the form it types (section 3.5).
* **The region map.** Every region that is not a free slot as a bar, in
  address order, grouped by area number under the area's name (the
  reading's, else the function-name table's on the release disk, else
  the number), with the Areas reading's age when it is stale: the bar's length is the region's length (with a floor, so the
  smallest is visible), it is filled to the region's free pointer, a tick
  marks how far the scavenger has got, and it is coloured by space type:
  new, old, copy and static, with the other types the note lists (the
  temporary levels, fixed, the extra stack) each named in the legend.
  Hover names the region: its area, origin, length, free pointer and
  type. Under the map, a table gives the regions and the words used and
  free in each space type.
* **Graphs**, on the timeline: the consing rate in words per second; cons
  work and scavenger work; map reloads per second; disk pages read and
  written per second, with disk operations. Flips are marked on each.
* **Counters.** The guest's counter block as a table of names and
  numbers, as the machine's own Peek shows it.

### 7.5 Speed

Three graphs on the timeline: steps per second, with the CADR's 5.56
million marked as a line so the ratio is read off the graph;
macroinstructions per second; and the share of steps run in compiled
microcode. Flips are marked on each, and the collector's state is named
beside them, so a dip is read against the collection that caused it. Under
the graphs, as text: the who-line's figure, the tier, whether the idle
policy is throttling, the slices sampled and the share missed.

The three series come from `RunStatus`. The flips need the Collector part,
so the Speed tab is a watch like the others.

## 8. Look and drawing

The page has two idioms, and the view uses each where it belongs.

* **The rail is hardware.** It is moulded in the monitor housing's plastic
  (`--case-face`, the same hard bevel), its labels are the maker strip's
  engraved capitals, each instrument is a small paper display in a thin
  charcoal bezel, as the screen is in its own, and its lamp is the run
  light's.
* **The view is a Lisp Machine window.** Paper, a 2 px ink border, an
  inverse label bar, the body in IBM Plex Mono at 13 px, as the other
  panels. The tabs are drawn as the command bar's items are: each boxed,
  the selected one inverse.

Charts are ink on paper: 1 px lines, square bar ends, no gradients, no
rounded corners, no animation of values. Numbers are octal where the
machine's are (addresses, register values) and decimal for counts and
shares.

Colour carries two things and nothing else.

* **Heat** runs from `--paper` (no samples) through `--latch`, the amber
  of a latched key, to `--latch-ink`, in luminance order, so it reads
  without colour vision. Amber is also the lit lamp.
* **Kind** (a frame's status, a region's space type) uses
  the keycaps' families, which the stylesheet holds: putty, charcoal,
  brick and blue-grey, with paper for free. Each kind also has its name in
  the legend and in the hover, so colour is never the only carrier.

`--failed` red is not used: on this page it means failure.

| Drawn with | What | Why |
|---|---|---|
| Canvas | The microcode map, the rail's small map, the page map, the region map | Thousands of cells or bars: each grid is written into an image of one pixel a cell (the page map two by two, its corner the dirty mark) and scaled with `image-rendering: pixelated`, as the screen is |
| SVG | Sparkline and graphs | A few hundred points, crisp at any scale, styled by the stylesheet |
| DOM | Tables, bars, the boards, the listing | Text the user can select and a screen reader can read; a bar is a styled element whose width is its share |

The page draws at the message rate, not at the display's frame rate, and
draws nothing while the document is hidden.

## 9. Focus, keys, accessibility and motion

**Focus.** The machine takes keys while the screen has the focus. The
rail's instruments and Hide never hold it: an instrument opens the view,
and Hide gives the focus back to the screen. Expand is a link in the tab
order, named "Expand the monitor"; the rail comes after the screen in the
document, as it stands right of it. The screen keeps Tab for the machine,
so from the top of the page the command bar's Monitor, before the screen,
is the keyboard's way to the view. The view takes the focus when it opens,
as the other panels do, and Close gives it back to the screen. Text in the view's
tables and listing can be selected and copied.

**The keyboard's route.** Monitor is an item of the command bar, which
comes before the screen in the tab order, and is activated as its other
items are. Opening the view puts the focus on the selected tab. Left and
Right move between tabs, Home and End go to the ends, Tab moves into the
open tab's controls, and Escape closes the view while the focus is in it.

**Roles.** The tab row is a `tablist` of `tab` buttons with one
`tabpanel`. The rail's instruments are buttons named for what they open.

**Text alternatives.** Every chart has its numbers beside it as text. The
top functions and top routines are tables and are the alternative to the
bars and the maps; the page map's legend and the region map's table carry
their counts; each graph has its latest value as text. A canvas has
`role="img"` and a label that names its three heaviest entries. Nothing in
the view is a live region: values change four times a second and must not
be announced. Pausing the machine holds the view still for reading.

**Motion.** Under `prefers-reduced-motion` messages come once a second, no
value is drawn inverse for having changed, and the lamps show values, not
duty. Nothing in the view animates under any setting.

## 10. Cost

**The budget.** With the rail shown, the machine runs at least 99% of the
steps per second it runs with nothing watched. With the view open on any
one tab, at least 97%. Both are provisional until I1 has run.

**Where the cost is.**

* Per chunk: one call of `lm_micro_pc` and one array update, against
  50,000 steps.
* Per slice: the tail call, which runs steps the machine would run in any
  case, and one snapshot of the Function part: a few reads when the pages
  are in the map, a search of the page hash table for each that is not.
* Per message: the Counts and Collector parts (about 1,300 words read),
  and the open tab's parts. The Frames part scans the page hash table,
  16,384 entries in the image, and is the heaviest.

Each is host work set against host work, so a slower host is not hurt
more.

**How it is measured (I1).** The worker's clock is too coarse to time one
sample in a page without cross-origin isolation, so the cost is measured
outside the page: `tools/web-loop.mjs` runs the page's own run loop under
Node on the shipped Listener checkpoint for a fixed number of steps, with
a null watch, with the rail's watch, and with each tab's, interleaved, and
reports the median steps per second of each, as design.md 13.3 requires of
measurements. Two workloads: the idle Listener and a compilation. The
report goes to the results repository.

**If the budget is missed.** The costly part is read less often: the
Collector part once a second, then the Function part every second slice.
If the rail's watch still costs more than 1%, the rail is off by default
and sampling runs only while the view is open.

**The page.** Drawing is on the page's thread, which also paints the
screen. A draw must not delay a frame: I4 records the longest draw on the
built page, and the bound is 4 ms.

## 11. Stops, failures and refusals

| Situation | What the view shows |
|---|---|
| The machine is paused or held | The latest readings, marked "paused"; the Lisp tab as section 7.1 says |
| The machine has stopped (`HALT`, `FAULT`, `UNIMPLEMENTED`, a finished step limit), in a chunk or in a tail call | The latest readings, marked "stopped"; the stop report is in the who-line, as for any stop |
| A new machine starts (Reset, Cold boot, Boot image) | The profile and the timeline are cleared; the page sends its watch to the new worker once it reports started |
| The PROM is running | No Lisp rows; the PROM bar is full; the processor's board as usual |
| The control store has no microload record | Every slice is missed; the Lisp, Registers and Memory tabs say the microcode is not one the profile knows; the map shows addresses without names |
| T1's module is absent | The marks, the count line and the list of words the emulator runs are absent; the Speed tab says the machine runs T0 |
| A word is not resident, unavailable or fails a check | The function-name table's name for a not-resident FEF on the release disk (section 3.4), else the kind and address for a name, "not in memory" for a listing line, the part without that row |
| A part is absent from a snapshot | Its latest valid reading, marked with its age once two seconds old |
| The probe budget of a call is spent | What was read; the rest absent |
| The collector's state is unknown | No lamp on the rail and no state line |
| The collector is off | "GC off" and Type it; nothing is typed until the user presses it |
| An `inside` message fails the page's check | The message is dropped and a notice says so once |
| A `watch` message fails the worker's check | Refused as any bad page message is |
| The view's own code throws | The page's one failure function reports it (design.md 10.3); the machine runs on |

No failure of the view stops the machine, and none is silent.

## 12. Security and licensing

The view adds one input to the worker (the watch message, checked) and one
output (the `inside` message, bounded and checked). It adds no network
request, no storage beyond two settings and no telemetry. What it shows is
the user's own machine, to the user. Its one action on the machine, Type
it, types a fixed form through the path the user's own typing takes, and
only on the user's press.

Guest memory can hold anything, including a function name crafted as
markup, a table bound that points outside memory or a structure that
points to itself. Section 3.4's bounds and the text-only insertion are the
defence; the tests of section 13 seed each attack. `src/observe/` is C
that parses untrusted structures, so it gets the gates CLAUDE.md gives
parsers: sanitizers and a fuzz target.

The microcode's routine names are System 100 data under the AGPL.
`ucode-labels.txt` is generated from the release's symbol file by the
specification role and carries its notice. The page ships it as page
material: the machine does not run it, so it has no manifest entry, and
the licences page, which links the source archive that holds the symbol
file, gives its notice (the note, section 2).

The function-name table (section 3.4) is System 100 data too, read from
the release disk, and is page material on the same terms: the table
carries its notice, and the licences page gives it with links to the
source archive and the AGPL.

## 13. Tests

Each case is paired with a seeded failure: a deliberate fault the case
must catch, so that a pass means the code ran.

**Core, native (`make check`, and under the sanitizers).**

| Case | Seeded failure |
|---|---|
| The state image saved before and after every `lm_observe` part, and after `lm_micro_pc`, is byte-identical | A test-only part that writes one register changes the image, and the comparison reports it |
| In deterministic mode, a run with a tail call after every slice and a snapshot at each reaches the same state image at the same step count as a plain run, under T0 and under T1 | A tail call whose steps the count misses gives a different image |
| `lm_micro_pc` after a `BUDGET` stop equals the CPU record's `upc` in a state image saved there, and reports the PROM while the PROM is the fetch source | The stop record's address, which is 0 after a `BUDGET` stop, fails the comparison |
| I7: over one window, the micro-PCs sampled at `BUDGET` stops are not zero, take more than one value, and are distributed as T0's exact `steps_by_address` counts, under T0 and under T1 | A sampler that reads the stop record gives all zeros; one that samples at boundaries gives one value |
| At recorded boundaries of a reference run, the Function part equals the kind, address and macro PC the note's experiment records | A fixture with one expected value altered fails |
| The Function, Collector, Frames, Areas and Listing parts are absent at a stop that is not a boundary, with no microload record, and in the PROM | A snapshot forced to read there returns a row |
| The reader answers "not resident" for a page in neither place, and unavailable for an address beyond memory, for a frame a partial image does not record, and for guest table bounds that fail the note's checks | Each check removed in turn reads outside the array under AddressSanitizer |
| A page hash table with no empty slot ends the search at the cap, and a call whose searches exceed the probe budget returns what it read | With the cap removed the case exceeds its step limit |
| A listing names a call's operand whose symbol is resident, keeps the slot form for one not resident, for a value cell and for a name past 64 characters, and keeps it for every operand once the names' budget is spent; a NULL namer prints the slot form byte for byte | A namer without its own bound spends the probes in the search's cap, past the names' budget |
| Names: a name over the bound is cut, a list over the bound is cut, a pointer chain that returns to itself ends, a word that is not a string header is absent | Each bound removed in turn runs past a guard page or exceeds the case's step limit |
| The Collector and Frames parts against the Listener checkpoint: the region counts by type and the page counts by swap status the note's experiment records | A fixture with one region's type altered fails |
| The record is cut at a whole row and marked when the buffer is short, and a buffer filled with a pattern beforehand shows none of it in the record | A writer that copies a structure leaves pattern bytes in its padding |
| Fuzzing: every part over arbitrary memory, map and A-memory contents, with finite limits | A planted out-of-bounds read is found from the fuzz target's seed corpus |

**Worker and page units (`make check-web`).**

| Case | Seeded failure |
|---|---|
| Decay follows running time: a function sampled and then never again leaves the top list after running time passes, and keeps its share across a hold | A profile that decays per message fades across the hold |
| The function map never exceeds its bound, dropping the lightest | 10,000 distinct addresses with the bound removed exceed it |
| The run loop makes no added call with a null watch; with a watch it calls `lm_micro_pc` once per chunk and makes one tail call per slice; held, it makes none | A loop built with the sampler always on fails the first count |
| The tail call: `BOUNDARY` adds a sample, `BUDGET` adds to `missed` and to no function, any other status ends the run with its report; its steps are in the slice's count; a step limit with fewer steps left shortens it and one with none skips it | A tail call outside the loop's handling runs past the limit and swallows a `FAULT` |
| The watch is null when the document is hidden, whatever is shown; otherwise it names the rail or the open tab | A watch computed without the visibility input fails the hidden case |
| A flip is marked once when the generation number changes, also when the reading before it already showed the flip's oldspace or showed a collection in progress; when the generation word is absent, once when a collection comes to be in progress; not when a free region becomes new or copy | A rule that marks any change of space type marks the consing case; a rule taking either change marks a reading between `%GC-FLIP` and the increment twice |
| `%COUNT-CONS-WORK` and `%COUNT-SCAVENGER-WORK` draw no point over an interval in which they decrease, the generation number changes, or scavenger work reads 2^31 - 1 | The wrapping rule draws a rate of about 4 x 10^9 at every flip |
| The collector's state: unknown, off, idle, scavenging; progress from the scavenge-enabled regions only; consing ignores a free pointer that falls | A mapping that defaults to idle fails the unknown case |
| A counter that wraps between two readings gives the small positive rate | A plain subtraction gives a negative rate |
| The timeline keeps its points across a hold and draws no segment over it; the first reading after a break gives no point | A timeline that joins points draws the segment |
| Type it is shown only for the state off; pressing it calls the typing path once with `(si:gc-on)`; drawing the view never calls it | A renderer that types as it draws fails |
| A pinned listing whose name changes is released | A pin that compares addresses only keeps the wrong function |
| A kept name is replaced by a different name for the address and cleared by a flip | A cache that never clears shows the old name after the flip |
| The watch checker refuses an unknown tab and a non-numeric selection; the `inside` checker refuses a weight array of the wrong length and more rows than the bound | Each malformed message passes a checker with that test removed |
| Spare room: no rail at 1280 by 900 and at 375 by 667, a rail at 1600 by 900; the answer is the same whether or not the rail is shown | A function that reads the narrowed area's width changes its answer |
| A function name that is markup is shown as its characters | A renderer that sets markup creates an element |

**Browser (`make check-web-browser`, `tests/browser/`).**

| Case | Seeded failure |
|---|---|
| 1600 by 900, 1920 by 1080 and 2560 by 1440: the rail is shown right of the screen, the shift keys stand left of the screen and the command keys right of it, Expand opens the view from the keyboard, and the screen's size equals its size with the rail hidden; after Hide the screen has the focus and a typed key reaches the machine (the test hook reports it) | With the rail's width doubled by a test style, the screen shrinks |
| 1280 by 900: no rail; Monitor opens the view over the console, inside the window; the screen's size is the same before, during and after; Close gives the screen the focus | A view laid out as a grid column changes the screen's size |
| 375 by 667: no rail; Menu holds Monitor; the view opens; the five tabs are in one row with their short labels and full accessible names; the document does not scroll sideways | With the full labels forced, the row overflows |
| While the machine runs, the rail, each instrument and the screen keep their place and size across several messages | An instrument sized by its content grows and shrinks as functions come and go |
| Sampling stops when nothing is shown: with the view open, `samples` rises between two messages; after the view and the rail are closed no message arrives for two intervals; when the view reopens, the first message's `samples` equals the last before closing. The same with the document hidden | The first assertion proves the count is live; a page that never sends the null watch fails the equality |
| Under reduced motion, messages arrive a second apart | With `slow` ignored they arrive four a second |
| Tabs: roles and names are present; Left and Right move the selection; Escape closes the view; each canvas has a label; text in the functions table can be selected | A tab row built from plain links fails the role query |
| The shipped machine: the rail's lamp reads "GC off", and the Memory tab shows Type it and has typed nothing | A view that types on opening changes the screen's digest |

The test hook reports the latest `inside` message's `samples` and the
number of messages received, and nothing more of the view.

## 14. Order of building

Each part is whole when it lands: its readings, its tab, its tests. The
order follows what each part depends on.

1. **The rail, Speed and the Lisp profile.** The rail and the spare-room
   function; the watch message; `lm_micro_pc`; the tail call; `lm_observe`
   with the Function part and the reader; the timeline; the Speed tab's
   three graphs; the Lisp tab's table; the rail's Speed and Now running.
   I1, I3 and I5 run here.
2. **Microcode.** The map, the rail's small map, the top routines and the
   words the emulator runs, with `ucode-labels.txt`. I2 and I7 run here.
3. **Registers and Memory.** The two boards; the Counts, Collector, Frames
   and Areas parts; the page map, the region map, the collector's line and
   Type it, the graphs and counters; the rail's lamp; the flips on every
   graph. I6 and I8 run here.
4. **The listing.** The Listing part, the disassembly with its bars, the
   pin, and the exact paused view.

Parts 2 to 4 do not depend on each other.

## 15. Provisional values and the experiments that close them

| Value | Provisional | Closed by | If it cannot be answered |
|---|---|---|---|
| Sampling cost | Under 1% with the rail, under 3% with a tab | I1: `tools/web-loop.mjs` with and without a watch, interleaved, medians, two workloads | The rail is off by default; sampling runs only while the view is open |
| Fixed chunk length | Does not distort the map | I2: the idle Listener's sampled map against T0's exact `steps_by_address` counts of the same window | Chunk lengths are varied |
| Names | Enough of the top functions are named, with names kept once read | I3: the share of the top 32 functions named, idle and compiling, after one minute | Kind and address are shown; a table of the shipped world's function names is the next step and is not designed here |
| Rail width, and the windows that get a rail | 248 px; about 16:9 and wider | I4: the built page at the sizes of section 5.2, with the longest draw recorded | The spare-room rule holds whatever the width; the rail is narrowed to 220 px |
| The tail call's steps | 4,096; few slices missed | I5: the distribution of steps to the next boundary and the missed share, idle and compiling | 4,096 stands and the "(microcode)" row shows the share |
| The probe budget and the parts' rates | 32,768 probes a call, of them at most 4,096 for one listing's callee names; Collector every message; frames and areas once a second | I6: the time of each part on the checkpoint and under a compilation | Frames and areas are read every four seconds |
| `BUDGET`-stop samples under T1 | Stand for the steps taken | I7: section 13's comparison with T0's exact counts | The map carries the caption of section 3.2 |
| The collector at a flip | Confirmed by I8 (the note, 4a), with the flip taken from the generation number and the work counters' resets (section 3.5) | I8: the note's run, `(si:gc-on)` and a consing loop from the checkpoint | Closed |
| Decay | Halves in 4 seconds of running time | By eye, on the page | 4 seconds stands |

## 16. Open decisions

1. **The tab labels on a phone.** Five full names do not fit one row at
   375 px. The choices are short labels (Micro, Regs), two rows, or icons.
   *Recommendation:* short labels with full accessible names. Two rows
   take 44 px from a short screen, and icons need a legend.
2. **The view's size on a desktop.** The other panels are 46 em wide,
   which holds the map or the table beside it but not both. *Recommendation:*
   72 em, so the map stands beside its routines and the listing beside the
   functions.
