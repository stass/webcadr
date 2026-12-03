# Machine state contract

Describes the retired macroinstruction runtime; design.md references are to design.md at 52fa4de.

This contract fixes what the machine state is at a macroinstruction
boundary (`docs/reference.md`, Trace adapter, Boundary; E3): which
microcode registers carry state from one macroinstruction to the next,
where each lives in the runtime, how the program counter and the stacks
are expressed, which fields a comparison leaves out, the `lm_state_t`
field list (design 5.1) and the MACH section of state image version 2
(design 10.3).

All addresses and register numbers are octal. Symbol addresses are from
`sys/ubin/ucadr.sym` (`9071decf16fa8f11`); `uc-parameters` means
`sys/ucadr/uc-parameters.lisp` of the System 100 release, cited by line.
The two oracle exports the contract was checked against are the S0.7
images exported by the pinned fork (`profiles/100/evidence/S0.7.md`, Fork
`f8a4875`): `s07v2-first` (boundary 1) and `s07v2-listener` (boundary
250000000).

## 1. Register classification

Every register of the microcode that can hold a value across a boundary
belongs to exactly one set, except the bus interface status, which
stays unclassified (section 1.3). For M-memory and A-memory
the profile table `profiles/100/state.json` is authoritative: it gives
every word's address, microcode names, set, `lm_state_t` field or device
model and comparison exclusion (section 5), and
`include/lm/state_layout.h` is generated from it. Sections 1.1 and 1.2
give the rationale for each row; the table's extractor holds the
classification and refuses one that leaves a word out.

* **Lisp-visible.** The guest names it, through a forwarded value cell, a
  meter index or an array displaced into A-memory. It lives in guest
  memory at its A-memory window address (design 4.4) and is compared
  there. The runtime reads and writes that word; `lm_state_t` holds no
  copy.
* **Hidden.** The guest does not name it, but a later macroinstruction or
  event depends on its value. It is a field of `lm_state_t`, or of a
  device model's record for device driver state, and is compared as a
  field. A stack-group switch saves the processor fields the historical
  leader has slots for (`sg.json` `saved_state`). What a word
  describes decides where it lives, not which code reads it: the state
  of one device (the Chaosnet interface, the mouse, the display's
  selected sheet; section 1.2) belongs to that device's model of design
  11, and the operations that use it, drawing primitives and the tick's
  mouse tracking included, reach it through that model; processor,
  allocator, pager and sequence-break timing state is `lm_state_t`.
* **Derived.** The runtime does not hold it, but computes it when needed
  from state it does hold (`lm_state_t` fields, guest memory, the boot's
  constants), as the loader derives `A-LOCALP` from `ap` and the frame's
  entry state. A comparison leaves it out (X5): what it is derived from
  is compared.
* **Not modelled.** Either scratch that no path reads at a boundary
  before writing it, a constant of the microcode or of the boot, or the
  state of hardware the runtime does not have (the PDL buffer, the
  virtual-memory map, the
  micro-stack, the instruction prefetch). Each entry says why its value
  cannot reach the guest, or which comparison exclusion (section 5)
  covers the trace it leaves.

A-memory locations 0-37 shadow M-memory: a write to an M location writes
both, and the M location is primary (uc-parameters 561-566). The S0.7
export refuses a boundary at which they differ, and neither export met
one. The M registers are
classified once, under their M names.

### 1.1 M-memory

| M | Register | Set | Where, and why |
|---|---|---|---|
| 0 | `M-GARBAGE` | not modelled | Write sink for function destinations (uc-parameters 375) |
| 1 | `M-PGF-TEM` | not modelled | Page-fault handler temporary (uc-parameters 378) |
| 2, 3 | `M-ZERO`, `M-MINUS-ONE` | not modelled | Microcode constants 0 and -1 (uc-parameters 380-381) |
| 4-11, 13-20 | `M-ZR`, `M-A` to `M-E`, `M-R`, `M-Q`, `M-I`, `M-J`, `M-S`, `M-K` | not modelled, provisional | Working registers of each operation; a stack-group switch saves them (`SG-AC-*`) because a switch can happen inside an operation. Dead at a boundary is provisional until the lockstep differential (design 13.1) runs the instruction classes of S2.3-S2.8 with the runtime not modelling them; a divergence traced to one makes it a hidden field (open decision D1). Their leader slots are section 5's exclusion X4 |
| 12 | `M-T` | hidden: `t` | The last value: the conditional branches test it (`QBRNL`, `QBRNNL`, `QBRAT`, `QBRNAT`, `QBRNLP`, `QBRNNP`, `sys/ucadr/uc-macrocode.lisp` 567-594), so it carries from the previous instruction. Saved as `SG-AC-T` |
| 21 | `M-AP` | hidden: `ap` | Current frame, a PDL-buffer index (uc-parameters 409-413); `lm_state_t` holds the virtual address. Saved as `SG-AP` |
| 22-25 | `M-1` to `M-4` | not modelled, provisional | As `M-A`. `M-1` and `M-2` are saved as `SG-AC-1`, `SG-AC-2` and the tag word; `M-4` carries `SG-PDL-PHASE` during the save (`sg.json` `saved_state`) |
| 26 | `M-FLAGS` | Lisp-visible: `%MODE-FLAGS` (A 26) | `ucode.json` `m_memory_variables`; fields `frame.json` `m_flags_fields`. Bit 0 (`M-QBBFL`) is the current frame's binding-block-open bit, saved into its exit state on a call. Bit 13 (`M-PGF-WRITE`) is exclusion X1 |
| 27 | `M-PDL-BUFFER-ACTIVE-QS` | not modelled | PDL-buffer dump and refill bookkeeping (uc-parameters 502) |
| 30 | `M-ERROR-SUBSTATUS` | not modelled, provisional | Function-entry error bits, set and consumed within an activation (uc-parameters 505-515) |
| 31 | `M-INST-BUFFER` | not modelled | The instruction word being dispatched, read at `QMLP` (`uc-macrocode.lisp` 10). The runtime fetches each halfword from memory at `pc`; the CADR runs a word's second halfword from the word it already fetched, so a store into that word by its own first instruction would run the old halfword there and the new one in the runtime. No evidence shows whether System 100 code does that. The runtime stops with a report when an instruction in a word's first halfword stores into that word by any path; every guest store passes the access funnel (design 4.3), which makes the check; an adapter watch for such stores over a boot and Listener session shows whether the stop can fire |
| 32 | `M-LAST-MICRO-ENTRY` | not modelled, provisional | Address of the last microcode entry jumped to (uc-parameters 541). Default not modelled; the lockstep (D1) shows a read of it as a divergence and makes it a field |
| 33 | `M-TEM` | not modelled | "Clobbered by page faults", used over a few instructions (uc-parameters 543) |
| 34 | `M-SB-SOURCE-ENABLE` | Lisp-visible: `%SEQUENCE-BREAK-SOURCE-ENABLE` | `ucode.json` `m_memory_variables` |
| 35 | `M-METER-ENABLES` | Lisp-visible: `%METER-MICRO-ENABLES` | `ucode.json` `m_memory_variables` |
| 36, 37 | M constants | not modelled | `M-CONSTANT-LIST` in the symbol file header (30 and 40) |

### 1.2 A-memory

A-memory variables run from 40 to 566 (`A-MEM-LOC 567` in the symbol file
header); 567-1175 is the A-constant pool (`A-CONSTANT-BASE`,
`A-CONSTANT-LOC`), 1600-1737 holds the mouse arrays, and the rest is
unused (zero in both S0.7 exports).

| A | Variables | Set | Where, and why |
|---|---|---|---|
| 40-141 | The 66 forwarded variables, `A-VERSION` to `A-AR-1-ARRAY-POINTER-2`, among them `A-QCSTKG`, `A-SG-STATE`, `A-TRAP-MICRO-PC`, `A-QLARYH`, `A-QLARYL`, `A-SELF`, `A-LEXICAL-ENVIRONMENT` | Lisp-visible | `ucode.json` `a_memory_variables`. The current stack group is `A-QCSTKG` here, so it is not an `lm_state_t` field. The instruction-dispatch mode (main, debug, single step) is the `%%SG-ST-INST-DISP` field of `A-SG-STATE` |
| 142-145 | `A-V-NIL`, `A-V-TRUE`, `A-FLOATING-ZERO`, `A-END-Q-POINTERS` | not modelled | Constants of the booted world (uc-parameters 788 on); the boot contract supplies them |
| 146-214 | 39 meters, `A-FIRST-LEVEL-MAP-RELOADS` to `A-TIMESTAMPED-OUTPUT-COUNT-2` | Lisp-visible | `ucode.json` `meters`. Six count hardware the runtime lacks: exclusion X2 |
| 215-217 | `A-TEM1`-`3` | not modelled (Lisp-named) | The counter-block list names them `%COUNT-ILLOP-DEBUG`, `%COUNT-MICRO-FAULTS` and `%INITIAL-WATCHDOG` (`sys/cold/qcom.lisp` 1096-1101, `ucode.json` `meters`), but the microcode uses them as temporaries clobbered by page faults and interrupts (uc-parameters 863). The runtime keeps them as guest words it never writes; exclusion X2 |
| 220-256 | `A-TRANS-TEM`, `A-TRANS-MD`, `A-TRANS-VMA`, `A-GC-TEM`, `A-INTR-*`, `A-PGF-*`, `A-PDLB-TEM`, `A-FARY-TEM`, `A-CONS-TEM`, `A-CONS-NEW-*`, `A-TRANS-SAVE-*` | not modelled | Temporaries and register saves of the transporter, interrupt, page-fault, PDL-buffer and cons routines (uc-parameters 863-900), each written on the routine's entry. `A-INTR-LOCAL-UNIBUS-MODE` (880) is a constant of the configuration |
| 257, 260 | `A-CHAOS-TRANSMIT-RETRY-COUNT`, `A-CHAOS-TRANSMIT-ABORTED` | hidden: Chaosnet device record | Transmit state that outlives an instruction (uc-parameters 903) |
| 261 | `A-LCTYP` | not modelled | Call type during one `QLENTR` (uc-parameters 906) |
| 262-267 | `A-SCAV-PTR`, `-COUNT`, `-SKIP`, `-REGION`, `-REGION-ORIGIN`, `-PDL-BASE` | hidden: `scav` | The scavenger's position between allocations (uc-parameters 910-915). Zero in both exports: the collector is off (E8) |
| 270-272 | `A-SCAV-SAVE-A`, `-B`, `-T` | not modelled | Register saves inside the scavenger (uc-parameters 916-918) |
| 273-277 | `A-SCONS-CACHE-AREA`, `-REGION`, `-FREE-POINTER`, `-FREE-LIMIT`, `-REGION-ORIGIN` | hidden: `scons_cache` | The structure cons cache (uc-parameters 920-949): a hit allocates in the cached region without searching the area's region list, so which region an object lands in depends on it (`sys/ucadr/uc-storage-allocation.lisp` 203-210). Cleared by the boot and by region operations (same file 506-530, 1559) |
| 300-304 | `A-LCONS-CACHE-*` | hidden: `lcons_cache` | The list cons cache, as above (same file 245-252) |
| 305, 306 | `A-PHT-INDEX-MASK`, `A-PHT-INDEX-LIMIT` | derived | From the page hash table's size at boot (uc-parameters 952-953); addresses from `layout.json` `page_hash_table` `registers` |
| 307, 310 | `A-FINDCORE-SCAN-POINTER`, `A-AGING-SCAN-POINTER` | hidden: `findcore_scan`, `aging_scan` | Next frame the replacement and aging scans look at (uc-parameters 954-955): they decide which frame a page lands in |
| 311, 312 | `A-V-PHYSICAL-PAGE-DATA-END`, `A-PAGE-IN-PHT1` | not modelled | A boot constant, and an argument passed within page-in (uc-parameters 956-958) |
| 313-354 | `A-DISK-*` | not modelled, provisional | The disk driver's registers base and geometry (boot constants) and the state of one transfer: command, addresses, retries, swap-in and swap-out arguments, saved page-fault registers (uc-parameters 960-1015). Dead at a boundary while `A-DISK-BUSY` is zero, as in both exports; the runtime completes every transfer within the operation that starts it. Default not modelled; the lockstep over a paging workload shows a boundary with `A-DISK-BUSY` nonzero as a divergence, which makes the transfer words fields. `A-DISK-IDLE-TIME` (331) is not modelled either: the 60 Hz handler counts it up while the disk is idle and transfers reset it (`sys/ucadr/uc-interrupt.lisp` 318-319, `sys/ucadr/uc-disk.lisp` 10, 358), but nothing reads it and Lisp does not name it |
| 355-362 | `A-TV-SCREEN-BUFFER-ADDRESS`, `-BUFFER-END-ADDRESS`, `-LOCATIONS-PER-LINE`, `-BUFFER-BIT-OFFSET`, `-BUFFER-PIXEL-SIZE-MROT`, `A-TV-SCREEN-WIDTH` | hidden: display device record | Parameters of the selected sheet (uc-parameters 1021-1028), a cache that outlives the operation that fills it. Its key is the Lisp-visible `A-TV-CURRENT-SHEET` (A 102, `%CURRENT-SHEET`): `SELECT-SHEET` returns without loading when the sheet asked for equals the key (`sys/ucadr/uc-tv.lisp` 63-123). The key is set to NIL by the boot (`sys/ucadr/uc-cold-disk.lisp` 661), by `%GC-FLIP` (`uc-storage-allocation.lisp` 1558) and by Lisp when a sheet's array changes (`sys/window/tvdefs.lisp` 609, `sys/window/mouse.lisp` 321, 324). `%SET-MOUSE-SCREEN` exchanges all six and the key with `A-MOUSE-SCREEN-*` and `A-MOUSE-SCREEN`, selects the sheet, and exchanges them back, so its net effect is to load the mouse words (`sys/ucadr/uc-track-mouse.lisp` 5-30); they are kept with the mouse words. Filled at the Listener, zero at boundary 1 |
| 363 | `A-TV-CLOCK-COUNTER` | hidden: `tv_clock_counter` | Countdown of 60 Hz ticks to the next clock sequence break (`uc-interrupt.lisp` 321-327) |
| 364 | `A-TV-REGS-BASE` | not modelled | Configuration constant |
| 365 | `A-LAST-USEC-TIME` | not modelled, provisional | The last microsecond clock value read by `READ-USEC-TIME` (`sys/ucadr/uc-cadr.lisp` 240-250), whose only callers are the timestamped Unibus input and output paths, which read it right after the call (`uc-interrupt.lisp` 134-135, 208-209). Swaps read the clock through `READ-MICROSECOND-CLOCK` into `M-2` instead (`sys/ucadr/uc-disk.lisp` 18-25), so zero in both exports is expected. Default not modelled; the lockstep over a timestamped input confirms it |
| 366-427 | `A-V-*` area origins, `A-V-MISC-BASE` | not modelled | Constants of the booted world (uc-parameters 1043 on); the boot contract supplies them |
| 430 | `A-IPMARK` | hidden: `ipmark` | The last open call block, equal to `M-AP` when none is open; a PDL-buffer index (uc-parameters 1094-1095). Saved as `SG-IPMARK` |
| 431, 432 | `A-PDL-BUFFER-VIRTUAL-ADDRESS`, `A-PDL-BUFFER-HEAD` | not modelled | The PDL buffer's mapping (uc-parameters 1096-1103); section 4 |
| 433 | `A-LOCALP` | derived | The current frame's local block, `M-AP` plus the entry state's local-block offset, set on entry (`sys/ucadr/uc-call-return.lisp` 2173, 2240, and by the slow entry, which marks it unlocated at 2400 and sets it in `QLLOCB`, 2505), on return (795) and on resuming a stack group into a FEF frame (`QLLENT`, 702); local references read it directly (`uc-macrocode.lisp` 239, 328). At boundary 1 it is the microload's 0 while `M-AP` is 3: the boot enters the initial function without setting it. Decision D7 |
| 434, 435 | `A-SINF-PAD`, `A-SINF-PDL-BASE` | not modelled | Return values of one structure-info call (uc-parameters 1108-1109) |
| 436 | `A-LAST-STACK-GROUP` | not modelled, provisional | Written on every switch, read only by the stack-group meter event (`sys/ucadr/uc-meter.lisp` 197); see section 7, decision D3 |
| 437 | `A-CATCH-TAG`, `A-ARGS-LEFT`, `A-SG-TEM2` | not modelled | Temporaries of throw, argument and switch routines (uc-parameters 1119-1121): every throw writes `A-CATCH-TAG` before reading it, and a stack-group entry writes `A-SG-TEM2` before reading it (`uc-stack-groups.lisp` 434-437) |
| 440, 441 | `A-SG-TEM`, `A-CATCH-COUNT`, `A-COPY-BAND-TEM`; `A-CATCH-ACTION`, `A-SG-TEM1`, `A-COPY-BAND-TEM1` | hidden: `catch_count`, `catch_action` | The throw's count and action, sharing their words with the stack-group switch's transmitted value and argument list (uc-parameters 1122-1128). Each outlives the instruction that wrote it: a throw to a tag that is not found reads both without setting them into the trap's `SG-AC-B` and `SG-AC-C`, which the error handler puts in its condition object (`uc-call-return.lisp` 1304-1305, 1388-1391; `sys/eh/ehf.lisp` 3019-3023), and a sequence break, a trap and an exhaustion copy A 441 into the Lisp-visible A 52 without setting it (`uc-stack-groups.lisp` 439; `docs/stack-group-contract.md` SG4) |
| 442-446 | `A-PAGE-TRACE-*` | not modelled | Page-fault tracing, off while `A-PAGE-TRACE-PTR` is 0 (uc-parameters 1132); it records micro-PCs of faults the runtime does not take. See D3 |
| 447-452 | `A-METER-LENGTH`, `-EVENT`, `-LOCK`, `-START-TIME` | not modelled | Microcode metering, off in both exports. See D3 |
| 453-455 | `A-PDL-BUFFER-HIGH-WARNING`, `A-PDL-FINAL-VMA`, `A-PDL-LOOP-COUNT` | not modelled | PDL buffer (uc-parameters 1145-1152) |
| 456 | `A-QLBNDP` | hidden: `sb` | The special PDL pointer, the virtual address of the highest valid word, an untyped number (uc-parameters 1155-1156). Saved as `SG-SPECIAL-PDL-POINTER` |
| 457-463 | `A-QLBNDO`, `A-QLBNDH`, `A-QLBNDRH`, `A-QLPDLO`, `A-QLPDLH` | derived, provisional | PDL limits of the current stack group, loaded from it on entry (`sg.json` `saved_block`, `SG-LOAD-STATIC-STATE`). The trap and sequence-break paths raise `A-QLBNDH` to `A-QLBNDRH` (`uc-interrupt.lisp` 21, `uc-page-fault.lisp` 113); derived is provisional until the lockstep covers a trap, and a boundary at which the limit differs from the stack group's makes it a field |
| 464-471 | `A-AR-1-ARRAY-ADDRESS-1`, `-HEADER-1`, `-LENGTH-1` and `-2` | derived | Decoded copies of the arrays named by the Lisp-visible `A-AR-1-ARRAY-POINTER-1` and `-2` (uc-parameters 1164-1172) |
| 472-532 | `A-ALUF`, `A-BITBLT-*`, `A-TRI-*`, `A-DRAW-LINE-*`, `A-BOOLE-CARRY-*`, `A-BIDIV-*`, `A-TRANS-COPY-FWD-DTP` | not modelled | Temporaries of one drawing, arithmetic or transport operation (uc-parameters 1175-1217) |
| 533-536 | `A-MAIN-DISPATCH`, `A-DEBUG-DISPATCH`, `A-SINGLE-STEP-DISPATCH`, `A-SINGLE-STEP-TRAP` | not modelled | Micro-stack return addresses, microcode constants (uc-parameters 1220) |
| 537 | `A-TRAP-AP-LEVEL` | hidden: `trap_ap_level` | The frame level at which the debug dispatch loop stops (`uc-macrocode.lisp` 31-35). Saved as `SG-TRAP-AP-LEVEL` |
| 540, 541 | `A-SECOND-LEVEL-MAP-REUSE-POINTER`, `-INIT` | not modelled | Hardware map (uc-parameters 1229-1231) |
| 542-566 | `A-MOUSE-INTERNAL-*`, `A-MOUSE-PREVIOUS-INTERNAL-*`, `A-MOUSE-*-FRACTION`, `A-MOUSE-CURSOR-X`, `-Y`, `A-MOUSE-LAST-H1`, `-H2`, `A-MOUSE-SCREEN*` | hidden: mouse device record | The microcode's mouse tracking between ticks (uc-parameters 1242-1262); `A-MOUSE-SCREEN*` is the sheet the cursor is drawn on, exchanged with the display words 355-362. `A-MOUSE-HARDWARE-ADDRESS` (554) is a constant; `A-MOUSE-SAVE-*` (564-566) are temporaries, not modelled |
| 567-1175 | A-constant pool | not modelled | Loaded with the microcode |
| 1600-1737 | Mouse cursor pattern, buttons buffer, X and Y scale arrays | Lisp-visible | Arrays at fixed A-memory addresses (uc-parameters 1265-1268) that `sys/window/mouse.lisp` displaces into |

The A-memory window serves the Lisp-visible words and the Lisp-named
temporaries 215-217, which the runtime keeps as guest words it never
writes (`lm_state_window_a`). A guest access to a window word outside
that set has no defined value in the runtime and stops with a report.
That the System 100 world makes none is provisional: an adapter watch on
window accesses outside the set over a boot and Listener session
confirms it.

The window set's words live in one place, the machine's A-memory: the
1024-word array `a_memory` of `lm_t`, indexed by A-memory address, the M
words 0-37 at their own indexes. Every guest access to them goes through
the funnel to the A-memory window's device (`include/lm/a_memory.h`),
which is installed in the A-memory window's slot and the M-memory's slot
(design 4.3), gives a read the stored word, stores a write's exact word,
and refuses any other word of the window and a write of any other word
to `%LOWEST-DIRECT-VIRTUAL-ADDRESS` (A 210, design 4.3). Its reads change
nothing, and its installer declares so, which lets a typed write read a
forwarded variable's word through it (design 4.5). The array also
holds the device-model words of section 1.2, as loaded; its other words
are zero, their state held elsewhere (`lm_state_t`, the loader's facts)
or not at all. The loader fills the array from a state image's AMEM, and
a comparison reads the compared words there.

### 1.3 Hardware registers

| Register | Set | Where, and why |
|---|---|---|
| `LOCATION-COUNTER` (LC) | hidden: `fef`, `pc` | Section 2. Bits 26-29 mirror the interrupt control flags |
| Interrupt control bit 26, the sequence-break request | hidden: `sb_request` | Set by the 60 Hz handler and the Chaosnet and Unibus paths (`uc-interrupt.lisp` 146, 326, `sys/ucadr/uc-chaos.lisp` 80) and by `SB-REINSTATE` (`uc-call-return.lisp` 2758); taken at the next memory cycle that tests it, which may be inside an operation (`sys/ucadr/uc-page-fault.lisp` 101-110). Clear in both exports. Where the runtime takes it is open decision D8 |
| Interrupt control bit 27, interrupts enabled | not modelled | Set by the reset (`sys/ucadr/uc-cold-disk.lisp` 12-13) and written by nothing else; an oracle export refuses a value other than 1 |
| Interrupt control bit 28, bus reset; bit 31, need fetch | not modelled | A reset pulse, and the instruction prefetch |
| Interrupt control bit 29, byte mode | not modelled | Cleared by the reset (halfword mode) and written by nothing else; an export refuses a value other than 0 |
| `PDL-BUFFER-POINTER` | hidden: `sp` | The top of the regular PDL, converted to a virtual address (section 3) |
| `PDL-BUFFER-INDEX`, the PDL buffer | not modelled | Section 4 |
| VMA, MD | not modelled, provisional | At a boundary they hold the instruction fetch; a stack-group switch saves VMA as `SG-SAVED-VMA` (exclusion X4). Open decision D1 |
| Micro-stack | not modelled | Its base entry is rebuilt from the dispatch mode; entries above it at a switch become saved blocks on the special PDL, written as continuation tokens (design 5.4) |
| Bus interface status | unclassified: MACH `bus_status` | Device state of the bus interface (interrupt pending and vector). MACH carries the raw word; the device record (section 6.3) does not hold it, and which of its bits belong to a device model is open (`TODO.md`, usim fork) |
| Map, OA registers, Q, the shifter | not modelled | Hardware the runtime does not have, or dead between microinstructions |

## 2. Program counter

`lm_state_t` holds the PC as **`fef` and `pc`**: `fef` is the word naming
the function whose code runs, `pc` the halfword index of the instruction
about to be dispatched, counted from the FEF's first word. This is the
form a frame's exit state saves (`frame.json` `state_fields`, the saved
PC in halfwords from the FEF) and the form instruction fetch checks
(design 4.5, code fetch).

The **byte address** is derived: `4 * pointer(fef) + 2 * pc`, which is
`LOCATION-COUNTER` minus 2 on the CADR. The trace digest uses the byte
address (`docs/reference.md`, State and digest), so an engine computes
it from the two fields. In both S0.7 exports the derivation holds: at
boundary 1, `fef` points at 2327735 and the byte address 11537654 is
word 2327753, halfword index 34; at the Listener, 12421606 and the byte
address 52107110 is word 12421622, halfword index 30.

`fef` is set from the word at `ap` (`%LP-FEF`, `frame.json`
`call_block`) whenever a frame becomes current: on a call, on a return,
and on a stack-group resume, where `QLLENT` rebuilds LC from that word
and the frame's saved exit PC (`sys/ucadr/uc-call-return.lisp` 683-702).
`fef` is that whole word, CDR code included. LC takes only its pointer,
so the CDR code never changes what runs, but the oracle export holds the
whole word at `M-AP`: in the first S0.7 export `fef` is `34002327735`,
CDR code 3 (`CDR-NEXT`), and in the Listener export `4012421606`, CDR
code 0. The CDR code is whatever the slot holds when the frame becomes
current, as the call and activation left it
(`docs/instruction-contract.md` 14.2, `docs/callee-contract.md` section
2 step 2 for a symbol's function cell); the runtime copies the word and
never sets the code itself. Between those points a store into the
frame's `%LP-FEF` slot does not change the running code on the CADR,
which keeps running where LC points, and the runtime does the same; so
`fef` is a field rather than derived from `ap`, and the two can differ.
The oracle export takes `fef` from the word at `M-AP` and refuses a
boundary at which the byte address is not inside that FEF, so an export
never holds such a difference.

## 3. Frames and the special PDL

The regular PDL grows upward. `sp` is the virtual address of its top
valid word (the word `PDL-BUFFER-POINTER` addresses). `ap` is the
virtual address of the current frame's `%LP-FEF` word, from which
`frame.json` indexes the call block (-3 to 0) and the arguments (from
1). `ipmark` is the virtual address of the `%LP-FEF` word of the newest
open call block, `ap` when none is open, so `ap <= ipmark <= sp`; the
call-state deltas chain the older open blocks (`frame.json`
`state_fields`). Both exports agree: at boundary 1 `ap`, `ipmark` and
`sp` are the same word, and so are they at the Listener
(2651106). The local block is derived from `ap` and the entry
state word, not held.

The special PDL also grows upward; `sb` is the virtual address of its
highest valid word.

**The limits are exclusive.** `A-QLPDLH`, `A-QLBNDH` and `A-QLBNDRH`
are each the first address past the words they allow; `A-QLPDLO` and
`A-QLBNDO` are the first words of the arrays. `SG-LOAD-STATIC-STATE`
sets `A-QLPDLH` := origin + min(limit, length) and `A-QLBNDRH` :=
origin + length, one past the array's last word (`uc-stack-groups.lisp`
183-203); the stack-closure test counts an address on the stack when it
is below `A-QLPDLH` (`uc-stack-closure.lisp` 26-28); and the binding
and micro-stack checks pass only when `sb` + n - `A-QLBNDH` is negative
(`uc-call-return.lisp` 131-133, 559-561). So `A-QLPDLO` <= `sp` <
`A-QLPDLH`, `A-QLBNDO` - 1 <= `sb` < `A-QLBNDRH`, and a push whose
address `sp + 1` is not below `A-QLPDLH` is the overflow of D6. The
`lm_t` bounds `pdl_limit`, `special_pdl_limit` and `special_pdl_end`
hold `A-QLPDLH`, `A-QLBNDH` and `A-QLBNDRH` with this meaning, and every contract that bounds a PDL
uses it. Its records are `frame.json` `special_pdl_records`
(bindings and saved micro-stack blocks); a stack group's PDL arrays,
limits and saved levels are `sg.json` `regular_pdl_structure`,
`special_pdl_structure` and `saved_state`, the levels saved as fixnum
indexes from the array bases.

What the tables lack, and this contract supplies: the open-block chain's
head (`ipmark`, `sg.json` names only its leader slot); the direction of
growth, the inclusive meaning of `sp` and `sb` and the exclusive
meaning of the limits; that the local block
pointer is derived; and that the current stack group and the dispatch
mode are guest words (section 1.2), not processor state.

## 4. The PDL buffer

The runtime has no PDL buffer: the whole regular PDL is guest memory,
and an oracle export flushes the buffer's live words into the frames
before writing them (design 10.3).

Pages of the regular PDL carry map status `%PHT-MAP-STATUS-PDL-BUFFER`
(5, `sys/cold/qcom.lisp` 830) in their page hash table entries. That
status is not a mark of what the buffer holds now: the linear PDL area's
region bits carry it, and the page takes it from them like any other map
status, so references to such a page trap to the PDL-buffer fault
handler, which performs the cycle (`uc-page-fault.lisp` 226-236). The
runtime keeps the status in the table as the microcode does; the entry
compares equal word for word. For the runtime the status means
read/write. Since modification is not tracked for such pages, the pager
writes them to disk on every swap-out, as the microcode does (same
lines). That every status-5 entry of an export
belongs to a region whose region bits hold status 5 is provisional
until a check over both S0.7 exports confirms it; until then a
mismatching entry is a reported divergence, not an exclusion.

The other page hash table words the microcode updates follow the same
rule: the runtime makes each update at the access at which the CADR
makes it, so the words compare bit for bit. The CADR makes them on a map
fault, and sets up the map so that the access an update belongs to
faults. The general rule is the dispatch on the entry's swap status
(`D-PGF-PHT`, `uc-page-fault.lisp` 422-430): a page in status flushable
(2), prepaged (3) or age trap (4) returns to normal (1) at its first
access, keeping every other bit of the entry, `%%PHT1-AGE` included
(`PGF-PRE`, `PGF-FL`, `PGF-AG`, 629-637); a prepaged page's first access
also counts the meter `A-DISK-PREPAGE-USED-COUNT` (A 202). The ager
and the replacement scan count `A-PAGE-AGE-COUNT` (A 157),
`A-PAGE-FLUSH-COUNT` (A 160) and `A-COUNT-FINDCORE-STEPS` (A 173) per
step (1208, 1226, 764). These meters are compared like every meter, so
the runtime's pager steps exactly as the microcode does. A write to a page whose map status is
`%PHT-MAP-STATUS-READ-WRITE-FIRST` (3) sets map status 4 and
`%%PHT1-MODIFIED-BIT` (`PGF-RWF`, 605-623), and a forced write to a
read-only page sets `%%PHT1-MODIFIED-BIT` (`FORCE-WR-RDONLY`, 580-603).
The ager, which runs while a swap waits for the disk
(`sys/ucadr/uc-disk.lisp` 19-20) and when the replacement scan finds no
frame (`FINDCORE3`), turns a normal page into age trap with age 0,
raises the age of a page already in age trap, and makes a page aged
enough flushable (`AGER2` to `AGER4`, 1207-1230). Status values are
`sys/cold/qcom.lisp` 804-830. A fault the CADR takes only because its
map lost an entry (a map reload, swap status normal or wired) changes no
page hash table word. That equivalence is provisional until
the lockstep compares the table across a paging workload; a field it
shows to depend on map history is added to section 5 by name, and until
then a difference is a reported divergence.

## 5. Excluded from comparison

A comparison (design 13.1) compares guest memory, the Lisp-visible
words and every `lm_state_t` field bit for bit, except:

| | Excluded | Reason |
|---|---|---|
| X1 | Bit 13 of `%MODE-FLAGS` (`M-PGF-WRITE`) | Set by write and cleared by read map faults and never otherwise (`uc-page-fault.lisp` 133, 162); it records the CADR's last hardware map fault, which the runtime does not take |
| X2 | Meters `A-FIRST-LEVEL-MAP-RELOADS` (146), `A-SECOND-LEVEL-MAP-RELOADS` (147), `A-META-BITS-MAP-RELOADS` (163), `A-PDL-BUFFER-READ-FAULTS` (150), `A-PDL-BUFFER-WRITE-FAULTS` (151), `A-PDL-BUFFER-MEMORY-FAULTS` (152); `%COUNT-ILLOP-DEBUG`, `%COUNT-MICRO-FAULTS`, `%INITIAL-WATCHDOG` (215-217) | The first six count the hardware map and the PDL buffer, which the runtime does not have, and stay as loaded (design 4.4); the last three are microcode temporaries (section 1.2) |
| X3 | System-communication words 440-477 | The reverse level-1 map, which the runtime does not maintain (design 4.4; `sys/cold/qcom.lisp` 128). The disk command lists at 700-777 (same file 131, 141-147) are not excluded: the pager writes its swap-out list from 700 and its swap-in list from 740 as the microcode does (`docs/pager-contract.md` sections 5, 7, 11), and the rest of the range keeps what the band brought, so every word is compared (pager contract 14.1). At boundary 1 word 740 holds the seventh page-in's command (`docs/boot-contract.md` section 8) |
| X4 | Stack-group leader words `SG-AC-K`, `SG-AC-S`, `SG-AC-J`, `SG-AC-I`, `SG-AC-Q`, `SG-AC-R`, `SG-AC-T`, `SG-AC-E`, `SG-AC-D`, `SG-AC-C`, `SG-AC-B`, `SG-AC-A`, `SG-AC-ZR`, `SG-AC-2`, `SG-AC-1`, `SG-VMA-M1-M2-TAGS`, `SG-SAVED-VMA`, `SG-PDL-PHASE`, and the copies the error handler's `SG-SAVE-STATE` makes of them in a foothold frame (`sys/eh/eh.lisp` 261-270) | The microcode's working registers and the PDL-buffer pointer at the switch (`sg.json` `saved_state`). `SG-PDL-PHASE` depends on the PDL buffer's history and Lisp also computes new values of it (`sys/sys2/proces.lisp` 283, `sys/eh/eh.lisp` 310, `sys/sys/sgfctn.lisp` 95); the runtime ignores it on resume. `SG-AC-T` is excluded as a memory word although the processor's `t` is compared: the runtime writes its `t` there, the CADR the `M-T` of the moment it switched, possibly inside an operation, and the resumed stack group's `t` is compared as a field once it runs again. Of the others, the runtime writes the words of the registers the trap's error-table entry names, with the values that entry gives (design 5.4), because the error handler reads them; the rest have no defined value. The exclusion is provisional (D2) |
| X5 | AMEM words outside the Lisp-visible and device-model words (sections 1.2, 6.1) | Not machine state; the `lm_state_t` fields among them are compared as fields, each where section 6.1 carries it (MACH, or AMEM for `catch_count` and `catch_action`), and `A-DISK-OFFSET` and `A-DISK-MAXIMUM` against the paging partition the pager holds (section 6.2) |
| X6 | Contents of free frames | Not machine state (design 10.3) |
| X7 | `budget`, `stop` | Run control of one slice, not machine state; not serialized |
| X8 | Regular-PDL words above `sp`, and above the saved regular-PDL level of each stack group that is not running | Not state: the export flushes only the live buffer words, so the oracle image holds there whatever an earlier dump wrote, while an engine without a buffer leaves popped values in memory |

Nothing else is excluded (frames and blocks a partial image does not
record are absent, section 6.2), and no field is compared with a
tolerance.

## 6. `lm_state_t` and MACH version 2

### 6.1 Fields

Widths are of the serialized value. A "word" is a 32-bit guest word as
the microcode holds it, tag bits included; an address is a virtual word
address in the low 24 bits, the rest zero.

| Field | Width | Meaning | Source on the CADR |
|---|---|---|---|
| `icount` | u64 | Macroinstructions completed | Adapter count |
| `vtime` | u64 | Virtual time in microseconds at this boundary: `icount` plus the clock reads so far (design 11.1) | Adapter `now + clock_reads` |
| `next_tick` | u64 | Virtual time of the next 60 Hz tick, a multiple of 16667 | Adapter |
| `timer_due` | u64 | Virtual time the interval timer fires, 0 when not armed | Adapter |
| `events_delivered` | u64 | Replayed events delivered | Adapter |
| `fef` | word | The running function | Word at `M-AP` |
| `pc` | u32 | Halfword index within `fef` (section 2) | LC |
| `ap` | address | Current frame | `M-AP` (M 21), converted |
| `ipmark` | address | Newest open call block | `A-IPMARK` (A 430), converted |
| `sp` | address | Top of the regular PDL | `PDL-BUFFER-POINTER`, converted |
| `sb` | address | Top of the special PDL | `A-QLBNDP` (A 456) |
| `t` | word | Last value | `M-T` (M 12) |
| `trap_ap_level` | word | Debug-loop stop level | `A-TRAP-AP-LEVEL` (A 537) |
| `sb_request` | 1 bit | Sequence break requested | Interrupt control bit 26 |
| `scons_cache` | 5 words | Area, region, free pointer, free limit, region origin | A 273-277 |
| `lcons_cache` | 5 words | As `scons_cache` | A 300-304 |
| `findcore_scan` | word | Next frame for replacement | A 307 |
| `aging_scan` | word | Next frame for aging | A 310 |
| `scav` | 6 words | Scavenger pointer, count, skip, region, region origin, PDL base | A 262-267 |
| `tv_clock_counter` | word | Ticks to the next clock sequence break | A 363 |
| `catch_count` | word | The last throw's count, or the value the last stack-group switch transmitted; at boot the block just past the band partition (its first block plus its length) (`docs/boot-contract.md` section 5) | A 440, carried in AMEM |
| `catch_action` | word | The last throw's action, or the last stack-group argument list (`NIL` after a resume or a return) | A 441, carried in AMEM |
| `budget` | u32 | Instructions left in this slice | Runtime only, not serialized |
| `stop` | `lm_stop_t` | Why the last run returned, with its report | Runtime only, not serialized |

"Converted" is the microcode's `CONVERT-PDL-BUFFER-ADDRESS`, as
`docs/reference.md` defines `sp` and `fp`. The words copied from
A-memory keep the microcode's representation, so the runtime's
allocator, pager, scavenger and clock handler operate on the same
values as the microcode. Without deterministic time, `vtime`,
`next_tick`, `timer_due` and `events_delivered` are zero and the host
supplies time (design 11.1).

The Chaosnet transmit words, the display's selected-sheet words and the
mouse tracking words of section 1.2 are hidden state of device models
(design 11), carried in AMEM at their microcode addresses, where an
oracle image also holds them. The device state that has no A-memory
word travels in the device record (section 6.3). `catch_count` and
`catch_action` are `lm_state_t` fields carried in AMEM at A 440 and 441
rather than in MACH: the oracle export already writes the microcode's
A-memory there, so they need no MACH offset and no change to the
export. The boot sets `catch_count` to the block just past the band
partition and leaves `catch_action` at the microload's 0
(`docs/boot-contract.md` section 5). `tv_clock_counter` is an `lm_state_t` field
instead, although the microcode keeps it next to the display words: it
times the clock sequence break, which is processor state (section 1),
not the state of a device.

The design 5.1 sketch's `sg` is the Lisp-visible `A-QCSTKG`, and its
`pending` is the device models' pending requests plus `sb_request`.

### 6.2 MACH, version 2

State image version 2 is version 1 (design 10.3) with these changes.

MACH is 160 bytes, little-endian:

| Offset | Field |
|---|---|
| 0 | u64 `icount` |
| 8 | u64 `vtime` |
| 16 | u64 `next_tick` |
| 24 | u64 `timer_due` |
| 32 | u64 `events_delivered` |
| 40 | u32 flags: bit 0 deterministic time, bit 1 partial image |
| 44 | u32 `fef` |
| 48 | u32 `pc` |
| 52 | u32 `ap` |
| 56 | u32 `ipmark` |
| 60 | u32 `sp` |
| 64 | u32 `sb` |
| 68 | u32 `t` |
| 72 | u32 `trap_ap_level` |
| 76 | u32 processor flags: bit 0 `sb_request` |
| 80 | 5 x u32 `scons_cache` |
| 100 | 5 x u32 `lcons_cache` |
| 120 | u32 `findcore_scan` |
| 124 | u32 `aging_scan` |
| 128 | 6 x u32 `scav` |
| 152 | u32 `tv_clock_counter` |
| 156 | u32 `bus_status`, unclassified device state (section 1.3) |

AMEM holds the A-memory window only: u32 window address, u32 A-memory
words (1024), u32 zero, u32 zero, then the words. M-memory is not
recorded; it equals A 0-37 (section 1). A reader takes from AMEM the
Lisp-visible words, the device-model words of section 6.1 and
`catch_count` and `catch_action` (A 440, 441) as machine state, and the
*loader words* below as the declarations and facts of `lm_t` that are
not machine state (`include/lm/load.h`, `docs/lockstep.md` section 2).
An oracle image holds every word as the microcode left it. An image the
runtime writes holds the Lisp-visible and device-model words, the two
catch fields and the loader words, each written as the table says so
that the loader takes back the same values, and zero in every other
word. "Untyped" is a word whose bits above the 25-bit pointer field are
all zero (data type 0, `DTP-TRAP`); `DTP-FIX` is data type 5 in bits
25-29 (`word.json`) with the other non-pointer bits zero; a whole word
is copied with its tag. Each tag written is the CADR's in both S0.7
exports (below):

| A | Word | The loader takes | The runtime writes | Tag written |
|---|---|---|---|---|
| 440, 441 | `A-CATCH-COUNT`, `A-CATCH-ACTION` | Whole words: `catch_count`, `catch_action` (section 6.1) | The two fields | Whole word |
| 376 | `A-V-PAGE-TABLE-AREA` | Pointer field: the page hash table's origin, its store index (the table is wired) | The origin declared to the funnel | `DTP-FIX` |
| 305 | `A-PHT-INDEX-MASK` | Pointer field: the index mask | The declared mask | Untyped |
| 306 | `A-PHT-INDEX-LIMIT` | Pointer field: the index limit | The declared limit | Untyped |
| 462, 463 | `A-QLPDLO`, `A-QLPDLH` | Whole words: `pdl_origin`, `pdl_limit` | The two facts | Whole word (untyped on the CADR) |
| 457, 460 | `A-QLBNDO`, `A-QLBNDH` | Whole words: `special_pdl_origin`, `special_pdl_limit` | The two facts | Whole word (untyped on the CADR) |
| 411 | `A-V-CONSTANTS-AREA` | Pointer field: `constants_origin`; zero leaves it unknown | The origin, or 0 when unknown | `DTP-FIX`; 0 is the whole word |
| 142, 143 | `A-V-NIL`, `A-V-TRUE` | Whole words: `nil`, `true_value`; zero leaves each unknown | The fact, or 0 when unknown | Whole word (`DTP-SYMBOL` on the CADR) |
| 314, 315 | `A-DISK-OFFSET`, `A-DISK-MAXIMUM` | Pointer fields: the paging partition's first block and size in pages, declared to the pager (pager contract 19), their one home, which the allocator reads; a size of 0 leaves the partition unknown, so region creation and a swap stop (allocator contract 4). The declaration is checked when a disk is attached: a partition that does not lie inside the disk refuses the attach | The partition `lm_boot` (boot contract B11) or the load declared, or 0 and 0 when none is | Untyped |
| 433, M 21 | `A-LOCALP`, `M-AP` | `localp_known`, set when `A-LOCALP` less `M-AP`, modulo 2000, equals the local block origin (`%%LP-ENS-MACRO-LOCAL-BLOCK-ORIGIN`, 8 bits, `frame.json`) of the frame at `ap` | `M-AP` := `ap` less `pdl_origin`, modulo 2000, the CADR's index at the first instruction of a boot (3; `docs/boot-contract.md` 9); `A-LOCALP` := `M-AP` plus that origin, modulo 2000, when `localp_known` is set and the frame's entry state can be peeked, else `M-AP` plus 400, which no 8-bit origin equals (`include/lm/save.h`) | Untyped |

The wired size the table declaration also needs is the guest word
`%SYS-COM-WIRED-SIZE`, which travels in PMEM. The representations are
the CADR's, read from the AMEM of both S0.7 exports (`s07v2-first` and
`s07v2-listener`, the exports `profiles/100/evidence/S0.7.md` describes): `A-V-PAGE-TABLE-AREA`
is `1200005400` (`DTP-FIX` 5400), `A-V-CONSTANTS-AREA` `1200132000`
(`DTP-FIX` 132000), `A-PHT-INDEX-MASK` and `A-PHT-INDEX-LIMIT` the
untyped 177776 and 100000, `A-DISK-OFFSET` and `A-DISK-MAXIMUM` the
untyped 2414 and 200000 (blocks 1292 and 65536 decimal, the `PAGE`
partition), and the PDL limits untyped (`profiles/100/README.md`,
`state_registers`). The loader words are not compared (X5; the catch
fields are, as `lm_state_t` fields, and so are `A-DISK-OFFSET` and
`A-DISK-MAXIMUM`, against the partition the pager holds,
`docs/lockstep.md` 5.3), so a writer's
`M-AP` and `A-LOCALP`, which the runtime has no PDL buffer to take from,
need only reproduce the fact. One loss remains: when the entry state
word of the frame at `ap` (at `ap` - 1, `frame.json` `call_block`) is
not resident at the write, or a partial image does not record its
frame, the loader cannot peek it, so the loaded machine has
`localp_known` clear, and a `LOCAL` operand before the next frame
entry, return or resume stops with a report (D7) rather than reading a
wrong word.

Version 1's PDL buffer fields, LC and interrupt control word are gone:
the PDL buffer and LC are not modelled, and interrupt control's bits
are `sb_request` or constants the export checks (section 1.3).

The runtime's reader reads version 2 only, and the oracle export writes
version 2: the S0.7 exports are re-exported with the current fork
(`profiles/100/evidence/S0.7.md`, Fork `f8a4875`), and no version 1
image is converted.

The oracle export refuses a boundary the contract cannot represent
(`docs/reference.md`, State image export), and a version 2 image carries
each such refusal as follows:

* interrupt control with bit 27 clear or bit 29 set (section 1.3), and
  an M-memory word 0-37 that differs from A 0-37 (section 1): neither is
  recorded, so an image cannot express them;
* a nonzero `A-DISK-BUSY` (section 1.2): ignored, since the reader does
  not take the word;
* an `A-QLBNDP` above 24 bits: it is `sb`, which the reader rejects
  below;
* `ap`, `ipmark` and `sp` out of order: rejected below;
* a word at `M-AP` that is not a `DTP-FEF-POINTER`, or whose pointer
  has bit 24 set: rejected below as `fef`; a byte address outside the
  FEF: the code fetch's bounds check against the FEF (design 4.5)
  refuses the first instruction;
* a FEF whose header page is not resident: a limit of the export, which
  reads the FEF's length from the frames; an image without that page is
  valid, and the runtime pages the header in.

A version 2 reader rejects, besides version 1's checks:

* a flags bit other than 0 and 1, or a processor flags bit other than 0;
* without bit 0, a nonzero `vtime`, `next_tick`, `timer_due` or
  `events_delivered`; with bit 0, `vtime` below `icount`, a `next_tick`
  that is not a multiple of 16667 in the range `vtime` + 1 to
  `vtime` + 16667, or a nonzero `timer_due` not above `vtime` (the boundary's
  delivery has run, so anything due has fired);
* an `ap`, `ipmark`, `sp` or `sb` with bits above the 25-bit pointer, or
  `ap <= ipmark <= sp` false;
* a `fef` whose data type is not `DTP-FEF-POINTER` (`word.json`) or
  whose pointer has bit 24 set, or a
  `pc` of 2^25 or more, so the derived byte address cannot wrap; that
  `pc` lies inside the FEF is the fetch check (design 4.5);
* a `findcore_scan` or `aging_scan` above the configured frame count.
  Equal to it is valid: `COREFOUND0` stores the frame after the one it
  found, and both scans wrap to frame 0 only when they next run
  (`uc-page-fault.lisp` 770-772, 868-869, 1191);
* with bit 1, a DISK section with a nonzero overlay identifier: a
  partial image records its blocks itself.

The cons caches and scavenger words are checked where they are used:
the allocator and scavenger validate a region number, origin and
pointers against the region tables before use and stop with `FAULT` on
a bad one. `events_delivered` is checked by replay against the event
log it consumes.

**Partial images.** Flags bit 1 marks a partial image, such as an S2.2
fixture that records only the frames the reference touched in a window
and the page hash table. Without bit 1 an unrecorded frame is all zero
and an all-zero frame record is rejected, as in version 1. With bit 1 an
unrecorded frame is absent: it has no contents, and an engine that
reaches one, by any access including the pager's, stops with `FAULT`
naming the frame. A recorded frame may be all zero, and a writer of a
partial image records every present frame, all-zero ones included,
because an omitted frame reads as absent. Frame numbers still increase
strictly and stay below the configured count. The reader does not check
which frames a partial image holds; reaching a missing one is the
engine's stop.

In a partial image the DISK section is partial too: its overlay
identifier is zero, and a block it does not record is absent rather
than the base image's. An engine that starts a disk transfer that
touches an absent block stops with `FAULT` naming it. That holds for a
write as well as a read, because after a write to an absent block the
image could no longer say which blocks differ from the base. A fixture records no blocks (`docs/fixtures.md`,
section 8), so for it every transfer stops. An image written from a
state loaded from a partial image keeps flag bit 1. A comparison
against a partial image covers the frames and blocks it records.

### 6.3 The device record, DEVS

The device state that outlives an operation and has no A-memory word
(`docs/device-contract.md` sections 8 and 13.2) travels in an optional
section DEVS between DISK and END: a version 2 image holds six sections,
or seven with DEVS, and the header's section count is then 7 (design
10.3's framing, which this section extends). The device-model words of section 1.2
stay in AMEM and are not repeated here. DEVS's payload, record version
1, is 132144 bytes (decimal), little-endian; numbers are octal unless
marked decimal:

| Offset (decimal) | Field | A reader accepts |
|---|---|---|
| 0 | u32 record version | 1 |
| 4 | u32 TV control register (device contract 6.2) | bits 0-3; bits 4-31 zero |
| 8 | u32 IOB CSR (3.1) | 0 while unwritten since the run's origin, else the stored value, 4 or 5 |
| 12 | u32 mouse register 1 (7.1) | bits 0-15; bits 16-31 zero |
| 16 | u32 mouse register 2 | bits 0-15; bits 16-31 zero |
| 20 | u32 Chaosnet `address` (13.1) | 1-177777 |
| 24 | u32 `enables` (13.2) | 0, 20, 40 or 60 |
| 28 | u32 `rx_len` | 0-255 (decimal) |
| 32 | u32 `rx_next` | 0 to `rx_len` |
| 36 | u32 `tx_len` | 0-253 (decimal) |
| 40 | u32 microsecond clock latch (device contract 5.1) | any value; 0 before any latch |
| 44 | u32 zero | 0 |
| 48 | 256 (decimal) x u16 `rx_words` | any value below `rx_len`; zero from `rx_len` on |
| 560 | 256 (decimal) x u16 `tx_words` | any value below `tx_len`; zero from `tx_len` on |
| 1072 | 100000 x u32 TV memory, from X-bus address 0 (6.1) | any value |

The CSR's "written" mark is not a separate field: a write stores only 4
or 5 (device contract 3.1), so 0 means unwritten. Zero entries past each
buffer's length give every device state one encoding, so an image read
and written again stays byte-identical. The interface holds at most 255
received and 253 transmit words (decimal; device contract 13.2), so
receive slot 255 and transmit slots 253-255 (decimal) are always zero,
and a restore copies `rx_len` and `tx_len` words.

A reader rejects a DEVS whose payload length is not 132144 (decimal) or whose
record version is not 1 (a later version has its own length and
reader), and any field outside the values above; the AMEM checks of
the Chaosnet transmit words (device contract 13.8) apply with or without
DEVS. The loader installs the record as the device models' state, every
part known. An image without DEVS loads the device state that device
contract sections 8 and 13.8 give a machine with no device record:
every part of it unknown, since a guest write before the export may
have set any of them. A use of an unknown part stops `UNIMPLEMENTED`
naming the missing record, and a defining write makes the part known
(device contract 8 lists the uses and the defining writes): TV memory
is never defined; the TV control register is defined by a write of it,
and until then a read of it and the 60 Hz tick's test of its bit 3
stop; the CSR is defined by a write, and a keyboard event due before
then stops; the mouse registers have no defining write, so their reads
always stop; the clock latch is defined by the next clock read (device
contract 5.1), and a read of its high half (764122) before then stops;
the Chaosnet interface is defined by a reset write (13.8). No value is
loaded in place of an unknown one. A partial image may carry DEVS or
not, with the same meanings.

The committed fixtures and the S0.7 exports carry no DEVS, and none of
them reaches these stops: a clean fixture window has no bus access
outside main memory and no tick (`docs/fixtures.md` section 2), so it
reads no clock and advances `vtime` by one per instruction, and every
committed entry image's `next_tick` lies at least 572 (decimal) above
its `vtime`, more than any committed window's 256 (decimal)
instructions; the S0.7 exports are read, rewritten
and compared but never run. A run from a DEVS-less image that crosses a
tick stops there (device contract 4 and 8; `docs/lockstep.md` section 10); the
oracle export writing DEVS (`TODO.md`, usim fork) lets such runs go on.

A checkpoint (`docs/lockstep.md` 5.3) that holds DEVS compares every
field of it bit for bit with the engine's device state, and refuses the
comparison when a part of that state is unknown; a checkpoint without
DEVS does not compare device state.

The runtime writes DEVS when every part of its device state is known,
which holds for a machine from `lm_boot` (device contract 8: zero, the
CSR unwritten) and for one loaded with DEVS. A machine loaded without
DEVS never learns its TV memory, so it writes no DEVS, and the next load
has every part unknown again, including a CSR or Chaosnet state the
guest set after the first load: knowledge is lost, never invented. The oracle export writes DEVS from the
reference's device registers (`TODO.md`, usim fork).

## 7. Decisions open

Every provisional entry above names, where it stands, the experiment
that closes it and the default until then. This section holds only the
decisions that span several entries or sections, or need more than a
table cell to state.

* D1. `M-ZR`, `M-A` to `M-K` (except `M-T`), `M-1` to `M-4`,
  `M-ERROR-SUBSTATUS`, `M-LAST-MICRO-ENTRY`, VMA and MD dead at a
  boundary: provisional, closed by the lockstep differential (S2.9)
  over the S2.3-S2.8 fixtures; the default is not modelled, and one
  shown live becomes an `lm_state_t` field and a MACH word. D1 is about
  boundaries only: inside an instruction, at a trap, the registers the
  trap's continuation keeps (instruction contract 3.1; drawn from
  `M-ZR`, `M-A` to `M-K`, `M-1`, `M-2` and VMA) are live, and their home
  across the trap is the stack group's `SG-AC-*`, `SG-VMA-M1-M2-TAGS`
  and `SG-SAVED-VMA` words (`sg.json` `accumulators`, `vma_m1_m2`), not
  `lm_state_t`.
* D2. The stack-group leader words of X4 other than `SG-PDL-PHASE`:
  excluded until the lockstep over switches and traps says which are
  functions of machine state.
* D3. Metering, page tracing and `A-LAST-STACK-GROUP`: not modelled. A
  run that turns metering or page tracing on (`%METER-MICRO-ENABLES`,
  `A-METER-GLOBAL-ENABLE`, `A-PAGE-TRACE-PTR` nonzero) stops with a
  report at the first event it would record; no observed run does.
* D4. The A-memory window outside the window set (section 1.2: the Lisp-visible words and 215-217): an access stops
  with a report (section 1.2), until the adapter watch shows the world
  needs a word.
* D5. The 60 Hz path in the reference. `A-TV-CLOCK-COUNTER` (hidden)
  is zero in both S0.7 exports. The handler counts it down every tick
  and reloads it with `A-TV-CLOCK-RATE` - 1 once it reaches zero
  (`uc-interrupt.lisp` 321-325); the rate is 103 (octal, 67 decimal) in
  both exports, so a running handler holds zero on one tick in 67
  (decimal), and zero at both boundaries is unlikely. `A-DISK-IDLE-TIME` (not modelled), which the
  same handler counts up while the disk is idle, is zero too. Why is not
  known. The Lisp-visible meter `A-DISK-WAIT-TIME`, to which each swap
  adds a clock difference (`uc-disk.lisp` 18-25), is 7 at boundary 1
  and 2064 (octal) at the Listener: the clock reads inside a swap
  advance virtual time (`docs/reference.md`, Deterministic mode). Default: the runtime runs
  the tick path as the microcode defines it, and a divergence of
  `A-TV-CLOCK-COUNTER` or `A-DISK-WAIT-TIME` from the reference is
  reported, not excluded. The lockstep over
  10^6 instructions past a tick shows whether the reference runs that
  path.
* D6. Regular-PDL overflow. The CADR raises `PDL-OVERFLOW REGULAR` from
  the PDL-buffer dump (`uc-page-fault.lisp` 1429-1430), which runs when
  the buffer's active words reach `A-PDL-BUFFER-HIGH-WARNING` on a frame
  push (`uc-call-return.lisp` 99, 737, 2148), so the instruction at
  which it fires depends on the buffer's history. The runtime has no
  buffer. Default: the runtime stops with a report where a push's address
  would not be below `A-QLPDLH` (section 3) instead of raising the trap, until a policy with an
  explicit equivalence is chosen and the lockstep over deep recursion
  tests it.
* D7. `A-LOCALP` at the first macroinstruction of a boot is the
  microload's 0, not the derived value: `QLENX`, by which the boot enters
  the initial function, does not set it (`uc-call-return.lisp`
  2198-2203). A boot leaves `localp_known` clear, so a local reference
  before the first frame is entered or returns stops with a report; the
  microcode sets `A-LOCALP` on entry, on return and on resuming a stack
  group into a FEF frame (`QLLENT`), so each sets `localp_known`
  (`docs/stack-group-contract.md` section 5, step 6). The stop cannot fire in System 100: the
  initial function has an empty local block and no `LOCAL` operand
  (`docs/boot-contract.md` section 7). An image loaded mid-run is
  unaffected: its `A-LOCALP` is compared with the derived value as
  `docs/lockstep.md` section 2 says.
* D8. Where a sequence break is taken. The CADR takes a request at the
  next memory cycle that tests it, possibly inside an operation; the
  runtime takes it at the next boundary. Equal at boundaries is
  provisional until the lockstep covers a clock sequence break; if the
  reference switches inside an operation, the runtime does so at the
  same continuation (design 5.4).
