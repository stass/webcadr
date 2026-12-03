# Boot contract

Specifies no code: microcode 323 implements what it describes. The design.md references are to design.md at 52fa4de.

`lm_boot` builds the machine state at the first macroinstruction of a
cold boot directly from a disk image, without running the PROM or the
microcode. This contract says what that state is and how each part of it
is made. It is correct when the result equals the oracle's export at
boundary 1 (`s07v2-first`), compared as `docs/lockstep.md` section 5.3
compares a checkpoint, with the exclusions of `docs/state-contract.md`
section 5 and nothing else (design 10.2, plan S3.1).

The evidence is E6 (`profiles/100/evidence/E6.md`), which read the PROM
and cold-boot microcode and compared an earlier export word by word.
Every value below was checked again against the version 2 export (section
9). Citations are to the System 100 release: `uc-cold-disk` is
`sys/ucadr/uc-cold-disk.lisp`, likewise for the other `uc-` files;
`qcom` is `sys/cold/qcom.lisp`; `promh.text` is the boot PROM listing.
Lines are given for the reader of the sources; this document states
everything an implementer needs. Numbers are octal except page, frame,
block and word counts, which are decimal, and the time values `vtime`,
`next_tick` and `A-DISK-WAIT-TIME`, which are microseconds in decimal;
a value that could be read either way says which it is. "Fixnum n" is
the word with data type `DTP-FIX` (5) and pointer n: `1200000000` + n.

## 1. What `lm_boot` shares with `lm_load`

`lm_load` (`include/lm/load.h`, `docs/lockstep.md` section 2) fills an
`lm_t` from a state image. `lm_boot` fills the same `lm_t` from a disk.
They differ only in where the values come from; the result has the same
shape:

* the store, `configured_frames` frames, every frame present (a boot is
  never partial);
* the page hash table declared to the funnel from its origin, index mask,
  index limit and the wired size (lockstep 2, step 3);
* `a_memory` holding the A-memory window set of state contract 1.2 (the
  Lisp-visible words and the Lisp-named temporaries 215-217) and the
  device-model words, and nothing else, with the A-memory window's
  device installed;
* `lm_state_t` holding the MACH values of section 6;
* the facts of `lm_t` (section 7);
* and it passes `lm_run`'s entry check.

`lm_load` takes the table declaration and the facts from A-memory words
of the image; `lm_boot` computes the same values by the rules below and
never reads them back from A-memory. The disk is the base image plus an
overlay of the blocks `lm_boot` writes (section 3, items B3 and B5).

**Construction order.** Items B12-B16 are guest accesses through the
funnel with the pager and allocator live, so everything those layers
read is in place before them. `lm_boot` runs in five phases:

1. **Disk and store, by raw access** (no funnel, no page-in): B1-B8 in
   numeric order, with B9 before B8. B3 and B5 write the overlay; B4, B6
   and B2's main-memory section fill frames; B7 (after B4) and B8 (after
   B2, for word 3377) write the store; B9 reads `REGION-ORIGIN` and
   `REGION-LENGTH` from frames B4 and B6 filled, which B8 does not touch,
   and its refusal makes B8's `layout.json` constants the world's.
2. **Declarations and devices**: the page hash table (`T`, `K`, `L` of
   B8 and the wired size of B6) to the funnel; the paging partition
   (B11's offset and size) to the pager, which the disk layer and the
   allocator read; the X-bus
   devices the swap-ins write (the disk, and the framebuffer holding
   the CPU and disk run lights; device contract 2.4, 6.1), the
   framebuffer zero, as at power-on.
3. **`a_memory`**: the microload's A/M image for the words of section 5
   (B2), then the writes of B10 and B11 and `A-DISK-RECALIBRATE-COUNT`
   (section 5), then the window's device. The meters the page-ins and
   B15 count (153, 166, 173, 176, 205) hold the microload's values here.
4. **MACH and facts before the accesses**:
   * `findcore_scan` and `aging_scan` := the microload's A 307 and
     A 310 (0 and 0 in `MCR1`); refused when `findcore_scan` is 0 while
     `aging_scan` is not, as no ager pass could end (pager contract
     section 19);
   * `scons_cache` and `lcons_cache` with the area words of B10 cleared
     and the rest the microload's; `scav` per B10;
   * `vtime` := 0 and `next_tick` := 16667 (decimal);
   * flags, `trap_ap_level`, `tv_clock_counter` and `bus_status` (B17)
     as section 6 tabulates;
   * the facts `constants_origin` (from B9), `nil` and `true_value`
     (from the microload's A 142, 143) of section 7.
5. **Guest accesses**, in this order: B12, B13, B14 (after which the PDL
   facts of section 7 are set), B15, B16. The pager and allocator make
   the page-ins of section 4 and update the scan pointers, the meters,
   `vtime`, the run lights and `scons_cache` as they go. B16 sets `fef`,
   `pc`, `ap`, `ipmark` and `sp`; B14 `sb`; B15 `t`.

`lm_run`'s entry check is last; a failure is a refusal (section 2).

## 2. Inputs and refusals

* The disk image: untrusted. Its label is read with the checks of
  `profiles/100/disk.json` (as `lm label` does).
* The configured frame count `n`: exactly 8192, the size of
  `PHYSICAL-PAGE-DATA` (8192 words, one per frame; `layout.json`
  `area_layout`). Any other count is refused (provisional, section 10,
  P1): below 8192 the microcode's frame classification (B8 item 4)
  frees frames inside the wired range while B6 has filled them with
  wired pages, and its map clearing (`BEGCM2`-`BEGCM3`, `uc-cold-disk`
  703-708) depends on the hardware map the runtime does not have, so
  the runtime does not model the state it leaves.
* Deterministic time (design 11.1): required. The page-ins of section 4
  read the microsecond clock (`uc-disk` 18-25), which without
  deterministic time is the host's (device contract 5.1), and the runtime
  attaches no host clock. A boot without deterministic time stops
  `UNIMPLEMENTED` naming the missing host clock, after the frame count
  and disk image checks and before any disk write, and leaves no machine
  to run. Every value below assumes deterministic time: the time fields
  of MACH (section 6) and `A-DISK-WAIT-TIME` (section 5) depend on it.
  A clock-supply interface is not specified: no caller boots in host
  time, and a host clock would reach the page-ins through the clock
  read they already make (`lm_clock_read_us`, which the clock device
  provides, device contract 5.1 and 9, and the swap calls, pager
  contract 9), so the boot needs no interface of its own.
* Partitions: `PAGE` must not overlap the band, the microload or blocks
  0-2, so that B3 and B5 never write a block `lm_boot` still reads.
  `lm_boot` reads the band and the microload from the base image.

`lm_boot` refuses, with a `FAULT` report naming the item, every condition
on which the microcode would `ILLOP` or the PROM would stop, and every
untrusted value that fails a bound below. A refused boot leaves no
machine to run, as a refused load does.

## 3. The items, in the CADR's order (section 1 gives `lm_boot`'s)

Each item names its source, how `lm_boot` makes it, and its check against
the export (section 9 has the results).

**B1. Label and selection.** From disk block 0 and its continuation
(`uc-cold-disk` 792-833, `promh.text` 436-598): the current microload
partition (label word 6's name), the current band (word 7's name), the
`PAGE` partition and the geometry. `lm_boot` boots the current band with
the current microload, as a cold boot with no key held does
(`uc-cadr` 65-81). Refused: a label the reader rejects, a missing
`PAGE`, band or microload partition. For the release disk: `MCR1`
(block 17, 148 blocks), `LOD2` (block 91053, 24225 blocks), `PAGE`
(block 1292, 65536 blocks).

**B2. Microload.** The partition is a sequence of sections, each a type
word and two argument words (`sys/sys/qwmcr.lisp`, `promh.text`
436-598), read as 32-bit words from the partition's start:

| Type | Arguments | Section length in words | PROM check |
|---|---|---|---|
| 1, I-memory | start, count of 64-bit words | 3 + 2 * count | start + count <= 2^14 |
| 2, D-memory | start, count | 3 + count | start + count <= 2^11 |
| 3, main memory | block count, partition-relative block, then one physical-address word | 4 (the data stays in the partition's blocks) | |
| 4, A/M-memory | start, count | 3 + count | start < 2^10 (start only, see below) |

The walk ends after the A/M-memory section; any other type is the PROM's
bad-section stop. `lm_boot` computes every length and offset in 64-bit
arithmetic, bounds each section and each main-memory block range by the
partition, ignores I- and D-memory (no microcode runs), and takes:

* the main-memory section: 4 blocks at partition block 110 to physical
  address 1400 (frames 3-6, `MICRO-CODE-SYMBOL-AREA`);
* the A/M-memory image, 1024 words: index 0-37 is M-memory, 40-1777
  A-memory (`promh.text` 436-598).

Refused: a section past the partition, an unknown section type, a start
and count failing the PROM check, a missing main-memory section or one
other than 4 blocks to address 1400, an A/M-memory section other than
start 0 and count 1024 (so every A and M word has a defined value), and
an A/M image whose `A-VERSION` word (A 40) is not fixnum 503 (323
decimal, the profile's microcode version), and a band whose
`%SYS-COM-DESIRED-MICROCODE-VERSION` (system-communication word 430)
has a low halfword other than 503 (`docs/band-format.md`, Header).

For types 1 and 2 the PROM checks each address as it advances, so
start + count is bounded. For type 4 it checks only the start word,
which it never advances (`promh.text` 567-576): the words go into the
PDL buffer from index start, wrapping at 1024, and are copied to A/M
memory from index 0 (589-598). `lm_boot` requires the stricter start 0,
count 1024 below.

**B3. Block 1.** The PROM writes physical page 0 to disk block 1 and reads
it back as a memory check (`promh.text` 418-432, 579-582). Memory is
zero at power-on in the reference, so `lm_boot` writes 1024 zero bytes to
block 1. This is one write in the disk's write generation.

**B4. Band header.** Band blocks 0-2 into frames 0-2 (`uc-cold-disk`
332-336). The whole `%SYS-COM-BAND-FORMAT` word selects the format
(`docs/band-format.md`, Header and Formats); `LOD2` is regionwise (1000).

**B5. Expansion into `PAGE`.** Every page the band carries for regions 3
up, up to each region's free pointer rounded up to a page, is written to
`PAGE` block (partition start + virtual page) (`uc-cold-disk` 352-452;
`docs/band-format.md`, Regionwise and Boot path, including its refusals).
Regions 0-2 are not written. No other block is written or zeroed: pages
past a free pointer, and pages of no region, keep what the base disk
holds (design 10.1). Each block written counts once in the write
generation. For `LOD2`: 21339 blocks.

**B6. Wired swap-in.** `W` = `%SYS-COM-WIRED-SIZE` (system-communication
word 417) / 256, which must be a whole number, equal to the page of
`REGION-GC-POINTER`'s origin (172: the wired areas end where pageable
memory starts, `qcom` 178-181, and B8 classifies frames by that layout),
at most `n` - 1 and at most the `PAGE` size;
172 for `LOD2`. Frames 7 to `W` - 1 are read from `PAGE` blocks 7 to
`W` - 1, after B5, so frame p holds virtual page p (`uc-cold-disk`
567-576). Frames 3-6 are the microload's main-memory section (B2), not
`PAGE`. Frames 7-10 and 171 therefore hold the band's pages; frames
11-170 hold `PAGE` contents that B8 overwrites.

**B7. Memory-size words.** System-communication word 416
(`%SYS-COM-MEMORY-SIZE`) := fixnum `n` * 256 (`uc-cold-disk` 577-579);
word 403 (`%SYS-COM-PAGE-TABLE-SIZE`) := fixnum `L`, the table size of B8
(`uc-cold-disk` 597-599). For 8192 frames: `1210000000` and
`1200100000`, which `LOD2` already holds.

**B8. Page hash table and physical-page data.** The areas are fixed by
`layout.json` `area_layout`: `PAGE-TABLE-AREA` at `T` = 5400, 100000
words; `PHYSICAL-PAGE-DATA` at `P` = 105400; `ADDRESS-SPACE-MAP` at
125400; `REGION-GC-POINTER` at 126000; `REGION-ORIGIN` at 3400.
(`uc-cold-disk` 581-641, `XCPPG1` `uc-page-fault` 1320-1336.)

1. `L` = 4 * `n`, rounded up to a multiple of 256, but at most `P` - `T`.
   The index mask `K` is the all-ones mask of `L`'s bit length with bit
   0 cleared (`SET-PHT-INDEX-MASK`, 764-770): 177776 for `L` = 100000.
2. Words `T` to `T` + `L` - 1 := fixnum 0.
3. The physical-page data clearing loop runs from `REGION-ORIGIN` - 1
   down while above `P`; since `REGION-ORIGIN` lies below `P`, it writes
   one word: word 3377 (the last word of frame 6) := 37777777777.
4. For each frame f from 0 to `n` - 1, with address r = 256 f, in that
   order: f is **wired** when r < `T` + `L`, or `P` <= r < `P` + `n`, or
   125400 <= r < 126000; otherwise **free**. A wired frame gets
   `P`[f] := 177777 (untyped). The k-th free frame (k from 1) gets the
   entry at word index e = `L` - 4k: `T`[e] := fixnum (177777 * 400 +
   102) = `1277777502` (all-ones virtual page, valid, swap status 2,
   flushable); `T`[e + 1] := fixnum (1200 * 40000 + f), access and meta
   bits 1200 (read-only) and the frame number; `P`[f] := e (untyped).
5. `A-V-PHYSICAL-PAGE-DATA-END` := fixnum (`P` + last free frame + 1).
   This takes the microload's initial word (`20000000000`, negative as
   a signed word) to compare below every address, so the first free
   frame sets it and each later one raises it. `XCPPG1` stops (ILLOP)
   when a physical-page data address `P` + f is at or above
   `ADDRESS-SPACE-MAP`, which `n` = 8192 excludes. At 8192 frames the
   value is `P` + `n` (fixnum 125400), the pager contract's derived PPD
   end; nothing else holds it (state contract 1.2: not modelled).

With `n` = 8192 (section 2) the wired frames are exactly 0-171 = 0 to
`W` - 1, the free frames 172-8191 take entries from word 77774 down to
1260, and items 2-4 rewrite every word of frames 11-170. The microcode's
unmapping of the unused table and physical-page data pages
(`uc-cold-disk` 697-708) does nothing at this size: the table ends
where the physical-page data begins, and the first loop's bound,
`REGION-ORIGIN`, lies below the physical-page data, so it never runs.

**B9. Area origins.** `A-V-RESIDENT-SYMBOL-AREA` (A 366) to
`A-V-INIT-LIST-AREA` (A 425) := fixnum of the pointer field of
`REGION-ORIGIN`[i] for the fixed areas i = 0, 1, ... in order
(`GET-AREA-ORIGINS`, `uc-storage-allocation` 858-878; the table's
address is system-communication word 400, `%SYS-COM-AREA-ORIGIN-PNTR`).
`A-V-FIRST-UNFIXED-AREA` (A 426) := fixnum of (`INIT-LIST-AREA`'s
origin + its `REGION-LENGTH`), rounded up to a multiple of the address
space quantum; it must equal `layout.json` `area_layout` `dynamic_origin`
(1100000). `A-V-MISC-BASE` (A 427) :=
`A-V-MICRO-CODE-SYMBOL-AREA` - 200 = fixnum 1200 (`uc-cold-disk`
690-691). None of these is in the compared A-memory set; `lm_boot`
uses them for B8, the page-table declaration and the constants origin
(section 7), and refuses a world whose fixed-area origins differ from
`layout.json` `area_layout` (generated as `LM_AREA_ORIGIN_<name>` and
`LM_DYNAMIC_ORIGIN`, `include/lm/address_layout.h`), since the
runtime's memory layout is built from that table.

**B10. Words the boot resets** (`BEG0000`, `uc-cold-disk` 644-676; `A-SELF`
and `A-SG-PREVIOUS-STACK-GROUP` at 724-725).
In `a_memory` (all Lisp-visible):

| Word | Value |
|---|---|
| `M-FLAGS` (M 26) | fixnum 42: car and cdr symbol modes set, every other flag clear |
| `M-SB-SOURCE-ENABLE` (M 34) | fixnum 0 |
| `A-TV-CURRENT-SHEET` (102), `A-LEXICAL-ENVIRONMENT` (131), `A-AMEM-EVCP-VECTOR` (132), `A-METER-GLOBAL-ENABLE` (110), `A-SG-PREVIOUS-STACK-GROUP` (51) | `NIL` (`600000000`) |
| `A-SELF` (61) | `NIL` with the bits above the typed pointer cleared: `600000000` |
| `A-MOUSE-CURSOR-STATE` (115), `A-GC-SWITCHES` (135), `A-METER-DISK-COUNT` (113) | fixnum 0 |
| `A-INHIBIT-SCHEDULING-FLAG` (63), `A-INHIBIT-SCAVENGING-FLAG` (64) | `T` (`600000005`) |

Outside `a_memory`: `A-SCAV-COUNT` := 0 and the cons caches' area words
:= 0 (MACH `scav`, `lcons_cache`; `scons_cache` is then refilled by B15);
`A-PAGE-TRACE-PTR` := 0 and `A-DISK-BUSY` := 0 (not modelled: tracing off,
no transfer pending). Several of these equal the microload's word already;
`lm_boot` writes them anyway, so a different microload changes nothing.

**B11. Label words** (`COLD-READ-LABEL`, `uc-cold-disk` 806-831):
`A-DISK-BLOCKS-PER-TRACK` (A 67) := fixnum (label word 4) = fixnum 17
decimal; `A-DISK-BLOCKS-PER-CYLINDER` (A 70) := fixnum (word 4 * word
3) = fixnum 323 decimal (`1200000503`); `A-LOADED-BAND` (A 66) := fixnum
of bits 8-31 of the band's name word, the name's last three characters
(`OD2`: `1214442117`). Not compared and not held in A-memory (state
contract 1.2: not modelled): `A-DISK-OFFSET` (A 314) is the `PAGE`
start (1292) and `A-DISK-MAXIMUM` (A 315) its size (65536);
`lm_boot` declares them to the pager as the paging partition
(`lm_pager_attach`, pager contract section 19), their one home; the
pager passes the disk address of block offset + page (pager contract 9 step
1) to the disk primitive (device contract 2.4). The allocator's region
creation reads the size from there (allocator contract 4) and stops
while no partition is declared.

**B12. Scratch-pad words** (`uc-cold-disk` 678-689, 709-718). From
`SCRATCH-PAD-INIT-AREA` (virtual 1000, in frame 2): `A-AMCENT` (A 41) :=
typed pointer of word 1031; `A-CNSADF` (A 42), `A-NUM-CNSADF` (A 43),
`A-BACKGROUND-CONS-AREA` (A 133) := typed pointer of word 1021; A 44-50
(`A-INITIAL-FEF`, `A-QTRSTKG`, `A-QCSTKG`, `A-QISTKG`, `A-SG-STATE`) :=
words 1000-1004 whole, each read through the transporter (a forwarding
word there would make further references; `LOD2` has none). "Typed pointer" is the word with its cdr code
cleared. (`A-SCRATCH-PAD-END` and `A-SG-STATE` are one word.)

**B13. The initial function** (`uc-cold-disk` 719-727). `A-INITIAL-FEF`
:= the word at the address word 1000 points to (a function cell), read
as a typed read that transports. *Page-in 1* (section 4): virtual page
2048. The result must be a `DTP-FEF-POINTER` (checked at B16; ILLOP
otherwise, 746-747): `34002327735`, `LISP-TOP-LEVEL`.

**B14. The initial stack group** (`uc-cold-disk` 729-736,
`SG-LOAD-STATIC-STATE` `uc-stack-groups` 172-203). `A-QCSTKG` :=
`A-QISTKG`, which must be a `DTP-STACK-GROUP` (ILLOP otherwise). From
its leader (`sg.json`; leader word i is at the stack group's address
- 2 - i, *page-in 2*): the regular PDL array `SG-REGULAR-PDL` gives
origin `O` and length `S`, and the pointer field of
`SG-REGULAR-PDL-LIMIT` gives limit `M`. The two array words
(`SG-REGULAR-PDL`, `SG-SPECIAL-PDL`) are read through the transporter
(`uc-stack-groups` 176-178, 190-192); the two limit words are plain
reads that only take a page fault, with no transport (182-183,
196-197). An array's origin and length are decoded from its header
(`GAHD1`, `uc-array` 799-822; *page-in 3* for the regular PDL's): the
word the array pointer addresses is read as a header read through the
transporter (`TRANSPORT-HEADER`, 801), and h is the address it was
finally read from, after any forwarding (802); the header must be a
`DTP-ARRAY-HEADER` (ILLOP otherwise); with d its `%%ARRAY-NUMBER-DIMENSIONS` field (`word.json`
`array_fields`), `O` = h + d, plus 1 when d is 0, plus 1 when
`%%ARRAY-LONG-LENGTH-FLAG` is set; `S` is `%%ARRAY-INDEX-LENGTH-IF-SHORT`,
or, with the flag set, the pointer field of word h + 1, a plain read
with no transport (819-822). Both PDL arrays
of `LOD2` are long: headers 634003 and 674003, rank 1. `A-QLPDLO` := `O`; `A-QLPDLH` := `O` + min(`S`, `M`).
Likewise the special PDL (`SG-SPECIAL-PDL`, *page-in 4*):
`A-QLBNDO` := `O'`; `A-QLBNDRH` := `O'` + `S'`; `A-QLBNDH` := `O'` +
min(`S'`, `M'`). All untyped. Then `A-QLBNDP` := `A-QLBNDO` - 1 (empty
special PDL), `A-PDL-BUFFER-VIRTUAL-ADDRESS` := `A-QLPDLO`,
`A-PDL-BUFFER-HEAD` := 0. For `LOD2`: 634005, 673700, 674005, 700000,
677700, `sb` = 674004.

**B15. `A-FLOATING-ZERO`** (`uc-cold-disk` 738-740; `XFLOAT`,
`uc-arith` 978). The flonum 0.0, consed as a two-word structure in the
area `A-NUM-CNSADF` names (area 40) by the ordinary
structure allocation (*page-in 5*: `AREA-REGION-LIST`, virtual page
175; *page-in 6*: the page of the region's free pointer). Its words are
`31610000000` (header) and `21200000000`, and its typed pointer is
`1431711526` (address 31711526, in region 152).
The allocation advances `REGION-FREE-POINTER`[152] from fixnum 151526
to 151530, fills the structure cons cache (MACH `scons_cache`: area
fixnum 40, region 152, free pointer `1231711530`, free limit
`1231712000`, region origin 31540000) and adds 10 (8 decimal: 4 per
word) to the meter
`A-CONS-WORK-DONE` (A 166). `A-FLOATING-ZERO` (A 144, not held) and
MACH `t` := the pointer.

**B16. The first frame** (`uc-cold-disk` 741-753, `QLENX`
`uc-call-return` 2198-2203). Regular PDL words `A-QLPDLO` + 0, 1, 2 :=
fixnum 0 (call state, exit state, entry state); word `A-QLPDLO` + 3 :=
`A-INITIAL-FEF`. `ap` = `ipmark` = `sp` := `A-QLPDLO` + 3 (634010).
`fef` := `A-INITIAL-FEF`; `pc` := the `%%FEFH-PC` field of the FEF's
header word, read as a header read through the transporter
(`TRANSPORT-HEADER`, 750-753; *page-in 7*: the FEF's page, 2479), 34 for
`LISP-TOP-LEVEL`. No arguments, locals or bindings. `QLENX` does not set
`A-LOCALP` (section 7).

**B17. Interrupts.** `RESET-MACHINE` (`uc-cold-disk` 5-17) clears the
bus interface status; `BEG0000` then writes 6000 to Unibus 766040,
enabling Unibus interrupts (757-759). MACH `bus_status` := 6000.

## 4. The seven page-ins

Items B13-B16 make seven references to pages that are neither wired nor
resident. The microcode takes each through its ordinary page-fault path,
which chooses a frame, reads the page from `PAGE`, removes that frame's
free entry and enters the page in the table. In order:

| # | Item | Reference | Virtual page | Frame | Entry words (at word index) |
|---|---|---|---|---|---|
| 1 | B13 | function cell named by scratch-pad word 1000 | 2048 | 172 | 40: `1202000101` `1257200254` |
| 2 | B14 | stack-group leader | 1984 | 173 | 76036: `1201740101` `1257200255` |
| 3 | B14 | regular PDL array header (634003) | 824 | 174 | 31616: `1200634101` `1227200256` |
| 4 | B14 | special PDL array header (674003) | 888 | 175 | 33616: `1200674101` `1257200257` |
| 5 | B15 | `AREA-REGION-LIST`[40] | 175 | 176 | 5362: `1200127501` `1257000260` |
| 6 | B15 | the flonum's words | 26515 | 177 | 74256: `1231711541` `1263200261` |
| 7 | B16 | FEF header | 2479 | 178 | 15326: `1202327501` `1253200262` |

Each frame's free entry (B8, word `L` - 4k) has its first word set to
fixnum 0 (invalid) and keeps its second; `P`[frame] := the new entry's
word index. Entries 3 and 4 sit two words past their hash because a free
entry occupies the hash slot. Each frame's contents equal the band's page
except the words items B15 and B16 write (the PDL page's 634006 holds
fixnum 0 where the band has fixnum 43). The page-ins leave
`A-FINDCORE-SCAN-POINTER` and `A-AGING-SCAN-POINTER` at frame 179,
`A-COUNT-FINDCORE-STEPS` at 179 (263; consistent with a replacement
scan that starts at the microload's frame 0 and steps over the 172 wired
frames, which the pager's rule, S3.2, states), the disk meters
`A-DISK-PAGE-READ-COUNT` and `A-DISK-PAGE-READ-OP-COUNT` at 7 and
`A-DISK-WAIT-TIME` at 7, and `vtime` at 14
(decimal microseconds): each swap-in reads the microsecond clock twice
(`uc-disk` 18-25), each read advancing virtual time by one.

Each swap-in also writes the CPU run light, a word of TV memory at the
address in `%DISK-RUN-LIGHT` (A 65) + 2: 0 before the disk wait and
all ones after it (`uc-disk` 15-17, 26-28; pager contract section 9).
After the boot it holds `37777777777`; the disk run light at
`%DISK-RUN-LIGHT` itself, which the disk primitive writes, holds 0
(device contract 2.4, step 4). Both are written as the CADR writes them; the comparison at boundary 1 sees them only if the image records
the framebuffer, which `s07v2-first` does not (its 696 frames are main
memory).

The first instruction's fetch makes no eighth page-in: `pc` 34 lies in
the FEF's own page 2479, resident after page-in 7. (Should another
world's first instruction lie on another page, its fetch belongs to the
first instruction's run, not to `lm_boot`; a run's first boundary follows
no fetch (`docs/lockstep.md` section 3), so its record's peek of that
instruction stops `FAULT` until the boot pages it in.)

**`lm_boot` pages them in.** It obtains each value of B13-B16 by an
ordinary guest access through the funnel, in the order above, so the
pager (S3.2) and the allocator (S3.3) make the page-ins, the table
entries, the scan pointers and the meters; `lm_boot` contains no list of
pages and writes none of these words itself. Leaving the pages to be
faulted at first touch was rejected: the state at boundary 1 would
differ in 28 table words, seven frames, both scan pointers, four meters
(153, 173, 176, 205; the allocator's 166 moves with B15 either way)
and `vtime`, and the frames chosen later would differ in turn, so no
comparison past the boot would hold.

## 5. A-memory and M-memory

`profiles/100/state.json` assigns every word to a set. By set:

* **Lisp-visible** (112 rows of `state.json`, 109 A and 3 M, among them the mouse-array
  ranges at A 1600-1737; held in `a_memory`, compared): the microload's
  A/M image (B2), then the words B10-B15 write: `M-FLAGS`,
  `M-SB-SOURCE-ENABLE`, A 41-51, 61, 63, 64, 66, 67, 70, 102, 110, 113,
  115, 131-133, 135, and the meters below. `M-METER-ENABLES` (M 35),
  `A-VERSION` and every other Lisp-visible word keep the microload's
  value.
* **Meters** (Lisp-visible): `A-DISK-PAGE-READ-COUNT` (153) 7,
  `A-DISK-PAGE-READ-OP-COUNT` (176) 7, `A-DISK-WAIT-TIME` (205) 7,
  `A-COUNT-FINDCORE-STEPS` (173) 263 (179 decimal),
  `A-CONS-WORK-DONE` (166) 10 (8 decimal), all
  made by the pager and allocator (section 4, B15; the wait time is the
  sum of the seven swap-ins' clock differences, 1 each in virtual time);
  `A-DISK-RECALIBRATE-COUNT` (162) := 2, the two recalibrations of the
  cold boot (`uc-cold-disk` 312, 693), which the runtime's disk does not
  perform. The four meters of exclusion X2 that the CADR's boot moves
  (146, 147, 152, 163) keep the microload's value (0).
* **Lisp-named temporaries** 215-217 (`not_modelled` in `state.json`,
  held in the window, exclusion X2): the microload's value (0).
* **Device model** (25 words, `a_memory`, compared): the microload's
  values. The boot writes none.
* **Hidden**: the MACH fields of section 6, and `catch_count` and
  `catch_action` (A 440, 441; state contract 2.1). A 440 is also
  `A-COPY-BAND-TEM` (uc-parameters 1122-1124), and the restore of a
  compressed band (`DISK-RESTORE-REGIONWISE-SUBR`, which B4 and B5 run)
  stores in it the band partition's first block plus its length from
  the label (B1): the block it must not read past (`uc-cold-disk` 390,
  the sum of `M-I` and `M-J` after `DISK-RESTORE-REGIONWISE` moves 3
  from one to the other, 352-355). So `catch_count` := the raw word
  with that value, data type 0: for the release disk `LOD2` 91053 +
  24225 = 115278 decimal, 341116 octal, as `s07v2-first` holds. The
  boot writes nothing else there; the microload's value (`A-CATCH-COUNT
  (0)`, 1124) does not survive. `catch_action` (A 441, also
  `A-COPY-BAND-TEM1`, written only by the band copy, `uc-cold-disk`
  191) keeps the microload's 0 (1128).
* **Derived**: `A-PHT-INDEX-MASK` and `-LIMIT` (B8), the PDL limits
  (B14), `A-LOCALP` (section 7) and the array-register copies (464-471,
  microload values). Not held, not compared.
* **Not modelled**: not held, not compared (X5). `lm_boot` computes the
  ones the runtime needs as facts or declarations (B8, B9, section 7):
  `A-V-PAGE-TABLE-AREA`, `A-V-CONSTANTS-AREA`, `A-V-NIL`, `A-V-TRUE`.
  The rest (microcode working registers, temporaries, disk registers,
  map pointers) have no value in the runtime.

## 6. MACH

| Field | Value at boundary 1 | Origin |
|---|---|---|
| `icount` | 0 | No instruction has run |
| `vtime` | 14 (decimal) | Two clock reads per page-in (section 4) |
| `next_tick` | 16667 (decimal) | The first tick after `vtime` |
| `timer_due`, `events_delivered` | 0 | Nothing armed or delivered |
| flags | bit 0 set (deterministic time, section 2); bit 1 clear | Section 1: a boot is never partial |
| `fef`, `pc` | `34002327735`, 34 | B16 |
| `ap`, `ipmark`, `sp` | 634010 | B16 |
| `sb` | 674004 | B14 |
| `t` | `1431711526` | B15 |
| `trap_ap_level` | `3200000000` | Microload (A 537); the boot does not write it |
| `sb_request` | 0 | The reset clears interrupt control (B17) |
| `scons_cache` | B15 | Allocator |
| `lcons_cache` | 0 0 0 0 0 | B10 clears the area word; the rest are the microload's 0 |
| `findcore_scan`, `aging_scan` | 263 each | Pager (section 4) |
| `scav` | six zeros | B10 clears the count; the rest are the microload's 0 |
| `tv_clock_counter` | 0 | Microload (A 363) |
| `bus_status` | 6000 | B17 |

## 7. Facts of `lm_t`, and `A-LOCALP`

| Fact | Value | Rule |
|---|---|---|
| `pdl_origin`, `pdl_limit` | 634005, 673700 | `A-QLPDLO`, `A-QLPDLH` of B14 |
| `special_pdl_origin`, `special_pdl_limit`, `special_pdl_end` | 674005, 677700, 700000 | `A-QLBNDO`, `A-QLBNDH`, `A-QLBNDRH` of B14 |
| `constants_origin` | 132000 | `REGION-ORIGIN` of `CONSTANTS-AREA` (B9) |
| `nil`, `true_value` | `600000000`, `600000005` | The microload's `A-V-NIL` and `A-V-TRUE` (A 142, 143), which the boot does not write |
| `localp_known` | false | Below |
| `band` | the band's name | B1 |
| `constants_known`, `nil_known`, `true_known` | true | The three values above are set |
| `events` | the run's event log, or none | The caller's, as for `lm_load` |

The page-table declaration (section 1, phase 2) is `T`, `K`, `L` of B8
and the wired size of B6.

**`A-LOCALP` at boot (state contract D7).** The CADR's word is the
microload's value 0: `QLENX`, by which the boot enters the initial
function, sets the PC and `A-IPMARK` but not the local-block pointer
(`uc-call-return` 2198-2203). The setters are the entries, 2173 and
2240, and the slow entry, which marks the block unlocated at 2400 and
locates it in `QLLOCB`, 2505; the
return, 795; and `QLLENT`, 702, which resumes a stack group whose
active frame is a FEF (`uc-stack-groups` 261). The derived value, `ap` plus the entry state's origin,
is 634010; the CADR's is PDL-buffer index 0, which is 634005. `lm_boot`
leaves `localp_known` false, so the runtime stops with a report at a
`LOCAL` operand before the first frame is entered or returns, and the
interpreter sets it at the first entry, return or stack-group resume
into a FEF frame (stack-group contract, the enter step), where the CADR
sets `A-LOCALP` too. The stop cannot fire in System 100: the initial function
`LISP-TOP-LEVEL` has local block length 0 and its code
(`lm disasm --band ... LOD2 2327735`) has no `LOCAL` operand; its first
instruction opens a call and its second activates it, neither reading a
local; every later instruction of the function runs after the callee
has been entered.

## 8. Allowed to differ

At boundary 1 the comparison absorbs these, each under an exclusion of
the state contract:

* X1: `M-FLAGS` bit 13 is clear in both.
* X2: meters 146, 147, 152, 163 (the CADR's map reloads and PDL-buffer
  faults during boot: 11, 22, 2, 5) and A 215-217.
* X3: system-communication words 440-477, the reverse level-1 map
  (446-456 differ). The disk command lists at 700-777 are compared:
  frame 1 brings them from the band (B6), and word 740, the swap-in
  list's first word (`uc-parameters` 984), holds the seventh page-in's
  command, `131000` (frame 262, 178 decimal, x 400 + 1, with the chain
  bit then cleared), which the pager writes as the microcode does (pager contract
  section 5).
* X5: every A-memory word outside the compared set (section 5).
* X6: free frames 179-8191: the export holds boot residue (copy buffers,
  command lists, memory-size probe words) in 517 of them; `lm_boot`
  leaves them zero.
* X8: regular-PDL words above `sp`.

`A-LOCALP` is derived and excluded by X5; section 7 says why its
difference is unobservable. Nothing else may differ.

## 9. Agreement with `s07v2-first`

The export (`/Volumes/Optaine/lispm/traces/s07v2-first/first.lmstate`,
22745792 bytes, 696 frames recorded, 21340 disk blocks) was compared with
the base disk, `LOD2` and `MCR1` by a scratch script
(`/Volumes/Optaine/lispm/spec/boot/check.rb`, `check2.rb`; run data,
not committed) and `lm state`. Results:

| Item | Result |
|---|---|
| B3, B5 | The disk writes are exactly block 1 (equal to the base: zero) and the 21339 `PAGE` blocks of regions 3 up, each equal to its band page |
| B4, B6 | Frames 0, 2, 7-9, 171 equal the band; frame 1 differs only at X3 words 446-456 and at word 740, the seventh page-in's command (section 8); frame 10 only at `REGION-FREE-POINTER`[152] (B15) |
| B2 | Frames 3-6 equal the main-memory section except word 3377 (B8 item 3) |
| B7, B8 | The derived table and physical-page data of frames 11-170 agree in every word but 28, which are exactly section 4's seven entries (14 words), seven free entries invalidated, and seven physical-page data words |
| B8-B16 A-memory | The image differs from the microload in 118 A and 20 M words; every one is named in B9-B16, section 5 or exclusions X2, X5 |
| Section 4 | Frames 172-178 hold pages 2048, 1984, 824, 888, 175, 26515, 2479, each equal to the band but for the flonum and PDL words; entries at the hash slot (two past it for 824 and 888) |
| Section 6 | Every MACH field as tabulated (`lm state`); time flags deterministic |
| Section 7 | `A-LOCALP` 0, `M-AP` 3; `LISP-TOP-LEVEL` local block length 0 |

## 10. Open points

* **P1. Fewer than 8192 frames.** Only an 8192-frame export exists, and
  the code's behaviour below 8192 is not a model `lm_boot` can follow:
  B8 item 4 makes free entries for frames below `W` that hold wired
  pages (the table ends at `T` + `L` < `P`, and the physical-page data
  at `P` + `n` < 125400), so one frame becomes reachable both as a wired
  page and as a frame the replacement scan may take; `BEGCM2`-`BEGCM3`
  then unmap the unused table pages in the hardware map; table words
  past `L` and physical-page data words past `n` keep the `PAGE` bytes.
  Experiment: a usim export at boundary 1 with 4096 frames, run on past
  the first page replacement. Default: `lm_boot` refuses any `n` other
  than 8192 (section 2).
* **P2. Other band formats.** Only a regionwise band was exported. Page
  image and incremental bands follow `docs/band-format.md`. Experiment:
  an export booting `LOD1`. Default: `lm_boot` refuses an incremental
  band until then, since none ships.
* **P3. The pager's and allocator's choices.** Section 4's frames,
  slots, scan pointers and meters and B15's cons cache and work count
  are the reference's; they hold for `lm_boot` only once S3.2 and S3.3
  reproduce the microcode's rules. The check is this contract's
  comparison at boundary 1. Default: a difference is a divergence to
  fix in the pager or allocator, never an exclusion.

## 11. What `lm_boot` needs first

* **Disk layer**: block reads of the base image and an overlay that
  records writes and counts the write generation (B3, B5, B6).
* **Pager (S3.2)**: a fault on a non-resident page takes a frame by the
  microcode's replacement scan from `A-FINDCORE-SCAN-POINTER`, counting
  `A-COUNT-FINDCORE-STEPS` and skipping wired frames; deletes the frame's
  free entry; reads the page from `PAGE` block (offset + page); enters it
  at its hash slot with the microcode's first and second entry words;
  sets the frame's physical-page data; refuses a page at or above
  `A-DISK-MAXIMUM` (the end of `PAGE`); counts the disk meters; with
  deterministic time reads the clock twice per swap-in; writes the CPU
  run light around the disk wait; and sets
  `A-AGING-SCAN-POINTER` as the microcode does.
* **Allocator (S3.3)**: a structure cons of a two-word flonum in a given
  area through the structure cons cache, with the region free pointer,
  the cache and `A-CONS-WORK-DONE` as the microcode leaves them.
* **Transporter**: the transporting reads of B12 (words 1000-1004), B13
  (the function cell), B14 (the two PDL array words) and the header
  reads of B14 (`GAHD1`) and B16 (the FEF header); `LOD2` forwards none.
* **Devices**: the framebuffer and disk on the X-bus, so the swap-ins'
  run-light writes land (pager contract section 9, H13).

