# Machine observation from the host

Question: what live machine state the page's "Inside" view can show,
read passively and read-only through one core export at the end of a
slice: the current Lisp function and macro PC, the micro-PC, a register
set, paging and meter counters, and a disassembly of the current
function. For each, where the value lives, its format, when it means
something, and what is shown when it is unavailable.

Sources (spec role): microcode 323's symbol table `sys/ubin/ucadr.sym`
(`docs/source-map.md`), `sys/ucadr/uc-macrocode.lisp`,
`uc-call-return.lisp`, `uc-page-fault.lisp`, `sys/cold/qcom.lisp`,
`sys/sys/pack4.lisp`, `sys/window/peek.lisp`; the profile tables
`profiles/100/strata/` (`ucode.dl`, `word.dl`, `objects.dl`, `fef.dl`,
`isa.dl`); `docs/reference.md` (Boundary, State and digest),
`docs/microcode-engine.md` 7.1, `docs/state-contract.md` 3.2-3.6.
Numbers are octal unless marked decimal.

## When a sample means something

A slice of `lm_run` ends at a `BUDGET` stop (the step budget ran out,
anywhere in the microcode) or at a `BOUNDARY` stop (the next step is the
DISPATCH through `OPDTB`, D-memory 2300; engine 7.1). The macro-level
values below (function, macro PC, frame) are consistent only at a
`BOUNDARY` stop: there "the previous instruction has finished and
nothing of the next has run" (`docs/reference.md`, Boundary). At a
`BUDGET` stop LC can be part-way through an advance, M-AP part-way
through building or popping a frame (`uc-call-return` 580-600; LC is
restored at 688-689),
and the page tables part-way through an update (`uc-page-fault`
972-1027). A host that wants a function sample therefore:

1. runs the frame's slice as usual (`boundary` 0);
2. then makes one short tail call, `lm_run` with `boundary` = `icount` +
   1 and a small host-fixed budget (a macroinstruction takes tens to a
   few thousand steps);
3. samples only if that call stops `BOUNDARY`. A `BUDGET` return, or no
   budget left for the tail call, gives no function sample that frame.

Counters (section 4) are meaningful at either stop; the per-frame page
state is consistent only at a `BOUNDARY` stop, like the page tables.

## 1. Current function and macro PC

| Value | Where | Format |
|---|---|---|
| `pc` | LC (CPU record offset 88) minus 2 | the virtual byte address of the instruction being dispatched: word `pc >> 2`, halfword `(pc >> 1) & 1` (`docs/reference.md`) |
| frame | M-AP, M 21 (`ucode.dl` `ucode_microload_mcr1_m_ap`) | bits 9-0: the PDL buffer index of the current frame's function slot |
| function | PDL buffer word at M-AP | a Lisp word: data type bits 29-25, pointer bits 24-0 (`word.dl` `%%Q-DATA-TYPE` 3105, `%%Q-POINTER` 0031); an address is the low 24 bits |
| frame address | A 431 + ((M-AP - A 432) mod 1024) | virtual, as `fp` of the boundary record (`docs/reference.md`) |

The function slot is the word at `M-AP` itself: `QLLV` reads it through
`PDL-INDEX` = M-AP and takes its pointer as the FEF's address
(`uc-call-return` 590-594). The microcode saves the macro PC as a
halfword offset from the FEF, `(LC - 4 * FEF) >> 1` (594), so the PC
the view shows is `(pc - 4 * FEF) / 2` halfwords from the FEF's start,
the unit the disassembler prints.

**From the function to a name.** The function word's data type selects:

| Type (`word.dl`, codes decimal) | Name |
|---|---|
| `DTP-FEF-POINTER` (16) | word 2 of the FEF, `%FEFHI-FCTN-NAME` (`fef.dl` `fef_header_words`): a symbol (`DTP-SYMBOL`, 3) or a list such as `(:METHOD flavor op)` (`DTP-LIST`, 14) |
| `DTP-U-ENTRY` (15) | a microcoded function; its name is in `MICRO-CODE-ENTRY-NAME-AREA` (`qcom` 255; A 414 holds the area's address) at the entry's index. Provisional (see Results) |
| other callables (`DTP-CLOSURE` 20, `DTP-ENTITY` 25, `DTP-INSTANCE` 23, `DTP-SELECT-METHOD` 22, `DTP-ARRAY-POINTER` 17, `DTP-STACK-GROUP` 19) | the type's name; no further walk |

A symbol is five words (`objects.dl` `objects_symbol_words`): word 0 a
`DTP-SYMBOL-HEADER` whose pointer is the print name's array header
(`objects_symbol_cells_print_name`), word 2 the function cell, word 4
the package. The print name is an `ART-STRING`: header bits 9-0 the
length (`%%ARRAY-INDEX-LENGTH-IF-SHORT` 0012, `qcom` 616) unless bit 11
(`%%ARRAY-LONG-LENGTH-FLAG` 1301, 614) is set, when the next word's
pointer is the length and the characters start one word later;
character i is byte i mod 4 of data word i div 4, least significant
first (`objects_strings`). Before reading characters the walk checks that
the header is a `DTP-ARRAY-HEADER` whose array type field (bits 23-19,
`%%ARRAY-TYPE-FIELD`, `qcom` 609) is `ART-STRING`, with one dimension
and not displaced, the rule the object reader's print-name decoder
(`lm_obj_print_name`) applies and the observation reader reuses;
anything else shows `...`. A list name is printed by following at most
a few conses; past that, or for any word the walk cannot read, the view
shows `...`.

**Package prefix.** Word 4 of a symbol is the package, a `DTP-ARRAY-POINTER`
to a named structure with an array leader (`pack4` 69); `PKG-NAME` is a
leader slot (`pack4` 78). Reaching it is three more reads and one more
string, so it is cheap when resident. Which leader index holds
`PKG-NAME` (the `:NAMED` option takes a leader slot) is provisional.
The view may omit the prefix; nothing else depends on it.

**Virtual to physical.** The host reads physical memory only, through
the core. A virtual address `v` (the low 24 bits of a pointer) is translated in two steps:

1. The hardware map (state contract 1.1, 3.4): level-1 entry
   `l1 = L1[v[23-13]]`, level-2 entry `e = L2[l1 * 32 + v[12-8]]`. If
   bit 23 of `e` (read access) is set, the physical address is
   `e[13-0] * 256 + v[7-0]` (`uc-page-fault` 29,
   `MAP-PHYSICAL-PAGE-NUMBER`; 38, `MAP-HARDWARE-READ-ACCESS`).
2. Otherwise the page hash table, which lists every page in core; the
   hardware map is only a cache of it. Its virtual address is A 376
   (`A-V-PAGE-TABLE-AREA`), its length in words A 306
   (`A-PHT-INDEX-LIMIT`), its hash mask A 305 (`A-PHT-INDEX-MASK`). The
   hash (`COMPUTE-PAGE-HASH`, `uc-page-fault` 681-690) is
   `h = ((v[23-4] AND NOT 17) XOR v[23-14]) AND A305`, less A306 if at
   or above it. Entries are two words; the search (`SEARCH-PAGE-HASH-TABLE`,
   661-675) probes `h`, `h + 2`, ... wrapping at A306, and stops at the
   first entry whose valid bit (word 1 bit 6) is clear: the page is not
   in core. An entry matches when word 1 bits 23-8 equal `v[23-8]`
   (`PHT1-VIRTUAL-PAGE-NUMBER`, 63); its word 2 bits 13-0 are the
   physical page (`PHT2-PHYSICAL-PAGE-NUMBER`, 76).

The page hash table and the physical page data (A 377) lie in wired
areas whose virtual address equals their physical address (experiment
below), so the host reads them directly. A 305, A 306, A 376, A 377 and
A 311 are guest-writable, so they bound nothing: the host checks them
before use (A 306 even and at most two entries, four words, a
configured frame; A 305 even and below twice A 306, since the image's
mask 177776 exceeds its length 100000 and the hash subtracts A 306
once; the tables inside physical memory) and caps the
probes with a host constant (16,384 decimal, the entries the
experiment found). The cap also covers a slice that ends mid-update
(`PHTDEL`, `uc-page-fault` 981-1027), when the table need not hold an
empty slot where a search expects one. A physical address at or above
the configured memory is unavailable: the observation reads only the
core's physical memory array and never routes an address to the bus
or a device. A page whose map status is 5 (PDL buffer) may be stale in
memory, its live words in the PDL buffer.

That the page hash table lists every page in core, so that a page in
neither is on disk, is provisional (see Results).

**Not resident.** When a word the walk needs is in neither the map nor
the page hash table, it is on disk and the name is unavailable: the
view shows the function's type and address, as `FEF 12330075`, and the
PC. It never asks the guest to fetch the page.

## 2. Micro-PC

At a `BOUNDARY` stop `upc` is always the address of the DISPATCH
through `OPDTB`: 166 (`QMLP` + 2) in the main loop, 207 (`DMLP-1`) in
the debug loop, 224 (`SINGLE-STEP` + 4) when single-stepping
(`docs/reference.md`, Boundary; `uc-macrocode` 9-60). It tells only
which of the three loops runs. The SPC stack at a boundary holds the
main loop's return only as a stale word above the pointer: the POPJ
that entered `QMLP` popped it, and the dispatch's XCT-NEXT word pushes
it again (`A-MAIN-DISPATCH`, A 533, `uc-macrocode` 13) only after the
stop. The stack says nothing about the work done. Boundary sampling of `upc` is useless for
a heat map.

What is meaningful: `upc` at `BUDGET` stops. A budget runs out at an
arbitrary step, so `upc` there samples where the microcode spends its
steps. T1 leaves exactly T0's state at every point control can leave
compiled code (engine 3), so a `BUDGET` stop under T1 reports the same
`upc` T0 would at that step, but under T1 the budget runs out only
where compiled code returns control, so samples cluster there.
Provisional: the experiment that confirms an unbiased profile is a
T0 run that histograms `upc` over every step of a fixed window and
compares it with `BUDGET` samples of the same window. If it is not run,
the view labels the map a sample, not a profile.

**Names.** `ucadr.sym` lists 2,264 `I-MEM` symbols (2,221 distinct
addresses) for microcode 323, with A-MEM and M-MEM variables (382, 30).
Each line is `NAME MEMORY ADDRESS`. A table mapping a micro-PC to the
nearest `I-MEM` label at or below it (`QMLP`, `PGF-R-I` 23531, `TRAP`
25434, `INTR` 25455, ...) is a pure function of the file and is
reproducible as a page asset: sort the `I-MEM` lines by address,
keep the first name of each address in file order (the file is
pinned by its digest, so the order is fixed). The spec role generates
it with the existing symbol-file reader (`docs/source-map.md`) as a
profile table; the implementation consumes that table and never reads
the symbol file. The file is AGPL System 100 data
(`sources.lock`, `docs/source-map.md` digest `9071decf16fa8f11`). The
generated table is a machine asset only if the machine uses it; the
view only displays it, so it is page material and needs the System 100
AGPL notice the page already gives its System 100 material: the
licence list (`web/licenses.html`), which links the source archive
(where `ucadr.sym` is the corresponding source) and
`assets/COPYING.AGPL-3.0.txt`. The table belongs to the
microload's digest (`ucode.dl` `ucode_microloads` key); the view uses
it only when the running control store's digest matches.

## 3. Registers

State contract 3.2 names where each lives in the CPU record; at the
boundary column, "yes" means the value is a fact of the macro machine at
a `BOUNDARY` stop.

| Register | CPU record | At a boundary |
|---|---|---|
| `upc` | 96 | one of 166, 207, 224 (section 2) |
| LC | 88 | yes: `pc` + 2 |
| `intctl` | 92 | yes: bits 29-26 byte mode, bus reset, interrupt enable, sequence-break request (machine contract 1, `cadr.dl` `interrupt_control` `register`; bit 26 read by `uc-macrocode` 16) |
| PDL pointer | 104 | yes: `sp`, the top of the stack, converted with A 431, A 432 |
| M-AP | M-memory, 256 + 4 * 21 | yes: the frame (section 1) |
| PDL index | 106 | no: a microcode temporary |
| SPC pointer, stack | 108, 128 | no (section 2) |
| VMA, MD | 76, 80 | partly: they hold the last memory cycle, normally the instruction fetch the dispatch consumed |
| Q | 72 | no: an ALU temporary |
| `M-INST-BUFFER` | M 31 | yes: the instruction word, halfword selected by `pc` bit 1 |
| `M-FLAGS` | M 26 | yes: the macro machine's flags (`ucadr.sym` 578), saved into the frame by `QLLV` (600) |
| `A-QCSTKG` | A 46 | yes: the current stack group (`ucadr.sym` 253) |

## 4. Memory and paging

**Per physical page.** The physical page data (`PHYSICAL-PAGE-DATA`,
`qcom` 234: "GC-DATA,,PHT-INDEX") is one word per frame at A 377, up to
A 311 (`A-V-PHYSICAL-PAGE-DATA-END`). Its low 16 bits are the word
offset of the frame's page hash table entry from A 376, an even value
(`PHTDEL6` deposits `M-B` - A 376 there, `uc-page-fault` 1009-1015); a freed frame's word is -1
(`COREFOUND2`, `uc-page-fault` 972-976). The entry gives:

| Field | Bits | Meaning |
|---|---|---|
| valid | word 1 bit 6 | slot occupied (`qcom` 818) |
| swap status | word 1 bits 2-0 | 1 normal, 2 flushable, 3 prepaged, 4 age trap, 5 wired (`qcom` 807-813) |
| age | word 1 bits 4-3 | laps aged (`qcom` 814) |
| modified | word 1 bit 5 | modified but not recorded in the map status (`qcom` 815) |
| virtual page | word 1 bits 23-8 | 177777 marks a dummy entry for a free frame (`qcom` 804-805) |
| map status | word 2 bits 22-20 | 2 read-only, 3 read/write not modified, 4 read/write modified, 5 PDL buffer (`qcom` 824-831) |

A frame is dirty when the modified bit is set or the map status is 4.

**Counters.** The A-memory counter block runs from A 146
(`A-COUNTER-BLOCK-BASE`) to A 214 (`A-TIMESTAMPED-OUTPUT-COUNT-2`, the
last block symbol in `ucadr.sym`); its words are, in order, the first
39 decimal names of `A-MEMORY-COUNTER-BLOCK-NAMES` (`qcom` 1054-1103), the list Peek's
Counters mode (`%`) shows (`peek.lisp` 317-327). They are raw 32-bit
words, not tagged fixnums. The list's last three names have no word in
microcode 323: A 215-217 are `A-TEM1` to `A-TEM3`, temporaries, and the
view does not show them. Those worth graphing:

| A | Name | Use |
|---|---|---|
| 146 | `%COUNT-FIRST-LEVEL-MAP-RELOADS` | map cache misses |
| 147 | `%COUNT-SECOND-LEVEL-MAP-RELOADS` | map cache misses |
| 150-152 | `%COUNT-PDL-BUFFER-READ-FAULTS`, `-WRITE-`, `-MEMORY-` | PDL buffer traffic |
| 153 | `%COUNT-DISK-PAGE-READS` | pages read: page faults that went to disk |
| 154 | `%COUNT-DISK-PAGE-WRITES` | pages written |
| 156 | `%COUNT-FRESH-PAGES` | pages created in core |
| 157, 160 | `%COUNT-AGED-PAGES`, `%COUNT-AGE-FLUSHED-PAGES` | the ager |
| 166, 167 | `%COUNT-CONS-WORK`, `%COUNT-SCAVENGER-WORK` | GC: consing and scavenging |
| 173, 174 | `%COUNT-FINDCORE-STEPS`, `-EMERGENCIES` | memory pressure |
| 176, 177 | `%COUNT-DISK-PAGE-READ-OPERATIONS`, `-WRITE-` | disk transfers |
| 205 | `%DISK-WAIT-TIME` | microseconds waited for the disk |

Also in the block but not counters: 170 `%TV-CLOCK-RATE`, 171
`%AGING-DEPTH`, 204 `%DISK-ERROR-LOG-POINTER`, 210
`%LOWEST-DIRECT-VIRTUAL-ADDRESS`; 211-214 are timed-output and Lambda
words. A GC flip has no A-memory counter; the view shows scavenger
activity as the change of A 167 and `A-SCAV-REGION` (A 265) and the GC
switches at A 135. A flip count would need Lisp state; it is out of
scope.

## 4a. The garbage collector

Sources: `sys/sys2/gc.lisp`, `sys/cold/qcom.lisp` (`A-MEMORY-LOCATION-NAMES`
993-1003, region bits 96-120, system communication area 160-169),
`ucadr.sym`. Lisp booleans in A memory are symbols: A 142 holds NIL
(`DTP-SYMBOL` 0) and A 143 holds T (`DTP-SYMBOL` 5) in the image.

**On or off.** The Lisp variable `SI:GC-ON` says whether automatic GC is
on; it starts NIL (`gc.lisp` 578). `GC-ON` (581-614) enables the GC
process and sets `INHIBIT-SCAVENGING-FLAG` to NIL; `GC-OFF` (616 on)
undoes both. `GC-ON` is a symbol's value cell, which the host cannot
find without a symbol lookup, so the host reads the A-memory proxy:

| A | Name | Meaning |
|---|---|---|
| 64 | `A-INHIBIT-SCAVENGING-FLAG` | non-NIL: the scavenger is off (`qcom` 993) |
| 71 | `A-REGION-CONS-ALARM` | fixnum, counts new regions made (`qcom` 999) |
| 72 | `A-PAGE-CONS-ALARM` | fixnum, counts pages given to regions (`qcom` 1000) |
| 73 | `A-GC-FLIP-READY` | non-NIL: no pointers to oldspace remain, a flip may happen (`qcom` 1001; `gc.lisp` 88-90) |
| 75 | `A-SCAVENGER-WS-ENABLE` | the scavenger working-set option (`qcom` 1003) |
| 135 | `A-GC-SWITCHES` | `%GC-SWITCHES` |

In the checkpoint A 64 and A 73 are T: the scavenger is off and no
oldspace exists, so the shipped Listener does not run the GC (GC off
by default). Turning it on is the user's `(si:gc-on)`, which may ask
questions first when free space is short (581-605).

**Flip.** `%GC-FLIP` turns newspace into oldspace (`gc.lisp` 151);
then A 73 is NIL until the scavenger has cleaned up, and the GC
process waits for it to become non-NIL again (551). The host sees a
flip as A 73 going from T to NIL, and as oldspace regions appearing in
the region tables. The flip count is `%GC-GENERATION-NUMBER`,
"incremented at each flip" (`gc.lisp` 65-67), kept in the system
communication area at index 9 (`qcom` 169), whose base is A 367
(virtual 400): word 411. It reads fixnum 0 in the image. Verified
(experiment, below): word 411 is the counter; it reads 0, 1 and 2
across the run's two flips.

`GC-FLIP-NOW` runs `%GC-FLIP` (`gc.lisp` 151), then deallocates the
ends of the oldspace regions (152-156), and only then increments the
generation number (157). A reading taken in that window sees the
oldspace regions and A 73 NIL with the old generation number; the next
reading sees the new one. Oldspace is reclaimed (its regions become
free, or new or copy when reused) by `GC-RECLAIM-OLDSPACE` after A 73
is T again (551-554), so a reading can see A 73 T with oldspace still
present: the scavenger is done, the regions not yet freed. Only word
411 changing marks every flip once whatever the interval between
readings; A 73 and oldspace each miss or split a flip in one of these
windows.

**Scavenger.** A 262 `A-SCAV-PTR`, 263 `A-SCAV-COUNT`, 264
`A-SCAV-SKIP`, 265 `A-SCAV-REGION`, 266 `A-SCAV-REGION-ORIGIN` and 267
`A-SCAV-PDL-BASE` are its working registers (`ucadr.sym`); all are 0 in
the image. The per-region progress is the region GC pointer table
(A 401, `A-V-REGION-GC-POINTER`): the region scavenges from its origin
up to its free pointer, and the GC pointer is how far it has got. The
total left is the sum over regions whose scavenge-enable bit is set
of free pointer less GC pointer. The work done is A 167
(`%COUNT-SCAVENGER-WORK`) and the consing that drives it A 166
(`%COUNT-CONS-WORK`). The GC pointer is an offset from the region's origin, stored as a
fixnum: when the scavenger finishes an object it
writes there `A-SCAV-PTR` plus `A-SCAV-SKIP` less
`A-SCAV-REGION-ORIGIN`, the offset past the object
(`uc-storage-allocation` 425-432). A 166 and A 167 are
`A-CONS-WORK-DONE` and `A-SCAV-WORK-DONE` in `ucadr.sym`.
The total left is the guest's own measure (`GET-DIRECT-GC-WORK-REMAINING`,
`gc.lisp` 214-224). A 166 and A 167 are raw 32-bit words, not fixnums
(`uc-parameters` 818-819), and are not monotonic: `%GC-FLIP` sets both
to 0 (`uc-storage-allocation` 1556-1557), and when the scavenger finds
nothing left to scavenge it sets A 73 T and A 167 to 2^31 - 1, "maximum
possible" (490-492), until the next flip. Between flips A 167 follows
A 166 closely, since consing drives the scavenger (380-381).
Provisional: the meaning of A 263 and 264 (named only).

**Regions.** Five parallel tables, one word per region, indexed by
region number; their virtual addresses are A-memory words:

| A | Table | Word |
|---|---|---|
| 372 | `REGION-ORIGIN` | fixnum, the region's first virtual address |
| 373 | `REGION-LENGTH` | fixnum, its length in words |
| 374 | `REGION-BITS` | fixnum: bits 12-9 the space type (`%%REGION-SPACE-TYPE` 1104), bit 8 scavenge enable (1001), bits 4-0 swap-in quantum (`qcom` 96-120) |
| 375 | `REGION-FREE-POINTER` | fixnum, words used, relative to the origin |
| 401 | `REGION-GC-POINTER` | fixnum, the scavenger's progress (above) |

Space types (octal): 0 free slot, 1 old, 2 new, 3-10 temporary new
levels, 11 static, 12 fixed, 13 extra PDL, 14 copy. A region's fill is
free pointer over length.

**Areas.** Like the region tables, A 402 (`REGION-LIST-THREAD`), A 403
(`AREA-NAME`) and A 404 (`AREA-REGION-LIST`) are fixnums whose pointer
is the table's first word, entry n at that address + n, with no array
header before it (`uc-parameters` 1037-1066: area origin pointers in
area order; `qcom` 221-243 the area order). In the checkpoint they are
126400, 127000 and 127400; the word before 127000 is region 377's
thread word, not a header. Each table has 400 entries (256 decimal),
indexed 0 to `SIZE-OF-AREA-ARRAYS` 377 (`qcom` 790): region numbers
for the thread, area numbers for the other two, so an area number above
377 is not an area.

An area's regions are chained from `AREA-REGION-LIST` through
`REGION-LIST-THREAD`. Every thread word is a fixnum (data type 5, bits
29-25). In a live region it is the next region's number, or at the
chain's end the most negative fixnum + the area number: the cold load
writes `little-fixnum` + n (`coldut` 288, 425), and with the 25-bit
pointer field (`%%Q-POINTER` 0031, `qcom` 54) that is the pointer
2^24 + n, bit 24 being the fixnum's sign (`%%Q-BOXED-SIGN-BIT` 3001,
`qcom` 52). The sources' "1_23. + area#" (`qcom` 241, `uc-parameters`
1062) is stale; the system's own walks stop at a negative thread word
(`describe` 526, `qrand` 1383). So the end test is a negative fixnum,
and the area is the pointer's low 24 bits (equivalently the value +
2^24), at most 377. Free region slots (space type 0) are threaded
through the same table as a free list from `%SYS-COM-FREE-REGION#-LIST`
(system communication word 15), ending at fixnum 0 (`qcom` 176,
`coldut` 1107-1109): a free slot's chain leads to region 0 and so
to area 0's end, and names no area. Free area numbers are threaded
the same way through `AREA-REGION-LIST` from word 14, and their
`AREA-NAME` is `NIL`.

`AREA-NAME` entry n is a `DTP-SYMBOL` word (data type 3; the cdr code
varies and is ignored) naming area n, or `NIL` for a free area number.
The table is in a pageable area (the wired areas end with
`ADDRESS-SPACE-MAP`, `qcom` 239), and in the Listener checkpoint its
page, virtual page 256, is in neither the map nor the page hash table:
the names are not resident there, so a reader that reads only resident
memory shows no area names in that image. The band's copy holds them:
area 0 `RESIDENT-SYMBOL-AREA` through area 67 `COMPILATION-AREA-1`,
and `NIL` from 70 to 377.

Read from the checkpoint (`webcadr-results/areas/listener-dump.txt`,
by `areas/dump.mjs`) and the shipped disk's band LOD2
(`areas/band-area-names.txt`, by `areas/band-names.rb`): 56 areas in
use (0-67), free-area head 70, free-region head 157; areas 0-37 each
one fixed region n whose thread word is 2^24 + n; area 40 (working
storage) 14 regions from 152 to 40; every one of the 111 live regions
ends at the 2^24 + its area; the 145 free slots chain 157, ..., 377,
then 0. In the image the region tables
are at 3400, 4000, 4400, 5000 and 126000, each 400 words (256 decimal
regions), all resident; region 0 has origin 0, length 400, free
pointer 12, type fixed. The count of regions by type is free 145, new
39, static 39, fixed 31, extra PDL 1, copy 1 (decimal), and no
oldspace. Consing rate per region is the change of its free pointer
between samples; the machine-wide rate is A 166 and A 72.

**Transport.** The transporter (oldspace references) has no counter in
System 100: the counter block has none, and A memory names none. While
it runs, bit 16 of `M-FLAGS` (M 26) is set (`%%M-FLAGS-TRANSPORT`
2001, `qcom` 494), and bit 15 while the scavenger runs
(`%%M-FLAGS-SCAVENGE` 1701, 493). At a `BOUNDARY` stop both are clear,
so neither is a useful sample; a transport count is not observable.

**Experiment (I8).** Run with the page's wasm core in Node
(`webcadr-results/i8/i8-run.mjs`, data `i8/p1.jsonl` to `p4.jsonl` and
screen images `p1.png` to `p4.png`), from the shipped Listener
checkpoint, wall-clock time, the Collector and Counts parts read at a
macroinstruction boundary every 1 to 4 million boundaries. Typed:
`(si:gc-on)`; it asked "Try garbage collecting after all?" (answered
Y) and "Set SI:GC-RECLAIM-IMMEDIATELY to get a better chance?"
(answered N, so the collection is incremental); then
`(dotimes (i 200000) (make-list 10))`. Observed, boundaries counted
from the checkpoint's 225,000,000:

- Before the answers: A 64 T, A 73 T, word 411 fixnum 0, no oldspace;
  fixed 31, static 39, new 39, free 145, copy 1, extra PDL 1; A 166
  5,641, A 167 0; 55 regions scavenge-enabled, their GC pointers 0.
- First flip, within 1 million boundaries of the N, before the loop
  was typed (free space was already short, so the GC process flipped
  at once): in one interval A 64 T to NIL, A 73 T to NIL, word 411 0
  to 1, 39 regions new to old and the copy region old, 10 free regions
  to copy and 5 free to new. A 166 and A 167 read 70,926 and 75,516.
- While scavenging: progress (GC pointers over free pointers of the
  scavenge-enabled regions) rose from 0.034 to 0.199 over 20 million
  boundaries of idle Listener, and from 0.21 to 0.95 over the next
  60 million with the loop consing; A 166 and A 167 rose together
  (4,779,862 and 4,796,923 at the last such reading). Free regions
  became new or copy 18 times between readings with no flip.
- Scavenge done: one reading with A 73 T, A 167 2,147,483,647, every
  scavenge-enabled region's GC pointer equal to its free pointer, and
  the 40 oldspace regions still present.
- Second flip, the next interval: word 411 1 to 2, A 73 NIL again, A
  166 and A 167 reset (262,656 and 262,680); oldspace reclaimed (22
  regions to free, 10 to copy, 5 to new) and 28 regions turned old (19
  copy, 9 new).

A 72 is not in the Counts part and was not read.

## 5. Disassembly of the current function

The opcode facts are in `profiles/100/strata/isa.dl` (formats and
opcode tables, read by `lm disasm`) and the FEF layout in `fef.dl`
(`fef_header_words`, `fef_header_fields`). The extra facts are in the
FEF's first words:

- Word 0 (`%FEFHI-IPC`), a header: bits 14-0 (`%%FEFH-PC`, `fef.dl`) the
  first instruction as a halfword offset from the FEF; bits 14-1
  (`%%FEFH-PC-IN-WORDS`, `objects.dl`) the boxed words, which are the
  header, the special-variable pointers, the argument description and
  the constants.
- Word 1 (`%FEFHI-STORAGE-LENGTH`): pointer field, the FEF's length in
  words. Instructions run from halfword `%%FEFH-PC` to twice the
  length.
- The constants area is the boxed words between the header words and
  the first instruction; an instruction's register field 0-3 selects
  FEF-relative operands (`isa.dl`). The view decodes the instructions
  around `pc` with the same tables `lm disasm` uses, reading the FEF
  through the translation of section 1.

## Experiment

A Ruby reader (scratch, not committed) over the Listener checkpoint's
state image (`build/listener-checkpoint/a.state`, the `lm boot` stop
`BOUNDARY` at `upc` 166, `icount` 224,999,999) parses CPU, AMEM, PDLB,
MAPS and PMEM per state contract 3.2-3.6 and applies the rules above.
It found:

| Value | Read | Agrees with |
|---|---|---|
| LC, `upc` | 51541216, 166 | `QMLP` + 2 |
| M-AP | 3 (and A 21, `A-AP`, the same) | PDL buffer word 3 is a `DTP-FEF-POINTER`, 12330075 |
| FEF words 0-2 | header with `%%FEFH-PC` 134 (46 decimal words); length 336; name a `DTP-SYMBOL` 2105571 | `pc` lies inside: halfword 314 (204 decimal), past 134 and below 2 * 336 |
| the symbol | page found by the hash search, not in the hardware map; function cell `DTP-FEF-POINTER` 12330075, the same FEF; package cell a `DTP-ARRAY-POINTER` | |
| print name | array at 1700506: page neither mapped nor in the hash table | the not-resident case |
| A 376, A 377, A 311 | 5400, 105400, 125400; each maps to the same physical address | the identity mapping; 125400 - 105400 = 20000 words = one per configured frame (8,192 decimal) |
| A 306, A 305 | 100000, 177776 | 16,384 decimal entries |
| page hash table | 8,020 valid entries; every non-dummy entry is found by the hash search at its own slot, and the 33 also in the hardware map agree on the physical page | the hash and the probe rule |
| swap status | normal 1,248, flushable 6,718, age trap 32, wired 22 | |
| map status | read-only 7,111, read/write 623, modified 274, PDL buffer 12; modified bit 274 | |
| counters | 146 = 10,823,307; 147 = 21,746,130; 153 = 176 = 1,216; 154 = 0; 166 = 4,274; 167 = 0; 205 = 1,159 (decimal) | a booted, idle machine that has read but not written pages and has not scavenged |

## Results

- Verified (experiment): LC and M-AP locations; the function slot at
  M-AP holds the current FEF and `pc` lies within it; FEF word 2 is the
  name symbol, whose function cell points back; the hardware-map
  translation; the page hash table's location, hash, probe and entry
  format; the identity mapping of the page hash table and the physical
  page data; the counter block's location and raw format.
- Observed (experiment): the print name was not resident at a
  boundary of an idle Listener, so the view must expect the
  not-resident case.
- Provisional: that the page hash table lists every page in core (8,020
  valid entries were found for 8,192 decimal frames; dummy entries and
  frames outside the table are not accounted for), so that a page in
  neither the map nor the table is on disk. Confirmed by listing the
  frames with no entry and the areas they belong to. Until then a page
  not found is shown as unavailable, which is safe either way.
- Provisional: the `ART-STRING` decode and the long-length rule were
  confirmed on LOD2's FEF names (S1.8) but not in this image, whose
  print name was paged out. Confirmed by the same reader on an image
  where it is resident (a state saved after the Listener has printed
  the function's name).
- Provisional: the `PKG-NAME` leader slot index; the `DTP-U-ENTRY` name
  through `MICRO-CODE-ENTRY-NAME-AREA`. Confirmed by reading a known
  symbol's package (`SI` or `USER`) and a microcoded function's frame
  from an image. Until then the view omits the prefix and shows a
  U-entry by type and index.
- Verified (experiment): the GC A-memory words of 4a hold T, T, 0
  in the checkpoint (GC off, no oldspace, scavenger idle); the region
  tables' addresses, resident, and their space-type field.
- Verified (experiment): 4a's area tables: A 402-404 the tables' first
  words, the chain end at the negative fixnum 2^24 + the area number,
  the free-slot list ending at 0, and `AREA-NAME`'s symbols (read from
  the band, the page not being resident in the checkpoint).
- Verified (experiment I8): 4a's flip-time behaviour: A 64 NIL after
  `(si:gc-on)`; at a flip A 73 T to NIL, word 411 incremented, oldspace
  appearing; GC pointers rising to the free pointers until A 73 is T;
  A 166 and A 167 reset at a flip and A 167 set to 2^31 - 1 when the
  scavenge completes.
- Provisional: `BUDGET`-stop `upc` samples as a microcode profile
  (section 2).
- Provisional: the per-frame physical page data word's low 16 bits as
  the PHT word offset (from `PHTDEL6`, not read in the experiment).
  Confirmed by
  checking, for each recorded frame, that its entry's physical page is
  the frame.
- Limitations: all addresses are microcode 323's and System 100's; the
  view uses them only when the control store's digest is the
  microload record's. Every read is of untrusted guest data: data types
  are checked before a pointer is followed, string lengths and list
  walks are bounded by host constants, and guest-held table bounds are
  checked against physical memory before use.
