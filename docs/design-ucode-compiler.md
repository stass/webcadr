# T1: the microload compiled to Wasm

T1 is the release microload's control store compiled, when the page is
built, to one WebAssembly module that the worker loads beside the core.
It is the tier of [the engine design](microcode-engine.md) 11.3 and
[design.md](../design.md) 9.3; this document is its design. T0, the
microinstruction emulator, stays the specification: T1 is T0's step with
the fetched word known in advance, and wherever it has nothing to gain it
hands the step back to T0.

"Engine" means `docs/microcode-engine.md`. A *step* is the execution of
one microinstruction. Sizes are decimal.

## 1. Problem and evidence

### 1.1 What is asked

T0 spends most of a step on work that depends only on the word it
fetched: the run loop decodes the word to see whether it is a
macroinstruction boundary, the step fetches it, decodes it again,
classifies it, and branches on its class and field values. The control
store does not change after the PROM has loaded it, so that work has the
same answer every time an address executes. T1 does it once, at build
time.

The requirements, all from engine 11.1 and 11.3:

1. T1 never executes a word other than the one the fetch source would
   deliver.
2. Wherever control leaves compiled code, the whole machine state is the
   state T0 would hold.
3. The semantics stay in one place. Compiled code reaches every effect
   through the function T0 uses.
4. Nothing is compiled, and no compiler exists, in the deployed runtime.
5. Two builds give the same bytes, the module's size is bounded, and a
   module for another control store or another core is never entered
   (the key pairs the module with the control store and the emitter; the
   build and the manifest pair it with the core: 6.2).
6. T1 lands only if it runs at least twice as fast as T0 (section 12).

### 1.2 Evidence

Every figure below was taken on a host that other work shared, and is
provisional until a quiet-host rerun (engine 11.5). The results
repository is `webcadr-results`; each record is cited by path and commit.

| Fact | Value | Source |
|---|---|---|
| T0's speed on the deterministic boot | 15.99 M steps/s native, 14.17 M in Wasm under Node, to boundary 50,000,000; 14.4 and 12.7 M to boundary 200,000,000 | `2026-12-05-s6.2-decode-cache/README.md`, commit `3a05c79`; `2026-12-05-s6.1-boot-baseline/README.md`, commit `e303ce3` |
| What a cache of decoded fields gains | 1.22 times native, 1.26 times in Wasm: decoding is about a sixth of a step, and there is no decode cache (engine 11.2) | the S6.2 record |
| Steps per macroinstruction at the idle Listener | 36.87, in one steady loop that is 97.5% of the boot window (H13) | the S6.1 record |
| OA modification in effect | 0.92 to 0.94% of executed words, at 58 to 66 addresses (H14) | `2026-12-05-s6.3a-h14-h16/README.md`, commit `f6dd7b8` |
| Control-store and dispatch-memory writes | 28,833 and 4,096, all by PROM words during the load; none after it in the boot or two Listener sessions (H14). The compile and collector workloads are open (P8) | the S6.3a record |
| A module of 16,384 instructions cut into one function per block | 2,726 functions, 0.7 to 1.3 MB; compiled and instantiated in under 45 ms by V8, SpiderMonkey and JavaScriptCore; each engine's optimising tier runs it 1.3 to 4.0 times faster than its baseline tier (H16) | the S6.3a record |
| The same module cut into one function per instruction | 3 to 7 times slower in every engine, and below the baseline tier in SpiderMonkey. Each instruction costs one `call_indirect` from the core's instance into the module's and a return: 17 to 24 ns | the S6.3a record |
| The worker's start-up allowance | none measured: the spike gives tens of milliseconds, and the allowance is 1 s, provisional | section 13, P3 |

Two limits of the H16 spike matter here. Its instructions were synthetic,
so its speeds say nothing about T1's; what carries over is the shape:
module size, function count, imports, and a dispatcher in the core that
enters the module through the function table. And each of its block
functions had one entry, at the block's first address; the entry at any
address that section 4.3 uses was not measured (P4).

### 1.3 What T1 specialises

Three pieces of T0 are the whole of what T1 specialises.

**The step** (`step()`, `src/cadr/step.c`). It numbers its own rules:

| Rule | What `step()` does |
|---|---|
| 1 | Fetches the word at `upc` from the fetch source |
| 2 | Unless the step is inhibited: ORs in the OA register, decodes, classifies the word (`word_forms`), and stops `UNIMPLEMENTED` with no effect on a stop form or on a word that conflicts with a due stream advance |
| 3 | `upc = unpc`, `unpc = unpc + 1`, OPC slot 0 gets the executing address |
| 4 | Takes the control-store write and the stream advance the previous step left, clearing those pending fields |
| 5 | Delivers a read's word to MD when it falls due |
| 6, 7 | An inhibited step clears `inhibit` and executes nothing; otherwise OA is cleared and `execute()` reads the sources, computes, writes the destination or makes the transfer, then a POPJ. Either ends with the stream advance if one is due or the word is a DISPATCH that advances |
| 8 | Stores the control-store write taken in rule 4 |
| 9 | `lm_cadr_fetch_end_step`: completes a PROM-disable change due from the step before, and makes due a change this step's mode-register write made |
| 10, 11 | Publishes the measurement structure's marks; counts the step |
| 12 | Sets the halt; reports a bus access that stopped, or the halt |

`step()` keeps its *working values* in one structure for the length of
the step: the executing address and word, the stream's state as the step
began, the two source values, and whether a bus access stopped.

A bus `FAULT` ends the step where it occurs: `execute()` or `advance()`
returns false and `step()` returns at once, with rules 8 to 12 not done.
A bus access that answers `UNIMPLEMENTED` is recorded and the step goes
on to rule 12, which reports it.

**The run loop** (`lm_cadr_run()`, `src/cadr/run.c`). Before a step it
finds whether the step is a macroinstruction boundary (`boundary_of`:
the next word, not inhibited and not from the PROM, is a DISPATCH that
does not write dispatch memory, and its dispatch address is the one the
microload record names), applies the deterministic-time rule, returns
`BOUNDARY` if the caller asked for boundary stops, tests the budget, and
does the boundary's deliveries. It charges one unit for a step and one
for each unit of device work the step did. A step costs at least one
unit, so a call never takes more steps than its budget, and
`lm_cadr_run_to`, through which the hosts run, relies on that to stop at
an exact step count.

**The fetch source** (`src/cadr/fetch.c`). It owns the control store,
the PROM and the mode register, counts a *generation* that every change
to what a fetch returns increments, and answers the *lookup*: the
microload record whose key is the SHA-256 of the control store, computed
at most once in a generation and never while the PROM is enabled (engine
3.6).

## 2. The construction

> A **block** is a run of consecutive steps that T0 would take from a
> **quiet** state, emitted with each step's word as a constant. Machine
> state stays in the machine structure throughout, and every effect is
> made by the function T0 makes it with. The run loop enters a block
> only when the machine is quiet, the fetch source says the module is
> for the control store in force, and the budget covers the block; in
> every other case it takes T0's step.

*Quiet* (section 3.1) means that the pending group holds nothing but a
read in flight: the step is not inhibited, `unpc` is `upc + 1`, OA is
zero, and no stream advance or control-store write is due; and the
fetch source answers no code while a PROM-disable change is due (3.3).
From a quiet state with code in force rules 2, 4 and 8 of `step()` have
nothing left to do at run time, and rules 1 and 3 store constants.

A word the emitter does not handle is *declined* (section 4.1): its
address belongs to no block, so T0 executes it. Declining is always
correct, because T0 executes any word. Which words are compiled is
therefore a question of speed only, and no argument for T1's
correctness depends on the list.

### 2.1 What follows from it

Each property the engine asks for is a consequence of the construction,
and none needs a list of cases:

* **No stale word.** The entry test is the fetch source's own answer
  (3.3). After any change it is "no code" until a lookup has computed
  the new digest. No compiled word writes the control store, because the
  JUMP that does is declined. The one change compiled code can cause, a
  mode-register write that reaches the fetch source through the bus,
  makes the operation that made it return *exit* (5.3).
* **T0's state at every exit.** Compiled code keeps no machine state in
  Wasm locals. Each store T0 makes to the machine structure, compiled
  code makes to the same field in the same order, so an exit is a
  `return` and has nothing to write back.
* **OA modification** has no rule in the emitter. A step that follows a
  nonzero OA write is not quiet, so T0 executes it.
* **Macroinstruction boundaries** are found by the run loop's unchanged
  test. A DISPATCH is compiled only as the first step of a block (4.2),
  so the run loop's work before a boundary is done before the boundary's
  DISPATCH in either tier, and the module holds no fact of one microload.
* **The budget is exact.** A block is entered only when the units left
  cover the most steps a block can retire (3.2), so a run takes the
  steps T0 would for the same budget, and `lm_cadr_run_to` stops at the
  step count it was given.
* **Dispatch memory** is read by T0's DISPATCH function at run time.
  Nothing in the module derives from it, and it is neither an input of
  the emitter nor part of the key.
* **Stops.** A word with a stop form is declined, so T0 stops on it with
  T0's report. A bus stop reaches compiled code as an operation's status.
* **Staging.** An emitter that declines every word already emits a
  correct module. Each class of instruction is added without changing
  what is correct, only what is fast (section 14).

### 2.2 What it adds, and what it asks of a maintainer

Concepts added: the quiet state; the declined word; the block and its
tail; the operation vector and its three-valued status; the table of
inline forms (5.4); the key and the fetch source's code answer (3.3).

Obligations added, each failing loudly when missed:

| A change to T0 | What T1 needs | How a miss shows |
|---|---|---|
| A field added to the pending group | The quiet test says which value is quiet | A static assertion on the pending group's size beside the quiet test fails the build when the size changes. A field that fits in padding passes it, and shows in the harness's quiet row once the field has the test of a step that reads it |
| A working value that `step()` sets at the start of every step | Compiled rules 1 and 3 store it, or only the first step of a block may read it (5.2) | The interface table records the size of the working values, so the Wasm build fails until the table is revisited |
| A new way to change what a fetch returns | Nothing: it increments the generation in `fetch.c`, as the engine's invariant already requires | The fetch-source seeds of engine 12 |
| A helper of `execute()` that has an effect | It is an operation: a body that takes the word's fields and the step's values it consumes, and an entry that decodes the working values' word, calls the body and returns a status through the one funnel (5.2, 5.3) | The code ABI version changes, so an old module is refused; the equivalence harness |
| A change to the order of `step()`'s or `execute()`'s effects | The emitter's step follows (5.1) | The equivalence harness compares the whole state at every exit; the edit to the emitter changes the code ABI version (6.2) |
| A field moved in the machine structure | Nothing by hand: the offset table is asserted against the Wasm build's layout and is part of the code ABI version (6.2) | The Wasm build fails |

Nothing is removed from T0. Its helpers have one shape that serves both
callers (5.2): each is a body that takes the word's fields and the step's
values, which the interpreter calls with the fields it decoded and
compiled code through an entry that decodes the word the working values
hold, so both run the same code for every effect.

T2 (engine 11.4) has its own design. What it takes from this one is the
step of section 5 and the operations.

## 3. Entering and leaving compiled code

### 3.1 The quiet state

A machine is quiet before a step when all of these hold, each tested on
the field's stored value:

| Field (engine 3.1) | Quiet value | Otherwise |
|---|---|---|
| `upc` | below 16,384 | a state image supplied a wider value, which T0's first step masks |
| `unpc` | `upc + 1`, with 16,383 followed by 0 | the step is in the delay slot of a transfer |
| `inhibit` | false | the step executes nothing |
| The OA register | 0, all 64 bits of its field | the step's word is modified |
| A stream advance due | none | the step ends with an advance and may stop on a conflict (rule 2) |
| A control-store write due | none, with its address and word 0 | the step ends by changing the control store |

A PROM-disable change due is not among them: the step it is due in ends
by changing the fetch source, and while it is due the fetch source
answers no code (3.3), so no block is entered and `quiet()` need not
test it.

A read in flight (`md_due`, `md_word`) may have any value: reads are
frequent, and every compiled step delivers MD as rule 5 does.

The quiet value of each pending field is the value `step()` leaves it
with when the step sets nothing, so a compiled step that does not touch
the field leaves what T0 leaves. That is why the control-store write's
address and word are tested and not only its due flag: rule 4 zeroes
them at every step. The state image reader refuses an image that
carries them without a write due, so the test costs two compares and
excludes nothing a loaded machine can hold.

One function, `quiet()`, beside `step()`, makes the test. Nothing else
in the tree decides whether compiled code may run from a state.

### 3.2 The run loop

`lm_cadr_run` keeps its loop and its order of tests. One line changes:
where it called `lm_step`, it calls `retire` with the units left, and
`retire` enters a block if it can and otherwise takes T0's step.

```
retire(m, measure, bus, units, stop):
    enter = lm_cadr_fetch_code(m->fetch)          (3.3; NULL: no module in force)
    if enter == NULL or not quiet(m) or units < LM_T1_BLOCK_STEPS + 1:
        return t0_step(m, measure, bus, stop)

    before = m->counts.steps;  mode = lm_cadr_fetch_mode(m->fetch)
    s = the working values, as step() builds them, and the bus's work count
    status = enter(&s, m->upc)                    calls table slot LM_T1_SLOT_BASE + upc

    if status == FAULT:                           the faulting step is not counted,
        m->stopped = *stop;  return FAULT         and rule 9 is not done: as step()
    if m->counts.steps == before:
        return t0_step(m, measure, bus, stop)     a declined address
    lm_cadr_fetch_end_step(m->fetch, mode)        rule 9 of the block's last step
    if s.access_stopped:
        report UNIMPLEMENTED as rule 12 does;  m->stopped = *stop
        return UNIMPLEMENTED
    return OK
```

`t0_step` is T0's step: `step()`, and the stop record copied to
`m->stopped` when it returns `UNIMPLEMENTED` or `FAULT`. In the core it
is written inside `retire`, and `lm_step` is `retire` with no units,
which never enter a block, so T0's step is compiled once and the run
loop's step is one call.

The run loop then charges `m->counts.steps - before` units and the
device work, where it charged one unit and the device work. Everything
it does before a step, it does before a block: the boundary test, the
time rule, the boundary stop, the budget test and the boundary's
deliveries.

**The budget stays exact.** A block retires at most `LM_T1_BLOCK_STEPS`
steps and one tail step (4.2, 4.4), and `retire` enters one only when at
least that many units are left. A step that does device work is the
block's last (5.3), so every step of a block but its last costs exactly
one unit. T0 given the same units would therefore take the same steps
and arrive at the same charge, and the run loop's next budget test sees
what it would have seen. A call of `lm_cadr_run` takes the steps it
would take without a module, and never more steps than its budget. The
last steps of a slice are T0's. The contract `lm_cadr_run_to` states,
that no call oversteps, holds unchanged, and so does the engine's bound
on a slice's device work (engine 9.3).

**One call of `lm_cadr_fetch_end_step` is rule 9 for the whole block.**
Rule 9 does something in two cases only. A PROM-disable change was due
when the step began: the fetch source then answers no code (3.3), so no
block is entered. Or the step changed the mode register's PROM-disable bit: the operation that did so returns
*exit*, and the block returns at the end of that instruction (5.3). So
the bit has its entry value at the start of every step of the block,
only the last step can have changed it, and the call with the mode read
at entry makes that change due exactly as `step()` would. The step
after it is not quiet; T0 executes it and completes the change, and the
generation moves.

`enter` is the host's function, given to the core with the module's
key. In the Wasm host it is one function of `src/host/wasm.c` that
calls the table slot of the address; `quiet()` has checked that the
address is below 16,384. A native build has no module and offers none,
so the pointer is NULL and the native core runs T0. Native tests offer a
function written in C to test `retire` under the sanitizers (section
11).

T0 is the tier of any core that has been offered no module. No run
option selects a tier: the tools that single-step, trace, measure or
compare at an exact step (engine 11.1) call `lm_step` or run a core
without a module. The measurement structure is T0's: compiled code does
not maintain its marks or counters, so they are defined only for such a
core. `retire` adds the steps a block retired to one counter there, for
the tests of section 11.

One run option exists for those tests: with `run->one` set,
`lm_cadr_run` returns `BUDGET` after its first `retire`, so a caller
sees the machine at every exit of every block.

### 3.3 The key and the fetch source's answer

A module is valid for one control store and one core:

* **The control store's digest**: the SHA-256 of its 16,384 words, the
  digest of engine 3.6 that keys the microload record.
* **The code ABI version**: the SHA-256 of the emitter's source,
  `src/aot` (6.2).
  It is a digest so that nobody has to remember to change a number.

The two are the module's *key*, 64 bytes in a custom section (6.1).

Not in the key, and why:

* *Dispatch memory.* No emitted byte depends on it (2.1), so a module is
  as valid after a dispatch-memory write as before.
* *PROM-disable.* It is state of the fetch source, not a property of a
  microload. The fetch source answers "no code" while the PROM is
  enabled or a change is due, as its lookup answers "no record".

The host offers the fetch source the key's digest and the `enter`
pointer. `lm_cadr_fetch_code()` returns the pointer when all of these
hold, and NULL otherwise:

1. a module has been offered;
2. the digest the fetch source holds was computed at the current
   generation;
3. that digest equals the offered one;
4. the mode register's PROM-disable bit is set and no change is due.

Conditions 2 and 4 are read from the fetch source's state at each call,
because a mode-register write changes condition 4 without moving the
generation, and the funnel of 5.3 depends on seeing it. The comparison
of condition 3 may be kept with the digest, as the record is; making an
offer evaluates it again against the digest then held. An offer made
after the boot has computed the digest therefore takes effect at once.

The offer is not machine state. It belongs to this core instance, like
the generation, and power-on and a state load leave it in place.

The digest is computed only by the lookups the run loop already makes
(engine 3.6): at a DISPATCH outside the PROM, and in deterministic mode
at the first step of a generation. T1 adds no lookup and no digest
charge. So after any change to the fetch source (a control-store write,
a PROM-disable change, a state load, power-on) the answer is NULL until
the next lookup computes the digest, and T0 runs until then. Nothing
records a generation at which the module was bound: being in force is a
fact derived from the digest's own generation, and nothing can leave it
stale.

Loading other microcode, a microcompiled function included, changes the
digest; the answer stays NULL and the machine runs T0.

## 4. Blocks

### 4.1 Compiled and declined words

`compiled(word)` is a pure function of one 48-bit word. A word is
declined when:

* it has a stop form (`stop_form` of T0's own classification), so T0
  stops on it;
* it is the JUMP that writes the control store, the JUMP that halts, or
  the DISPATCH that writes dispatch memory. Microcode 323 executes none
  of them after the PROM's load (H14) except a halt, which ends the run;
* its class is one the emitter does not compile. The emitter compiles a
  class as a whole, because every part of a step has T0's function as
  its fallback (5.4), and an emitter that compiles no class is correct
  (section 14).

The emitter evaluates `compiled` with T0's decoder and T0's
classification, which `lm` links: `lm_cadr_decode` and
`lm_cadr_word_class`. It holds no second copy of a field position or a
stop rule.

### 4.2 Cutting the control store

One forward scan over the 16,384 addresses cuts the control store into
blocks. A block is a maximal run of consecutive addresses such that:

1. every word in it is compiled;
2. a DISPATCH is its first word and nothing follows it: a block that
   starts with a DISPATCH is that one step and its tail (4.4);
3. it holds at most `LM_T1_BLOCK_STEPS` words (32, P1);
4. it ends after a word that cannot fall through: a word with the POPJ
   bit, or a JUMP whose condition is always true;
5. it does not pass address 16,383.

Rule 2 is what keeps boundaries with the run loop (2.1). Rule 3 bounds a
function's size and gives `retire` its budget test: a block retires at
most `LM_T1_BLOCK_STEPS` steps and one tail step.

The cut is a function of the control-store words alone. It reads neither
dispatch memory nor a microload record.

A conditional JUMP does not end a block. If the condition fails the next
step is quiet and the block goes on; if it holds, the step makes its
transfer and the block ends with the tail (4.4).

### 4.3 One function per block, entered at any address

Each block is one Wasm function of type `(i32) -> i32`: the address of
the working values in, a status out. H16 is the reason for the unit:
every engine optimises functions per block, and functions per
instruction are 3 to 7 times slower.

The module fills all 16,384 slots of the table's block region. The slot
of an address in a block holds that block's function; the slot of a
declined address holds the module's one *declining* function, which
returns *continue* having done nothing. `retire` sees that no step was
counted and takes T0's step (3.2).

A block function begins by loading `upc` and branching on `upc` minus
the block's first address through a `br_table` to that step's code, so
it is entered at whichever of its addresses the machine is quiet at. An
index outside the block returns *continue* with nothing done. No set of
entry points has to be found: a return address, a dispatch target, a
JUMP target and the address after a declined word are all entries
because every address is.

### 4.4 The tail

When a step of a block makes a transfer, the next step is not quiet: it
is the transfer's delay slot (`unpc` is the target) or it is inhibited.
The block compiles that one step as its *tail*, then returns.

The tail is the step at the next address, address 0 after 16,383,
emitted as any other step is, with two differences. Rule 3 loads `unpc`
where it is not a constant (after a return or a DISPATCH), and the test
of `inhibit` is emitted where the transfer's N bit is not a constant
(after a DISPATCH). An inhibited tail clears `inhibit`, delivers MD and
is counted.

The tail is not emitted, and the block returns before it, when the word
at the next address is declined or is a DISPATCH. T0 then executes that
step, after the run loop's tests. The exception is a tail that a
constant N inhibits: it executes no word, so it is always emitted.

After the tail the block returns whatever the state: if the tail's own
word made a transfer, the machine is not quiet and T0 executes steps
until it is. There is no tail of a tail.

The states a tail can start in differ from quiet in `unpc` and `inhibit`
only. A transferring step that wrote a nonzero OA, made a stream advance
due or stopped a bus access has returned exit (5.3), and exit returns
before the tail.

The state a tail starts in is the one place outside the table of inline
forms (5.4) where the emitter restates T0: a JUMP's branch or call leaves
`unpc` at the word's target, its return and a POPJ leave it loaded, and
the JUMP's N bit inhibits in each of its three cases, as `jump()`,
`call()` and `transfer_return()` do. The Transfers row of section 11
holds these against T0.

The tail's word is emitted again where its own address is compiled:
as the first word of the block that starts there, or inside the same
block when a conditional JUMP's successor is an interior address of
it (4.2). Either way the tail is a copy of the step at its successor
address, not a block boundary. The size this costs is part of P2.

## 5. A compiled step

### 5.1 The rules of `step()` in compiled code

A step at address X whose word is W, from a quiet state:

| Rule | In compiled code |
|---|---|
| 1 | Two stores of constants to the working values: the executing address X and the word W, which a stop report reads and every operation decodes (5.2) |
| 2 | Nothing. OA is zero; the word's forms were tested by `compiled`; no advance is due |
| 3 | Three stores of constants: `upc = X + 1`, `unpc = X + 2` (both modulo 16,384), OPC slot 0 `= X` |
| 4 | Nothing: none is due |
| 5 | Inline, as T0 writes it: if `md_due` is nonzero, decrement it, and at zero move `md_word` to MD and clear it |
| 6, 7 | The word's sources, computation, destination or transfer, and POPJ, in the order of `execute()` (5.5). `inhibit` and OA are already clear. Only a DISPATCH can advance the stream, inside its operation |
| 8 | Nothing: no write was taken |
| 9 | Nothing in the block; `retire` makes the call once (3.2) |
| 10 | Nothing: the measurement structure is T0's |
| 11 | `steps = steps + 1`, a 64-bit load, add and store |
| 12 | Nothing in the block. A halting word is declined; `retire` reports a bus access that stopped |

The stores are made at the points where T0 makes them. Compiled code
holds no copy of a machine field across an operation call or a step, so
the machine structure is T0's between any two effects, and the Wasm
locals hold only the two source values, the result, the status, the
inline ALU form's two temporaries, its output before the output bus and
its exact sum, neither live past the step's computation, and the machine
structure's address. That address is not a field: the block loads it
from the working values once, at its entry, and every access to a
machine field starts from it, which saves a load in each access and
about a fifth of the module's size.

The counter of rule 11 is in the machine structure for the same reason,
and it is how `retire` learns what a block retired. A faulting step
returns before it, as in T0.

### 5.2 Operations

An *operation* is a helper of `execute()` in `src/cadr/step.c`. It has
one body, which makes all of its effects, and an entry of one C type
that compiled code calls. There is one body for each, and both callers
run it.

**The word.** An operation's entry reads the step's word from the
working values and decodes it with `lm_cadr_decode`, T0's extractor,
keeping the fields it uses. `step()` stores the word there when it
fetches it, and compiled rule 1 stores it at every step (5.1). No field
crosses the interface, and the working values hold no decoded field. So:

* The interface has no packing. DISPATCH reads nine fields from both
  halves of the word, the ALU six and BYTE four, and the last two also
  take both source values, so no operation's fields fit three arguments
  one field each. A packing would be a second layout of the word's
  fields, written in the emitter and read back in the core. The word is
  the layout T0 already decodes.
* An operation cannot decode a word other than the one a stop report
  names. They are one stored value, and no call site states it again.
* Nothing decoded outlives a step, so a later step of a block cannot
  read the fields of an earlier one.

The body takes the decoded fields; the entry is the decode, the call of
the body and the funnel (5.3), and has no effect of its own. `step()`
decodes the word once, for its forms and its class, and `execute()`
calls the bodies with those fields, so T0 neither decodes a word again
nor computes a status it would ignore. A body or helper that T0's step
calls from one place is copied by the compiler into `execute()` and into
the entry (`STEP_INLINE` in `step.c`), so the entry's call does not make
it a call in T0's step; one T0 calls from several places stays a
function, as it would without the entries.

The decode costs an entry one 64-bit load, and a shift and a mask for
each field it reads, beside the 17 to 24 ns of the call's crossing
(5.4). `lm_cadr_decode` is an inline function that fills a local
structure, and the fields a function does not read are dead code. That
the compiler removes them in the Wasm core's entries is provisional
(P11).

**The arguments.** An argument is a value the step computed, one of the
three the emitter holds in locals (5.1): `M`, the M source's value; `A`,
the A source's value; `RESULT`, the output of the ALU or of the byte
extractor. The values a row names fill the parameters that
follow the working values' address, in the row's order: the first named
is the second parameter. A parameter left over is passed zero and is
not read.

**What an operation yields.** The two source values or one result. It
leaves them in the working values' members `M_VALUE` and `A_VALUE`, or
`RESULT`, and its caller loads them from there: the emitter into the
locals it passes as `M`, `A` and `RESULT`.

| k | Operation | T0's function | Arguments | Yields |
|---|---|---|---|---|
| 0 | `READ_SOURCES` | `read_sources`: the M source from M memory, from the map through `bus_request` or from `lm_cadr_read_functional`, and the A source from A memory | none | `M_VALUE` and `A_VALUE` |
| 1 | `WRITE_DESTINATION` | `write_destination`: the A-memory write, or `lm_cadr_write_functional`, the write mark, the memory cycle it starts, and the M and A scratchpad copies | `RESULT` | nothing |
| 2 | `JUMP_CONDITION` | The condition of `jump()`: the bit test through `lm_cadr_rotate` or `jump_condition`, then the word's inversion | `M`, `A` | `RESULT`: 1 when the JUMP transfers, 0 when it does not |
| 3 | `JUMP_TRANSFER` | The transfer of a taken `jump()`: the branch, `call` or `transfer_return` the word selects, and `inhibit` for its N bit | none | nothing |
| 4 | `RETURN` | `transfer_return` | none | nothing |
| 5 | `DISPATCH` | `dispatch`, then `transfer_return` for a POPJ bit the dispatch did not cancel, then `advance` when the word advances the stream | `M`, `A` | nothing |
| 6 | `ALU` | `lm_cadr_alu_word` | `M`, `A` | `RESULT` |
| 7 | `BYTE` | `lm_cadr_byte` with `rotation_count` | `M`, `A` | `RESULT` |

`READ_SOURCES`, `JUMP_CONDITION` and `JUMP_TRANSFER` are whole parts of
T0's functions, so that every part of a step has an operation behind it
(4.1) and an inline row only ever replaces a call (rule 1 of 5.4). A
scratchpad read, a bit test, a comparison of the two sources or a
branch that has no row is made by its operation. `JUMP_CONDITION`
yields the condition after the word's inversion, so the emitter never
inverts an operation's result. `JUMP_TRANSFER` sets `inhibit` for the
word's N bit in each of its three cases, as `jump()` does; `RETURN` is
the return of a POPJ bit, which never inhibits. `DISPATCH` takes A for
the dispatch-memory write, a word compiled code never holds (4.1); the
emitter reads both sources for every class, so neither its read nor
its call has a case for DISPATCH.

The POPJ bit is the word's. `DISPATCH` decodes it; for the other
classes `execute()` and the emitter each test it and call `RETURN`. The
working values hold no POPJ state that a block would have to set.

A step makes one stream advance, whether one is due from the step
before, the word is a DISPATCH that advances the stream, or both.
`DISPATCH` makes it for such a word. `step()` makes a due advance
itself only when the step was inhibited or its word is not such a
DISPATCH. Compiled code has none due (3.1).

Every operation has one Wasm type, `(i32, i32, i32, i32) -> i32`, and
one C type: the working values' address, three 32-bit arguments, a
status. One type and one table of rows give the emitter one routine
that emits a call. From the operation's row it pushes the working
values' address, the local of each value the row names in the row's
order, and a constant zero for each parameter left over; it makes the
call; it emits the
status test (5.3); and it loads into its locals what the row says the
operation yields.

The core lists the operations in one vector of function pointers,
`lm_t1_ops`, in the order of the interface table. In Wasm a C function
pointer is a table index, so compiled code calls operation *k* by
loading entry *k* of the vector and making a `call_indirect`. The
working values carry the vector's address. The module's imports are the
same two for every module, which is why design 17 rejects function
imports; the index is read from the vector, so the core's link has
nothing to place. A fixed table index for each operation would have the
link or the host place every one; the vector needs no slot placed, at the
cost of one load a call.

**Working values in a block.** `step()` builds its working values anew
for every step: zero, but for its pointers, the executing address, the
word and the stream's state as the step began. `retire` builds them the same way
once and adds the bus's count of device work, which the funnel reads
(5.3); one structure then serves every step of the block. Three rules make that equal to a fresh structure for
each step:

* Compiled rule 1 stores the address and the word at each step.
* An operation that yields a value writes it on every path. Where T0
  computes with the zero its working values start with, as it does
  after a map read that answers `UNIMPLEMENTED` and leaves the value
  unwritten, the operation writes that zero. No step reads a value an
  earlier step left.
* The stream's state as the step began (LC, need-fetch, byte mode) is
  not stored again. It is right for the first step of a block, and its
  one reader, `advance`, is reached in compiled code only from the
  DISPATCH operation, which is always a block's first step (4.2). A
  stream advance that is due belongs to a step that is not quiet.

What else the structure holds is not read by a later step: a stopped
access ends the block, and the write marks are the measurement
structure's.

**The structure.** The working values are `step_t`, declared in
`src/cadr/step.h`, a header private to the machine. `step.c` includes
it, and so does the native test whose C block stands for a module
(section 11). The host and the emitter do not: a block receives the
structure's address and uses the offsets of the interface table.
Compiled code reaches seven members. They lead the structure in this
order, so that their offsets do not depend on the members T0 keeps
after them:

| Field | Member | Offset | Width | Compiled code |
|---|---|---|---|---|
| `MACHINE` | `m` | 0 | 4 | loads the machine structure's address |
| `OPS` | `ops` | 4 | 4 | loads the address of `lm_t1_ops` |
| `WORD` | `word` | 8 | 8 | stores the word (rule 1) |
| `PC` | `pc` | 16 | 4 | stores the executing address (rule 1) |
| `M_VALUE` | `m_value` | 20 | 4 | loads after `READ_SOURCES` |
| `A_VALUE` | `a_value` | 24 | 4 | loads after `READ_SOURCES` |
| `RESULT` | `result` | 28 | 4 | loads after `JUMP_CONDITION`, `ALU` and `BYTE` |

Offsets and widths are bytes in the Wasm32 C layout, where a pointer is
four bytes and a 64-bit integer is aligned to eight. The interface
table records each row with its member, and the structure's size. In
the Wasm build, the one compiled code runs against, `step.c` asserts
every offset, every width and the size against the compiler's (6.2).
The native build asserts none of them: its layout is another, and no
module runs against it.

The size is in the table so that a member added to the structure fails
the build until the table is revisited, which is when to ask whether
compiled code must store the member (2.2). No emitted code uses the
number, which is the compiler's for the seven members and the members
T0 keeps after them.

### 5.3 The status

An operation returns one of three statuses, and the emitter tests the
status after every call:

| Status | Meaning | Compiled code |
|---|---|---|
| *continue* | Nothing to report | goes on |
| *exit* | The instruction must be the block's last | finishes the instruction: its remaining effects, its POPJ, rule 11. Then returns *exit*, before any tail |
| *fault* | The bus returned `FAULT`; the stop record is written | returns *fault* at once |

*Exit* and *fault* are T0's own two ways of stopping, not new ones. A
bus access that answers `UNIMPLEMENTED` lets `step()` finish the step
and report at rule 12; a `FAULT` makes `step()` return where it is.
Compiled code makes the same effects in the same order up to the same
point, so its state at a fault is T0's, and the property of 2.1 holds
with nothing excluded. `execute()` calls the same bodies: it needs
no *exit*, because `step()` ends with the instruction in any case, and
returns when a body faults.

The statuses are 0, 1 and 2, *continue*, *exit* and *fault*, so that the
test is one OR and one AND: compiled code ORs each call's status into
the instruction's status, returns *fault* when its bit is set, and at
the end of the instruction returns *exit* when that is the status.

There are three statuses and not two because compiled code, on *fault*,
stops where T0's step stops, and the state at a fault is T0's with no
exception to the rule. Two statuses, continue and exit, would exclude
the machine behind a `FAULT` from the comparison, on the ground that
nothing can save or resume it, and would leave open what an instruction
does after its bus has failed. The third status costs one compare after
a call.

Every operation's entry ends in one function, the *funnel*, which returns
*exit* when any of these holds and *continue* otherwise:

* a bus access of this step stopped;
* OA is nonzero;
* a stream advance is due;
* `lm_cadr_fetch_code()` no longer returns the module: the mode
  register's PROM-disable bit changed, or the generation moved;
* the bus's count of device work is not what it was when the block was
  entered: this step did device work, which the run loop must charge
  before another step runs (3.2).

These are the conditions under which the step after this one is not
quiet, or must not run before the run loop's tests, for a reason the
emitter cannot see in the word. The funnel tests
the state, not the operation that might have caused it, so an operation
added later is covered without being named. The transfers the emitter
does see, it handles itself (4.4).

`unpc` and `inhibit` are written only by `call`, `transfer_return`,
`dispatch` and the JUMP's transfer, and by rule 3; no source read and no
destination write touches them. That is a property of `step.c` the
emitter relies on when it stores the next step's constants, and the
whole-state comparison at every exit tests it.

### 5.4 Inline forms

An operation call crosses from the module's instance into the core's.
H16's per-instruction modules put such a crossing and a small data path
at 17 to 24 ns, a quarter to a third of a whole T0 step. A step that
calls nothing costs a few nanoseconds. So the gain is set by how many
steps call an operation, and the engine asks that the pure data path be
inline (11.3).

The emitter may replace a call by inline code only for a form in the
*table of inline forms*, one file of `src/aot`, so that an edit to a
row changes the code ABI version (6.2). A row gives the field values it
covers, the Wasm it emits, and the T0 function it stands for.
The rows:

| Form | Stands for |
|---|---|
| Read an A-memory or M-memory word; write an A-memory word; write an M-memory word and its A-memory copy where the functional destination is the one that writes nothing | the scratchpad accesses of `read_sources` and `write_destination` |
| Read a functional source that is a plain register | that case of `lm_cadr_read_functional` |
| An ALU function with its carry, output-bus selection and Q control | `lm_cadr_alu_word` |
| A BYTE mode with a rotation and length that are constants | `lm_cadr_byte`; its mask is computed at build time by `lm_cadr_byte_mask` |
| A JUMP's bit test and its conditions on the two source values or the page-fault flag | `jump()` and `jump_condition` |
| A JUMP's branch: `unpc` and `inhibit` | the branch case of `jump()` |

This table is the one place where the emitter says again what T0's C
says. Four rules keep it honest:

1. It is closed. A part of a step with no row is an operation call, so a
   missing row costs speed and never correctness. `lm dev compile` has an
   option only tests pass, `--no-inline-forms`, that uses no row at
   all, so that compiled code calls every operation (section 11).
2. Whatever depends on the word alone is computed at build time by T0's
   function, not restated: field extraction, the word's classification,
   a byte mask.
3. Every row is tested against the function it stands for, for every
   value of the fields the row covers, on the H2 to H4 vectors and a
   fixed pseudo-random set (the forms test, section 11), and has a seed.
4. A row is added on measurement: the emitter reports, for each
   compiled word, the operations it calls; weighted by the profile of
   steps by address (H13) the report gives the share of steps that call
   an operation, before and after a row.

A row that touches an internal memory uses a constant index from the
word, or a masked one, as T0 does (engine 3.1).

### 5.5 The four classes

Each is `execute()` with the word's fields as constants. "Read" and
"write" mean the inline form where a row exists and the operation
otherwise. The two sources are read inline when a row covers each of
them, and otherwise by one call of `READ_SOURCES`, which reads both. A
source is therefore read once, and a read that has an effect, such as a
pop, is made whether or not the word uses its value, as `read_sources`
makes it.

**ALU and BYTE.** Read the M source and the A source. Compute. Write the
destination. If the word has the POPJ bit, call the return operation,
then go to the tail. Otherwise fall into the next step.

**JUMP.** Read the sources. Evaluate the condition. If it holds: make
the transfer, by the branch's inline row or by `JUMP_TRANSFER`, which
makes the branch, call or return the word selects and sets `inhibit`
for its N bit; then go to the tail. A taken JUMP cancels its POPJ
bit. If it does not hold and the word has the POPJ bit, call the return
operation and go to the tail. Otherwise fall into the next step.

**DISPATCH.** Read the sources and call the DISPATCH operation, which
reads the map bit and dispatch memory, sets the dispatch constant and
makes the transfer, then the POPJ unless the dispatch transferred, then
the stream advance. Whether a dispatch transfers is in the dispatch
word, so the POPJ is the operation's and not the emitter's. Then the
tail, with `unpc` and `inhibit` read from the machine.

In each class, a status of *exit* from any call takes the instruction to
its end and returns before the tail (5.3).

### 5.6 OA modification

A write of the OA register is an ordinary destination write. If the
register is then nonzero the funnel returns *exit*, the block returns at
the end of that instruction, and the step that follows is not quiet: T0
executes it, modified, and clears OA. A write that leaves OA zero
changes nothing and the block goes on. An inhibited step keeps OA, and
T0 runs every step until OA is clear.

At under 1% of executed words (H14) this costs little. Compiling a
modified word is not part of this design; engine 11.3 names the terms
on which a specialised form could be added.

## 6. The module

### 6.1 Its contents

The emitter writes WebAssembly 1.0 and nothing later: no bulk-memory,
multi-value or reference-type instruction.

| Section | Contents |
|---|---|
| Custom, `lm.t1.key`, first | 64 bytes: the code ABI version, then the control store's digest |
| Type | The block type `(i32) -> i32` and the operation type `(i32, i32, i32, i32) -> i32` |
| Import | `env.memory` and `env.table`, and nothing else |
| Function | One per block, in address order, then the declining function |
| Element | One active segment at `LM_T1_SLOT_BASE` with 16,384 entries, one per control-store address |
| Code | The bodies |

There is no start function, export, global, data segment or name
section. Instantiating the module runs none of its code; it writes the
16,384 slots.

The key is a custom section and not an exported global so that the host
reads it from the compiled module before it instantiates: a module made
for another table layout must not write the core's table.

The table's block region is 16,384 consecutive slots at
`LM_T1_SLOT_BASE`, reserved by the core's link and part of the interface
table. Before a module is installed they are empty and nothing
calls them, because the fetch source has no code to offer (3.3). How the
link reserves the region is P6.

### 6.2 The code ABI version

Everything a module assumes about the core is written into it by the
emitter, and the emitter is one directory, `src/aot`. The code ABI
version is the SHA-256 of that directory: the name and the bytes of
every file in it, in name order, each file as its name, a NUL, its size
in decimal, a NUL and its bytes, so that no two directories give one
message. The directory is flat and holds no generated file.

The hash does not judge which edits are compatible. Any edit in
`src/aot` gives another version, a comment's included, and that costs
nothing: the build emits the module from the tree it builds the core
from, and the manifest names the two together.

Besides the code that emits, the directory holds the two tables that
state the interface:

* **The interface table.** The status values; the two function types;
  `LM_T1_SLOT_BASE` and `LM_T1_BLOCK_STEPS`; the operations in vector
  order, each with the T0 function it is, the arguments it takes in
  order, at most three and each one of `M`, `A` and `RESULT`, and what
  it yields: the two source values, the result or nothing (5.2); the
  size of the working values; and, for every field compiled code reads
  or writes in the machine structure and in the working values, its
  member, its offset in the Wasm build and its width.
* **The table of inline forms** (5.4), each row with the T0 function it
  stands for.

A generator writes `include/lm/t1_abi.h` from the interface table and
puts the version in it. It refuses an operation's argument or yield
outside the sets of 5.2. The header is the only place the core and the
emitter take the interface from. The core declares its operations and
fills `lm_t1_ops` from it, so an operation whose C type or position
differs from the table fails the build. The emitter, which runs
natively, takes offsets from it and never from `offsetof`. The Wasm
build asserts each offset, each width and the size against the
compiler's and fails on a difference: the machine's fields in
`src/host/wasm.c`, the working values in `step.c` (5.2).

Why the directory is enough: the bytes of a module depend on three
things, which are the emitter's source, the control store, and what
T0's functions return for a word at build time (rule 2 of 5.4). A test's
module depends on a fourth, the option that uses no inline row (rule 1
of 5.4): the harness compares the module of either setting with T0, and
the build never passes the option. The key
holds the first two. So a module whose key matches is, byte for byte,
the module this tree emits, and the equivalence harness has compared
that module with T0. An operation whose behaviour changed with no edit
to the emitter is the same case: the module is unchanged and is tested
against the changed core. An inline row is held to its T0 function by
the forms test (rule 3 of 5.4), so a change to that function fails the
test until the row is edited, and the edit changes the version.

The third thing is not in the key. A change to how T0 reads a word (a
field's extraction, the classification, a byte mask) that needs no edit
in `src/aot` keeps the version, and a module emitted before it holds
the earlier constants. The build covers that case and the version does
not: a module is emitted from the tree its core is built from, and the
page enters only the module its manifest pins by digest (design 10.3).
The version does not hash the machine's source. Hashing it would close
this gap, so that a module is entered only by a core built from the same
source, at the cost of a second set of files to name and a new version on
every edit to the machine; the build and the manifest already pair a
module with its core.

The fetch source's storage is private to `fetch.c` and has no entry in
the table, so no emitted address can reach the control store, the PROM
or the mode register.

### 6.3 The size bound

`LM_T1_MODULE_BYTES` (8 MiB, P2) bounds the module. The emitter is given
a buffer and its capacity and writes through a writer that only appends
and checks every append. A module that does not fit is refused: the
emitter returns `TOO_LARGE`, `lm dev compile` fails and writes no file, and
the build fails. The build passes `LM_T1_MODULE_BYTES`; a test passes a
smaller capacity to reach the refusal with any control store. The bound
is never raised by the emitter or the build on its own.

Nothing happens past the bound at run time, because no such module
exists. The page then ships no module and the machine runs T0. The host
separately refuses an asset larger than its manifest's size before
reading it (design 10.3).

### 6.4 Determinism

The module is a pure function of the 16,384 control-store words and the
emitter's source. The emitter reads no clock, environment, pointer value
or host byte order; it writes integers as minimal LEB128 and functions
in address order; it assembles each section in a second buffer and
appends it with its length, so no byte is patched and every byte below
the write position has been written. The build emits the module twice,
from two boots, and fails if the bytes differ.

### 6.5 `lm dev compile` and the build

The emitter is C in `src/aot`, linked into `lm` and into no core library
or deployed module (engine 3.8). It calls T0's decoder, classification
and pure functions and has no other dependency.

```
lm dev compile --prom PROM --disk DISK -o MODULE
lm dev compile --control-store FILE -o MODULE
```

The first form is the only one the page's build uses, so the asset's
provenance is the release disk's. It powers T0 on, runs it until
PROM-disable is in force with no change due, and emits the control
store as it stands there. It refuses a control store that has no
microload record, so the page's module is for a microload the profile
knows, and it refuses a boot that stops or takes more than 13,523,650
steps (P9) first. H14's default (engine 4.5) applies if a later
workload shows the microcode writing the control store after the load:
the form then emits at the Listener.

The second form emits the given contents, in the format of the
committed `mcr1.imem` fixture, with or without a record. Only tests use
it, for generated microprograms, and it builds `MCR1`'s module in a
checkout that has no disk. Because the module depends on the control
store alone, both forms give the same bytes for the same contents; the
build compares them when the disk is present.

The module is a translation of the AGPL microload. It is never
committed. The page ships it as its own asset with the AGPL notice and
the corresponding source, which is the release's source archive and the
emitter at the commit that built it (design 15, decision O4).

## 7. Loading the module in the worker

The worker runs T0 from its first slice and waits for nothing. The
module arrives beside it:

1. Fetch the asset under the manifest's rules: bounded by the
   manifest's size and checked against its SHA-256 (design 10.3).
2. `WebAssembly.compile` it.
3. Read the `lm.t1.key` section from the compiled module. There must be
   exactly one, of 64 bytes, and its first half must equal the code ABI
   version the core exports (`lm_t1_abi`).
4. Call the core's `lm_t1_claim` with the control store's digest from
   the key. The core grants the claim once in the life of a core
   instance and refuses every later one.
5. Instantiate the module with the core's memory and table.
6. Call the core's `lm_t1_offer`, which puts the claimed digest in
   force.

The worker has one thread and `lm_run` is synchronous, so each of these
steps runs between two slices and none of them can interleave with a
block. From step 6 on the fetch source answers with the module whenever
its digest is the control store's (3.3).

The claim comes before the instantiation because instantiation writes
the table. A second module is refused at step 4, before it can write a
slot, so the functions in the table are always those of the one module
whose digest the fetch source holds. A module whose instantiation fails
may have written slots; they are never called, because its claim is
never put in force, and no other module can be claimed.

Any failure, at any step, has one result: the tier stays as it was
before the load began. The worker posts a notice that names the step
and the reason, and the page shows it through the one function that
reports failures (design 10.3).

On the first load of a core instance, no module is in force, so the
machine goes on running T0. A missing asset, a manifest with no module,
a fetch or digest failure, a compile error, a bad key section, another
ABI version and an instantiation that throws are all this case. After
an instantiation that throws, the claim is spent and the instance runs
T0 for the rest of its life.

A later load is refused at step 4 at the latest, before it writes a
slot, and it too changes nothing. Where a module is in force, that
module stays in the table and in force and goes on retiring steps;
the refusal does not send the machine back to T0. Where the first load
failed, the machine stays on T0.

How long steps 2 to 6 may take is the start-up allowance, 1 s and
provisional (P3). Nothing waits on it and nothing enforces it at run
time: it is a criterion of the browser tests, and the time it measures
is how long the machine runs at T0's speed before T1 takes over, and how
long instantiation holds the worker between two slices.

When the page's URL carries the `tier=0` query parameter, the worker
runs none of these steps and the machine runs T0 for its life. The
parameter is one test in the worker, and it lets a user or a bug report
tell a T1 defect from a T0 one. It selects nothing in the core, which is
T0 until it is offered a module.

## 8. Concurrency and failure

The core is synchronous and single-threaded, and T1 adds no thread, no
asynchronous step inside `lm_run` and no re-entry (engine 10). A block
is entered and left inside one iteration of the run loop.

* **Between slices** the machine is whole: a block returns at the end
  of an instruction, so a state image, a framebuffer read or a posted
  event sees T0's state after some whole number of steps. The one
  return inside an instruction is a fault, after which the machine is
  stopped `FAULT` and is neither saved nor resumed, as after T0's.
* **A state load, power-on or a boot signal** changes the fetch source
  or its generation. The answer of 3.3 is NULL until the next lookup,
  then the module again if the control store is its own. A boot signal
  on a running machine runs the PROM in T0, which rewrites the control
  store, and compiled code resumes after the PROM's exit.
* **A bus stop** (`UNIMPLEMENTED`) and **a bus fault** leave the stop
  record T0 leaves, at the same step, with the same machine (5.3).
* **`HALT`** is T0's: the halting JUMP is declined.
* **A trap inside the module or the core** (a Wasm trap, not a guest
  trap) unwinds through `lm_run` to the worker with the machine in the
  middle of a step. The worker treats the core as dead, as it does for
  any trap in the core, and reports it; the machine is not resumed and
  not saved. Emitted code contains no `unreachable`, its `br_table` has
  a default, and it calls only the operations of the vector, so a trap
  means a defect in the emitter or the core.

## 9. Refusals and error results

| Where | Condition | Result |
|---|---|---|
| The emitter | The module does not fit the capacity it was given | `TOO_LARGE`; no bytes are returned |
| `lm dev compile` | The emitter refused; the control-store file is not the fixture format's size; the boot stopped or passed its step limit before PROM-disable was in force; no microload record (first form) | Exit status nonzero with the reason; no output file |
| The build | Two emissions differ; the two forms differ; `wasm-tools validate` rejects the module | The build fails |
| The worker | Any failure of section 7 | Notice; the tier stays as it was: the module in force where there is one, otherwise T0 |
| `lm_t1_claim` | A claim was already granted in this core instance | Refused; the first module stays in the table and in force |
| `lm_t1_offer` | No claim was granted | Refused |
| The fetch source | Any condition of 3.3 fails | No code; T0 |
| `retire` | The machine is not quiet; fewer units are left than a block can retire; the slot declined | T0's step |

The emitter has no other failure: any 16,384 words give a module or
`TOO_LARGE`. It never emits a partial module.

## 10. Security

**What is trusted.** The module has the core's memory, so it is trusted
as the core is (engine 8.3). It is entered only as the page's own
asset: its bytes match the digest the page pins, its ABI version is the
core's, and its control-store digest is the digest of the control store
in force. A user can supply a disk, never a module. The emitter is a
build tool and is trusted as the compiler is.

**What is not.** The disk, and so the microload on it, is untrusted at
run time, and so is a state image. A disk with another microload gives
another digest, and the machine runs T0, which treats any word as a
defined step or a stop. Making the core enter the module under a
different control store needs a SHA-256 collision. A state image
chooses the machine's fields but not the slot `retire` calls: `quiet()`
admits only an address below 16,384, and the slot is that address in
the block region.

**What the emitter is given.** In the page's build, one control store
whose digest the profile records. In tests and under the fuzzer,
arbitrary words. It is total over them (section 9), and its own memory
safety does not depend on its input: fixed buffers, checked appends, no
allocation sized by a field.

**What emitted code can touch.** Every load and store the emitter emits
has one of two addresses: a field of the machine structure or of the
working values at an offset from the ABI table, or an element of an
internal memory at such an offset plus a constant or masked index. One
emitter routine emits a store, and it takes a row of the offset table,
not a number. Physical memory and devices are reached only through
operations, so only through the bus access and its checks. The fetch
source cannot be addressed (6.2).

**Limits.** The module's size; the block's length; the asset's size in
the manifest. Each has a test that reaches it.

**The fuzz target** (`tests/fuzz/fuzz_aot.c`) runs the emitter under
ASan and UBSan over arbitrary control-store contents, given as a list of
address and word pairs over a zeroed store so that inputs stay small,
and with a capacity small enough that some inputs reach `TOO_LARGE`.
Each input must give `TOO_LARGE` or a module that validates, and the
target validates every module it emits before it returns: it checks the
framing in process (section order, every length within the buffer,
16,384 element entries, each naming a function that exists) and passes
the bytes to `wasm-tools validate`, run as a child process. This
validation is part of the target and nothing stands in for it. The child
process needs nothing new in the development tools; a validator library
linked into the target would be faster and is a new development
dependency, which the target does not take. Validating only the inputs
the fuzzer keeps would miss an invalid body that reaches no new
coverage, and the generator below covers each form, not arbitrary
contents. A run in which an emitted module went unvalidated does not
meet S6.4c. If the child process is too slow for the iteration budget
(P10), the budget is reduced and the validation stays. Implementation
agents do not run the target; the coordinator runs its iteration budget
once on the integrated tree.

Validity is also tested without the fuzzer. A function body is built
from the word's class and field values, so a generator enumerates
microprograms over every value of each class's fields that selects
different code, in each position a step can take (first, later, tail
with constant and with loaded `unpc`), and every module they give must
validate.

## 11. Tests

Each passing case is paired with a seeded failure, a build in which one
named thing is wrong and the same test must fail (engine 12). T1 runs
only in Wasm, so the equivalence harness runs under Node. `retire` and
the fetch source's answer are also tested natively, with a block
written in C that calls the operations.

A core instance holds one machine, so the harness uses two instances of
the Wasm core from the same initial state. One is offered the module
and one is not:

* **At every exit**, for generated microprograms and the fixtures: the
  compiled instance makes one `retire` (`lm_t1_retire`, which runs with
  `run->one` and a budget that covers a block); the T0 instance then
  runs to the same step count with `lm_run`; the two state images must
  be equal bytes. When the compiled instance stopped, the T0 instance
  instead runs with the same budget the `retire` had, so it also
  attempts the instruction that stopped: a faulting instruction is not
  counted as retired, and running T0 only to the retired count would
  leave it before the fault while the compiled instance holds the
  fault's effects. The comparison is then the terminal one below.
* **At every boundary**, for the boot: the record digests agree, and
  whole images agree at checkpoints and at the end.
* **At a terminal stop**, `UNIMPLEMENTED` or `FAULT`, where
  `lm_save_state` refuses the machine: the stop records and step counts
  agree, and so do the two instances' `lm_t1_state_digest`, the SHA-256
  of the bytes the state image writer produces for the machine as it
  stands. The export yields a digest and no image, so a stopped machine
  still cannot be saved or loaded. The native test of `retire` compares
  the machine structure as well.
* **That it ran compiled.** The harness reads the count of steps
  retired in blocks (3.2). A generated microprogram states the count it
  expects, exactly. The boot and the fixtures require a compiled share
  of at least 90% (P5).

A generated microprogram has no microload record, so it runs in
interactive time (deterministic time stops on a control store without
a record, engine 9.1), and the module comes into force at its first
DISPATCH, where the run loop's lookup computes the digest (3.3).

The forms test and every test that executes a module need `retire` and
the operations, so they run with the harness. Before that, a module is
checked by `wasm-tools validate` only (section 14).

| Area | Passing case | Seeded failure it must catch |
|---|---|---|
| Framing | A control store whose every word has a stop form, so every word is declined, emits a module that validates and instantiates against the core; the routine that emits an operation call and its status test, emitted into a one-function module by a test entry, validates; two emissions are identical; a capacity below the module's size gives `TOO_LARGE` and no file | The process id written into the module, so two emissions differ; the append check removed, so the oversized module is written |
| Key and ABI | The module's key section holds the core's ABI version and the control store's digest; the Wasm build's offset, width and size assertions hold; the generator run on a copy of `src/aot` with one edit gives another version, for an edit to each of an operation's argument row, a field's width, an inline row and the code that emits a step; a module that carries the unedited copy's version is refused by the loader at step 3 of section 7 and writes no slot | One offset of the table changed: the Wasm build fails, and the ABI version differs. The generator hashing only the offsets and function types: the edited copies keep the version, and the loader admits the module emitted before the edit |
| Inline forms | Each row against the function it stands for, over every value of its fields and the vector set | One row emitting its neighbour's function: a wrong ALU function, a mask index off by one. No inline form computes a condition (5.4: conditional words and jump conditions are their operations'), so there is no inverted condition to seed |
| A step's stores | Whole-state equality at every exit of the microprograms | Each store of rules 1, 3 and 11 omitted in turn; MD not delivered in a tail |
| Transfers | Every JUMP transfer type with and without N, taken and not taken, with and without POPJ; a DISPATCH of each transfer type in the dispatch word, with and without N, push-own-address and POPJ, including a fall-through with both, after which the next address is inhibited once and then executed, and a call with both, which returns to the DISPATCH; a transfer at address 16,383, whose tail is address 0; a tail whose word is declined; a tail that a constant N inhibits over a declined word | The tail emitted with constant `unpc` after a return; the POPJ made by the emitter after a DISPATCH; the inhibited tail executing its word |
| Status | A microprogram whose bus access answers `UNIMPLEMENTED`, and one whose bus faults on its Nth access: the stop record, the step count and the state digest equal T0's | The status test omitted after one operation call; *fault* handled as *exit*; *exit* returning before the instruction's POPJ; a register stored before a faulting call in one emitted step, which leaves the report and the count right |
| Working values | Two words that read the map through the M source, the first answered with a nonzero value and the second with `UNIMPLEMENTED`: the second computes with zero, as in T0 | The operation's write of zero on a stopped access removed |
| Operation arguments | The generated microprograms run a second time against a module emitted with `--no-inline-forms` (rule 1 of 5.4), so that compiled code calls every operation: whole-state equality at every exit, for words whose M source, A source and result all differ, and for consecutive steps of a block that call one operation with different words. The generator refuses a row whose argument or yield is outside the sets of 5.2 | Two arguments of one operation's row exchanged; an operation's yield loaded from the member beside it; rule 1 storing the word of the block's first step at every step |
| The funnel | A nonzero OA write followed by its modified word; an OA write of zero, which stays compiled; a return through the main loop's address, whose delay slot runs in T0; a mode-register write that clears PROM-disable | Each condition of the funnel removed in turn |
| Quiet | A block's first address reached inhibited, in a delay slot, with OA set, with an advance due, with a control-store write due; with `upc` above 16,383 from a state image; and, set directly in the machine, a write address that is nonzero but not due | Each condition of `quiet()` removed in turn |
| `retire` | The PROM-disable change of the funnel's row completes one step later, as in T0; a declined slot runs T0 | The call of `lm_cadr_fetch_end_step` removed |
| Budget | A run given each step count across a block stops at that count with the module in force, and its image equals T0's; with a bus that reports device work at one step of a block, `lm_cadr_run` given each budget across the block retires the steps T0 retires | The units test removed from `retire`, so a run oversteps; the funnel's device-work condition removed, so the block runs past the step T0 stops after |
| Cutting | A boundary stop is returned before every boundary's DISPATCH with the module in force (the engine's boundary-stop test); a DISPATCH in a delay slot | A DISPATCH compiled in the middle of a block, so a boundary is passed unreported; a DISPATCH compiled as a tail |
| Stale words | A word written and then executed; the same across a state load; a block that writes the control store ahead of itself and one that changes PROM-disable (engine 12's fetch-source and T1 rows, with the module in force) | `lm_cadr_fetch_code()` ignoring the generation; PROM-disable read from a kept answer |
| The offer | A module offered after the boot has computed the digest retires steps from the next quiet state; the offer is in force again after a state load and after a boot signal | The offer's comparison left to the next digest computation, so the module never comes into force |
| Key mismatch | A module offered to a machine whose control store differs in one word retires no step; one with another ABI version is refused by the host | The digest comparison removed, so the mismatched module retires steps |
| One module | With a module in force, the loader given a second module of the same ABI version and another digest is refused at the claim; the table's slots and the digest in force are unchanged, and the first module goes on retiring steps equal to T0's | The claim granted twice, so the second module's functions run under the first module's digest |
| The page switch | The page loaded with `tier=0` fetches no module, retires no step in compiled code and reaches the Listener; without it the module is loaded | The worker's test for the parameter removed: the module loads and retires steps with `tier=0` |
| Dispatch memory | A dispatch-memory write followed by a DISPATCH through the written word | The DISPATCH emitted as a transfer to the target dispatch memory held when the module was built |
| Boot and system | The boot to the Listener, a boot signal on a running machine, and the G3 suite with the module in force | One wrong inline row built into `MCR1`'s module: the boot's record digest differs from T0's |
| Validity | Every module of the generator of section 10 validates | One form's body left with a value on the stack: `wasm-tools validate` rejects its module |
| Hostile input | The fuzz target of section 10 | A checked append replaced by an unchecked one: the sanitizer reports the corpus's oversized input. The malformed body of the row above: the target's validation rejects the first input that compiles that form |

`make check-seeded` runs the seeds of `include/lm/t1_seed.h`, which
cover every row but three. A seed counts as caught only when its test
reports a failed comparison: the unit runner a failed test, the harness
under Node a difference from T0, `cmp` two emissions that differ. A crash,
a harness error or an unknown seed is an error of the run, never a catch.
The Key and ABI row's seeded generator is a Ruby test of `make
check-tools` (`tests/tools/test_t1_abi.rb`), run on the edited copies of
`src/aot`. The page switch's seed needs the worker's loading of section 7
and runs with it. Hostile input's seeds need the fuzz target built with
the seed and run under the sanitizers, which belongs with the sanitizer
and fuzz runs before a landing, not in `make check-seeded`; its unchecked
append is a seed of its own, apart from the Framing row's, which keeps
every append checked and ignores only the module's final capacity test. A
seed that only a boundary reveals, a DISPATCH in the middle of a block,
runs the boot comparison on `MCR1`'s module from the seeded emitter over
a slice that passes boundaries. The Boot row's wrong inline row is the
Inline forms row's wrong ALU function, run on both the boot and the
generated microprograms.

The engine's T1 row (section 12 there) is covered by these rows: its
"register not written back before an exit" is a store of a step
omitted, since this design has no write-back.

## 12. Measurement and the landing rule

T1 is measured on the three workloads of engine 11.5: the deterministic
boot to boundary 200,000,000, the compile of typed functions, and the
session with the collector on. Each is a recorded event log over the
release disk, so both tiers execute the same steps, and a run counts
only if it stops at the same step count with the same record digest as
T0's.

* T1 and T0, both in Wasm under Node, in interleaved rounds whose
  order is balanced (the S6.2 record names the fault to avoid), medians
  reported, on a quiet host.
* Reported beside them: usim, T0 native, the three browsers, the build
  time, the module's size, the time of section 7's steps 2 to 6 (P3),
  the share of steps retired in blocks, and the share of compiled steps
  that call an operation.

**The rule.** T1 lands if it runs at least 2.0 times as fast as T0
in steps per second on at least two of the three workloads, in Wasm
under V8. Otherwise it stays off: the page ships no module, the
emitter and its tests stay in the tree, and the report says why. The
bar is twice T0 as T0 stands, with no decode cache (engine 11.5). If it
lands, the G3 suite passes with it on and the module becomes a page
asset (decision O4).

Wasm under Node's V8 decides, because it is the reproducible
measurement; the browsers are reported. If an engine runs T1 slower than
T0 or misses P3, H16's default applies to that engine (P3), and the
owner makes the choice it names. No per-engine switch is built before a
measurement asks for one.

What the bar asks, as an estimate and not a measurement: T0 in Wasm
takes about 70 ns a step, so T1 must average under 35 ns. A step with
one operation call is near 20 ns by H16's figures and a step with none
is a few; steps T0 still executes cost 70 ns each, and at least the
modified words (0.9%) and the delay slot of each main-loop return (one
step in 36.87, 2.7%) are among them. The engine's target of 150 M
steps/s needs nearly every hot step inline; the bar does not.

Refinements this design leaves out until the measurement asks for them,
each of which keeps the construction: compiling the delay slot of a
main-loop return with its due advance; a cheaper boundary test in the
run loop for a word that is not a DISPATCH; batching rule 11's count;
more rows of inline forms.

## 13. Provisional values

Each value is unconfirmed until its experiment runs; the default is
what the design does if the experiment cannot answer. Stages are
plan.md's.

| ID | Value | Rests on | Closed by | Default |
|---|---|---|---|---|
| P1 | `LM_T1_BLOCK_STEPS` = 32 | H16's blocks were 2 to 10 instructions. The cut of `MCR1` with every class compiled (S6.4c) gives 3,221 blocks over 16,379 compiled words: 1,072 of one word, 601 of two, 391 of three, 227 of four, 190 of five, 509 of six to 16, 83 of 17 to 31 and 148 of 32, about 123 of the last in the 3,935 zero words after its last nonzero word, at 12,448 | S6.7: the boot at 16 and 64 | 32 |
| P2 | `LM_T1_MODULE_BYTES` = 8 MiB | H16's modules were 0.7 to 2.3 MB. `MCR1`'s module with every class compiled (S6.4c) is 4,503,478 bytes, 5,544,799 with `--no-inline-forms`; the bound is 1.86 times the first. Tails cost 1,107,432 bytes, a fifth of the module, and the machine's address held in a local (5.1) saves 973,633 | Closed | 8 MiB; if `MCR1`'s module exceeds it the build fails and T1 stays off until the emitter is denser |
| P3 | The start-up allowance is 1 s in each engine on the reference host, from the asset's bytes in memory to `lm_t1_offer` returning | H16: under 45 ms in three engine shells for a module of this shape. Under Node, steps 2 to 6 take 9 ms for `MCR1`'s module (the S6.7 boot record) and 7.6 to 8.4 ms in the compile and collector runs (`webcadr-results/2026-12-05-s6.1b-workloads/README.md`, results commit `edeec8a`); V8 compiles the block functions lazily, during the run | S6.7: the time in Chromium, Firefox and WebKit under the G3 suite's browsers, and in the installed Safari | H16's default (engine 4.5): for an engine over the allowance the owner chooses between splitting the module's functions and leaving T1 off in that engine. Until the measurement, the page loads the module in every engine |
| P4 | Entering a block at any address through a `br_table` costs little and does not stop an engine optimising the function | The P4 record (`webcadr-results/2026-12-05-s6.4a-p4`) measures H16's block module with this prologue and every slot of a block holding its function (`tools/t1-spike --entry any`) against the same module entered at its first address, in five interleaved rounds on a loaded host: warm speed 3% lower in Node 26 (V8), 4% in the SpiderMonkey shell and 13% in macOS 26's `jsc`, each still within 15% of its first-entry speed; the module 19% larger (845,001 bytes against 710,418); compile and instantiate times unchanged; the same final state in every engine | S6.7: the boot in each engine, which shows whether JavaScriptCore's 13% holds on a quiet host | Entries at block starts only. The other slots decline, T0 steps to the next block start, and correctness is unchanged |
| P5 | The harness requires 90% of the boot's steps retired in blocks | An estimate from H14 and the steps per macroinstruction | S6.6: the first measured share; the floor becomes that share less two points | 90% |
| P6 | The core's link reserves 16,384 consecutive table slots at a base the ABI records | The core is linked with wasm-ld's `--table-base` at `LM_T1_SLOT_BASE + 16,384` and `--export-table`, so its own functions follow the region and slots 1 to 16,384 are empty; `check-wasm` reads the exported table under Node and fails unless every slot of the region is empty and the core's first function follows it, then instantiates the module of a control store whose every word is declined against the core and requires the declining function in every slot of the region and no other slot changed. E13 shows that wasm-ld places a block of reserved stub functions contiguously and last | S6.7: the module's instantiation in the three browsers | The host sets the 16,384 slots from the module's exports with `table.set`, E13's settled method, at the cost of an export per block |
| P7 | A step with one operation call costs about 20 ns and one with none a few | H16's synthetic modules. The boot workload (`webcadr-results/2026-12-05-s6.7a-t1-boot/README.md`, results commit `a7fc095`) implies about 39 ns for the average step retired in a block, if T0's steps cost T0's 85 ns inside a T1 run: T1 averages 41.7 ns a step with 94.4% of steps in blocks. The same arithmetic gives about 39 ns on the compile workload and 32 ns on the collector (`webcadr-results/2026-12-05-s6.1b-workloads/README.md`, results commit `edeec8a`) | S6.7 | None needed: the landing rule decides |
| P8 | Microcode 323 does not write the control store or dispatch memory after the load in the compile and collector workloads | H14 is closed for the boot and two Listener sessions only | The `h14` records of those workloads' `lm dev boot --measure` runs (S6.1b) | Correctness does not depend on it: a write changes the digest, the module is no longer in force and T0 runs. The gain is lost for that run, and engine 4.5's default applies |
| P9 | `lm dev compile` gives its boot 13,523,650 steps to reach the PROM's exit | The first form emits the release's control store at step 1,352,365 (`make t1-module`), and the limit is ten times it. H13 puts the PROM and the cold boot before the first macroinstruction at about 2.2 M steps | Closed | 13,523,650 |
| P10 | With every emitted module passed to `wasm-tools validate` in a child process, the fuzz target completes the coordinator's iteration budget | S6.4c: the target runs about 8 inputs a second with the validation on, over its seeds under ASan and UBSan on the development host (300 inputs, a third of them emitting twice for the refusal one byte below the module), so a 600 s run is about 5,000 inputs | The coordinator's run of the budget | Every module is still validated; the run's iteration budget is reduced to what its time allows, and the gate's report gives the count. A run with the validation off does not meet S6.4c |
| P11 | An operation's entry's decode of the working values' word costs a 64-bit load and a shift and a mask for each field it reads | `lm_cadr_decode` is an inline function and an operation reads at most nine of its fields; that the compiler removes the others is expected of it and not measured | S6.7: the cost of a step with one operation call (P7) | An entry extracts each field it reads with the profile table's `LM_CADR_F_*_POS` and `LM_CADR_F_*_SIZE` constants, the values `lm_cadr_decode` is generated from. The interface table does not change |

## 14. Build order

The plan builds T1 in stages S6.4a to S6.7. The order is safe because
of 2.1: at every stage the emitter emits a correct module, a word it
does not compile being declined. A module is first executed when
`retire` and the operations exist; until then the criterion for an
emitted module is that it validates.

| Stage | What it delivers of this design |
|---|---|
| S6.4a | The interface table, its generator and `include/lm/t1_abi.h` (6.2); the writer and the module's framing (6.1, 6.3, 6.4); the routine that emits an operation call and its status test; `compiled` false for every word; `lm dev compile` in both forms (6.5); the module build with its two-emission check and `wasm-tools validate`, documented in `docs/build.md`; the table's reserved region in the Wasm link (P6); P4's measurement |
| S6.4b | The interface table's operations, with their arguments and yields, and its working-values rows (5.2, 6.2); the call routine reading an operation's row; `lm dev compile --no-inline-forms`; ALU and BYTE words compiled: the step of 5.1, the inline rows for them, the generator of section 10 for the two classes, the emitter's report of operation calls by word |
| S6.4c | JUMP and DISPATCH words compiled: the transfer and the tail, rule 2 of the cut; the generator for the two classes; the fuzz target, which validates every module it emits (section 10), and P10's measurement; P1's histogram and P2's size |
| S6.5 | In `step.c`: `step_t` in `src/cadr/step.h` with the members compiled code reaches leading it, its size in the interface table and the Wasm build's assertions of the working values; the helpers as the operations of 5.2, bodies that take the word's fields and the step's values and entries that decode the working values' word, with total results and the three-valued status through the funnel, `lm_t1_ops`, `quiet()` and `retire`, `run->one`. In `fetch.c`: the claim, the offer and `lm_cadr_fetch_code()`. In `src/host/wasm.c`: `lm_t1_abi`, `lm_t1_claim`, `lm_t1_offer`, `lm_t1_retire`, `lm_t1_state_digest` and the function that calls a slot. T0's behaviour is the same before and after, which the lockstep suite and the fixtures show |
| S6.6 | The equivalence harness under Node and its native part, the forms test, and every seed of section 11 in `make check-seeded` but the page switch's and Hostile input's (section 11) |
| S6.7 | The measurement of section 12; if T1 lands, the worker's loading of section 7, the asset with its notice and source, and the `tier=0` switch of section 7 with its seed |

## 15. Rejected alternatives

| Alternative | Why not |
|---|---|
| One function per instruction | 3 to 7 times slower in every engine, and SpiderMonkey leaves it below its baseline tier (H16) |
| Entry points found by analysis: JUMP targets, dispatch-memory targets, return addresses | A list of rules that each new transfer form can break, and it makes the module depend on dispatch memory. Entering at any address needs no list |
| Sequencing and registers cached in Wasm locals, written back at exits | Every exit and every operation call becomes a place where a write-back can be forgotten. Storing constants costs a few stores a step; it is revisited only on measurement |
| Compiling the boundary's deliveries into the module as an operation | It puts a microload fact, the boundary's dispatch address, in the module and a second copy of the run loop's order of tests in an operation. Ending a block before every DISPATCH costs one return to the run loop per DISPATCH |
| A slice that may overrun its budget by the rest of a block | `lm_cadr_run_to` and every test that runs to a step count rely on a call never overstepping. Entering a block only when the budget covers it costs at most 33 steps of T0 at the end of a slice |
| Blocks that branch to one another inside the module | The budget would need a test inside the module (design 17 rejects budget checks at branches) |
| Folding dispatch memory | It is not part of the fetch source, so no generation covers it (engine 3.6) |
| Inline code for everything a step does | A second implementation of the bus, the map and the devices' side effects |
| Operation calls for everything, with no inline forms | Correct and the starting point of each stage; at about 20 ns a call it cannot approach the engine's target |
| A run option in the core that selects the tier | A core that is offered no module is T0, so the option would be a second way to say the same thing. The page's `tier=0` only decides whether the worker offers the module (section 7) |
| A hand-kept ABI number | A forgotten increment lets an old module write a new core's table |
| A native T1 | Another emitter and another loader for a tier whose target is the browser; the native core runs T0 |
| Two statuses, continue and exit | The machine behind a `FAULT` would be excluded from the state comparison, and what an instruction does after its bus has failed would be a question (5.3) |
| A fixed table index for each operation | The link or the host has to place every one; the vector needs no slot (5.2) |
| The key as an exported global | The host could read it only after instantiation, which writes the table (6.1) |
| Hashing the machine's source into the ABI version | A second set of files to name and a new version on every edit to the machine; the build and the manifest pair a module with its core (6.2) |
| The page's module built from the committed control-store fixture | The asset's provenance would not be the release disk's (6.5) |
| A validator library linked into the fuzz target | A new development dependency; the child process validates every module and the iteration budget is reduced if it is slow (section 10, P10) |
| A word's fields passed to an operation as packed arguments | No operation's fields fit three arguments one field each, so each operation would need a packing: a second layout of the word's fields, written in the emitter and read back in the core. The word is the layout T0 already decodes (5.2) |
| The word passed to an operation as two argument halves | A second copy of the value rule 1 stores, which a call site could state wrongly; and one argument left for the step's values, where the ALU and BYTE operations take two (5.2) |
| Source values stored in the working values by the inline reads, and read from there by operations | Two stores in every step, for the sake of the steps that call an operation; arguments cost a step that calls none nothing (5.2) |
