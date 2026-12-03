# lispm-unkernel implementation plan

**Companion:** [design specification](design.md). Section and experiment
references (`design 9.4`, `E7`) point there.

## 1. Strategy

1. **Evidence before code.** Stage S0 pins the release, builds the oracle and
   runs the experiments in the design's evidence register. Nothing that
   depends on a provisional statement is implemented before its experiment.
   S1 packages whose inputs are already in extracted profile tables run in
   parallel with the rest of S0: the scaffold (S1.1), words (S1.2), the disk
   label and band reader (S1.3, once the `disk` table exists) and the FEF
   decoder (S1.6). A fact such a package uses that is still marked
   unverified is implemented as the table states and revisited when its
   experiment closes. The interpreter (S2) still waits for gate G0.
2. **Boot is the spine.** After isolated functions run, the engine starts
   from the first macroinstruction of the real boot and advances in lockstep
   with the reference. The first divergence or `UNIMPLEMENTED` stop is always
   the next piece of work, so primitive coverage grows in the order the
   system needs it.
3. **Interpreter first, complete before fast.** The compiler is designed
   early (a linking spike in S1) and built last, on a system that already
   passes every behavioural gate with `--jit=off`.
4. **Small packages.** Each work package below is one reviewed commit of a
   size one agent can finish (design 3.2 catalog rows, tests and code
   together). Packages marked *(repeat)* recur until their stage gate passes.

No time estimates are given: the size of the primitive surface is unknown
until S0's inventory, and it dominates the effort.

```mermaid
flowchart LR
    S0[S0 Evidence and oracle] --> S1[S1 Foundations]
    S1 --> S2[S2 Isolated functions]
    S2 --> S3[S3 Boot to Listener]
    S3 --> S4[S4 Whole system]
    S4 --> S5[S5 Browser]
    S4 --> S6[S6 Compiler]
    S5 --> S7[S7 Self-hosting and release]
    S6 --> S7
    S1 -. linking spike .-> S6
```

| Gate | Observable result | Does not establish |
|---|---|---|
| G0 | Reference boots reproducibly; deterministic trace and state export; evidence register closed or defaulted | Anything about our engine |
| G1 | Compiled functions extracted from the release run in T0 and match the reference instruction by instruction | A system |
| G2 | Direct boot of `LOD2` reaches the Listener headlessly and evaluates forms, in lockstep with the reference | Error handling, collection, saving |
| G3 | Native workstation: window system, Zmacs, compiler, error handler, forced collection, local files, `DISK-SAVE` and reboot | Browser, speed |
| G4 | The same in a browser with persistent disk | Compiled execution |
| G5 | T1 runs system and freshly compiled FEFs; all G3 behaviour holds with it on; measured gain reported | Any speed target beyond the measurement |
| G6 | World rebuilt from sources and saved; reproducible build; release | Other profiles |

## 2. S0: evidence and oracle

**Goal:** a reproducible reference and a profile built from the pinned
release, with every experiment E1-E15 answered or explicitly defaulted.

| ID | Package | Done when |
|---|---|---|
| S0.1 | `tools/fetch`: download release artifacts into scratch storage, verify digests, write `profiles/100/sources.lock` (URL, SHA-256, size, license, role) | A clean machine fetches and verifies with one command; nothing fetched is committed |
| S0.2 | Build the pinned `usim` fork (`reference/usim.pin`) with a script; boot to the Listener; record configuration and the README's known issue | Boot reproduced on a second checkout; `docs/reference.md` gives the commands |
| S0.3 | Source map: locate the constants, microcode, symbol table, error table, disassembler, compiler back end, cold-load, GC, pager, disk and device files in the release | `docs/source-map.md` lists path, digest and role for each |
| S0.4 | Profile extractors for `word`, `isa`, `misc`, `fef` (E1, E2) | Tables generated with citations; Minitest covers the reader on fixture snippets |
| S0.5 | Profile extractors for `frame`, `sg`, `layout`, `ucode`, `io`, `disk` (E9, E15) | Same; unknown fields are marked `unverified` with the confirming experiment |
| S0.6 | Trace adapter: macroinstruction boundary, rolling digest, event log (E3, E14) | Two runs of the same boot give identical digests; nondeterministic inputs are all in the log |
| S0.7 | State export: adapter writes a design 10.3 state image with the stack buffer flushed; Ruby reader validates it | Export at the first macroinstruction and at an idle Listener; re-import into `usim` not required |
| S0.8 | Experiments E4, E5, E6: paging visibility, disk synchrony, boot sequence | A short evidence note per experiment in `profiles/100/evidence/`; design updated in place |
| S0.9 | Experiments E7, E8, E10: trap and restart addresses, GC split, number formats | Same |
| S0.10 | Experiments E11, E12: local file system, device interrupt paths | Same |
| S0.11 | Primitive inventory: every miscellaneous instruction and microcode entry, with call counts from a traced boot and Listener session | Catalog rows exist with status `unverified` or `specified`; a frequency-ordered list drives S3 |

**Gate G0.** If E3 or E14 fall back, section 1's lockstep method is revised
before S2 starts.

## 3. S1: foundations

| ID | Package | Done when |
|---|---|---|
| S1.1 | Build scaffold: Makefile, native and Wasm32 targets (stack placed first), ASan/UBSan variant, test runner, checks for ASCII, generated files, the Wasm import list and build reproducibility, CI on Ruby 3.2 | `make check` runs an empty suite in all variants; `docs/build.md` lists the commands and a per-area table of which tests a change needs |
| S1.2 | Words: `lm_q_t`, field accessors, fixnum conversion, generated from the `word` table | Tests cover every datatype and CDR code and the fixnum boundaries |
| S1.3 | Disk label and band reader; `lm label` | Reads the release disk; rejects truncated, oversized and inconsistent labels; libFuzzer target |
| S1.4 | Physical store, `xlate`, the five funnel accesses without pager or transport | Unit tests for hit, miss, device and out-of-range paths; the store routine is the only writer |
| S1.5 | State image reader and writer in C | Round-trips the S0.7 exports; fuzz target; malformed images rejected |
| S1.6 | FEF validation and decoder; `lm disasm` | Exhaustive 65,536-encoding classification test; disassembly equals the guest's on a corpus exported in S0 |
| S1.7 | Linking spike (E13): a hand-emitted module imports core memory and one core function, is installed over a reserved stub slot of the core's table and called from C, in Node and three browsers; synchronous compile time, first-call time and memory after eviction measured against module size | Evidence note written; design 9.3 confirmed or revised. The spike code is not kept |
| S1.8 | FEF census: walk the compiled-code areas of `LOD2`, classify every instruction word against the catalog, report forms and miscellaneous numbers by count, and the header type of every FEF header word (design.md 5.2, `fast_fef`) | A sorted text report, diffable between runs; it and the S0.11 dynamic counts order the work in S2 and S3 |

## 4. S2 to S7

### S2: isolated functions

| ID | Package | Done when |
|---|---|---|
| S2.1 | `docs/state-contract.md`: register classification, PC convention, frame and special-PDL layouts, excluded fields | Reviewed against S0 evidence; `lm_state_t` fixed |
| S2.2 | Fixture builder: extract a FEF, its reachable literals and an entry state from an export into a small state image with expected trace (`docs/fixtures.md`) | Fixtures from the S0.11 run cover its 49 executed forms and a misc row, twenty at least (`docs/fixtures.md` 11) |
| S2.3 | Operand fetch and destination delivery for all base registers and destinations | Fixture and unit tests |
| S2.4 | Data movement, list and predicate instructions; typed read with forwarding | Same |
| S2.5 | Fixnum arithmetic, comparison and logic with overflow and non-fixnum exits to `UNIMPLEMENTED` | Same |
| S2.6 | Branches, all kinds, short and long | Same, including page-crossing code |
| S2.7 | Call open, activate, return for FEF callees: argument descriptors, optional and rest arguments, locals, result delivery | Recursive and nested-call fixtures match the reference trace |
| S2.8 | Special-variable binding and unbinding on entry, exit and by instruction | Same |
| S2.9 | `lm run --replay`, `lm trace`, `lm compare` with digest check and bisection | A seeded divergence is located to its instruction |

**Gate G1.**

### S3: boot to Listener

| ID | Package | Done when |
|---|---|---|
| S3.1 | `docs/boot-contract.md` and `lm_boot` (E6) | Direct-boot state equals the first-instruction export except listed fields |
| S3.2 | Pager: fault path, eviction, wired tables (design 8.2) | Page-table words match the reference at checkpoints during boot |
| S3.3 | Allocator over area and region tables | Addresses of allocated objects match the reference |
| S3.3a | Extra-PDL write barrier in the typed write and the transporter's copy into a COPY region (E8: numbers are consed in the extra PDL and copied on store in every session, with the collector off) | Storing an extra-PDL number copies it to the address the reference allocates |
| S3.4 | Microcode variables at their guest addresses; clock and event replay | Boot reads recorded values at recorded counts |
| S3.5 | Remaining callee types: microcode entry, closure, interpreted function, entity, instance, select-method, array | Fixture per type |
| S3.6 | Catch, throw, unwind, multiple values | Fixtures |
| S3.7 | Stack groups: switch, resume, saved state in historical format with design 5.4 tokens | Scheduler switches match the reference |
| S3.8 | Sequence breaks and interrupt delivery at boundaries | Same |
| S3.9 | Disk primitive | Guest transfers match recorded blocks |
| S3.10 | *(repeat)* Advance the lockstep boot to the next stop; implement the primitive group it needs, with catalog rows, unit tests and a fixture | Boot advances; no stub returns a placeholder |
| S3.11 | Numbers: bignum, flonum and small-flonum arithmetic in integer code (E10) | Boundary-value fixtures match |
| S3.12 | Keyboard input replay and headless framebuffer dump | A typed form's result appears in the dumped screen |

**Gate G2.** The whole boot and a scripted Listener session run in lockstep,
under ASan and UBSan once on the integrated tree.

### S4: whole system

| ID | Package | Done when |
|---|---|---|
| S4.1 | Traps into the error handler; restart by token (design 8.3, 5.4) | Type, unbound-variable and argument errors enter the debugger and proceed correctly; frames inspect correctly |
| S4.2 | Display primitives (bit-block transfer, character and line drawing) and TV registers | Window-system screens match reference frame dumps |
| S4.3 | Mouse and interactive keyboard, clock in interactive mode | Scripted pointer session matches |
| S4.4 | Collector cooperation: old-space flag, transport, scavenging (design 8.1) | Repeated forced flips during a workload; object graph and addresses match the reference |
| S4.4a | Chaosnet device and the minimal in-process peer: the time service and a read-only file service for the pinned release tree as the system host, with the login it needs (E11 part 3: `LOD2` lacks the local file system and loads it from the system host) | Boot takes the date from the peer; `(make-system (quote local-file))` loads; `(fs:initialize-file-system)` formats `FILE` |
| S4.5 | Local file system workload (E11): Zmacs edit, save, compile, load | Scripted session passes |
| S4.6 | `DISK-SAVE` | Saved band boots here and in `usim` |
| S4.7 | *(repeat)* Remaining catalog rows reached by the workload suite | No `UNIMPLEMENTED` stop in the suite; `docs/compatibility.md` lists what is untested |
| S4.8 | Fuzz and sanitizer pass on the integrated tree; resource limits | Clean; limits documented |

**Gate G3.**

### S5: browser

| ID | Package | Done when |
|---|---|---|
| S5.1 | Wasm exports and a Node host running the G2 replay | Digests equal the native run |
| S5.2 | Worker loop: time- and budget-bounded slices, `MessageChannel` yield, event queue, idle sleep, stop reports; no shared memory | No main-thread blocking; idle guest uses no CPU; page runs from a plain static server |
| S5.3 | Display: changed rows posted with one frame of credit, page-side paint with integer scaling | Pixel-exact against native dumps |
| S5.4 | Keyboard map, on-screen palette, pointer capture, release-on-blur and the macOS Command case, uncoalesced input | Browser test types and clicks through a session; no key stays down after focus loss |
| S5.5 | Block store (design 11.2): in-memory disk, write-behind of dirty extents, extent-file overlay with two-slot header, versioned name, Web Lock, persistence request, memory-only fallback, export and reset; storage interface with an in-memory fake that simulates crash, quota and write failure. unkernel's MIT header-slot code and test fake are the model; its disk class does not fit (asynchronous on first touch, not an overlay) | Reload preserves guest files; a simulated crash mid-pass recovers to a valid header; a second tab is refused; quota and private-mode failures are reported |
| S5.6 | Disk-image supply: the release disk as a digest-verified asset with its AGPL notice and source link; user file as an alternative | Clean origin boots either, offline after the first load |
| S5.7 | Host checkpoint (design 11.5), checkpoint on hide for mobile, shipped Listener checkpoint built headlessly | Kill-and-reload resumes; torn or generation-mismatched checkpoint falls back to cold boot; a failed save leaves the machine running |
| S5.8 | Page failure surface (never blank, one failure function, T0-only notice) and browser tests driven over the DevTools protocol through a page test hook that reports a screen digest and injects events: headless Chromium automated; Firefox and WebKit automated where the runner supports them, otherwise a recorded manual pass. Hidden-tab logic is unit-tested under Node, since runners cannot hide a page | G3 workload subset passes in Chromium; the other two are reported as run or not run |

**Gate G4.**

### S6: compiler

| ID | Package | Done when |
|---|---|---|
| S6.1 | `docs/design-jit.md`: resume-point analysis, code ABI, key definition, table management, limits | Reviewed; referenced from design 12 |
| S6.2 | FEF analysis: resume points and key | Tests on the corpus; malformed FEFs rejected |
| S6.3 | Wasm emitter: single-pass fixed-buffer module framing with memory and table imports only, warm-up entry, `br_table` skeleton, indirect calls to operations; validated by `wasm-tools` | Every corpus FEF emits a valid module or is cleanly refused for size |
| S6.4 | Dispatcher, stub-slot table with clock reuse and live-module bound, `code_by_key` and `code_by_addr`, store-routine invalidation, threshold, slot reset on state load | Overwrite-while-running and flip tests pass |
| S6.5 | T0/T1 equivalence harness under Node: state, digest and instruction-count equality at every resume point, on fixtures and generated sequences; fails when the tested form did not run compiled; randomized thresholds and forced eviction; seeded emitter faults | Passes for baseline code; every seeded fault is caught |
| S6.6 | Full workload with T1 on, including error handler, collection, compile-and-run of new functions | All G3 behaviour holds |
| S6.7 | Measurement (design 13.3) with interleaved runs and medians, the dispatcher round-trip cost on call-heavy code, the threshold sweep, and a profile of where time goes | Report committed to the results repository, cited by digest |
| S6.8 | *(repeat, measurement-driven)* One fast path with its equivalence and guard-failure tests | Measured gain recorded for each |
| S6.9 | `lm compile` and precompiled-cache loading | Boot with the cache equals boot without |

**Gate G5.** If the gain is below the design's threshold, T1 stays optional
and off by default, and the stage ends with the report.

### S7: self-hosting and release

| ID | Package | Done when |
|---|---|---|
| S7.1 | In-process Chaosnet switch beyond the S4.4a peer: other services and hosts | Guest sends and receives packets to a test peer |
| S7.2 | File peer: MINI and the FILE subset the guest uses, over a user-chosen directory | Guest loads a source file from the host; traversal rejected |
| S7.3 | Boot `LOD1`, build the world from pinned sources, save, boot the result | Rebuilt band passes the G3 suite |
| S7.4 | File import and export in the browser through the same peer | Browser test |
| S7.5 | Release: reproducible build, static deploy with content-hashed names that keeps the previous deploy's files, per-component licenses, compatibility and limitation report, benchmark method | A second machine reproduces the build |

**Gate G6.**

## 5. Settled choices

- Profile tables and prose contracts are written by the clean-room
  specification role and committed (design 15).
- The public page ships the release disk beside the runtime (design 15).
- The browser is the only interactive display; native runs are headless with
  frame dumps.
- Raw traces and benchmark results live in a separate results repository and
  are cited by path and commit.
- `muir-sim` is built as a second oracle only if E3 or E14 fall back.

## 6. Working method

- Clean-room roles are kept per agent. A specification agent reads release
  sources and writes profile tables, catalog contracts and evidence notes. An
  implementation agent is briefed with those only and is told not to open
  the fetched sources. Briefs state the role.
- A package starts from its catalog rows and evidence, writes the failing
  test or fixture first where it fixes behaviour, and ends in one commit
  after the code-review subagent has reported and Critical and High findings
  are fixed.
- While developing, only the affected tests run. The full suite and the
  sanitizer variants run once on the tree about to be committed; fuzzers run
  at stage gates and when a parser changes. Implementation subagents do not
  run sanitizer or fuzz suites.
- Each stage gets one external `aireview` on its integrated result.
- Missing tools (`wasm-tools`, a headless browser runner) are installed with
  Homebrew, not worked around.
- Open work lives in `TODO.md`; this plan changes only when sequencing does.
  `docs/compatibility.md` is the status report.

## 7. Tracked documents

| Document | Content | First written |
|---|---|---|
| `profiles/100/sources.lock` | Artifact URL, digest, license, role | S0.1 |
| `docs/reference.md`, `docs/source-map.md` | Oracle build and use; where evidence lives in the release | S0.2, S0.3 |
| `profiles/100/evidence/` | One note per experiment | S0.8 |
| `docs/build.md` | Build, test, sanitizer and fuzz commands | S1.1 |
| `docs/state-contract.md` | Machine state, layouts, comparison exclusions | S2.1 |
| `docs/fixtures.md` | Fixture files, the builder and selector, how a fixture runs | S2.2 |
| `docs/instruction-contract.md` | Operand fetch, stores and destination delivery; the data, call, binding and misc-primitive operations (misc primitives: sections 16 to 20; EQUAL and its guest call, section 17; property lists, NTH and AP-1, section 20) | S2.3, S3.10 |
| `docs/numbers-contract.md` | Bignum, flonum and small-flonum layouts, generic dispatch, arithmetic, conversions and conses | S3.11 |
| `docs/callee-contract.md` | Activation of every non-FEF callee; lexpr entry | S3.5 |
| `docs/lockstep.md` | `lm run`, `lm trace`, `lm compare`; the engine's record and digest; narrowing a divergence | S2.9 |
| `docs/boot-contract.md` | Initial state and how boot constructs it | S3.1 |
| `docs/allocator-contract.md` | Allocation over the area and region tables, the cons caches, the extra PDL and its write barrier | S3.3 |
| `docs/device-contract.md` | Device registers, the disk primitive and transfer, keyboard delivery, the 60 Hz tick, the framebuffer dump, the Chaosnet interface | S3.9, S3.12, S4.4a |
| `docs/pager-contract.md` | Page-fault path, replacement, table operations, paging misc instructions | S3.2 |
| `docs/stack-group-contract.md` | Stack-group switch, saved state, sequence breaks | S3.7 |
| `docs/nonlocal-contract.md` | Catch, throw, unwind-protect, multiple values | S3.6 |
| `docs/compatibility.md` | Catalog status summary, tested workloads, known gaps | S3.10 |
| `docs/design-jit.md` | Compiler design | S6.1 |
