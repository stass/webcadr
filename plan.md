# webcadr implementation plan

**Companions:** the [design specification](design.md) and the
[microcode engine design](docs/microcode-engine.md). A reference such as
`design 10.2` points to a section of the design specification, `engine
4.4` to a section of the engine design; `H5` to the engine's register
(engine 4.5); `O1` to its decisions (engine 14); `E7` to the evidence note
`profiles/100/evidence/E7.md`.

## 1. Strategy

1. **Evidence before code.** Stage S0 pins the release, builds the oracle
   and closes the evidence its packages can close: the E experiments, the
   hardware facts of `profiles/100/strata/cadr.dl` and the H experiments that
   need only the oracle. Each S2 package starts from the contract sections
   and experiment vectors it names. A fact still marked unverified is
   implemented as the table states; when its experiment cannot settle it,
   the default in engine 4.5 applies. S1 packages whose inputs are already
   in profile tables run beside S0.
2. **Boot is the spine.** T0 boots from power-on and runs in lockstep with
   the oracle, which executes the same PROM and microcode. The first
   divergence is always the next piece of work. Locating it is mechanical;
   diagnosing it is specification-role work that ends in a vector which
   fails on the engine; fixing it is implementation-role work from that
   vector alone (engine 4.4).
3. **T0 first, complete before fast.** Every gate up to G4 is passed by
   T0 with no compiled tier, and `--tier=0` stays supported at every
   stage. A faster tier lands only if it meets its measured threshold
   (engine 11.5); otherwise it stays off and the result is reported.
4. **Small packages.** Each package is one reviewed commit that one agent
   finishes in roughly 50 to 100 tool calls. A package that is too large
   for that is split, and the parts carry a letter suffix (S0.12a). A
   repeated pair carries `s` for its specification-role half and `i` for
   its implementation-role half (S3.5s, S3.5i). Packages marked
   *(repeat)* recur until their stage gate passes; packages marked
   *(conditional)* run only when the condition they name holds.
5. **The macroinstruction interpreter is deleted first.** S2.0a tags the
   last commit that builds it and deletes it with everything only it uses,
   before any engine or version 3 code is written (O1). The tree then has
   one image codec and one memory layer throughout, and each is rewritten
   in place by the package that changes it: S2.3a turns the state image
   reader and writer, in C and in Ruby, from version 2's sections to
   version 3's, and S2.13 turns the physical store into the bus access.
   No code reads a version 2 image after S2.3a.

No time estimates are given. The effort is dominated by the number of
divergences the lockstep boot finds, which is unknown until S3 runs.

```mermaid
flowchart LR
    D[S2.0 Interpreter deleted] --> S2[S2 Processor]
    D -. S0.14a .-> S0[S0 Evidence and oracle]
    S0 --> S2
    S1[S1 Foundations] --> S2
    S2 -- G1p --> S3[S3 Boot to Listener]
    S3 --> S4[S4 Whole system]
    S3 -- G2w --> S5[S5 Browser]
    S4 -- G3 --> S5
    S3 -. measurement from G2 .-> S6[S6 Speed]
    S4 --> S6
    S5 --> S7[S7 Self-hosting and release]
    S6 --> S7
```

| Gate | Observable result | Does not establish |
|---|---|---|
| G0 | Reference boots reproducibly; deterministic trace and state export; the E register closed or defaulted | Anything about our engine |
| G1p | T0 runs the boot PROM from power-on to its exit in micro-record lockstep with the oracle: every step's upc and recorded state equal, natively | Anything past the PROM |
| G1 | T0 reproduces every experiment vector of S0.15d to S0.15g and runs every regenerated fixture window to an equal exit image; the census finds no unhandled form | A boot |
| G2 | Native: the boot of `LOD2` from power-on reaches the Listener and runs a scripted session in lockstep, with whole images equal at checkpoints; ASan and UBSan once on the integrated tree | Error handling, collection, saving, Wasm |
| G2w | The Wasm core under Node runs the G2 replay with equal digests and an equal final image | A browser host |
| G3 | Native workstation: window system, Zmacs, compiler, error handler, forced collection, local files, `DISK-SAVE` and reboot | Browser, speed |
| G4 | The same in a browser with a persistent disk | Faster tiers |
| G5 | Measured tiers: each lands or stays off by engine 11.5's rule; all G3 behaviour holds with every landed tier on | Any speed beyond the measurement |
| G6 | World rebuilt from sources and saved; reproducible build; release | Other profiles |

**Roles.** *Spec* is the specification role, *Impl* the implementation
role, as `CLAUDE.md` defines them; section 6 gives the working rules.
*Coord* is the coordinating session, which runs the sanitizer and fuzz
suites. The *Needs* column lists the packages a package depends on.

## 2. S0: evidence and oracle

**Goal:** a reproducible reference and a profile built from the pinned
release, with every experiment E1-E15 answered or explicitly defaulted, and
the hardware facts and H experiments the processor is built from.

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S0.1 | `tools/fetch`: download release artifacts into scratch storage, verify digests, write `profiles/100/sources.lock` (URL, SHA-256, size, license, role) | Spec | | A clean machine fetches and verifies with one command; nothing fetched is committed |
| S0.2 | Build the pinned `usim` fork (`reference/usim.pin`) with a script; boot to the Listener; record configuration and the README's known issue | Spec | S0.1 | Boot reproduced on a second checkout; `docs/reference.md` gives the commands |
| S0.3 | Source map: locate the constants, microcode, symbol table, error table, disassembler, compiler back end, cold-load, GC, pager, disk and device files in the release | Spec | S0.1 | `docs/source-map.md` lists path, digest and role for each |
| S0.4 | Profile extractors for `word`, `isa`, `misc`, `fef` (E1, E2) | Spec | S0.3 | Tables generated with citations; Minitest covers the reader on fixture snippets |
| S0.5 | Profile extractors for `frame`, `sg`, `layout`, `ucode`, `io`, `disk` (E9, E15) | Spec | S0.3 | Same; unknown fields are marked `unverified` with the confirming experiment |
| S0.6 | Trace adapter: macroinstruction boundary, rolling digest, event log (E3, E14) | Spec | S0.2 | Two runs of the same boot give identical digests; nondeterministic inputs are all in the log |
| S0.7 | State export: adapter writes a version 2 state image with the stack buffer flushed; Ruby reader validates it | Spec | S0.6 | Export at the first macroinstruction and at an idle Listener; re-import into `usim` not required |
| S0.8 | Experiments E4, E5, E6: paging visibility, disk synchrony, boot sequence | Spec | S0.7 | A short evidence note per experiment in `profiles/100/evidence/` |
| S0.9 | Experiments E7, E8, E10: trap and restart addresses, GC split, number formats | Spec | S0.7 | Same |
| S0.10 | Experiments E11, E12: local file system, device interrupt paths | Spec | S0.7 | Same |
| S0.11 | Primitive inventory: every miscellaneous instruction and microcode entry, with call counts from a traced boot and Listener session | Spec | S0.4, S0.6 | Catalog rows exist with status `unverified` or `specified`; a frequency-ordered list |
| S0.12a | `profiles/100/strata/cadr.dl`, part 1, and its rules and tests: the microinstruction word and its four classes with every field, functional sources and destinations, the output bus and Q controls, the ALU functions and the multiply and divide steps, byte modes and the mask rule, JUMP conditions and transfer types, DISPATCH and dispatch memory, POPJ, OA modification, the SPC stack, the PDL buffer, OPC, the instruction stream | Spec | S0.3 | Every fact cites a memo section, schematic sheet, release file, or usim file and line; Minitest covers the extractor; where usim and the documents disagree, the entry records it (engine 4.2); unverified entries name their H experiment and default |
| S0.12b | `cadr.dl`, part 2: the microload file format, the map, memory cycles, the bus map, interrupt control. Device register addresses and layouts belong to `io.dl` (S2.2) | Spec | S0.12a | Same; a fact whose only source is usim is marked oracle-only |
| S0.13 | The PROM image and the `MCR1` control-store and dispatch-memory contents committed under `tests/fixtures` with the AGPL notice and their `sources.lock` digests (O2); the microload census over both (H12); `docs/build.md` says which tests need them | Spec | S0.12b | `make check` verifies the fixtures' digests; a sorted, diffable report of forms by count lists every word outside engine 3.3's forms by address |
| S0.14a | `docs/state-contract.md` rewritten: the elements of engine 3.1 with their widths, the framing and reader rules stated in full, the version 3 sections and the CPU record (engine 6.2) | Spec | S0.12a, S0.12b, S2.0b | Reviewed against engine 3.1 and 6.2; every reader rule names the sample that S2.3a's readers must reject |
| S0.14b | Fork: the version 3 export (engine 7.5, change 1) | Spec | S0.14a, S2.3a | An export at the first macroinstruction validates with `tools/state-image`; two runs give identical output |
| S0.14c | Fork: the S0.7 images exported again in version 3; `docs/reference.md` describes the fork's changes | Spec | S0.14b, S2.10 | Two runs give identical output; the exports validate |
| S0.15a | `tools/uasm`: assemble a microprogram into a microload in the format `cadr.dl` records | Impl | S0.12b | Minitest encodes every field of every instruction class as `cadr.dl` states; a written microload reads back to the same words |
| S0.15b | Scratch-disk builder: a copy of the release disk carrying a microload in an empty partition (`MCR2` to `MCR8`) that the label names current; a trivial microprogram booted on the oracle to its end address (engine 4.3) | Spec | S0.14b, S0.15a, S2.10 | The trivial program's result words come back in the export, or the PROM is shown not to load it |
| S0.15c | *(conditional: the PROM does not load S0.15b's microload)* Fork: an option that loads a microload file in place of the PROM's load; S0.15d to S0.15g then run on it | Spec | S0.15b | The trivial program reaches its end address from the file; two runs give identical output |
| S0.15d | Experiments H2, H3, H4: ALU, multiply and divide steps, Q, BYTE | Spec | S0.12a, S0.15b | One evidence note and one vector set (source, assembled words, result words) per experiment; `cadr.dl` and engine 4.5 updated in place |
| S0.15e | Experiment H5: calls, returns, DISPATCH and POPJ, the control-store write, OA | Spec | S0.15b | Same |
| S0.15f | Experiments H6a to H6d and H7: memory cycles, refused cycles, map bits, nonexistent memory, need-fetch | Spec | S0.12b, S0.15b | Same |
| S0.15g | Experiments H8 and H17: interrupt conditions, the instruction-stream advance after a main-loop return | Spec | S0.12b, S0.15b | Same |
| S0.16a | H1 and H13, the oracle's side: the cumulative count at each boundary over the boot and the count at boundary 1 | Spec | S2.10 | Evidence notes; T0's side of H1 is compared in every S3 lockstep run and closed in S3.9; H13's profile is S6.1 |
| S0.16b | H9a to H9c: the PROM image format, reset and boot-signal facts, the fetch after PROM-disable; the `MCR1` microload record in the `ucode` table (engine 3.6) | Spec | S0.13, S2.10 | Evidence notes; the `ucode` table holds the record keyed by the digest of the committed `MCR1` contents, its boundary address and registers cited; the comparison at the PROM's exit is G1p |
| S0.16c | H20: where the boot character is held, which code reads it and what a boot that keeps the world clears, from `iob.text`, `nboot.text`, the I/O board schematic and the microcode's boot entry | Spec | S0.3 | Evidence note; the warm-boot comparison is S4.6, and without it the default of engine 4.5 applies |

**Gate G0.** If E3 or E14 fall back, section 1's lockstep method is revised
before the engine packages of S2 start.

## 3. S1: foundations

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S1.1 | Build scaffold: Makefile, native and Wasm32 targets (stack placed first), ASan/UBSan variant, test runner, checks for ASCII, generated files, the Wasm import list and build reproducibility, CI on Ruby 3.2 | Impl | | `make check` runs an empty suite in all variants; `docs/build.md` lists the commands and a per-area table of which tests a change needs |
| S1.2 | Words: `lm_q_t`, field accessors, fixnum conversion, generated from the `word` table | Impl | S0.4, S1.1 | Tests cover every datatype and CDR code and the fixnum boundaries |
| S1.3 | Disk label and band reader; `lm label` | Impl | S0.5, S1.1 | Reads the release disk; rejects truncated, oversized and inconsistent labels; libFuzzer target |
| S1.4 | Physical store, `xlate`, the five funnel accesses without pager or transport | Impl | S1.2 | Unit tests for hit, miss, device and out-of-range paths; the store routine is the only writer |
| S1.5 | State image reader and writer in C | Impl | S0.7, S1.2 | Round-trips the S0.7 exports; fuzz target; malformed images rejected |
| S1.6 | FEF validation and decoder; `lm disasm` | Impl | S0.4, S1.2 | Exhaustive 65,536-encoding classification test; disassembly equals the guest's on a corpus exported in S0 |
| S1.7 | Linking spike (E13): a hand-emitted module imports core memory and one core function, is installed over a reserved stub slot of the core's table and called from C, in Node and three browsers; synchronous compile time, first-call time and memory after eviction measured against module size | Impl | S1.1 | Evidence note E13 written. The spike code is not kept |
| S1.8 | FEF census: walk the compiled-code areas of `LOD2`, classify every instruction word against the catalog, report forms and miscellaneous numbers by count, and the header type of every FEF header word | Impl | S0.11, S1.3, S1.6 | A sorted text report, diffable between runs |

## 4. S2 to S7

### S2: the processor

S2.0a and S2.0b need no S0 package and come first. The machine contract
(S2.1a, S2.1b) is written from `cadr.dl` as it stands, and the first
milestone is G1p: T0 executes the boot PROM from power-on to its exit in
step-by-step agreement with the oracle's micro record. S0.14a waits for
S2.0b, and S0.14b for S2.3a, whose readers validate the fork's version 3
exports. From S2.3b on, every vector and fixture an S2 package passes also
runs under the cut-at-every-step harness: the run is cut after each step,
saved and loaded, and ends in the uncut run's state (engine 12).

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S2.0a | O1: the git tag `macro-interpreter` on the last commit that builds the macroinstruction interpreter; then the interpreter deleted: `src/core/interp.c`, `op_*.c`, `numbers.c`, `alloc.c`, `pager.c`, `pager_disk.c`, `region.c`, `boot_entry.c`, `a_memory.c` and `src/image/boot.c`, with their unit tests and fuzz targets, the committed version 2 fixture windows and their runners, the `lm` commands that drive the interpreter, the generators and tools only it uses, the device code only its operations call, and the physical store's paths only it reaches; `docs/build.md` follows. Kept (engine A.2): the disk label and band reader, `src/isa` as tool code, the disk transfer and overlay, the state image framing and its version 2 sections in C and Ruby until S2.3a, the physical store under the kept device paths, the device code S3.1 to S3.3 rewrite, the Wasm host exports, the `lm` CLI with `label`, `band`, `disasm` and `census`, and the lockstep comparison library (`lm compare` returns in S2.7c), and `src/core/pht.c`, which stays until S2.6a removes it because `lm_load` reaches `lm_pht_search` through `localp_derived` and `lm_mem_peek`, the Ruby tools and extractors, the fuzz and seed harnesses of kept parsers | Impl | | `make check-dev` passes at the tagged commit and after the deletion; no source, build file or test names a removed file |
| S2.0b | The eight contracts (instruction, numbers, callee, nonlocal exit, stack group, allocator, pager, boot) moved to `docs/microcode-notes/`, each headed by one line saying it specifies no code and that microcode 323 implements what it describes (O1); links to them follow. The parts of `docs/state-contract.md`, `device-contract.md`, `lockstep.md`, `fixtures.md` and `compatibility.md` that describe only removed code deleted, engine A.3 naming those of the state and device contracts. Deleted from `TODO.md`: every item whose component is code or a contract removed here, by category: the major initiatives on interpreter packages; the Interpreter, Boot and Guest memory bugs; State image items on the classification and version 2's loader words; Devices items on the removed device sections; Profile extractor and Decoder items whose only consumer was removed (catalog implementation status, `contracts.json`); security residuals on the work budget, the handler rules and clock-read counts; planned features in removed files. An item that also names a kept component is reworded to it | Spec | S2.0a | No document outside `docs/microcode-notes/` describes removed code as present; nothing links to a moved contract's old path; every `TODO.md` item names a component that exists |
| S2.1a | `docs/machine-contract.md`, part 1: state (engine 3.1), one step (3.2), the four instruction classes, functional sources and destinations, ALU, BYTE and Q, with the facts of `cadr.dl` | Spec | S0.12a, S0.12b | Reviewed against S0.12; every clause cites its fact |
| S2.1b | `docs/machine-contract.md`, part 2: memory cycles and the map, the PDL buffer, the instruction stream and interrupts, the fetch source and its generation, the mode register, reset and the boot signal | Spec | S2.1a, S0.12b | Reviewed against S0.12; a fact the follow-up experiments settle is updated in place |
| S2.2a | `docs/device-contract.md` at register level, part 1, with the device table `profiles/100/strata/devices.dl` (register semantics; addresses agree with `io.dl` and `cadr.dl`): the device record's layout, the bus interface, interrupts, bus reset, the disk controller | Spec | S0.12b, S2.0b | Reviewed; every register cites its source |
| S2.2b | `docs/device-contract.md` and `devices.dl`, part 2: IOB (keyboard, mouse, clock, beeper), TV, Chaosnet interface | Spec | S2.2a | Same |
| S2.10 | Fork: micro trace: the cumulative step count on `D` and `I` trace lines, the micro record for a window, and the export at the first arrival of the micro-PC at an address (engine 7.5, changes 2 to 4; the export is version 2 until S0.14b gives the version 3 writer), with the record format in `docs/micro-record.md` | Spec | S0.2, S0.12b, S0.13 | Two runs give identical output; the micro record of the PROM from power-on to its exit is produced and matches `docs/micro-record.md`; the step count reads back at each boundary |
| S2.11 | Core 1: machine structure, decode, ALU, BYTE, Q: the machine structure of engine 3.1; decode with tables generated from `cadr.dl` (engine 3.8); the step function's skeleton in `src/cadr`; the ALU class and the output-bus shifts; BYTE, Q, the multiply and divide steps | Impl | S0.12a, S0.12b | Unit tests cover each `cadr.dl` clause of these classes; seeds caught (mask index off by one, Q shift direction swapped, the seeds of engine 12's ALU row) |
| S2.12 | Core 2: `lm_step`, sequencing, fetch source, dispatch, SPC, OA: JUMP, DISPATCH, the SPC stack, POPJ, OA modification; the counter of forms that arise only after OA modification (H12); the fetch source: control-store and dispatch-memory writes, the mode register, reset, the generation, the control-store digest and the lookup of the microload record | Impl | S2.11, S2.1a, S2.1b | Unit tests cover each `cadr.dl` clause of sequencing and the fetch source, with the fetch-source and microload-record tests of engine 12; seeds caught (the seeds of engine 12's sequencing row) |
| S2.13 | Core 3: memory cycles, map, PDL buffer, bus access, unclaimed addresses: the physical store rewritten in place as the store and bus access (engine 8.1); the map; memory cycles; the PDL buffer and the instruction stream; the histogram of bus addresses reached (H19) and the H18 count | Impl | S2.11, S2.1b | Unit tests cover each `cadr.dl` clause of memory cycles and the map; an unclaimed address answers as engine 8.1 gives; the H18 count records a step that reads a word the previous step wrote; seeds caught (level-2 index without the level-1 entry, a faulted write performed) |
| S2.14 | Core 4: disk controller and bus interface registers: the bus interface, interrupt control and bus reset, rewritten in place at register level; the disk controller registers over the kept transfer and overlay, one budget unit per block moved | Impl | S2.13, S2.2a | Register tests (H11's cited part); a bus reset leaves the mode register and the generation as they were; a transfer moves the blocks the test names; with the CCW bound removed, the test's out-of-range list fails to stop; seeds caught (a register at the wrong address, an interrupt not latched) |
| S2.15 | Micro lockstep runner: `lm_power_on` and the PROM image reader; the run loop, budget (engine 9.3) and stops (engine 10); `lm run --micro` against the fork's micro record, with the first divergence report of engine 4.4 | Impl | S2.12, S2.13, S2.14, S2.10 | A PROM image of the wrong size or digest is refused; a budget cuts a run at the step it names; each stop reason is reached by a test; a seeded wrong step is reported at its step with the differing upc or field |

**Gate G1p.** T0 runs the PROM from power-on to its exit in micro-record lockstep with the oracle, natively: every step's upc and recorded state are equal. Needs S2.11 to S2.15.

The packages below follow G1p. The S0.15 and S0.16 experiments settle facts that lockstep cannot reach and gate no S2 package.

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S2.3a | The state image reader and writer in C and the validator `tools/state-image` in Ruby turned from version 2's sections to version 3's; libFuzzer target on the C reader; `make check-seeded` with the reader-rule seeds; the layout file `profiles/100/strata/state-image.dl` and the generator of the readers' field tables, samples and coverage check (state contract 3) | Impl | S0.14a, S2.0a, S2.2a, S2.2b, S2.11 | Every reader rule, the PROM check included, has a rejected sample that both readers reject; the coverage check rejects a layout with a byte in no field or in two; with one rule's check removed from either reader, `make check-seeded` sees that rule's test fail; nothing reads version 2; the fuzz target builds |
| S2.3b | Loading and saving version 3 images, with `lm_state_facts` and the load and save refusals; `lm state`; the cut-at-every-step harness | Impl | S2.3a, S0.14c | Round-trips the oracle's version 3 exports; malformed images rejected; the harness passes at zero steps over each export, and fails with one CPU field left out of the writer; every load and save refusal of state contract 5 and the facts test pass |
| S2.7a | The boundary record (engine 7.1); `lm dev trace` on version 3 over the run loop of S2.15 | Impl | S2.15 | The boundary record equals the oracle's over a version 3 export; with one field swapped, the comparison fails |
| S2.7c | `lm compare` and narrowing to a step (engine 7.3); the libFuzzer target that runs T0 from arbitrary control store and state for a bounded number of steps | Impl | S2.7a | A seeded wrong step is located to its step; the target builds, and the coordinator's run of its iteration budget is clean |
| S2.7d | `docs/lockstep.md` rewritten: the commands, the boundary and micro records, narrowing, the roles of engine 4.4 | Impl | S2.7c | Reviewed; every command and record it describes has a test |
| S2.8 | Fixture builder and runner for version 3 windows; windows built and committed; `docs/fixtures.md` rewritten | Impl | S2.7c, S2.3b | Every window passes, also under the cut-at-every-step harness; an exit image with one register, one map entry or one memory word changed is caught; a run that executes no steps fails on the boundary count |
| S2.9 | T0 census: every control-store word of the PROM and `MCR1` decodes to a handler | Impl | S2.11, S2.12, S2.13, S0.13 | Passes on both; a microload with one word changed to a reserved functional source is reported at that address |

**Gate G1.** Closes S2. S3 starts at G1p; G2 needs G1.

### S3: boot to the Listener

The lockstep loop's first milestone is G1p, the PROM's exit; the state
there equals the oracle's export (H9a, H9b; H9c by the micro record). Every
lockstep run also compares T0's cumulative step count at each boundary
with the oracle's (H1). S3.5s and S3.5i repeat until G2.

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S3.3a | IOB (keyboard, mouse, clock, beeper) and TV registers, over the kept TV memory and dump | Impl | S2.14, S2.2b | Register tests, each interrupt reaching JUMP condition 5 |
| S3.3b | Chaosnet interface registers | Impl | S2.14, S2.2b | Register tests; buffer lengths and indexes are checked, not masked |
| S3.4a | `lm_boot_signal`, `lm boot` | Impl | G1p, S3.3a, S3.3b, S0.16b | `lm boot` continues the lockstep run past the PROM's exit and reports the first divergence or the first macroinstruction; a boot signal on a machine stopped `FAULT` is refused |
| S3.4b | *(conditional: S3.5s records that H9a fails)* The loader of engine 5.3, with a libFuzzer target over its microload parsing | Impl | S3.5s | The state at the first macroinstruction is compared with the oracle's and every differing word is listed by name; malformed microloads are rejected |
| S3.5s | *(repeat)* Locate the first divergence of the lockstep boot from power-on and diagnose it (engine 4.4, steps 1 and 2) | Spec | S3.4a, or the previous S3.5i | A vector that fails on the engine as it stands, with the change to `cadr.dl` or a contract and its citation, or the contract clause the vector shows |
| S3.5i | *(repeat)* Fix the divergence from that output alone (engine 4.4, step 3) | Impl | its S3.5s | The vector fails before the fix and passes after, and the first divergence is at a later step |
| S3.6 | Keyboard replay and the framebuffer dump | Impl | S3.3a, S3.4a | A typed form's result appears in the dumped screen |
| S3.7 | Wasm exports (`src/host/wasm.c`) and the Node host running the G2 replay | Impl | G2 | Digests and the final image equal the native run's |
| S3.8 | `docs/compatibility.md` rewritten: oracle-only facts, tested workloads, the lockstep limit of engine 5.2, no warm boot unless H20 closes, T0 only under a control store other than the release's | Spec | S3.4a | Every `cadr.dl` entry marked oracle-only is listed with the sheet that would confirm it |
| S3.9 | H1, H9a to H9c and H11 closed from the lockstep boot | Spec | G2 | Evidence notes; engine 4.5 updated in place |

**Gates G2 and G2w.** The coordinator runs the whole boot and the scripted
session under ASan and UBSan once, on the integrated tree.

### S4: whole system

No engine package is expected. Each package is a session, verified in
lockstep where it is deterministic, and each collects the H18 counts and
the H19 histogram. A divergence a session finds is handled by an S3.5s
and S3.5i pair.

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S4.1 | Error handler: type, unbound-variable and argument errors, inspect and proceed | Impl | G2 | The session matches the reference |
| S4.2 | Window-system screens; mouse; interactive time (engine 9.2) | Impl | G2, S3.6 | Frame dumps match; a scripted pointer session passes |
| S4.3 | Collector on: forced flips during a workload | Impl | G2 | Images match at checkpoints |
| S4.4 | Chaosnet peer: time and read-only file service for the pinned release tree as the system host, with the login it needs (E11: `LOD2` loads the local file system from the system host) | Impl | G2, S3.3b | The boot takes the date from the peer; `(make-system (quote local-file))` loads; `(fs:initialize-file-system)` formats `FILE` |
| S4.5 | Local files: Zmacs edit, save, compile, load; the peer's replay counting, pack version 2, uploads and downloads (`docs/chaosnet-peer.md` 13, P8-P10) | Impl | S4.4 | The scripted session passes |
| S4.6 | `DISK-SAVE`; a boot signal on the running machine; the H20 warm-boot comparison if S0.16c found the mechanism | Impl | S4.5 | The saved band boots here and in usim; the signalled boot reaches the Listener |
| S4.7 | Fuzz and sanitizer pass; limits | Coord | S4.1 to S4.6 | Each fuzz target completes its fixed iteration budget with no crash or sanitizer report; the full suite passes under ASan and UBSan; every limit of engine 8.3 has a test that reaches it, and `docs/build.md` lists them |
| S4.8 | H18 and H19 closed from the counts the sessions collected | Spec | S4.1 to S4.6 | Evidence notes; engine 4.5 updated in place |

**Gate G3.**

### S5: browser

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S5.1 | Worker loop over S3.7's Wasm core: budget-bounded slices, `MessageChannel` yield, event queue, stop reports, no shared memory; the idle policy of engine 9.2, from a trace of the idle Listener | Impl | S3.7 | No main-thread blocking; the policy is measured, and with no trace the default (no throttling) holds; the page runs from a plain static server |
| S5.2 | Display: changed rows posted with one frame of credit, page-side paint with integer scaling | Impl | S5.1 | Pixel-exact against native dumps |
| S5.3 | Keyboard map, on-screen palette, pointer capture, release-on-blur and the macOS Command case, uncoalesced input | Impl | S5.1 | A browser test types and clicks through a session; no key stays down after focus loss |
| S5.4a | Block store (design 10.2): in-memory disk, write-behind of dirty extents, extent-file overlay with a two-slot header and a versioned name; a storage interface with an in-memory fake that simulates crash, quota and write failure. unkernel's MIT header-slot code and test fake are the model; its disk class does not fit (asynchronous on first touch, not an overlay) | Impl | S5.1 | Reload preserves guest files; a simulated crash mid-pass recovers to a valid header |
| S5.4b | Block store, part 2: Web Lock, persistence request, memory-only fallback, export and reset | Impl | S5.4a | A second tab is refused; quota and private-mode failures are reported |
| S5.5 | Asset supply: the release disk and the boot PROM, each digest-verified with its AGPL notice and source link; a user disk file as an alternative | Impl | S5.4a | A clean origin boots either disk from power-on; a reload reuses the verified assets without downloading them again |
| S5.6 | Host checkpoint in version 3 (design 11.2), checkpoint on hide for mobile; the Listener checkpoint built headlessly and shipped as an asset with its AGPL notice and source link (O8) | Impl | S5.4b, S5.5 | Kill-and-reload resumes; a clean origin starts from the shipped checkpoint; a torn or generation-mismatched checkpoint falls back to cold boot; a failed save leaves the machine running |
| S5.7a | Page failure surface (never blank, one failure function, a notice when only T0 runs) and a page test hook that reports a screen digest and injects events | Impl | S5.2, S5.3 | Every failure path the page has is reached by a test and shows its message |
| S5.7b | Browser tests over the DevTools protocol through the hook: headless Chromium automated; Firefox and WebKit automated where the runner supports them, otherwise a recorded manual pass. Hidden-tab logic unit-tested under Node, since runners cannot hide a page | Impl | S5.6, S5.7a, G3 | The G3 workload subset passes in Chromium; the other two are reported as run or not run |
| S5.8a | *(optional)* `docs/network.md`: the Chaosnet medium as a host capability, off by default; the link to a Chaosnet bridge (Chaosnet over UDP natively, over TLS on TCP where UDP is unavailable); the browser path through a Wisp relay (unkernel's `deploy/wisp` design: a WebSocket per page, the relay opening one TCP stream to one allowed bridge); received packets as untrusted input; the medium excluded from lockstep, fixtures, replay logs and state images. Referenced from design.md | Spec | S3.3b, G2 | Reviewed; states which bridge protocol and port are used, with the evidence for them, and what the guest reaches (Chaosnet hosts, not the internet) |
| S5.8b | *(optional)* Native Chaosnet medium: the device contract's network host service connected to a bridge | Impl | S5.8a | Packets exchanged with a local bridge in a test; a run with the medium attached is refused by lockstep and fixture tools; malformed and over-long packets are refused |
| S5.8c | *(optional)* Browser Chaosnet medium over a Wisp stream, and the written change to the Wisp relay's policy that allows the one bridge destination (deployed in that repository by the owner, not here) | Impl | S5.8b, S5.1 | The page exchanges packets with the bridge through a test relay; with the capability off, no connection is opened |

**Gate G4.**

### S6: speed

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S6.1 | Measurement harness; the T0 baseline beside usim on the boot workload of engine 11.5, native and Wasm; H13's profile of micro-PCs by phase | Impl | G2, S3.7 | Report in the results repository, cited by path and commit |
| S6.1b | The compile and collector workloads of engine 11.5 as event logs in the harness, with their T0 baseline | Impl | S6.1, S4.3, S4.5 | Same |
| S6.2 | Decode cache, measured against engine 11.2's bar | Impl | S6.1 | Lands or is dropped by engine 11.2's rule; the report in the results repository |
| S6.3a | H14 counters over the boot and a Listener session; the H16 spike with a synthetic module of T1's shape in V8, SpiderMonkey and JavaScriptCore | Impl | S6.1 | Evidence notes for H14 and H16; engine 4.5 updated in place |
| S6.3b | `docs/design-ucode-compiler.md` | Impl | S6.3a | Reviewed; referenced from design 9.3 |
| S6.4a | Emitter in `src/aot`, linked into `lm` only: module framing, memory and table imports, the key in a custom section, the size bound, the operation call with its status test, `lm dev compile` and the module build | Impl | S6.3b | An empty control store emits a module that validates; two builds give identical bytes; a module over the bound fails the build |
| S6.4b | Emitter: the interface table's operation and working-values rows (compiler design 5.2, 6.2); the ALU and BYTE classes | Impl | S6.4a | The generated header lists the operations of compiler design 5.2 with their arguments and yields; every generated microprogram of those classes emits a module that validates |
| S6.4c | Emitter: the JUMP and DISPATCH classes; the libFuzzer target that runs the emitter over random control-store contents (engine 8.3) | Impl | S6.4b | `MCR1` emits within the bound and validates; the target builds, and the coordinator's run of its iteration budget (reduced if the validation is slow) is clean, each input emitting a module that a `wasm-tools validate` child process accepts or failing at the bound |
| S6.5 | Dispatcher, the key check, operation statuses | Impl | S6.4c | The fetch-source and microload-record tests pass with T1 on; a module whose key differs retires no step |
| S6.6 | T0/T1 equivalence harness with seeds (engine 12, T1 row) | Impl | S6.5 | Passes on the boot, the fixtures and generated microprograms; every seed is caught; the test fails unless the steps under test ran compiled |
| S6.7 | Measurement on engine 11.5's workloads in Wasm under Node's V8; the bar is 2 times T0 on at least two of the three (compiler design 12); if T1 lands, its module as a page asset with notice and source (O4), and the page's `tier=0` switch | Impl | S6.6, S6.1b, G3 | Report; T1 lands or stays off; if it lands, the G3 suite passes with it on |
| S6.8 | H15; T2's design document, referenced from design 9.4 | Impl | S6.7 | Reviewed, or T2 closed with the histogram as the reason |
| S6.9 | *(repeat, measured)* One T2 path with its tests (engine 12, T2 row) | Impl | S6.8, G3 | Gain recorded for each; the G3 suite passes with the path on |

**Gate G5.**

### S7: self-hosting and release

| ID | Package | Role | Needs | Done when |
|---|---|---|---|---|
| S7.1 | In-process Chaosnet switch beyond the S4.4 peer: other services and hosts | Impl | S4.4 | Guest sends and receives packets to a test peer |
| S7.2 | File peer: MINI and the FILE commands beyond the S4.4 peer's subset (directory listing, properties) | Impl | S7.1 | Guest lists a directory on the peer and copies a binary file from it; traversal rejected |
| S7.3 | Boot `LOD1`, build the world from pinned sources, save, boot the result | Impl | G3, S7.2 | Rebuilt band passes the G3 suite |
| S7.4 | File import and export in the browser beyond uploads and downloads (`docs/chaosnet-peer.md` 6.3, 6.4, built by P7): whole directories in and out | Impl | S7.2, G4 | Browser test |
| S7.5 | Release: reproducible build, static deploy with content-hashed names that keeps the previous deploy's files, per-component licenses, compatibility and limitation report, benchmark method | Impl | S7.3, G4, G5 | A second machine reproduces the build |

**Gate G6.**

## 5. Settled choices

- Profile tables and prose contracts are written by the specification role
  and committed.
- The boot PROM and the `MCR1` control-store and dispatch-memory contents
  are committed under `tests/fixtures` as AGPL data with their notice and
  digests (O2).
- The page ships five separate, digest-verified assets, each with its AGPL
  notice and corresponding source: the release disk, the boot PROM, the
  compiled microload, the Listener checkpoint (O4, O8) and the release
  pack the file peer fetches on demand (`docs/chaosnet-peer.md` 6.5). The compiled
  microload is a build product and is never committed; the browser has no
  microcode compiler.
- Deterministic time advances on macroinstruction boundaries, as in the
  reference (O3); the choice is looked at again after G3.
- The browser is the only interactive display; native runs are headless with
  frame dumps.
- Raw traces and benchmark results live in a separate results repository and
  are cited by path and commit.
- `muir-sim` is built as a second oracle only if E3 or E14 fall back.

## 6. Working method

- Clean-room roles are kept per agent, and briefs state the role. A
  specification agent reads the release sources, the hardware documents
  and usim's source within engine 4.1's exclusions, and writes profile
  tables, contracts, experiment microprograms and evidence notes. An
  implementation agent works from those and from the hardware documents,
  taking the memo from its public copy and not from the release tree
  (engine 4.1). It does not open the fetched sources, the oracle's code,
  or the microcode's source, listings or symbol files; it may see the
  microcode words a run executed, as data (O9).
- A divergence is handed over in numbers only: step count, address, the
  executed word and its `cadr.dl` decode, and the differing state values.
  Diagnosis and the failing vector come from the specification role; the
  fix comes from the implementation role and that vector alone (engine
  4.4).
- A package starts from its contract sections and vectors, writes the
  failing test or vector first where it fixes behaviour, and ends in one
  commit after the code-review subagent has reported and Critical and High
  findings are fixed.
- Every passing test has a seeded failure that `make check-seeded` runs
  (engine 12).
- While developing, only the affected tests run. The full suite runs once
  on the tree about to be committed.
- The coordinating session runs the native suite under ASan and UBSan
  once, on the integrated tree, before a package that touches memory,
  tags, image parsing, arithmetic, offsets or code generation lands; a
  sanitizer report is a High finding fixed at its root. It runs the
  fuzzers at stage gates and when a parser changes. Implementation agents
  run neither.
- Each stage gets one external `aireview` on its integrated result.
- Missing tools (`wasm-tools`, a headless browser runner) are installed with
  Homebrew, not worked around.
- Open work lives in `TODO.md`; this plan changes only when sequencing does.
  `docs/compatibility.md` is the status report.

## 7. Tracked documents

| Document | Content | Written in |
|---|---|---|
| `profiles/100/sources.lock` | Artifact URL, digest, license, role | S0.1; the committed fixtures in S0.13 |
| `docs/reference.md`, `docs/source-map.md` | Oracle build and use, the fork's changes; where evidence lives in the release | S0.2, S0.3; S0.14c, S2.10 |
| `profiles/100/evidence/` | One note per E and H experiment, with its vectors | S0.8 to S0.10, S0.15, S0.16, S3.9, S4.8, S6.3a, S6.8 |
| `profiles/100/strata/cadr.dl` | Processor facts with citations: the microinstruction, the map, memory cycles, the bus map, interrupt control, the microload format | S0.12 |
| `profiles/100/strata/io.dl` | Device register addresses and layouts, interrupt assignments, display geometry | S2.2 |
| `docs/build.md` | Build, test, `check-seeded`, sanitizer and fuzz commands; which tests need the microload; the module build and its reproducibility check | S1.1, S0.13, S2.0a, S2.3a, S6.4a |
| `docs/state-contract.md` | The elements of engine 3.1 with their widths; the framing, the version 3 sections and CPU record | S0.14a |
| `docs/machine-contract.md` | The step, each instruction class, memory cycles, the instruction stream, the fetch source, reset | S2.1 |
| `docs/micro-record.md` | The micro record format and the fork's micro trace | S2.10 |
| `docs/device-contract.md` | Device registers, the device record's layout, each device's reset | S2.2 |
| `docs/lockstep.md` | The lockstep commands (`lm boot`, `lm dev trace`, `lm dev trace-compare`, `lm dev micro-record`, `lm dev micro-compare`, `lm state-diff`, `lm dev cut`); the boundary trace and the micro record; narrowing a divergence; the roles of engine 4.4 | S2.7d |
| `docs/fixtures.md` | Version 3 fixture windows, the builder, how a fixture runs | S2.8 |
| `docs/compatibility.md` | Oracle-only facts, tested workloads, known gaps and limits | S3.8 |
| `docs/microcode-notes/` | The instruction, numbers, callee, nonlocal-exit, stack-group, allocator, pager and boot contracts, kept as notes that specify no code | S2.0b |
| `docs/design-ucode-compiler.md` | T1's design | S6.3b |
| T2's design document | T2's paths, guards and installation | S6.8 |
