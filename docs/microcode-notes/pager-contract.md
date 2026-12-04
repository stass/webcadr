# Pager contract

Specifies no code: microcode 323 implements what it describes. The design.md references are to design.md at 52fa4de.

This contract gives the page-fault path the runtime implements in place of
the microcode's (design.md 8.2): what a fault reads and writes in the
guest's page hash table (PHT), physical-page data (PPD), region tables,
system communication area and meters; the exact order in which a free frame
is found and an old page evicted; the disk transfers it asks of the disk
primitive (plan S3.9); and the misc instructions Lisp uses to edit the
table. Page-table words are compared with the reference at every
checkpoint (section 14), so every step that writes one is given here in
the order the microcode makes it.

Citations are to the pinned release (`profiles/100/sources.lock`):
`pf` is `sys/ucadr/uc-page-fault.lisp`, `dk` `sys/ucadr/uc-disk.lisp`,
`cd` `sys/ucadr/uc-cold-disk.lisp`, `sa` `sys/ucadr/uc-storage-allocation.lisp`,
`mt` `sys/ucadr/uc-meter.lisp`, `up` `sys/ucadr/uc-parameters.lisp`.
Numbers are octal unless written with a trailing point or called decimal;
catalog ids (`MISC 401`) are decimal. A-memory addresses are A-memory
indexes (state contract 1).

## 1. Fields and values

Field positions are the generated layout's (`layout.json`
`page_hash_fields`, `physical_page_data`, `region_bits`); the names here
are the microcode's.

| Word | Field | Bits | Values |
|---|---|---|---|
| PHT1 | swap status | 0-2 | 0 none, 1 normal, 2 flushable, 3 prepaged, 4 age trap, 5 wired; 6 and 7 unused |
| PHT1 | age | 3-4 | 0-3 |
| PHT1 | modified | 5 | |
| PHT1 | valid | 6 | clear: the entry is a hole |
| PHT1 | scavenger working-set flag | 7 | never written by the pager |
| PHT1 | virtual page | 8-23 | 177777: a dummy entry, naming no page, holding a free frame |
| PHT2 | frame | 0-13 | |
| PHT2 | meta bits | 14-19 | 18 extra-PDL, 19 old space (each clear means set), 16-17 representation type |
| PHT2 | map status | 20-22 | 0 not valid, 1 meta bits only, 2 read only, 3 read/write first, 4 read/write, 5 PDL buffer, 6 MAR, 7 unused |
| PHT2 | access | 22-23 | shares bit 22 with the status |
| PPD | PHT index | 0-15 | word index of the frame's PHT1; 177777 when the frame holds no hashed page |
| PPD | GC data | 16-31 | kept by a move (section 10.3), cleared otherwise |

Words the pager builds carry data type `DTP-FIX` (5, bits 25-29, so
1200000000) and CDR code 0, except the PPD words, which are bare indexes
(37777777777 for a freed frame). The access, status and meta bits are one
10-bit field, bits 14-23 (`%%PHT2-ACCESS-STATUS-AND-META-BITS`); the
region-bits word holds the same field at the same place
(`%%REGION-MAP-BITS`), so the pager copies it across.

A *table index* is a word index into the PHT, from 0 to `limit` - 1,
where `limit` is `A-PHT-INDEX-LIMIT` (A 306) and the mask `A-PHT-INDEX-MASK`
(A 305) as declared to the funnel (design.md 4.3); for 8192 frames they
are 100000 and 177776 (four words per frame, `cd` 588-600; the mask has
the limit's length with bit 0 clear, `cd` 764-770). The *frame count* `n`
is the store's, which equals the memory size the boot sets (section 2).

## 2. State

| State | Where | Class (state.json) | Role |
|---|---|---|---|
| PHT | `PAGE-TABLE-AREA`, `limit` words | guest memory | sections 10, 4-7 |
| PPD | `PHYSICAL-PAGE-DATA`, one word per frame | guest memory | sections 6, 7 |
| Region bits, address-space map, area origins | their areas | guest memory | read only, through `lm_region_number` and `lm_region_bits` (section 19) |
| CCW lists | words 700-717 (swap-out) and 740 on (swap-in), `up` 982-984 | guest memory (wired) | section 9 |
| `findcore_scan` | `A-FINDCORE-SCAN-POINTER` (A 307) | hidden | the next frame the replacement scan examines |
| `aging_scan` | `A-AGING-SCAN-POINTER` (A 310) | hidden | the next frame the ager examines |
| Meters | A 146-207 (section 11) | Lisp-visible | counted per step |
| `%DISK-SWITCHES` | A 103 | Lisp-visible | bit 2 multi-page swap-out, bit 3 multi-page swap-in; 14 after boot |
| `%AGING-DEPTH` | A 171 | Lisp-visible (a meter word) | laps before an age-trap page is made flushable |
| `%INHIBIT-READ-ONLY` | A 74 | Lisp-visible | section 4.2 |
| `%MAR-LOW`, `%MAR-HIGH` | A 57, 60 | Lisp-visible | section 5 step 5 |
| `%SCAVENGER-WS-ENABLE` | A 75 | Lisp-visible | section 6, scavenging only |
| `%DISK-RUN-LIGHT` | A 65 | Lisp-visible | section 9 |
| `%METER-MICRO-ENABLES` bit 0 | M 35 | Lisp-visible | section 15 |
| PPD end | `A-V-PHYSICAL-PAGE-DATA-END` (A 311) | not modelled | derived: PPD origin + `n` |
| Paging partition | `A-DISK-OFFSET`, `A-DISK-MAXIMUM` (A 314, 315) | not modelled | from the disk label or a state image's loader words, declared by the boot or the load (section 19) |

`A-V-PHYSICAL-PAGE-DATA-END` is a boot constant in the runtime by
construction: the microcode sets it from the memory size (`cd` 865-871)
and `%CREATE-PHYSICAL-PAGE` grows it for a frame past it (`pf`
1330-1332), but the runtime's store has `n` frames and that primitive
stops for a frame at or past `n` (section 12.4), so the end never moves.
The boot sets `%SYS-COM-MEMORY-SIZE` to the store's size (boot contract).

The pager keeps no other state between faults. The microcode's own
temporaries (`A-PGF-*`, `A-DISK-SAVE-*`, `A-DISK-SWAPIN-*`,
`A-PAGE-IN-PHT1`, `A-TEM1`-`A-TEM3`) are not modelled (state contract
1.2, row 220-256).

## 3. Entry

The pager runs when the access funnel (design.md 4.5) cannot complete an
access from `xlate` and the resident-page fill (include/lm/mem.h,
"Resident pages") cannot fill the entry:

| Funnel result | Pager entry | Microcode |
|---|---|---|
| `LM_MEM_PAGE_FAULT` on page `p` | `lm_pager_fault(vm, f, modifiers, forced, &written)`, `f` the funnel's fault report (page, read or write) | `PGF-MAP-MISS` (`pf` 397-418) |
| `LM_MEM_WRITE_FAULT` on page `p` (map status 2 or 3) | the same, a write | `PGF-RDONLY`, `PGF-RWF` (`pf` 569-626) |

The access is then repeated from its start, as the CADR restarts the
memory cycle. One access needs at most two pager calls: the swap-in or
the swap-status change (section 4.1), then, for a write to a page whose
map status is 3, the read/write-first update (section 4.2). A third miss
on one access is `FAULT`.

**The service limit.** That bounds the pager calls of one access;
their number in one unit of work (an instruction, a boundary step or a
host entry) is bounded by the service count of instruction contract
3.2, which counts these operations and the funnel's fills of `xlate`
alike. Every operation of the pager that returns the funnel's status
(section 18: all but `lm_pager_attach`, `lm_pager_detach` and
`lm_pager_partition`, which run outside units and walk nothing),
whichever caller starts it (a fault, the allocator's touch, a misc row of section 12,
`lm_pager_fault_needs_disk`), begins with one shared start step, and
that step takes one from the count (`lm_mem_charge_service()`) before
it reads or changes anything. Past the host's limit S the operation
returns `LM_MEM_SERVICE_LIMIT`, the pager's state, the tables and the
disk unchanged, and the unit stops as 3.2 says, terminally. The limit
is a host resource limit, as the store size is: which services a unit
needs depends on the configured store, so it is not a pager stop of
section 15 and no guest state records it.

Two modifiers come with the kind, never from guest state:

- **fresh** (`M-DONT-SWAP-IN`, `%MODE-FLAGS` bit 9): the allocator touches
  each page of a new allocation with it set, from the first whole page on
  (`CONSF`, `sa` 302-312; allocator contract 3 step D), through
  `lm_pager_touch` (section 18). A page found absent is
  filled instead of read (section 5 step 7). `%MODE-FLAGS` holds the bit
  only inside that loop and is restored after each touch, so the runtime
  passes it as an argument and never stores it.
- **scavenging** (`M-SCAVENGE-FLAG`, `%MODE-FLAGS` bit 15, set only
  inside the scavenger, `sa` 395-493): changes victim selection (section
  6). The collector passes it.

The pager stops (U3) at a fault when the stored `%MODE-FLAGS` word has
bit 9, 14 (`M-INTERRUPT-FLAG`) or 15 set: the CADR would act on them
(fresh fill, `ILLOP` at `pf` 708, victim choice), the runtime takes them
only as arguments, and no System 100 Lisp code sets them.

A **forced write** (`CHECK-PAGE-WRITE-FORCE`, used only by the
transporter, `sys/ucadr/uc-transporter.lisp` 91-346) is a write kind of
its own (section 4.2).

A typed access that needs the map meta bit of a page whose `xlate` entry
is a miss that the fill cannot fill does not enter the pager: it takes
the bits from the region (section 13), as `GET-MAP-BITS` does without
swapping the page in.

## 4. Fault dispatch

`lm_pager_fault` searches the table for `p` (section 10.1) and proceeds by
the result.

### 4.1 Read or write that missed

| Search result, swap status | Action | Microcode |
|---|---|---|
| absent (hole) | swap in (section 5) | `D-PGF-PHT` 0, `SWAPIN` |
| found, 1 normal or 5 wired | none: the resident fill fills it on the retry; the pager is reached only for map status 6 (section 4.3) | `PGF-RL` |
| found, 2 flushable or 4 age trap | PHT1 := PHT1 with swap status 1 (every other bit kept) | `PGF-FL`, `PGF-AG` (`pf` 632-637) |
| found, 3 prepaged | meter `%COUNT-DISK-PREPAGES-USED` (A 202) + 1; then PHT1 := PHT1 with swap status 1 | `PGF-PRE` (`pf` 629-630) |
| hole with swap status other than 0 | stop (H1): the CADR dispatches on the hole's status and reloads from its stale PHT2 |
| found, 0, 6 or 7 | stop (section 15, H1) | `SWAPIN` then `ILLOP` at 1119; `ILLOP` at 429-430 |

The status write drops the page's `xlate` entry by construction (design
4.3); the retry fills it.

### 4.2 Write to a page mapped read-only

The page's entry is found with swap status 1 or 5 (the fill made it).

- **Map status 3, read/write first** (`PGF-RWF`, `pf` 605-626): PHT1 :=
  PHT1 with the modified bit set; then PHT2 := PHT2 with map status 4
  (bit 22 thus also sets the access code's low bit). Two writes, in that
  order. The retry fills the page read/write.
- **Map status 2, read only** (`PGF-RDONLY`, `FORCE-WR-RDONLY`, `pf`
  569-601): if the write is forced, or `%INHIBIT-READ-ONLY` (A 74) holds a
  word whose bits 0-29 differ from NIL's, the word is written to the
  frame by the funnel's physical write with the store routine's usual
  effects, and then PHT1 := PHT1 with the modified bit set; the access is
  complete and is not retried. Otherwise the access traps
  `WRITE-IN-READ-ONLY` with the virtual address (error table at `pf`
  576), not continuable; the trap is raised as section 8.3 of design.md
  describes and nothing is written.

### 4.3 Map status 5 and 6

Status 5 (PDL buffer) is read/write for the runtime (state contract 4)
and never reaches the pager. Status 6 (MAR) needs the MAR check of
`PGF-MAR` (`pf` 454-468), which the runtime does not implement: an
access to such a page stops (section 15, U1). The pager creates status-6
entries exactly as the microcode does (section 5 step 5), so a page whose
status is 6 compares equal until it is touched.

## 5. Swap-in

For a fault on absent page `p` at virtual address `v` = `p` x 400
(`SWAPIN`, `pf` 708-1087). Steps 1-3 compute and check; no guest word
changes until step 4. The CADR counts the appends while sizing (`pf`
740) and runs all of step 4 (frames, evictions with their write-backs,
CCW words, read counts) before its later region, map-status and
partition halts (`pf` 1093, 1128, `dk` 12); the runtime checks first,
so at a stop H2-H4 it has done none of step 4 while the CADR has done
all of it: an intended difference at a point where both machines stop.

1. **Size.** `size` := 1. Unless fresh, and when `%DISK-SWITCHES` bit 3
   is set: `r` := the region of `v` (stop H2 if none); `q` :=
   `%%REGION-SWAPIN-QUANTUM` (bits 0-4) of `r`'s region-bits word; then
   for `k` = 1, 2, ... while `q` > 0: page `p + k` is appended when its
   region is `r` and the table lacks it (a search ending at a hole);
   otherwise sizing ends. Each appended page adds 1 to `size` and takes
   1 from `q`
   (`pf` 716-743). A page in no region ends sizing like one in another
   region (`pf` 735).
2. **Map bits** (`PAGE-IN-GET-MAP-BITS`, `pf` 1090-1108): `r` := the
   region of `v` (stop H2 if none); `bits` := bits 14-23 of `r`'s
   region-bits word. If `bits`' map status is 0, 1 or 7, stop H3 (the
   microcode halts in `D-SWAPAR` after step 8; the runtime checks here so
   the stop has no effect). Then step 5 may change `bits`.
3. **Partition.** Unless fresh, `p + size - 1` must be below the
   partition's page count (`A-DISK-MAXIMUM`); else stop H4 (`dk` 12
   checks the first page only; a list running past the partition is
   refused by the disk primitive, section 19).
4. **Frames.** Add `size` - 1, the pages step 1 appended, to
   `%COUNT-DISK-PAGE-READ-APPENDS` (A 207) (`pf` 740). Then for each of
   the `size` pages, in order: find a frame
   (section 6), evicting its page (section 7); write the CCW word
   `frame` x 400 + 1 at the next swap-in CCW address, starting at 740,
   and add 1 to `%COUNT-DISK-PAGE-READS` (A 153) (`SWAPIN1`, `pf`
   1037-1044). Then the last CCW word := itself - 1 (chain bit clear,
   `pf` 1045-1048).
5. **MAR.** If `v` lies within [`%MAR-LOW` with bits 0-7 and 24-31
   cleared, `%MAR-HIGH` with bits 0-7 set and bits 24-31 cleared],
   compared as 32-bit integers, `bits` := `bits` with bits 20-23 (status
   and access) := 0110: map status 6, access 1 (`pf` 1100-1108). With
   the boot's values (77777777 and 77777776 with `DTP-FIX`, `up`
   666-669) only page 177777 lies within, and no page there is swapped
   in. The check is of the first page only and `bits` serves every page.
6. **Transfer**, unless fresh: one read through section 9 of `size`
   pages from partition page `p`, CCW list at 740 (`pf` 1053-1058).
7. **Fresh fill**, if fresh (`size` is 1; `CZRR`, `pf` 1154-1171): every
   word `i` (0-377) of the frame := `v + i` with data type `DTP-TRAP` (0)
   and CDR code 0, written physically; `%COUNT-FRESH-PAGES` (A 156) + 1.
8. **Make known** (`SWAPIN2`, `pf` 1059-1087): `%COUNT-DISK-PAGE-READ-OPERATIONS`
   (A 176) + 1, fresh or not. Then for page `k` = 0 .. `size` - 1 with
   frame `f_k` read back from the CCW list (bits 8-21; at or past `n`
   stops H11): insert page `p + k` (section 10.2) with
   swap status 1 for `k` = 0 and 3 (prepaged) for the rest, PHT2 bits
   `bits`, frame `f_k`.

The faulting access then retries; a write to a page whose `bits` give
map status 3 faults once more (section 4.2).

## 6. Finding a frame

`FINDCORE` (`pf` 753-796), from `b` := `findcore_scan`:

1. If `b` = `n`, `b` := 0 (`FINDCORE2`).
2. `w` := PPD[`b`]; `b` := `b` + 1.
3. If `b` = `findcore_scan`, go to the emergency (step 8): the scan has
   examined every frame but `findcore_scan` - 1.
4. `%COUNT-FINDCORE-STEPS` (A 173) + 1.
5. `x` := bits 0-15 of `w`. If `x` = 177777, go to step 1; an odd
   `x` or one at or past `limit` - 1 stops H11.
6. `e` := PHT1 at index `x`. If its swap status is 2 (flushable) or 3
   (prepaged), frame `b` - 1 is a candidate (step 7); otherwise go to
   step 1. Its valid bit is not tested here.
7. **Candidate.** When scavenging, and bits 0-24 of
   `%SCAVENGER-WS-ENABLE` are above `b` x 400 (`b` is the frame plus
   one), the candidate is skipped: go to step 1 (`COREFOUND`,
   `COREFOUND-PRE`, `pf` 843-865). Otherwise, for status 3 add 1 to
   `%COUNT-DISK-PREPAGES-NOT-USED` (A 203); `findcore_scan` := `b`; the
   victim is frame `b` - 1 with the entry at `x` (section 7).
8. **Emergency** (`FINDCORE3`, `pf` 777-783):
   `%COUNT-FINDCORE-EMERGENCIES` (A 174) + 1; run the ager (section 8)
   from `findcore_scan`; `b` := `findcore_scan`; go to step 1.

The comparisons are of unsigned frame numbers; `findcore_scan` is at most
`n` (it is set only to a frame plus one, and by the boot).

Two cases in which the CADR loops forever stop instead (H5): the sixth
emergency of one scan, and a scan that examines `n` + 1 frames with
neither a candidate nor an emergency (possible only with `findcore_scan`
= 0). The first bound is exact: nothing but the ager writes the table
during a scan, and with `%AGING-DEPTH` at most 3 a normal page is
flushable after the fifth emergency's pass (normal, age 0, 1, 2, 3,
flushable), so a sixth means no page ever will be (all wired, a depth
above 3, whose additions never change bits 0-2, or a scavenging scan
that skips every candidate).

## 7. Evicting

For victim frame `f` holding the entry at index `x` with PHT1 `e`
(`COREFOUND3` on, `pf` 871-1033). Also entered by
`%DELETE-PHYSICAL-PAGE` (section 12.5).

1. If `e`'s valid bit is clear, stop H6.
2. If page tracing or page-fault metering is on, stop U2 (section 15).
3. `e2` := PHT2 at `x` + 1. The page needs writing when `e`'s modified
   bit is set or `e2`'s map status is 4, 5 or 6; with map status 2 or 3
   and the bit clear it does not; map status 0, 1 or 7 with the bit
   clear stops H7 (`D-WRITEBACK-NEEDED`, `pf` 810-821).
4. **Write-back**, when needed (`COREFOUND1A`, `pf` 886-960):
   `%COUNT-DISK-PAGE-WRITES` (A 154) + 1; the CCW word at 700 :=
   `f` x 400 + 1. Then, when `%DISK-SWITCHES` bit 2 is set, append
   following pages: for `k` = 1, 2, ..., search for page `vp(e) + k`
   (`vp(e)` is `e`'s virtual page; the search uses bits 8-23, so page
   177777 + 1 is page 0, which the table never holds); stop appending
   when it is absent or is page 177777 (the CADR finds a dummy there,
   clean and read-only, which ends appending too), when its PHT1's modified bit is clear and its
   PHT2's map status is 2, 3, 5 or 6 (`D-WRITEBACK-NEEDED-CCW`, 0, 1 and
   7 stop H7), or when the next CCW address reaches 720. For an
   appended page with entry PHT1 `a`, PHT2 `a2`: PHT1 := `a` with the
   modified bit clear; if `a2`'s map status is 4, PHT2 := `a2` with map
   status 3 (read/write first again; access low bit clears with bit 22);
   `a2`'s frame at or past `n` stops H11;
   `%COUNT-DISK-PAGE-WRITE-APPENDS` (A 206) + 1;
   `%COUNT-DISK-PAGE-WRITES` + 1; next CCW word := `a2`'s frame x 400 + 1
   (`COREF-CCW-ADD`, `pf` 916-942). Then the last CCW word := itself - 1;
   `%COUNT-DISK-PAGE-WRITE-OPERATIONS` (A 177) + 1; one write through
   section 9 from partition page `vp(e)`, CCW list at 700;
   `%COUNT-DISK-PAGE-WRITE-WAITS` (A 200) + 1.
5. **Free** (`COREFOUND2`, `pf` 972-977): PPD[`f`] := 37777777777.
6. Delete the entry at `x` (section 10.3). The victim page's `xlate` entry
   goes with the PHT1 write.

The victim's own modified bit is not cleared: its entry is deleted. A
dummy victim (virtual page 177777, from `%CREATE-PHYSICAL-PAGE` or the
boot) has map status 2 and its modified bit clear, so it is never
written.

A write-back changes the scan pointer, the appended pages' entries,
the CCW words and the write meters before section 9 checks the
partition (H4), as the CADR does (`pf` 869-956 before `dk` 12), and
before the runtime's own geometry and run-light checks (section 9
steps 1 and 3). The runtime keeps that order: a stop at H4 leaves the
same half-done write-back the CADR's halt leaves.

## 8. The ager

`AGER` (`pf` 1173-1230), started from frame `s`:

1. `aging_scan` := `findcore_scan`; `m` := `s`.
2. If `m` = `n`, `m` := 0. `w` := PPD[`m`]; `m` := `m` + 1. A pass
   that reads `n` + 1 words without returning stops H5 (only
   `findcore_scan` = 0 allows it).
3. If `m` = `findcore_scan`, return (frame `findcore_scan` - 1, the one
   just taken, is skipped).
4. If bits 0-15 of `w` are 177777, go to step 2; an odd index or one at
   or past `limit` - 1 stops H11.
5. `e` := PHT1 at that index; by its swap status:
   - 1 normal: `%COUNT-AGED-PAGES` (A 157) + 1; PHT1 := `e` with swap
     status 4 and age 0 (`AGER2`). The CADR flushes the map here; the
     runtime's `xlate` entry goes with the write.
   - 4 age trap: if `e`'s age, compared as a signed 32-bit integer with
     the `%AGING-DEPTH` word, is at least it: `%COUNT-AGE-FLUSHED-PAGES`
     (A 160) + 1; PHT1 := `e` with swap status 2 (`AGER4`). Otherwise
     PHT1 := `e` + 10, a 32-bit addition (`AGER3`): with `%AGING-DEPTH`
     above 3 an age of 3 carries into the modified bit and on, as on the
     CADR (`up` 821 warns against it).
   - 0, 2, 3, 5: nothing.
   - 6, 7: stop H8.
6. Go to step 2.

It runs from `aging_scan` once in every disk transfer (section 9) when
`aging_scan` differs from `findcore_scan`, and from `findcore_scan` in an
emergency (section 6).

## 9. A disk transfer

`DISK-SWAP-HANDLER` (`dk` 8-29), for a read or a write of the pages a CCW
list names, starting at partition page `p0`:

1. The disk block is `b` = `A-DISK-OFFSET` + `p0` (`dk` 11-13). The
   controller's disk address `da` is cylinder `b` / `bc` in bits 16-27,
   head (`b` mod `bc`) / `bt` in bits 8-15 and sector (`b` mod `bc`) mod
   `bt` in bits 0-7, all other bits 0, where `bt` is
   `A-DISK-BLOCKS-PER-TRACK` and `bc` `A-DISK-BLOCKS-PER-CYLINDER`, the
   label's blocks per track and heads x blocks per track
   (`START-DISK-SWAP`, `dk` 50-63; `uc-cold-disk` 808-818). Both are
   A-memory words: a geometry the formula cannot use (`bt` 0 or above
   400, `bc` below `bt` or not a multiple of it, `bc` / `bt` heads above
   400) stops `UNIMPLEMENTED`, and a cylinder above 7777, which the
   CADR truncates into its field, stops H14; head and sector then fit
   their fields.
2. The transfer: the partition's transfer (section 19), which completes at once as
   usim's does (E5); a refusal stops H14.
3. Write 0 at the CPU run light (`dk` 15-17): the address is bits 0-23
   of the `%DISK-RUN-LIGHT` word + 2, taken in the 24-bit form of design
   4.3; one that is not in the X-bus window stops H13 before step 2.
   The CADR writes it unchecked; H13 is the runtime's bound, so the
   write cannot fault inside the handler.
4. `t1` := the clock read `lm_clock_read_us` (device contract 5.1; section 19).
5. If `aging_scan` differs from `findcore_scan`, run the ager from
   `aging_scan` (`dk` 19-20), in the microcode's place: after the
   transfer has started (and, in usim, ended) and before the wait.
6. `t2` := the clock read `lm_clock_read_us`; `%DISK-WAIT-TIME` (A 205) +=
   `t2` - `t1`, 32-bit (`dk` 22-25).
7. Write 37777777777 at the CPU run light (`dk` 26-28).

`A-DISK-IDLE-TIME` (A 331), which the handler zeroes, is not modelled
(state.json). The disk primitive owns the disk run light at
`%DISK-RUN-LIGHT`, the controller registers and the completion words.

## 10. Table operations

### 10.1 Search

`SEARCH-PAGE-HASH-TABLE` (`pf` 661-673) is `lm_pht_search` (include/lm/pht.h)
on the page's bits 8-23, over the declared table. It ends at the entry
naming the page (found) or at the first entry whose valid bit is clear
(absent; the hole an insert takes); the hash is `layout.json`
`page_hash_table` `hash`. `LM_PHT_NO_HOLE` and `LM_PHT_PAST_LIMIT` stop
H9.

### 10.2 Insert

`PAGE-IN-MAKE-KNOWN` (`pf` 1116-1136), page `q`, swap status `s`, bits
`bits`, frame `f`:

1. Search for `q`; it must end absent at hole `h` (found stops H10).
2. PHT1 at `h` := 1200000000 + 100 (valid) + `s` + `q` x 400.
3. PHT2 at `h` + 1 := 1200000000 + `bits` x 40000 + bits 0-13 of `f`.
4. PPD[`f`] := `h`.

`f` is below `n` (section 6, or checked by `%PAGE-IN`).

### 10.3 Delete

`COREFOUND2` to `PHTDELX` (`pf` 972-1033; `layout.json` `page_hash_table`
`end` `delete`), hole `h` := the deleted entry's index:

1. PHT1 at `h` := 1200000000 (invalid). PHT2 at `h` + 1 is not written.
2. `j` := `h` + 2, less `limit` when not below it.
3. `e` := PHT1 at `j`. If its valid bit is clear, the deletion is done.
4. `t` := `h` when `e`'s virtual page is 177777 (a dummy always moves);
   else the hash of `e` (the hash of `e` as an address, which is the
   hash of its virtual page).
5. The entry moves when `h` lies cyclically in [`t`, `j`]: when `t` <=
   `j`, iff `t` <= `h` <= `j`; when `t` > `j`, iff `h` >= `t` or `h` <=
   `j`. Otherwise `j` := `j` + 2 (wrapping as in step 2) and go to
   step 3.

When `j` has advanced `limit` / 2 entries since the deletion began, the
deletion stops H9: only dummies, which always move, can carry the hole
round a table with no other hole (a guest that fills the table through
`%CREATE-PHYSICAL-PAGE` or stores), and the CADR walks it forever.
6. **Move** (`PHTDEL6`, `pf` 1000-1018): PHT2 at `h` + 1 := PHT2 at `j`
   + 1; for that word's frame `g` (bits 0-13; at or past `n` stops H11), PPD[`g`] := bits 16-31 of
   PPD[`g`] kept, bits 0-15 := `h`; PHT1 at `h` := `e`; `h` := `j`; go to
   step 1.

The order of
the writes within a move is the microcode's; at a boundary only the
result is seen.

## 11. Meters and the system communication area

Every meter is a 32-bit word in the A-memory window that the pager
increments with a 32-bit wrap; each count is given at its step above.

| A | Meter | Counted |
|---|---|---|
| 153 | `%COUNT-DISK-PAGE-READS` | 5.4, per page |
| 154 | `%COUNT-DISK-PAGE-WRITES` | 7.4, victim and appends |
| 156 | `%COUNT-FRESH-PAGES` | 5.8 |
| 157 | `%COUNT-AGED-PAGES` | 8, normal to age trap |
| 160 | `%COUNT-AGE-FLUSHED-PAGES` | 8, age trap to flushable |
| 173 | `%COUNT-FINDCORE-STEPS` | 6.4 |
| 174 | `%COUNT-FINDCORE-EMERGENCIES` | 6.8 |
| 176 | `%COUNT-DISK-PAGE-READ-OPERATIONS` | 5.9, also for a fresh page |
| 177 | `%COUNT-DISK-PAGE-WRITE-OPERATIONS` | 7.4 |
| 200 | `%COUNT-DISK-PAGE-WRITE-WAITS` | 7.4 |
| 202 | `%COUNT-DISK-PREPAGES-USED` | 4.1 |
| 203 | `%COUNT-DISK-PREPAGES-NOT-USED` | 6.7 |
| 205 | `%DISK-WAIT-TIME` | 9.6, by the clock difference |
| 206 | `%COUNT-DISK-PAGE-WRITE-APPENDS` | 7.4 |
| 207 | `%COUNT-DISK-PAGE-READ-APPENDS` | 5.1 |

Not maintained: the map-reload and PDL-buffer meters (A 146, 147, 150-152,
163; state contract X2), and the reverse level-1 map that the level-1
reload writes into system-communication words 440-477 (`pf` 362-385),
which nothing in Lisp reads (design 4.4). The fault path writes nothing
else in the system communication area; the CCW lists at 700-717 and
740-777 (32 words at most: the quantum is 5 bits, and `SWAPIN1` does
not check `DISK-SWAP-IN-CCW-MAX`, 760) are ordinary wired words the guest
can read and are written as given.

## 12. Misc instructions

Each pops its arguments (last argument on top), returns its value in `t`
and delivers it (instruction contract 6.6). A fault inside one runs as
section 3 describes.

### 12.1 `%PAGE-STATUS` (MISC 431, `XPGSTS`, `pf` 1370-1384)

Argument: an address word `a` (whole; the search uses bits 8-23). Absent:
NIL. Found with PHT1 `e`: `r` := `DTP-FIX` with bits 0-24 of `e`. If
`e`'s modified bit is clear and PHT2's map status is 4 or more, `r` gets
the modified bit set. Returns `r`. Writes nothing.

### 12.2 `%CHANGE-PAGE-STATUS` (MISC 401, `XCPGS`, `pf` 1275-1307)

Arguments: address `a`, swap status `s`, access-status-and-meta bits `m`.
`s` and `m` are taken as bits 0-29 (`Q-TYPED-POINTER`) and NIL means
"leave". Search for bits 8-23 of `a`'s pointer. Absent: returns NIL,
writes nothing. Found: if `s` is not NIL, PHT1 := PHT1 with bits 0-2 :=
bits 0-2 of `s`; then if `m` is not NIL, PHT2 := PHT2 with bits 14-23 :=
bits 0-9 of `m`. Returns T. No range check, as on the CADR: a status of
0, 6 or 7 stops at the page's next fault (H1), a map status of 0, 1 or 7
at its next fill (`LM_MEM_HALT`). The CADR flushes the page's map; the
runtime's `xlate` entry goes with either write, and with neither write no
`xlate` change is needed. The collector's region updates
(`UPDATE-REGION-PHT`, `sa` 840-856) use the same operation with one more
case, "forget": PHT1's modified bit cleared and its virtual page set to
177777 before the status is stored (`pf` 1290-1292); Lisp cannot ask for
it (bit 31 is outside `Q-TYPED-POINTER`).

### 12.3 `%COMPUTE-PAGE-HASH` (MISC 363, `XCPH`, `pf` 675-688)

Argument: an address; returns the `layout.json` hash of bits 0-24 of its
pointer as a fixnum (bit 24 enters the hash's bit 20, which the mask
removes for any table below 2^20 words). Writes nothing.

### 12.4 `%CREATE-PHYSICAL-PAGE` (MISC 402, `XCPPG`, `pf` 1309-1337)

Argument: a physical address `pa`; frame `f` := bits 8-21. If `f` >= `n`,
stop H12 (the CADR grows the PPD; "memory board construction starts",
`sys/sys/qmisc.lisp` 21-23). Find the first entry from index 0 upward,
stepping by 2, whose valid bit is clear; none below `limit` stops H9.
At that index `h`: PHT1 := 1277777502 (a dummy: virtual page 177777,
valid, flushable); PPD[`f`] := `h`; PHT2 := 1250000000 + `f` (read only,
access 2, meta 0). Returns T. The entry is at the first hole, not at a
hash, and is found by the replacement scan through the PPD.

### 12.5 `%DELETE-PHYSICAL-PAGE` (MISC 403, `XDPPG`, `pf` 1339-1351)

Argument: a physical address; `f` := bits 8-21. `f` >= `n` stops H12.
If bits 0-15 of PPD[`f`] are 177777, returns NIL. Otherwise evicts frame
`f` with the entry at that index (section 7, from step 1, whatever its
swap status, wired included) and returns T. `findcore_scan` is
unchanged.

### 12.6 `%FINDCORE` (MISC 444, `XFINDCORE`, `pf` 751-753)

No arguments. Finds a frame (section 6, not scavenging) and evicts its page (section 7);
returns the frame number as a fixnum. The frame is then in no table:
the caller passes it to `%PAGE-IN` or `%CREATE-PHYSICAL-PAGE`
(`WIRE-PAGE`, `PAGE-IN-WORDS`, `sys/io/disk.lisp` 1303-1318, 1910-1945).

### 12.7 `%PAGE-IN` (MISC 445, `XPAGE-IN`, `pf` 1353-1365)

Arguments: frame `f`, virtual page `vp` (bits 0-15 used). If the table
holds `vp`, returns NIL. Otherwise `f` := bits 0-24 of the argument;
`f` >= `n` stops H12 (the CADR writes PPD[`f`] wherever it lands). Section
5 steps 2 and 5 for `v` = `vp` x 400 (`PAGE-IN-GET-MAP-BITS`, `pf` 1360,
with its MAR check), then insert `vp` with swap status 1
and frame `f` (section 10.2); returns T. No transfer and no meter: Lisp
has read the page already. `f` is not checked to be free, as on the CADR.

### 12.8 `%PHYSICAL-ADDRESS` (MISC 439, `XPHYADR`, `pf` 1386-1392)

Argument: an address word. A raw read of it, which may fault and swap the
page in (and for a device address calls the device's read); the value
read is discarded. Returns a fixnum: the page's frame (design 4.3) times
400 plus bits 0-7 of the address. For an X-bus or Unibus address the
frame is the address's own bits 8-21, the identity page the CADR's map
miss loads for the I/O windows (`PGF-MM0`, `pf` 405-412; `pf`
1389-1391). For the A-memory window it stops (design 4.3): the CADR
simulates that read without loading the map (`pf` 471-477) and returns
whatever map entry is left.

### 12.9 `%PAGE-TRACE` (MISC 294, `X-PAGE-TRACE`, `mt` 219-227)

Argument NIL: returns NIL and changes nothing (the trace is off from boot,
`cd` 674). Any other argument stops U2: the trace records micro-PCs.

## 13. Meta bits of a page that is not mapped

- A page the resident fill can fill (swap status 1 or 5, map status 2-5)
  takes its oldspace and extra-PDL flags from PHT2, as the map reload
  copies PHT2 (`map_loads` `reload`).
- Any other paged page whose map bit a typed access needs (absent, swap
  status 2-4, or map status 6) takes them from its region, as
  `GET-MAP-BITS` does (`pf` 199-224): bits 18 and 19 of the region-bits
  word of `lm_region_number`'s region for `v`. No fault, no table write, no meter (A
  163 is X2). A page in no region stops H2.

Both agree with the CADR whenever a resident page's PHT2 meta bits equal
its region's. The pager makes them equal at swap-in (section 5 step 2)
and the collector keeps them equal through `UPDATE-REGION-PHT`; only a
Lisp `%CHANGE-PAGE-STATUS` with other bits can make them differ, and then
the CADR's answer depends on whether its map happens to hold the page
(P2).

## 14. Comparison and determinism

### 14.1 Words compared

A checkpoint compares all of guest memory less the
exclusions the engine design names (docs/microcode-engine.md 7.2), so at every checkpoint these are
compared bit for bit:

- every word of the PHT, both words of every entry, holes included (a
  hole's PHT2 keeps what the last occupant left, section 10.3);
- every PPD word, `n` of them;
- the CCW list words;
- the meters of section 11 and the Lisp-visible words of section 2;
- `findcore_scan` and `aging_scan` as state-image MACH fields;
- the CPU and disk run lights where the image records the TV buffer.

Not compared: the contents of free frames (X6), the meters of X2.

The checkpoints of the S3.2 gate are the S0.7 version 2 exports,
`s07v2-first` (boundary 1, 8192 frames) and `s07v2-listener` (boundary
250000000), and any image a narrowing round writes between them. Between
those two the reference boots with `%FINDCORE` and `%PAGE-IN` executed 87
times each, `%CHANGE-PAGE-STATUS` 133 times and `%PAGE-STATUS` 178 times
(`catalog/frequency.txt`), moves `findcore_scan` from 263 to 2560, and
writes no block (evidence/S0.7.md): every eviction in that window takes a
clean or dummy page. A partial image compares the table words in the
frames it records (docs/microcode-engine.md 7.2).

### 14.2 Determinism

Given the state at a boundary and the event log, every action of the
fault path is determined: the scan order, the victims, the appends, the
ager's changes, the table positions, the frames and the meters are
functions of guest memory, `findcore_scan` and `aging_scan`; the page
contents a read brings in are the disk image's; the only inputs from
outside are the two clock reads of each transfer (section 9), whose
values the clock gives deterministically under replay. A fault that
needs no transfer (a swap-status change, a fresh page whose victim is
clean, the read/write-first update) reads no clock.

What the runtime does not reproduce, and why no compared word depends on
it: the CADR's map faults that only reload the map (they change no table
word, state contract 4), the level-1 reverse map and map meters
(section 11), and the interval during which the disk is busy (E5: only
`%DISK-WAIT-TIME`, through the clock reads, and the lights' on-time).

## 15. Stops

Every stop is checked before the step that would write; the CADR halts
(`ILLOP`) or loops in each, so no later state is compared.

| | Condition | CADR |
|---|---|---|
| H1 | A fault finds the page's entry with swap status 0, 6 or 7 | `ILLOP` (`pf` 429-430, 1119) |
| H2 | The page lies in no region (address-space map) | `ILLOP` (`pf` 215, 722, 1093) |
| H3 | The region's map status is 0, 1 or 7 (a free region) | `D-SWAPAR` (`pf` 1128, 1139-1149) |
| H4 | The swap-in's pages run past `A-DISK-MAXIMUM`, or a write-back's first page does | `ILLOP` (`dk` 12) |
| H5 | The replacement scan can find no frame (section 6), or an ager pass cannot end (section 8) | loops forever |
| H6 | The victim's entry is invalid | `ILLOP` (`pf` 872) |
| H7 | A page to be evicted or appended has map status 0, 1 or 7 and a clear modified bit | `D-WRITEBACK-NEEDED` (`pf` 812-820) |
| H8 | The ager finds swap status 6 or 7 | `D-AGER` (`pf` 1202-1203) |
| H9 | A search reads no hole in a lap or an entry would run past `limit`; `%CREATE-PHYSICAL-PAGE` finds no hole | hangs, or reads past the table; `ILLOP` (`pf` 1314) |
| H10 | An insert finds the page already present | `ILLOP` (`pf` 1119) |
| H11 | A PHT index read from a PPD word is odd or at or past `limit` - 1, or a frame read from PHT2 or a CCW word is at or past `n` | reads or writes past the tables |
| H12 | A frame argument at or past `n` | `%CREATE-PHYSICAL-PAGE` grows the PPD, `%PAGE-IN` writes past it, `%DELETE-PHYSICAL-PAGE` `ILLOP`s (`pf` 1344) |
| H13 | The CPU run-light address is not in the X-bus window | a mapped write that may fault inside the handler |
| H14 | The transfer refuses (a list past the partition, a frame at or past `n`), or the disk address's cylinder is above 7777 (section 9 step 1) | reads or writes outside the partition or memory |
| H15 | `%PAGE-STATUS`, `%CHANGE-PAGE-STATUS` or `%PAGE-IN` names page 177777 | matches the first dummy on its chain |
| H16 | The read/write-first or forced read-only write path finds the page absent from the table | `ILLOP` (`pf` 594, 609) |
| U1 | An access to a page with map status 6 (MAR) | `PGF-MAR` |
| U3 | `%MODE-FLAGS` bit 9, 14 or 15 set at a fault (section 3) | fresh fill, `ILLOP` (`pf` 708), or scavenger victim choice |
| U2 | Page tracing or page-fault metering (`%METER-MICRO-ENABLES` bit 0, `%%METER-PAGE-FAULT-ENABLE`, `sys/cold/qcom.lisp` 1393) at an eviction or swap-in; `%PAGE-TRACE` with a non-NIL argument | records the micro-PC (`mt` 167-192, 233-274) |

H stops report as the funnel's `LM_MEM_HALT` does (the page, the
condition); U stops as `UNIMPLEMENTED`.

## 16. Worked examples

All with 8192 frames: `limit` 100000, mask 177776.

**A swap-in.** A read faults on virtual address 5162400 (page 12345),
absent, region bits field 1364 (read/write first, access 2, meta 64: not
old, not extra-PDL, structure), `%DISK-SWITCHES` 14 and quantum 0. The
hash is 47002. Suppose `findcore_scan` and `aging_scan` are both 4320,
frame 4320 holds a normal page and frame 4321 a dummy at index 3010
(flushable, clean). The scan: `%COUNT-FINDCORE-STEPS` + 2 (frames 4320
and 4321), `findcore_scan` := 4322, PPD[4321] := 37777777777, PHT1 at
3010 := 1200000000 and the entries after it move as section 10.3 says.
CCW word 740 := 2150401, then 2150400. The transfer: `aging_scan` 4320
differs from 4322, so the ager runs from 4320: `aging_scan` := 4322; the
page in frame 4320 becomes age trap with age 0 (`%COUNT-AGED-PAGES` + 1);
PPD[4321] is read, the count reaches 4322 and the pass ends, skipping
frame 4321. Block `A-DISK-OFFSET` + 12345 is read into frame 4321. Make known: PHT1 at
47002 := 1205162501, PHT2 at 47003 := 1257204321, PPD[4321] := 47002;
`%COUNT-DISK-PAGE-READS` + 1, `%COUNT-DISK-PAGE-READ-OPERATIONS` + 1.

**Its first write.** A write to the page faults read/write first: PHT1
at 47002 := 1205162541 (modified), PHT2 := 1263204321 (field 1464: map
status 4, access 3).

**Aging it.** An ager pass finding the modified page normal: PHT1 :=
1205162544 (age trap, age 0, modified kept), `%COUNT-AGED-PAGES` + 1.
With `%AGING-DEPTH` 0 the next pass makes it flushable, 1205162542; with
depth 1 the next pass makes it 1205162554 (age 1) and the one after
flushable.

**`%CREATE-PHYSICAL-PAGE` of 7777400** (frame 17777) with the first hole
at index 0: PHT1 at 0 := 1277777502, PPD[17777] := 0, PHT2 at 1 :=
1250017777.

## 17. Unverified points

- **P1** That the runtime's table, PPD, scan pointers and meters equal
  the reference's at both S0.7 checkpoints is the S3.2 gate itself: the
  lockstep boot from `s07v2-first` to `s07v2-listener` (S3.10) closes
  it. A differing word is a reported divergence, never an exclusion.
- **P2** That every resident entry's PHT2 bits 18-19 equal its region's
  map bits (section 13): a check over both S0.7 exports closes it. If it
  fails, the rule stays (PHT2 for a fillable page) and the differing
  pages are listed as a divergence to investigate.
- **P3** The ager compares the age with `%AGING-DEPTH` as signed 32-bit
  integers (the ALU's conditional jump). Only a word at or above
  2^31 tells signed from unsigned; the default is signed. A CADR
  hardware-manual check of `JUMP-GREATER-OR-EQUAL` closes it.
- **P4** `%DISK-WAIT-TIME`'s increment equals the reference's when the
  clock's reads match usim's (plan S3.4); the A 205 word at the Listener
  checkpoint confirms it. If it cannot be matched, the word is added to
  the state contract's exclusions by name with that reason.
- **P5** No device input is serviced inside a transfer's wait in either
  engine: usim completes the transfer before the next microinstruction
  (E5) and delivers logged events at boundaries (docs/lockstep.md 2). A logged
  event whose count falls inside a faulting instruction would show it.
  The wait's `CHECK-PAGE-READ` (`dk` 135) could also take a pending 60 Hz
  tick, which updates the hidden TV clock counter; the runtime takes it
  at the boundary. The Listener checkpoint's `tv_clock_counter` confirms
  the two agree; if not, the tick is delivered inside the transfer.

## 18. Interfaces

The runtime exposes, in `src/core/pager.c` and `include/lm/pager.h`
(spelled as design 7 says):

- **`lm_pager_attach(vm, disk)`**: installs the pager as the funnel's,
  with the paging partition `disk` (section 19, Boot) or none (none, or
  a size of 0), when a fault that needs a transfer stops
  `UNIMPLEMENTED`. The pager's copy is the partition's one home.
- **`lm_pager_detach()`**: removes the pager from the funnel and
  forgets the partition, so no later machine inherits it.
- **`lm_pager_partition()`**: the declared partition, or none; the
  allocator (section 4 of the allocator contract), the disk layer's
  attach (device contract 2.4) and the state image writer
  (state contract 2.2) read it.
- **`lm_pager_fault(vm, f, modifiers, forced, &written)`**: section 3
  for the funnel's fault report `f` (page, read or write); `modifiers`
  holds fresh and scavenging, `forced` makes a write to a read-only page
  a forced write. Returns the funnel's status: on success the access is
  repeated, unless `written` says the pager performed the write itself
  (a forced or inhibited read-only write); else the trap
  (`WRITE-IN-READ-ONLY`) or stop it recorded.
- **`lm_pager_touch(vm, va, create)`**: the allocator's page touch
  (allocator contract 3 step D): a raw read of `va` whose fault, if
  any, runs `lm_pager_fault` with the fresh modifier when `create`. It
  takes the
  instruction, as design 7 says, because the allocator runs inside one.
- **`lm_pager_meta_bits(vm, page, &flags)`**: section 13, the oldspace
  and extra-PDL flags of a page the funnel's typed dispatch cannot
  fill.
- **`lm_pager_representation(vm, va, &rep)`**: the representation type in the
  meta bits (PHT2 bits 16-17) of the page holding `va`, which the
  caller has just accessed, so the page has an entry; a page with none
  stops (instruction contract 19.13).
- **`lm_pager_page_status(vm, a, &found, &status)`**,
  **`lm_pager_change_status(vm, a, swap, bits, forget, &found)`**:
  sections 12.1 and 12.2, for the misc rows and the collector's region
  updates; `found` false when the table lacks the page, nothing written.
- **`lm_pager_findcore(vm, scavenging, &frame)`**: sections 6 and 7.
- **`lm_pager_evict(vm, frame, &done)`**: section 12.5; `done` false
  when the frame holds no hashed page.
- **`lm_pager_fault_needs_disk(vm, va, &needs)`**: `needs` says
  whether resolving a fault on `va` now would run a transfer (section 5
  step 6, or a write-back in section 7), computed without changing
  machine state; the device contract (section 10) uses it where the
  microcode may not swap. It is a pager operation like the others: it
  begins with the start step (section 3) and returns the funnel's
  status, `LM_MEM_OK` with the answer, or the status of what stopped
  the question (`LM_MEM_SERVICE_LIMIT`, a table search's stop, a frame
  at or past `n`) with `needs` unset, so a caller never reads a stop
  as "needs a transfer".
- **`lm_pager_page_in(vm, frame, vpage, &done)`**,
  **`lm_pager_create_frame(vm, pa)`**: sections 12.7, 12.4.

Each returns the funnel's status (design 7: the pager runs inside the
funnel, with no instruction of its own), except `lm_pager_touch` (true,
or false after a stop), `lm_pager_attach` and `lm_pager_detach`
(nothing) and `lm_pager_partition` (the partition or none). The
misc rows of section 20 are thin handlers over these.

## 19. Dependencies

- **Disk primitive (S3.9, docs/device-contract.md 2.4)**: the pager
  reaches the disk through the transfer the boot declares with the
  partition (`lm_pager_disk_t`, include/lm/pager.h), normally
  `lm_pager_disk_transfer(vm, command, clp, da)`: the disk primitive's
  controller command (device contract 2.4, the same transfer
  `lm_disk_transfer` runs for `%DISK-OP`) with the CCW list at physical
  word `clp` and the controller disk address `da` of section 9 step 1,
  returning the funnel's status. It runs one synchronous
  transfer, read or write, of the frames the CCW list names (each word
  frame x 400 + chain bit, the last with the bit clear, at most 20
  words at 700 or 40 at 740) to or from consecutive blocks from `da`,
  refusing a frame at or past
  `n`, as `START-DISK-SWAP` and `DISK-COMPLETION` do, including the
  disk run light, the controller-visible words and any read-compare
  `%DISK-SWITCHES` bits 0-1 ask for; it refuses a list longer than the
  CCW area or running past the paging partition.
- **Boot (S3.1)**: `lm_boot` declares the paging partition through
  `lm_pager_attach` (block offset and page count, `A-DISK-OFFSET` and
  `A-DISK-MAXIMUM` from the label; `lm_load` declares an image's, state
  contract 6.2) and sets `findcore_scan`, `aging_scan`, the table and the
  PPD as the boot leaves them (refused when `findcore_scan` is 0 while
  `aging_scan` is not, as no ager pass could end, `cd` 807-822), with `%SYS-COM-MEMORY-SIZE` equal to the
  store's size.
- **Allocator (S3.3)**: `lm_region_number(vm, va, &region)` and
  `lm_region_bits(vm, region, &bits)` (allocator contract 12) give the
  region holding `va`, or none, as `XRGN` does (`pf` 1250-1271), and its
  bits; the allocator touches each page `CONSF` touches through
  `lm_pager_touch` (section 18).
- **Collector (S3.3a and later)**: passes the scavenging modifier, and
  uses `lm_pager_change_status` for `UPDATE-REGION-PHT`.
- **Clock (device contract 5.1, 9)**: `lm_clock_read_us(vm, &us)`, the
  clock device's one read: it gives the 32-bit value the CADR's
  `READ-MICROSECOND-CLOCK` assembles, sets the clock latch to it and
  advances virtual time by one, as a Lisp read does. Steps 4 and 6 of
  section 9 call it, so a Lisp read split by a swap sees the latch the
  swap left. It fails only without deterministic time (no host clock),
  so the swap checks for deterministic time before it acts and stops
  `UNIMPLEMENTED` naming the missing host clock there, never between
  its two reads.
- **Funnel (include/lm/mem.h)**: a write kind for forced writes, and the
  retry of section 3.

## 20. Catalog rows

`%PAGE-STATUS`, `%CHANGE-PAGE-STATUS`, `%COMPUTE-PAGE-HASH`,
`%CREATE-PHYSICAL-PAGE`, `%DELETE-PHYSICAL-PAGE`, `%FINDCORE`,
`%PAGE-IN`, `%PHYSICAL-ADDRESS` and `%PAGE-TRACE` (MISC 431, 401, 363,
402, 403, 444, 445, 439, 294) are `specified` in
`profiles/100/catalog/contracts.json` by this contract.
`%REGION-NUMBER` and `%AREA-NUMBER` belong to the allocator contract.
