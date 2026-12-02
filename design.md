# A WebAssembly-native MIT Lisp Machine

**Design specification · Draft 0.1 · 2026-12-02**

**Target:** MIT CADR Lisp Machine, System 100.0 / microcode 323  
**Execution model:** original Lisp Machine macrocode → Wasm AOT/JIT, with a reference macrocode interpreter and native primitives  
**Implementation:** portable C17 core, Wasm32, TypeScript browser host; native headless test runner  
**Companion:** [Implementation plan](plan.md)

## 1. Summary and design decisions

Build a virtual Lisp Machine in the spirit of unkernel: run the real historical operating system and its application binaries, while replacing the lowest-level machine implementation with code executed directly by the host. Do not simulate the CADR datapath, control store, buses, or microinstruction timing in the normal execution path. Do not port Zetalisp to Common Lisp or rewrite the window system.

The CADR is a microprogrammable 32-bit processor; its Lisp microcode implements the compiler's much higher-level, 16-bit macroinstruction architecture [1]. The latter is our guest ISA. The original compiler, Zmacs, window system, process scheduler, filesystem code and application code stay in the guest. Their original compiled function objects (FEFs) are translated to Wasm blocks. A new C runtime supplies the semantics previously implemented in microcode, including the call protocol, tagged memory, stack manipulation, allocation/GC cooperation, traps and devices.

Unlike Unix unkernel, there is no clean division into a C kernel and separate machine-code user space. Both OS and applications use the same object model. Both benefit from the same compiler. The runtime is the machine substrate, not a replacement operating system. This is the historical analogue of a managed-language VM with an entire workstation built above it. Symbolics' Virtual Lisp Machine took a related approach for a different, later ISA [8].

### Decisions

| Decision | Rationale |
|---|---|
| System 100.0, microcode 323, original 2023 release | Known restored baseline, source and image together; avoid moving upstream targets [2]. |
| Macrocode ISA, no required microcode execution | Deliver the requested architecture, not a faster CADR hardware emulator. |
| Interpret first, compile second; one semantic implementation | Interpreter is executable specification, debugger and fallback; AOT and JIT share the same lowering. |
| Preserve original 32-bit tagged words, FEFs, stacks, areas, image layout | Required for low-level Zetalisp, original compiler, inspector and debugger. |
| Single VM thread / one worker | Preserve historical single-machine execution model; simpler precise traps, GC and invalidation. |
| Wasm32, explicit guest state, no required WasmGC or JSPI | Guest pointers fit in 24 bits; explicit continuations permit debugging, nonlocal control and scheduling. |
| Native headless C backend before UI | Fast deterministic development, differential tests, sanitizers and fuzzing. |
| Historical image as data, portable runtime as separate component | Facilitates reproducibility, provenance, licensing and alternate worlds. |

### Success criteria

1. A browser boots an unmodified System 100 experimental load band to the original Lisp Listener and window system, with a working keyboard and mouse.
2. Users can edit a Zetalisp file in Zmacs, compile it with the original compiler, load and invoke it; new FEFs can be JIT-compiled without a host compiler or server.
3. The original debugger can inspect frames, single-step/deoptimize, handle an error, and resume execution. Nonlocal exits, closures, stack groups, allocation and forced GC work across interpreter and compiled execution.
4. The original disk/filesystem interfaces work and state survives reload. Guest-native `DISK-SAVE` is a distinct milestone from host checkpoint/resume.
5. The supported boot/workload suite needs no microinstruction interpreter or full CADR emulator at runtime; unknown operations are reported precisely, not silently substituted.
6. AOT/JIT results match the interpreter and CADR reference on defined architectural observables. Performance improvements are measured end to end, not assumed.

### Non-goals for the first release

Cycle-accurate CADR simulation; Symbolics Ivory/3600 or LMI Lambda compatibility; arbitrary custom microcode, microcode development/debugging; original peripheral timing or electrical interfaces; SMP; compatibility with all historical system versions; a new Zetalisp compiler; modern web API access from arbitrary guest code; public multi-tenant network service. The reference simulator remains a development tool outside the production execution path.

## 2. Architecture

```mermaid
flowchart TD
    U[Original System 100 world: Zmacs, Listener, compiler, scheduler, apps]
    F[Original FEFs / 16-bit macrocode / QFASL loader]
    D[Decoder and semantic IR]
    I[Reference macrocode interpreter]
    C[Shared AOT / JIT Wasm emitter]
    X[Compiled blocks]
    R[Native C runtime: tagged memory, calls, traps, GC barriers, stack groups]
    V[Virtual devices: disk, TV, input, time, Chaosnet]
    H[Browser worker / native harness]
    U --> F --> D
    D --> I --> R
    D --> C --> X --> R
    R --> V --> H
```

The core owns the guest heap and all machine state. A translated module imports the core's linear memory and a small ABI of runtime functions; neither JavaScript objects nor native addresses are guest objects. Compiled code uses a common block-call protocol and returns to a dispatcher at control-transfer, safepoint or exceptional boundaries. It never owns irreplaceable guest state.

The browser host performs only platform services (display, storage, input, transport, Wasm instantiation). It does not implement `CAR`, Lisp scheduling, the editor, or the Lisp filesystem. A native build uses the same semantic C runtime with file-backed disk and a deterministic event source. No browser dependency in the machine implementation.

### Execution tiers

- **T0 – interpreter:** decode and step, tracing exact boundaries; mandatory, authoritative implementation.
- **T1 – cached decoded blocks:** optional lightweight tier for hot code not yet translated. Same operations, no duplicate semantic paths.
- **T2 – Wasm compiled blocks:** AOT and JIT use identical IR and emitter. Initially compile a block, not an entire Lisp function; use conservative guards and runtime helpers. Later compile multiple blocks of a single FEF into one function and specialize hot operations.
- **Reference:** `usim` with a trace/export patch, optionally cross-check `muir-sim`. Never claim agreement merely because both our execution tiers use the same erroneous implementation.

## 3. Freeze the historical machine contract

The late CADR system is not necessarily identical to early descriptions of macrocode. Use the exact versioned system sources and microcode-323 behavior as authority, with the 1979 macroinstruction specification and the manual as explanations [1–6]. Do not mix constants from different generations or modern QUUX extensions. Historical code conventionally uses octal; convert carefully and keep octal diagnostics.

Generate or transcribe a machine-readable **profile** from the selected release. Store the derivation, source paths, release hashes, observed behavior, and tests next to every definition. Profile fields:

| Category | Required entries |
|---|---|
| Word layout | datatype and CDR codes, pointer width, fixnum ranges, tag normalization, special markers, immediate encodings |
| Macrocode | instruction classes, masks and shifts, destination and addressing selectors, branch extensions/conditions, miscellaneous dispatch indices and arities |
| Memory | system communication words, area/region metadata, page and map bits, disk/page geometry, memory-mapped I/O locations |
| Compiled functions | FEF header, code offset and length rules, entry selection, argument description, literals, function/map flags |
| Execution | stack frame layout, return dispositions, stack group records, binding/cleanup records, saved registers, trap and restart conventions |
| Microcode entry interface | U-entry dispatch/table layout, microcode variables exposed to Lisp, special registers, internal/physical access primitives, GC and VM hooks |
| World format | band identification and version, SYS-COM, disk labels/partitions, word order, warm boot procedure and bootstrap entry |

An operation catalog must include `id`, encoding, operands, stack effects (including conditional effects), state read/write set, possible traps and resumption rules, possible allocation/GC, external effects, native handler, reference source/test, and status. Mark unverified values explicitly. Generate decode tables and documentation; never invent missing opcode numbers. Enumerate *all* 65,536 16-bit encodings, classifying legal, reserved, extension-prefix, and invalid encodings; follow actual extension-word rules. This is a completeness audit, not an assertion that every bit pattern is an independent instruction.

**Source priorities:** the pinned `ucadr/uc-parameters.lisp`, `ucadr/uc-macrocode.lisp`, associated microcode routines and assembled symbol maps; then `sys2/disass.lisp`, compiler emitter and `man/code.text`; then experimental traces. Locate actual names in the release tarball (paths here are source-tree navigation hints, not a verified per-file checkout). If docs disagree with System 100, record the discrepancy and test the selected machine.

## 4. Guest memory and object model

A CADR Lisp word contains a 24-bit payload, a 5-bit datatype, a user-control bit, and 2 CDR-code bits [3]. These are architectural data. Preserve the raw 32-bit word including control bits; access semantics depend on the operation, so stripping metadata on every load is wrong. The virtual address space is word-addressed: 2^24 words × 4 bytes = 64 MiB. CADR hardware pages are 256 words (1 KiB), not Wasm's 64 KiB pages [1].

```
31 30 | 29 | 28         24 | 23                         0
 CDR  | U  |   datatype   |     pointer or immediate
```

```c
/* Proposed portable runtime definitions, not historical source. */
typedef uint32_t Q;
typedef uint32_t VAddr;  /* word index; validate against profile */
#define Q_PAYLOAD  UINT32_C(0x00ffffff)
#define Q_TYPE     UINT32_C(0x1f000000)
#define Q_USER     UINT32_C(0x20000000)
#define Q_CDR      UINT32_C(0xc0000000)
static inline uint32_t q_type(Q x) { return (x & Q_TYPE) >> 24; }
static inline uint32_t q_payload(Q x) { return x & Q_PAYLOAD; }
```

### 4.1 Backing store

Reserve a 64 MiB canonical virtual word array and an auxiliary per-guest-page table (65,536 entries). Allocate runtime metadata, generated-code buffers and host queues separately within the Wasm memory. Use a fixed heap base/alignment, export it through the ABI, and use checked offset arithmetic. Set a fixed initial memory budget (e.g. 128 MiB including runtime, tune after profiling), rather than relying on `memory.grow`. Host views must still be rebuilt if growth is enabled. Native targets use the same offsets and word order.

For first bring-up, normal mapped resident pages have identity backing in this virtual array. This is not equivalent to pretending every page is valid. Maintain logical map validity, read/write permissions, accessed/dirty state, page role, GC transport state, device classification, and mapping epochs. Some guest code may inspect or mutate physical mappings, and disk DMA may use physical addresses. Represent a physical-frame-to-virtual-page mapping, or use a page-indexed backing indirection where aliases are present. An identity fast path is legal only when the mapping contract permits it. Never lose alias coherence. Validate whether System 100 reads or writes map entries directly and preserve the observed encoding. Start with the profile's guest physical-memory budget; increasing residency beyond it is a later change.

Reserve explicit ranges for memory-mapped device space. An access to an unmapped or special range must invoke a handler or a precise guest trap, never become a host OOB or a read of zero. Guest words and host C pointers are distinct types. Disk, checkpoints, trace records use explicit little-endian encoding chosen by our format; decode historical file byte order using fixtures, not host casts.

### 4.2 Memory access taxonomy

| Access | Semantics |
|---|---|
| Raw read/write | Exact representation for low-level primitives; preserve relevant CDR/control bits; still enforce address/device rules and code invalidation. |
| Typed read / follow | Resolve applicable forwarding cells, external value cells, unbound/trap markers, GC transport and monitoring behavior. |
| Typed store | Correct tag/CDR handling, GC/write barriers, dirty/accessed state, invalidation; distinguish replacing a value from changing the representation. |
| Code fetch | Correct halfword order and PC convention; fetch only within valid executable object/entry or documented guest operation; preserve cross-page traps. |
| Physical/map access | Apply guest-physical mapping and alias semantics; maintain logical tables, cache coherence, and observability. |
| Device access | Dispatch to virtual device with guest-visible width, ordering, status and interrupt semantics. |

All paths (interpreter, compiled code, DMA, debugger, host file import) use these contracts. Centralize the slow paths. A compiler may inline only a proven fast path, guarded by appropriate mapping/type/GC/code assumptions, and must branch to the same helper on failure. Low-level raw writes are not a bypass around invalidation.

### 4.3 Objects

Keep NIL and T as the original world objects, not host booleans. Implement exact operations on fixnums (signed payload extraction, overflow to the appropriate arithmetic path), bignums/float encodings, symbols, arrays and strings (including displaced/packed cases), lists, locatives, closures, stack closures, instances, select methods, FEFs and forwarders. Exact datatype numbers and user-control-bit meanings are profile data.

CDR coding is not optional: a list cell's tail may be implicit in the next word, explicit, or NIL. `CAR`, `CDR`, `RPLACA` and `RPLACD` must honor the actual CDR codes and list transformations, including representation changes that require forwarding/transport. Do not convert everything into pairs of host pointers. Respect the distinction between a tagged value and the physical word in which it resides. An observable `EQ` operation uses guest identity semantics, not host pointers or WasmGC references.

## 5. Machine state, FEFs and calling convention

### 5.1 Canonical state

A VM structure in the core's linear memory holds only the architectural state not already in guest memory and runtime bookkeeping. Proposed fields (map to actual microcode variables after source/trace investigation):

```c
struct LmState {
    uint32_t pc_word, pc_half;  /* canonical instruction location */
    VAddr fef, active_sg;
    VAddr ap, lp, sp, frame;    /* argument/local/PDL/frame locations */
    VAddr bind_sp;
    Q value, indicators;       /* exact representation defined by profile */
    uint32_t pending_call_id, return_disposition;
    uint32_t pending_events, irq_mask, gc_epoch, code_epoch;
    uint32_t budget, status;
    /* Profile-specific registers, multiple values, binding/cleanup
       and continuation records are included after the state audit. */
};
```

The above is an internal design sketch, not the hardware register list or a fixed layout. Guest-visible frame/stack-group contents must match the historical representation exactly; private fields may mirror values but must synchronize at boundaries. Use word+half internally rather than guessing whether a trace's displayed PC is a byte, word or halfword index. Document conversion, validate with original disassembler, and test branches across halfwords and pages.

Explicit guest continuations are mandatory. Do not implement normal guest function calls as recursive C calls or irreversible nesting of Wasm frames: a stack group can suspend or be resumed later, nonlocal exits can discard frames, debugger code can inspect and alter locals, and GC can visit live objects. A host-side helper may use its own short-lived stack, but at every allocating/reentrant/suspending boundary guest roots and resumable state must be published.

### 5.2 FEFs

A compiled function is an original FEF: header, entry metadata, argument information, references/literals, and packed macroinstructions. The symbol function cell can refer to a FEF; function dispatch also has other object types [4,5]. Never replace a FEF with a native function index. Decode and validate the real object boundaries/entry points before compiling. Use only known metadata or executed entry points to discover code; arbitrary words in the constant area may resemble opcodes. Verify whether particular compiled code includes inline data or extension words. Preserve original FEFs for `DISASSEMBLE`, self-inspection and redefinition.

### 5.3 Call protocol

`CALL` opens an invocation and establishes the destination for its result; it need not transfer control immediately. `CALLO` is a no-argument invocation. Argument destinations such as `D-NEXT`/`D-LAST` participate in constructing a call and the final argument transfers control. Some operations produce condition/indicator state rather than simply pushing a value. This makes lowering every macroinstruction to a simple one-value stack operation insufficient [5].

Implement the call machinery in stages: ordinary fixed-arity FEF, optional/rest/keyword argument behavior where present in the target, dynamic/special bindings, closures, interpreted functions and evaluator dispatch, flavors/instances, U-entry/microcoded functions, multiple values and nonlocal transfer. Preserve return destination and caller PC across error paths and interrupts. Include argument checking, unbound and wrong-type traps, apply/funcall, stack overflow, recursive calls, pending call blocks and nested argument evaluation. The interpreter and compiled blocks both call the same `enter_call`, `deliver_result`, `return_from_frame`, binding and unwind machinery.

A minimal example, using conceptual names (not a real opcode listing):

```
CALL   FEF|f -> D-PDL     ; create pending call, return on stack
MOVE   ARG|0 -> D-LAST    ; supply last argument, enter callee
...                       ; resumption at next guest PC
```

A compiled block returns to the dispatcher after a call until frame, root and unwind invariants are proven. Cross-function inlining is deferred; no tail-call optimization that erases debugger-visible frames.

## 6. Macroinstruction decoder and reference interpreter

Build a generated dispatch table from the profile, with distinct decode, effective-address, operand acquisition and destination phases. Decode is pure and must not access guest data beyond the code stream. Evaluating an operand can have side effects (stack pop, forwarding, traps) and cannot be reordered indiscriminately. The decoder emits a typed `DecodedOp` with raw instruction(s), normalized class, operand specifiers, immediate values, destination, guest PC and next PC. Preserve exact legacy branch-PC conventions and conditional stack behavior.

Implementation groups:

| Group | Required behavior |
|---|---|
| Data movement/list | MOVE, CAR/CDR family, stack/local/argument/FEF references, literal references, mutation |
| Control | branches and extensions, condition/indicator behavior, call/open/final argument, return |
| Arithmetic/logic | fixnum arithmetic, comparisons, bit operations, sign/overflow, generic-number fallback |
| Stack and bindings | pushes/pops, binding stack, unbinding, cleanup, multiple values, nonlocal return |
| MISC and special dispatch | indexed primitives, arity, destination, direct/indirect U-entry calls; precise unknown handling |
| System hooks | low-level access, paging/GC, stack groups, device and timing primitives, exception/restart |

The exact set is generated from System 100; this table is a work breakdown, not a replacement for the opcode specification. Build a coverage matrix from actual boot traces as well as static compiler output. The interpreter handles all verified legal cases and emits one structured result: `CONTINUE`, `CALL`, `RETURN`, `TRAP`, `YIELD`, `WAIT`, `HALT`, or `UNIMPLEMENTED`. For operations with partial architectural effects, record an instruction-specific continuation and exact restart point, not a universal retry of the whole instruction. No host exceptions as guest exceptions.

```c
LmExit lm_step(Lm *vm);
LmExit lm_run(Lm *vm, uint32_t budget);
LmExit lm_execute_op(Lm *vm, const DecodedOp *op);
```

An instruction not supported by the implementation fails with image/version, FEF name/address, raw words, decoded operation, stack/state, and a reference microcode entry when available. This failure is useful to drive coverage. Unsupported privileged operations must not silently succeed or return NIL. Distinguish invalid historical instruction (guest trap) from unimplemented legal instruction (runtime diagnostic).

## 7. Replacing microcode with native primitives

This is the largest compatibility task. Lisp macrocode does not define all semantics required by the OS; microcode implements both ordinary operations and services called directly by Lisp. Do not assume that translating every 16-bit opcode is sufficient to boot.

Create a primitive catalog, cross-referenced to the microcode assembler output and guest callers. Include all ways the guest can enter a routine: MISC index, U-entry object, explicit system primitives, trap callback, boot path and special register reads/writes. Group native handlers by the actual semantic contract, not by label alone. Model:

- Ordinary Lisp primitives: list and array access, symbol/value cell behavior, numbers, equality, characters, strings, bit fields, allocation.
- Execution machinery: frame entry/exit, catch/throw, unwind protection, dynamic binding, apply/eval dispatch, multiple values, stack-group switch/resume, traps.
- Memory machinery: raw and typed word access, forwarding and transport, areas, free pointers, write barriers, map and page operations, GC control and scans.
- Device/host interface: guest clock/interrupts, device register access, disk I/O and status, display, keyboard/mouse, Chaosnet.
- Microcode-dependent operations: read/write exposed variables and registers, U-entry references, runtime dispatch table changes; support what normal System 100 workloads require. Control-store editing, microassembling new firmware for execution and physical diagnostics are explicitly out of scope initially.

Define each entry's arguments, live-in roots, state changes, return disposition, traps, reentrancy, ability to allocate, and resumption contract. Derive semantics by running focused original microcode test cases in `usim`, using inputs synthesized by original Lisp functions where possible. Compare tagged output, heap writes, register/stack changes and trap state. Where the guest-visible effect depends on hidden microcode state, preserve that state in the runtime or expose an equivalent profile-specific model.

**No general microcode interpreter in the shipped engine.** If a particularly difficult operation needs a temporary development implementation, isolate it as an experimental oracle adapter; it does not count as a passing compatibility or release gate. A possible later research alternative is offline translation of a *specific* routine into a native helper, but this is not the primary plan and must not impose a CADR datapath on every macroinstruction.

## 8. Garbage collection, allocation, paging and traps

### 8.1 Garbage collection

Preserving the historical GC means preserving the behavior of its Lisp code *and* implementing its microcode cooperation. The original collector cannot just be linked in as a standalone C library. Start by documenting System 100 area/region layout, allocation pointers, root and stack-group handling, forwarding object types, transport/read and write barrier conditions, collection modes, and restart behavior. Do not assume later Symbolics/Ivory ephemeral GC semantics are identical.

Use the original Lisp-level allocation/GC policy and native implementations of the required primitives. For initial smoke testing a controlled image with collection disabled and bounded allocation can isolate other failures; it is not a correct production collector. The first usable release must enable the historical collection behavior, prove transport and pointer repair, and pass repeated forced collections. Do not silently replace it with host GC or a conservative scan. If a stop-the-world simplification is considered, treat it as an explicit compatibility mode and prove that the guest's exposed area/forwarding/trap operations agree before enabling it.

Roots include all Lisp-visible stack groups (not just the running one), bindings, pending calls, multiple values, trap/unwind continuations and any runtime-held guest references. Every compiled block must publish live references at any potentially allocating operation, trap, yield or call into Lisp. For v1, store all live values to canonical guest slots and use existing historical root conventions; any private root spill area needs an explicit collector contract. No opaque Wasm locals surviving a moving GC. Never pin the entire heap just to make compilation easier.

After movement or code-object reclamation, invalidate affected compiled objects, reset mapping/GC epochs and rebuild lookup tables. Conservative initial policy: invalidate all generated code on any moving collection. Reuse based on measured safe identity and code versions later. `WasmGC` is unnecessary and hides object addresses/representations that historical software observes.

### 8.2 Paging and faults

Support the logical guest paging contract, including map operations and fault/restart state. Derive reference behavior from the paging microcode, guest pager and `usim`. Guest pages are 1 KiB; host storage may use larger chunks but must not merge observable page state. Initially eagerly populate required image-backed pages and maintain guest mapping state; when the guest requires paging, native disk transfer implements the original semantics, including aliases and dirty/writeback state. Do not confuse eager residency with eliminating guest-visible faults. An asynchronous page read suspends via an explicit continuation; completion resumes once with the correct original fault/PC semantics.

### 8.3 Traps

Implement a typed internal trap record: class, guest PC, current FEF/stack group, operand/location and raw value, pending-call/continuation data, restart class and profile-specific fields. Convert it into the original Lisp error/debugger entry convention. Distinguish interrupt boundaries, type and unbound-variable errors, arithmetic overflow, page/protection faults, traps on access, and internal fatal failures. Host Wasm bounds/validation failures indicate a runtime defect or bad image, not a valid guest restart. The debugger must see the state it expects, even if the operation was running in compiled Wasm.

## 9. Shared AOT/JIT compiler

### 9.1 Lowering

Do not build a source-to-Wasm Zetalisp frontend. The guest compiler and QFASL loader already construct the FEFs. The translator consumes macrocode from live memory or a validated exported world and builds a conservative CFG. Start with single-entry basic blocks and bounded length (suggest 32–64 guest instructions; tune). Terminate at branches, calls/returns, unknown or restartable effects, scheduling/GC/IO boundaries, and code-page edges as needed. Track halfword PCs and branch targets, register/stack effect and possible traps in IR.

Use an IR with explicit effect kinds, e.g. `READ_TYPED`, `READ_RAW`, `WRITE_TYPED`, `PUSH`, `POP`, `CHECK_TAG`, `PRIM`, `DELIVER`, `BRANCH`, `COMMIT_PC`, `POLL`, `EXIT`. These are proposed internal IR operations. Preserve the original evaluation order and visible writes; initial codegen uses runtime helpers to ensure semantics. Only then introduce i32 arithmetic, tag guards, direct loads and stores, condition checks, constant folding of immutable instruction fields and elimination of redundant checks. Do not constant-fold mutable Lisp literals or function cells solely because they are in an FEF.

Use `i32` for Q words and addresses, `i64`/wider native helpers for overflow and exact arithmetic when needed. Check signed overflow explicitly; no C undefined behavior. Avoid host floating-point shortcuts that change guest number representations or NaN/rounding semantics. Wasm binary emitter writes canonical section/LEB encodings and validates branch depth, types, import signatures and size. Use an off-the-shelf validator in CI; no LLVM/Clang on the browser client.

### 9.2 Compiled block ABI

Uniform signature, e.g. `(param i32 state_offset) (result i32 exit_reason)`. The module imports the **same** core `WebAssembly.Memory`, plus a fixed set of core Wasm exports (not per-operation JS wrappers). Pass offsets, not host object references. Dispatch using an exported/imported function table with uniform signatures or a host-installed slot table; prototype cross-instance `call_indirect` and linker ABI early. AOT modules use the same interface. The core reserves table slots and validates installation; table indices are never guest-visible pointers. The simplest initial prototype may call a generated export from the host once per slice/block, but the final dispatcher stays in Wasm to avoid JS crossing for each instruction.

At block entry validate code identity, profile/ABI version, active debugger mode and relevant epochs. At each potentially trapping/allocating/reentrant boundary materialize PC, all committed stack/indicator/state effects and roots. On exit return a precise next PC or continuation in `LmState`. Budget is decremented in guest instruction units; guard backedges and ensure bounded host return. A block that exits early must account only for committed guest instructions.

```
block entry: check guard -> else EXIT_REDECODE
for each decoded op:
    check budget / needed pending event boundary
    set precise guest PC and continuation state
    perform verified fast path or shared runtime helper
    if exceptional: return reason with canonical state
    commit next PC and state
return EXIT_DISPATCH
```

This initially costs more stores than an optimizing JIT, but makes debugger, GC, and exact restart behavior tractable. Later register-cache stack top values between non-safepoint operations, with a verified spill map at all exits.

### 9.3 AOT

Create a host `lm-aot` tool that consumes the profile, image/checkpoint, and optionally a reference execution trace. AOT is macrocode translation ahead of execution, not a native binary built for one browser's CPU. Discover FEFs via object-aware scanning and/or trace-discovered entry PCs; reject ambiguous objects instead of scanning arbitrary data as executable code. Build a bundle of Wasm modules (batch blocks into modules, not one module per instruction). Include image hash, compiler/runtime ABI version, profile hash, block PC, source code hash, required mapping/GC assumptions, and offsets/relocation rules. No embedded host pointers. Conservative v1 AOT is tied to one exact image, checks code at installation and uses the same invalidation as JIT. AOT uses no speculative persistent binding of movable FEF addresses. Profile-guided AOT of boot and Listener hot blocks is the first useful deployment; lazily translate the rest.

### 9.4 JIT

Hot counters per `(FEF identity, entry PC, generation)` increment at dispatch, not every microinstruction. Initial thresholds (e.g. 128 block visits or 4,096 accumulated guest instructions) are tunable, not performance claims. Snapshot the validated code and relevant assumptions; emit Wasm bytes in C. Submit a bounded compilation queue to the worker host via JS, using asynchronous `WebAssembly.compile`/`instantiate` with the core's memory and helpers [9]. Continue interpreting pending blocks. On resolution, check generation/hash and guards again before installing the block. Drop stale or failed results; interpreter continues. Batch compilation, impose module and cache budgets (initially 32 MiB generated bytes, 1–2 outstanding jobs; tune), and use LRU eviction. Clear table entries and references when evicting; reclaim modules when no live calls remain. Track emitted bytes, compile time, hit rate, guard misses, stale jobs and runtime speed. AOT and JIT have one emitter; AOT code is just an eagerly populated cache.

### 9.5 Code invalidation and deoptimization

Canonical code in guest memory is authoritative. Every write to a page containing compiled code or its required immutable metadata bumps a version and invalidates dependent blocks, including debugger raw writes, disk/DMA, forwarding and alias writes. A write to an active block's assumptions must force exit before the next affected instruction. Track all code/extension pages read; mapping replacement or alias changes invalidate the same dependencies. Simpler initial implementation: global code epoch + per-page dirty generations, and flush all compiled code on any ambiguous write or GC move. No host-side page protections are assumed in browser Wasm.

A function redefinition changing a symbol function cell need not invalidate the old FEF if it remains valid and referenced by existing frames, **provided** the call dispatch rereads the current function cell. If adding direct call caches or inlining later, record and invalidate the symbol/call-site dependency. Never conflate a symbol identity with a compiled object identity. Avoid embedding mutable objects in Wasm code; on a GC epoch change compiled code returns to interpreter at a committed boundary. Single-step, breakpoints, instrumentation and debugger frame mutation use the same deoptimization path. A versioned side table stores host-only cache entries and never pollutes a saved guest image.

## 10. Boot, world images and self-hosted compilation

The selected release provides a source archive, a disk pack, standalone `LOD1-cold` and `LOD2-Exp` bands, an emulator archive/config and a README [2]. It specifies microcode 323 and the Sixth Edition (June 1984) manual. A load band is not a fully initialized running machine snapshot: PROM and microcode set up mappings, machine tables, stacks and the boot sequence before the Lisp top level executes.

### Stage A: reference export (development bring-up)

Boot the reference disk with its matching PROM/microcode using `usim`. Instrument the original macroinstruction dispatch loop at a boundary **before** the next instruction consumes operands. Use assembled microcode symbols and trace to locate it, not a guessed micro-PC. Record a manifest of source/image hashes, machine config, deterministic inputs and guest boundary.

Export the mapped virtual pages, physical frame and page-map information, backing disk identity and dirty blocks, SYS-COM/area/region metadata, flushed PDL stack cache (or a coherent exported copy), current FEF/PC/stack-group, frame and binding state, multiple values and pending call/trap/interrupt state, runtime-exposed microcode variables/table values, device state and event cursor. A VM boundary may still have pending state (e.g. a call already opened); export it or choose a boundary that provably lacks it. Convert internal hardware state to our semantic state format, not a raw C struct dump. Assert no outstanding disk write or pending microinstruction side effect. Validate by importing, running a few hundred then thousands of steps and comparing with the reference.

Choose two fixtures: an early boot dispatch boundary and a later quiescent Lisp Listener checkpoint. A late checkpoint speeds primitive discovery; it does **not** demonstrate cold boot. No dependence on the reference simulator in the deployed browser. If the late snapshot cannot be captured without losing state, first run tiny isolated FEF test worlds and instrument deeper until all state is identified.

### Stage B: direct band boot (release requirement)

Implement a read-only disk label/partition inspector, select the intended LOD, validate size, version, pointer width and byte order, parse the boot metadata and construct the exact logical initial mappings and communication area. Replicate the relevant PROM/microcode initialization at the semantic level: load band, install microcode-exposed tables/constants, initialize guest stack group and runtime values, set the correct first Lisp entry and boot flags. Use reference export to compare pre-first-instruction and first top-level state. Reuse the original Lisp boot and reinitialization code; do not hardcode reaching a post-boot Listener as a substitute. The first full release directly boots LOD2; direct cold LOD1 + QLD from sources is a subsequent self-hosting gate.

### Stage C: original compiler and world saving

Use the original Lisp compiler to load and compile new source. QFASL files are handled by the original guest loader; no separate host QFASL compiler/parser needed in the execution path. New FEFs are discovered automatically when executed; JIT should work for recompiled functions. Support the original `DISK-SAVE` path only after disk, paging and low-level primitives are correct. Validate by rebooting a saved band in our engine and, where compatible, in `usim` (document any paravirtual differences). Modern host-side ZL is useful for bootstrapping tools, not a substitute for the running OS [10]. The muir-sys rebuild guide demonstrates a self-hosted workflow [7].

## 11. Scheduling, host events and I/O

Preserve Lisp processes and stack groups. The core is single-threaded and runs a bounded instruction slice. Guest scheduler/stack-group-switch primitives perform the normal guest context transition; do not schedule each Lisp process independently as a JS worker. Track event arrivals, guest clock tick/sequence-break requests, masks and safe delivery points per the profile. Poll only at legal boundaries; a host frame yield is not a guest interrupt. Native reference mode injects events and clock values from a deterministic log. Interactive mode uses monotonic time plus an explicit clock conversion; host tab throttling should not corrupt guest scheduling.

```
worker: drain queued host input/completions
        run(budget) -> exit, dirty display, IO requests
        deliver screen updates; submit/complete IO
        yield to browser event loop or wait for event
```

No blocking main thread, no busy loop while the guest is idle, no reentrant callback into a running core. The host may end a slice early for responsiveness; the guest resumes from the same canonical state. Disk requests have IDs and explicit continuations. A completion is consumed exactly once. If the worker is terminated, restore from a consistent checkpoint or disk journal, not an in-flight host Promise. JSPI is optional; a baseline explicit state machine works without it.

### 11.1 Devices: preserve the expected interface first

| Device | Native/guest-facing contract | Browser implementation |
|---|---|---|
| Disk | 1 KiB logical blocks, guest controller/primitive requests, status, guest DMA semantics, interrupts | Immutable base image + block overlay, OPFS or IndexedDB fallback; validate ranges |
| TV | Original monochrome framebuffer geometry, address mapping, bit order, raster ops as observed | Canvas 2D dirty rectangles; optional OffscreenCanvas; render 1bpp with scaling |
| Keyboard | Historical Space Cadet key codes, modifier state, queue, interrupts | DOM key/pointer events, configurable physical mapping and visible special-key controls |
| Mouse | Original coordinates, buttons, deltas or device semantics | Pointer capture and coordinate conversion, release on blur |
| Time/interrupts | Guest tick registers, alarm/sequence-break semantics | Monotonic clock and scheduled event queue |
| Chaosnet | Guest packet/device interface, receive/transmit/status | In-process switch initially; optional browser tab peers or authenticated WebSocket relay |
| File services | Original Chaosnet file protocol or guest local-file path, preserving names and versions | Local virtual OZ service, limited import/export; optional host service adapter |
| Sound | Optional guest device behavior | Web Audio after gesture; defer if not required by boot |

Original display dimensions and exact register layouts are profile data; do not assume a modern desktop resolution. Preserve guest graphics/window code and expose its screen. Start with a headless framebuffer hash test and simple canvas renderer. Browser-reserved shortcuts need alternatives and an on-screen Space Cadet modifier palette. Prevent a guest from swallowing browser escape controls outside focused display.

### 11.2 Storage and persistence

Use read-only compressed/distributed base disk (verified digest) plus sparse 1 KiB logical-block overlay; coalesce host storage transactions as appropriate. Validate block ranges and overflow. Native file backend and in-memory backend implement the same request API. OPFS synchronous access handles can be useful in a dedicated worker; provide async IndexedDB fallback and a memory-only mode. Respect browser quota, private-mode failure and single writer; do not imply permanent storage on eviction-prone origins. Separate guest-native band saves from host VM checkpoints.

A host checkpoint is a versioned manifest, page image(s), architectural state, device queues/timers, disk overlay generation and hashes, and optional deterministic input cursor. Save only at a quiescent macro boundary with no in-flight requests (or record replayable continuations explicitly later). Commit immutable generation data first, then atomic/logged manifest pointer; retain previous valid generation. Simulate interrupted writes and reject torn snapshots. Exclude Wasm function table indices, compiled modules, C pointers and host handles. Restart rebuilds code cache and revalidates AOT. Provide explicit export/reset and never overwrite original disk bytes.

### 11.3 Networking

No external network is required for MVP boot to Listener. A local file server is important for a usable development environment; establish a small virtual Chaosnet network with the historical host/site configuration. Use original guest protocol code where possible, implement only server behavior needed for source loading/import/export. Investigate the original Mini/File protocols, filename versioning and binary modes. `ozd` and LM-3 Chaosnet tools are interoperability references [7,11]. Browser networking cannot send arbitrary raw Chaosnet frames; an explicit relay is an optional feature, not a requirement to execute the OS. Cross-tab networking uses origin-local messaging and per-world unique addresses, with bounded queues and separate trust domains. No automatic access to LAN or host filesystem.

## 12. Repository, build and public interfaces

Suggested independent sibling project; reuse unkernel host adapters only where licenses and interfaces fit. No dependency on Linux, FreeBSD, ARM64 JIT or their MMU. Use C17 for the core, TypeScript/ES modules for worker/UI, a small Python generator/test utility where it simplifies data extraction; keep generated artifacts reproducible. Clang/LLVM for C→Wasm32 (freestanding or small explicitly chosen libc); native Clang/GCC with ASan/UBSan. A Makefile or CMake build is sufficient; no runtime LLVM dependency. Node runs browser-style Wasm tests; optionally add a native Wasm engine later. No Docker required.

```
include/lm/{word,profile,state,memory,vm,host,codegen}.h
src/core/        memory, frames, calls, stack groups, traps, GC, pager
src/isa/         decode, effective-address and destination, interpreter
src/prim/        arithmetic, objects, system, VM/GC, devices
src/jit/         IR, wasm emitter, dependencies, dispatch/cache
src/image/       disk label, load-band boot, checkpoints
src/dev/         block, TV, keyboard, mouse, timer, chaos
src/host/        native and wasm ABI adapters
profiles/100/    sources.lock, word/ISA/primitive/layout tables, evidence
reference/       separately licensed oracle adapter / trace tools
web/             worker, JIT host, disk/OPFS, canvas, input, UI
tools/          fetch/verify, export/inspect, disassemble, AOT, trace-diff
 tests/          unit, golden, differential, fuzz, workload, browser
 docs/           design, plan, source provenance, compatibility matrix
```

Proposed stable API, not implemented yet:

```c
int lm_init(Lm *vm, const LmConfig *cfg, const LmHost *host);
int lm_boot_band(Lm *vm, LmDisk *disk, const char *partition);
int lm_restore(Lm *vm, const LmCheckpointReader *r);
LmExit lm_run(Lm *vm, uint32_t instruction_budget);
int lm_queue_event(Lm *vm, const LmEvent *event);
int lm_complete_io(Lm *vm, uint32_t request_id, const LmIoResult *r);
int lm_checkpoint(Lm *vm, LmCheckpointWriter *w);
int lm_install_code(Lm *vm, const LmBlockDesc *desc, uint32_t slot);
```

Host-facing pointers and lengths must be validated at every boundary. Use explicit ABI schema version/field offsets; `static_assert` checks native/Wasm layout; no serializing compiler-padded structs. Keep reference patches outside the core, using a subprocess and neutral trace interchange format. Proposed CLI: `lm inspect`, `lm disasm`, `lm run --engine=interp`, `lm trace`, `lm aot`, `lm compare`, `lm checkpoint`, `lm serve` (local static development server only). Browser options: `jit=0`, `aot=0`, trace, safe reset, disk import/export, keyboard help.

## 13. Verification and performance

### 13.1 Differential oracle

The reference is the original microcode running in `usim`, with `muir-sim` as an independent secondary oracle where useful. Reference trace export samples a consistent macroinstruction boundary. A pre-state includes canonical PC, FEF, current stack group, live register/value state, mapping metadata and pending continuation. After one macroinstruction (or a defined indivisible operation), record result PC, visible stack/binding/indicator changes, ordered semantic memory effects, trap class/restart data and I/O events. Raw reference microcode scratch registers/cycles are diagnostic, not required to match unless Lisp exposes them. Flush/reference-normalize the PDL cache when reading guest state. Replaying two engines with uncontrolled clock or input is not a valid differential test.

For pure deterministic slices compare full architectural state and dirty-page contents bit-for-bit. For allocating/GC or scheduling cases, fix reference state/input and compare exact representation when possible; if allocation/paging policy intentionally differs, define a documented equivalence (reachable object graph, guest-visible addresses where required, observable outcomes) and avoid masking defects with loose comparisons. Trap/retry and nonlocal exit tests compare the precise frame and PC. Store minimized failure reproductions with source/image hashes. Trace file size bound: incremental state deltas and periodic digests; full snapshots only at named checkpoints.

### 13.2 Test matrix

- Decoder: exhaustive 16-bit classification, extension bounds, halfword order, octal disassembly comparison against original `DISASSEMBLE`.
- Word semantics: all tag/CDR values; sign boundaries; NIL/identity; forwarding chains; malformed pointers; list mutation and displaced arrays.
- Calls: nested pending call blocks, zero and many args, recursion, closures, dynamic binding, wrong-arity and type errors, multiple values, throw/unwind, stack-group suspend/resume.
- Memory/GC: page boundaries, invalid pages and aliases, read/write/transport traps, moving collection while compiled code is active, root liveness, code invalidation on FEF mutation, DMA and raw store.
- Compiler: interpreter vs AOT vs JIT for valid generated sequences and real FEFs; randomized instruction streams with well-formed state; mutation while compile pending; cache eviction and invalidation; instruction budget/backedge tests; deliberately malformed module and image inputs.
- System: original Listener arithmetic, source compile/load, Zmacs edit/save, file open/list/read/write, windows and mouse, repeated GC, debugger break/continue, `DISK-SAVE`/reboot, host checkpoint power-loss simulation, multi-tab storage isolation.
- Security: malformed image/FEF/partition, huge offsets/lengths, invalid tags, guest infinite loops, bounded output/queues, origin storage isolation, rejected unauthorized host requests. Wasm sandbox alone does not protect our runtime's own memory from buggy guest-address arithmetic.

Run unit and native differential tests in CI, browser tests in Chromium/Firefox/WebKit as supported (feature-detect Wasm and storage; interpreter fallback if dynamic Wasm compilation is restricted). Fuzz disk/image/FEF and decoder parsers with libFuzzer; use ASan/UBSan and fixed seeds. Run long workload/forced-GC checks periodically; publish known limitations and exact profile versions.

### 13.3 Benchmarks and engineering targets

Measure native reference `usim` (host-compiled emulator), native macrocode interpreter, Wasm interpreter, AOT-only and JIT after warmup, with same workload, image, host and deterministic inputs where applicable. Distinguish cold download, decompression, instantiation, band load, first usable Listener, and warm resume. Report guest macroinstructions/sec, wall time, GC time, peak Wasm memory, compiled code bytes, compilation wall time, cache hit rate and UI p95 event latency. Test original compiler building files, recursive arithmetic, list/array workload, string/regex/editor search, rendering/scroll, filesystem transfer, and GC-heavy workload. Record interpreter instruction count as a consistent denominator; no comparisons of microcycle counts to guest macroinstruction counts.

Initial *targets*, not results: 128–192 MiB core memory budget, UI event response p95 under 50 ms while interactive (foreground desktop), host returns every ~5–10 ms or bounded instruction budget, a warm desktop resume under 2 s excluding network, and at least 2× speedup on two hot macrocode-heavy workloads with JIT versus our Wasm interpreter. Gate optimization on measured profiles; initial helper-heavy JIT may not improve all workloads. Report negative results honestly. First correctness gates precede performance targets.

## 14. Licensing, provenance and distribution

The recovered 1980 MIT source snapshot is identified as MIT-licensed by its preservation mirror [12]. The **System 100.0 release README explicitly declares AGPLv3-or-later**, and muir-sys and muir-sim use AGPLv3-or-later [2,7,13]. Do not infer a permissive license for the complete System 100 disk from the earlier snapshot. Review the release's included license and inventory source, binaries, fonts, documentation, original and changed microcode, tools and third-party code. Keep notices and corresponding source. The simplest default proposal is AGPLv3-or-later for the integrated project/distribution (verify dependencies and license compatibility first). If a permissively licensed independent runtime is desired, implement it independently, use oracle via external interface, separate historical guest artifacts, and audit combined distribution/network obligations; separation is not a legal guarantee. Do not copy AGPL implementation code into an incompatible permissive core. The user has not selected a license; treat this as a proposed policy requiring review.

The browser build is a software distribution: ship or link exact corresponding sources and reproducible build instructions, including modifications, for the delivered components as required. Keep a machine-readable manifest and source lock file with URLs, exact revisions/digests and license for each artifact. Start with user-supplied image in developer mode until redistribution audit is complete. Do not bundle Symbolics Genera or proprietary machine images. unkernel has mixed GPL/MIT components; verify individual host files before reuse [14].

The public page should default to offline execution (after downloading necessary assets), request explicit file imports, and avoid silently exposing guest content to external servers. CSP must permit intended Wasm compilation; test policies and fall back to interpreter where JIT is unavailable. No telemetry by default. Limit disk/image sizes, CPU budgets and generated module sizes. Treat imported worlds as untrusted: bounds-check every decode, mapping, guest DMA and host bridge. The host controls capabilities, not arbitrary guest-supplied URL/path calls.

## 15. Risks and open investigations

| Risk | Mitigation / exit gate |
|---|---|
| Macrocode semantics incomplete in written docs | Exact release source plus reference traces; catalog and opcode coverage before boot promises. |
| Boot relies on hidden microcode state | Export at verified boundary, compare early state, explicit semantic bootstrap; fail closed. |
| Collector and pager require observable microcode/physical semantics | Implement contract and aliases; force GC/page tests early, not after JIT. |
| Original debugger/stack groups conflict with native call stack | Explicit guest frames and continuations, spill roots, conservative dispatcher and deopt. |
| MISC/U-entry surface larger than expected | Instrument boot corpus, group by semantic helpers, prioritize coverage, record unsupported calls. |
| Generated code observes stale metadata or moved objects | Epoch guards, dependency tracking, raw-store and DMA invalidation, discard pending JIT on stale generation. |
| Self-modifying microcode needed by common workflows | Inventory actual use; support semantic variable/table updates or clearly exclude unsupported custom microcode. |
| Host module/table overhead dominates | Batch modules, call core helpers without JS per op, profile before optimizing. |
| Historical release includes license/provenance ambiguity | Artifact-specific review before public distribution, independent core policy. |
| World boot and rebuild require network sources | Original disk and local OZ service, pinned source archive, offline fixture. |

**Unresolved prior to implementation:** exact opcode masks/dispatch and complete MISC/U-entry table for microcode 323; actual frame and stack-group layouts; GC/paging routines and exposed microcode state; exact direct load-band initialization sequence; historical disk byte order and display register mapping for the chosen pack; trace export completeness; browser cross-module ABI prototype; licensing of the precise image and components. These are explicit early deliverables in [plan.md](plan.md), not details to guess. This specification does not claim a working port, completed ISA extraction or verified performance. No source build, emulator run or image audit was performed for this draft.

## 16. Primary references and source map

All links below are research references; pin immutable revisions and hashes during milestone P0. Historical source paths in section 3 should be checked against the release, not the head of an evolving fork.

1. Knight, Moon, Holloway, Steele, [CADR microprocessor documentation (HTML)](https://tumbleweed.nu/r/lm-3/uv/cadr.html), especially overview, memory mapping, interrupts, disk, and I/O. Historical macro/micro distinction and 24-bit virtual memory; page and block geometry.
2. LM-3, [System 100.0 release archive](https://tumbleweed.nu/system-100-0-release/) and [release README](https://tumbleweed.nu/system-100-0-release/README), [reference configuration](https://tumbleweed.nu/system-100-0-release/usim-100-0.ini). Includes band/disk/source/emulator packages; version 323 and licensing. [LM-3 project index](https://tumbleweed.nu/lm-3/).
3. LM-3, [Notes on the Lisp Machine](https://tumbleweed.nu/r/lm-3/uv/lmnotes.html), especially macrocode trace, inner system, word layout, boot notes. Several sections are incomplete, so not a standalone ISA specification.
4. Stallman, Weinreb, Moon, [Lisp Machine Manual](https://tumbleweed.nu/r/lm-3/uv/chinual.html) (HTML preliminary seventh edition, System 99). Use the Sixth Edition from the LM-3 index alongside System 100. Language, stack groups, errors, files, areas, compiler and window system.
5. [Lisp Machine Macro-instruction Set (1979 scan)](https://bitsavers.org/pdf/mit/cadr/Knight-LISP_Machine_Macro_Instruction_Set-1979.pdf), early architectural reference; not version 323. [System source tree](https://tumbleweed.nu/r/sys/) and [CADR source navigation](https://muir.metebalci.com/cadr/) identify the actual macrocode/disassembler files. The scan and individual Fossil file pages were not fully accessible in this research session; obtain the release tarball before extracting precise fields.
6. [usim simulator and tools](https://tumbleweed.nu/r/usim/): debug macrocode tracing, diskmaker, lod and disk utilities; use the release-specific version first. [System 100 emulator package](https://tumbleweed.nu/system-100-0-release/usim-2023-03-24.tar.gz).
7. [muir-sys CADR branch](https://github.com/metebalci/muir-sys/tree/cadr), [build/rebuild guide](https://github.com/metebalci/muir-sys/blob/cadr/docs/building.md), [project overview](https://muir.metebalci.com/system/): reconstructed self-hosted builds and newer system, source navigation. Do not target its QUUX main branch initially.
8. Withington et al., [The Symbolics Virtual Lisp Machine (1994 extended abstract)](https://www.chai.uni-hamburg.de/~moeller/symbolics-info/literature/VLM.html): high-level ISA implementation, tagged memory, traps and barriers on commodity hardware. Different ISA; design precedent only.
9. [WebAssembly JS API](https://webassembly.org/getting-started/js-api/), [JS API specification](https://webassembly.github.io/spec/js-api/), [MDN loading/running Wasm](https://developer.mozilla.org/en-US/docs/WebAssembly/Guides/Loading_and_running): dynamic compilation, shared import memory and linking. [OPFS](https://developer.mozilla.org/en-US/docs/Web/API/File_System_API/Origin_private_file_system) and [sync access handle](https://developer.mozilla.org/en-US/docs/Web/API/FileSystemSyncAccessHandle) for worker storage.
10. [ZL: Zeta Lisp for Common Lisp](https://tumbleweed.nu/r/zl/doc/tip/README.md) and [ZETA bootstrap tools](https://tumbleweed.nu/r/zeta/): host-side assembly/cold-load generation, not a full modern Zetalisp implementation.
11. [ozd associated machine](https://muir.metebalci.com/ozd/) and LM-3 index for Chaosnet and file-service resources. [RFC 1073 NFILE](https://www.rfc-editor.org/rfc/rfc1073.html) is a later protocol reference; determine System 100's actual protocol.
12. [Authorized MIT source release](https://unlambda.com/mit/index.html), [1980 source mirror](https://github.com/mietek/mit-cadr-system-software) (MIT license per mirror, older than System 100).
13. [muir-sim](https://github.com/metebalci/muir-sim): secondary CADR oracle, AGPL. [CADR machine overview](https://muir.metebalci.com/cadr/).
14. [unkernel](https://github.com/pithings/unkernel): kernel-as-Wasm, native guest ISA translation, host devices, and tiered execution. Architectural precedent and possible host adapter reuse; not a requirement to link Linux/ARM64.
