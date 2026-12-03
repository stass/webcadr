# lispm-unkernel: a WebAssembly-native MIT Lisp Machine

**Target machine:** MIT CADR, System 100.0, microcode 323 (the LM-3 release).
**Execution model:** the original 16-bit macrocode, run by a reference
interpreter and by a Wasm compiler that share one semantic implementation, over
a native runtime that replaces the microcode.
**Implementation:** portable C core (native and Wasm32), Ruby tooling,
TypeScript browser host.
**Companion:** [implementation plan](plan.md).

**Superseded in part:**
[`docs/microcode-engine.md`](docs/microcode-engine.md) supersedes the
macro-interpreter design in this document wherever the two conflict,
pending the in-place rewrite of this document.

## 1. Summary

lispm-unkernel runs the real System 100 world: the original compiler, Zmacs,
window system, scheduler, file system and applications stay in the guest as
the compiled function objects (FEFs) the release ships. What changes is the
layer below them. The CADR is a microprogrammed processor whose microcode
implements a high-level 16-bit macroinstruction set [1]; that macroinstruction
set is our guest ISA, and a new C runtime supplies everything the microcode
supplied: the call protocol, tagged memory, allocation, paging, traps, stack
groups and device service. No CADR datapath, control store or microinstruction
is simulated in the shipped engine.

Unlike a Unix unkernel there is no kernel/user split to exploit. Operating
system and applications share one object model and one address space, and the
runtime is the machine substrate rather than a replacement operating system.

### 1.1 Decisions

| Decision | Why |
|---|---|
| One pinned machine: System 100.0, microcode 323, 2023 LM-3 release | Sources, bands and a working reference simulator exist together [2]. Every compatibility claim is relative to this profile. |
| Guest ISA is macrocode; the microcode is replaced, not translated or interpreted | This is the project's purpose. A faster CADR emulator is a different project. |
| The T0 interpreter is the executable specification | It is the debugger, the fallback and the only place semantics are written. The compiler emits calls to the same operations and inlines only verified fast paths. |
| Guest-visible state keeps its historical representation, bit for bit | The original debugger, inspector, compiler, `DISK-SAVE` and error handler read raw words, frames, stack groups and wired tables. |
| Guest-visible state has exactly one copy, in guest memory | Runtime registers that Lisp can see live at their guest addresses (section 4.4). There are no mirrors to synchronize. |
| The core is synchronous and single-threaded | Disk transfers complete inside the operation that issues them (section 11.2). No instruction is ever suspended on a host promise, so there are no I/O continuations. |
| Explicit guest frames; guest calls never nest host frames | Stack groups, nonlocal exits, the debugger and the collector all need every frame in guest memory. |
| Compiled code is a pure function of FEF contents and the profile | It embeds no guest address and no literal value. A moved or re-created FEF reuses its code; invalidation reduces to dropping an address lookup (section 9.4). |
| One serialized machine-state format | Oracle exports, test fixtures and host checkpoints are the same file, read by one validating reader (section 10.3). |
| Boot is the primary bring-up path | The state at the first macroinstruction is the smallest complete machine state and is exactly what direct boot must construct (section 10). |
| Wasm32, linear memory, no WasmGC, no JSPI | Guest addresses are 24-bit word indices; the guest observes object addresses and representations. |

### 1.2 Success criteria

1. A browser boots the unmodified System 100 `LOD2` band from the release disk
   to the Lisp Listener and window system, with working keyboard and mouse.
2. A user edits a Zetalisp file in Zmacs, compiles it with the original
   compiler, loads and calls it. The new FEFs are compiled to Wasm in the
   browser with no server and no host compiler.
3. The original error handler and debugger inspect frames, handle an error and
   resume. Nonlocal exits, closures, stack groups and garbage collection work
   identically under interpreter and compiled execution.
4. Guest disk state survives a reload. `DISK-SAVE` produces a band that boots.
5. No supported workload needs microinstruction execution. An unknown or
   unimplemented operation stops with a precise report.
6. Interpreter and compiled results agree with each other and with the CADR
   reference on all defined observables. Performance is reported as measured.

### 1.3 Non-goals

Cycle or microinstruction accuracy; other machines (Lambda, 3600, Ivory,
Explorer) and other system versions; loading or developing custom microcode,
including microcompiled functions; peripheral timing; SMP; a new Zetalisp
compiler; guest access to web APIs; a multi-tenant network service.

## 2. Architecture

```mermaid
flowchart TD
    W[System 100 world: Listener, Zmacs, compiler, scheduler, window system]
    F[FEFs: original 16-bit macrocode]
    D[Decoder]
    I[T0 interpreter]
    C[T1 Wasm compiler]
    O[Operations: one C implementation per macroinstruction and primitive]
    R[Runtime: memory funnel, calls, traps, stack groups, pager, allocator]
    V[Devices: disk, TV, keyboard, mouse, clock, Chaosnet]
    H[Host: native harness or browser worker]
    W --> F --> D
    D --> I --> O
    D --> C --> O
    O --> R --> V --> H
```

The core owns guest memory and all machine state in one linear memory. Hosts
provide platform services only: a block store, a clock, input events, a
framebuffer sink and Wasm instantiation. They implement no Lisp semantics.

**Tiers.** T0 decodes and executes one macroinstruction at a time. T1 compiles
a FEF to one Wasm function that calls the same operations and inlines guarded
fast paths. There is no intermediate cached-decode tier: decode is a few
shifts and masks, and a third tier would be a third thing to keep equivalent.

**Reference.** The oracle is the original microcode running in the
project's fork of `usim`, a separate repository pinned by
`reference/usim.pin` (`docs/reference.md`), which carries the trace adapter
(section 13). It is a development tool and never part of the runtime.

## 3. Machine profile and evidence

### 3.1 Profile

`profiles/100/` is the machine-readable contract. Ruby extractors read the
pinned release sources and write plain data tables; each entry carries the
source file, line and digest it came from. C tables and documentation are
generated from the profile and are reproducible. The profile holds facts
(names, numbers, layouts) and cites their source; it contains no source text.

| Table | Content |
|---|---|
| `word` | datatype codes, CDR codes, field positions, fixnum range, header and array-header subfields |
| `isa` | instruction fields, opcode classes, destination and register selectors, branch kinds, non-destination groups |
| `misc` | miscellaneous-instruction numbers, names, argument counts, handler status |
| `fef` | header layout, argument-descriptor fields, binding-descriptor (ADL) fields, start-of-code rules |
| `frame` | call-block words, call/exit/entry state fields, special-PDL record shapes |
| `sg` | stack-group structure, saved-state fields, state codes |
| `transport` | the transporter's access kinds, its dispatches on data type and old-space bit, handler rules, and the outcome of every access kind for every data type |
| `layout` | fixed areas, system-communication words, scratch-pad words, wired table formats, region bit fields |
| `ucode` | Lisp-visible microcode variables and their addresses; the microcode-323 symbols and error-table entries the guest depends on |
| `io` | device address ranges, register layouts, interrupt assignments, display geometry |
| `disk` | label format, partition table, band header, block geometry |

Source priority: the microcode sources and assembled symbol tables for 323,
with the system's constant definitions; then the original disassembler and
compiler back end; then reference traces. The 1979 macroinstruction memo and
the manuals explain, they do not define [3-5]. Where documentation and System
100 disagree, the discrepancy is recorded and the selected machine wins.

### 3.2 Operation catalog

Every macroinstruction form and every primitive has a catalog row: encoding
or entry number, operands, stack effect, state read and written, traps and
their restart rule, whether it can allocate, external effects, handler,
evidence, test and status. Status is one of `unverified`, `specified`,
`implemented`, `reference-tested`. The catalog is the coverage report.
It lives in `profiles/100/catalog/`: a generator builds the rows from the
`isa` and `misc` tables and merges the hand-written contract fields, kept
in a file of their own, and the dynamic counts of a traced reference run
(`profiles/100/README.md`).

### 3.3 Evidence register

This design is written ahead of its evidence. Statements below that rest on
recollection of the CADR rather than on the pinned release are provisional.
Each names the experiment that closes it and what the design does if the
answer differs. Experiments are plan stage S0 unless noted.

| ID | Provisional statement | Experiment | If it differs or cannot be answered |
|---|---|---|---|
| E1 | Words are a 25-bit pointer field (whose top bit is the fixnum sign), a 5-bit datatype and 2 CDR-code bits, as the extracted `word` table states; paged virtual addresses are 24 bits: the page hash table numbers pages by address bits 8-23, and the page-fault microcode pages only addresses below its lowest direct address, which starts at the A-memory window's 24-bit value 76776000 octal (the initial value of `A-LOWEST-DIRECT-VIRTUAL-ADDRESS`, unchanged at the first macroinstruction; Lisp may lower it, E4), so a paged address never has pointer bit 24 set, while the direct windows do (`layout.json` `address_space`, `address_windows`) | Field definitions: extracted from the pinned constants file (`profiles/100/word.json`). What an address with pointer bit 24 set reaches is settled by E4 (section 4.3). Still open: confirm on three known objects in `LOD2` with the band reader (plan S1.3) | The `word` table is authoritative; only widths in section 4.1 change. Blocks S1 until known. |
| E2 | Instructions are 16 bits, as the extracted `isa` table states: a 2-bit destination (bits 14-15), a 5-bit opcode (bits 9-13) dispatched through a 32-entry microcode table, and a 9-bit address of a 3-bit register (bits 6-8) and a 6-bit offset (bits 0-5). The non-destination groups ND1-ND4 and branches select their operation with a 3-bit sub-opcode in bits 13-15, so opcodes 31-34 and 36 octal dispatch like 11-14 and 16. A branch carries a 9-bit displacement; the displacement 777 octal marks a long branch whose following halfword holds a 16-bit displacement, and the operand address 776 octal marks an extended address in the following halfword when the low four opcode bits (bits 9-12) are below 14 octal, that is for opcodes 0-13 and 20-33. A long branch's displacement is the whole following halfword, negative from 100000 octal, and both branch forms go to the PC of their last halfword plus the displacement plus 1. An extended address takes its register from bits 6-8 of the following halfword and a 10-bit offset from its bits 0-5 (offset bits 0-5) and 9-12 (offset bits 6-9). Register 7 with a one-word offset reads SELF's instance variable 0-37, a mapped instance variable for 40-67 (the disassembler names mapped variable offset - 40, while the microcode indexes its mapping table with the offset itself; unverified), and pops the stack at 77; 70-76 are undefined (the microcode traps). With an extended offset it has no pop and offsets from 70 up are undefined. Miscellaneous instructions carry a 9-bit number under opcode 15; numbers from 1000 octal up are encoded under opcode 35 (`MISC1`), which `misc.json` uses up to 1116 octal | Fields, dispatch tables, LAP values, instruction lengths and the misc encoding: extracted from the microcode, compiler, disassembler and loader (`profiles/100/isa.json`). Operation names, operand modes and the second-halfword layouts: read from the disassembler; the long-branch marker and the one-word register 7 bounds agree with the microcode's tests (`long_branch`, `register_7`), while the mapped-variable index, the extended register 7 modes, the branch targets, the long displacement's sign and the misc-range forms rest on the disassembler alone. Still open: compare our disassembly with the guest's `DISASSEMBLE` on a FEF corpus, including the sign of the branch displacement 400 octal, which the disassembler reads as positive and the microcode's sign test (the top displacement bit) reads as negative (`branch_displacement`, unverified) | The `isa` table is authoritative; a displacement whose sign is unsettled follows the microcode. Blocks S1. |
| E3 | The microcode has one identifiable macroinstruction-fetch address at which no macroinstruction is partially executed | Find the label in the 323 symbol table; trace 10^6 instructions and check PC continuity | Use the set of fetch addresses; if a boundary cannot be isolated, trace at call/return/branch events only and compare state there. |
| E4 | The level-1/level-2 hardware maps are invisible to Lisp except through `%PHYSICAL-ADDRESS`, the reverse level-1 map in system-communication words 440-477 and three map-reload meters; the page hash table and physical-page data are wired guest memory, read and written by Lisp; the direct windows are routed by the 25-bit pointer, and the gap below them reaches raw physical memory or, through a shared map entry, the frame of the page that differs from it only in bit 24 | Settled from the page-fault microcode, the map operations and their callers, and the S0.7 images (`profiles/100/evidence/E4.md`). Still open: whether any traced reference reaches the gap, which a usim record of the faulting address at the direct-address paths would show | The gap stops with a precise report (section 4.3); if the record shows the guest using it, it is routed to physical memory as the CADR does. |
| E5 | Page faults and `%DISK-OP` complete within the macroinstruction that causes them, and no guest code depends on a transfer completing later | Settled from the disk, fault and cold-boot microcode, the Lisp disk code and usim's controller, which completes every transfer at once and boots to the Listener (`profiles/100/evidence/E5.md`) | None: the block store is synchronous (section 11.2). |
| E6 | Cold boot expands the band into the PAGE partition, reads the wired pages into frames of the same number, builds the page hash table and physical-page data, and pages in seven pages through the ordinary fault path before the first macroinstruction | Settled from the PROM and boot microcode and the S0.7 first-macroinstruction image against `LOD2`, the microload and the base disk (`profiles/100/evidence/E6.md`). Still open: whether the runtime's pager reproduces the boot's frame choice and table placement exactly (S3.1) | If the pager cannot reproduce them, the contract compares the page hash table as a set of (virtual page, status) entries and frames by content. |
| E7 | Traps hand the error handler a microcode address that it looks up in the 323 error table, and stack groups save microcode return addresses | Done (`profiles/100/evidence/E7.md`): read the error-handler and stack-group code; exported state at boot, at the idle Listener, with a `CAR` type error pending and after Abort, and walked every stack group's leader and special PDL with `frame.json` `special_pdl_records`. `SG-TRAP-MICRO-PC` holds the error-table key unchanged (5735, 12732, 17624 seen); saved micro-stack blocks are fixnums with the address in bits 0-13 and no flag bits (3116, 444 and 1530 seen); the band holds blocks; the foothold's copy of the leader holds the same trap key; the leader-name differences are same-index aliases. Still open: a proceed that writes a restart address, a trap nested in a microcode call into Lisp, and the enumeration of the frame-leave continuations | See section 5.4. If the address vocabulary is unbounded, the runtime tags trap sites one by one from the error table, which is a closed list. |
| E8 | Garbage collection is off by default; transport and scavenging are microcode, flip policy is Lisp | Done (`profiles/100/evidence/E8.md`): read the collector sources; read the collector variables and region tables in state exported at boot, at the idle Listener, with an error pending and after a `SETQ` of numbers. `GC-ON` is NIL, no region is old, the generation is 0, the collector process never runs and scavenging stays inhibited. Numbers are consed in the extra PDL on every boot, and storing one copies it into the band's one copy-space region: that write barrier runs in a plain Listener session. Still open: a session with `GC-ON` (flip, transport, scavenge) | Collector cooperation moves ahead of the Listener gate for the extra-PDL barrier only (section 8.1). |
| E9 | Lisp reaches microcode variables through value cells forwarded to fixed virtual addresses | Extract the variable list; follow three value cells in `LOD2` | Variables reached another way get explicit read/write primitives over the same storage. |
| E10 | Flonums and small flonums are not IEEE formats, and their arithmetic is microcode | Done (`profiles/100/evidence/E10.md`): read the number microcode and Lisp; evaluated a bignum, flonums, small flonums, rationals and complex numbers in the Listener and decoded them from exported state. Flonums are an 11-bit excess-2000 (octal) exponent and a 32-bit two's-complement fraction over two words; small flonums an 8-bit excess-200 exponent and a 17-bit fraction in the pointer field; bignums sign and magnitude in 31-bit digits; rationals and complex numbers a header and two boxed words. Fixnum, bignum and float arithmetic is microcode; rational and complex arithmetic is Lisp through the support vector. Still open: rounding and overflow on boundary values | None needed: guest numbers are computed in integer arithmetic either way (section 7). |
| E11 | `LOD2` contains a usable local file system and the disk has a partition for it; the unpacked disk is small enough (a few hundred MiB) to hold in worker memory | Inspect the label and image size; try the local file system in `usim` | The virtual Chaosnet file server (section 11.4) moves into the first release. A disk too large for memory is read through extent handles opened at startup (section 11.2). |
| E12 | Keyboard, mouse, clock and Chaosnet interrupts are buffered by microcode into guest-visible structures | Read the interrupt microcode and the Lisp device code | Devices whose registers Lisp reads directly are modelled at register level (section 11.3 describes both shapes). |
| E13 | A module instantiated in the worker can be installed in slots the core reserves in its own function table, and synchronous compilation of FEF-sized modules is fast enough to do inline | Spike in Node 26 (V8) and Playwright Chromium 159, Firefox 159 and WebKit 27.2 (`profiles/100/evidence/E13.md`): installation over a stub slot and the call from C work in all; a worker compiles 16 MB synchronously in all, and Chromium refuses over 8 MB on the main thread; a synthetic function of up to 16 KB reaches its first call in a median under 1 ms; in V8 and SpiderMonkey a live module adds about 4-9 times its code size plus about 10 KB to process RSS, freed only by a collection; JavaScriptCore reports dropped modules late. Still open: the installed Safari, which needs its remote-automation setting, and whether repeated compilation and eviction keep each engine's process memory under a bound; real FEF sizes (band reader, S6.7); the cost of tier-up after the first call | Batch FEFs per module; if synchronous compile is restricted, compile asynchronously and install at the next slice boundary. |
| E14 | `usim` replays deterministically given recorded input events | Run the same boot twice under the adapter; compare trace digests | Record additional inputs until it does; fields that cannot be made deterministic are listed and excluded by name. |
| E15 | The maximum physical memory and the page-hash-table size are configuration values the boot code reads | Read the boot microcode and memory-sizing code. The cold-load sizes are extracted (`layout.json`): physical-page data for 8192 frames (2 megawords) and a page hash table of 16384 two-word entries, indexed through `A-PHT-INDEX-MASK` and `A-PHT-INDEX-LIMIT`, which the microcode sets at boot | Use the release's default size. |

## 4. Guest memory

### 4.1 Words

A word is 32 bits and is always stored whole. Access semantics depend on the
operation, so no load strips fields.

```
31 30 | 29      25 | 24 | 23                  0
 CDR  | datatype  | S  | pointer or immediate
```

The pointer field is bits 24-0; its top bit S is the sign of a fixnum, so a
fixnum is a 25-bit two's-complement immediate. There is no separate flag
bit. These positions are the System 100 constants (`profiles/100/word.json`,
from `qcom.lisp`); E1 still confirms them on objects in `LOD2`.

```c
typedef uint32_t lm_q_t;      /* a guest word, all fields present */
typedef uint32_t lm_vaddr_t;  /* virtual word address: 24 bits paged, 25 with the direct windows (provisional, E1) */
typedef uint32_t lm_paddr_t;  /* physical word address */
```

The three types are distinct in every interface. Field positions and datatype
numbers come from the generated `word` table.

### 4.2 Stores

Physical memory is an array of frames of 256 words in the core's linear
memory, sized at boot from the configured memory size (E15) and never grown.
Its length is a power of two so that compiled code can mask rather than
branch. The band and the paging partition live on the virtual disk.

The guest's own wired tables (page hash table, physical-page data, region
tables, address-space map) are ordinary guest memory, in the fixed areas at
the start of the address space (`layout.json` `areas`, `area_layout`; the
origins are derived from the cold-load builder, and the area origins the
boot loads from `LOD2` into A-memory equal them, E6). The runtime maintains them exactly as the
microcode does, because Lisp reads them and `DISK-SAVE` depends on them.

### 4.3 Translation

The runtime keeps one derived table, `xlate[65536]`, indexed by virtual page
(`layout.json` `address_space`: 256-word pages, 24 mapped bits):
frame number, access permission, and four flags (`device`, `oldspace`,
`extra_pdl`, `code`). `oldspace` and `extra_pdl` are the map meta bits 19
and 18 the transporter and the write test dispatch on (`transport` table),
held clear-means-set: a set flag is a clear meta bit. It replaces the
CADR's two hardware map levels and is a cache:
it can be rebuilt at any time from the guest's wired tables and the wired
size, and nothing reads it except the access funnel. A page below
`%SYS-COM-WIRED-SIZE` is in the frame of the same number and has no page
hash table entry (its physical-page data word is 177777 octal); every other
resident page is in the frame its table entry names. A table lookup starts
at the page's hash, steps one entry at a time with wrap-around, and ends at
the page's entry or at the first invalid entry, which means the page is
absent; deletion moves later entries back so that no hole splits a probe
chain (`layout.json` `page_hash_table` `end`). The guest's lookup has no
pass limit and never ends on a table with no hole; the runtime's stops
after one pass over the table and reports `FAULT`. A miss runs the pager
(section 8.2). Lisp never reads the hardware maps (E4); what it sees of them
is `%PHYSICAL-ADDRESS`, whose answer for a paged address is that frame, so
the runtime computes it from the table and the wired size; for the X-bus
and Unibus windows it is the bus address below, and for the A-memory
window, where the CADR returns a stale map entry, it stops with a precise
report. An
`xlate` entry never outlives the page hash table entry it was built from:
Lisp edits the table directly (the collector's page deallocation), and the
edit takes effect at once, where the CADR keeps a stale map entry until
its next flush. The two differ only for a reference to freed pages.

This holds by construction in the store routine (section 4.5), which every
write reaches, without any record of which table entry an `xlate` entry
came from: the table itself says. The table's place in the store and the
wired size are declared to the funnel together. System 100 changes them
only in the sequences the runtime implements in place of the microcode's
boot, `%DISK-RESTORE` and `%DISK-SAVE`, each of which declares them
again; no Lisp code stores them, and the declared values, not the
guest-visible system-communication words, are what the funnel uses
(`profiles/100/evidence/paging-table-writers.md`). A page is *backed* when it
is paged, at or above the wired size, and its `xlate` entry is neither a
miss nor a device entry.

The invariant is that a backed page's `xlate` entry exists only while the
table entry it was checked against names the page (its
`PHT1-VIRTUAL-PAGE-NUMBER` field, `layout.json` `page_hash_fields`) and
has not been written since. Setting the entry establishes it: the pager
names the table entry it built the `xlate` entry from, and the funnel
refuses the entry unless that table entry names the page at the call (a
wired, device or miss entry names none). The store routine keeps it:
before it changes any word of a table entry it decodes the page the entry
names and drops that page's `xlate` entry if the page is backed. Every
change to a table entry, whether by Lisp, the pager or a disk transfer,
passes through that routine, so no writer has to remember to invalidate,
and an `xlate` entry for a backed page cannot outlive the table entry it
was checked against. The check covers the page only: the frame, access
and flags the pager derives from the entry are the pager's to get right.
The pager therefore writes a table entry before it sets the `xlate` entry
built from it.

The new contents of a written entry need no drop: any `xlate` entry for
the newly named page was set from another table entry, which still names
that page and has not been written, so it is not stale. A table holding
two entries for one page loses the page on a write to either, and a wired
or device page named by an entry is left alone, as it never came from
one. Declaring the table again, or a new wired size, drops every `xlate`
entry but device entries. The cost is one subtraction and comparison per
store, and on a table write one load, a shift and mask, and at most one
entry cleared; no memory beyond the table's place and the wired size.
Compiled code that inlines the write hit path makes the same range check,
or calls the funnel for the frames that hold the table.

One function, `lm_vaddr_of(q)`, turns a pointer field into a virtual
address, and the funnel routes on it before any table lookup, as the
page-fault microcode does, comparing the 25-bit pointer (E4):

| Pointer (octal) | Reaches |
|---|---|
| below the lowest direct address, 76776000 | the paged space, through `xlate` |
| 176776000-176777777 | A-memory word pointer bits 0-9, whose words 0-37 are the M-memory registers (the CADR keeps them in both memories). When the binding microcode stores an external-value-cell pointer into the window, the word that pointer addresses is stored instead (E4) |
| 177000000-177377777, and the 24-bit form 77000000-77377777 | the X-bus at physical 17000000 up: the TV buffer, then device registers |
| 177400000-177777777, and the 24-bit form 77400000-77777777 | the Unibus: window word n is Unibus byte address 2n |
| 76776000-76777777 and 100000000-176775777 (the gap) | stops with a precise report |

So `xlate` keeps 2^16 entries and never sees bit 24. The window addresses
and the 24-bit forms come from the generated layout (`layout.json`
`address_windows`, `io.json` `windows` alias bits). A device handler is
called with the window's 25-bit address whichever form was named, and the
M-memory words 0-37 of the A-memory window have their own handler slot,
for reads and writes alike, so each word has one owner. A typed access
that dispatches on the map bit of a word pointing into a window, either
form, or into the 24-bit A-memory alias takes its kind's outcome for map
bit set (`transport` table `direct_addresses`: the microcode gives an
address at or above the lowest direct address both meta bits set). A gap
pointer from 100000000 up shares its map entry with an ordinary page, so
such a dispatch stops with a precise report. A window address no
device answers stops with a precise report, as does a write that changes
`%LOWEST-DIRECT-VIRTUAL-ADDRESS` (A 210), which Lisp may lower and which
moves the paging bound on the CADR. On the CADR the gap does not trap: it
reaches physical memory modulo 2^22, or, through the shared map entry, the
frame of the page that differs from it only in bit 24. No Lisp code found
addresses it, so the runtime reports a reference instead of reproducing
that aliasing.

### 4.4 Microcode variables and I/O space

Variables the microcode exposes to Lisp occupy fixed virtual addresses (E9).
The cold load forwards the value cell of each listed A- and M-memory
variable (a one-Q forward) to the A-memory virtual address of its microcode
location; the `ucode` table lists those variables with their A-memory
indexes and addresses. The microcode's meters are not forwarded: Lisp reads
them as untyped words at the A-memory virtual address plus the counter-block
index one forwarded variable holds, and they keep that address. That is the
cold-load builder's mechanism; that the booted band still holds those
forwards is provisional until E9 follows them in `LOD2`.
The runtime stores those variables at those addresses, in the machine's
A-memory that the A-memory window's device serves (state contract 1), and
reads them from there; `lm_state_t` (section 5.1) holds only state Lisp cannot see. Device
address ranges are marked `device` in `xlate` and route to device handlers.
The microcode pages only addresses below its lowest direct address,
`%LOWEST-DIRECT-VIRTUAL-ADDRESS`, which the boot leaves at its initial
24-bit value 76776000 octal (E4). The windows start, in the 25-bit
pointer, at 176776000 octal (A-memory), 177000000 (X-bus I/O) and
177400000 (Unibus) (`layout.json` `address_windows`); section 4.3 routes
them. A typed read of a word pointing there (a forwarded variable's one-Q
forward, say) takes its access kind's outcome for a page that is not old
space (`transport` table `direct_addresses`).
Lisp reaches the A-memory window through forwarded variables and
meters, and devices through the X-bus and Unibus windows, by pointer or
with `%XBUS-READ`/`%UNIBUS-READ` and their writes, which add a bus
offset to the window base; the runtime takes the sum as a 25-bit pointer
and routes it through section 4.3 like any other, never as a device index. The level-1 map reloads also write a reverse
level-1 map into system-communication words 440-477 and count themselves in
three meters; nothing in Lisp reads that table, and the runtime, which has
no hardware map, maintains neither: the meters, which Lisp displays, stay
as loaded (E4).
The TV framebuffer is the start of the X-bus window: plain memory that
the display host reads.

### 4.5 The access funnel

Every access by the interpreter, compiled code, primitives, the pager, disk
transfers, the debugger interface and host tools goes through one of these:

| Access | Contract |
|---|---|
| Raw read / write | The exact word. Used by low-level primitives. A raw write that the microcode follows with its write test, such as a push on the special PDL, runs the typed write's write test on the word first and stores it exactly. |
| Typed read | Takes one of the microcode's access kinds (`transport` table): by the word's data type and whether the page it points to is old space, returns the word, follows forwarding words, traps on trap markers, transports old-space pointers (section 8.1), or stops. The kind decides which forwarding is followed and what traps; for example a plain read traps on an unbound (`DTP-NULL`) value, while binding returns it. |
| Typed write | Reads the destination by the access kind its caller names (the microcode's `TRANSPORT-WRITE` for a plain store; each kind's outcomes are the `transport` table's), preserves the destination's CDR code, and checks the stored word as the microcode's write test does: a pointer into the extra-PDL area or to a stack closure may be copied out first (provisional: the lockstep differential, section 13.1, confirms when). The destination's words are read before the write is decided, so they are read through a device only when its installer declared its reads free of side effects, as the A-memory window's device is (a store into a variable forwarded into the window); at any other device on the way the write stops with a precise report before the device is called. |
| Code fetch | A 16-bit instruction at a (FEF, halfword index), bounds-checked against the FEF. The fetch a boundary follows reads the same word unbounded, as the CADR's does (`docs/lockstep.md` section 3); the instruction's own fetch checks the bound. |
| Physical | By physical address, for disk transfers and physical-address primitives. |

The four virtual accesses resolve through `xlate` and the physical one by
store index, and every write ends in one store routine. That routine
is the single point where a write to a `code` page drops compiled-code
lookups, where a write to the page hash table drops the `xlate` entry of
the page the written table entry names (section 4.3), and where dirty state
is recorded. Because every write reaches it by
construction, no writer has to remember invalidation. An access to an
unmapped address is a guest fault or a device call, never a host
out-of-bounds read. The funnel also counts work units: one for each
word a virtual access reads or writes and one for each CAR, CDR or
CAR-and-CDR step, per unit of work (an instruction, one step of a
boundary's work, or a host entry, each starting the count at 0). It
refuses, with no effect, the word past the work budget, and it bounds
the services one unit starts (its fills of `xlate` from the page hash
table and its pager operations) by a host resource limit (instruction
contract 3.2). Every loop whose trip count comes from guest data
charges at least one work unit an iteration, so it is bounded without
counting steps of its own. A stop at either limit is terminal: the
state stays as the unit left it at the refused access. Compiled code may
inline the hit path of a read or write, adding to that count as the
funnel does; it calls the funnel on any miss and whenever the count
plus the access's words would pass the budget.

### 4.6 Objects

NIL and T are the world's own symbols. Lists are CDR-coded and every list
operation honours the codes, including `RPLACD` on a compact cell, which
forwards. Numbers, arrays (all types, displaced and indirect, with leaders),
strings, locatives, closures, entities, instances, select-methods, stack
groups and FEFs keep their original layouts. `EQ` is word comparison under
the profile's rule. Where an object ends in its region, how an area's
regions are chained, and where a symbol keeps its cells are the
`objects` table's, read from the microcode's `STRUCTURE-INFO` and region
lists; the scavenger and any tool that walks a band use those sizes.

## 5. Machine state, FEFs and calls

### 5.1 State

The state contract ([docs/state-contract.md](docs/state-contract.md))
classifies every microcode register that holds a value across a
macroinstruction boundary into four sets: Lisp-visible (stored in guest
memory at its A-memory window address, section 4.4, and compared there),
hidden (a field of `lm_state_t` or of a device model; a stack-group switch
saves the ones the historical leader has slots for), derived (computed from state the runtime holds, such as `A-LOCALP`) and not modelled
(scratch, constants and the state of hardware the runtime
does not have). It fixes the fields:

```c
struct lm_state {
    uint64_t   icount;            /* macroinstructions completed */
    uint64_t   vtime;             /* virtual microseconds (11.1) */
    uint64_t   next_tick;         /* virtual time of the next 60 Hz tick */
    uint64_t   timer_due;         /* interval timer expiry, 0 if not armed */
    uint64_t   events_delivered;  /* replayed events delivered */
    lm_q_t     fef;               /* running function */
    uint32_t   pc;                /* halfword index within fef */
    lm_vaddr_t ap;                /* current frame (M-AP) */
    lm_vaddr_t ipmark;            /* newest open call block (A-IPMARK) */
    lm_vaddr_t sp;                /* top of the regular PDL */
    lm_vaddr_t sb;                /* top of the special PDL (A-QLBNDP) */
    lm_q_t     t;                 /* last value, tested by branches (M-T) */
    lm_q_t     trap_ap_level;     /* debug-loop stop level */
    bool       sb_request;        /* sequence break requested */
    uint32_t   scons_cache[5];    /* structure cons cache, A 273-277 */
    uint32_t   lcons_cache[5];    /* list cons cache, A 300-304 */
    uint32_t   findcore_scan;     /* pager: next frame for replacement */
    uint32_t   aging_scan;        /* pager: next frame for aging */
    uint32_t   scav[6];           /* scavenger position, A 262-267 */
    uint32_t   tv_clock_counter;  /* ticks to the next clock break */
    uint32_t   budget;            /* instructions left in this slice */
    lm_stop_t  stop;              /* why the last run returned */
};
```

The contract gives each field's width, meaning and source register, the
fields excluded from comparison and why, and MACH version 2 of the state
image (section 10.3). The current stack group is not a field: it is the
Lisp-visible `%CURRENT-STACK-GROUP`. The byte address the trace digest
uses is derived from `fef` and `pc`.

The CADR keeps the top of the stack in a hardware buffer. The runtime keeps
the whole stack in guest memory; the oracle adapter flushes the buffer before
it exports, so the two views compare word for word up to the top of the
stack; words above it, which the buffer never flushed, are not state
(state contract, exclusion X8).

`ap` is the frame pointer from which `frame.json` indexes a frame's words
(section 5.3). M-FLAGS, whose binding-block-open bit each frame's exit
state saves, is Lisp-visible: Lisp reads and writes it as `%MODE-FLAGS`,
and its fields (`m_flags_fields`) agree with the microcode's own
definition.

### 5.2 FEFs

A FEF is the original object, laid out as `fef.json` describes. Its fixed
header of six words (`header_length`) holds the start PC and flags, the
total length in words, the function name, the fast argument option, the
special-variable bitmap, and a word giving the local-block length and the
origin and length of the binding descriptors (ADL). After the fixed header
the compiler places, in order (`boxed_layout`): the special value-cell
pointers, the self-flavor name when the function uses SELF's instance
variables, the ADL, the literals, the lexical-closure variable codes and
the debugging information when present (any part may be empty); then the packed 16-bit
instructions. The decoder does not rely on the compiler's order: it finds
the ADL and the code from the header alone.

The ADL origin counts words from the FEF's first word and the ADL length
counts entries, not words (`adl_location`): the call microcode adds the
origin to the FEF's address to reach the first entry and counts the
length down once per entry word it reads; the compiler stores as the
origin a LAP tag's word index and as the length the number of entries it
emits; the guest's DESCRIBE reads the self-flavor name at the origin less
one. Each ADL entry is one word, followed by a name word when its name
field is set and, for an optional argument or auxiliary variable, by an
initialization word when its init option carries data: a value, a
locative, an operand address, or for an optional argument with an
alternate start the PC entry continues at when that argument is supplied
(`adl_entry_words`). The decoder walks the ADL from the origin: it reads
an entry, steps past the words that follow it to the next entry, and
stops after length entries; the whole walk must lie between the fixed
header and the code. The step rule comes from the compiler and the
guest's ADL walkers and agrees with where the call microcode's tables
(`adl_dispatch`) read an init option (a hand check; the extractor does
not compare the two). The units and the step rule are provisional until
the E2/S1.6 comparison below, which must compare the length with the
number of entries in the guest's ADL list, since the guest's walkers
follow the list rather than the length; if a FEF disagrees, the guest's
reading wins, and until then the walk refuses a FEF whose entries do
not fit before the code.

The four fast-FEF header types of the header-type enumeration, and the
header fields the constants file defines for them, are unused in System
100 (`fast_fef`): the storage microcode's dispatches on the header type
stop (ILLOP) on them, the call microcode enters a FEF without reading its
header type, and the release's compiler only makes ordinary FEF
headers. The
decoder refuses a FEF whose header has a fast-FEF type with a precise
report. This is provisional until the S1.8 census, extended to count
the header type of every FEF in the LOD2 band, confirms it; refusal stays the behaviour if the census cannot run,
since the original microcode stops when its storage routines meet such a
header.

Instructions run from the start PC up to the limit PC, both in halfwords
from the FEF's first word, two to a word with the even PC in the low half
(`start_pc`, `limit_pc`, `instruction_fetch`). The fast argument option is
an argument descriptor (`fast_argument_option`). Both are derived from the
guest's accessors, loader and call microcode and stay provisional until
E2/S1.6 compares our decoder with the guest's DISASSEMBLE and DESCRIBE on
a FEF corpus; if a FEF disagrees, the guest's reading wins and the table
is corrected. The decoder reads the ADL's origin and length with the
fields the call microcode refers to (`microcode_references`); the guest's
own accessors for them name fields the constants file does not define
(`accessors`, unverified until the same E2/S1.6 comparison).

A FEF is never replaced by a host handle. Before a FEF is executed or
compiled its header is validated: total length, start of code and argument
descriptors must be consistent and inside the object. Code is found only
from a FEF header, never by scanning memory.

### 5.3 Call protocol

A call is built incrementally on the stack: an opening instruction pushes a
call block and records where the result goes; argument pushes follow; the
instruction with the last-argument destination activates the frame. Argument
evaluation may itself contain complete calls. Results are delivered according
to the destination recorded in the frame, which includes returning from the
caller and multiple-value forms.

Frames keep the historical layout of `frame.json`, so the guest's debugger
and stack-group code read them unchanged. A call block is four words at
the frame pointer's indexes -3 to 0: the call state, exit state and entry
state words, which are fixnums, then the function (`call_block`,
`call_block_layout`); the arguments follow from index 1. The call state,
stored when the block is opened, holds the destination, the deltas back to
the previous open and active blocks and flags such as ADI-present and
trap-on-exit; the exit state, stored when the frame calls out, holds the
saved PC in halfwords from the FEF, the saved binding-block-open bit and
the micro-stack-saved flag; the entry state, stored at entry, holds the
number of arguments supplied, the local block's offset from the frame
pointer and the rest-argument flags (`state_fields`). These come from the
constants file and agree with the guest's accessors, except one accessor
that names a call-state field the constants file does not define
(`accessors`, unverified until the lockstep differential, section 13.1,
covers calls). Additional information (ADI) for a call, of the kinds in
`adi_kinds` such as multiple-value return information and a catch's
restart PC, lies in two-word pairs directly below the call block, chained
by a flag (`adi_layout`). A special binding is two special-PDL words: the
data type and pointer of the value it displaced, that word's CDR-code bits
carrying the binding flags, and then a locative to the bound cell. The
first binding of a block is flagged, and a frame's saved micro-stack lies
there as a block of fixnums whose lowest word is flagged; walking down
from the top, a walker tells the two apart by a record's top word, a
locative for a binding. While a stack group is switched out with its
bindings swapped (`%%SG-ST-IN-SWAPPED-STATE`; a stack-group call may leave
them unswapped), the lower word holds the group's own value
(`special_pdl_records`). The ADI and special-PDL record
shapes are read from the call and binding microcode and are provisional:
the ADI layout until the lockstep covers multiple values and catch, the
contents of a swapped binding until the lockstep switches a stack group
with bindings (E7 confirms the block shape and the discriminator on the
band's stack groups and the resident ones of three later exported
states). If either differs, the reference
wins and the table is corrected.
Catch frames, throws, unwind-protect cleanup and multiple-value returns,
with the ADI each uses, follow [the nonlocal exit
contract](docs/nonlocal-contract.md).

One implementation serves both tiers:

```c
void lm_call_open(lm_t *vm, lm_q_t fn, uint32_t dest);
void lm_call_activate(lm_t *vm);            /* dispatches on callee type */
void lm_return(lm_t *vm, lm_q_t value);     /* unwinds one frame, delivers */
```

Activation dispatches on the function's datatype: FEF (argument checking,
optional/rest handling and bindings driven by its descriptors), microcode
entry (a primitive, section 7), interpreted function (transfers to the
guest's evaluator entry), closure, entity and instance, select-method, array
called as a function, stack group; [the callee contract](docs/callee-contract.md)
gives every non-FEF type. A FEF whose header has `%%FEFH-FAST-ARG`
set is entered through its fast argument option, the argument descriptor
in its header (`fef.json` `fast_argument_option`, provisional as section
5.2 says); any other FEF is entered through its ADL. The call microcode
refers to no ADL data-type, quote-status or functional field by name
(`microcode_references`), so activation does not check them. This is
provisional, since a use written as a number is not found, until the
lockstep differential (section 13.1) covers FEF entry; if the reference
checks a field, activation checks it the same way. Entry through the ADL
follows the call microcode's dispatch tables (`adl_dispatch`): on each
entry's syntax while arguments remain and once they run out, and on its
init option when an optional argument is supplied or a variable is
initialized without one. Activation takes the same action per table entry,
provisional until the lockstep covers FEF entry. A syntax whose entry is
the microcode's illegal-operation halt, or an init option past the end of
its table (the 4-bit field has 8 entries; what the reference does past
them is unverified), stops activation with a precise report. Every frame
is a guest frame. A primitive
that must call back into Lisp does so by pushing a frame and a continuation
(section 5.4) and returning to the dispatcher. No tier removes a frame the
debugger could see.

### 5.4 Continuations

An operation that cannot finish in one step, because it calls Lisp, switches
stack groups or traps, records where it continues. On the CADR that record is
a microcode return address on the micro-stack, and it is guest-visible in two
places (E7): stack groups save it, and the error handler receives the trap's
microcode address, looks it up in the microcode-323 error table to classify
the error, and resumes at a named restart, which the table's `RESTART`
entries place at the microcode address after the entry's.

A stack group holds microcode addresses in two forms (`sg` table,
`saved_state`). The leader word `SG-TRAP-MICRO-PC` holds the micro-PC of
the last call to the trap entry. The second form is per frame. When a
frame is left with micro-stack entries above the base, the frame-leave
routine moves them to the special PDL as one block of fixnums and flags
that frame's exit-state word (`%%LP-EXS-MICRO-STACK-SAVED`). Both a
stack-group switch and a microcode call into Lisp leave frames this way.
The block comes back when the stack group resumes in that frame, or when
the frame returns or is thrown through. A saved stack group can therefore
carry such blocks in any frame, the band's stack groups included. The base
entry is not saved: it is rebuilt from the state word's
instruction-dispatch field. The runtime reads each address in a block as
a continuation token from the closed set below, like a restart address.

What the guest holds (E7, `profiles/100/evidence/E7.md`):

* A block word is a fixnum whose low 14 bits are the return address of
  a microinstruction that pushed the micro-stack. In every word seen the
  pointer-field bits above them are clear (provisional: the microcode can
  set a flag there, `%%-PPBSPC`, in its throw path; the lockstep over a
  throw through such a frame confirms). A word with a flag the runtime
  does not model stops the machine with a report. The continuations seen
  are the return in the microcode's apply of a Lisp function, the
  `D-PDL` continuation of a miscellaneous instruction, and the
  `D-RETURN` continuation of a trapping instruction.
* The System 100 band already holds blocks in six stack groups, so the
  runtime reads blocks before it has written any.
* `SG-TRAP-MICRO-PC` holds the trap's error-table key unchanged and stays
  stale until the next trap. The error handler's foothold copies the
  leader, this word included, as pairs of a pointer field and its tag
  bits; the copied trap word is the same key.

The runtime writes a block wherever the microcode would, with the token of
the continuation it stands for, so the error handler's walk and its
proceed see the shapes they expect.
[EQUAL and EQUALP](docs/instruction-contract.md) (section 17) call
into Lisp this way past a fixed micro-stack depth; that section gives
the blocks they leave.

The runtime uses the same vocabulary. Every continuation and trap
site in the runtime carries the address its counterpart has in microcode 323,
taken from the `ucode` table. A saved stack group contains values the
original tools can interpret, and a restart address written by the error
handler selects the matching runtime continuation. The set is closed and
has three parts: the error table's trap keys, the restart addresses its
`RESTART` entries name, and the return addresses of the microinstructions
that push the micro-stack (calls, and dispatches with the push bit), which
the `ucode` table lists. An address outside it, read where a token is
expected, stops the machine with a report. This is the one place the runtime carries
microcode addresses, and they are opaque tokens, not executable locations.

The stack-group contract ([docs/stack-group-contract.md](docs/stack-group-contract.md)) fixes the switch, the saved state and these blocks, and sequence breaks.

## 6. Decoder and interpreter

Decode is a pure function of one instruction word, plus the following word
for a long branch or an extended operand address (the `isa` table's
`instruction_length`). It reads nothing but the code stream.

```c
typedef struct lm_op {          /* include/lm/decode.h has every field */
    uint16_t raw, ext;          /* the halfwords; ext only when len is 2 */
    uint8_t  len, status, form; /* halfwords; legal/undefined/invalid; form */
    uint8_t  opcode, sub, dest; /* opcode, sub-opcode, destination fields */
    uint8_t  mode, reg;         /* address mode and register */
    uint16_t offset, index;     /* address offset and the mode's index */
    uint16_t misc, operand;     /* misc number; count or array index */
    int32_t  branch_disp, branch_target;
    bool     unverified;        /* used a fact the tables mark unverified */
    const char *name;           /* operation name from the tables */
} lm_op_t;

lm_op_t  lm_decode(uint16_t word, uint16_t next);
lm_run_t lm_run(lm_t *vm, uint32_t budget);
```

The form is one per clause of the guest disassembler's operations table;
the generator (`tools/gen-decode-tables`) refuses a table whose clauses
have another shape, generates the opcode-to-form map, and the decoder
statically asserts each table's size against the field that indexes it,
so the decoder's fixed control flow and the generated tables cannot drift
apart unnoticed. A decode that used a fact the tables mark
unverified (the branch-sign bound, a conflicting misc number, a register-7
mode whose index the microcode comparison does not cover) says so in
`unverified`, and the disassembly prints it.

Execution has three ordered phases: fetch the operand (which may pop, follow
forwarding or trap), perform the operation, deliver to the destination (which
may push, set indicators, extend a call or return). The order is observable
and is never rearranged. [The instruction contract](docs/instruction-contract.md)
fixes what the fetch reads, pops and traps on for every address mode,
what each destination changes, and what the branches test in `t`.
Its sections 16 and 18 to 20 give the misc primitives of S3.10 (section 18:
shifts, remainder and raw byte rows; array stores, multi-dimensional and
indirect arrays; section 19: list stores, symbol cells, predicates and PDL
rows; section 20: property lists, NTH, AP-1 and TYPEP-STRUCTURE-OR-FLAVOR).

All 65,536 encodings are classified as legal, undefined (the tables give
no operation or operand mode) or invalid (the microcode's dispatch traps)
by an exhaustive test, and the classification and disassembly are compared with the
guest's own disassembler. Field layouts and the miscellaneous-instruction
table are generated from the profile; there is no generated 64K runtime table.
The decoder's other tables come from the `isa` table too, as read from the
guest's disassembler and provisional until E2: operation names by opcode,
sub-opcode and destination (`operations`), operand modes by register and
offset for one-word and extended addresses (`address_modes`), the
second-halfword layouts (`extended_address`, `long_branch`), and the forms
in the misc range: the array references below misc number 200 octal with
their index rule, UNBIND counting n - 177 and PDL-POP counting n - 220.

`lm_run` executes until the budget is spent or the machine stops. Stop
reasons are a closed set:

| Stop | Meaning |
|---|---|
| `BUDGET` | Slice finished; resumable. |
| `IDLE` | The guest is waiting; the host may sleep until the next event. |
| `HALT` | The guest halted or requested a boot. |
| `UNIMPLEMENTED` | A legal operation with no handler. The report names the band, FEF, PC, raw words, decoded form and catalog row. |
| `FAULT` | A runtime invariant failed or the image is malformed. Not resumable. |

Guest traps are not stops: they enter the guest's error handler (section 8.3)
and execution continues. An invalid encoding is a guest trap; an unimplemented
legal one is `UNIMPLEMENTED`. Nothing substitutes NIL for a missing handler.

## 7. Primitives: replacing the microcode

This is most of the work. The microcode implements the instruction set and
also several hundred services that Lisp calls directly, plus mechanisms Lisp
never calls but depends on (paging, transport, interrupts).

The catalog (section 3.2) lists every entry Lisp can reach: miscellaneous
instructions, microcode-entry function objects, trap entries and the boot
entry. Handlers are grouped by contract:

- **Data:** list, symbol, array and string access; numbers; byte fields;
  equality; type dispatch.
- **Control:** frames, `APPLY`, catch/throw, unwind, dynamic binding, multiple
  values, stack-group switching.
- **Storage:** raw and typed access, allocation, forwarding, area and region
  operations, page and wiring operations, collector cooperation.
- **Devices:** disk operations, clock and interrupt control, display helpers
  (bit-block transfer, character and line drawing), keyboard, mouse, Chaosnet.

Rules for every handler:

- It is derived from the microcode routine it replaces, written independently
  from a prose contract in the catalog. Microcode source is never transcribed
  into the runtime.
- It uses only the funnel (section 4.5) for memory.
- It holds no guest pointer in a C local across anything that can allocate,
  transport or switch stack groups. Values that must survive are on the guest
  stack. The catalog marks each handler as allocating or not, and debug builds
  check the rule by poisoning a handle table at every such point.
- It leaves the machine in a state the trap and restart rules of section 5.4
  can describe.
- It does not recurse on guest data. Depth that depends on the guest (nested
  lists, forwarding chains, transport) is iterated or kept on the guest
  stack, so host stack use is bounded. The Wasm build places the C stack
  below static data, so an overflow traps instead of overwriting state.

The contracts name the interfaces one package offers another as
`lm_<name>(vm, ...)`, giving the arguments and results that carry
meaning. The code's spelling differs in three fixed ways. An interface
that can trap or stop the run takes, after `vm`, the instruction
(`insn_t`) whose report a stop fills, records the stop itself, and
returns false (or its own stopped value) after it; a result it computes
then comes back through a final out-parameter. An operation of the
interpreter's own files in `src/core` (the instruction rows, calls,
binding, the allocator) is spelled `lm_t0_<name>`; a package with its
own module keeps its prefix wherever it is declared (`lm_pager_`,
`lm_region_`, `lm_disk_`, `lm_devices_`, `lm_kbd_`, `lm_chaos_`). An
interface reached from inside the access funnel, where no instruction
is at hand (the pager's), returns the funnel's status instead. Apart
from that spelling, a contract's name, arguments, results and owning
package match the header; a difference is a defect, fixed in whichever
is wrong.

Guest numbers are computed in integer arithmetic. Flonum and small-flonum
formats, rounding and bignum algorithms follow the microcode (E10,
`profiles/100/evidence/E10.md`); host floating point is not used for guest
values. Fixnum, bignum, flonum and small-flonum arithmetic are primitives.
Rationals and complex numbers are consed by primitives, but arithmetic on
them is Lisp: as in the microcode, an operation that meets one calls the
guest's numeric support-vector functions. The representations, the
generic dispatch and every operation's bits are in
[docs/numbers-contract.md](docs/numbers-contract.md).

Microcode entries are bound by number at boot from the `misc` table. The
guest's own tables of microcode addresses are loaded from the band unchanged;
they are data to the guest and unused by the runtime except as section 5.4
tokens. Loading different microcode and microcompiled functions is out of
scope and stops with a report.

A routine that resists specification may be studied under the oracle, but no
microinstruction interpreter ships and none counts toward a gate.

## 8. Allocation, collection, paging and traps

### 8.1 Allocation and garbage collection

Allocation follows the microcode's algorithm over the guest's area and region
tables, which are guest memory. Following it exactly makes object addresses
match the reference, so differential comparison of allocating code stays
exact rather than structural.

The System 100 collector is a copying collector split between Lisp (policy,
flip) and microcode (transport on read, scavenging during allocation) (E8).
The runtime implements the microcode half and runs the original Lisp half.
The read barrier is the typed read: a pointer into a page whose `oldspace`
flag is set is transported before use. Which data types are pointers to the
barrier, and what each access kind does with a forwarding word or a trap
marker, are the `transport` table's (from the microcode's dispatch on data
type and the old-space map bit); a forwarding word into old space is
usually transported before it is followed (the table gives the exceptions),
and a word found in old space is copied, or snapped to its copy, by the
table's old-space dispatch. Each forward's new address is the table's
(`forward_addresses`): the forwarding word's pointer, or for a
body-forward the pointer of the header-forward its own pointer reaches
plus the word's offset from that old header. A word pointing into a window
(section 4.4) or its 24-bit form is never in old space: the
microcode gives such an address both map meta bits set, so it takes its
access kind's outcome for map bit set (`direct_addresses`). The table is
extracted from the sources; that transport outcomes match the reference
waits on E8 and the lockstep differential (section 13.1). While no old
space exists the flag is clear everywhere and the barrier costs one test.

In the booted band the collector is off (E8,
`profiles/100/evidence/E8.md`): no region is old, the collector process
never runs, and scavenging stays inhibited until the guest calls `GC-ON`.
One part of the microcode half runs in every session regardless: numbers
are consed in the extra PDL, and a boxed store of a pointer into it is a
write barrier that copies the number into a copy-space region with the
transporter's copy. The runtime implements that
barrier, with the extra PDL's overflow purge, before the Listener gate;
the read barrier's transport, the scavenger and the flip are exercised
only once the guest turns the collector on. The allocator contract
([docs/allocator-contract.md](docs/allocator-contract.md)) gives the
allocation algorithm, the cons caches, region creation, the extra PDL
and its write barrier and copy.

Roots are found the way the microcode finds them, from guest memory. Because
the runtime and compiled code keep no guest pointers outside guest memory
across a possible transport (section 7), there is no host root set to
enumerate. The collector is never replaced by a host collector.

### 8.2 Paging

The pager implements the microcode's page-fault path over the guest's tables
(wired pages, below the wired size, never fault):
find the page's disk address, choose and write back a victim if no frame is
free, read the page, update the page hash table and physical-page data, and
fill `xlate` from the table entry it wrote (section 4.3). A miss on a
resident page, which a table write or a declaration can cause, fills
`xlate` from the page's table entry, or for a wired page from the wired
size, without disk traffic. Disk transfers
are synchronous (E5), so a fault completes inside the access that caused
it and needs no restart state; a swap still
runs the page ager when the microcode's would, since page ages are guest
visible. Physical memory
is configured at the largest size the boot code accepts (E15), which makes
steady-state faults rare without changing any guest-visible structure.

The alternative of a flat always-resident virtual array with a synthesized
page table was rejected: it requires knowing every guest reader of paging
state, and that list is open-ended. Implementing the pager is closed work
against one body of microcode.

[The pager contract](docs/pager-contract.md) gives the fault path, the
replacement and aging order, the table operations, the paging misc
instructions and which page-table words are compared at checkpoints.

### 8.3 Traps

A guest trap is raised by a handler with a class and a section 5.4 token. The
runtime saves state into the current stack group in the historical format and
enters the guest's error-handler stack group as the microcode does. Sequence
breaks and interrupts are taken only at instruction boundaries and at the
points the microcode allows. A host-side failure (bounds violation in the
runtime, malformed image, Wasm trap) is `FAULT`, never a guest error.

## 9. Compiler

### 9.1 Unit and key

The compile unit is one FEF. The key is a hash of the words that determine
its code: the header fields that locate and describe the instructions, and
the instructions themselves, together with the profile and code-ABI versions.
Compiled code reads the current FEF address, literals, value cells and frame
slots from machine state at run time. It contains no guest address and no
literal value, so it is correct for any FEF with the same key wherever that
FEF lives and whatever its literals hold.

### 9.2 Generated code

```
(func (param $vm i32) (param $entry i32) (result i32))
```

The function is a `br_table` over the FEF's resume points (function entry,
branch targets, instructions following a call or any operation that can
leave) with straight-line code between them. It returns when control leaves
the FEF or a stop is pending; the dispatcher then continues from machine
state. Rules:

- Before any operation that can trap, allocate, call or switch, the guest PC
  and stack pointer in machine state are current. Compiled code keeps no
  guest value only in a Wasm local across such an operation.
- Baseline code is a sequence of calls to the same operation functions T0
  uses. A fast path replaces a call only when it has an interpreter
  equivalence test and a guard-failure test, and its miss path is that call.
- Compiled code makes exactly the funnel accesses and list-step charges
  T0 makes for each instruction, none removed or merged, so its work
  count, and any stop at the work budget, is T0's (instruction contract
  3.2).
- Budget is counted per instruction and tested once per resume point and at
  backward branches, never at each branch site. Raising a pending event
  zeroes the budget, so one signed comparison covers both "slice over" and
  "event pending". T0 and T1 retire exactly the same instruction count.
- Checks that guard a whole function (the FEF still hashes to this code,
  stepping is off) are made by the dispatcher before entry, not in the code.
- Calls return to the dispatcher. Zetalisp code is made of small functions,
  so this round trip is the expected ceiling on T1's gain and the first
  thing S6.7 measures. Activating a compiled callee without leaving
  compiled code is the planned next step if it dominates; inline caches and
  inlining stay excluded until measurement justifies the dependency
  tracking they need.

The emitter is C in the core and writes canonical Wasm binary directly, in
one pass into a fixed buffer, reserving padded lengths and patching them:
no LLVM, no text format, no allocation. A FEF whose code does not fit is
not compiled and stays in T0. CI validates emitted modules with an
external validator.

### 9.3 Linking and dispatch

The core is linked with a fixed block of stub functions at the end of its
function table. A generated module imports only the core's memory and
function table; it reaches operations by indirect call through fixed table
indices, which are part of the code ABI version in the key. Every module
therefore has the same import section. The host installs its function over
one stub (E13); a build check asserts the stub block's position, since link
flags can move it. The table never grows. An unoccupied slot holds its stub, which
returns to the dispatcher, so a call through a stale slot is harmless. The
dispatcher calls a compiled FEF with an ordinary indirect call from C. Slot
numbers are host bookkeeping and never appear in guest memory or in a state
image; loading a state image resets every slot.

Lookup is two tables. `code_by_key` maps a key to a slot and lives for the
session. `code_by_addr` maps a FEF address to a slot and is the fast path.
The address entry also holds a countdown of instructions executed in that
FEF. A FEF is compiled when the countdown expires, not on first use: most FEFs run a handful of times and compiling them costs more
than interpreting them. The threshold is provisional until S6.7 measures it.

In the browser the worker compiles synchronously with the `Module` and
`Instance` constructors, so there are no pending jobs and no stale results.
Compilation stays in the worker: Chromium refuses synchronous compilation of
modules over 8 MB on the main thread, while every engine measured accepts
16 MB for synchronous compilation in a worker. A function of up to 16 KB of
baseline-shaped code takes a median under 1 ms from bytes to first call (E13);
how much code real FEFs emit is provisional until the band reader (plan S1.3)
and S6.7 measure it. Two engine behaviours shape the host code:

- An engine may defer compiling a function until its first call; V8 does,
  and spends 40-95% of its bytes-to-first-call time there (E13). The host
  calls each new function once with an entry value that returns
  immediately, so the cost lands at install time and not inside a slice.
- Engines free a dropped module only at a collection, and JavaScriptCore
  cannot be made to collect on demand (E13); whether engines under-count a
  module's memory in their own reports is unmeasured. In V8 and SpiderMonkey
  a live module adds several times its code size, plus about 10 KB, to
  process memory (E13).
  Slots are reused by a clock and only between slices,
  when no compiled function is running; the number of live modules is
  bounded, and the host refuses to compile, leaving the FEF in
  T0, while too many dropped modules are still uncollected. Where an engine
  collects late this holds compilation off for a while, which costs speed,
  not correctness. The host counts a dropped module as uncollected until a
  `FinalizationRegistry` registered on its `Instance` reports it; a report
  can come late but never before the collection. That the engine also
  releases the module's code memory by then is provisional: process memory
  in V8 and SpiderMonkey is consistent with it over E13's three eviction
  cycles but does not prove it, and a page cannot observe it directly.
  What the design needs is weaker: that repeated compilation and eviction
  keep process memory under a bound. Until a long eviction run in an engine
  measures that bound, the host caps the compiled bytes it creates in a
  session in that engine; once the cap is spent, further FEFs stay in T0.

A precompiled cache is the same thing produced earlier: `lm compile` runs
the emitter over the FEFs a recorded boot executed and writes one module
plus a key list. At startup its keys preload `code_by_key`. There is no
separate AOT format, manifest or validation path; an entry is used only
when a FEF hashes to its key.

### 9.4 Invalidation

Compiled code cannot become wrong, only unfindable. The store routine clears
`code_by_addr` entries for a page with the `code` flag when that page is
written, and a flip or a `DISK-RESTORE` clears the table. The next execution
of a FEF at that address rehashes it and finds or compiles its code. Function
redefinition needs nothing: calls read the function cell every time.

A compiled function that is running when its own FEF is overwritten returns
to the dispatcher at its next resume point, because the store routine raises
a pending stop.

Single-stepping, breakpoints and tracing run T0. `--jit=off` runs T0 for
everything and is a supported configuration at every stage.

## 10. Boot and world images

### 10.1 What a band is

The release ships a disk image, a standalone `LOD1` cold-load band, a
standalone `LOD2` band, the system sources and a `usim` build [2]. A band is a
saved virtual memory image, not a machine snapshot: the PROM and microcode
read the disk label, size memory, build paging state, initialize registers
from the system-communication area and enter the world's initial function.

A band stores the pages its regions use, not a whole address space. The
cold band `LOD1` is a page image: block v is virtual page v. `LOD2` is
regionwise (the release calls it compressed): virtual pages 0-2, then each
non-free region's pages up to its free pointer, region after region, placed
by the band's own region tables. An incremental band holds only the pages
that differ from a regionwise base band. The microcode expands a band into
the PAGE partition, virtual page v at PAGE block v, for regions 3 up, and
then reads the wired pages into frames of the same number (E6).
[The band format](docs/band-format.md) is the contract;
`profiles/100/disk.json` holds its values and evidence E11 checks `LOD2`
against it. Pages a band does not carry (past a region's free pointer) are
neither written nor zeroed: they keep what the PAGE partition holds.
Allocation creates a new page without reading it, filled with trap words
that point at themselves; any other reference to such a page reads the
partition's contents, so direct boot expands exactly as the microcode does
and never zero-fills (E6). The microcode symbol area (virtual pages 3-6) is
not in the band: it is the microload's main-memory section.

### 10.2 Direct boot

`lm_boot` performs that initialization at the semantic level: read and
validate the label, select the band, validate its header against the profile,
initialize physical memory and the wired tables, set the microcode variables,
establish the initial stack group and enter the initial function (E6).

[The boot contract](docs/boot-contract.md) is defined by evidence: the
oracle's exported state at the first macroinstruction. `lm_boot` is correct
when it produces that state word for word, except for fields the contract
lists as unobservable. From there the engine runs the original boot and
reinitialization code in lockstep with the reference (section 13).

E6 (`profiles/100/evidence/E6.md`) lists the items and how each is made.
Most are copied (the expanded band, the wired pages, the microload's
symbol area and A-memory image) or derived without running anything (the
page hash table and physical-page data from the memory and wired sizes,
area origins, label and scratch-pad values, the stack limits and the first
frame: three fixnum 0 words and the FEF, no arguments or bindings, the PC
the FEF header names). The rest is allocated by running the runtime's own code on
a fixed sequence: the microcode pages in seven pages (the initial
function's cell, stack group, both PDLs, `AREA-REGION-LIST`, the FEF and
the page of a two-word flonum 0.0 it conses for `A-FLOATING-ZERO`), so
`lm_boot` makes the same references and allocation through the pager and
the allocator. Free frames' leftovers, microcode temporaries and the
reverse level-1 map (system-communication words 440-477) are
unobservable and not compared. The disk command lists at 700-777 are
compared word for word: the pager writes its swap lists there as the
microcode does, and the rest of the range keeps what the band brought
(`docs/state-contract.md` section 5, X3). Meters are observable (Lisp
displays them), and each has a defined runtime value: the count of the
runtime's equivalent event, or the loaded value for events the runtime does not have, such as map reloads and
PDL-buffer faults; the contract compares them against that definition.

A mid-run export, such as an idle Listener, is a test fixture for reaching
later code quickly and, in the browser, a startup shortcut (section 11.5).
It never replaces direct boot and satisfies no gate.

### 10.3 State image

One versioned, self-describing, little-endian file holds a machine state:
physical frames, `lm_state_t`, device state, the instruction count, and the
identity of the disk it belongs to: the base image digest and the overlay's
identifier and write generation. In a complete image all-zero frames are
omitted; a free frame (one the page hash table holds under the dummy
virtual page) may be omitted, and its contents are not machine state. The oracle adapter writes it,
`lm` reads and writes it, fixtures are small instances of it, and a host
checkpoint is one taken at a slice boundary. It contains no host pointers,
table slots or compiled code. The reader validates every length, address and
count before use and is fuzzed.

The image holds physical memory, not a virtual-memory view: a virtual page
is in the frame the guest's page hash table names, a wired page (below
`%SYS-COM-WIRED-SIZE`) in the frame of the same number, or else in the
paging partition of the disk, which the image identifies and whose written blocks
it carries or references. The guest's tables, being guest memory, travel
in the frames.

**Layout (version 2).** All integers are little-endian. A 32-byte header
holds the magic `LMSTATE\0`, u32 version 2, u32 section count (6, or 7
with DEVS), u64 file size and u64 zero. The sections follow, each at most
once and in this order: IDNT, MACH, AMEM, PMEM, DISK, the optional DEVS,
END; every section but DEVS is required. A section is a 4-byte ASCII tag
(NUL-padded), u32 zero, u64 payload length, the payload and zero bytes to
the next multiple of 8. END's payload is the SHA-256 of every byte before
END's section header, and nothing follows it. A reader rejects any other
magic, version, count or size, a tag out of place, a length past the end of
the file, nonzero reserved or padding bytes, a digest mismatch and any byte
after END; it checks the digest before it interprets the sections.

| Section | Payload |
|---|---|
| IDNT (160 bytes) | profile name (16 bytes, NUL-padded printable ASCII); the microcode version word (`%MICROCODE-VERSION-NUMBER`, the microcode's `A-VERSION`); u32 bytes per disk block; u32 disk blocks; u32 zero; SHA-256 of the base disk image; then for the current band and the current microload the disk label names: name (4 bytes), u32 first block, u32 blocks, u32 zero, SHA-256 of the partition in the base image |
| MACH (160 bytes) | the `lm_state_t` fields of section 5.1 except `budget` and `stop`, flags (bit 0: deterministic time; bit 1: partial image) and the bus interface status word, laid out as the state contract (`docs/state-contract.md`, section 6.2) gives |
| AMEM | u32 A-memory window address, u32 A-memory words (1024), u32 zero, u32 zero, then the words |
| PMEM | u32 words per frame, u32 frames of configured memory, u32 frames recorded, u32 zero, then per recorded frame: u32 frame number, u32 zero, the words. Frame numbers increase strictly and are below the configured count. In a complete image an unrecorded frame is all zero and an all-zero frame is not recorded; in a partial image an unrecorded frame is absent, an engine that reaches one stops with `FAULT` naming it, and the writer records every present frame, all-zero ones included |
| DISK | u32 bytes per block, u32 blocks recorded, u64 write generation (block writes since the base image, counting each write), a 16-byte overlay identifier, then per recorded block: u32 block number, u32 zero, the bytes. Block numbers increase strictly and are below the disk's block count. An all-zero identifier means the recorded blocks are every block written since the base image, as they are now (oracle exports); in a partial image (fixtures) the identifier is zero and an unrecorded block is absent (state contract, section 6.2); otherwise it names the host's persistent overlay (section 11.5) at that write generation and no blocks are recorded |
| DEVS (optional) | the device record (state contract section 6.3): TV control, the IOB CSR, the mouse registers, the Chaosnet interface, the microsecond clock latch and TV memory, in a versioned fixed-size record; an image without it loads the device state the device contract gives for an image with no record |

The reader also checks that IDNT names the profile it reads with, and the
recorded geometry against that profile: words per frame (`layout.json` `address_space`), bytes per block
(`disk.json` `block`) and the A-memory window address (`address_windows`).
It rejects a record that breaks the content's own consistency: a partition
outside the disk or with a name that is not non-empty, NUL-padded printable ASCII; a
MACH record the state contract's version 2 rules reject (flag bits, time
fields without deterministic time, stack pointers out of order); an
all-zero frame in a complete image; a partial image with a nonzero overlay
identifier; and with a zero overlay identifier a write generation below the
blocks recorded. Configured memory is bounded by the
runtime's store and the disk by the largest pack, as resource limits.
AMEM holds the whole A-memory window. A reader takes as machine state
from it the Lisp-visible words, the device-model words (the Chaosnet
transmit, display selected-sheet and mouse tracking state) and the two
catch fields at A 440-441 that the state contract lists, and takes the
loader words (the page-table registers, the PDL bounds, the constants
area, `NIL` and `T`, the paging partition and the local-block pointer)
as `lm_t`'s declarations and facts; `lm_state_t` otherwise comes from
MACH alone, although an oracle image also holds the microcode's A-memory
copies of its fields. An image the runtime writes holds each of those
words as the state contract's section 6.2 table gives it, so that it
loads back to the same machine, and zero in every other AMEM word. MACH
carries the bus interface status raw; the contract leaves it
unclassified.

**The oracle's export.** The adapter writes an image at a chosen
macroinstruction boundary, before that instruction runs and after the
boundary's deterministic tick, timer and input delivery (an importer must
not deliver them again), reading the machine and changing nothing: in
deterministic mode a run with an export follows the same path as one
without (S0.7 compares their traces). A configured export whose boundary
the run never reaches is reported at exit, and the file appears only when
complete. It flushes the PDL buffer into
its copy of memory, not into the machine: each live buffer word, from
`A-PDL-BUFFER-HEAD` to `PDL-BUFFER-POINTER`, goes to the frame that the
page hash table names for its virtual address. Page hash table entries and
the map are left as the microcode set them. The stack's pages keep the
PDL-buffer map status in the image's tables; that status comes from the
PDL area's region bits, not from what the buffer holds, so the runtime
keeps it too and the entries compare word for word (state contract,
section 4). The microcode can
swap a stack page out while its words are still in the buffer; an export
that meets one stops with a report instead of writing the words to the disk
copy. The oracle records non-zero free frames, because it does not decode
physical-page data.

A state image is serialized state, not a dump of linear memory. Loading one
starts from a freshly initialized core and fills it in, so nothing depends on
the C stack, Wasm globals or table contents of the instance that saved it,
and a build with a different layout can read it. Images are taken only
between slices.

### 10.4 Saving and self-hosting

`DISK-SAVE` runs as the guest implements it, over the pager and disk
primitives. A saved band must boot in this engine and in `usim`. Booting the
`LOD1` cold load and building a world from sources uses the original MINI
loader over Chaosnet (section 11.4); it is a later gate than booting `LOD2`.

## 11. Events, devices and hosts

### 11.1 Events and time

The host queues events between slices: key transitions, mouse motion, clock
ticks, received packets. The core delivers them at instruction boundaries.
In deterministic mode every event carries the instruction count at which it
is delivered, and time is virtual: it advances one microsecond at each
macroinstruction boundary and one microsecond at each read of the
microsecond clock (764120, the low word, which latches the high one),
including the reads the microcode makes inside an operation. A clock read
returns virtual time before the read's own advance. The 60 Hz tick falls
at each multiple of 16667 virtual microseconds, at the first boundary that
reaches it. This is the reference's rule (`docs/reference.md`,
Deterministic mode), and T0 keeps the same clock: for each operation it
advances virtual time by the number of clock reads the microcode for that
operation makes, so both engines return the same value at every read in
lockstep. The microcode's readers form a closed set: `%BEEP` (11.3), the
page swap (two reads per swap, whose difference also accumulates in
`A-DISK-WAIT-TIME`; uc-disk), the timestamp of a Unibus input from a
timestamped device and the timed-output wait (uc-interrupt `INTR-1`,
`INTR-OUTDEV-BUSY-WAIT`), mouse tracking and metering (uc-track-mouse,
uc-meter); the profile records each with its read count (`TODO.md`). The
reference also raises the interval timer interrupt 16 v virtual
microseconds after a write of v, a provisional policy that no source or
run confirms (`TODO.md`); T0 stops with a report if the timer is written
(11.3). A run is a pure function of the disk, the configuration and the
event log. In
interactive mode the host supplies monotonic time; a throttled tab produces
fewer ticks, not a burst.

### 11.2 Host interface

```c
struct lm_host {
    uint64_t (*time_us)(void *ctx);
    void     (*net_send)(void *ctx, const void *pkt, uint32_t len);
};

typedef struct lm_disk {               /* the read-only base image */
    int      (*read)(void *ctx, uint32_t block, uint32_t count, void *dst);
    void      *ctx;
    uint32_t   blocks;
} lm_disk_t;

typedef struct lm_boot_config {
    const lm_disk_t *base;
    uint32_t        *slots;            /* the overlay: one slot a block */
    uint32_t         slot_count;
    uint8_t        (*overlay)[LM_DISK_BLOCK_BYTES];
    uint32_t         capacity;         /* overlay blocks */
    uint64_t         write_generation; /* the saved overlay's */
    /* configured frames, time mode, event log */
} lm_boot_config_t;

int      lm_init(lm_t *vm, const lm_config_t *cfg, const lm_host_t *host);
bool     lm_boot(lm_t *vm, const lm_boot_config_t *cfg, lm_boot_info_t *info);
int      lm_load_state(lm_t *vm, lm_reader_t *r);
int      lm_save_state(lm_t *vm, lm_writer_t *w);
lm_run_t lm_run(lm_t *vm, uint32_t budget);
int      lm_post_event(lm_t *vm, const lm_event_t *ev);
```

The disk is a read-only base image under a write overlay
([device contract](docs/device-contract.md) 2.4 and 9). The host
supplies the base as an `lm_disk_t`, a synchronous read function over a
fixed number of blocks, and the overlay's memory: a slot table with one
entry per block of the disk and a buffer of `capacity` blocks. The host
allocates both (under Wasm, in the core's linear memory) and owns them;
they outlive the attachment, and the core never allocates, frees or
resizes them. While the disk is attached the core alone writes them
and trusts the slot values it wrote; the host only reads them between
slices. No core path writes the base. A transfer reads a block's
overlay copy when it has one and the base's block otherwise; a write
stores the block in the overlay, taking a free buffer block the first
time, marks it dirty and advances the disk's write generation. Attach
validates the label's geometry (consistent, at most
`LM_DISK_MAX_BLOCKS` blocks, inside the controller's address fields,
a base no larger than the label), and every transfer checks its block
numbers against it and its CCWs against the configured memory. A block
outside the disk, a base read that fails, and a write that finds the
overlay full stop the run with a report; the core never fabricates a
disk status. A host that sizes the overlay to the disk's block count
never sees it full.

The disk is synchronous. Nothing in the guest depends on a transfer
completing later than the instruction that starts it (E5): the
microcode waits for every transfer inside one routine and Lisp only
sees finished requests, so completion is part of the instruction, not
an event, and the disk wait-time meters read the virtual clock across
it. Because the core never waits on storage, no storage API needs to be
synchronous and none can stall an instruction.

What persists is the overlay, and only the overlay; original disk bytes
are never overwritten (section 11.5). Natively the base is a file and
the overlay lives in process memory, persisted only into a state
image's DISK section (section 10.3). In the browser the worker holds the
whole disk in memory (E11): the base it gives the core is the release
image with the saved overlay applied at startup, and the core's overlay
collects the session's writes, with the write generation starting at
the saved overlay's (`write_generation`), so a generation names one
disk state across sessions. Persistence is write-behind and happens outside the
core: between slices, when the guest is idle and when the page is
hidden, the host reads the dirty blocks from the overlay, writes their
extents to the origin private file system, clears the marks and then
records the write generation the saved overlay now holds. The core is never re-entered while it
runs, so the host never reads a block a transfer is writing. A crash
loses the writes since the last pass and can leave a mix of old and new
extents, which is what power loss does to a real disk. The saved overlay
is untrusted input like any disk: the host checks its header and extent
sizes before applying it, and the core bounds every block it reads.

The overlay is a directory of fixed-size extent files, one per extent that
differs from the base, not one sparse file: browsers charge a file's full
length against quota. Its header is two checksummed slots with a sequence
number, updated alternately, so an interrupted write leaves the older slot
valid. The directory name includes the overlay format version, and no code
path clears or reseeds an existing overlay; reset is a user action. One tab
owns an overlay at a time, held by a Web Lock; a second tab is told and
offered a non-persistent session. The page requests persistent storage and
reports the answer. Without the file system or the lock (private modes,
insecure contexts) the session is memory-only and the UI says so.

Storage code is written against a small directory-and-file interface. Tests
run it under Node against an in-memory implementation that can fail a
write, exhaust quota and roll back to the last flushed bytes to simulate a
crash.

The machine runs in one dedicated worker with unshared memory, so the page
needs no cross-origin isolation headers and can be served by any static
host. The worker contains no DOM or canvas code, which keeps the Node host
and the browser host the same program. After a slice it posts the changed
framebuffer rows, one bit per pixel, with at most one frame unacknowledged;
the page expands them and paints. The whole screen is under 100 KiB, so
copying is cheaper than any sharing scheme. Input arrives as messages and
is never coalesced, so a recorded session replays exactly.

The worker calls `lm_run` in slices bounded by both the instruction budget
and elapsed time, and yields to its event loop between slices through a
`MessageChannel`, which background tabs do not throttle. Operations whose
work for one instruction their operands bound, such as a disk transfer or
a block transfer, charge the budget in proportion, so a slice stays
bounded. The work of one instruction, and of each step of a boundary's
work, is bounded by construction: the access funnel counts the work
units each such unit makes (its words accessed and list steps) and
refuses the one past a fixed work budget, and it bounds the unit's
fills and pager operations by a host resource limit, so a unit whose work grows
with guest data (a list walk, a comparison, a continuation a sequence
break resumes) stops with a report instead of running on
([instruction contract 3.2](docs/instruction-contract.md)). The
core is never re-entered while it runs.

The page never stays blank: error handlers are installed before any module
loads, and every failure, in page or worker, ends in one function that
shows what happened. If run-time compilation is unavailable the page says
the machine is running T0.

### 11.3 Devices

| Device | Guest-facing contract | Host side |
|---|---|---|
| Disk | The disk primitive and its request block, status words and physical transfer addresses. Lisp touches controller registers only for a second controller (units 8-15), which is not modelled: a reference stops with a precise report (E5) | Block store |
| TV | Framebuffer memory at the start of the Xbus I/O window (virtual octal 177000000): 768 x 963 one-bit pixels, 24 words per line, the main screen the top 939 lines and the who-line the rest as the window system lays them out, in the original bit order; the control register, whose interrupt-request bit is the frame clock (provisional: the reference never raises it, E12) | Changed rows posted to the page; integer scaling with unsmoothed pixels; PBM dump natively |
| Keyboard | Space Cadet key codes stored, as the interrupt microcode stores them, in the buffer of the keyboard's wired Unibus channel; the IOB CSR Lisp writes once at boot. Lisp never reads the keyboard registers (E12) | Capture-phase DOM events, a configurable map, an on-screen palette for keys browsers reserve; every key the guest saw pressed is released on focus loss, and keys whose release macOS withholds while Command is down are released with it |
| Mouse | Position, speed and the buttons buffer in A-memory, updated on each frame-clock interrupt as the microcode tracks the mouse registers (provisional, E12); the button bits of mouse register 1, which Lisp reads directly when the buttons buffer is empty (E12) | Pointer events with capture |
| Clock | The frame-clock interrupt that drives sequence breaks (provisional, E12); the microsecond counter, which Lisp reads directly, low word then high, and the microcode reads too; the interval timer, which System 100 never writes in a boot and session, stops with a report if written. Time of day is not a device register: Lisp asks the network time server and, failing that, prompts the user at boot (E12) | Event queue, host clock |
| Chaosnet | Packet buffers and lists as the interrupt microcode maintains them, output started by `%CHAOS-WAKEUP` (provisional, E12); the CSR, which Lisp writes at boot (E12), and the host-number register Lisp reads (derived) | In-process switch |

Where Lisp reads device registers directly, the device is modelled at
register level; where the microcode buffers for it, the runtime maintains the
same guest-visible buffer; several devices are both. The device contract
([docs/device-contract.md](docs/device-contract.md)) gives each register,
the disk primitive and transfer, keyboard delivery, the tick, the
headless framebuffer dump and the Chaosnet interface (section 13: an
isolated interface whose only input is the event log). Register layouts,
interrupt assignments and geometry are profile data (`io.json`), and its
`e12` section records each device's path. E12 observed which registers Lisp
itself touches (the IOB and Chaosnet CSRs, mouse register 1, the microsecond
counter) and the source of the time of day.

The microcode's mouse tracking and Chaosnet receive-buffer paths are
provisional. The reference never delivers the frame interrupt, so mouse
tracking does not run there; it delivers the Chaosnet interrupt (E12), but
no watched run follows the receive-buffer path. Until each path is
observed, its registers and buffers are modelled as the sources describe
them, and the runtime raises the frame interrupt at 60 Hz only when
the control register's enable bit is set, as the reference does; no
System 100 code sets it, so the 60-cycle handler does not run
(`docs/device-contract.md` section 4).

The time of day reaches the guest through the network time service of
section 11.4. In interactive mode it answers the host's clock. In
deterministic mode it answers the configured start time plus the virtual
seconds elapsed, never the host clock, and with no start time configured
it does not answer; the boot prompt is the fallback the guest already
has. Differential runs against the reference do not compute the answer:
both engines receive the TIME answer the oracle's event log records, at
the instruction count it records. The reference delivers it at one of its
1024-instruction Chaosnet polls (the first after the request, inferred in
E12), an artefact of the oracle rather than of the machine, so the logged
answer is an input replayed like a key, not a response our engine times.

The beeper's operation, whose microcode reads the microsecond counter once
and then spins reading it until its duration d has passed (uc-hacks
`BEEP-WAIT`), advances virtual time by d + 1 microseconds for d >= 1 (2
for d = 0) and reads no host clock; it ends in deterministic mode and
stays in lockstep with the reference.

### 11.4 Files and network

The release band does not contain the local file system, and the release
loads it only through a Chaosnet file server (E11). The first release
therefore includes a virtual Chaosnet: an in-process switch connecting the
machine to a host-side peer that answers as the site's file server for the
MINI and FILE protocols the guest already speaks, and as its time server.
Through it the guest loads `LOCAL-FILE`, initializes the disk's `FILE`
partition once and keeps its files there, so they persist with the disk
overlay; a band saved with the file system loaded, in a free `LOD`
partition, avoids loading it at each cold boot. That the loaded file system
works in `FILE` is provisional until E11 part 3 creates one in the reference;
if it does not, files live only on the peer.

Getting files in and out, and building a world from sources, use the same
peer. It is a network endpoint, not Lisp semantics. It serves the release
tree read-only as the system host and otherwise only a directory the user
explicitly supplies. No packets leave the
process; a relay to real Chaosnet is out of scope. Without a
peer the interface is isolated: transmissions complete and are dropped, and the boot asks
for the date (`docs/device-contract.md` section 13).

### 11.5 Persistence

The disk overlay is the durable state: a session ends, the next one cold
boots the same disk, as on the real machine. Original disk bytes are never
overwritten; reset and export are explicit.

A host checkpoint (section 10.3) is an optional faster resume. It does not
copy the disk: it records the overlay's identifier and write generation,
and loading refuses on any mismatch and cold boots instead. It is written
as a new generation and becomes current by one atomic record update; the
machine keeps running if the save fails. Timeouts around a save count time
the worker was awake, because a frozen background tab otherwise expires
them. On mobile browsers, which discard hidden tabs, the page checkpoints
when it is hidden.

The page may ship a checkpoint of the release disk taken at an idle
Listener, produced by the headless engine at build time and tied to the
base image digest. It is used only for a disk with no overlay, the guest's
clock is set on resume, and a cold boot is always offered. It is a startup
shortcut and satisfies no gate.

## 12. Repository and build

```
include/lm/      public headers
src/core/        words, memory funnel, pager, allocator, traps, stack groups
src/isa/         decoder, interpreter, operations
src/prim/        primitives by contract group
src/jit/         FEF analysis, Wasm emitter, code tables
src/image/       disk label, band, boot, state image
src/dev/         disk, tv, keyboard, mouse, clock, chaos
src/host/        native host; wasm exports
profiles/100/    sources.lock, extractors, tables, evidence notes
reference/       usim fork pin, build and run scripts (the fork is a separate repository)
tools/           lm CLI, trace compare, fixture builder (Ruby and C)
tests/           unit, fixture, differential, fuzz, browser
web/             worker, storage, canvas, input, UI (TypeScript)
docs/            contracts, compatibility, per-feature designs
```

One Makefile builds the native binary, the sanitizer and fuzz variants and
the Wasm32 core (Clang, freestanding). Ruby 3.2+ runs extractors, generators
and test harnesses. Node runs the Wasm core headlessly, which is how T1 is
tested outside a browser. `wasm-tools` validates emitted modules. The build
checks that sources are ASCII, that generated files are up to date, that the
Wasm core imports exactly the declared host functions (a freestanding build
otherwise acquires silent compiler-runtime calls), and that two clean builds
are byte-identical. `docs/build.md` carries a table of which tests to run for
a change in each area.

CLI: `lm label`, `lm disasm`, `lm run`, `lm trace`, `lm compare`,
`lm state`, `lm fixture`, `lm compile`.

Per-feature design documents live in `docs/` and are listed here as they are
written: `docs/state-contract.md`, `docs/boot-contract.md`,
`docs/compatibility.md`, `docs/fixtures.md`, `docs/lockstep.md`,
[`docs/microcode-engine.md`](docs/microcode-engine.md) (T0 as a CADR
microinstruction emulator).

## 13. Verification

### 13.1 Lockstep differential

The adapter is part of the project's `usim` fork, which lives in its own
repository and is built at the commit `reference/usim.pin` names. At every macroinstruction boundary (E3) it folds
the PC, the stack pointer, the top of stack and the frame pointer into a
rolling digest, and logs every externally caused event with its instruction
count (E14). On request it writes a state image (section 10.3) with the stack
buffer flushed.

`lm run --replay` consumes the event log and computes the same digest.
`lm compare` runs T0 from a state image against the reference's trace,
checks digests at intervals and reports the bracket a divergence lies in.
The bracket is narrowed to the first differing instruction by comparing
again against the full records and intermediate state images the reference
writes for it (the reference cannot load an image, so each round is a new
reference run), and both machines' state is printed there. Full memory is
compared at checkpoint images. Fields excluded from comparison are listed
by name in the state contract with the reason; there is no tolerance-based
matching. [The lockstep design](docs/lockstep.md) defines the three
commands, the record and digest the engine computes, and the narrowing.

Agreement between T0 and T1 is tested separately and proves only that the
compiler preserves the interpreter.

### 13.2 Tests

- **Decoder:** exhaustive classification; disassembly against the guest's.
- **Words and objects:** every datatype and CDR code; forwarding chains;
  CDR-coded mutation; array types; number boundary values.
- **Calls:** nested open calls, every callee type, argument errors, multiple
  values, catch/throw/unwind, binding, stack-group switch with open calls.
- **Storage:** page boundaries, faults and eviction, wiring, physical access,
  allocation address agreement, transport with compiled code active.
- **Compiler:** T0/T1 equivalence on the FEF corpus and on generated
  instruction sequences, comparing state, memory and instruction count; a
  test fails if the form under test did not actually run as compiled code;
  lockstep runs with randomized thresholds and forced slot eviction; every
  fast path's guard failure; overwrite of a running FEF; flip during
  compiled execution; budget bounds; seeded emitter faults that the suite
  must catch.
- **Census:** every instruction word of every FEF in `LOD2` is classified
  against the catalog, giving a static, diffable list of forms and primitives
  the world contains and which of them are implemented.
- **System:** boot to Listener, evaluate, compile and load, Zmacs edit and
  save, error and resume, forced collections, `DISK-SAVE` and reboot.
- **Untrusted input:** fuzzed label, band, state image, FEF header and
  decoder under ASan and UBSan with finite limits.

Fixtures are small state images extracted from the reference with recorded
provenance: a window of the reference's run as an entry image, the boundary
records and an exit image, each restricted to the frames the window used
(`docs/fixtures.md`). Synthetic cases cover what the reference cannot reach.

### 13.3 Performance

Measured, on the same workloads and event logs: `usim`, native T0, Wasm T0,
Wasm T1. Reported: macroinstructions per second, time to Listener, compile
time and bytes, memory, input latency. The CADR executed on the order of a
million macroinstructions per second, so T0 alone is expected to exceed
original speed by a wide margin; that expectation is unmeasured. T1 lands
when it shows at least a 2x gain over Wasm T0 on two macrocode-bound
workloads. If it does not, the result is reported and T1 stays off by default.

## 14. Security

Disks, bands, state images, FEFs and emitted modules are untrusted. Every
decoder validates lengths, offsets, counts and termination before use, and
all emitted bytes are initialized. Guest addresses reach host memory only
through the funnel, which bounds every index. Compiled code shares linear
memory with the runtime, so the emitter masks frame indices and never emits a
store whose address is not derived from `xlate`; emitter bugs are the main
residual risk and are why emitted modules are validated and size-bounded.

The guest has no host capabilities: no URL, path, LAN or host file access.
The file peer serves only a user-chosen directory and rejects traversal. No
telemetry. Disk size, state-image size, slice budget, module size and total
compiled bytes are limited. The page needs a content security policy that
permits Wasm compilation; without it, and in contexts where an engine
disables run-time compilation, the machine runs T0.

The page is static files with content-hashed names and a manifest of
digests; a deploy keeps the previous deploy's files so open tabs keep
working. There is no service worker: a cached shell serves stale pages, and
the disk asset is already kept locally after its first fetch.

## 15. Licensing and distribution

Project-owned code is MIT. The System 100 release declares AGPLv3-or-later
for everything in it [2]; `muir-sys` and `muir-sim` are AGPLv3-or-later
[6,7]. Consequences:

- The runtime is built clean-room, in two roles. The specification role reads
  the release sources and writes the profile tables and the catalog's prose
  contracts: facts (names, numbers, layouts, behaviour) with citations, and
  no source text. The implementation role writes the runtime from the profile
  and the catalog alone and does not read the release sources, the microcode
  or oracle code. Profile tables and contracts are project-owned, MIT, and
  committed.
- The `usim` fork, adapter included, is under `usim`'s license in its own
  repository and is never linked with the runtime.
- Bands, disks and sources are data and are not committed. They are fetched
  by an explicit tool step against `profiles/100/sources.lock` (URL, digest,
  license, role).
- The public page ships the release disk as a separately fetched, digest-
  verified asset, with the AGPL notice and a link to the corresponding
  source archive from the same release. The MIT runtime and the AGPL world
  are distributed side by side as separate works. A user-supplied disk is
  also accepted.
- unkernel code is reused only file by file after verifying an MIT-compatible
  license.

## 16. Risks

| Risk | Response |
|---|---|
| The primitive surface is larger or more entangled than expected | Catalog and boot-trace frequency drive order; `UNIMPLEMENTED` reports keep gaps visible; gates are behavioural. |
| The guest depends on microcode addresses in more ways than section 5.4 covers | E7 found addresses in `SG-TRAP-MICRO-PC`, saved micro-stack blocks and the foothold's copy of the leader; the saved accumulators and the regular PDL were not examined. An address outside the closed set stops the machine where the runtime reads it as a token. |
| Boot depends on state the export misses | The first-instruction export is diffed against direct boot; lockstep finds the first divergence. |
| `usim` cannot be made deterministic or traced at a clean boundary | E3 and E14 have fallbacks; `muir-sim` is a second source. |
| Paging and collection need more microcode fidelity than planned | They are implemented against the real tables from the start, not approximated. |
| T1 gains too little, most likely because call-heavy code spends its time in the dispatcher round trip | It is gated on measurement, the product does not depend on it, and compiled-to-compiled activation is the identified next step. |
| Shipping the AGPL world beside the MIT runtime is done incorrectly | Separate assets, notices and corresponding source are a release checklist item (plan S7.5). |

## 17. Rejected alternatives

Recorded so they are not retried without a new reason. The browser-side
entries rest on measurements from the unkernel FreeBSD port [10].

| Alternative | Why not |
|---|---|
| Flat always-resident virtual memory with a synthesized page table | Needs an open-ended list of guest readers of paging state (section 8.2). |
| A cached-decode tier between T0 and T1 | Decoding a macroinstruction is a few shifts; a third tier is a third thing to keep equivalent. |
| Asynchronous Wasm compilation | The result arrives only at the next event-loop turn, and the job queue and stale-result checks it needs buy a few percent at best. |
| Compiling every FEF on first use | Compile cost exceeds the gain for code that runs a few times. |
| Growing the function table per module | A fixed block of stubs needs no growth path and makes stale slots harmless. |
| Asyncify or JSPI to suspend the core | The synchronous block store removes the need (section 11.2). |
| IndexedDB as the block store | Asynchronous and several times slower; migrating off it later is costly. |
| One sparse overlay file | Quota is charged by file length. |
| Synchronous file handles under the block store | Opening a handle is asynchronous, so a first write to a new extent could not complete inside an instruction; an in-memory disk with write-behind has no such case. |
| A raw memory dump as the checkpoint | Does not capture the C stack pointer, globals or table, and ties the file to one build. |
| Function imports for operations in generated modules | Indirect calls through fixed table indices keep every module's imports identical. |
| Budget and event checks at every branch | Measured elsewhere at a large share of module bytes; once per resume point bounds the slice equally. |
| Shared memory between page and worker | Requires cross-origin isolation headers that static hosts do not set; the framebuffer is small enough to post. |
| A canvas owned by the worker | Puts drawing on the machine's thread and makes the worker differ from the Node host. |
| A service worker for offline use | Serves stale pages after a deploy. |

## 18. References

1. Knight, Moon, Holloway, Steele, [CADR](https://tumbleweed.nu/r/lm-3/uv/cadr.html): processor, mapping, interrupts, disk and I/O.
2. LM-3, [System 100.0 release](https://tumbleweed.nu/system-100-0-release/) and its README: artifacts, microcode 323, license, known issues, site configuration.
3. LM-3, [Notes on the Lisp Machine](https://tumbleweed.nu/r/lm-3/uv/lmnotes.html): word layout, macrocode, boot notes; incomplete.
4. Stallman, Weinreb, Moon, [Lisp Machine Manual](https://tumbleweed.nu/r/lm-3/uv/chinual.html); the Sixth Edition (June 1984) pairs with System 100.
5. Knight, [Lisp Machine Macro-instruction Set](https://bitsavers.org/pdf/mit/cadr/Knight-LISP_Machine_Macro_Instruction_Set-1979.pdf) (1979): early; explanatory only.
6. [usim](https://tumbleweed.nu/r/usim/): the reference simulator, forked for this project (`docs/reference.md`); the release also ships a `usim-2023-03-24` package.
7. [muir-sys](https://github.com/metebalci/muir-sys/tree/cadr) and [muir-sim](https://github.com/metebalci/muir-sim): rebuild guide and a second CADR simulator.
8. Withington et al., [The Symbolics Virtual Lisp Machine](https://www.chai.uni-hamburg.de/~moeller/symbolics-info/literature/VLM.html): precedent for a macro-level implementation of a different ISA.
9. [WebAssembly JS API](https://webassembly.github.io/spec/js-api/) and the [origin private file system](https://developer.mozilla.org/en-US/docs/Web/API/File_System_API/Origin_private_file_system).
10. [unkernel](https://github.com/pithings/unkernel): architectural precedent.
