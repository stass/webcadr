# Allocator contract: areas, regions, the extra PDL and its write barrier

Specifies no code: microcode 323 implements what it describes. The design.md references are to design.md at 52fa4de.

This contract fixes how the runtime allocates guest storage (design.md
section 8.1, plan.md S3.3 and S3.3a): the area and region tables it
reads and writes, the cons caches, how a region is chosen and grown,
what happens when an area needs a new region, where numbers are consed
and how the extra PDL is reset, and the write barrier that copies an
extra-PDL object out when a pointer to it is stored. It also gives the
miscellaneous instructions and microcode functions that allocate or
build pointers. It is written for the implementer of the runtime, who
works from it and the profile tables alone; every statement cites the
System 100 microcode it comes from.

Citations name files of the System 100 release by path and line:
`uc-sa` is `sys/ucadr/uc-storage-allocation.lisp`, `uc-tr`
`sys/ucadr/uc-transporter.lisp`, `uc-parameters`
`sys/ucadr/uc-parameters.lisp`, `uc-fctns` `sys/ucadr/uc-fctns.lisp`,
`uc-pf` `sys/ucadr/uc-page-fault.lisp`, `uc-cold`
`sys/ucadr/uc-cold-disk.lisp`, `defmic` `sys/cold/defmic.lisp`,
`qcom` `sys/cold/qcom.lisp`. Microcode labels are given with them.
Numbers are octal unless marked decimal; misc numbers in catalog ids are
decimal, as in the catalog. Error-table addresses are octal I-memory
addresses of `strata/ucode.dl` `error_table` (`sys/ubin/ucadr.tbl`). Word
fields are `word.dl`'s: pointer bits 0-24, data type bits 25-29, CDR
code bits 30-31; "typed pointer" is bits 0-29. State fields are those of
`docs/state-contract.md`; A-memory addresses are `state.json`'s.

The garbage collector itself (scavenging, the flip, transport of
old-space pointers) is out of scope; section 10 says where the runtime
meets it and what it does then.

## 1. Tables and registers

**Area and region tables.** Each table is a fixed area of 400 words,
indexed by area or region number 0-377 (`SIZE-OF-AREA-ARRAYS`, decimal
255, is the largest index; `layout.dl` `constants`). Origins are
`layout.dl` `area_layout`; the microcode reaches each through an
`A-V-` register holding the origin (`GET-AREA-ORIGINS`, uc-sa 858-878),
which the runtime derives from the layout:

| Table | Origin | Index | Word |
|---|---|---|---|
| `REGION-ORIGIN` | 3400 | region | fixnum: first address |
| `REGION-LENGTH` | 4000 | region | fixnum: words |
| `REGION-BITS` | 4400 | region | fixnum: `layout.dl` `region_bits` fields |
| `REGION-FREE-POINTER` | 5000 | region | fixnum: words allocated, relative to the origin |
| `ADDRESS-SPACE-MAP` | 125400 | quantum | four 8-bit bytes per word: the region number owning each quantum, 0 for free space or a fixed area |
| `REGION-GC-POINTER` | 126000 | region | fixnum: the scavenger's position |
| `REGION-LIST-THREAD` | 126400 | region | the next region of the same area; at the end of the list, bit 24 (`BOXED-SIGN-BIT`, uc-parameters 125) set and bits 0-23 the area number (`REGION-TO-AREA`, uc-pf 1238-1244) |
| `AREA-REGION-LIST` | 127400 | area | the first region of the area, or an end marker as above |
| `AREA-REGION-BITS` | 130000 | area | the region bits a new region of the area starts from |
| `AREA-REGION-SIZE` | 130400 | area | fixnum: the usual size of a new region |
| `AREA-MAXIMUM-SIZE` | 131000 | area | fixnum: the area's limit, 37777777 for none |

Region bit fields used here (`layout.dl` `region_bits`): space type
bits 9-12 (FREE 0, OLD 1, NEW 2, NEW1-NEW6 3-10, STATIC 11, FIXED 12,
EXTRA-PDL 13, COPY 14), scavenge enable bit 8, representation type bits
16-17 (LIST 0, STRUCTURE 1), extra-PDL meta bit 18 (0 means the region
is extra PDL), old-space meta bit 19 (1 means not old space). The
address-space quantum is 40000 words (`%ADDRESS-SPACE-QUANTUM-SIZE`,
qcom 794): quantum `q` covers addresses `q*40000` to `q*40000+37777`, and
its byte is byte `q mod 4` (bits `8*(q mod 4)` up) of map word `q div 4`
(`ADDRESS-SPACE-MAP-WORD-INDEX-BYTE`, `-BYTE-NUMBER-BYTE`, `-BYTE-MROT`,
uc-parameters 112-122; `ADDRESS-SPACE-MAP-LOOKUP`, uc-sa 780-787).
Dynamic regions lie at or above `A-V-FIRST-UNFIXED-AREA`, 1100000
(`layout.dl` `area_layout` `dynamic_origin`; uc-sa 869-878).

All table words are read and written raw through the funnel (design
4.5). Tables at or above the wired size (126000) can fault; a fault is
the pager's and completes inside the access (design 8.2).

**Registers.**

| A | Register | Set | Role here |
|---|---|---|---|
| 42 | `A-CNSADF` | Lisp-visible (`DEFAULT-CONS-AREA`) | area spec for consing with no area given |
| 43 | `A-NUM-CNSADF` | Lisp-visible (`NUMBER-CONS-AREA`) | area spec for consing a number (section 6) |
| 64 | `A-INHIBIT-SCAVENGING-FLAG` | Lisp-visible | not `NIL`: no scavenging during allocation |
| 71, 72 | `A-REGION-CONS-ALARM`, `A-PAGE-CONS-ALARM` | Lisp-visible | counts of regions and pages created |
| 133 | `A-BACKGROUND-CONS-AREA` | Lisp-visible | area spec for extra-PDL copies (section 7) |
| 166 | `A-CONS-WORK-DONE` | Lisp-visible | 4 times the words allocated, 32-bit |
| 167 | `A-SCAV-WORK-DONE` | Lisp-visible | the scavenger's work count |
| 273-277 | `A-SCONS-CACHE-AREA`, `-REGION`, `-FREE-POINTER`, `-FREE-LIMIT`, `-REGION-ORIGIN` | hidden: `scons_cache[0..4]` | structure cons cache (section 3) |
| 300-304 | `A-LCONS-CACHE-` the same five | hidden: `lcons_cache[0..4]` | list cons cache |
| 262-267 | the scavenger's position | hidden: `scav[6]` | read only by `%GC-SCAV-RESET` and `UN-CONS` here |

`M-TRANSPORT-FLAG`, the bit of M-FLAGS that marks allocation inside
the transporter, is set and cleared within one copy (section 7) and is
never set at an instruction boundary; the runtime holds it as a
parameter of the allocation, not as state. The microcode's transient
registers (`A-CONS-TEM`, `A-CONS-NEW-*`, `A-TRANS-*`, M-B, M-K, M-S,
M-3, M-4) are not modelled (state contract, A 220-256).

## 2. Area specs

Every allocation takes an area spec, a typed word. `NIL` means
`A-CNSADF`'s typed pointer, read at the allocation (`LCONS`, `SCONS`,
`LCONS-D`, `SCONS-D`, uc-sa 198-200, 240-242). The spec is decoded only
when the cache misses (section 3), by `CONS-GET-AREA` (uc-sa 179-193):

1. A `DTP-SYMBOL`: replace the spec by the typed pointer of its value
   cell, the word at the symbol's address plus 1, read typed with
   `TRANSPORT` (`CONS-GET-AREA-1`; the access's outcomes are the funnel's, `D-TRANSPORT`, uc-parameters 1869, and the handlers it names, uc-tr 23-268).
2. Not a fixnum: trap `ARGTYP AREA M-S NIL CONS-GET-AREA` (error table
   4303; restart at `CONS-GET-AREA` 4301, which decodes the replacement
   from step 1).
3. A fixnum whose typed pointer exceeds `DTP-FIX` plus 377, which is
   every negative fixnum and every one above 377: the microcode traps
   from the delay slot of the return (4304), which has no error-table
   entry; which address the trap reports is unverified (section 11,
   U4). The runtime stops `UNIMPLEMENTED` naming the area spec.

The decoded spec, a fixnum 0-377 with its data type, is the area `a`.
The caches compare the undecoded spec, so a symbol spec always misses.

## 3. Allocation: `lm_alloc`

`lm_alloc(vm, rep, spec, n, transport, roots, &a)` allocates `n` words
(`n` below 2^25; the rows' sizes are 25-bit pointers) of
representation `rep` (LIST for `LCONS`, STRUCTURE for `SCONS`) and
returns the first address. `roots` names the words the caller holds
across the allocation, each tagged with the CADR register that holds
it, for the overflow purge (section 6); it is empty for every caller
but the number primitives. The words are not written; the caller
writes every one before anything else can read them. Steps, in order:

**A. Size.** If `n` is 0 or negative as a 32-bit value: trap
`CONS-ZERO-SIZE M-B` (error table 4354 for LIST, 4315 for STRUCTURE;
no restart) (`LCONS-N`, `SCONS-N`, uc-sa 202-203, 244-245).

**B. Cache.** Unless `transport`, and when the spec word equals the
cache's area word (`A-LCONS-CACHE-AREA` for LIST, `A-SCONS-CACHE-AREA`
for STRUCTURE), let `f` be the cache free pointer and `e = f + n`
(32-bit). If `e` is not greater than the cache limit (signed compare):
the result is `f`'s pointer, the cache free pointer becomes `e`, the
region is the cache region and the new relative free pointer is `e`
minus the cache origin; go to step F (uc-sa 204-212, 246-254). The fast
path touches no page: the limit is the end of the last page step D
touched.

**C. Region walk.** Decode the spec (section 2) to `a`. Read
`AREA-REGION-LIST[a]`. While the word has bit 24 clear, its pointer is
the region `r`; read `REGION-BITS[r]` and decide by space type:

| Space type | Not `transport` | `transport` |
|---|---|---|
| FREE (0), codes 15-17 | halt (`ILLOP`: the runtime stops `HALT` with a report) | halt |
| OLD (1), FIXED (12) | next region | next region |
| NEW to NEW6 (2-10) | consider | next region |
| STATIC (11), EXTRA-PDL (13) | consider | consider |
| COPY (14) | next region | consider |

(`D-CONS-1`, uc-sa 329-344; `CONS-CHECK-NEW`, `CONS-CHECK-COPY`,
318-325.) A considered region of the other representation type goes to
the next region; representation 2 or 3 halts (`D-SCONS-2`, `D-LCONS-2`,
347-360). A region of the right type is tried by `CONSF` (289-312):
read `REGION-LENGTH[r]` (pointer `L`) and `REGION-FREE-POINTER[r]`
(word `fpw`, pointer `fp`); if `fp + n > L` (signed), next region.
Otherwise the new free pointer word is `fpw` with its pointer replaced
by `fp + n`, read `REGION-ORIGIN[r]` (pointer `o`), and the result is
`o + fp`. The next region is `REGION-LIST-THREAD[r]` (`LCONS1`,
`SCONS1`, 280-284). When the walk reaches a word with bit 24 set, the
area needs a new region: section 4, or for the extra PDL section 6.

Bounds the runtime adds: a region pointer above 377 stops (the
microcode would index past its tables), and a walk longer than 400
regions stops (a cycle in the list); both report the area and the word.

**D. Page touch.** Touch each page the new words occupy, in address
order, by a raw read of the first allocated word and then of the same
offset in each following page, while the words remain (`CONSF`, uc-sa
302-312). A page is touched for creation (`M-DONT-SWAP-IN`, the pager
makes it present without reading disk) when it is not the page of the
first word, or when the first word starts its page; the first page,
when the first word is inside it, is touched normally. The touches are
the pager's `lm_pager_touch` (section 13).

**E. Fill the cache.** Unless `transport`, the cache of `rep` becomes
(`LCONS2` and `SCONS2` tails, uc-sa 228-236, 270-278): area = the
decoded spec word; region = `r`; origin = `o`; free pointer = the new
free pointer word plus `o` (an absolute address carrying the free
pointer word's data type); limit = 1 plus the free pointer minus 1
with bits 0-7 set, the start of the page after the last allocated word.

**F. Finish, not `transport`** (`SCAV0`, `SCAV0X`, uc-sa 378-388):
`A-CONS-WORK-DONE` += bits 0-24 of `n` shifted left 2 (32-bit wrap).
If the new count is not less than `A-SCAV-WORK-DONE` (signed) and
`A-INHIBIT-SCAVENGING-FLAG`'s typed pointer is `NIL`, the microcode
scavenges here: the runtime stops `UNIMPLEMENTED` naming the scavenger
(section 10). Then write `REGION-FREE-POINTER[r]` = the new free
pointer word.

**G. Finish, `transport`** (`SCAVT`, uc-sa 502-510): write
`REGION-FREE-POINTER[r]`; if `r` is a cache's region, set that cache's
area word to 0. The work count is not changed (the scavenger's count is
the GC's, section 10).

The free pointer word is written last, after the touches, so a trap or
stop before it leaves the region unchanged; a cache change of step B
or E is visible only after a completed step F.

## 4. A new region

**`RCONS`** (uc-sa 627-680), for area `a`, at least `n` words,
representation `rep`:

1. `t` = the sum of `REGION-LENGTH` over the area's regions, walked as
   in step C (whole words added, bits 0-24 kept). An area with no
   region has an end marker at its head; the microcode would index the
   tables by it, and the runtime stops with a report.
2. `s` = pointer of `AREA-REGION-SIZE[a]`, or `n` if that is not
   greater than `n`.
3. If `AREA-MAXIMUM-SIZE[a]`'s pointer `x` is not 37777777 and
   `x - t < s`: in `transport`, `s = n`; else if `n > x - t`, trap
   `AREA-OVERFLOW M-S` (error table 4754; no restart), and otherwise
   `s = x - t`.
4. `b` = `AREA-REGION-BITS[a]`. In `transport`: space type COPY and
   scavenge enable 1. Otherwise by `b`'s space type: FREE, OLD, COPY or
   codes 15-17 halt; FIXED traps `RCONS-FIXED` (error table 4764; no
   restart); the rest keep `b` as it is, scavenge enable included
   (`D-RCONS`, 688-702; the routine `RCONS-DYNAM` that would clear it is
   not reached in this microcode).
5. Set the old-space meta bit and the representation type `rep` in
   `b`; make the region (below), getting `r`.
6. Link it first, writing in this order: `AREA-REGION-LIST[a]` = its
   old word with the pointer replaced by `r`, then
   `REGION-LIST-THREAD[r]` = the old word (uc-sa 667-675).

The allocation then resumes at step C on region `r` (the jump to
`LCONS2` or `SCONS2`, uc-sa 548-555), so a region made too small (see
`MAKE-REGION` rounding) is passed over and another is made.

**`MAKE-REGION`** (uc-sa 709-766), size `s`, bits `b`:

1. Round `s` up to a quantum: `s = (s + 37777)` with bits 0-13 and 24-31
   cleared.
2. `A-REGION-CONS-ALARM` += 1; `A-PAGE-CONS-ALARM` += `s` shifted right
   8 (these happen even if the steps below trap).
3. Search the address-space map, first fit from `A-V-FIRST-UNFIXED-AREA`
   by quantum, for `s / 40000` consecutive quanta whose byte is 0. The
   limit is the smaller of the page number of
   `A-LOWEST-DIRECT-VIRTUAL-ADDRESS` (Lisp-visible) and `A-DISK-MAXIMUM`
   (A 315, the paging partition's size in pages, set by the boot from
   the disk label; the boot contract supplies it), kept to 16 bits and
   turned into an address by multiplying by 400 (uc-sa 716-723), so the
   search never passes 77777400; reaching it traps
   `VIRTUAL-MEMORY-OVERFLOW` (error table 5022; no restart).
4. `r` = pointer of the system communication word
   `%SYS-COM-FREE-REGION/#-LIST` (`layout.dl`
   `system_communication`); 0 traps `REGION-TABLE-OVERFLOW` (5033; no
   restart). The word is replaced by `REGION-LIST-THREAD[r]`. A free
   region number above 377 stops.
5. Write `REGION-ORIGIN[r]`, `REGION-LENGTH[r]` and `REGION-BITS[r]` as
   fixnums of the origin, `s` and `b`'s pointer bits; set the map byte
   of each quantum of the region to `r`; write `REGION-FREE-POINTER[r]`
   and `REGION-GC-POINTER[r]` as fixnum 0.

## 5. The extra PDL

`EXTRA-PDL-AREA` is area 24 (decimal 20), a fixed area at 132400 of
45400 words with one region, region 24, of space type EXTRA-PDL and
representation STRUCTURE (`layout.dl` `area_layout`; E8). The
microcode conses a number in the area spec `A-NUM-CNSADF` (`SCONS-T`,
uc-sa 196); `lm_alloc` takes that spec from the number primitives as
any other. Lisp sets `NUMBER-CONS-AREA` to the extra-PDL area on every
boot (`NUMBER-GC-ON`, `sys/sys/ltop.lisp` 161, 412); before that the
microcode's boot sets it from the scratch-pad default area (uc-cold
684-688), so early numbers are consed in working storage (E8: 40 at
boot, 24 at the Listener).

Allocation in the extra PDL is ordinary (section 3: space type
EXTRA-PDL is considered in either mode). A number stays there while
only registers, the PDL buffer and other extra-PDL words point to it;
the write barrier (section 7) copies it out when a pointer to it is
stored anywhere else.

## 6. Extra-PDL overflow

When the structure walk of step C ends for the decoded area `DTP-FIX`
24 (a symbol whose value is 24 counts; a LIST allocation there goes to
section 4 instead) (`SCONS5`, uc-sa 544-547): if `n` is greater than the
length the walk last read (the extra-PDL region's, 45400), the
allocation restarts as `SCONS-D`, in the default area (uc-sa 561-562).
Otherwise the microcode purges and resets (`EXTRA-PDL-OV`, 567-600):

1. **Purge**, in this order, each word that holds a pointer whose bits
   0-24 lie in 132400-177777 (the area, `A-V-EXTRA-PDL-AREA` to
   `A-V-MICRO-CODE-ENTRY-AREA`): run the write test (section 7) as
   if the word had been stored into the system communication word
   `%SYS-COM-TEMPORARY` (address 400 plus its index); when the test
   copies or finds a forward, its step 7 writes the new pointer into
   that word. A word the test leaves alone is never written there: the
   CADR only points `VMA` at the word without a write cycle
   (`EXTRA-PDL-PURGE`, 604-611; `EXTRA-PDL-TRAP-3`, uc-tr 512-514). The
   purged place then gets the (possibly new) word back from the test's
   result, not by reading the temporary. The places: M-ZR to M-J, then A
   40 to 145 (`A-VERSION` to `A-END-Q-POINTERS`), then the PDL buffer
   from its head to the top. The runtime purges, in the same order:
   the live operand pointers of the allocating primitive (below); the
   A words of 40-145 it holds (Lisp-visible, in the A-memory window);
   the regular PDL words from the PDL-buffer base to `sp` (section 7,
   rule 3), ascending. It does not purge `t`: at this point the CADR's
   M-T holds the allocation's free pointer, not the last value.

   M-ZR to M-J are live in the number routines: a bignum routine holds
   its operands there while it conses the result (for example
   `BSUB-OK`, `sys/ucadr/uc-arith.lisp` around 2947, keeps them in M-Q
   and M-R across `BNCONS`). A primitive that allocates in the number
   cons area therefore passes `lm_alloc` its live pointer operands as
   named roots, each tagged with the CADR register that holds it; the
   purge visits them in register order M-ZR, M-A to M-E, M-T, M-R,
   M-Q, M-I, M-J and the primitive reads them back after the
   allocation. A primitive that names no roots holds none across the
   allocation.

   The copy's own allocation (`transport`, section 7) never purges: if
   its walk reaches this point, the runtime stops `UNIMPLEMENTED`
   naming the area. The CADR would purge inside the write test that is
   copying, whose purge runs the same test again; a background cons
   area of 24 is the only way to get here.
2. **Reset**: `REGION-FREE-POINTER` of the region the walk last read =
   fixnum 0, and resume at step C on that region (`SCONS2`).

E8 never saw the extra PDL fill (37433 of 45400 words used after the
E10 session). Section 11, U3, gives what is unproven.

## 7. The extra-PDL write barrier and the copy

**Where it runs.** The microcode runs its GC write test
(`GC-WRITE-TEST`, uc-parameters 369-371, dispatch `D-GC-WRITE-TEST`
2067-2110) after the stores that are followed by one: the typed write
of the funnel and the raw writes the microcode follows with a test
(design 4.5), such as `CONS`'s two stores (section 9). Stores without
it, such as `%MAKE-LIST`'s fill, never copy, so a word they store can
point into the extra PDL from outside it. The purge of section 6 visits
only registers, A-memory and the PDL, so after an overflow's reset such
a word points at whatever is consed there next. The CADR has the same
exposure, and the runtime keeps it: the damage is to guest values
inside guest memory, which the funnel bounds-checks like any other
word. A later write test on the word, such as `RPLACD`'s on the car of
a `CDR-NIL` cell (instruction contract 19.3), copies it out if it runs
before an overflow's reset; after one it copies whatever was consed
there, or stops at the copy's first step on a word that is not a
header.
`lm_alloc_write_test(vm,
va, w)` is that test for the word `w` just stored at `va`; the stack
closure outcome of the same dispatch (`DTP-STACK-CLOSURE`) is not this
contract's and stays a stop, except in `lm_alloc_clean_pdl`, which
passes over a stack closure (section 12).

**The test** (`EXTRA-PDL-TRAP`, uc-tr 447-514):

1. `w`'s data type is not `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE` or
   `DTP-ARRAY-POINTER`: nothing (`D-GC-WRITE-TEST` and `GC-WRITE-TEST`, uc-parameters 2073 and 369; the handler `EXTRA-PDL-TRAP`, uc-tr 447).
2. The page `w` points to is not extra PDL, or `va`'s page is: nothing.
   "Extra PDL" is the page's extra-PDL flag as the funnel holds it, the
   map's meta bit 18 after `D-GET-MAP-BITS` (`MAP-EXTRA-PDL-META-BIT`, uc-pf 42, tested at `EXTRA-PDL-TRAP-1`, uc-tr 455; the pager fills it from the page's entry or the region's
   bits).
3. `va` (bits 0-24) lies in the regular PDL from the PDL-buffer base to
   `sp` inclusive: nothing (uc-tr 466-474: the buffer's virtual base
   `A-PDL-BUFFER-VIRTUAL-ADDRESS` plus its words up to `M-AP`, plus the
   frame's words up to the top). The runtime has no PDL buffer; it
   takes the base to be the origin of the current stack group's regular
   PDL (provisional, section 11 U1).
4. Read the word at `w`'s pointer `p` raw. If it is a
   `DTP-HEADER-FORWARD`, the object was copied before: the new word is
   `w` with its pointer replaced by that word's pointer; go to step 7.
5. Copy (below) into `A-BACKGROUND-CONS-AREA`'s typed pointer, leaving
   `DTP-HEADER-FORWARD` words with CDR code `CDR-ERROR` behind. The new
   word is `w` with its pointer moved by the copy's offset.
6. If the copy is a rational or a complex number (header type
   `%HEADER-TYPE-RATIONAL` or `-COMPLEX`; `strata/objects.dl`
   `header_types` dispatch, three boxed words), run this test on each of the
   copy's words 1 and 2 as a store of the word at its own address,
   word 1 first (uc-tr 489-509). A flonum or bignum has no boxed words
   to test. The microcode pushes the new word, and for a rational or
   complex the pending (address, count) pair, on the regular PDL and
   pops them before step 7; the runtime does the same, so nested
   copies keep their state in guest memory and the depth is bounded by
   the PDL limit (a push past it stops). The runtime also stops
   `UNIMPLEMENTED` at a seventeenth nested copy, to bound its own
   work: numbers Lisp builds nest at most three deep (a complex of
   rationals of bignums), so only a structure made with `%MAKE-POINTER` reaches
   the bound.
7. Store the new word at `va` raw (whole word, CDR code included), with
   no further test (`EXTRA-PDL-TRAP-3`).

Rule 4's forward makes a second store of the same pointer reuse the
copy. A store into the extra PDL itself (rule 2) keeps extra-PDL
pointers inside it, which the overflow purge then resolves.

**The copy** (`TRANS-COPY`, uc-tr 280-333), of the object `w` points
into, into area spec `s`, leaving forward word `f`:

1. The object's start `S` is `%FIND-STRUCTURE-LEADER` of `w` (`XFSL`,
   uc-sa 1025); its size is `STRUCTURE-INFO`'s boxed plus unboxed
   words (`strata/objects.dl` `objects_size` and its parts):
   flonum 2, rational or complex 3, bignum the header's length field
   plus 1. The runtime handles only
   `DTP-EXTENDED-NUMBER` whose word at `p` is a `DTP-HEADER` of type
   flonum, bignum, rational or complex, so `S = p`; any other case
   (a locative or array pointer into the extra PDL, or a number pointer
   not at its header) stops `UNIMPLEMENTED` naming the word (section 11,
   U2).
2. Allocate the size with `lm_alloc(STRUCTURE, s, size, transport)`
   (no roots):
   the representation is the old region's, structure for the extra PDL
   (`D-TRANS-COPY`, uc-tr 378-383); with the flag set the walk picks
   STATIC, EXTRA-PDL or COPY regions only, uses no cache and counts no
   cons work (section 3).
3. For each word `i` from 0 up: read the old word at `S + i`, write
   `f` with pointer `N + i` at `S + i`, write the old word at `N + i`
   (raw writes; uc-tr 298-313).
4. The new word is `w` with pointer `N + (p - S)` (bits 0-24).

A trap inside the copy's allocation (section 4's overflow traps) is
taken with the stored word still in memory, which the microcode calls
unsupported (uc-sa 172-174); the runtime stops with a report instead.

## 8. Giving words back: `lm_alloc_uncons`

The bignum routines shrink their result with `UN-CONS` (uc-sa
1619-1663; callers in `sys/ucadr/uc-arith.lisp` and
`sys/ucadr/uc-hacks.lisp`). `lm_alloc_uncons(vm, a, k)` for the block of
`k` words at `a`:

1. `k` = 0: nothing.
2. `r` = the region of `a` (`XRGN1`, uc-pf 1253-1270): the
   address-space map byte of `a`'s quantum when it is not 0. A byte of
   0 below `A-V-FIRST-UNFIXED-AREA` is a fixed area: `r` is the number
   of the fixed area with the largest origin at or below `a`
   (`layout.dl` `area_layout`; a fixed area's region number is its
   area number), so a bignum in the extra PDL is region 24. A byte of 0
   at or above it is free space, and the runtime stops. If `r` is the
   scavenger's region, its count (`scav`) becomes 0.
3. If `a + k` is not the region's absolute free pointer (origin plus
   free pointer, bits 0-24): something was allocated after the block;
   write at `a` an `ART-32B` one-dimension array header of index length
   `k - 1`, which must be at most 1777 (`%ARRAY-MAX-SHORT-INDEX-LENGTH`;
   larger halts), and stop here.
4. Otherwise `REGION-FREE-POINTER[r]` -= `k`; if `r` is the structure
   cache's region, its free pointer = the new free pointer plus the
   cache origin. `A-CONS-WORK-DONE` -= `k`; the microcode subtracts `k` itself,
   not the 4 times `k` that step F adds (uc-sa 1641-1642). Read `REGION-GC-POINTER[r]`; if its pointer is
   greater than `a + k`, it becomes `a + k`.

## 9. Rows

Every row calls `lm_alloc` with `transport` false and no roots (written
below as `lm_alloc(rep, spec, n)`), pops its arguments
in the order given, top first, and
delivers its value in `t` by instruction-contract section 6.6.
"Trap" names the error-table entry. A trap inside `lm_alloc` (the area
traps of section 2) restarts inside the allocation, not at the row:
the continuation (instruction-contract 12.2) holds the row and its
step, `rep`, `n` and the stack as left (the arguments not yet popped,
`NCONS`'s pushed `NIL` included), and resumes by decoding the
replacement area spec (section 2) and continuing at step C. The
`%MAKE-LIST` argument traps restart the row from the start, nothing
being popped. A trap with no restart that the guest proceeds from
stops `UNIMPLEMENTED`. Counts are executions in the boot and
Listener reference runs (`catalog/frequency.txt`).

| Catalog id | Name | Routine | Boot | Listener |
|---|---|---|---|---|
| `MISC 244` | `NCONS` | `XNCONS`, uc-sa 106-108 | 83 | 9 |
| `MISC 245` | `NCONS-IN-AREA` | `XNCONA`, 112-115 | 0 | 18 |
| `MISC 246` | `CONS` | `XCONS`, `QCONS`, 119-136 | 89 | 49 |
| `MISC 247` | `CONS-IN-AREA` | `XCONSA`, 140-142 | 0 | 2 |
| `MISC 248` | `XCONS` | `XXCONS`, 90-102 | 0 | 0 |
| `MISC 249` | `XCONS-IN-AREA` | `XXCONA`, 96-102 | 0 | 0 |
| `MISC 285` | `%MAKE-LIST` | `XNMKLS`, 69-83 | 5 | 27 |
| `MISC 286` | `LIST` | `XLIST`, 9-24 | 0 | 0 |
| `MISC 287` | `LIST*` | `XLISTR`, 26-41 | 0 | 0 |
| `MISC 288` | `LIST-IN-AREA` | `XLISTA`, 48-54 | 0 | 0 |
| `MISC 289` | `LIST*-IN-AREA` | `XLISTRA`, 56-62 | 0 | 0 |
| `MISC 397` | `%ALLOCATE-AND-INITIALIZE` | `XAAI`, 886-904 | 0 | 4 |
| `MISC 398` | `%ALLOCATE-AND-INITIALIZE-ARRAY` | `XAAIA`, 910-959 | 62 | 9 |
| `MISC 200` | `%MAKE-POINTER` | `XSDATP`, uc-fctns 1175-1178 | 108 | 74 |
| `MISC 399` | `%MAKE-POINTER-OFFSET` | `XMOP`, uc-fctns 1720-1724 | 10394 | 3521 |
| `MISC 342` | `%GC-CONS-WORK` | `XGCCW`, uc-sa 536-540 | 6 | 4 |
| `MISC 357` | `%GC-SCAV-RESET` | `SCVRST`, 527-533 | 6 | 4 |
| `MISC 436` | `%MAKE-REGION` | `XMKRG`, 771-777 | 0 | 0 |

**The cons rows.** `CONS` (`CAR CDR`, defmic 117): area spec `NIL`.
`CONS-IN-AREA` (`CAR CDR AREA`): pop the area spec first. `NCONS`
(`CAR`) and `NCONS-IN-AREA` (`CAR AREA`, area popped first) push `NIL`
as the CDR and continue as `CONS`. `XCONS` (`CDR CAR`) and
`XCONS-IN-AREA` (area popped first) exchange the two arguments on the
stack and continue as `CONS`. Then:

1. `lm_alloc(LIST, spec, 2)`, `a` the result; its traps leave both
   arguments on the stack (the error table's `DEFAULT-ARG-LOCATIONS`).
2. Pop the CDR; store its typed pointer with `CDR-ERROR` at `a + 1`;
   write test.
3. Pop the CAR; store its typed pointer with `CDR-NORMAL` at `a`; write
   test.
4. `t` = `DTP-LIST` pointer `a`, CDR code 0.

**`%MAKE-LIST`** (`INITIAL-VALUE AREA LENGTH`, defmic 158):

1. `LENGTH` not a fixnum: trap `ARGTYP FIXNUM PP 2 XNMKLS`; negative
   (bit 24): trap `ARGTYP NONNEGATIVE-FIXNUM PP 2 XNMKLS` (4230); both
   restart the row.
2. Pop `n` (bits 0-24) and the area spec. `n` = 0: pop the initial
   value, `t` = `NIL`.
3. `lm_alloc(LIST, spec, n)`, initial value still on the stack.
4. Pop the initial value; store its typed pointer at `a` to `a + n - 1`
   with `CDR-NEXT`, the last with `CDR-NIL`; no write test (`FILL-WITH-THINGS`, 984-999).
5. `t` = `DTP-LIST` pointer `a`.

**`LIST`, `LIST*`, `LIST-IN-AREA`, `LIST*-IN-AREA`** are microcode
functions, entered by a call with their arguments in the frame and the
count `c` (the CADR's M-R); as MISC instructions they would run with no
count, and the runtime stops `UNIMPLEMENTED` on them. Their call entry
is the callee contract's (section 12); given the arguments and `c`:

- `LIST`: `c` = 0 gives `NIL`. Else `lm_alloc(LIST, NIL, c)`; pop each
  argument, last first, storing it at `a + c - 1` down to `a` with
  `CDR-NIL` for the last argument and `CDR-NEXT` for the others, a
  write test after each store; `t` = `DTP-LIST` `a`.
- `LIST*`: `c` = 1 gives the argument, popped. Else
  `lm_alloc(LIST, NIL, c)`; the last argument goes at `a + c - 1` with
  `CDR-ERROR`, the one before at `a + c - 2` with `CDR-NORMAL`, the
  rest down to `a` with `CDR-NEXT`, a write test after each.
- `LIST-IN-AREA` and `LIST*-IN-AREA`: the first argument (the area
  spec, at `ap + 1`) is read, never popped; with `c` = 1 (`LIST-IN-AREA`)
  `t` = `NIL`, with `c` = 2 (`LIST*-IN-AREA`) the top argument popped;
  otherwise as `LIST` or `LIST*` over the other `c - 1` arguments in
  that area.

**`%ALLOCATE-AND-INITIALIZE`** (`RETURN-DTP HEADER-DTP HEADER WORD2
AREA NQS`, defmic 280):

1. `NQS` not a fixnum: trap `ARGTYP FIXNUM-GREATER-THAN-1 PP 5` (5166);
   bits 0-24 below 2: the same (5170). Neither restarts.
2. `XALLB` (963-972): `NQS` negative (bit 24): trap `ARGTYP
   POSITIVE-FIXNUM M-B NIL` (5241) with `NQS` popped. Pop `n` and the
   area spec; `lm_alloc(STRUCTURE, spec, n)`; fill `a` to `a + n - 1`
   with `NIL`, `CDR-NEXT` and the last `CDR-NIL`, no write test.
3. Pop `WORD2`; store the whole word at `a + 1` raw.
4. Pop `HEADER` and `HEADER-DTP`; store at `a` the `HEADER` word with
   bits 25-31 replaced by bits 0-6 of `HEADER-DTP`, raw.
5. Pop `RETURN-DTP`; `t` = `a` (bits 0-24) with bits 25-31 from bits
   0-6 of `RETURN-DTP`.

**`%ALLOCATE-AND-INITIALIZE-ARRAY`** (`HEADER INDEX-LENGTH
LEADER-LENGTH AREA NQS`, defmic 281):

1. `XALLB` as above, its `NQS` checks being `ARGTYP POSITIVE-FIXNUM PP
   NIL` (5237) for a non-fixnum and (5241) for a negative; `n` = 0
   traps `CONS-ZERO-SIZE` in `lm_alloc`.
2. Pop `LEADER-LENGTH` (`c`, bits 0-24) and `INDEX-LENGTH` (`i`, bits
   0-24). `h` = `DTP-ARRAY-HEADER` with bits 0-24 of `HEADER`, CDR 0;
   pop `HEADER`.
3. If `HEADER` has `%%ARRAY-LEADER-BIT` set: store at `a` a
   `DTP-HEADER` of header type `%HEADER-TYPE-ARRAY-LEADER` and pointer
   `c + 2`; store fixnum `c` at `a + c + 1`; the header goes at
   `a + c + 2`. Otherwise it goes at `a`. Store `h` there. All raw.
4. By `h`'s array type (`SKIP-IF-NUMERIC-ARRAY`,
   `sys/ucadr/uc-array.lisp`; `qcom` 639 `ARRAY-TYPES`): `ART-Q`,
   `ART-Q-LIST`, `ART-STACK-GROUP-HEAD`, `ART-SPECIAL-PDL` and
   `ART-REG-PDL` keep the `NIL` fill. The other defined types (the bit
   arrays, strings, `ART-HALF-FIX`, the floats, `ART-FAT-STRING` and the
   complex types) fill the words after the header up to `a + n - 1`
   with 0, or with fixnum 0 for `ART-COMPLEX`; nothing when the header
   is at or past the block's last word. `ART-ERROR` and undefined types trap from
   an instruction with no error-table entry: the runtime stops
   `UNIMPLEMENTED` with the header written.
5. If `h` has `%%ARRAY-LONG-LENGTH-FLAG`, store fixnum `i` after the
   header.
6. `t` = `DTP-ARRAY-POINTER` to the header.

The leader length and the long-length word are not checked against
`n`: their stores land where the CADR's do, possibly past the block;
the funnel bounds them to guest memory.

**`%MAKE-POINTER`** (`DTP ADDRESS`, defmic 67): pop `ADDRESS`, pop
`DTP`; `t` = `ADDRESS`'s typed pointer with bits 25-29 replaced by bits
0-4 of `DTP`, CDR 0. No allocation, no check.

**`%MAKE-POINTER-OFFSET`** (`NEW-DTP POINTER OFFSET`, defmic 282): pop
`OFFSET` (typed pointer `o`), pop `POINTER` (whole word `w`); `s` =
`w + o` (32-bit); pop `NEW-DTP`; `t` = `s` with bits 25-29 replaced by
bits 0-4 of `NEW-DTP`. Bits 30-31 of `t` are those of the sum, as on the
CADR; no check.

**`%GC-CONS-WORK`** (`NQS`): `A-CONS-WORK-DONE` += (bits 0-24 of `NQS`
sign-extended from bit 24, then bits 0-29 of that) shifted left 2,
32-bit (`FXUNPK-P-1`, `sys/ucadr/uc-arith.lisp` 611-615); `t` = `NIL`.
No type check.

**`%GC-SCAV-RESET`** (`REGION`): both caches' area words become 0; if
bits 0-24 of `REGION` equal the scavenger's region (`A-SCAV-REGION`, in
`scav`), its count becomes 0 and `t` = `T`, else `t` = `NIL`.

**`%MAKE-REGION`** (`BITS SIZE`): pop `SIZE` and `BITS` (bits 0-24
each); `MAKE-REGION` (section 4) without linking it into an area; `t`
= fixnum `r`.

## 10. Determinism, and where the collector begins

**What makes addresses match.** An allocation's result is a function
of the area and region tables, the address-space map, the free-region
list, the two caches, and the transport flag. The tables are guest
memory and compare word for word; the caches are `lm_state_t` fields
saved in the state image (state contract). Nothing else enters: no
host clock, no host allocator. So with equal state before an
instruction, a runtime that follows sections 2-9 allocates at the
reference's addresses, writes the same table words, and leaves the
same cache. The order of page touches makes the pager's frames and
page-table words match too (pager contract).

**Where it can differ.** The reference's PDL buffer (state contract
section 4) decides two things the runtime does not model: whether a
store into the regular PDL copies (section 7, rule 3) and when words
leave the buffer. The buffer dumper runs the write test on each word it
writes to memory (`P-B-MR1`, uc-pf 1468), so a pointer into the extra
PDL on the regular PDL is copied when the stack grows past the buffer
or the stack group is left (`SGLV` dumps the whole buffer,
`sys/ucadr/uc-stack-groups.lisp` 140-141). The runtime copies the same
words when the stack-group contract leaves a stack group
(`lm_alloc_clean_pdl`, section 12), in the same ascending order; it
does not copy at a buffer overflow it does not have. Addresses match
while no stack holds an extra-PDL pointer more than the buffer's depth
below its top. Section 11, U1, gives the experiment and the default.

**The collector.** The runtime implements no scavenger, flip or
transport of old-space pointers. In the booted band the collector is
off (E8): `A-INHIBIT-SCAVENGING-FLAG` is `T`, no region is OLD, and
`A-SCAV-WORK-DONE` is 0. With the collector off no allocation reaches
the scavenger (step F), no region walk meets an OLD region in a way
that matters (OLD regions are passed over), and the barrier's copy
goes to a COPY region that the scavenger would scan only when on. The
runtime stops `UNIMPLEMENTED` naming the collector at the first point
it would be needed:

- step F with scavenging allowed (after the guest calls `GC-ON`);
- `%GC-SCAVENGE`, `%GC-FLIP`, `%GC-FREE-REGION` (their own rows);
- a typed read of an old-space pointer (`LM_MEM_NEEDS_TRANSPORT`,
  design 8.1).

A copy region fills and a new COPY region is made by section 4 whether
or not the collector is on; turning copy regions into new space is
Lisp's, after a flip.

## 11. Unverified points

* **U1. The PDL-buffer window.** Rule 3 of section 7 and the purge of
  section 6 use the buffer's base, which the runtime takes to be the
  origin of the current regular PDL; the reference's base is higher
  once the stack has been deeper than the buffer (2000 words,
  `SIZE-OF-HARDWARE-PDL-BUFFER`). Experiment: a lockstep run of a
  recursion deeper than 2000 words that passes extra-PDL numbers as
  arguments and stores them into a stack slot (a closure variable),
  comparing copy-space addresses. Default until then: as stated; a
  divergence shows as a copy-space free pointer that differs, which
  the lockstep differential reports at the instruction. Modelling the
  buffer's base as derived state would close it; that is a state
  contract decision (TODO.md).
* **U2. Locatives and arrays in the extra PDL.** The write test
  traps on `DTP-LOCATIVE` and `DTP-ARRAY-POINTER` into the extra PDL,
  and the microcode's step 6 then reads a header type from the copy's
  first word, which for those objects is not a `DTP-HEADER`. No
  observed session puts one there (E8 saw numbers only). Experiment:
  scan the extra-PDL region of the E8 images for words other than
  number headers and their contents. Default: stop `UNIMPLEMENTED`.
* **U3. The overflow purge.** The CADR purges M-ZR to M-J; the runtime
  purges the roots the allocating primitive names (section 6). The two
  agree when every register the CADR's routine holds a pointer in is a
  named root and its other registers hold no extra-PDL pointer, which
  depends on each number routine's register use. Experiment: fill the
  extra PDL under lockstep (cons more than 45400 words of flonums and
  bignums in arithmetic loops) and compare copy space and the results
  after the reset. Default: as section 6 states; the number primitives'
  contracts list each allocation's roots.
* **U4. The error-table entry used for a bad area spec.** Three entries
  name `ARGTYP AREA M-S` (4303 in `CONS-GET-AREA`, 4327 at `SCONSR`,
  4366 at `LCONSR`), with restarts at `CONS-GET-AREA`, `SCONSR` and
  `LCONSR`. Each decodes the replacement and continues the same
  allocation, so the runtime's continuation is the same; which entry
  the guest's handler reports is not settled, nor which entry (if any)
  covers the range check at 4304. Experiment: `CONS-IN-AREA` with a
  non-fixnum area and with area 400 in the reference, reading the error
  object. Default: the ARGTYP trap through entry 4303 for a non-fixnum,
  a stop for a fixnum out of range.
* **U5. Region creation and the alarms** are read from the microcode
  only: E8 saw no region made. Experiment: a lockstep run that fills a
  small area (an area made with a small `:REGION-SIZE`), comparing the
  region tables, the map and A 71-72. Default: sections 4 and 6 as
  written; a divergence is reported by the lockstep differential at the
  allocating instruction.
* **U6. `MAKE-REGION` with a size that rounds to 0** (size 0, or one
  whose rounding clears bit 24): the CADR's loop then stores one map
  byte at an origin one quantum past the first free one. Default: the
  runtime stops `UNIMPLEMENTED` on a rounded size of 0.

## 12. Interfaces

The runtime exposes, for the instruction rows and the other packages
(spelled as design 7 says: the interpreter's take the instruction and
carry the `lm_t0_` prefix, in `src/core/interp_internal.h`):

| Interface | Contract |
|---|---|
| `lm_alloc(vm, rep, spec, n, transport, roots, &a)` | Section 3, with sections 4 and 6; completes with the address, traps with an error-table entry, or stops. `rep` is LIST or STRUCTURE; `spec` the area spec word (`NIL`: `A-CNSADF`); `roots` one optional word per CADR register M-ZR, M-A to M-E, M-T, M-R, M-Q, M-I, M-J, which the purge reads and rewrites in that order (section 6), or none |
| `lm_alloc_write_test(vm, va, w)` | Section 7's test on the word just stored at `va`; may allocate and rewrite `va` |
| `lm_write_tested(vm, va, w)`, `lm_write_typed(vm, va, kind, w)` | The funnel's raw and typed writes followed by `lm_alloc_write_test`: every store the CADR follows with `GC-WRITE-TEST` goes through one of them |
| `lm_alloc_clean_pdl(vm, first, last)` | The write test on each regular PDL word from `first` to `last`, ascending, as a store at its own address, with rule 3 of section 7 not applied and a `DTP-STACK-CLOSURE` word passed over (the dumper's `I-ARG 1` drop-through, `STACK-CLOSURE-TRAP-REALLY`, uc-stack-closure 31-34): what the CADR's PDL-buffer dump does to the words it writes (the dumper moves the buffer's base past each word before testing it, `EXTRA-PDL-TRAP-0`, uc-tr 520-535, so the word is never exempt) |
| `lm_alloc_uncons(vm, a, k)` | Section 8 |
| `lm_cons(vm, car, cdr)` | The operation of `CONS` (section 9) in the default cons area: the `DTP-LIST` pointer to a new cons of `car` and `cdr`, or the allocation's trap or stop |
| `lm_region_number(vm, va, &region)` | `%REGION-NUMBER`'s lookup (`XRGN`, uc-pf 1250-1271), for a paged address: the address-space map's byte for `va`'s quantum; a nonzero byte is the region. Byte 0 at or above `A-V-FIRST-UNFIXED-AREA` (`LM_DYNAMIC_ORIGIN`: the last fixed area's origin plus its region length, rounded up to a quantum; `GET-AREA-ORIGINS`, uc-sa 871-878) gives none (`LM_REGION_NONE`); below it, the fixed area (and so region) with the last origin at or below `va` (`LM_FIXED_AREAS` ascends from origin 0), with no check against that area's end, so an address in a gap belongs to the area below it. Never traps; an address outside the paged space stops. `include/lm/region.h`, `src/core/region.c` |
| `lm_region_bits(vm, r, &bits)` | The `REGION-BITS` word of region `r` (below 400), read raw |
| `lm_area_number(vm, va, &area)` | `%AREA-NUMBER` (`XARN`, uc-pf 1234-1244): `area` := `FIX` of the area holding `va`: from `lm_region_number`'s region, follow `REGION-LIST-THREAD` to the word with bit 24 set, whose bits 0-23 are the area number (`REGION-TO-AREA`, uc-pf 1238-1244); `NIL` when no region holds it. Never traps; stops as `lm_region_number` does, on a thread word naming a region at or above 400, and on a walk longer than 400 regions (a cycle) (instruction contract 19.13) |

Each allocates and so is a point where no guest pointer may be held in
a C local (design 7).

## 13. Dependencies

The contracts named here are written alongside this one (plan.md
S3.2, S3.5, S3.7).

* Pager (`docs/microcode-notes/pager-contract.md`):
  `lm_pager_touch(vm, va, create)` (pager contract 18) makes the page
  of `va` present by a raw read (`CONSF` reads, `VMA-START-READ`, uc-sa
  302, 312), creating it without a disk read when `create`, exactly as
  the CADR's
  page fault with `M-DONT-SWAP-IN` does (`CZRR`, uc-pf 1154-1171: every
  word of the new page a `DTP-TRAP` pointing at its own address,
  `A-FRESH-PAGE-COUNT` counted, the page created even if it has disk
  contents; no word of the frame's earlier contents stays visible);
  and the funnel's per-page
  extra-PDL flag, equal to the CADR's map meta bit 18 after
  `D-GET-MAP-BITS`.
* Boot (`docs/microcode-notes/boot-contract.md`, S3.1): `lm_boot`, or `lm_load` from a
  state image, declares the paging partition to the pager, whose size
  `A-DISK-MAXIMUM` (`lm_pager_partition`) bounds the space a new region
  may take (section 4); while none is declared a new region stops
  `UNIMPLEMENTED`.
* Callee contract (`docs/microcode-notes/callee-contract.md`, S3.5): entering the
  microcode functions `LIST`, `LIST*`, `LIST-IN-AREA` and
  `LIST*-IN-AREA` with their arguments in the frame and the count
  `c`, and returning `t`.
* Stack groups (`docs/microcode-notes/stack-group-contract.md`, S3.7): calls
  `lm_alloc_clean_pdl` over the outgoing stack group's regular PDL,
  origin to `sp`, at the point where `SGLV` dumps the PDL buffer, and
  runs `lm_alloc_write_test` on the saved state words the CADR tests
  (`sys/ucadr/uc-stack-groups.lisp` 84, 88, 155, 310, 314).
* Misc primitives (the instruction contract's misc-primitive section,
  written alongside this one): the number
  primitives cons with `lm_alloc(vm, STRUCTURE, A-NUM-CNSADF's word,
  n, false, roots, &a)`
  passing their live pointer operands as purge roots (section 6), and
  shrink with `lm_alloc_uncons`; every store of a misc row that the
  CADR follows with `GC-WRITE-TEST` calls `lm_alloc_write_test`.

## 14. Worked examples

The numbers come from the E8 Listener image (`s07-listener`):
`NUMBER-CONS-AREA` is 24, region 24's free pointer is 37234, region 56
(decimal 46, `WORKING-STORAGE-AREA`, COPY, origin 4740000) has free
pointer 6455, and `A-BACKGROUND-CONS-AREA` is `WORKING-STORAGE-AREA`.

**A flonum consed and stored.** A flonum primitive allocates 2 words in
spec `DTP-FIX` 24. Say the structure cache holds area `DTP-FIX` 24 with
free pointer `DTP-FIX` 171634 (132400 + 37234) and limit 172000: `e` =
171636, not above the limit, so the flonum is at 171634, the cache
free pointer becomes 171636, `A-CONS-WORK-DONE` grows by 10, and
`REGION-FREE-POINTER[24]` becomes fixnum 37236. A `SETQ` of a special
variable to it is a typed write of `DTP-EXTENDED-NUMBER` 171634 into the
value cell; the write test sees an extended number pointing into an
extra-PDL page, stored outside the extra PDL and the PDL: the word at
171634 is the flonum's header, not a forward, so the flonum is copied.
The walk of `WORKING-STORAGE-AREA` in transport mode passes its NEW
regions and takes region 56: free pointer 6455 + 2 is within its
length 1000000, so the copy is at 4746455, `REGION-FREE-POINTER[56]`
becomes 6457, and no cache changes (neither names region 56). 171634
and 171635 become `DTP-HEADER-FORWARD`, `CDR-ERROR`, pointers 4746455
and 4746456. The value cell holds `DTP-EXTENDED-NUMBER` 4746455 with
its own CDR code. E8's number objects lie at 4746455-4746516, the words
region 56 grew by, as this predicts.

**The same pointer stored twice.** A second store of
`DTP-EXTENDED-NUMBER` 171634 elsewhere reads the forward at 171634 and
stores 4746455 without allocating.

**`CONS` of a flonum.** `(CONS X NIL)` with `X` the extra-PDL flonum at
171634: `lm_alloc(LIST, NIL, 2)` gives `a`; the CDR store of `NIL` at
`a + 1` tests nothing; the CAR store of 171634 at `a` copies the
flonum as above and rewrites `a` with the copy's pointer and
`CDR-NORMAL`.

**`%MAKE-LIST` with 3 elements.** `(%MAKE-LIST 0 NIL 3)` with the list
cache holding the default area, free pointer 2000776 and limit 2001000:
`e` = 2001001 exceeds the limit, so the walk runs from the area's
first region; say it takes region `r` with origin 2000000 and free
pointer 776: the list is at 2000776-2001000, page 2000400 is touched
normally and page 2001000 created (pages are 400 words), the cache
becomes free pointer 2001001 and limit 2001400, and the words are
fixnum 0 with `CDR-NEXT`, `CDR-NEXT`, `CDR-NIL`.

## 15. Catalog rows

`profiles/100/catalog/contracts.json` gives the 18 rows of section 9
with this document as their contract and status `specified`.
