# webcadr: a WebAssembly-native MIT Lisp Machine

**Target machine:** MIT CADR, System 100.0, microcode 323 (the LM-3 release).
**Execution model:** a clean-room emulator of the CADR processor that
executes the original boot PROM and microcode 323 as data; faster tiers
are that emulator specialised on the words it fetches.
**Implementation:** portable C core (native and Wasm32), Ruby tooling,
TypeScript browser host.
**Companions:** [the microcode engine design](docs/microcode-engine.md),
which this document summarises and which holds the detail
(cited below as *engine*);
[the implementation plan](plan.md).

## 1. Summary

webcadr runs the real System 100 world in a browser: the original
compiler, Zmacs, window system, scheduler, file system and applications,
on the original microcode. The CADR is a microprogrammed processor whose
microcode implements a 16-bit macroinstruction set and everything under it:
the call protocol, tagged memory, allocation, paging, traps, stack groups
and device service [1]. Lisp observes that layer through raw words, frames,
stack groups, wired paging tables, meters and microcode addresses. The
project reproduces those surfaces by running the microcode that computes
them, on a model of the hardware the microcode was written for.

The runtime therefore implements no Lisp semantics. It owns the processor,
the devices at register level, the host services and the faster tiers. Its
obligation is the hardware AI Memo 528 describes, which is closed, and not
the microcode's behaviour, which is some 500 operations with their traps
and restarts ([engine](docs/microcode-engine.md) 2.1).

### 1.1 Decisions

| Decision | Why |
|---|---|
| One pinned machine: the CADR with microcode 323. System 100.0, the 2023 LM-3 release, is its reference world; another world that boots the same microload is an option ([worlds](docs/worlds.md)) | Sources, bands and a working reference simulator exist together for System 100 [4], and every compatibility claim is checked against it. A world is data the machine runs: a second one adds a disk, its source and its site's settings. It changes nothing in the microcode engine; the core gains the table of sites, from which the Chaosnet interface takes its address ([worlds](docs/worlds.md) 3.3). |
| The machine is the CADR's hardware state and one step function over it; the PROM and the microload are data it executes, as the band is | Guest-visible behaviour then equals the CADR's because the same microinstructions compute it (section 4). |
| T0, the microinstruction emulator, is the executable specification | It is the debugger, the fallback and the only place semantics are written. |
| Every faster tier is T0 specialised on fetched words | It leaves exactly T0's state wherever control can leave it and runs only while the words it was built from are unchanged (section 9). |
| Machine state has one class and one copy, at its hardware home | The top of the stack is in the PDL buffer, the page map in the map memories; a state image is the machine structure serialised (section 6). |
| The core is synchronous and single-threaded | A disk transfer completes inside the step that starts it, so no step waits on storage (section 7). |
| Boot is power-on: the real PROM runs | It loads the microcode from the disk and tests the processor model on every boot; the fast start is a checkpoint (section 5). |
| The compiled microload is built with the page and shipped as an asset | No microcode compiler, compile limits or asynchronous installation exist at run time (section 9.3). |
| One serialized machine-state format | Oracle exports, test fixtures and host checkpoints are the same file, read by one validating reader (section 6.2). |
| Wasm32, linear memory, no WasmGC, no JSPI | The machine is fixed arrays indexed by masked fields; the browser and Node run the same core. |

The owner's decisions O1 to O9 that this design rests on are recorded with
their reasons in [engine](docs/microcode-engine.md) section 14.

### 1.2 Success criteria

1. A browser boots the unmodified System 100 `LOD2` band from the release
   disk to the Lisp Listener and window system, with working keyboard and
   mouse.
2. A user edits a Zetalisp file in Zmacs, compiles it with the original
   compiler, loads and calls it, at interactive speed, entirely in the
   browser with no server.
3. The original error handler and debugger inspect frames, handle an error
   and resume. Nonlocal exits, closures, stack groups and garbage
   collection work identically on T0 alone and with every landed faster
   tier.
4. Guest disk state survives a reload. `DISK-SAVE` produces a band that
   boots.
5. An unknown or unimplemented hardware feature stops with a precise
   report.
6. On the recorded workloads, T0 agrees with the CADR reference, on
   boundary digests everywhere and on whole images at checkpoints, with
   exclusions only by name; every faster tier agrees with T0. Performance
   is reported as measured.

### 1.3 Non-goals

Cycle accuracy, clock phases and memory waits; parity; other machines
(Lambda, 3600, Ivory, Explorer) and other microcode versions; peripheral
timing; SMP; a new Zetalisp compiler; guest access to web APIs; a
multi-tenant network service. Custom microcode, including microcompiled
functions, needs no support of its own: loading it is a sequence of
control-store writes, and it runs on T0 in interactive time with no faster
tier and no lockstep comparison (sections 8.1, 9.3).

## 2. Architecture

```mermaid
flowchart TD
    W[System 100 world: Listener, Zmacs, compiler, scheduler, window system]
    U[Fetch source: boot PROM, then microload MCR1]
    S[T0: lm_step, one microinstruction]
    T[Faster tiers: T1 module, T2 paths]
    R[Processor state: registers, scratchpads, PDL buffer, SPC stack, maps]
    B[Bus access]
    M[Physical memory]
    V[Device registers: disk controller, TV, IOB, Chaosnet, bus interface]
    H[Host: native harness or browser worker]
    W -. runs on .-> S
    U --> S
    U --> T
    S <--> R
    T <--> R
    S --> B
    T --> B
    B --> M
    B --> V --> H
```

The core owns all machine state in one linear memory. Hosts provide
platform services only: a block store, a clock, input events, a
framebuffer sink, packet transport and Wasm instantiation. They implement
no Lisp semantics.

**Tiers.** T0 executes one microinstruction per step and is supported at
every stage (`--tier=0`); it decodes each word as it executes it, with no
decode cache (section 9.2). T1 is the release microload compiled to one
Wasm module at build time. T2 is microcode paths specialised for
frequent macroinstructions. Each faster tier lands only on measurement
(section 13.3).

**Reference.** The oracle is the original microcode running in the
project's fork of `usim`, a separate repository pinned by
`reference/usim.pin` (`docs/reference.md`), which carries the trace
adapter (section 13.1). It is a development tool and never part of the
runtime. Agreement between our own tiers proves nothing about the CADR.

## 3. Machine profile and evidence

### 3.1 Profile

`profiles/100/` is the machine-readable contract. It describes the
machine microcode 323 implements and is the one set of tables for every
world that boots that microload; System 100's sources are where its facts
are cited from ([worlds](docs/worlds.md) 3.2). Ruby extractors read the
pinned sources and write plain data tables; each entry carries the source
file, line and digest it came from. C headers and documentation are
generated from the profile, reproducibly (`check-generated`). The profile
holds facts (names, numbers, layouts) and cites their source; it contains
no source text. The validation-heavy tables are Datalog facts with their
checks as declarations and constraints, written in the language of the
vendored Strata engine and checked by it whenever a tool loads them,
as the generators do at build time; the rest are JSON
([profile tables as Datalog facts](docs/profile-datalog.md)).

| Table | Content | Used by |
|---|---|---|
| `cadr` | microinstruction fields, functional sources and destinations, ALU function table, byte mask rule, jump conditions, transfer types, map layout, bus map, microload file format | T0, the tiers, `tools/uasm` |
| `devices` | device register semantics, interrupts, bus reset, the device record's fields | devices, the state image |
| `state-image` | the fixed layouts of state image version 3 ([state contract](docs/state-contract.md) 2 and 3) | the state image reader and writer, `lm state`, the state tools |
| `io` | device register addresses and layouts, interrupt assignments, display geometry | devices |
| `ucode` | one record per microload, keyed by the SHA-256 of its control store: the boundary dispatch address and the registers the boundary record reads; Lisp-visible microcode variables and error-table entries | the run loop through the fetch source's lookup (4.2); tools |
| `disk` | label format, partition table, band header, block geometry | disk attach, `lm label`, band reader |
| `word`, `isa`, `misc`, `layout` | word fields and datatypes; macroinstruction fields and operations; fixed areas and wired table formats | tools: disassembler, band reader, census, the divergence report, page-hash-table walks |
| `fef`, `catalog/` | microcode 323's behaviour at macroinstruction level | notes and tool input; they specify no runtime code |

The eight contracts that describe microcode 323 at macroinstruction level
(instruction, numbers, callee, nonlocal exit, stack group, allocator,
pager, boot) are notes in the same sense (decision O1): the microcode
implements what they describe. Where they cite `frame.json` or `sg.json`, they mean the profile tables of
that name as of commit f97f00d, whose content they restate inline.

Two kinds of record stand beside the tables
([worlds](docs/worlds.md) 3.1). `profiles/sites.json` lists the sites: for
each, the machine's host name and Chaosnet address, its server's, and the
time zone. `tools/gen-sites` writes it as the C table the core reads, and
no address or zone is written anywhere else. `profiles/<world>/world.json`
names a world's disk, source, site and served tree for the build and the
page, beside that world's `sources.lock` and evidence notes; the core
reads no world record.

Source priority for hardware facts: AI Memo 528 and the CADR manual first,
then the schematics, then usim's source [1-3]. For guest facts: the
microcode sources and assembled symbol tables for 323 with the system's
constant definitions, then the original disassembler and compiler, then
reference traces. Where documentation and System 100 disagree, the
discrepancy is recorded and the selected machine wins. Where the hardware
documents and usim disagree, the default until an experiment settles the
fact is usim's behaviour, cited, with the documents' version recorded as
the discrepancy; usim behaviour that would be unsafe in the runtime keeps
a stop, recorded with the reason. A fact whose only source is usim is
marked oracle-only and listed in `docs/compatibility.md`
([engine](docs/microcode-engine.md) 4.2).

### 3.2 Hardware evidence

Hardware facts are closed the way guest facts are: a provisional statement,
the experiment that settles it, and the default if the experiment cannot.
The register of those statements, H1 to H20, is
[engine](docs/microcode-engine.md) section 4.5. A hardware question is put
to the oracle as a microprogram assembled by `tools/uasm`, booted through
the real PROM from a scratch copy of the release disk; its source, words
and results are committed and are T0's unit vectors (engine 4.3).

### 3.3 Evidence register

The E items are the guest-side experiments. Each note is
`profiles/100/evidence/E<n>.md`.

| ID | Statement | Status | Bearing on this design |
|---|---|---|---|
| E1 | Word fields: 25-bit pointer (top bit the fixnum sign), 5-bit datatype, 2 CDR-code bits; paged virtual addresses are 24 bits | Extracted (`word.dl`); confirmation on objects in `LOD2` open | Tools only |
| E2 | Macroinstructions are 16 bits with the fields `strata/isa.dl` gives | Extracted; comparison with the guest's `DISASSEMBLE` open | The disassembler and the divergence report |
| E3 | Microcode 323 has one macroinstruction boundary | Settled: every boundary in 10^6 is the opcode dispatch | The lockstep boundary (13.1) and the `ucode` record |
| E4, E6 to E10 | How the microcode pages, boots, traps, collects, reaches its variables and computes numbers | Notes | Background; the microcode does this work and no runtime code depends on them |
| E5 | No guest code depends on a disk transfer completing later than the step that starts it | Settled | The synchronous disk (7.1) |
| E11 | `LOD2` and the disk: partitions, size (257.1 MiB unpacked), no local file system in the band | Settled: the release formats `FILE`, writes and reads a file there and reads it again after a cold boot (part 3) | The file peer (11.1); the in-memory disk (10.2) |
| E12 | Which device registers Lisp itself touches, and which paths the interrupt microcode buffers | Observed for the IOB and Chaosnet CSRs, mouse register 1, the microsecond clock | Devices are modelled at register level in any case (7.2) |
| E13 | A module instantiated in the worker installs over stub slots in the core's function table | Settled in Node and in Playwright's Chromium, Firefox and WebKit; the installed Safari is open | T1 linking (9.3) |
| E14 | usim replays deterministically from a recorded event log | Settled; the fork records and replays mouse events too (`check-mouse-lockstep`) | Lockstep (13.1) |
| E15 | Physical memory size is a configuration value | Open until H6d closes: the microcode sizes memory by probing; the cold-load sizes are extracted (`layout.dl`) | Configured memory (7.1) |

## 4. The processor

### 4.1 Construction

**The machine is the CADR's hardware state and one step function over it.**
One structure holds every register and memory the memo gives the
processor: control store, PROM, dispatch memory, A- and M-memory, PDL
buffer, SPC stack, the two map levels, Q, VMA, MD, LC, interrupt control,
OPC registers, the mode register, and a pending group for what one step
leaves to the next. `lm_step` executes one microinstruction, reading and
writing that structure, physical memory and the device registers. Nothing
else changes machine state, and nothing in the runtime knows what a cons,
a frame or a page fault is ([engine](docs/microcode-engine.md) 2, 3.1).

What follows from it:

* **Bounds by construction.** Every index into an internal memory is a bit
  field exactly as wide as the memory is long, so no value can address
  outside it and a hostile microload cannot make one. Physical memory and
  devices are reached only through the bus access, which checks every
  address (section 7).
* **Images at any step.** `lm_step` keeps nothing outside the structure: no
  static variable and no host stack survives a step. An image taken after
  any step therefore loads back to the same machine (section 6).
* **The model is instruction-accurate.** It reproduces the state at every
  step, including the CADR's one-instruction lookahead, the delayed
  instruction-stream advance and the three-cycle control-store write, with
  no cycle time (engine 3.2 to 3.5).
* **Interrupts and sequence breaks are taken where the CADR takes them**,
  because the microcode decides when to test for them.
* **Translation is the microcode's.** The map is machine state, loaded by
  the microcode from the guest's page hash table on a fault. The runtime
  never reads the page hash table.

T0 implements what the memo defines and, where the memo and usim
disagree, what usim does (engine 4.2). A functional source or
destination neither defines, a value usim exits on, the statistics bit,
a diagnostic register other than those engine 3.3 answers as usim does, and a Unibus-map access stop
`UNIMPLEMENTED` with the address, the 48-bit word and the field (engine
3.3). Each is provisional until the microload
census (H12) or the bus-address histogram (H19) shows whether it is used;
a form in use is specified and implemented before the gate that needs it.

The machine contract `docs/machine-contract.md` states each hardware fact
the step relies on, with its citation from `cadr.dl`.

### 4.2 The fetch source

The word a step executes comes from the **fetch source**: the control
store, the PROM and the mode register's PROM-disable bit. One module owns
the three, and its storage is private, so no other code can change what an
address fetches ([engine](docs/microcode-engine.md) 3.6).

* **Generation.** Every function that changes the source increments a
  64-bit generation that never decreases. Anything derived from fetched
  words records the generation it was derived at and is used only while it
  is current. A derived form compares one number; it needs no list of
  mutators. The generation is not machine state and is not in an image.
* **Facts of one microload.** The boundary address, the boundary record's
  registers hold for microcode 323 only. They are
  one `ucode` record, keyed by the control store's SHA-256, and are reached
  only through a lookup that returns the record and any installed compiled
  code whose key equals the current digest, and nothing while the PROM is
  enabled. A fact of one microload therefore cannot be used while another
  runs.
* **Control-store writes complete between steps**, at the end of the
  step after the JUMP as usim's do, so the word a step
  executes and the facts it is judged by come from the same store.
* **Dispatch memory** is read at run time for each DISPATCH by every tier,
  so nothing is derived from it.
* **An OA-modified word** is executed by T0 and never compiled.

### 4.3 The mode register, reset and the boot signal

The mode register (Unibus 766012) is stored state held by the fetch
source; the bus access passes its writes to that module. It is
write-only: a read of 766012 is the diagnostic PC register, which stops
like the other diagnostic registers. Bit 5 is PROM-disable, and the rest
are stored and inert, as in usim; the memo's boot (bit 7) and reset (bit
6) are recorded as the discrepancy. **Reset** is usim's: it clears the
halt and the mode register, which enables the PROM, sets the page-fault
flag and leaves the pending group as it was. A bus reset is a different
operation and leaves the mode register alone. **The boot signal** is
reset followed by a trap to location 0 that inhibits the instruction
already fetched, so the PROM runs; it clears no memory, disk or device
register. Its sources are power-on and the host. `lm_boot_signal` takes
cold or warm and presents that code as a keyboard word: the PROM reloads
the microcode either way, and the microcode's boot path reads the word
and reloads the band (cold) or keeps main memory (warm) (engine 3.7,
5.2; [machine contract](docs/machine-contract.md) 12.3).

### 4.4 Language and generated code

The emulator and every tier are C. The Wasm emitter is C too, and is a
build tool linked into `lm` and into no core library or deployed module.
Generators and tools are Ruby. Field positions, source and destination
numbers, the ALU table, the jump conditions and the device addresses reach
C as headers generated from `cadr.dl` and `io.dl`. T0's executor is
hand-written and decodes each word as it executes it. Specialised
executors, if measurement calls for them, come from a reproducible
generator over the same tables and are each tested against the
hand-written one (engine 3.8).

## 5. Boot and world images

### 5.1 Power on

`lm_power_on` zeroes every memory and register, attaches the disk and the
PROM image, both validated, and raises the boot signal. `lm_run` does the
rest: the PROM tests the processor, reads the label, loads the current
microload from its partition into the control store, dispatch memory, A-
and M-memory and main memory, disables itself and enters the microcode.
The microcode sizes memory, reads the label, expands the band into the
`PAGE` partition, builds the paging tables and enters the initial function
(E6; [engine](docs/microcode-engine.md) 5.1).

There is no direct boot: the state at the first macroinstruction is the
microcode's output, and the cost of reaching the Listener lies in the
200,000,000 macroinstructions after it. The runtime parses neither band
nor microload to boot; attaching the disk reads the label only for the
drive's geometry, and the Chaosnet interface's power-on reads its pack
name, which selects the site whose address the interface takes
([worlds](docs/worlds.md) 3.3). The fast start is a state image taken at an idle
Listener (section 11.2).

The PROM is not on the disk. It is the release's `sys/ubin/promh.mcr`,
accepted only when its size and SHA-256 are the ones
`profiles/100/sources.lock` records. The PROM runs on T0 from an
all-zero power-on state, in lockstep with the oracle to its exit
(`profiles/100/evidence/H9.md`), and the whole machine at the first
macroinstruction, every memory it and the microcode's cold path load
included, is the oracle's (H9a, gate G2). Boot therefore has no loader;
the C loader of engine 5.3, which fills the memories from the current
microload, is the fallback for a PROM that cannot run.

### 5.2 Booting a running machine

`lm_boot_signal` raises the boot signal on a machine that has state: the
PROM runs again with a boot code (cold or warm) presented as a keyboard word,
and the loaded microcode reloads the current band (cold) or keeps main memory
(warm). A cold boot is how the user recovers a machine stuck in a
loop. A session that contains a boot signal is compared in lockstep up to the signal and checked functionally after
it, because main memory is not cleared and time carries over, so no
reference state exists for it (engine 5.2; `docs/compatibility.md`).

### 5.3 What a band is

The release ships a disk image, a standalone `LOD1` cold-load band, a
standalone `LOD2` band, the system sources and a `usim` build [4]. The
disk's partitions are `MCR1` to `MCR8`, `PAGE`, `LOD1` to `LOD8` and
`FILE` (E11). A band is a saved virtual memory image, not a machine
snapshot: the PROM and the microcode read the label, size memory, build
the paging state and enter the world's initial function. `LOD1` is a page
image; `LOD2` is regionwise, holding each non-free region's pages up to its
free pointer; an incremental band holds the pages that differ from a base
band. [The band format](docs/band-format.md) is the contract, used by the
tools that read bands (`lm band`, the census); the microcode expands
bands itself.

### 5.4 Saving and self-hosting

`DISK-SAVE` runs as the guest implements it, in the microcode and Lisp. A
saved band must boot in this engine and in `usim`. Booting the `LOD1` cold
load and building a world from sources uses the original MINI loader over
Chaosnet (section 11.1); it is a later gate than booting `LOD2`.

## 6. Machine state and the state image

### 6.1 One class of state

Every element of the processor structure is machine state, held once, at
its hardware home. The Lisp-visible microcode variables are A-memory words
because the microcode keeps them there. Machine state also includes
physical memory, the device registers and the counts: `icount`
(macroinstruction boundaries, the time base of section 8), the virtual
time fields, and `steps`, the steps executed since power-on, inhibited
ones included, which no step reads.

Not machine state, and not in an image: the fetch source's generation and
digest, an installed module, the slice budget, the stop
record, and input the host has queued but no device has taken.

That an image taken after any step loads back to the same machine holds by
construction (4.1). What is provisional is narrower: whether the pending
group names every effect the CADR delays (H5, H6a, H9c, H17, H18). A
missing one is a wrong model, which lockstep finds, not an image that fails
to round-trip. [The state contract](docs/state-contract.md) lists every
element with its width and gives the layout of the CPU record and the
device record.

### 6.2 State image, version 3

One versioned, self-describing, little-endian file holds a machine state.
The oracle adapter writes it, `lm` reads and writes it, fixtures are small
instances of it, and a host checkpoint is one taken between slices. It
contains no host pointers, table slots or compiled code. Loading one starts
from a freshly initialised core and fills it in, so a build with a
different layout can read it.

**Framing.** A 32-byte header holds the magic `LMSTATE\0`, u32 version
3, u32 section count, u64 file size and u64 zero. Each section is a
4-byte ASCII tag (NUL-padded), u32 zero, u64 payload length and the
payload, whose length is a multiple of 8, so no padding follows it.
Every section appears once, in the table's order, except that a partial
image may omit IMEM and DMEM. END comes last; its payload is the SHA-256
of every byte before END's header, and nothing follows it. A reader
rejects any other magic, version, count or size, a tag missing, repeated
or out of place, a length past the end of the file or not a multiple of
8, nonzero reserved bytes, a digest mismatch and any byte after END, and
checks the digest before it interprets the sections.

| Section | Payload |
|---|---|
| IDNT | The profile name; bytes per disk block and disk blocks; the SHA-256 of the base disk image; for each of the current band and the current microload, as the label names them, the partition's name, first block, length and SHA-256 in the base image; the SHA-256 of the PROM image, of the control-store contents and of the dispatch-memory contents |
| CPU | The fixed record of the state contract: the counts, flags (partial image), `upc`, the pending group, the registers, the mode register, the PDL and SPC pointers, the SPC stack and M-memory |
| AMEM, PDLB, MAPS, IMEM, DMEM | A-memory; the PDL buffer; both map levels; the control store, 48 bits a word in 64-bit fields; dispatch memory |
| PMEM | Words per frame, configured frames, recorded frames, then each recorded frame's number and words, in strictly increasing order. In a complete image an unrecorded frame is all zero; in a partial image it is absent, and an engine that reaches it stops `FAULT` |
| DISK | Bytes per block, blocks recorded, the write generation, a 16-byte overlay identifier, then each recorded block. A zero identifier means the recorded blocks are every block written since the base image (oracle exports, fixtures); in a partial image an unrecorded block is absent; otherwise the identifier names the host's persistent overlay at that generation and no blocks are recorded |
| DEVS | Every device register, in one versioned record |
| END | SHA-256 of everything before it |

Every section's layout, the further reader rules with their samples, the
partial image, the refusals of a load and a save, and the oracle's export
are the [state contract](docs/state-contract.md)'s. Nothing trusts an IDNT
digest in place of contents: whatever depends on the control store is keyed
on the digest the fetch source computes from the words loaded.

## 7. Memory, bus and devices

### 7.1 The bus access

The processor reaches everything outside itself through one read and one
write of a 22-bit physical word address: physical memory by index,
bounds-checked; nonexistent memory above the configured size (H6d); Xbus
I/O registers; Unibus registers. An I/O address no device claims reads 0
and sets the NXM bit, as usim's bus does; one of a device usim models and
this engine does not stops `UNIMPLEMENTED` naming it (H19). The disk controller's transfers reach
memory through the same bounded accessor, and one store routine is the
single writer of physical memory ([engine](docs/microcode-engine.md) 8.1).

Physical memory is an array of frames of 256 words in the core's linear
memory, sized from configuration and never grown. Virtual addresses exist
only in the microcode. Tools and the page's Inside view read
guest memory through the observation module (`lm_observe`,
[the Inside view](docs/inside-view.md) 3.4): through the map when the
page is mapped, else through the guest's page hash table, else the word
is not resident. The module is tool code over the profile's layout
tables: it reads physical memory only, runs no microcode and changes
nothing.

The disk is synchronous: a transfer completes inside the step that starts
it, as the oracle's does (E5). A base read that fails or a full overlay
stops the run, and the engine never fabricates a controller status; a
disk address outside the geometry is the guest-visible seek error the
oracle reports (`devices.dl`).

### 7.2 Devices

Each device is its registers at their bus addresses (`devices.dl`,
agreeing with `io.dl`), an interrupt request and a reset entry. The
interrupt microcode fills the
guest's buffers, as on the CADR. The device models are
[engine](docs/microcode-engine.md) 8.2;
[the device contract](docs/device-contract.md) gives each register, its
reset and the device record's layout.

| Device | Register model | Host side |
|---|---|---|
| Disk controller | Four registers; a start runs the transfer over a CCW list to completion, every block and CCW bounded, and raises the Xbus interrupt when asked | Block store (10.2) |
| TV | Framebuffer memory, the control register, the frame dump | Changed rows posted to the page; integer scaling with unsmoothed pixels; PBM dump natively |
| Keyboard | Data registers, ready and interrupt-enable bits, the interrupt | Capture-phase DOM events, a configurable map, an on-screen palette for keys browsers reserve; every key the guest saw pressed is released on focus loss, and keys whose release macOS withholds while Command is down are released with it |
| Mouse | Two registers; the microcode tracks | Pointer events with capture |
| Clock, beeper | The microsecond latch, the 60-cycle counter and interval timer, the click | Host clock (section 8) |
| Chaosnet | Registers and the interrupt request | In-process switch and file peer (11.1) |
| Bus interface | Interrupt status and vector, error status | |

Every write of interrupt control with bit 28 set resets the bus interface
and every device, as usim does; which registers survive is part of H11. The
device record always holds a value for every register. Input the host has
queued and no device has taken is not in it: the host keeps its queue
across a checkpoint.

Neither the reference nor the CADR booting the release raises the TV
frame interrupt: its enable bit is clear from power-on and nothing in a
boot sets it. The TV still sets its vertical flag at every frame, which
the microcode finds at its next Xbus interrupt entry and answers with the
60-cycle work: the Chaosnet retry, the disk idle count, mouse tracking
and the sequence-break clock (`profiles/100/strata/devices.dl` `vertical_interrupt`,
E12). The reference fork sets the flag as the CADR does, so that work
runs in deterministic mode too.

## 8. Time, the run loop and failure

### 8.1 Deterministic time

Deterministic mode uses the reference's rule (`docs/reference.md`): virtual
time advances one microsecond for each macroinstruction completed, at the
boundary after it, and at each read of the microsecond clock; the 60 Hz
tick is due at each multiple of 16,667 microseconds and is raised at the
first boundary that reaches it, each multiple passed counting the
60-cycle counter once; a logged input is delivered at the boundary its
count names, when its device can take it. T0
applies the rule before the boundary's DISPATCH executes, raising what is
due in the device registers; the microcode takes the interrupt where it
tests for one. A run is a pure function of the PROM, the disk, the
configuration and the event log.

The rule is stated on the boundary of a microload record, so deterministic
mode needs one: with the PROM disabled, a control store whose digest has
no record stops `UNIMPLEMENTED` at the first step of its generation
([engine](docs/microcode-engine.md) 9.1).

### 8.2 Interactive time

The host supplies monotonic time, and `vtime` follows it: when a machine
is powered on or loaded, the host notes its monotonic time, and `vtime` is
from then on its starting value (zero, or the image's) plus the host time
elapsed since. The clock register reads `vtime`. When `vtime` reaches
`next_tick` one tick is raised and `next_tick` moves to the next multiple
of 16,667 above `vtime`, so a throttled tab produces fewer ticks, not a
burst. Inputs are placed in device registers between slices. A loaded
image's clock continues from the value it was saved with, whether a build
took it in deterministic mode or a host took it in another process, and
never steps backwards; the time an image spent saved does not pass for the
guest.

The CADR does not halt when Lisp is idle, so sleeping an idle machine is
host policy: the worker may run fewer steps per host second after slices
with no input, output or screen change. That policy and its thresholds
are provisional until a trace of the idle Listener shows what it
executes; the default is no throttling (engine 9.2).

### 8.3 The budget

`lm_run(vm, budget)` runs until the budget is spent, with or without
compiled code (9.3). A step takes one unit; the step that starts a disk
transfer takes one more for each block it moves or compares, at most the
geometry's block count (device contract 6.10); a lookup that computes the control-store digest takes
16,384. Each step is therefore a bounded amount of host work, and that is
the whole mechanism: a microcode loop over guest data is a sequence of
steps the slice cuts like any other, and a macroinstruction that never
ends is a busy guest the user can boot (engine 9.3).

### 8.4 Stops and refusals

The core is never re-entered while it runs, and a state image is taken
between slices. Stops are a closed set:

| Stop | Meaning |
|---|---|
| `BUDGET` | The slice finished; resumable |
| `BOUNDARY` | The machine stands at the macroinstruction boundary the caller named; resumable. Returned only to a caller that named one |
| `HALT` | The machine stopped itself: a JUMP with miscellaneous function 1 (H10). The report names the micro-PC |
| `UNIMPLEMENTED` | A step reached hardware the engine does not model, and the report names the micro-PC, the 48-bit word and the field or address. Or deterministic time met a control store with no microload record, and the report names the micro-PC and word; the host reads the digest from the fetch source ([engine](docs/microcode-engine.md) 10). Nothing is substituted |
| `FAULT` | A runtime invariant failed, the block store failed, the overlay is full, or a partial image's absent frame or block was reached. Not resumable |

A guest trap is not a stop: it is microcode. There is no idle stop. The
refusals of each entry point, each leaving no machine built or changed,
are [engine](docs/microcode-engine.md) section 10 and section 10.1 below.
A shipped module that is missing, fails its digest, carries another code
ABI version or does not match the control store is never entered, and the
machine runs T0.

## 9. Faster tiers

### 9.1 The rule

Every tier is `lm_step` specialised on fetched words, and two properties
make that safe without a list of cases ([engine](docs/microcode-engine.md)
11.1):

* **It never runs stale words.** A tier records the fetch source's
  generation when it is built or bound and is entered only while the
  generation is the same. Inside compiled code every operation call
  returns continue, exit or fault, and the emitter tests it after every
  call; an exit completes the current instruction's effects and
  sequencing first, and a fault ends the step where T0's ends.
* **It produces T0's state.** Wherever control can leave it, the whole
  machine state equals what T0 would hold, with nothing excluded.

Single-stepping, micro tracing and comparison at an exact step run T0.

### 9.2 The decode cache

T0 decodes each word as it executes it; there is no decode cache. A cache
memoising the one decoder, keyed by address and the fetch source's
generation, gains 1.22 times natively and 1.26 times in Wasm on the boot,
below the 1.3 times a cache must gain to be kept (engine 11.2).

### 9.3 T1: the microload compiled to Wasm

T1 is the release microload's control store compiled to one Wasm module
by `lm dev compile`, whose boot form (the only one the page's build uses)
boots T0 and emits the control store as it stands at the PROM's exit (or
at the Listener, if the microcode writes it after the load, H14). Two
builds give the same bytes; a module over its size bound fails the
build. The module is a translation of AGPL code: it is never committed
and ships as a separate digest-verified asset with the AGPL notice and
corresponding source (decision O4).

The host instantiates the verified module and offers it to the core
between slices; it imports the core's memory and function table only and
is installed over stub slots (E13). The core enters it only while the
fetch source's digest, computed at the current generation by a lookup,
equals the module's key, which the module carries in a custom section
the host checks before instantiating it. Straight-line runs become
inline data-path code; anything with an effect outside the registers is
a call to the operation T0 uses, through a vector of table indices the
core holds; dispatch memory is read at run time; an instruction that
leaves the OA register nonzero returns to T0. Budget units are charged
per block, and a block is entered only when the units left cover it, so
a run takes exactly the steps T0 would; nothing guest-visible depends on
where a slice ends. Whether each browser engine instantiates a module of
this shape within the worker's start-up allowance is H16
([engine](docs/microcode-engine.md) 11.3); the allowance is 1 s,
provisional (T1's design, P3). T1 lands if it runs at least 2 times T0
on two of engine 11.5's three workloads in Wasm under Node's V8; the
browsers are reported. [T1's design
document](docs/design-ucode-compiler.md) cuts the control store into
blocks, one function each, and gives the entry test, the operations, the
module's contents and key, its loading in the worker, the tests and the
landing rule.

### 9.4 T2: macroinstruction paths

Even compiled, the microcode decodes each macroinstruction again. T2
removes that work for frequent, simple macroinstructions by specialising
the microcode's own path from one boundary to the next on the
macroinstruction halfword, emitted with T1's emitter, with each
conditional transfer on the path a guard that exits to T0 at that step
(decision O5, to be confirmed once T1 is measured). A path leaves exactly the microcode's state, tests guards
before effects or exits at the exact step, and folds nothing unguarded
except fetched words and its key. T2 has its own design document and is
not started before the path histogram (H15) and T1's measurement
([engine](docs/microcode-engine.md) 11.4).

## 10. Host interface and the browser

### 10.1 The interface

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
```

| Entry point | Effect | Refuses |
|---|---|---|
| `lm_init` | Binds the configuration (configured memory, time mode, event log) and the host | |
| `lm_power_on` | Builds the power-on state with the disk and the PROM image attached, and raises the boot signal | A PROM image whose size or SHA-256 is not the profile's; a disk whose geometry the controller's address fields cannot hold |
| `lm_boot_signal` | Raises the boot signal on a running machine (5.2) | A machine stopped `FAULT` |
| `lm_run` | Runs one slice, or to the macroinstruction boundary the caller names, and returns its stop (8.4) | |
| `lm_state_facts` | Reads an image's prefix and returns its file size, configured memory, disk blocks and partial flag, so the host can bound and configure before reading it whole (state contract 5) | A rejection by the rules the prefix covers |
| `lm_load_state`, `lm_save_state` | Reads or writes a state image (6.2); loading also takes the PROM image and the host's size limit | Loading: any reader rejection; a PROM image that `lm_power_on` would refuse or that does not hash to IDNT's digest; a partial image whose control store or dispatch memory the caller did not supply, or supplied with other contents; another configured memory; an image for another disk or overlay generation, or with more blocks than the overlay holds or for an overlay that is not empty. Saving: a machine stopped `FAULT` |
| `lm_post_event` | Queues host input for a device | An event for a device that is not attached |
| `lm_micro_pc` | Returns the micro-PC of the next step and whether the PROM is the fetch source ([the Inside view](docs/inside-view.md) 3.3) | |
| `lm_observe` | Fills a snapshot of the machine for tools and the Inside view, reading guest memory as 7.1 says; changes nothing | A buffer too small for the snapshot's fixed head |

### 10.2 The disk and its overlay

The disk is a read-only base image under a write overlay
([device contract](docs/device-contract.md)). The host supplies the base as
an `lm_disk_t`, a synchronous read over a fixed number of blocks, and the
overlay's memory: a slot table with one entry per block and a buffer of a
given capacity in blocks. The host allocates both (under Wasm, in the
core's linear memory) and owns them; the core never allocates, frees or
resizes them. While the disk is attached the core alone writes them and
the host only reads them between slices. A transfer reads a block's
overlay copy when it has one and the base's block otherwise; a write
stores the block in the overlay, marks it dirty and advances the disk's
write generation. Attach validates the label's geometry (consistent, at
most `LM_DISK_MAX_BLOCKS` blocks, inside the controller's address fields,
a base no larger than the label), and every transfer checks its blocks
against it and its CCWs against configured memory. A host that sizes the
overlay to the disk's block count never sees it full.

Because the core never waits on storage, no storage API needs to be
synchronous. Natively the base is a file and the overlay lives in process
memory, persisted only into a state image's DISK section. In the browser
the worker holds the whole disk in memory (E11): the base it gives the
core is the release image with the saved overlay applied at startup, and
the write generation starts at the saved overlay's, so a generation names
one disk state across sessions.

Persistence is write-behind, outside the core: between slices, within a
second of a write and when the page is hidden, the host takes the dirty
blocks' marks, copies their extents and the write generation at once,
writes the extents to the origin private file system and records the
write generation the saved overlay now holds. A crash loses the writes
since the last pass that completed and never leaves a mix: the saved
overlay is at its old state or its new one (when the worker or tab ends;
the file system has no barrier for directory entries, so after a crash of
the whole system a lost entry makes the next open refuse the overlay), so the overlay identifier and
a write generation name one disk state, as a state image needs (state
contract 3.7). A pass that fails, on quota or a write, stops the
write-behind for the session, and the page says so. The saved overlay is
untrusted input like any disk: the host checks its header, its files'
names and every extent's size before applying any of it, and the core
bounds every block it reads.

The overlay is a directory of fixed-size extent files of 64 blocks, one
per extent that differs from the base, because browsers charge a file's
full length against quota. A file's name carries its extent and the pass
that wrote it. A pass writes each changed extent under its own pass
number and flushes it before it writes the header naming the pass; files
the new header supersedes are removed after it lands, and files no header
names are removed at the next open. The header is two checksummed slots
with a sequence number, updated alternately, so an interrupted write
leaves the older slot valid; it records the base's digest, so an overlay
is never applied to another disk, a checksum of the set of live extent
files, so a lost file is refused rather than read as the base's, and the
overlay identifier
([`web/block-store.ts`](web/block-store.ts) gives the layout). The
directory name includes the overlay format version, and no code path
clears or reseeds an existing overlay; reset is a user action, confirmed,
that removes the overlay's directory (an interrupted reset leaves the
overlay whole, or files the next open refuses and the next reset clears),
so it also recovers an overlay that open refuses. One tab owns the
origin's overlays at a time, by one Web Lock the worker takes before it touches storage (waiting
a few seconds, so a reloaded page's old worker can end) and holds while it
lives; a second tab is told, and its session keeps the disk in
memory only. The page requests persistent storage and reports the
answer. Without the file system or the lock (private modes, insecure
contexts) the session is memory-only and the UI says so; export, which
hands the disk as the machine has it between slices (as if powered off
there) to the browser's save as a disk image, works in every session. Storage code is
written against a small directory-and-file interface, tested under Node
against an in-memory implementation that can fail a write, exhaust quota
and roll back to the last flushed bytes.

### 10.3 The worker and the page

The machine runs in one dedicated worker with unshared memory, so the page
needs no cross-origin isolation headers and can be served by any static
host. The worker contains no DOM or canvas code, which keeps the Node host
and the browser host the same program. After a slice it posts the changed
framebuffer rows, one bit per pixel, with at most one frame
unacknowledged; the page expands them and paints. Input arrives as
messages; keys, buttons and relative motion are never coalesced. The
page keeps no event log, so a page session runs under interactive time
and does not replay (8.2).

A mouse or a pen points absolutely: the page sends the pointer's place
over the screen in mouse-sheet pixels (its offset from the canvas over
the scale the screen is shown at, clamped to 768 by 939), and the worker
brings the guest's arrow there by closed loop (`web/pointer.ts`, the
host paragraph of device contract 7.3). The guest's mouse is relative
with its own acceleration, so the run loop reads the arrow and the
mouse words between chunks (`lm_mouse_observe`) and, at each reading
that is current, offers one relative event of 3/8 of the error per
axis, which no speed tier overshoots. A place supersedes a place still
queued; a button change waits until the arrow has reached the place
queued before it, so a click lands where the pointer clicked. The loop
drives only after the pointer moves, so a program that warps the mouse
keeps it there while the pointer rests, and it stops when the arrow is
within a pixel or when readings stop making progress (a mouse sheet
smaller than the screen). When no current reading comes for a few
frames a waiting click no longer waits for the arrow, and the drive
resumes with the next current reading, undoing a warp made meanwhile.
A finger stays relative, a trackpad-like drag that does not hide the
arrow under it.

The page starts the machine by itself as it loads, on the release disk of
the world its World setting names, System 100 by default
([worlds](docs/worlds.md) 3.6), from the best state that applies (11.2): the saved session when one
pairs with the saved disk, else the shipped Listener checkpoint, else
power-on; a notice says which. A worker holds one machine for its life,
so every other start ends the running machine by terminating its worker,
which releases the storage lock and loses only the writes not yet saved,
as closing the tab does, and starts the next in a new worker. Reset,
confirmed, starts a fresh machine on the running machine's disk, its
saved overlay and session discarded before the overlay opens: the release
disk then starts from the shipped Listener checkpoint, a picked disk from
power-on. Boot image asks nothing: the running session is kept as its
last checkpoint. Cold boot, confirmed,
boots the running machine's disk from power-on with its saved changes
kept. Boot image, under Settings, boots a disk file the user picked.

A shared link (`web/share.ts`; docs/things-to-try.md item 29) carries
Lisp code in the page address's fragment, `#run=CODE&system=NAME`, the
code percent-encoded; the browser never sends a fragment to a server,
and the page reads it once as it loads, takes it off the address and
sends it nowhere. The page starts the named system (else the stored one)
unsaved: the worker claims no storage and opens no overlay, so the machine starts as on a disk
with nothing saved, from the shipped Listener checkpoint, keeps its
changes in memory and takes no checkpoints, and the user's saved disk and
session stay as they were; Reset and Cold boot of that session stay
unsaved and discard nothing. A dialog shows the code as text only, and
nothing runs until the user presses Run: the page then types, after its
login, a short one-line list form, as the Demos' Run does, or uploads longer code as
`shared.lisp` and types its LOAD. Cancel starts the user's own session.
Code holding a character no Space Cadet key types is refused, naming it.

A build may also serve Doom (`web/doom.ts`): `make web-release
LM_DOOM=DIR` copies a bundle written by cadr-doom's `tools/web-bundle`
(GPL-2.0-only, not in this repository) to `assets/doom/` with a
`files.json` listing each file the guest loads by name, size and SHA-256.
The page fetches that list as it loads; a 404 means no Doom, and the
Demos panel then shows no entry. Otherwise System 100's Demos show "Doom
(Freedoom's first episode)", whose Run fetches each file and checks it
as the machine's assets are checked, uploads them through the same path
as the Upload command and a shared link's file, and types the LOAD of
`doom.lisp`. The bundle holds the program compiled, as QFASL files
cadr-doom's `tools/compile-qfasl` makes headless at build time, beside
the `.lisp` source of each: `doom.lisp` loads each file without a type,
which System 100's LOAD resolves to the QFASL file, so the guest neither
reads nor compiles the sources. `front.qfasl` holds the front end's
pictures as `front.pic` loads them, saved at build time, so the guest
normally does not decode `front.pic`, which is served as their source
and the fallback. Uploads are bytes; the file server sends
a file whose first two 16-bit elements are the QFASL check as binary.
The list's names are plain file names the page builds paths from, never
paths; the licences page lists the files with their notices, each QFASL
file of the program naming the `.lisp` file served beside it as its
source, and `front.qfasl` listed with Freedoom's data.

The worker calls `lm_run` in slices bounded by both the budget and elapsed
time, and yields to its event loop between slices through a
`MessageChannel`, which background tabs do not throttle. It reads the
framebuffer and the overlay and posts events only between slices.

The page fetches the machine's assets, the boot PROM and the T1 module,
and those of the world it starts, its release disk, its Listener
checkpoint and its release pack, each digest-verified against the page's
manifest (section 15). A world's assets are fetched when that world
first starts, and each world's release disk has its own overlay and saved
session ([worlds](docs/worlds.md) 3.6). The Inside view's
function-name table is page material beside them, one per world, not
digest-verified: the worker checks it whole by structure and by the
release disk's digest it records (docs/inside-view.md 3.4). The worker fetches the assets
([`web/assets.ts`](web/assets.ts)): an asset's bytes are bounded by the
manifest's size and checked against its SHA-256 before any is used, then
kept in the Cache API for offline use, which stores a whole response or
nothing, under a key that carries the digest. A cached copy is checked
again at every use, and one that fails is deleted and fetched again. A
failed fetch or check stops the start with its reason, except the T1
module's, which leaves the machine on T0 with a notice (9.3). A disk
file the user picks replaces the release disk. What a world adds to a
running disk, its pack, its function-name table and its texts, goes only
to that world's release disk, recognised by the SHA-256 of its image, so
a picked disk that is no world's release image runs with a peer that
serves no pack and with texts that name no world
([worlds](docs/worlds.md) 3.6). A picked disk's overlay is a separate
directory whose header records the file's SHA-256, so neither disk's
changes are ever applied to the other; another file finds an overlay
made for another disk and runs without saving, as any mismatch does,
until the user resets it. The pack is fetched on demand: its index
first, pinned by the manifest's digest, then each file when the guest
reads it, verified against the index
([`chaosnet-peer.md`](docs/chaosnet-peer.md) 6.5). A missing T1 module
means the machine runs T0, as does a page whose URL carries the `tier=0`
query parameter; a missing checkpoint means a cold boot. The page never
stays blank: error handlers are installed before any module loads, and
every failure, in page or worker, ends in one function that shows what
happened, including that the machine is running T0. Browser tests drive
the page through a test hook that exists only when the page's URL
carries the `test-hook` query parameter: it reports the page's status,
the keys and buttons the guest holds and the SHA-256 of the screen in
the PBM form `lm boot --screen` writes (or of a band of its rows), and
it injects keys and mouse events through the page's own input. It is a
property of the page's window, so only script on the page's origin
reaches it, and it grants that script nothing it could not already do
through the document.

The page's Inside view shows the running machine read-only: the Lisp
function running, the microcode's activity, registers, memory, the
garbage collector and speed ([the Inside view](docs/inside-view.md)).

## 11. Files, network and persistence

### 11.1 Files and network

The release band does not contain the local file system, and the release
loads it only through a Chaosnet file server (E11). The first release
therefore includes a virtual Chaosnet: an in-process switch connecting the
machine's Chaosnet interface to a host-side peer that answers as the
site's system host, MIT-OZ for System 100: its file server for the FILE
protocol the guest already speaks, and its time server
([`chaosnet-peer.md`](docs/chaosnet-peer.md)). The interface's address is
that of the site the disk's pack name selects, and the peer's address and
time zone are that site's, so each world meets the hosts its band was
saved with ([worlds](docs/worlds.md) 3.3). Through it the guest loads `LOCAL-FILE`,
initialises the disk's `FILE` partition once and keeps its files there, so
they persist with the overlay; a band saved with the file system loaded,
in a free `LOD` partition, avoids loading it at each cold boot. In the
reference, the loaded file system formats `FILE`, writes and reads a
file, and reads it again after a cold boot (E11 part 3).

Getting files in and out uses the same peer, and so does building a
world from sources, which reads them from the release tree on the peer
and writes what it compiles to the local file system in `FILE` (plan
S7.3). It is a network endpoint, not Lisp semantics. It serves the release
tree read-only as the system host, from a pack whose entries are named by
the guest's own paths (`/tree/...` for System 100), and the files the
user uploads, read-only. A peer with no pack still answers the time and
serves uploads and downloads. It accepts writes only into one download directory, whose
files reach the host only through the user: a question in the page, or
an output directory named on `lm`'s command line
([`chaosnet-peer.md`](docs/chaosnet-peer.md) 6.3, 6.4). No packets leave the process; a relay to real
Chaosnet is out of scope. Without a peer the interface is isolated:
transmissions complete and are dropped, and the boot asks for the date.
A machine whose interface holds an address no site has, which only a
state image can give it, runs so.

The time service answers the host's clock in interactive mode. In
deterministic mode it answers the configured start time plus the virtual
seconds elapsed, never the host clock, and with no start time configured
it does not answer. Differential runs against the reference do not compute
the answer: both engines receive the TIME answer the oracle's event log
records, at the boundary it records, as an input replayed like a key.

### 11.2 Persistence

The disk overlay is the durable state: a session ends, and the next one
cold boots the same disk, as on the real machine. Original disk bytes are
never overwritten; reset and export are explicit.

A host checkpoint is an optional faster resume. It does not copy the disk:
it records the overlay's identifier and write generation, and loading
refuses on any mismatch and cold boots instead. It is written as a new
generation and becomes current by one atomic record update; the machine
keeps running if the save fails. Timeouts around a save count time the
worker was awake, because a frozen background tab otherwise expires them.
The worker checkpoints a running machine two minutes after the last
checkpoint, and sooner once the guest has written to the disk and the
disk has then stayed unchanged for five seconds, so a file saved in the
local file system survives a reload; a disk that keeps changing, as
under the collector, waits for the two minutes. A machine whose disk is
ahead of the saved overlay before its first slice, which only the
shipped checkpoint's is (its image holds the blocks its build wrote), is
checkpointed then, so the pass that saves those blocks is that
checkpoint's and a reload after an ordinary session resumes it (a tab
that ends between the pass and the image's write still leaves the disk
without a checkpoint; docs/compatibility.md). All three are taken alike:
paired with the overlay's write-behind pass, reported to the page when
not stored, and not taken once the saved disk has stopped. The page
also saves the session itself (`web/autosuspend.ts`): the worker holds
the machine, running no slices, while it takes the checkpoint, so the state
stored is the state held. Whether the machine stays held afterwards has
one owner on the page, the session, in one of three states: idle, saving
(then held, or then running on) or held, by Pause or by the hidden tab.
Hiding the tab saves a machine worth keeping (one the user typed into or
clicked, or one resumed) and lets it run on. Suspend when hidden, a
Settings switch, holds it while the tab stays hidden: on by default on
phones and tablets, which discard hidden tabs, holding at once there;
off by default elsewhere, holding after 30 seconds hidden. Pause in the
command bar holds it until Continue, or the user's key or click on the
screen; Pause during a hide's save or hold makes it Pause's. The
machine stays held only when its checkpoint is stored; a save that is
not stored releases it, and one the core refused is tried again a few
times while the tab stays hidden. Continuing leaves the stored checkpoint
as the resume point until the next one supersedes it, and a disk write
after it keeps it from loading. Closing the page while a machine worth
keeping runs unsaved asks the browser's question; a user who stays is
offered Pause.

Each checkpoint also writes an advisory session record, which names what
the session descends from (the shipped checkpoint's digest, or power-on) and when it was saved, so a page that resumes the session
says so on its status line, with the date, and says when an older
version of the page made it; the record never decides whether the image
loads.

The page ships, for each world that has one, a checkpoint of its release
disk taken at an idle Listener (decision O8; the event log and boundary
are the world record's, [worlds](docs/worlds.md) 3.6), produced by the headless engine at build time and tied to
the base image, PROM and control-store digests. It is used only for a disk
with no overlay, and a cold boot is always offered. It is a startup
shortcut and satisfies no gate. Without it every start is a cold boot,
about 205 s at T0's target.

System 100's build session types, after the date, `(si:setup-cpt)` and Return
at the Listener, so the checkpoint holds TV mode bits 3 and 2: the frame
interrupt is enabled, the microcode tracks the mouse at every frame of
an idle Listener, and the screen is black on white, with nothing for
the user to type (device contract 7.3, 8.2, 8.3). The keys are the ones
the reference recorded for the pointer session
(`tests/fixtures/100/pointer-session.events`); after the form's value is
printed the build types `(progn (send terminal-io ':clear-screen) (print-herald) (values))`
and Return, which clears the Listener's window, prints the boot banner
and returns no value, so the Listener the page shows first holds only
the banner. The build's log is
`tests/fixtures/100/listener-checkpoint.events`. A cold boot starts from
power-on without them: it shows white on black and tracks the mouse
only at disk completions until `(si:setup-cpt)` runs. The page's cold
boot of System 100's release disk ends as the build does: with the peer attached,
once the boot has had the boundaries the build gives it to reach the
Listener, the page types `(si:setup-cpt)` and Return, the same banner form and
Return, then the automatic login (`web/login.ts`; docs/compatibility.md,
The display and the mouse after a cold boot).

Since saved time does not pass for the guest (8.2), a resumed image's time
of day is behind by the time it spent saved, unless the guest asks the
time server again. The shipped checkpoint is built with no peer, so its
time of day is the date its build types at the cold boot's prompt (the
reference's recorded session, 2 December 1986 at noon) plus its few
minutes of virtual time.
Whether System 100 asks again is unverified; resuming the checkpoint with
the time peer attached settles it. Until then, and if it does not ask, a
cold boot is the way to a correct time of day.

## 12. Repository and build

```
include/lm/      public headers
src/cadr/        the emulated machine: processor step, fetch source, decode
                 cache, ALU and functional units, physical store and bus
                 access, the device models (disk controller, TV, I/O board,
                 Chaosnet, bus interface), power-on and the run loop
src/core/        word utilities, sha256, the event log, the object walker,
                 version
src/aot/         Wasm emitter (linked into lm only)
src/image/       disk label, band reader, state image, the attached disk
                 image's whole-block access and copy-on-write overlay
src/peer/        the Chaosnet peer and the release pack's store
                 (docs/chaosnet-peer.md)
src/isa/         macroinstruction decoder and disassembler (lm disasm, census)
src/host/        native host; wasm exports
profiles/        sites.json: the sites (docs/worlds.md)
profiles/100/    extractors and tables (the one set); System 100's
                 world.json, sources.lock and evidence notes
profiles/304/    System 304's world.json, sources.lock and evidence notes
reference/       usim fork pin, build and run scripts (the fork is a separate repository)
tools/           lm CLI, uasm, trace compare, fixture builder (Ruby and C)
tests/           unit, vectors, fixture, differential, fuzz, browser
web/             worker, storage, canvas, input, UI (TypeScript)
docs/            contracts, compatibility, per-feature designs
```

`tests/fixtures` holds the boot PROM and the `MCR1` control-store and
dispatch-memory contents as AGPL data with their notice and `sources.lock`
digests (decision O2), so every fixture and boot test runs from a clean
checkout.

One Makefile builds the native binary, the sanitizer and fuzz variants and
the Wasm32 core (Clang, freestanding). Ruby 3.2+ runs extractors,
generators and test harnesses. Node runs the Wasm core and the T1 module
headlessly. `wasm-tools` validates emitted modules. The build checks that
sources are ASCII, that generated files are up to date, that the Wasm core
imports exactly the declared host functions, that two clean builds and two
T1 module builds are byte-identical, and that every seeded failure is
caught (`check-seeded`). `docs/build.md` gives the commands and a table of
which tests to run for a change in each area, including which need the
microload.

CLI: `lm label`, `lm band`, `lm disasm`, `lm census`, `lm boot`, `lm run`,
`lm dev trace`, `lm compare`, `lm state`, `lm fixture`, `lm dev compile`.

Per-feature design documents in `docs/`:
[`microcode-engine.md`](docs/microcode-engine.md) (the engine design these
sections summarise), `machine-contract.md` (the hardware facts of the step),
[`state-contract.md`](docs/state-contract.md),
[`device-contract.md`](docs/device-contract.md),
[`band-format.md`](docs/band-format.md),
[`lockstep.md`](docs/lockstep.md),
[`micro-record.md`](docs/micro-record.md), [`fixtures.md`](docs/fixtures.md),
[`chaosnet-peer.md`](docs/chaosnet-peer.md) (the time and file peer on the
virtual Chaosnet),
[`reference.md`](docs/reference.md),
[`compatibility.md`](docs/compatibility.md),
[`profile-datalog.md`](docs/profile-datalog.md),
[`strata-trial.md`](docs/strata-trial.md) (the Strata trial: the record of
how Strata was chosen as the profile tables' Datalog engine),
[`lm.md`](docs/lm.md) (the native `lm` tool),
[`worlds.md`](docs/worlds.md) (a second world, System 304, beside
System 100),
[`build.md`](docs/build.md). T1 and T2 each get a design document before
they are built.

## 13. Verification

### 13.1 Lockstep differential

The adapter is part of the project's `usim` fork, built at the commit
`reference/usim.pin` names. At every macroinstruction boundary, the
execution of the DISPATCH through the opcode table (E3), it records the
PC, the halfword fetched (`inst`), the stack pointer, top of stack, frame
pointer and the DISPATCH's micro-PC (`upc`), folds the PC, stack pointer,
top of stack and frame pointer into a rolling digest, and logs every externally caused event with its boundary count (E14). On
request it writes a version 3 state image, or a micro record of every
step in a window of boundaries ([engine](docs/microcode-engine.md) 7).

`lm run --replay` consumes the event log and computes the same digest.
`lm compare` runs T0 from a state image against the reference's trace,
checks the records and digests at intervals and reports the bracket a divergence lies in;
`lm dev trace --micro` and the adapter's micro record locate it to the first
differing step. At a checkpoint the whole image is compared bit for bit,
device record, OPC registers and `steps` included: the oracle counts
steps as T0 does (H1). A field is excluded only by name, with evidence that the oracle
does not model that hardware. [The lockstep design](docs/lockstep.md)
defines the commands, the record, the digest and the narrowing; under
this design `upc` is the DISPATCH's address and is compared (engine 7.1).

A divergence is located mechanically, diagnosed by the specification role
from the microcode and the documents, and fixed by the implementation role
from a failing vector and a cited fact (engine 4.4).

Agreement between T0 and a faster tier is tested separately and proves
only that the tier preserves T0.

### 13.2 Tests

Each passing case is paired with a seeded failure: a build or input in
which one named thing is wrong, under which the same test must fail. A seed
proves the code under test ran and that the comparison can see the
difference. The cases and their seeds are
[engine](docs/microcode-engine.md) section 12:

- **Processor:** the ALU, byte and Q paths, sequencing, memory cycles and
  the map, delayed effects, the fetch source and the microload record,
  against the experiment vectors.
- **Images:** a run cut after every step, saved and loaded between, ends in
  the uncut run's state; every reader rule has a rejected sample.
- **Census:** every control-store word of the PROM and `MCR1` is
  classified by form, giving a diffable list of what the microload uses.
- **Devices:** each register, the disk transfer's bounds, each interrupt,
  bus reset.
- **Fixtures:** windows of the reference's run with the whole exit image
  compared (`docs/fixtures.md`).
- **Boot and system:** from power-on to the Listener in lockstep; the error
  handler, forced collection, Zmacs, `DISK-SAVE` and reboot, the window
  system. These exercise microcode, not runtime code, and run in lockstep
  where the session is deterministic.
- **Tiers:** T0 and each tier equal at every boundary, failing unless the
  steps under test ran in the tier; guard failures, generation changes and
  module key mismatches.
- **Untrusted input:** libFuzzer under ASan and UBSan with finite limits
  over the state image reader, the label and band readers, T0 run from
  arbitrary control store and state, the emitter over random control-store
  contents (it emits a module that validates, or refuses), and the loader of engine
  5.3 if H9a calls for it.

Fixtures are small state images extracted from the reference with recorded
provenance; a fixture omits the control store and dispatch memory only
when they are the committed `MCR1` contents. Synthetic cases cover what the
reference cannot reach.

Browser tests drive the page through its test hook (10.3) with
Playwright (`playwright-core`, pinned in `web/package.json`), which drives
Chromium over the DevTools protocol and Firefox and WebKit over its own,
so one test runs in all three engines; E13 measured the same browsers. It
is a development tool: never bundled or shipped, its browsers kept in
Playwright's cache outside the repository. A test serves the release tree
from 127.0.0.1 and aborts any request to another origin. The G3 workload
subset compares the screen above the who-line, after each step, with
`lm boot`'s after the same keys from the same checkpoint; the who-line is
left out because its clock follows the host. Its first steps type through
the browser's own keyboard events, so the key map from
`KeyboardEvent.code` to Space Cadet keys is checked end to end, and the
rest through the hook. Playwright does not hide a page,
so the hidden page's path (the checkpoint on hiding and Suspend when
hidden) is tested under Node; a browser test types into the machine,
pauses it and reloads the page, which asks no question and resumes the
paused session.

### 13.3 Performance

Measured on the same recorded workloads, interleaved, medians reported,
native and Wasm: usim, T0, T1 and T2. Reported:
steps and macroinstructions per second, time to the Listener, memory,
input latency, and for T1 and T2 the build time, module size and time to
instantiate. Reports go to the results repository and are cited by path
and commit.

For scale: a CADR runs at most 5.56 M steps per second (its nominal
180 ns microcycle, ignoring the ILONG bit and memory waits:
[cycle time](profiles/100/evidence/cycle-time.md)), about 0.15 M
macroinstructions per second on the boot workload. usim, a plain C
microinstruction interpreter, ran the deterministic boot to boundary
200,000,000 at 39.9 M steps per second natively and 36.0 M in Wasm under
V8, about 1.0 M macroinstructions per second at 36.9 steps each, on one
host ([engine](docs/microcode-engine.md) 1.2). Engine section 11.5 gives
the provisional targets, about 150 M steps per second for T1 and about
10 M macroinstructions per second for T2 on macrocode-bound workloads,
and the rule by which each tier lands or stays off. A micro-PC profile of the boot by phase (H13) comes first,
because a boot that mostly waits on virtual time is shortened by a
checkpoint, not by a faster tier.

## 14. Security

Disks, bands, the microload, state images and compiled modules are
untrusted until checked.

* Guest addresses reach host memory only through the bus access, which
  checks every physical address, and through internal memories whose
  indexes cannot leave them (4.1).
* The microload is executed, not parsed: any 48-bit word is a defined step
  or a stop, so a hostile microload computes only over the machine's own
  arrays. A fuzz target runs T0 from arbitrary control store and state.
* The PROM image is accepted only when its size and SHA-256 are the
  profile's, checked before it is parsed. The loader of engine 5.3, if
  H9a calls for it, parses the disk's microload and is fuzzed.
* The state image reader validates every length, range and device buffer
  index before use and is fuzzed. Disk transfers check every block against
  the label's geometry and every CCW against configured memory.
* A compiled module shares the core's memory, so it is trusted as the core
  is: the host bounds the asset's size before it reads it into memory and
  instantiates it only as the page's own asset after its bytes match the
  pinned digest, and the core enters it only under the key
  check (9.3). A user can supply a disk, never a module. The emitter
  initialises every byte it emits and emits no store except to a field of
  the machine structure at a fixed offset or a constant or masked index
  into an internal memory, never the fetch source, or through an
  operation call. A fuzz target runs the emitter over random control-store
  contents and validates every module it emits with `wasm-tools validate`.
* The guest has no host capabilities: no URL, path, LAN or host file
  access exists below the device registers. The file peer serves only the
  release tree and the user's uploads, accepts writes only into its
  download directory, never writes a host file itself, and rejects
  traversal. No
  telemetry.
* Limits: configured memory, disk size, overlay capacity, state-image
  size, slice budget, compiled-module size; each has a test that reaches
  it.

The page is static files with content-hashed names and a manifest of
digests; a deploy keeps the previous deploy's files so open tabs keep
working. Its content security policy permits Wasm compilation, which the
core and the T1 module both need. There is no service worker: a cached
shell serves stale pages, and the disk asset is kept locally after its
first fetch.

## 15. Licensing and distribution

Project-owned code is MIT. The System 100 release declares AGPLv3-or-later
for everything in it [4]; `muir-sys` and `muir-sim` are AGPLv3-or-later
[9]. System 304's disk and its sources, the `sys` `system-304` check-in
and the amssite site files, are taken under the same terms by the owner's
determination: LM-3 has published no licence statement for them, and
their lock entries and the licences page say so
([worlds](docs/worlds.md) 3.5). Consequences:

- The runtime is built clean-room, in two roles
  ([engine](docs/microcode-engine.md) 4.1, 4.4). The specification role
  reads each world's pinned sources, the CADR hardware documents and usim's source
  (excluding `udiss.c`, `defmic*`, `qcom*`, `unfasl*` and `chaos/`) and
  writes the profile tables and prose contracts: facts with citations and
  no source text. The implementation role works from those alone. It does
  not read any world's sources, the oracle code, or the microcode's
  source, listings or symbol files; it uses the addresses and names the
  profile tables record as cited facts, and it may see microcode words a
  run executed, as data. Diagnosing a divergence is specification-role
  work. No usim code is imported.
- The `usim` fork, adapter included, is under `usim`'s licence in its own
  repository and is never linked with the runtime.
- Bands, disks and sources are data and are not committed, except the boot
  PROM and the `MCR1` control-store and dispatch-memory contents, committed
  under `tests/fixtures` as AGPL data with their notice and `sources.lock`
  digests. Build products such as the T1 module are never committed.
  Everything else is fetched by an explicit tool step against each
  world's `profiles/<world>/sources.lock` (URL, digest or check-in hash,
  licence, role).
- The public page ships separate, digest-verified assets, each with
  the AGPL notice and corresponding source. Two are the machine's, one
  each for every world: the boot PROM and the T1 module (with the emitter
  at the commit that built it). Three are a world's, one each per world:
  its release disk, its Listener checkpoint (with
  `tools/build-listener-checkpoint` and its event log at the commit that
  built it) and its release pack (with the world's source archive and
  the pack builder at the commit that built it). A pack is the release
  tree the file peer serves; the page fetches it on demand and verifies
  it file by file. Every world with a record ships: the manifest
  generator fails on a record whose lock leaves a licence empty
  ([worlds](docs/worlds.md) 3.5). Nothing else is bundled without review. The MIT
  runtime and the AGPL worlds are distributed side by side as separate
  works. A user-supplied disk is also accepted.
- The page serves the corresponding source itself, one archive per world
  beside the assets. System 304's is `sys-304-0.tar.gz`, which the
  project builds reproducibly from the two pinned check-ins and pins by
  SHA-256 ([worlds](docs/worlds.md) 3.5); it is the corresponding source
  of that world's disk, checkpoint and pack. The rest of this item is
  System 100's, whose archive also holds the source of the two machine
  assets: the release's source
  archive `sys-100-0.tar.gz`, the pinned file unchanged (11191991 bytes,
  SHA-256 `349e5fc0...1b7a2d`, `sources.lock`), at `assets/sys-100-0.tar.gz`
  beside the assets. The asset manifest (`tools/gen-asset-manifest`) gives
  its size and digest, and the release disk's, the boot PROM's and the
  Listener checkpoint's corresponding-source links are that relative path; the upstream URL it
  was pinned from is shown as provenance only, so the page's compliance
  does not depend on a third-party host. The Listener
  checkpoint's, the T1 module's and the release pack's corresponding
  source is the archive with the checkpoint builder, the emitter or the
  pack builder at the commit that built them, as above; the checkpoint's
  notice on the page says so. The published tree is
  `make web-release`'s, which checks the archive, the disk, the checkpoint and T1's module it serves
  against the manifest; the tree of `make web` lacks them and is for
  development only. The archive holds the source of what the page ships:
  - The boot PROM: `sys/ubin/promh.mcr` is the committed fixture byte for
    byte (SHA-256 `2c667f99...4ff3e6`). Its source is
    `sys/ucadr/promh.text`, headed "CADR PROM Microcode" (26750 bytes,
    SHA-256 `305d367e...187072`). The assembler's other outputs
    `promh.sym`, `promh.tbl` and `promh.locs` lie beside the binary in
    `sys/ubin/`, and `sys/io1/promp.lisp` writes PROM-programmer files from
    an assembled PROM.
  - Microcode 323: the release disk's `MCR1` partition (blocks 17-164), from
    which the microload fixtures and the T1 module derive, is
    `sys/ubin/ucadr.mcr` (116736 bytes, SHA-256 `c62169b8...57466e`) with
    the two 16-bit halves of every 32-bit word exchanged, followed by zero
    bytes to the partition's end. Its source is the `UCODE` system of
    `sys/ucadr/ucode.lisp` (SHA-256 `9c971c0f...985aa9`): the 23
    `sys/ucadr/uc-*.lisp` files its `:MICRO-ASSEMBLE` list names
    (`uc-pup` is commented out there; `uc-array-cache.lisp` is not listed).
    The version number 323 is not in these files: assembling a system makes
    the output one version past the existing `SYS: UBIN; UCADR` microcode
    file, or asks for it (`sys/sys/cadrlp.lisp` 457-475).
  - The assembler for both is the `CADR-MICRO-ASSEMBLER` system
    (`sys/sys/sysdcl.lisp` 395-408): `sys/sys/cadrlp.lisp` (SHA-256
    `1e4373d9...b0b848`), `cdmp`, `qwmcr` (which writes the `.mcr` file),
    `io/fread` and `sys2/usymld`, reading `cold/qcom`, `cold/defmic` and
    `sys/cadsym`, all in the archive.
  - The release disk's LOD bands hold System 100.0 worlds; the archive
    holds the world's Lisp sources beside their compiled QFASL files (for
    example `sys/sys/cadrlp.lisp` and `sys/sys/cadrlp.qfasl`).

  That these sources rebuild the shipped binaries is provisional: no run
  has assembled `promh.text` or the `UCODE` system, and which tool and
  inputs built each band on the release disk is not established. The
  experiment that closes the microcode part assembles `promh.text` and the
  `UCODE` system with the `CADR-MICRO-ASSEMBLER` in the release world under
  usim, then compares the outputs byte for byte with the archive's
  binaries. Until it runs, and if it cannot, the archive is the
  corresponding source: it is the release's own source distribution, which
  publishes these sources beside these binaries. The bands have no such
  experiment: a world is a saved, running Lisp image, not a build output
  that a fixed command reproduces, so the archive is their corresponding
  source on the same ground.
- unkernel code is reused only file by file after verifying an
  MIT-compatible licence.

## 16. Risks

| Risk | Response |
|---|---|
| A hardware detail no document gives makes the PROM or microcode diverge | usim's source is a citable fact source; microprogram experiments confirm; lockstep with whole-state comparison finds the first wrong step; the loader of 5.1 covers a PROM-only dependency |
| Facts taken from usim copy its errors, and lockstep cannot see them | Each is marked oracle-only and listed with the schematic sheet that would confirm it |
| The model misses an effect the CADR delays | The pending group lists every one the memo or usim shows; H17 and H18 test them; lockstep finds a missing one |
| A divergence is harder to read than a named unimplemented operation, and the clean-room hand-off slows it | Locating is mechanical; the micro record carries the macroinstruction disassembly beside it; the specification role's output is a small failing vector |
| T0 in Wasm is slower than usim, or T1 gains too little, or an engine cannot instantiate its module | Reported; the checkpoint hides boot time; H16 runs before the emitter is written; the product runs on T0 |
| AGPL data in tests and assets is handled incorrectly | Committed fixtures with provenance; separate assets, notices and corresponding source are a release checklist item |
| The reference's devices differ from the CADR's | A deviation the fork adopts; until then deterministic mode follows the reference and the discrepancy is recorded |
| An idle machine uses a full core | The host policy of 8.2, measured in the browser |
| Only V8 is measured | The measurement runs SpiderMonkey and JavaScriptCore; plan on 1.1 to 1.5 times native until then |

## 17. Rejected alternatives

Recorded so they are not retried without a new reason. The engine's own
are [engine](docs/microcode-engine.md) section 15; the browser-side
entries rest on measurements from the unkernel FreeBSD port [11].

| Alternative | Why not |
|---|---|
| A C runtime that replaces the microcode | It must reproduce every surface Lisp observes from a written contract: some 500 operations with their traps and restarts, a pager and allocator whose table words match the CADR's, restart tokens for the error handler |
| A macroinstruction runtime with the emulator as its fallback | Control would pass between two machines whose states differ in kind, and each hand-off needs every register classified as visible, hidden, derived or dead |
| Shipping usim built for Wasm | It is the oracle, and an engine cannot be checked against itself; it was not written for untrusted input |
| Direct boot to the first macroinstruction | It must derive the map, PDL buffer and SPC stack as well as memory, and saves only the steps before the first macroinstruction |
| A cycle-accurate model | Nothing the guest observes depends on cycle time under virtual time |
| A microcode compiler in the browser | It puts the emitter and its limits in the deployed runtime and makes installation asynchronous; a module built with the page needs one synchronous comparison |
| A second emitter producing native code | Two emitters to keep equivalent; Node runs the Wasm tiers for tests |
| Asyncify or JSPI to suspend the core | The synchronous disk removes the need |
| IndexedDB as the block store | Asynchronous and several times slower; migrating off it later is costly |
| One sparse overlay file | Quota is charged by file length |
| Synchronous file handles under the block store | Opening a handle is asynchronous; an in-memory disk with write-behind has no such case |
| A raw memory dump as the checkpoint | Does not capture the C stack pointer, globals or table, and ties the file to one build |
| Function imports for operations in generated modules | Indirect calls through the table, at indices the core hands over in one vector, keep every module's imports identical |
| Growing the function table per module | A fixed block of stubs needs no growth path and makes stale slots harmless |
| Budget checks at every branch | Measured elsewhere at a large share of module bytes; counting per block bounds the slice equally |
| Shared memory between page and worker | Requires cross-origin isolation headers that static hosts do not set; the framebuffer is small enough to post |
| A canvas owned by the worker | Puts drawing on the machine's thread and makes the worker differ from the Node host |
| A service worker for offline use | Serves stale pages after a deploy |

## 18. References

1. Knight, Moon, Holloway, Steele, *CADR*, AI Memo 528:
   [DSpace 1721.1/5718](https://dspace.mit.edu/handle/1721.1/5718); the
   release carries it as `sys/doc/cadr.text`.
2. The tumbleweed edition of the
   [CADR manual](https://tumbleweed.nu/r/lm-3/uv/cadr.html): bus address
   maps and errata.
3. [CADR schematics](https://tumbleweed.nu/lm-3/schematics.html).
4. LM-3, [System 100.0 release](https://tumbleweed.nu/system-100-0-release/)
   and its README: artifacts, microcode 323, licence, known issues, site
   configuration; its `sys/doc` holds `iob.text`, `disk.text`,
   `paging.text`, `nboot.text` and `mcrdoc.text`.
5. LM-3, [Notes on the Lisp Machine](https://tumbleweed.nu/r/lm-3/uv/lmnotes.html):
   word layout, macrocode, boot notes; incomplete.
6. Stallman, Weinreb, Moon, [Lisp Machine Manual](https://tumbleweed.nu/r/lm-3/uv/chinual.html);
   the Sixth Edition (June 1984) pairs with System 100.
7. Knight, [Lisp Machine Macro-instruction Set](https://bitsavers.org/pdf/mit/cadr/Knight-LISP_Machine_Macro_Instruction_Set-1979.pdf)
   (1979): early; explanatory only.
8. [usim](https://tumbleweed.nu/r/usim/): the reference simulator, forked
   for this project (`docs/reference.md`).
9. [muir-sys](https://github.com/metebalci/muir-sys/tree/cadr) and
   [muir-sim](https://github.com/metebalci/muir-sim): rebuild guide and a
   second CADR simulator.
10. [WebAssembly JS API](https://webassembly.github.io/spec/js-api/) and the
    [origin private file system](https://developer.mozilla.org/en-US/docs/Web/API/File_System_API/Origin_private_file_system).
11. [unkernel](https://github.com/pithings/unkernel): architectural
    precedent.
