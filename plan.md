# Implementation plan — WebAssembly-native MIT Lisp Machine

**Revision 0.1 · 2026-12-02**  
**Companion:** [Design specification](design.md)  
**Baseline:** LM-3 System 100.0, microcode 323; native C17 and Wasm32; original macrocode interpreter, AOT and JIT.

## 1. Implementation strategy

Build vertical slices around the original system rather than implement an entire speculative instruction set before testing. The primary goal is *execution of the existing world without runtime CADR microcode simulation*. Build a native headless interpreter first; bring up a running world from an instrumented reference export; expand compatibility until a direct boot works; then accelerate the very same macrocode semantics with a shared Wasm emitter. A browser bring-up can proceed in parallel with native device and interpreter work. Keep source code and world provenance explicit, and make all compatibility claims relative to a pinned System 100 profile.

The design does not require an emulated ARM processor, Zetalisp recompiler, new scheduler, custom filesystem, WasmGC, cycle-accurate simulation, or a microcode translator. AOT is translation of original macroinstructions; JIT is lazy translation of the same representation. Neither is allowed to bypass the memory or trap contract. The reference simulator is a separate oracle, not the deployed runtime.

### Critical path and release gates

```mermaid
flowchart TD
    P0[P0 Pin reference and evidence]
    P1[P1 State and decoder]
    P2[P2 Calls and interpreter]
    P3[P3 Microcode primitives and exported world]
    P4[P4 GC, pager, scheduler, traps]
    P5[P5 Direct boot and devices]
    P6[P6 Browser workstation]
    P7[P7 Shared Wasm compiler / AOT]
    P8[P8 Dynamic JIT and optimization]
    P9[P9 Self-hosting and release]
    P0 --> P1 --> P2 --> P3 --> P4 --> P5 --> P6 --> P9
    P2 --> P7
    P4 --> P7 --> P8 --> P9
    P5 --> P9
```

P0–P5 are the semantic compatibility critical path; P7 compiler experiments can start as soon as P2 establishes a block ABI. Do not accelerate unverified operations or merge the JIT with a failing boot. P3 and P4 are iterative: a missing primitive discovered at P5 may send work back to P3. No time estimates are given without inspecting the instruction and U-entry coverage; those unknowns dominate the effort. Each phase ends in reproducible tests and a demonstrable artifact rather than a percentage-complete claim.

| Gate | Observable result | What it does **not** establish |
|---|---|---|
| G0 | Reference System 100 boots; deterministic trace/export works | Our VM boots |
| G1 | Original compiled leaf functions run correctly in our interpreter | A complete OS or complete ISA |
| G2 | Interpreter resumes an exported world into an interactive Listener | Direct load-band boot or working GC |
| G3 | Direct LOD2 boot, original scheduler, GC, debugger and filesystem work | Browser AOT/JIT |
| G4 | Browser renders original workstation, persists state, compiler usable | Accelerated execution |
| G5 | Validated AOT + JIT run the same world, dynamically recompile new functions | Every possible historical program or custom microcode |
| G6 | Source rebuild and saved-band boot, licensing/provenance and release QA | Compatibility outside the selected profile |

## 2. P0 — Reproducible reference and source inventory

**Goal:** establish a known-good executable oracle and a versioned machine contract. Do this before writing broad instruction implementations.

- [ ] Download the [System 100.0 release](https://tumbleweed.nu/system-100-0-release/) README, source tarball, `disk-sys-100-0.img.gz`, `LOD1-cold-3-23-23.gz`, `LOD2-Exp-100-0.gz`, `usim-100-0.ini`, and release-specific `usim-2023-03-24.tar.gz`. Preserve original bytes, record SHA-256, URL, unpacked sizes, and license in `profiles/100/sources.lock`.
- [ ] Read the release README; confirm 100.0/323 and boot selection. Build the pinned `usim` debug and release binaries per its own instructions. Use the supplied disk and SYS configuration, read-only baseline plus disposable copy.
- [ ] Boot to Lisp Listener and capture screenshot/log and exact machine configuration, site/host settings, disk label/partition list, and reference build flags. Record known baseline bugs (e.g. the cursor/blinker note in the release README).
- [ ] Run existing `lod`, `diskmaker`, macro-disassembly and tracing tools. Capture known FEFs and actual compiler/disassembler output from the reference system. Identify macroinstruction boundaries and verify PC/halfword conventions; capture `CALL` before/after, return, page fault and GC traces.
- [ ] Instrument reference simulator with a separate trace/export adapter. Sample before the next macroinstruction's architectural effects, normalize PDL cache and maps, export canonical state and an input/event cursor. Add a reference self-test: repeated runs from equivalent state and inputs yield identical trace digests. Record nondeterministic fields and normalize only explicitly justified differences.
- [ ] Inventory actual release files for macrocode table, disassembler/emitter, microcode symbols/assembly, SYS-COM, stack groups, traps, GC, cold-load and disk tools. Build a table of exact paths/line references and hashes. Review the Sixth Edition manual and older macrocode spec; where they disagree, use release source and behavior.
- [ ] Extract initial `word`, `isa`, `misc`, `uentry`, `fef`, `frame`, `syscom`, `map`, `device`, `boot` profile data. Record unknowns separately. No guessed values. Document the boundary between ordinary macrocode, miscellaneous operations and explicit microcode entry points.
- [ ] Inventory provenance and redistribution obligations. System 100's README declares AGPLv3-or-later; confirm included sources/licenses and chosen project license before public hosting. Keep oracle patches separate and appropriately licensed.

**Deliverables:** locked source manifest; reference launch instructions; reference trace schema/tool; a small collection of compiled test functions and disassembly; profile skeleton; `docs/source-map.md`; `docs/compatibility.md`; license decision record.

**Acceptance:** clean setup on a second host reproduces reference boot; deterministic trace for at least one small leaf and one nested call; exact source and image hashes captured. No expectation that this draft already contains those hashes or all release-specific constants.

## 3. P1 — Word, memory, decode and tooling

**Goal:** independent, testable representation of the original ISA and data.

- [ ] Set up C17 native and Wasm32 builds, assertions, sanitizers, CTest or equivalent, reproducible test fixtures, CI. Use one portable core and a host interface. Include a tiny Wasm memory and cross-instance function-call prototype early.
- [ ] Implement raw Q-word operations, tag/CDR extraction and precise fixnum encoding from the profile. Add tests for all 32 datatype codes, 4 CDR codes, sign boundaries, preservation of control bits and canonical NIL/T values from the image.
- [ ] Implement guest word-address bounds checks, endian-safe image loader, page table/metadata, memory/device dispatch and dirty tracking. Add mapping alias tests and checked physical access where exposed. Use 1 KiB guest pages, not host pages.
- [ ] Implement `lm inspect` for image/disk labels, partitions and SYS-COM; `lm disasm` for validated FEFs and raw macrocode. Use malformed-file checks; no executing arbitrary input while inspecting.
- [ ] Generate macroinstruction decoding tables and normalized IR inputs from the profile. Classify 65,536 raw halfwords, extension/prefix behavior, effective-address and destination selectors; test boundary/truncated operands and branch conventions. Compare the disassembler with actual reference compiler output.
- [ ] Implement raw/typed memory access interface, initially including basic forwarding/marker semantics with clear TODOs for unimplemented trap classes; ensure all writes go through one observable invalidation hook.

**Deliverables:** profile generator, memory and decode libraries, CLI inspector/disassembler, unit and fuzz tests, native and Wasm build scripts.  
**Acceptance:** generated instruction classifications are auditable; disassembler agrees on a corpus of original FEFs covering each identified class; raw/typed memory tests pass; malicious images fail safely. No fabricated opcode values in source.

## 4. P2 — Minimal macrocode interpreter and call machinery

**Goal:** execute actual compiler output in tiny controlled worlds with the same object layout as System 100.

- [ ] Define canonical `LmState`, state/trace/checkpoint ABI and exit reason conventions. Model original frame, PDL and pending invocation state in guest memory. Use explicit continuation records rather than host recursion.
- [ ] Implement addressing and destination paths separately, including PDL pops, argument/local/FEF operands, ignored/indicator results and actual return/call-argument dispositions.
- [ ] Implement ordinary MOVE, CAR/CDR family, basic stack/branch and fixnum operations, including tags, NIL, CDR coding, overflow paths, and precise trap hooks. Start with the subset observed in reference leaf functions.
- [ ] Implement CALL/CALLO, last/next argument handling, return destination, frame creation, recursive and nested calls, symbol/FEF dispatch, basic errors. Add the remaining addressing/branch cases from actual traces.
- [ ] Add a fixture builder that extracts original FEF objects/literals, source state and relevant mapped memory rather than hand-inventing guest bytecode for all tests. Test synthetic edge cases separately.
- [ ] Run headless differential single-step and bounded slices against `usim`. Record reference PC, input/result stack/indicators, raw writes and trap disposition. Fail at the first divergence; dump minimized replay fixture.
- [ ] Implement `lm step`, `lm trace`, `lm compare`, breakpoints and explicit instruction budgets.

**Deliverables:** headless interpreter, small original FEF corpus, differential harness, documented call protocol and state mappings.  
**Gate G1:** original arithmetic/recursive function, list traversals and nested calls match reference outcomes and state for all exercised instructions; unsupported legal opcodes are diagnostic; no microinstruction interpretation in the new core. At this point start P7's compiler ABI prototype on the same corpus.

## 5. P3 — Native primitive coverage and restored world

**Goal:** stop running only isolated FEFs; execute the real historical OS.

- [ ] Build a full primitive surface inventory by static analysis of MISC/U-entry dispatch tables and dynamic boot/Listener traces. Record each primitive's source routine, calling convention, input roots, stack effects, trap and restart behavior, reads/writes, implementation status, tests and boot frequency.
- [ ] Implement frequent native primitives first: symbols/value cells, list mutation, strings, arrays, numeric fallbacks, byte/bit fields, allocation and area lookup, type dispatch, closure/instance dispatch, interpreted calls, multiple values. Add special register/low-level memory operations that guest actually uses.
- [ ] Capture a quiescent reference Listener boundary and an earlier boot boundary. Export complete virtual/physical mapping state, flushed stack contents, heap/roots, pending call/binding state, exposed microcode variables, disk identity and event state. Validate adapter with reference traces and checksums.
- [ ] Import the exported world into the new VM using a documented portable format. Resume 1 instruction, 100 instructions, 10k instructions, then a complete Listener command. On each failure, add a precise primitive or state regression test; do not stub with NIL/zero.
- [ ] Add minimal deterministic host adapters for keyboard input, clock, framebuffer memory and disk; prioritize guest commands whose output can be captured in a headless console/screen transcript. Freeze clock and input for differential tests.
- [ ] Track coverage by opcode/primitive **and semantics**. E.g. a successful fixnum add does not mark generic bignum addition or restart behavior complete. Keep known gaps visible.

**Gate G2:** exported System 100 world reaches and accepts a Lisp Listener command in the new interpreter; at least several nontrivial expressions execute correctly; original compilation invoked if dependencies permit. Clearly label this snapshot-resume milestone, not cold boot. If GC is still disabled, cap memory allocation and label this an engineering-only test. Direct boot remains required.

## 6. P4 — Full system semantics: GC, paging, scheduling, errors

**Goal:** preserve the low-level system mechanisms that make it a Lisp Machine, rather than a demo executing a few Lisp functions.

- [ ] Document exact original allocator/area/region semantics, memory map APIs, forwarding and transport rules, root conventions, stack-group structures and GC phase transitions. Use source and reference tests; identify which parts are guest Lisp and which require native microcode replacements.
- [ ] Implement allocation with correct area/region selection and heap/stack layout; native collector cooperation and all exposed GC operations. Preserve historical guest policy and object representation. Support forced collection, moving/forwarding behavior and GC barriers; define explicit spill/root contract for compiled code.
- [ ] Implement guest page/map semantics, accessed/dirty state, page faults, restart and pager/disk transfer continuations. Test aliases and protection. Native disk I/O completion must not lose partially executed instruction state.
- [ ] Complete dynamic bindings, unwind-protect/catch/throw, stack-group creation, swap, resume, multiple values and error entry/restart. Test pending invocation across process switches, interrupted calls, stack overflow, frame inspection and mutation.
- [ ] Implement legal sequence-break/interrupt delivery and clock/timer behavior with bounded execution slices. Use reference-driven scheduler tests. Avoid creating an unrelated host scheduler for guest processes.
- [ ] Add stress programs for allocating lists/arrays, closures and stack groups, forced GC at difficult boundaries, pending calls, dynamic binding, nonlocal exits, debugger break/continue and memory monitoring.

**Acceptance:** repeated forced GC leaves all live data reachable and correct; no stale pointers in suspended groups; original error handler resumes/restarts correctly; scheduling and page faults match the defined reference contract. Every allocating/reentrant helper declares roots, effects and possible exits. The phase is not complete merely because normal Listener arithmetic works. Start full-system codegen only after these invariants exist.

## 7. P5 — Direct load-band boot and original device interfaces

**Goal:** boot the original disk/band, not an exported emulator snapshot, and deliver a usable native workstation.

- [ ] Extract load-band format, SYS-COM fields, original bootstrap/reinitialization and microcode-exposed entry tables. Validate word order and disk offsets using existing tools and fixture digests.
- [ ] Implement semantic bootstrap that constructs initial memory maps, area tables, stacks, exposed machine variables, dispatch metadata and first guest macro-PC. Compare with reference pre-first-instruction state; trace until original top level.
- [ ] Boot LOD2 from the original disk, initially with memory-backed block overlay. Support the original disk primitive/controller behavior required by guest code. Complete DMA and error/interrupt semantics. Test read/write, local-file access and reboot.
- [ ] Implement original TV framebuffer and raster/device contract. Verify geometry/bit ordering from pinned source and sample reference frames. Implement keyboard modifier/scancode mapping, mouse/buttons and device status/interrupts; include timing/clock behavior.
- [ ] Bring up local file access and minimal virtual Chaosnet/OZ functionality for source import/load. Study `ozd` and existing Chaosnet tools, but don't require external network for basic boot.
- [ ] Exercise the original window system, Listener, Zmacs, system compiler and debugger on native headless/optional display harness. Record a deterministic workload script and screenshots.
- [ ] Implement guest-native `DISK-SAVE` once low-level disk/paging semantics are verified; if it needs additional primitives, track them explicitly. Test save and direct reboot in the new VM and reference where possible.

**Gate G3:** direct, fresh LOD2 boot without a pre-executed reference checkpoint or CADR microengine; original Listener, scheduler, display, input, file operations, forced GC, error/debugger work; guest can save/reboot a band (if this is delayed, mark G3 provisional and make save/reboot mandatory at G6). Known remaining unsupported privileged operations are documented. Cold LOD1/QLD build is later, not required for the first LOD2 boot.

## 8. P6 — Browser workstation and durable storage

**Goal:** make the same interpreter usable in the browser, not a separate JS recreation.

- [ ] Build C core as Wasm32 with a small exported ABI and preallocated memory; native and browser state serialization are identical. Use Node to exercise Wasm headlessly before UI work.
- [ ] Run the VM in one dedicated worker. Implement instruction-budget slices, input/completion queues, idle behavior, dirty framebuffer transfer and error reporting. No host callbacks reentering execution. Provide trace/export and reset controls.
- [ ] Render original framebuffer in Canvas 2D; preserve aspect ratio and pixel sharpness. Add mouse capture, configurable Space Cadet keys, an on-screen special-key palette, and focus/blur handling. Avoid reserving browser-wide keyboard shortcuts without explicit focus.
- [ ] Implement immutable base disk, bounded overlay with OPFS worker backend and IndexedDB/in-memory fallback. Add disk export/import, reset, quota/storage error handling, and one writer per world. Keep guest-native save vs host checkpoint separate.
- [ ] Implement versioned host checkpoints with page data, core state, device/event state, disk generation and hashes; commit only at safe quiescent boundaries. Test kill/reload and interrupted writes; fallback to previous consistent generation.
- [ ] Expose controlled source-file import/export and virtual OZ/file service (no implicit host directory access). Add an optional loopback/cross-tab Chaosnet demo only after local file use is solid. External relay is opt-in and out of scope for first local release.
- [ ] Run browser integration tests for input/rendering, first boot, file save, compile/load, checkpoint/reload and memory limits. Test missing capabilities and fallback behavior. Static offline-first hosting; source download/licensing as applicable.

**Gate G4:** working original graphical environment in a browser, with keyboard/mouse, local source editing/compiling and persistent state. A clean browser origin can boot the provided/user-supplied authorized disk directly. Browser can run with JIT disabled. No claim that an emulator screenshot or simulated terminal is a passing GUI test.

## 9. P7 — Shared Wasm backend and AOT

**Goal:** accelerate the original macrocode without changing the guest ABI or duplicating semantic implementation.

- [ ] From P2, prototype generated Wasm importing the core's memory and helpers. Establish uniform block signature, table linking, validation and status/PC contract. Demonstrate cross-instance helper calls from Wasm without JS round-trips per instruction.
- [ ] Implement conservative block builder from real FEF entry points and CFG edges, decode into typed effectful IR, split at call/return/branches/traps/safepoints. Handle code bounds and extension words. Test invalid PCs and mutable literals.
- [ ] Emit valid Wasm binaries directly, initially calling the same helpers as T0. Add `i32` fast paths for a small verified subset. Emit explicit PC/root spill and exit protocol. Include budget and safe point checks. Use external Wasm validation and inspect disassembly of generated modules.
- [ ] Run differential interpreter vs compiled blocks on the same fixtures and randomized valid inputs. Check state, dirty memory, exit reason, budget, and traps at every block boundary; periodically compare with `usim` too.
- [ ] Implement `lm-aot` native host tool using the shared emitter. Discover boot/hot FEFs from traces, emit batches with image/profile hashes, code hashes and ABI compatibility manifest; compile exact selected image, never entire disk via naive byte scan.
- [ ] Load AOT modules into shared core memory/table, verify metadata, add conservative invalidation on writes/GC/mapping change. Test redefined symbol, modified FEF, debugger writes and malformed AOT bundle. Fall back to interpreter for anything unavailable.
- [ ] Measure boot and representative workloads (AOT on/off). Ensure reference boot/GC/debugger work under mixed compiled and interpreter execution before optimization.

**Acceptance:** AOT bundle runs original image with a verified compiled-block corpus including calls, nontrivial stack effects and GC-safe exits. It is the same emitter that will serve JIT. Tests prove that disabling compiled code does not change guest outcomes. If AOT performance is poor, profile helper calls before expanding optimizations.

## 10. P8 — Runtime JIT, deoptimization and optimization

**Goal:** automatically translate new and hot FEFs in the browser while preserving the live Lisp Machine.

- [ ] Add hot counters and bounded cache keyed by verified FEF/code entry, profile and dependency versions. Implement compilation queue and asynchronous Wasm validation/instantiation in worker host. Interpreter handles pending jobs. Revalidate generation and code hash at installation; discard stale modules.
- [ ] Track page/metadata dependency versions, map/alias epochs and GC relocation. Start with conservative global invalidation; ensure all raw, typed, DMA and debugger writes participate. Force active blocks to exit before executing a modified instruction. Evict table entries and release modules.
- [ ] Add guard failure, explicit deoptimization and debugger single-step logic. Preserve guest PC, stack frames, multiple values and bindings at every exit. Force GC during a mixed interpreter/JIT workload and verify roots/forwarding. Test moving FEFs, pending JIT jobs, in-place changes and symbol redefinition with old frames still live.
- [ ] Improve verified fast paths: fixnum arithmetic with overflow guards, FEF/argument loads, safe list access, branch/condition handling, cached stack slots within no-GC intervals; central slow helpers remain canonical. Add multi-block FEF regions if profiling justifies; defer cross-function speculation and tail-call frame elimination.
- [ ] Test code produced by original Zetalisp compiler during browser execution: edit/recompile a definition, invoke it enough times to trigger JIT, observe correct new behavior, inspect it in original debugger, switch JIT off and get same result.
- [ ] Instrument performance and resource usage. Benchmark original compiler, editor, list/numeric/string workloads, GC and boot. Separate compile time from runtime; report thresholds, cache hits, code size, eviction, p95 UI latency and measured speedups. Optimize only observed bottlenecks.

**Gate G5:** dynamically generated Wasm executes both original system FEFs and freshly compiled Zetalisp functions. Repeated GC, mutation, process switching, error handling and debugging work with AOT and JIT enabled, and interpreter/AOT/JIT differential tests pass. The browser remains responsive under compilation and quota/validation failures. All supported workloads run without mandatory CADR microcode execution.

## 11. P9 — Self-hosting, preservation and release

**Goal:** demonstrate that this is a real, live Lisp Machine implementation, with reproducibility and legal distribution.

- [ ] From the pinned source tree, use guest compiler and original build procedure to rebuild selected OS modules and boot/save a new band. Then pursue full cold-load/QLD/rebuild (study [muir-sys build guide](https://github.com/metebalci/muir-sys/blob/cadr/docs/building.md), matching System 100 rather than blindly copying modern configuration).
- [ ] Directly boot the cold LOD1 and load the rest of the OS through original services, create a fresh load band with `DISK-SAVE`, and boot the result. Where a full source build is impractical in the browser, run it headlessly with the same engine and prove the resulting world works in browser.
- [ ] Verify full workload suite in interpreter, AOT and JIT modes; browser compatibility and host capability failure; long GC/IO runs, code mutation, snapshot resume, persistent storage recovery and isolated worlds. Compare guest-native saved bands with reference where possible; record incompatible paravirtual features.
- [ ] Publish immutable baseline manifest, per-component licenses and corresponding source, known compatibility gaps, build instructions and benchmark methodology. Use source/image artifacts only after explicit redistribution review. No proprietary machine images.
- [ ] Prepare demo: boot directly; show real Zmacs; write a Lisp function and compile with guest compiler; display newly JIT-compiled code statistics; inspect and redefine the function; force GC; save and reload the world. Include original display and keyboard controls, not a mock GUI.

**Gate G6:** reproducible developer build and browser distribution, original system rebuilt and saved with verified behavior (or a clearly labeled limited preview if the full rebuild is still open), source distribution obligations addressed, limitations published. Performance claims backed by repeatable measurements. Historical variants may follow only after this profile is stable.

## 12. First development tranche (small, reviewable pull requests)

These tickets are deliberately smaller than the phases. Work in dependency order; each change adds tests and source evidence. Avoid adding a JIT before a meaningful interpreter corpus exists.

| ID | Work item | Definition of done | Dependency |
|---|---|---|---|
| T01 | Source lock + reference script | Hashes, licenses, config; manual or scripted reference boot reproduced | — |
| T02 | Reference trace adapter | Canonical boundary and event log; deterministic replay for leaf function | T01 |
| T03 | Profile skeleton | Release-specific source mapping, word/PC definitions and unknown fields | T01 |
| T04 | Native C core scaffold | Build, unit tests, sanitizers, exit reason, typed addresses | T03 |
| T05 | Q words + mapped memory | Tag/CDR and endian tests, mapping/access traps, alias tracking | T04 |
| T06 | Disk/band inspector | Partition bounds, version, pointer-width metadata, corrupt-image tests | T05 |
| T07 | FEF inspector + decoder | Disassembly of actual extracted FEFs; comparison with original | T02–T06 |
| T08 | Address and destination paths | Trace-equivalent reads, stack effects and result/indicator handling | T07 |
| T09 | MOVE/list/branch leaf tests | Original functions execute against deterministic reference | T08 |
| T10 | CALL/CALLO and return | Nested pending calls, exact frame state, recursive factorial | T09 |
| T11 | Native primitive catalog | MISC/U-entry inventory, first common operations and error cases | T07 |
| T12 | Export/import checkpoint | Canonical state + disk manifest, 1/100/10k-step comparisons | T02, T10, T11 |
| T13 | Wasm linking spike | Generated module imports core memory/helpers and returns precise exit | T04 |
| T14 | First macrocode Wasm block | Real FEF block matches interpreter, reference and budget/trap state | T10, T13 |

First implementation spike should answer: **Can we export a real FEF and complete execution context, execute its original macrocode directly in C, and match the original machine one instruction at a time?** If the answer is yes, AOT/JIT becomes mostly a compiler engineering problem on top of a challenging but testable runtime. If no, investigate hidden state and layout rather than pivoting to a different Lisp dialect.

## 13. Test artifacts and progress tracking

Maintain these versioned documents/generated reports from day one:

- `profiles/100/sources.lock` — URL, immutable revision/hash, license, artifact role.
- `profiles/100/isa.*` and `primitive.*` — encoding, semantic contract, actual source and tests, coverage status.
- `docs/state-contract.md` — canonical state, PC convention, frames, stack groups, mapping and roots.
- `docs/boot-contract.md` — reference initial state, disk/band format, bootstrap and direct-boot differences.
- `docs/compatibility.md` — implemented vs tested vs unimplemented; separate interpreter/AOT/JIT, custom microcode exclusions, guest save status.
- `tests/fixtures/` — provenance-aware small state/trace fixtures, not unreviewed proprietary images.
- `benchmarks/results/` — machine/browser/version and exact workload hashes, measured results.

Every new handler requires at least a unit test, a reference-derived fixture or documented reason unavailable, an opcode/primitive catalog update, and behavior for invalid input. Every JIT optimization requires an interpreter equivalence test plus invalidation/guard-failure coverage. Every phase must have `--jit=off` reproducibility. No unresolved `TODO` that silently changes guest semantics should be accepted as a passing gate.

## 14. Key decision reviews

| Review point | Evidence required | Default decision if unclear |
|---|---|---|
| Before P1 | Exact version, source and image license | Keep baseline fixed, no public bundling |
| Before P3 | Frame/state and reference boundary proven | Continue isolated FEF tests |
| Before P4 | Microcode primitive and GC inventory | Do not replace collector or assume flat memory semantics |
| Before P5 | Early checkpoint and boot metadata understood | Continue semantic bootstrap research, not frozen pre-boot snapshot as final product |
| Before P7 fast paths | Safepoints, GC/roots, code writes and trap semantics tested | Keep helper-only codegen |
| Before G5 | Recompilation/invalidation, debugger, moving GC tests | Keep JIT optional and fail back to interpreter |
| Before public release | Exact artifacts, license and source, browser QA | User-provided image/dev preview, no broad compatibility claims |

## 15. References and limitations

See [design.md §16](design.md#16-primary-references-and-source-map) for primary documentation and repositories. The baseline and version, historical word/page architecture, original macrocode compiler/FEFs, available `usim` tools, release licensing and self-hosted build documentation were verified against public sources. Exact release source files and disk/microcode artifacts were not downloaded or executed for this plan, so their per-file hashes, instruction/primitive catalog and complete bootstrap state remain explicit P0 deliverables. The proposal chooses C17, a separate sibling runtime, one guest thread, Wasm32, and a conservative AGPL distribution policy subject to review; only the macroinstruction AOT/JIT approach was explicitly chosen by the user. All phase milestones are planned work, not completed implementation.
