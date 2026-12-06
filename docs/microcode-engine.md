# Microcode engine: T0 as a CADR microinstruction emulator

T0 is a clean-room emulator of the CADR processor. It executes the boot
PROM and the microload the release disk carries (partition `MCR1`,
microcode 323) as data, and the microcode runs System 100. The runtime
implements no Lisp semantics: no macroinstruction handler, pager,
allocator, transporter, trap or stack-group code. Faster tiers are
specialisations of T0's one step function.

Sections 1 to 16 are the design. Appendix A is not: it lists the edits
this design asks of the tree, the other documents and the plan, and it
moves to `plan.md` and `TODO.md` with the change that makes them.

Sizes and bit positions are decimal. Addresses and field values are octal
where marked. A *step* is the execution of one microinstruction. "The
memo" is AI Memo 528, *CADR* [1].

## 1. Problem and evidence

### 1.1 What is matched

The behaviour to match is System 100.0 as microcode 323 runs it on a CADR.
Lisp observes that behaviour through raw words, frames, stack groups, wired
paging tables, meters and microcode addresses. A machine that executes the
microcode produces those surfaces because the same microinstructions
compute them.

### 1.2 Evidence

**Speed.** One experiment ran the reference simulator, a plain C
microinstruction interpreter, over a deterministic boot of the release disk
from power-on to macroinstruction 200,000,000, past the Listener
(`/Volumes/Optaine/lispm/exp/ucspeed/REPORT.md`; one host, a Xeon W-3245 at
3.2 GHz, one thread, Node 26 for Wasm).

| Engine | Microinstructions | Wall time | M uinst/s | M macroinst/s |
|---|---|---|---|---|
| usim, native `-O3` | 7,376,377,010 | 184.9 s, 187.0 s | 39.9, 39.5 | 1.08, 1.07 |
| usim, Wasm32 under V8 | 7,376,377,010 | 205.1 s, 204.3 s | 36.0, 36.1 | 0.98, 0.98 |
| CADR, nominal 180 ns cycle, no waits | | | at most 5.56 | about 0.15 (estimate) |

The window costs 36.9 microinstructions per macroinstruction, a figure that
includes the PROM, the cold boot, paging, interrupts and waiting, and is
specific to this boot and its time rule. Wasm costs 1.10 times native. The
native run is at least 7 times a CADR and the Wasm run at least 6.4 times.
The CADR row is its nominal 180 ns microcycle at Normal speed, ignoring
the ILONG bit and memory waits
([cycle time](../profiles/100/evidence/cycle-time.md)).
The figures are one host and one Wasm engine; section 11.5 repeats them on
this engine.

**Trap surface.** A survey of what Lisp reads from a trapped stack group
(`/Volumes/Optaine/lispm/exp/ehsurface/REPORT.md`) found: the trap's
micro-PC as a key into the 323 error table (344 error entries, 176 of them
proceedable), the registers that entry names, the saved micro-stack block
and the restart micro-PCs a proceed pushes onto it, and an opaque copy of
the stack-group leader. Each is a value the microcode computed. With the
microcode running they are its values, and a restart micro-PC is an address
the machine can execute.

**Hardware documentation.** The memo defines the data paths, the four
microinstruction formats, the functional sources and destinations, the
transfer types, program modification, the two-level map, the instruction
stream, the bus interface, interrupts and the disk controller. The
tumbleweed edition of the CADR manual [2] adds bus address maps and
errata; the schematics [3] are ground truth where prose is vague; the
release's `sys/doc` holds `iob.text`, `disk.text`, `paging.text`,
`nboot.text` and `mcrdoc.text` (the microload file format). Section 4
lists what these leave open and how each gap is closed.

## 2. The construction

**The machine is the CADR's hardware state and one step function over it.
The PROM and the microload are data the machine executes, as the band is.**

One structure holds every register and memory the memo gives the
processor. `lm_step` executes one microinstruction: it reads that
structure, physical memory and the device registers, and writes them.
Nothing else in the runtime changes machine state, and nothing in the
runtime knows what a cons, a frame or a page fault is.

```mermaid
flowchart TD
    U[Fetch source: the boot PROM, then microload MCR1]
    S[lm_step: one microinstruction]
    R[Processor state: registers, scratchpads, PDL buffer, SPC stack, maps]
    B[Bus access]
    M[Physical memory: the System 100 world, paged in from the band]
    V[Device registers: disk controller, TV, IOB, Chaosnet, bus interface]
    H[Host: block store, clock, input, framebuffer sink]
    U --> S
    S <--> R
    S --> B
    B --> M
    B --> V --> H
```

### 2.1 What follows from it

| Requirement | How it follows |
|---|---|
| Guest-visible behaviour equals the CADR's | The microcode computes it. The runtime's obligation is the hardware the memo describes, which is closed, and not the microcode's behaviour, which is some 500 operations with their traps and restarts |
| Machine state has one class | It is the structure, effects pending between steps included. The state image is the structure serialised (section 6) |
| Lockstep compares everything | The reference runs the same microcode over the same hardware state, so every field compares at every macroinstruction boundary (section 7) |
| Traps, restarts, stack groups, paging tables, meters, allocation addresses | The microcode's own |
| Devices have one shape | Register level only; the interrupt microcode fills the guest's buffers (section 8) |
| Host work per slice is bounded | Every step is a bounded amount of host work (section 9) |
| Boot | Power on and run (section 5) |
| Faster tiers cannot change semantics | Each is `lm_step` specialised on fetched words and runs only while those words are unchanged (section 11) |

### 2.2 What the project owns under it

The design removes the microcode's behaviour from the runtime's
obligations. These are the ones it has:

* **The processor model.** Four instruction classes, about 15 functional
  sources and 20 functional destinations, the ALU and byte paths, the map,
  the PDL buffer, the SPC stack, the instruction stream, program
  modification, interrupts, reset.
* **Devices at register level**, with their interrupts and resets.
* **Hardware facts with provenance**: a profile table, a machine contract
  and a register of open points (section 4).
* **The clean-room hand-off** for diagnosing a divergence (4.4).
* **The oracle's side**: four changes to the usim fork (7.5).
* **A microprogram assembler and experiment vectors** (4.3).
* **AGPL data in tests and assets**: every test above the unit level needs
  the PROM and the microload, which are committed as fixtures (decision
  O2); the page ships the PROM, the compiled microload and a Listener
  checkpoint as assets beside the disk (O4, O8).
* **The generation protocol** that keeps faster tiers from running stale
  words (3.6).
* **Speed**: about 37 host-executed steps for each macroinstruction.

A divergence shows as a wrong word after many steps, not as a named
unimplemented operation; section 7.3 is the answer to that.

## 3. Machine model

The model is instruction-accurate: it reproduces the machine's state at
every step. It has no cycle time, clock phases or memory waits; cycle
accuracy is a non-goal.

### 3.1 State

| Element | Size | Indexed by |
|---|---|---|
| Control store (I-memory) | 16,384 words of 48 bits, writable | the 14-bit micro-PC |
| PROM | 512 words, those the image does not supply reading 0; it stands in for the whole control store while the PROM-disable value fetches use is clear (3.6), an address above 511 reading 0 (`cadr.dl` `prom_geometry`) | the micro-PC |
| Dispatch memory (D-memory) | 2,048 words of 17 bits: a 14-bit address and the N, P and R bits; writable. A write's parity bit (17) is discarded | an 11-bit dispatch address |
| A-memory | 1,024 words of 32 bits | instruction bits 41-32 |
| M-memory | 32 words of 32 bits; a write to M location n also writes A location n | instruction bits 30-26 |
| PDL buffer | 1,024 words of 32 bits, with a 10-bit pointer and a 10-bit index | pointer or index |
| SPC stack | 32 words of 19 bits with a 5-bit pointer | the pointer |
| Level-1 map | 2,048 entries of 5 bits | address bits 23-13 |
| Level-2 map | 1,024 entries of 24 bits: access, write, 8 software bits, a 14-bit physical page | the level-1 entry and address bits 12-8 |
| Q, VMA, MD | 32 bits each | |
| LC | 26 bits, with its need-fetch flag | |
| Interrupt control | bits 26-29: sequence break, interrupt enable, bus reset, byte mode | |
| Dispatch constant | 10 bits | |
| Page-fault flag | one flag: the last started memory cycle was refused (3.4) | |
| Halt | one flag: set when the machine stops itself, cleared by reset (3.7, 10) | |
| OPC registers | eight of 14 bits; under the default each step writes slot 0 with the address it fetched from, functional source 6 reads slot 0, and slots 1-7 stay zero (`cadr.dl` `opc`) | |
| Mode register | 8 bits, held by the fetch source (3.6) | |
| Sequencing | `upc`, the address of the instruction to execute | |
| Pending | What one step leaves for the next: `unpc` and `inhibit` (3.2); the OA register (26 low bits, 22 high); a read's word due in MD, and in how many steps (3.4); a control-store write due in the next step, its address and word (3.6); a PROM-disable change due after the next step's fetch (3.6); a stream advance due at the end of the next step (3.5). Reset leaves the group as it was except the due stream advance, which it clears (3.7), its clearing of PROM-disable being a change like a write's (3.6); the boot signal's trap then sets `unpc` and `inhibit` and clears OA (3.7) | |
| Counts | `icount`, `vtime`, `next_tick`, `timer_due`, `events_delivered` (section 9); `steps` (6.1) | |
| Physical memory | the configured frames of 256 words | a 22-bit physical address |
| Devices | each device's registers (section 8) | |

Every index into an internal memory is a bit field exactly as wide as the
memory is long. No value of any field can address outside its array, so
these accesses need no bounds check and a hostile microload cannot make
one. Physical memory and devices are the exception and are reached only
through the bus access of section 8, which checks every address.

### 3.2 One step

The CADR looks one instruction ahead: while an instruction executes, the
next one is already fetched, so the instruction after a taken transfer
runs too, unless the transfer's N bit inhibits it. Two addresses and a
flag give the same sequence of states:

```
lm_step:
    write = the control-store write due in this step (3.6);  clear it
    advance = the stream advance due in this step (3.5);  clear it
    word  = fetch(upc)       with the mode register's PROM-disable, or its
                             opposite while a change is pending (3.6)
    this  = upc;  upc = unpc;  unpc = unpc + 1
    put a read's word in MD if it is due in this step (3.4)
    if inhibit:  inhibit = false            (no effect; OA waits)
                 if advance: advance the stream (3.5)
    else word = word OR oa;  oa = 0;  execute word, fetched from `this`:
        read the A and M sources;
        compute, write the destinations;
        a taken transfer to T sets unpc = T, and inhibit if its N bit is set;
        before any transfer, a call pushes unpc - 1 when N is set and unpc
        otherwise, after DISPATCH bit 25 with N has moved unpc back by one;
        a return, or the POPJ bit, sets unpc from the SPC stack, and a
        main-loop return makes a stream advance due in the next step,
        which makes it at its end, executed or inhibited (3.5);
        a control-store write pushes unpc and pops it again, and
        makes the write due in the next step;
        then, if advance, or the word is a DISPATCH with bit 24 that
        does not write dispatch memory: advance the stream once, from
        LC, need-fetch and byte mode as the step began (3.5)

    if write:  store its word at its address
    complete the PROM-disable change due before this step; a mode-register
    write in this step that changed PROM-disable is now due (3.6)
```

A step is counted whether or not it was inhibited. The instruction that
follows a transfer is whatever `upc` holds. The memo's rule that a call
with N saves the address of the instruction it inhibits, "which may not be
identical to PC+1 if a transfer of control is already in progress", is
then the general case and not a special one. An inhibited step leaves
OA for the next step that executes, as usim does (H5). A taken JUMP and
a DISPATCH that transfers cancel the POPJ bit, as usim does (`cadr.dl`
`sequencing`).

A control-store write is usim's (H5): the JUMP that requests it is
unconditional and makes no transfer, so the instruction after it
executes, and N has no effect. The word is stored at the end of the next
step, after that step has fetched its own word, as usim stores it after
fetching the next word: the instruction after the JUMP runs with its old
word if it is the one written. The store, and with it the fetch source's
generation (3.6), therefore changes between steps and never inside one:
the word a step executes and the facts it is judged by come from the
same control store. The memo's version, a write one cycle later with a
forced return and a cycle with no effect, is the discrepancy recorded in
`cadr.dl` `transfer_types`.

`lm_step` keeps nothing outside the machine structure but T0's
measurement structure, which no step's result reads (6.1): no static
variable and no host stack survives a step. Whatever one step must leave
for the next is therefore a field of the pending group.

### 3.3 Instructions

A microinstruction is 48 bits. Bits 44-43 select ALU, JUMP, DISPATCH or
BYTE; bit 42 is POPJ; bits 41-32 the A source; bits 31-26 the M source, a
scratchpad word or a functional source; bits 25-14 the destination of an
ALU or BYTE instruction, an A-memory address or an M-memory address with a
functional destination; bits 11-10 the miscellaneous function. The
profile table `profiles/100/strata/cadr.dl` holds every field, the functional
source and destination numbers, the ALU function table, the byte mask
rule, the jump conditions and the transfer types, each with its source.
C tables are generated from it.

T0 implements what the memo defines and, where the memo and usim
disagree, what usim does (4.2): reserved functional sources 13 and 22
read 0, miscellaneous function 1 halts in a JUMP and does nothing
elsewhere, and byte mode of the instruction stream (interrupt-control
bit 29) steps LC by bytes. It stops `UNIMPLEMENTED`, naming the address,
the 48-bit word and the field, on:

* a functional source or destination neither the memo nor usim defines,
  and a value usim exits on (functional source 4, JUMP condition 0);
* an instruction with the statistics bit (46) set;
* an access to a diagnostic-interface register, except a write of the
  mode register (3.7), a read of either flag register and a write of 1
  to clock control, which act as usim's (`cadr.dl` `spy_registers`);
* any Unibus-map access.

The [machine contract](machine-contract.md) (2.3) lists every form of the
word that stops, each with the `cadr.dl` default it rests on.

The microload census (H12, `profiles/100/evidence/H12.md`) shows that no
loaded word of the PROM or microcode 323 sets bit 46 or reads functional
source 4, and that some use miscellaneous function 1 in JUMP (the halts,
H10) and reserved functional sources 13 and 22 (one word of
microcode 323 each, H2). Whether a word
OA modification builds has one of these forms, is for the T0 counter of
4.5; the last item stays provisional until a histogram of bus addresses
shows what is reached (H19). A form or address in use is specified and
implemented before the gate that needs it. Parity is not
modelled: the memories hold no parity bits, no parity error occurs, and
the hardware's error halt cannot fire. The ILONG bit and the clock speed
have no effect.

### 3.4 Memory cycles and the map

A functional destination that starts a read or a write maps the VMA
through the level-1 and level-2 maps. Without access permission, or
without write permission on a write, the cycle is not performed and the
page-fault flag is set; it holds until the next cycle starts, as the
memo and usim agree (`cadr.dl` `memory_interface` `page_fault_flag`).
Otherwise the physical address is the entry's page number and VMA bits
7-0, and the bus access performs the cycle. JUMP condition 4 is a page
fault, condition 5 a page fault or a pending interrupt, condition 6
either of those or the sequence-break flag.

T0 does all of this in the step that starts the cycle, as usim does, and
a read's word replaces MD at the start of the second step after it,
before that step reads its sources, whether or not that step is
inhibited: the next step still reads the old MD, and an MD load in that
step is overwritten. One read is in flight at a time: a later start,
including an instruction-stream fetch, replaces the word not yet
delivered. The word in flight is a
pending field. A refused read delivers 0 the same way. The memo places
the map read in the following cycle and starts the transfer at its end,
and makes the machine wait when an instruction touches VMA, MD or the map
while a cycle is in progress; H6a tests whether any instruction order
tells the two apart. A map write takes effect in its own step, as usim's
does; the memo applies it on the following cycle with no pass-around and
forbids the next instruction to use the map. A started cycle and a
map write each reach the map one cycle after their own step, when the
previous step's map write has landed, so only a read of the map through
MD in the next step (source 9, a map dispatch) would see the difference;
H18 counts those steps.

The memo names map bits 23 and 22 as access and write permission, and
elsewhere describes a fault as "a 1 in bit 23". T0 takes a set bit as
permission; H6c records the contradiction.

The map is machine state. The microcode loads it on a fault from the
guest's page hash table and reads it through MD for the map-bit dispatches
of the transporter. The runtime never reads the page hash table.

### 3.5 Instruction stream, interrupts and sequence breaks

LC holds the byte address of the next macroinstruction halfword.
Need-fetch is set when the next advance must read a new word: LC points
at a word's first halfword, or LC was written since the last advance.

The main loop's return address carries bit 14 on the SPC stack. A return
through such a word ends one macroinstruction and starts the next, in two
parts:

1. In the return itself, if need-fetch is clear, bit 1 of the return
   address is forced to one. That skips the two microinstructions that
   test for a fault and take a fetched word. Need-fetch is taken as the
   step began, or as the step's own LC write set it; an advance the
   returning step makes itself, at its end, is not seen.
2. At the end of the next step, executed or inhibited, after that
   step's own effects, the stream advances: LC goes up by 2 (by 1 in
   byte mode), and if a fetch was needed VMA is loaded with the old LC
   divided by 4 and a read starts.

So a microinstruction in the return's delay slot reads LC and VMA as
the return left them, and MD as 3.4 delivers it at the step's start
(a read started just before the return arrives there as usual). This is
the memo's timing and the schematics'
(H17, `profiles/100/evidence/H17.md`), and the reference fork's
(`cadr.dl` `instruction_stream` `advance_timing`). A DISPATCH with bit 24 set
advances the stream at the end of its own step and alters no return
address; a step with a due advance and such a DISPATCH advances once,
and a dispatch-memory write advances only when an advance is due.
Miscellaneous function 3 makes the rotator select the halfword LC names.
H7 and H17 cover these rules.

The interrupt request is the OR of the bus interface's Xbus and Unibus
interrupt bits; JUMP sees it while interrupt enable is set. The
sequence-break flag is interrupt-control bit 26. The microcode decides
when to test them, so interrupts and sequence breaks are taken exactly
where the CADR takes them, inside an operation or between two.

### 3.6 The fetch source

The word a step executes comes from the **fetch source**: the control
store, the PROM and the mode register, whose PROM-disable bit chooses
between the two for every address. One module owns the three. Their
storage is private to it, so no other code can change what an address
fetches; a bus access to the mode register's address is a call into the
module (3.7). The fetch source is a member of the machine structure. It
also holds the flag that a PROM-disable change is due, so the value a
fetch uses is derived from the register and that flag and has no second
copy (`docs/state-contract.md` 1.3).

**Invariant.** Every function of that module that changes the control
store, the PROM or the PROM-disable value fetches use increments the
source's *generation*, a 64-bit count that never decreases. Anything
derived from fetched words records the generation it was derived at and
is used only while the source's generation equals it.

The functions that change the source are the store of a control-store
write, the completion of a PROM-disable change at the end of the step
after the one that changed the bit, the installing of the PROM image at
power-on and the load of a state image. A mode-register write and reset
change nothing a fetch uses until the change completes: the next step's
fetch still uses the value it would have used
([machine contract](machine-contract.md) 11.3). Like the control-store write's
store, a completion happens after a step's fetch, so the generation
changes between steps and never inside one. A derived form does not need that list: it
compares one number. A mutator can be added only in the one file that can
reach the storage, and a seeded test removes the increment from each in
turn (section 12). The generation belongs to this host's copy of the
source. It is not machine state and is not in an image; loading an image
increments it.

**Facts of one microload.** Some facts hold for one microload only:
where its macroinstruction boundary is and which registers the boundary
record reads (7.1). For microcode 323 they are
one record of the profile's `ucode` table (`microloads`), keyed by the
SHA-256 of the control-store contents they hold for: the dispatch table
`OPDTB` and the addresses of `M-INST-BUFFER`, `M-AP`,
`A-PDL-BUFFER-VIRTUAL-ADDRESS` and `A-PDL-BUFFER-HEAD`, the five values
7.1 uses. The table gives their values and their citations; nothing
else is a fact of one microload until a rule of this document needs
it. Compiled code (11.3, 11.4) carries
the same kind of key. The fetch-source module gives the one way to reach
any of them: a *lookup* by the control store's current digest, which
returns the record and the installed compiled code whose key equals it,
and nothing while the PROM is enabled. The record's values reach C only
through the lookup's result, so a fact of one microload cannot be used
while another runs, and a fact added to the record is governed by the
same rule without further mechanism.

**The digest** is the SHA-256 of the control store's 16,384 words, the
digest IDNT records (6.2). The module keeps it with the generation it was
computed at and recomputes it only when a lookup finds the generation
changed, charged 16,384 budget units (9.3). The lookup tells its caller
whether it computed the digest, and the run loop, which makes every
lookup, makes the charge. The run loop makes a lookup
before a step only where a fact is needed: when the step's word is a
DISPATCH through a dispatch address a record names as its boundary (7.1
gives the whole test), and in
deterministic mode
at the first step of each generation (9.1). Because a write completes
between steps (3.2), the lookup before a step sees the store the step's
word came from. A program that rewrites the control store word by word
and meets none of these points computes no digest.

The control-store write is the JUMP write transfer (R and P both set), and
it is unconditional. The memo ("The JUMP
Instruction", and the IWRITED flag of register 766022 under "The
Diagnostic Interface") gives three cycles: a call, a cycle that writes
the word and forces a return, and a cycle with no effect. usim writes in
the JUMP's own step with no transfer, forced return or extra cycle, and
T0 follows usim (3.2, H5). The word is A source bits 15-0 over M source
bits 31-0. The address and word in flight between the JUMP and the end
of the next step are a pending field.

Dispatch memory is not part of the fetch source: no fetched word
depends on it, and it is a member of the machine structure like
A-memory. It has one store routine, reached by miscellaneous function 2.
Every tier reads it at run time for each DISPATCH, so nothing is derived
from it and a write to it changes no generation.

The OA register is ORed into the next word that executes and cleared; an
inhibited step leaves it (3.2). A word so modified is executed by T0 and
is never compiled.

Loading other microcode, including microcompiled functions, needs no
support: it is a sequence of control-store writes. It changes the digest,
so the lookup finds no record and no compiled code, and the machine runs
on T0 (11.3).

### 3.7 The mode register, reset and the boot signal

The mode register (Unibus 766012) is stored state, all eight bits, held
once, by the fetch-source module. The bus access passes a write of that
address to the module, and no device holds the register. The register is
write-only: a read of 766012 is the diagnostic PC register (`cadr.dl`
`spy_registers`), which stops `UNIMPLEMENTED` like the other diagnostic
registers.
The PROM
writes it during the bootstrap, so a write cannot be a stop.

| Bits | Name | Effect in T0 |
|---|---|---|
| 7 | boot | stored and inert, as in usim; the memo's boot is the discrepancy |
| 6 | reset | stored and inert, as in usim; the memo's reset is the discrepancy |
| 5 | PROM-disable | part of the fetch source |
| 4-0 | trap enable, statistics-halt enable, error stop, speed | stored and inert: parity, the statistics counter and clock speed are not modelled |

**Reset** is usim's (`cadr.dl` `reset_and_boot`): it clears the halt
and the mode register, which enables the PROM, and sets the page-fault
flag; it leaves the pending group as it was, except a due stream
advance (3.5), which it clears as the CADR's reset clears the flip-flop
that holds it (evidence/H17.md; machine contract 12.2). Its clearing of
PROM-disable is a change like a write's, so the next step's fetch still
uses the source chosen before it (3.6). The memo's reset also clears the
pipeline flags, which is the discrepancy.
A bus reset (8.2) is another operation and leaves the mode register
alone: the memo zeroes the register on a machine reset, and the microcode
resets the bus with the PROM disabled and goes on running.

**The boot signal** is reset followed by a trap to location 0: `unpc`
becomes 0 and `inhibit` is set, as usim does, and nothing is pushed on
the SPC stack. The step after the signal is therefore inhibited, with
the word the machine was about to execute, and the step after it
executes PROM location 0 (`cadr.dl` `boot_trap`; provisional with
H9b). The trap also clears OA, so PROM location 0 executes unmodified
whatever step the signal falls on, as usim's boot does (`cadr.dl`
`boot_oa`). The signal clears no memory, disk or device register. The
memo requires the PROM to clear the internal memories and load the
microcode and main memory from the disk ("Self Bootstrapping"). This
PROM loads the microcode only; the band load belongs to the microcode's cold
path (5.2). That the PROM's load matches is checked at its exit and at the
first macroinstruction (H9a). The
signal's sources are power-on and the host (`lm_boot_signal`). A boot signal sent by Chaosnet packets is not
modelled.

The character typed with the keyboard's boot keys reaches the loaded
microcode as a keyboard word: the signal sets the keyboard-ready bit of the
I/O board and the low six bits of the word are 046 for a cold boot and 062
for a warm boot (H20). `lm_boot_signal` takes cold or warm and presents the
word before the PROM runs; the microcode's own code, from location 10,
chooses (5.2). The
memo's "load the microcode and main memory from the disk" is the
discrepancy for the PROM: the PROM loads the microcode, and the band load
belongs to the microcode's cold path.

usim fetches each word one step ahead, so the word after a write's step
still comes from the old source; T0 makes a PROM-disable change after the
next step's fetch, a pending field. The PROM and the microload hold the
same two-word loop at locations 6 and 7, and the PROM writes PROM-disable
in the delay slot of a jump to 6. The machine therefore executes PROM
location 6 once, continues the loop from the control store, and reaches
the microload's own code at location 10 (`cadr.dl` `prom_exit`). T0
equals usim at power-on and across the exit
(`profiles/100/evidence/H9.md`). What reset and the trap leave on a
running machine is usim's as its code reads, and no run observes it
(H9b). Which source the CADR itself uses for the step after the write
cannot be seen at this exit, because both sources hold the loop's words
(H9c).

### 3.8 Language and generated code

The emulator and every faster tier are C, like the rest of the runtime:
the step function, the bus access, the device registers and the
dispatcher. The Wasm emitter is C too, and is a build tool: it is
linked into `lm` and into no core library or deployed module (11.3). No
Zig and no other language enters the core. Generators and tools are Ruby.

Field positions, source and destination numbers, the ALU table, the jump
conditions and the device addresses reach C as headers generated from
`cadr.dl` and `io.dl`, the way `include/lm/word_table.h` is generated
from its table. `check-generated` rebuilds them and fails on a difference.

T0's executor is hand-written C that decodes the fields of each word as it
executes it. It is the specification. If measurement calls for specialised
handlers, such as one executor per instruction class and operand shape,
they come from a reproducible generator over the same tables and are
committed as generated files under the same check. They are
not written by hand and not produced by C macro expansion. A variant is
then a function of the tables that anyone can regenerate and diff, a
correction to a table reaches every variant at once, and each variant is
tested against the hand-written executor.

## 4. Evidence for the hardware

### 4.1 Provenance and roles

The emulator is project-owned MIT code, written clean-room. No usim code
is imported.

* **The specification role** reads the memo, the tumbleweed CADR manual,
  the schematics, the release's `sys/doc` files, the System 100 sources
  and usim's source (the fork repository). It writes fact tables
  (`profiles/100/strata/cadr.dl`, `io.dl`) and prose contracts: field
  layouts, ALU function and carry behaviour, byte and dispatch edge cases,
  map and device register semantics, the microload file format. Every
  fact cites its source: a memo section, a schematic sheet, a release
  file, or a usim file and line. No usim code text or structure is carried
  over. It also writes the experiment microprograms of 4.3.
* **The implementation role** works from those tables and contracts and
  from the hardware documents, taking the memo from its public copy [1]
  and not from the release tree. It never reads usim, the System 100
  sources, or the microcode's source, listings or symbol files. It uses
  the addresses and names the profile's `ucode` table records (`OPDTB`,
  `M-AP`) as cited facts, as it uses `cadr.dl`;
  decision O9's exclusion of symbolic names concerns the divergence report
  (4.4). It may see microcode words that a run executed, as data, in the
  form 4.4 gives. It writes the emulator and the assembler `tools/uasm`, whose
  knowledge of the microload format comes from the profile table.
* **usim stays the external oracle** for lockstep and for microprogram
  experiments, reached through its files.

usim's licence, checked in the fork's tree: usim's own source files carry
no licence headers (the bundled ini parser and SHA-256 files and the
fork's adapter files carry their own). The only grant is the repository's
`COPYING.md`, BSD-2-Clause in Brad Parker's name, added in 2020 by a later
maintainer. Three groups of its files are translations of AGPL material
(`udiss.c`; `defmic*` and `qcom*`; `unfasl*`) and are not used as fact
sources beyond what the release sources already permit. `uch11*` depends
on headers in `chaos/` whose licence is unstated: a fact about the
Chaosnet interface cites usim's own file and line, a document or an
experiment, and nothing is taken from `chaos/`.

### 4.2 Priority and discrepancies

A fact is taken from the memo and manual first, then the schematics, then
usim. Where usim and the documents disagree, the engine is tested against
usim running the real microcode, which is the reference, and until an
experiment settles the fact the default is usim's behaviour. The profile
entry records usim's behaviour with its usim citation as the default, the
documents' version as the discrepancy, and the experiment that settles
it. The exceptions are usim behaviour that would be unsafe in the
runtime, such as a write outside an array, where the default is a stop or
a safe value recorded with the safety reason, and a deviation, where the
default departs from usim and the discrepancy gives usim's behaviour. A
form the microload census
(H12) finds in no loaded word may also keep a stop, since it cannot make
lockstep diverge. Each such entry names its basis in `default_basis`:
`usim`, `safety`, `deviation` (a departure from usim that the reference
fork is to adopt: the entry gives usim's behaviour as its `discrepancy`,
and a `TODO.md` item names the entry for the fork change; once the fork
changes, the entry is settled if a document or schematic sheet shows
the fork's behaviour, and otherwise takes the `usim` basis), `unused` (the census) or
`documents_agree`. A fact whose only source is usim is
marked so in the table and listed in `docs/compatibility.md`: T0 agrees
with the oracle on it by derivation, so that agreement says nothing about
the CADR, and the entry names the schematic sheet that would confirm it.

### 4.3 Microprogram experiments

A hardware question is put to the oracle as a program. The specification
role writes a short microprogram and assembles it with `tools/uasm` into
a microload. A scratch copy of the release disk carries it in one of the
empty microload partitions (`MCR2` to `MCR8`), which the label then names
as current; the oracle boots it through the real PROM, and the adapter
exports the state when the micro-PC reaches the program's end address. The
program leaves its results in memory, so the exported words are the answer.

That the PROM loads an experiment microload from a relabelled scratch disk
with no change to the oracle is provisional until it is tried. If it does
not, the fork gains an option that loads a microload file, and the
experiments are otherwise the same.

Each experiment is committed as the microprogram's source, its assembled
words and the result words. They are project-owned: the program is ours and
the results are facts. The same files are unit fixtures for T0, which must
produce the same words.

### 4.4 Diagnosing a divergence

When lockstep finds the two machines apart, the cause is a hardware fact
the contract has wrong or lacks, or code that does not follow a fact the
contract has right. Telling which usually means reading what the
microcode does at that address, which the implementation role may not do.
The work is split in three:

1. **Locating** is mechanical and open to both roles. `lm state-diff` and
   `lm dev trace-compare` bracket the divergence; `lm dev micro-compare` and the
   micro record (7.3) give the first differing step: its count, its
   address, the raw 48-bit word executed, that word's fields as
   `cadr.dl` decodes them, and the state values that differ. The
   implementation role may see all of these (decision O9): an executed
   word is data, as a FEF in a fixture is, and its decode is the
   emulator's own. The report holds numbers only. It carries no microcode
   source, no listing and no symbolic name.
2. **Diagnosing** is specification-role work, and only that role's. It
   reads the microcode source at the address, the documents and usim, and
   names the cause. Its output is a vector in the form of 4.3 that fails
   on the engine as it stands: a microprogram, or the step's state
   before, its word and its state after as the oracle exported them. With
   the vector comes either a change to `cadr.dl` or the machine
   contract, with the fact's citation, or, when the contract is already
   right, the clause of it the vector shows.
3. **Fixing** is implementation-role work, from that output alone. The
   hand-off does not say what the microcode was doing.

The implementation role does not assemble executed words into a listing
of the microload or reason about the microcode's intent. A question that
needs either goes to the specification role.

### 4.5 Register

Every entry is provisional until its experiment runs. The default applies
if the experiment cannot be run or does not settle the question. Where the
documents and usim disagree, the default is usim's behaviour unless it
would be unsafe in the runtime (4.2).

| ID | Provisional statement | Closed by | Default |
|---|---|---|---|
| H1 | The oracle counts one microinstruction per step, inhibited steps included | Closed: usim's count is read, and the oracle's cumulative count at every boundary of the G2 typed session, its 250,000,000 boundaries, equals T0's `steps` (`profiles/100/evidence/H1.md`) | `steps` is compared with the oracle's count (7.2) |
| H2 | ALU results, carry out, the three magnitude conditions of JUMP and the two output-bus shifts are as the memo's table states for all 32 functions and both carry-ins | Vectors from a microprogram over every function, both carries and boundary operands; usim's ALU code as the cited source for what the memo omits | usim's behaviour, marked oracle-only |
| H3 | The multiply step, divide step, remainder correction and initial divide step, and the Q shifts, are as the memo states | Vectors: products and quotients of boundary operands | usim's behaviour, marked oracle-only |
| H4 | A byte whose mask index overflows 32 selects no bits; the four MR and SR combinations are as the memo states | Vectors over all 32 x 32 rotation and length pairs | The memo, except where usim differs: MR = 0 and SR = 0 output 0, as usim (`cadr.dl` `byte_modes`) |
| H5 | Return addresses for calls with and without N, the DISPATCH bit-25 return and POPJ combined with each dispatch transfer type follow 3.2. The control-store write is usim's (3.2, 3.6): unconditional, with no transfer, forced return or extra cycle; the instruction after the JUMP executes with its old word if it is the one written. An inhibited step leaves OA for the next step that executes | Microprograms that record the SPC stack after each form; one that writes the word after itself, with and without N, and records which instructions execute; one that tries to build the OA case | usim's behaviour, for each form (`cadr.dl` `transfer_types`, `dispatch`, `sequencing`); the memo's three-cycle write is the discrepancy |
| H6a | Performing a cycle in the step that starts it is indistinguishable from the memo's following-cycle map read (3.4) | A microprogram that uses VMA, MD and the map in the step after it starts a cycle | usim's timing, marked oracle-only: the map check and transfer in the starting step, a read's word replacing MD at the start of the second step after it, a pending field (3.4) |
| H6b | A refused read leaves memory unchanged and delivers 0 to MD as a read's word is delivered (usim); the documents do not say what MD holds | A microprogram; usim's memory code as the cited source | usim's behaviour, marked oracle-only |
| H6c | A set map bit 23 grants access and a set bit 22 grants write; the memo states both polarities | A microprogram that maps a page each way and tests the fault conditions | usim's behaviour, marked oracle-only |
| H6d | A read of nonexistent memory returns all ones and sets no error bit, and an unclaimed Xbus I/O address reads 0 and sets Xbus NXM (usim); the documents expect the NXM bit for memory | A microprogram; usim's memory code as the cited source | usim's behaviour, marked oracle-only. The microcode sizes memory by probing, so this closes before the cold boot can run |
| H7 | Need-fetch and miscellaneous function 3 are as the memo states for halfword mode | A microprogram stepping LC through a word | The memo, and usim's rotation where the memo's formula contradicts its own closing sentence (`cadr.dl` `instruction_stream`) |
| H8 | JUMP conditions 5 and 6 see the interrupt request only while interrupt enable is set, and the sequence-break flag always | A microprogram with a device raising a request | The memo |
| H9a | The PROM image `sys/ubin/promh.mcr` (20,480 bytes) is in the microload format; the PROM disables itself through the mode register inside a two-word loop at locations 6 and 7 that the microload also holds, so the control store supplies the loop and the microload's own code starts at 10; T0 from an all-zero power-on state passes the PROM's self-test and leaves the control store and dispatch memory `MCR1` gives, and the machine at the first macroinstruction is the oracle's | Closed by G1p, G2's state image at boundary 1 and `profiles/100/evidence/H9.md`. Two facts of the CADR itself stay open, and neither can make T0 differ from the oracle on the pinned PROM: the PROM's size (its schematic sheet) and that its chips held the image's words (a dump of them) | The PROM's geometry is usim's: 512 words, 0 where the image supplies no word, and every address fetched from it while enabled (`cadr.dl` `prom_geometry`); the chips hold the image as usim reads it (`prom_load`) |
| H9b | Reset and the boot signal leave the SPC stack and the registers as 3.7 says | Closed at power-on: usim's reset and boot code is read, and T0 equals the oracle's micro record there (`profiles/100/evidence/H9.md`). Open for a signal on a running machine: a boot signal raised at a chosen step of the oracle, with the micro record across it | usim's behaviour, marked oracle-only; the trap clears OA (`cadr.dl` `boot_oa`) |
| H9c | The word executed in the step after a write that changes PROM-disable comes from the old source, because the CADR has fetched it by then | Closed for T0 against usim by the micro record across the PROM's exit (`profiles/100/evidence/H9.md`). The CADR's own timing is open. It decides no word at the exit, where both sources hold the same words, nor at any write of the mode register a search of the release's sources finds, the microload's and Lisp's, each of which leaves PROM-disable set; code with no source in the release, or a user's `%UNIBUS-WRITE`, could still change it, which a T0 count of PROM-disable changes after the exit would show. The schematic's fetch timing would settle it | usim's behaviour, marked oracle-only: the change takes effect after the next step's fetch, a pending field (3.6, 3.7) |
| H10 | The machine halts only through a JUMP with miscellaneous function 1 (HALT-CONS) | Closed: usim's rule, and the H12 census shows microcode 323's halts (`ILLOP` at 19, `XHALT` at 112) are such JUMPs | T0 halts after the step of a JUMP with miscellaneous function 1 (`cadr.dl` `misc_functions`); no address list exists |
| H11 | Disk controller, IOB, TV, Chaosnet and bus-interface registers behave as section 8 states, and a bus reset returns each device to the state its documents give | Closed for T0 against usim over the boot and the G2 typed session: the boundary records and step counts are the oracle's at every boundary, and the whole image, device record and written disk blocks included, at four checkpoints after the microcode's bus reset (`profiles/100/evidence/H11.md`). Open: the CADR's own behaviour where usim is the only source (`docs/compatibility.md`, the bus reset of every device but the TV, and the reset's trigger: the memo resets when bit 28 goes from one to zero), settled from the memo's disk and bus chapters, `disk.text`, `iob.text` and the schematics; and device behaviour the session does not reach, such as Chaosnet traffic, the interval timer's interrupt and the TV's frame interrupt | usim's behaviour, marked oracle-only; a bus reset at every write of interrupt-control bit 28 as one, the bus interface's error status included (8.2) |
| H12 | The PROM and `MCR1` use only instruction forms 3.3 implements | The microload census: every control-store word classified by field (the Ruby census of `profiles/100/evidence/H12-census.md`, and `lm dev ucensus`, which classifies each word with the step's own `lm_cadr_word_class` and reports a word T0 would stop at by its form, S1-S7, at its address); a T0 counter for forms that arise only after OA modification. The counter has one count for each form the census finds in no loaded word, and adds one when a word that executes has the form and the same word as fetched, before OA modification, does not. It counts nothing a loaded word holds, and a word with a stop form does not execute and is not counted: its stop report is the record. Whether a loaded word executes is read from the micro record, not from this counter | A form outside the set stops where it executes |
| H13 | The PROM and cold boot before the first macroinstruction are a small part of the 7.4 G microinstructions to the Listener, and a large part of the rest is waiting on virtual time | Closed by the step counts by micro-PC (`lm dev boot --measure`, `h13` records) over the boot to boundary 200,000,000 (`webcadr-results/2026-12-05-s6.1-boot-baseline/README.md`, results commit `e303ce3`): the PROM and the cold boot are 0.03% of the steps; from boundary 1,000,000 the machine runs one steady loop at the idle Listener, 36.87 steps per macroinstruction, 97.5% of the window. The waiting is macrocode, not a microcode spin | None needed for correctness; it sets section 11's priorities |
| H14 | OA modification precedes a few per cent of executed instructions; microcode 323 never writes the control store after the PROM's load and writes dispatch memory rarely | Closed for the boot and two Listener sessions by T0's H14 counters (`lm dev boot --measure`, `h14` records, [lockstep](lockstep.md) 2) over the boot to boundary 150,000,000 and the typed and window-system sessions from there to 250,000,000 (`webcadr-results/2026-12-05-s6.3a-h14-h16/README.md`, results commit `f6dd7b8`): OA modification is in effect on 0.92 to 0.94% of executed words, at 58 to 66 addresses; the control store and dispatch memory are written only by the PROM's load (28,833 and 4,096 writes), never after it. Open: the compile and collector workloads of 11.5, whose `lm dev boot --measure` runs report the same records | T1 stays correct at any frequency; only its gain changes. If the microcode writes the control store after the load, each digest the boot passes through gets a microload record, and the build emits the control store at the Listener |
| H15 | For the frequent macroinstructions a few microinstruction paths cover most executions | A per-opcode histogram of path digests from T0 over the boot and a compile workload | T2 is not built |
| H16 | V8, SpiderMonkey and JavaScriptCore instantiate a module of the shape T1 emits for 16,384 instructions within the worker's start-up allowance, and optimise it | Provisional, from the spike (`tools/t1-spike`, `tools/t1-spike-run.js`; `webcadr-results/2026-12-05-s6.3a-h14-h16/README.md`, results commit `f6dd7b8`) in Node 26 (V8), the SpiderMonkey 153 shell and macOS 26's `jsc` on a loaded host: each engine compiles and instantiates synthetic modules of 0.7 to 2.3 MB in under 45 ms. With one function per block each optimises the hot code (warm speed 1.3 to 4.0 times its baseline tier's); with one function per instruction every engine runs 3 to 7 times slower and SpiderMonkey's default stays below its baseline tier. The allowance is 1 s, itself provisional ([T1's design](design-ucode-compiler.md) P3); a quiet-host rerun and the browsers themselves confirm | T1 splits its functions further, or stays off in that engine |
| H17 | The instruction-stream advance after a main-loop return happens at the end of the next step, executed or inhibited, after that step's effects; bit 1 is forced in the return when no fetch is needed (3.5) | The CADR schematics (`profiles/100/evidence/H17.md`); a microprogram that returns through a bit-14 word with and without `XCT-NEXT` and reads LC, VMA and MD in the next step, with and without need-fetch, run on the reference fork as a regression test (the fork follows this timing); muir-sim as a cross-check | The schematics' and the memo's timing, as 3.5 gives it; settled by the schematics (machine contract decision 10) |
| H18 | Microcode 323 and the PROM never read, as an M source, an SPC location the previous step wrote; they read a PDL-buffer location the previous step wrote only into M-GARBAGE (M location 0), the microcode's discard location; and they never read the map through MD (source 9, a map dispatch) in the step after a map write. usim returns the new word; on the CADR such a read returns the old one, because those memories have no pass-around. A started cycle and a map write are not such reads: each reaches the map a cycle after its step (machine contract 8.11). Over the G2 session the only such reads are 94 at control-store 14061 (`XFLOOR-2-A`), and over the S4.2 window-system session 363 there and 6 at 13506 (`POP-PP-J`, after `SFLPACK-P` returns 0.0); no observed word uses M-GARBAGE's value before the next write of location 0, one step after 13506 and six steps after 14061 on the session's path (`profiles/100/evidence/H18.md`) | The H18 count over the boot and the system sessions, with machine contract 8.11's uses; each count attributed to its executing address by the measurement file's `h18 SPACE ADDRESS COUNT` records ([lockstep](lockstep.md) 2) and that word found in the microcode source | usim's behaviour: T0 writes at once and the next step sees the write. The H18 count keeps the previous step's write marks and counts each step that makes such a read or map use. A step leaves at most one mark, so a step counts once (machine contract 2.4). M-GARBAGE after such a read holds the new word where the CADR holds the old one, a recorded discrepancy with no known reader |
| H19 | Outside main memory the PROM, the microcode and Lisp reach only the bus addresses section 8 lists | A histogram of bus addresses from T0 over the boot and the system sessions | An address of a device usim models and section 8 does not stops where it is reached; an address no device claims answers as usim's bus does (8.1) |
| H20 | A boot signal presents a keyboard word to the microcode: the loaded microcode's own code, from location 10, reads CSR bit 5 and the low six bits of the word, takes a cold boot (reload the band) for octal 046 or no word, and a warm boot (no band reload) for any other code, 062 for RETURN (`ukbd.lisp`, `nboot.text`). The I/O board schematic is not in the release tree; that a warm boot of the oracle and of T0 from one checkpoint agree is not compared (`profiles/100/evidence/H20.md`) | The warm-boot comparison of S4.6, which needs a usim fork change (state restore with export, or a clean boot at a boundary); the specification role reads `showmcr` output for a main-memory section of the MCR | usim's behaviour: the signal presents usim's word (077600046 cold, 077600062 warm) and runs the PROM; main memory is kept except word 777 and any MCR main-memory section; if the fork is not changed the default stands uncompared |

## 5. Boot

### 5.1 Power on and run

`lm_power_on` zeroes every memory and register, attaches the disk and the
PROM image, both validated, and raises the boot signal (3.7). `lm_run`
does the rest. The PROM tests the processor, reads the label, loads the
current microload from its partition into the control store, dispatch
memory, A- and M-memory and main memory, disables itself and enters the
microcode. The microcode sizes memory, reads the label, expands the band
into the `PAGE` partition, builds the paging tables and enters the initial
function (`profiles/100/evidence/E6.md` gives the sequence).

There is no direct boot that constructs the state at the first
macroinstruction: that state is the microcode's output, and the PROM's
self-test checks the processor model on every boot. The band and the
microload are parsed by the PROM and the microcode. Attaching the disk
uses the runtime's label reader for one thing, the drive's geometry, which
the controller needs to turn a cylinder, head and sector into a block.

Speed does not argue for a shortcut. A direct boot would skip only the
steps before the first macroinstruction, while the cost of reaching the
Listener is in the 200,000,000 macroinstructions after it. The fast start
is a state image taken at an idle Listener, which the page ships as a
separate asset with the AGPL notice and corresponding source (decision
O8). It is a startup shortcut that satisfies no gate, and a cold boot is
always offered. Its clock continues from the value it was saved with
(9.2), so after a resume the guest's time of day is behind by the
checkpoint's age unless the guest asks the time server again. Whether
System 100 asks again is unverified; resuming the checkpoint with the time
peer attached settles it. Until then, and if it does not ask, a cold boot
is the way to a correct time of day.

The PROM is not on the disk, whose partitions are `MCR1` to `MCR8`,
`PAGE`, `LOD1` to `LOD8` and `FILE`; the reference takes it from the
release's `sys/ubin/promh.mcr`. It is a digest-verified asset beside the
release disk, with the same AGPL notice and source link,
recorded in `profiles/100/sources.lock`.

### 5.2 Booting a running machine

`lm_boot_signal(vm, kind)` raises the boot signal on a machine that has
state; `kind` is cold or warm and any other value is refused. The signal
presents usim's keyboard word to the I/O board (keyboard ready set, word
077600046 for cold and 077600062 for warm, with the keyboard interrupt as
usim raises it) and runs the PROM again. The loaded microcode then
chooses: a cold boot reloads the current band, a warm boot goes to the
start of the world's initialisation with main memory as it is, and any
code other than 046 is warm in the microcode (H20). The PROM reloads the control store on
either path. A cold boot is how the user recovers a machine stuck in a
loop. The call is refused on a machine stopped `FAULT` (section 10).

The reference's adapter numbers boundaries from one power-on
(`docs/reference.md`) and is given no boot signal inside a run. A session
that contains one is compared in lockstep up to the signal and not after
it. No reference state exists for the machine after the signal: main
memory is not cleared and time carries over, so it is not the machine a
power-on boot gives, and its screen need not match one. The check after
the signal is functional: the machine reaches the Listener and runs the
scripted session of S4.6. `docs/compatibility.md` lists this lockstep
limit.

### 5.3 If the PROM cannot be run

If H9a fails because the PROM depends on hardware behaviour no source
settles, boot uses a loader instead: C code reads the label, parses the
current microload's sections, fills the memories and enters the microload
where the PROM does. The state at the first macroinstruction is then
compared with the oracle's, and every word that differs because the PROM
did not run is listed by name. The loader exists only if H9a fails.

## 6. Machine state and the state image

### 6.1 One class of state

Every element of 3.1 is machine state, held once, at its hardware home.
The top of the stack is in the PDL buffer, the page map in the two map
memories, the micro-stack in the SPC stack. The Lisp-visible microcode
variables are A-memory words because the microcode keeps them there.

An image taken after any step loads back to the same machine. This holds
by construction and not by a list: `lm_step` keeps nothing outside the
structure (3.2), and the image records every field of it. What is
provisional is narrower: whether the pending group names every effect the
CADR delays (H5, H6a, H9c, H17, H18). A missing one is a wrong model, found by
lockstep, and not an image that fails to round-trip.

`steps` counts steps executed since power-on, inhibited ones included. No
step reads it. It is in the image so that the micro record, measurements
and the comparison with the oracle's count (H1) stay absolute across a
load. `icount` counts macroinstruction boundaries and is the time base of
section 9.

Not machine state, and not in an image: the fetch source's generation and
its current digest, an installed module, the slice
budget, the stop record, and input the host has queued but no device has
taken.

T0's **measurement structure** is a second structure, beside the machine
structure, for what the experiments count: the H12 and H14 counters, the
H18 count and the marks of the previous step's PDL-buffer, SPC and map
writes that the H18 count reads. It is not machine state by its type: no
step's result reads it, it is not in an image or compared, and a load
clears it. A field is added to it only if no step's result depends on
it; anything a result depends on is a field of the machine structure.

### 6.2 State image, version 3

The [state contract](state-contract.md) gives the framing, every
section's layout, the CPU record, the reader rules with their samples,
the refusals of a load and a save, and the rules for the counts and
time; this section says what each section holds.

| Section | Payload |
|---|---|
| IDNT | The profile name; the disk's block size and blocks; the SHA-256 of the base disk image; the current band's and microload's partitions with their SHA-256 in the base image; the SHA-256 of the PROM image, of the control-store contents and of the dispatch-memory contents |
| CPU | A fixed record: the counts; flags (partial image); `upc`; the pending group; Q, VMA, MD; LC and need-fetch; interrupt control; the dispatch constant; the page-fault flag; halt; the OPC registers; the mode register; the PDL pointer and index; the SPC pointer and its 32 words; the 32 M-memory words |
| AMEM | The 1,024 A-memory words |
| PDLB | The 1,024 PDL buffer words |
| MAPS | The 2,048 level-1 entries and the 1,024 level-2 entries |
| IMEM | The 16,384 control-store words, 48 bits each in a 64-bit field |
| DMEM | The 2,048 dispatch-memory words |
| PMEM | The configured frame count and the recorded frames |
| DISK | The write generation, the overlay identifier, and the blocks written since the base image or none when the identifier names an overlay |
| DEVS | Every device register of section 8, in one versioned record; required. The mode register is in CPU and not here |
| END | SHA-256 of everything before it |

A reader rejects a field with bits set that its register cannot hold, an
IMEM or DMEM section whose SHA-256 is not the one IDNT gives, and a
device buffer length or index beyond its buffer; the Chaosnet buffer
pointers are bounded by their buffers, not by masks, so they are checked
and not masked. It does not
reject a map entry whose page lies outside the configured memory: the
machine can be in that state, and a use of the entry reaches the bus
access, which decides. It reads version 3 only; no version 2 image is
converted.

Nothing trusts an IDNT digest in place of contents. The digests identify;
whatever depends on the control store is keyed on the digest the fetch
source computes from the words loaded (3.6).

The PROM is not in an image. `lm_load_state` takes the PROM image as an
input, checks it as `lm_power_on` does, and also refuses one that does
not hash to IDNT's digest. It refuses an image whose configured memory
differs from the machine's; `lm_state_facts` gives a host the image's
configured memory and size before it reads the image whole.
`lm_save_state` refuses a machine stopped `FAULT`.

A partial image (a fixture) may omit IMEM and DMEM. The caller then
supplies them, and the loader refuses contents that do not hash to IDNT's
digests. An unrecorded frame of a partial image is absent, and an engine
that reaches one stops `FAULT` naming it.

The oracle's export writes the same sections from its own structures and
does not flush the PDL buffer into memory.

## 7. Lockstep and fixtures

### 7.1 Boundaries and the record

The comparison is at macroinstruction boundaries, defined as the adapter
defines them: the execution of a DISPATCH whose dispatch address is the
opcode table `OPDTB`. The microload record (3.6) gives that address
(D-memory 2300 octal for microcode 323) and the registers the boundary
record reads.

The next step is a boundary when all of the following hold. They are the
adapter's conditions (usim `uexec.c`, where the step calls
`adapter_boundary`), and the set is closed:

1. the step is not inhibited;
2. its word is fetched from the control store, the PROM being disabled
   for that fetch;
3. the word, after OA modification, is a DISPATCH;
4. its miscellaneous function is not 2, so it does not write dispatch
   memory;
5. its dispatch address is the boundary address of the record the
   lookup before the step returns.

At a boundary the run loop does the boundary's work, which is the
deliveries of 9.1 in deterministic mode and one added to `icount` in
either mode, and then executes the step. A run asked to stop at boundaries instead returns `BOUNDARY`
(section 10) before any of that work, with the DISPATCH as the next
step, under two rules that need no state:

* A boundary that is the first step of a call to `lm_run` is not a stop.
  The call that resumes after a `BOUNDARY` stop therefore does the work
  and executes the DISPATCH, and stops at the boundary after it.
* The boundary is tested before the budget. A run that returns `BUDGET`
  is therefore not at a boundary, and a caller that asks for the stop in
  every call is told of every boundary but one its first call starts
  on, which it knows from the image it loaded.

The work and the step are two things. If the DISPATCH's word has a stop
form (machine contract 2.3), the deliveries are made and `icount` is
counted, the step changes nothing, and the stop is `UNIMPLEMENTED` and
terminal, so no run resumes between them.

At the stop the machine is the one the adapter exports for that
boundary: the adapter exports before its deliveries, with the count of
boundaries dispatched before this one, which is `icount`.

The boundary record is computed from registers by the adapter's own
definitions (`docs/reference.md`): `pc` is LC minus 2 (no advance is
due at a boundary, machine contract 10.2), `sp` and `fp` are
the PDL pointer and `M-AP` turned into virtual addresses with A 431 and
A 432 (the record's addresses), `tos` is the PDL buffer word at the
pointer, `inst` the halfword of `M-INST-BUFFER` (the record's address)
that `pc` selects, the high half when bit 1 of `pc` is set and the low
half otherwise, and `upc` the
DISPATCH's address, which is compared. The record is computed at the
`BOUNDARY` stop and numbered `icount` + 1; the boundary's work changes
none of the registers it reads, and reading them has no side effect.

The trace takes a record only at a boundary whose DISPATCH has the
adapter's shape (usim `adapter.c`, `expected_dispatch`), five
conditions in all: word bit 31 is 0, so the M source is M memory; the
word's `m_address` is the record's `M-INST-BUFFER` address (M 31 for
microcode 323); the miscellaneous function is 3; word bit 4 is 1; and
interrupt-control bit 29 is 0. At a boundary of any other shape the
trace ends with a report naming the step and the word, as the
adapter's run does. The digest, the trace lines and the commands that
write and compare them are as `docs/lockstep.md` defines them.

### 7.2 What is compared

At a checkpoint the whole image is compared bit for bit, device record
included. The OPC registers are compared: they are a functional source,
and the memo has trap routines read them, so they are guest-visible.
`steps` is compared: the oracle counts steps as this engine does (H1).
No field is left out; a field would be
excluded only by name, with evidence that the oracle does not model that
hardware.

### 7.3 Narrowing below a boundary

A divergence is first bracketed between two boundaries
(`docs/lockstep.md`). Inside one macroinstruction it is found with a micro
record ([`docs/micro-record.md`](micro-record.md)) the adapter writes for a
window of steps, which may start at power-on: for each step its count,
address and the next two, the 48-bit word executed after OA modification,
the destination and value an ALU or BYTE step wrote, and the sequencing,
PDL, SPC, memory-interface and interrupt registers after it. A digest per
N steps covers runs too long to record line by line. `lm dev micro-record`
writes the same record, and the first differing line is the divergence.
Section 4.4 says who reads the result.

### 7.4 Fixtures

A fixture is what `docs/fixtures.md` defines: a copy of what the oracle
wrote for a clean window, restricted to the frames the oracle touched. A
window is a range of boundaries of the reference's run; its images are
the fork's version 3 exports, restricted by the builder. The engine
starts with the oracle's map, PDL buffer and registers, so it touches the
frames the oracle touched and needs no others. A fixture omits the
control store or the dispatch memory only when IDNT gives for it the
digest of the committed `MCR1` contents, which the runner then supplies
(decision O2); otherwise the fixture includes that section (6.2).

A fixture run executes from the entry image to the exit boundary and
compares the whole exit image.

### 7.5 The fork's part

Changes to the oracle are commits in the fork, adopted by its pin:

1. the version 3 export;
2. the cumulative step count on `D` and `I` trace lines;
3. the micro record for a window;
4. an export when the micro-PC first reaches a given address, for
   microprogram experiments and for states before the first boundary.

## 8. Memory, bus and devices

### 8.1 The bus access

The processor reaches everything outside itself through one routine pair,
a read and a write of a 22-bit physical word address:

| Physical address (octal) | Reaches |
|---|---|
| 0 up to the configured memory | the physical store, by index, bounds-checked |
| from the configured memory to 16777777 | nonexistent memory (H6d) |
| 17000000-17377777 | Xbus I/O: a device's register, by table |
| 17400000-17777777 | Unibus: word n of the range is Unibus byte address 2n, 16 bits wide |

An address in an I/O range that no device claims answers as usim's bus
does (`cadr.dl` `bus_access`): it reads 0, drops a write and sets the
bus interface's NXM bit. An address of a device usim models and this
engine does not (the tape controller) stops
`UNIMPLEMENTED` naming it (H19). A mapped access to physical page 36000
reaches the TV memory by usim's rule, and one to pages 35774-35777
reaches A memory as usim's does (`cadr.dl` `bus_access`,
`bus_address_space`). The disk controller's transfers reach the store through
the same bounded physical accessor, and one store routine is the single
writer of physical memory.

Virtual addresses exist only in the microcode: translation, forwarding,
transport, the write test and code fetch are its work, over the map it
maintains. Tools and the page's Inside view read guest memory through
the observation module (`lm_observe`, [the Inside view](inside-view.md)
3.4): through the map when the page is mapped, else through the guest's
page hash table, else the word is not resident. The module is tool code
over the profile's layout tables: it reads physical memory only, runs no
microcode and changes nothing.

### 8.2 Devices

Each device is its registers at their bus addresses (`devices.dl`,
agreeing with `io.dl`), an interrupt request and a reset.

| Device | Bus address (octal) | Model |
|---|---|---|
| Disk controller | Xbus 17377774-17377777 | Four registers. A write of the start register runs the transfer the device contract specifies to completion (a command over a CCW list, every block and CCW bounded, writes into the overlay) and raises the Xbus interrupt when the command asks |
| TV | Xbus 17000000-17077777, control 17377760 | Memory, the control register, the frame dump |
| Keyboard | Unibus 764100, 764102, CSR 764112 | The data registers, the ready and interrupt-enable bits, the interrupt. The microcode's handler fills Lisp's buffer |
| Mouse | Unibus 764104, 764106 | Two registers; the microcode tracks |
| Clock, beeper | Unibus 764120-764124, 764110 | The microsecond latch, the 60-cycle counter and interval timer, the click |
| Chaosnet | Unibus 764140-764156 | Registers and the interrupt request |
| Bus interface | Unibus 766040-766044 | Interrupt status and vector, error status |

The disk is synchronous: a transfer completes inside the step that starts
it, as the oracle's does, so no step waits on storage and the core needs
no continuation. The host supplies a read-only base, a write overlay in
caller-owned memory, `time_us` and `net_send`, as `design.md`'s host
interface gives them. A base read that fails or an overlay that is full
stops the run; the engine never fabricates a controller status.

The mode register's address, Unibus 766012, belongs to no device: the bus
access passes a write of it to the fetch source (3.7).

**Bus reset.** Every write of interrupt control with bit 28 set reaches
the bus interface, its error status included, and every device, as usim
does; the memo resets on the change from one to zero. The microcode does
this at the start of each boot. Each device model has a reset entry with the effect the
device contract gives (section 5 there: the bus interface's error status
and the TV's vertical flag clear, and every other device keeps its
state). The boot in lockstep shows T0's reset leaves the reference's
device state; what the CADR's reset clears in the bus interface, the disk
controller, the I/O board and the Chaosnet interface stays unverified
until their schematics are read (H11). A bus reset does not reach the
mode register.

The device record always holds a value for every register. Input the host
has queued and no device has taken is not in it: the host keeps its queue
across a checkpoint, and loses it with the session.

### 8.3 Security

* Guest addresses reach host memory only through the bus access, which
  checks every physical address against the configured store, and through
  internal memories whose indexes cannot leave them (3.1).
* The disk, the microload on it and state images are untrusted. The
  microload is executed, not parsed: any 48-bit word is a defined step or
  a stop, so a hostile microload can compute only over the machine's own
  arrays. A fuzz target runs T0 from arbitrary control-store contents and
  state under ASan and UBSan.
* The PROM image is accepted only when its size and SHA-256 are the
  profile's (`sources.lock`), checked before it is parsed. Its parser
  therefore reads one known image; it is bounds-checked and has no fuzz
  target. The loader of 5.3, if H9a calls for it, parses the disk's
  microload and is fuzzed.
* The state image reader validates every length, range and device buffer
  index before use (6.2) and is fuzzed.
* Disk transfers check every block number against the label's geometry and
  every CCW against the configured memory.
* A compiled module has the core's memory, so it is trusted as the core
  is. The host instantiates one only as the page's own asset, after its
  bytes match the digest the page pins. A user can supply a disk, never a
  module. The core then enters it only under the key check of 11.3.
* The emitter runs at build time. It initialises every byte it emits and
  refuses a module over its size bound, which fails the build. The host
  bounds the asset's size before it reads it into memory. T2's limits
  belong to T2's design.
* The guest gains no host capability: no path, URL or network access
  exists below the device registers, and the Chaosnet interface is
  isolated unless the host attaches a peer.
* Limits: configured memory, disk size, overlay capacity, state-image
  size, slice budget, compiled-module size.

## 9. Time, events and the budget

### 9.1 Deterministic time

Deterministic mode uses the reference's rule (`docs/reference.md`; usim's
`adapter_events_at_boundary`):

* Virtual time advances one microsecond for each macroinstruction
  completed, counted at the boundary after it, and one at each read of
  the microsecond clock. A boundary therefore advances `vtime` only when
  `icount` is not 0, and the first boundary from power-on advances
  nothing. In a deterministic run from power-on, `vtime` at a boundary,
  before the boundary's work, is the clock reads so far plus `icount` -
  1, or the clock reads alone while `icount` is 0. The first clock read
  after boundary 1 (step 2,036,164) therefore returns the number of
  clock reads before it, as the reference's micro record shows. A
  `BOUNDARY` stop is before the boundary's work (7.1), so a machine
  stopped at boundary `icount` + 1 has this `vtime`, as the image the
  adapter exports there does. After a `stop_at` stop at that boundary
  the reference's log line at exit reads the time after the boundary's
  work and says one more whenever `icount` is not 0
  (`docs/reference.md`, Deterministic mode).
* The 60 Hz tick is due at each multiple of 16,667 microseconds and is
  raised at the first boundary that reaches it. Each multiple `vtime` has
  passed counts the 60-cycle counter once (modulo 65,536), the TV ticks
  once however many have passed, and `next_tick` moves to the
  first multiple above `vtime`. A long `%BEEP`, for example, can pass
  several multiples inside one macroinstruction. Interactive time counts
  one tick instead (9.2).
* The interval timer fires at the first boundary at which `vtime` has
  reached `timer_due`.
* A logged input is delivered at the boundary its count names, when its
  device can take it; an attached Chaosnet peer's packet after the
  logged input, when the interface can take it. Each counts in
  `events_delivered` ([`chaosnet-peer.md`](chaosnet-peer.md) 3.1).

T0 applies the rule where the adapter does: before the boundary's
DISPATCH executes it advances time, raises what is due in the device
registers, and continues. The microcode then takes the interrupt where it
tests for one, and reads the clock register when it wants the time.

Deterministic mode needs a microload record, because its rule is stated
on the record's boundary. With the PROM disabled, the run loop makes the
lookup (3.6) before the first step of each generation, and stops
`UNIMPLEMENTED` when it returns no record (10). A deterministic machine
therefore stops at the first control-store write that leaves an
unrecorded microload; such a microload runs in interactive mode.

### 9.2 Interactive time

The host supplies monotonic time, and `vtime` follows it: when a machine
is powered on or loaded, the host notes its monotonic time, and `vtime` is
from then on its starting value (zero, or the image's) plus the host time
elapsed since. The clock register reads `vtime`. When `vtime` reaches
`next_tick` one tick is raised and `next_tick` moves to the next multiple
of 16,667 above `vtime`, so a slow host produces fewer ticks, not a burst.
Inputs are placed in device registers between slices. A slice can end at
any step.

A loaded image's clock therefore continues from the value it was saved
with, and never steps backwards, whether the image was taken in
deterministic mode at build time (the Listener checkpoint of 5.1) or by a
host in another process. The time an image spent saved does not pass for
the guest, so its time of day is behind by that time unless the guest
asks the time server again (5.1).

The CADR does not halt when Lisp is idle: the scheduler polls. Sleeping an
idle machine is therefore host policy, not a stop reason. The worker may
run fewer steps per host second when a number of slices pass with no input,
no device output and no framebuffer change. In interactive mode that is a
slower processor, which the guest cannot distinguish from a busy host. The
policy and its thresholds are provisional until a trace of the idle
Listener shows what it executes; the default is no throttling.

### 9.3 The budget

`lm_run(vm, budget)` runs until the budget is spent, with or without
compiled code (11.3). The budget is a host counter of work and is
separate from `steps`, which counts steps only. A step takes one unit. The
step that starts a disk transfer takes one more unit for each block it
moves or compares; a transfer ends at the geometry's last block at the
latest (device contract 6.10), so a slice exceeds its budget by at most
the geometry's block count. A lookup that computes
the control store's digest takes 16,384 units (3.6).

Each step is thus a bounded amount of host work, and that is the whole
mechanism. A microcode loop over guest data, such as a list walk, is a
sequence of steps the slice cuts like any other. The host stays responsive
and the loop continues in the next slice, as it would continue on the
CADR. A macroinstruction that never ends is a guest that is busy; the user
can boot it (5.2).

## 10. Run loop, concurrency and failure

The core is synchronous and single-threaded. The worker calls `lm_run` in
slices bounded by the budget and by elapsed time, and posts events and
reads the framebuffer and the overlay between slices. The core is never
re-entered while it runs. A state image is taken between slices, after any
slice.

Stops are a closed set:

| Stop | Meaning |
|---|---|
| `BUDGET` | The slice finished; resumable |
| `HALT` | The machine stopped itself: a JUMP with miscellaneous function 1 (H10). The report names the micro-PC |
| `UNIMPLEMENTED` | A step reached hardware the engine does not model: a reserved field value, the address of a device usim models and this engine does not (8.1), a diagnostic register (3.3), a value usim exits on. The report names the micro-PC, the 48-bit word and the field or address. Or deterministic time met a control store with no microload record (9.1), reported as the paragraph below says. Nothing is substituted. Not resumable: `lm_run` returns the stop again until a boot signal or a load, and `lm_save_state` refuses the machine ([machine contract](machine-contract.md) 2.3, 8.12) |
| `FAULT` | A runtime invariant failed, the host's block store failed, the overlay is full, or a partial image's absent frame or block was reached. Not resumable: `lm_run` returns the stop again, and `lm_save_state` and `lm_boot_signal` refuse the machine, whose state is not known to be whole (`docs/state-contract.md`, decision O4) |
| `BOUNDARY` | A run asked to stop at boundaries reached one: the boundary's DISPATCH is the next step and none of the boundary's work is done (7.1). Resumable, and never returned for the first step of a call. The tools that trace, compare and cut fixtures ask for it; the worker asks for it only in the short call that takes an observation sample (device contract 10.1) |

The `UNIMPLEMENTED` stop for a missing microload record names the
micro-PC and word of the step it did not run, and no field or address.
The stop record has no room for the control store's digest; the host
reads it from the machine's fetch source with `lm_cadr_fetch_digest`
(`include/lm/cadr.h`), which returns the digest the failed lookup
computed.

A guest trap is not a stop: it is microcode. There is no idle stop.

Refusals, each with no machine built or changed:

* `lm_power_on`: a PROM image whose size or SHA-256 is not the profile's
  (`sources.lock`); a disk whose geometry the
  controller's address fields cannot hold.
* `lm_load_state`: any reader rejection; a PROM image that `lm_power_on`
  would refuse or that does not hash to IDNT's digest; a partial image
  whose control store or dispatch memory the caller did not supply or
  supplied with other contents; an image for another disk or overlay
  generation.
* `lm_boot_signal`: a machine stopped `FAULT`, whose state is not known
  to be whole. The host powers on or loads an image instead. After any
  other stop the signal is accepted and the machine runs again.
* `lm_post_event`: an event for a device that is not attached.
* `lm compare`: a trace whose header names another record version; an
  event log that does not belong to the image.

A shipped module that is missing, fails its digest, carries another code
ABI version or does not match the control store is never entered, and the
machine runs T0.

## 11. Faster tiers

### 11.1 The rule

Every tier is `lm_step` specialised on fetched words. Two properties make
that safe, and both hold without a list of cases.

**It never runs stale words.** A tier records the fetch source's
generation when it is built or bound, and is entered only while the
generation is the same (3.6). Inside compiled code, every operation call
returns one status, continue, exit or fault, and the emitter tests it
after every call. An operation returns exit when the generation has changed, a stop is
pending, or the next instruction must be interpreted. An exit takes effect
at the end of the current instruction: the code first completes that
instruction's remaining effects and its sequencing, so it leaves with the
state a whole step produces. A bus `FAULT` is the third status and does not
wait: it ends the step where it occurs, as it ends `lm_step`'s, and
compiled code returns there ([T1's design](design-ucode-compiler.md)
5.3). Compiled code changes the fetch source only
through operations, so a block cannot run past a control-store write or a
PROM-disable change it made itself.

**It produces T0's state.** At every point where control can leave it, the
whole machine state equals what T0 would hold. Equivalence is equality
with nothing excluded, so no list of dead registers has to be argued.

`--tier=0` runs T0 with nothing installed and is supported at every stage;
the page's `tier=0` query parameter makes the worker offer no module.
Single-stepping, micro tracing and comparison at an exact step run T0.

### 11.2 The decode cache

T0 decodes each word as it executes it, and there is no decode cache. A
cache earns its place only by gaining at least 1.3 times over decoding at
each step on both native and Wasm; below that its entries, their
invalidation and their tests cost more than they buy.

A straightforward cache, memoising the one decoder per address with the
fetch source's generation and bypassed by OA-modified words, gains 1.22
times natively and 1.26 times in Wasm under Node on the deterministic
boot to boundary 50,000,000: medians of three interleaved rounds, 15.99
to 19.54 and 14.17 to 17.88 M steps/s with the cache's patch applied, no
round above 1.28 (`webcadr-results/2026-12-05-s6.2-decode-cache/README.md`,
results commit `3a05c79`, which includes the measured patch and names
the variants not tried). Executors specialised by decoded shape (3.8)
would build on such a cache and are not generated. A change to T0 that
makes decoding a larger share of a step is a reason to measure again.

### 11.3 T1: the microload compiled to Wasm

T1 is the release microload's control store compiled to one Wasm module,
built with the page and shipped as an asset (decision O4). The browser
contains no microcode compiler: the emitter is not in the core (3.8), and
the runtime only decides whether to enter the shipped module.
[T1's design document](design-ucode-compiler.md) gives the construction;
this section states what the engine requires of it.

* **Build.** `lm dev compile` boots T0 from the release disk and the PROM
  and emits the control store as it stands at the PROM's exit, or at the
  Listener if the microcode writes it after the load (H14). The module
  carries its key (the control store's digest (3.6) and the code ABI
  version) in a custom section the host reads before it instantiates the
  module. The page's build uses only the boot form of `lm dev compile`, so
  the asset's provenance is the release disk's; tests may build from the
  committed control-store fixture. Two builds give the same bytes, and a
  module over the size bound fails the build. Tests build it the same
  way and run it under Node.
* **Distribution.** The module is a translation of the AGPL microload. It
  is never committed. The page ships it as a separate asset, verified
  against a pinned digest, with the AGPL notice and the corresponding
  source: the release's source archive and the emitter at the commit that
  built it.
* **Installation.** The host instantiates the verified module and offers
  it to the core between slices. A module whose ABI version is not the
  core's is refused before instantiation, which writes the core's table.
  The core enters the module only while the lookup's answer (3.6) holds:
  the digest was computed at the current generation and equals the
  module's key. After any change to the fetch source, compiled code runs
  again only once a lookup has computed the new digest and it is the
  module's. Otherwise, and while the PROM is enabled, T0 runs. Nothing
  is compiled or awaited at run time. Whether each engine instantiates
  the module within the worker's start-up allowance (1 s, provisional;
  T1's design, P3) is H16: the spike's modules of this shape instantiate
  in tens of milliseconds in V8, SpiderMonkey and JavaScriptCore
  (provisional).
* **Shape.** Straight-line runs of instructions become code that makes
  each instruction's state changes in order. The pure data path
  (scratchpad reads and writes, ALU, byte, jump conditions) is inline;
  anything with an effect outside the registers is a call to the
  operation T0 uses, reached through a vector of table indices the core
  holds. T1's design cuts the control store into blocks, one function
  each, entered at any of their addresses; the H16 spike favours
  functions per block, which all three engines optimise, over functions
  per instruction, which run 3 to 7 times slower and which
  SpiderMonkey's default tiering does not optimise (provisional).
* **Sequencing.** Compiled code keeps the model of 3.2. Where an
  instruction's successor is static the emitter stores `upc` and `unpc`
  as constants; a return, a dispatch and any other transfer go back to
  the dispatcher, after at most the one step that follows the transfer,
  with the sequencing and pending fields current.
* **Dispatch memory** is read at run time for every DISPATCH.
* **Program modification.** An instruction that leaves the OA
  register nonzero returns to the dispatcher, and T0 executes the modified instruction. A
  specialised form for a frequent case is added only on measurement (H14),
  with a guard that the modification touches only fields the form reads
  from the register at run time, and T0 as its miss path.
* **Budget.** Units are charged per block by the run loop, which enters
  a block only when the units left cover the most steps a block can
  retire and steps with T0 otherwise; a block has no backward transfer.
  A run therefore takes exactly the steps T0 would for the same budget.
  Deterministic events are delivered at macroinstruction boundaries, and a block ends before every DISPATCH, so
  the run loop does a boundary's work before compiled code executes its
  DISPATCH.
* **Linking.** The module imports the core's memory and function table
  only and is installed over stub slots between slices. The emitter emits
  no store unless its address is a field of the machine structure at a
  fixed offset or a constant or masked index into an internal memory,
  never the fetch source, or an operation call makes it.

### 11.4 T2: macroinstruction paths

Even compiled, the microcode decodes each macroinstruction again: it
dispatches on the opcode, extracts fields with the instruction-stream
rotator and tests the same conditions. T2 removes that work for frequent,
simple macroinstructions and runs the microcode for everything else.

Three rules make it safe whatever its construction:

1. **Exact state.** A path leaves the machine in exactly the state the
   microcode leaves, scratch registers, VMA, MD, the page-fault flag and the
   SPC stack included.
2. **Guards before effects, or exits at the exact step.** Either every
   guard is tested before any state changes and a failure runs the
   microcode for that instruction, or a failed guard leaves to T0 at the
   step where the paths part, with the state the microcode has there.
3. **Nothing is folded unguarded.** A path folds fetched words, which the
   generation covers, and the macroinstruction halfword with its position
   in the word, which is the path's key and is compared at entry. Every
   other memory the path depends on, a dispatch-memory word or an A- or
   M-memory word, is read at run time, and where the path needs it to
   have a particular value that is a guard.

The construction (decision O5, confirmed once T1 is measured) is
specialisation of the microcode itself. For a macroinstruction halfword,
T2 follows the path T0 takes through the microcode from one boundary
DISPATCH to the next,
folding the instruction's fields as constants, and emits that path with
T1's emitter. Each conditional transfer and dispatch on the path becomes a
guard whose failure exits to T0 at that step. Rule 1 holds because the
path is the microcode's own operations, and rule 2 because an exit is at a
step. No second description of a macroinstruction is written by hand. A
page fault, a PDL-buffer refill, a pending interrupt, a trap or an unusual
data type is a guard that fails.

The alternative is hand-written C fast paths, each specified from the
observed microcode path with its guards. It can be faster per instruction
and carries rule 1 as an obligation on every path, tested differentially.

T2 has its own design document, which sets its limits, and is not started
before H15 and T1's measurement. Emitted paths are built and shipped as
T1's module is (O4), under the same key, so they are in force only when
the lookup (3.6) returns them. A path is keyed by a halfword and not by
the function that holds it, so a set chosen at build time from H15's
histogram also serves code compiled during the session.

### 11.5 Targets and measurement

Every figure is a provisional target, not a measurement of this engine.
Wasm under Node's V8 decides whether T1 lands, because it is the
reproducible measurement; the browsers are reported, and no per-engine
switch is built before a measurement asks for one.

| Tier | Target in Wasm under V8 | In macroinstructions at 36.9 steps each | Basis | If missed |
|---|---|---|---|---|
| T0 | none | | It is the specification | Reported |
| T1 | 150 M steps/s | about 4 M/s | An estimate: fetch, decode and transfer of each step removed | T1 lands at 2 times T0 on two of the three workloads below; below that it stays off and the result is reported |
| T2 | 10 M macroinstructions/s on macrocode-bound workloads | | An estimate | T2 lands at 2 times T1 on two workloads; below that it is not extended |

For scale, a CADR runs at most 5.56 M steps/s (its nominal 180 ns
microcycle, ignoring the ILONG bit and memory waits; section 1.2), about
0.15 M macroinstructions/s on the boot workload.

Workloads, each a recorded event log over the release disk: the
deterministic boot to boundary 200,000,000 (7,376,377,010 steps in the
oracle); a compile with the original compiler, typed at the Listener
checkpoint (four short functions defined and compiled 100 times over,
400 compiles); a session with the collector on, typed there too
(`(gc-on)`, then allocation with a forced flip after each of eight
rounds). Runs are interleaved and medians reported, native
and Wasm, with usim beside each tier: steps and macroinstructions per
second, time to the Listener, memory, and for T1 and T2 the build time,
module size and time to instantiate. Reports go to the results
repository and are cited by path and commit. A profile of micro-PCs by
phase (H13) comes first, because a boot that mostly waits on virtual time
is shortened by a checkpoint, not by a faster tier.

The boot window (about 7.4 G steps) takes about 205 s in a browser at
usim's 36 M steps/s, and about 580 s at T0's 12.7 M (the S6.1 baseline
below). With no decode cache, T0 has no speed target of its own, and T1's
bar is twice T0 as it stands.

The T0 baseline (S6.1, `make measure-boot`, `webcadr-results/2026-12-05-s6.1-boot-baseline/README.md`, results commit `e303ce3`) on
the host of 1.2, every run stopping at the same step count and digest:
usim 31.6 M steps/s, T0 native 14.4 and T0 in Wasm under Node 12.7
(medians of three interleaved runs, 0.86, 0.39 and 0.34 M
macroinstructions/s). These are provisional: 8 of the 9 runs shared the
host with other work, so they understate each engine's speed; a rerun on
a quiet host replaces them.

T1 against T0 on the boot workload (S6.7, `webcadr-results/2026-12-05-s6.7a-t1-boot/README.md`, results commit `a7fc095`), both in Wasm under
Node on one core, four rounds in balanced order on a shared host,
every run stopping at the same step count and digest: T0 11.7 M
steps/s, T1 24.0 (0.32 and 0.65 M macroinstructions/s), so T1 is 2.05
times T0, 2.02 in the worst round. T1 retires 94.4% of the steps in
blocks; the boot executes none of the addresses the module declines,
so the rest are steps taken while the machine is not quiet.

T0 and T1 on the compile and collector workloads (S6.1b,
`webcadr-results/2026-12-05-s6.1b-workloads/README.md`, results commit
`edeec8a`), each resumed from the Listener checkpoint with `tools/wasm-boot.mjs
--load-state`, in Wasm under Node on one core, four rounds in balanced
order on a shared host, every run of a workload stopping at the same
step count and digest: compile T0 12.7 M steps/s, T1 24.0, so T1 is
1.89 times T0; collector T0 13.0, T1 30.1, so 2.31 times. T1 retires
94.1% and 96.5% of their steps in blocks. With the boot, T1 is at
least twice T0 on two of the three workloads.

## 12. Tests

Each passing case is paired with a seeded failure: a build or input in
which one named thing is wrong, under which the same test must fail. A
seed proves the code under test ran and that the comparison can see the
difference. `make check-seeded` runs every seed and fails if a test passes
under its seed.

| Area | Passing case | Seeded failure it must catch |
|---|---|---|
| ALU, byte, Q | Every function, carry-in, output-bus control and byte mask against the generated tables and the H2 to H4 vectors | One table entry wrong: a carry-in ignored for ADD, a mask index off by one, the Q shift direction swapped |
| Sequencing | H5 microprograms: SPC contents and the order of executed addresses for each transfer type, with and without N and POPJ; a JUMP that writes the word after itself: the old word executes in the next step, with or without N, and no transfer, forced return or inhibited step follows | N ignored; POPJ ignored; the call's return address off by one; OA not cleared after one instruction; the write made at the start of the completing step, so the new word executes there; the inhibited step after the write executed |
| Memory and map | H6 and H7 microprograms: mapped read and write, both faults, map write and read-back, LC stepping across a word | The level-2 index built without the level-1 entry; a faulted write performed; need-fetch never set |
| Delayed effects | H17 and H18 microprograms: the advance at the end of the step after a main-loop return, with and without a fetch; a read's word reaching MD two steps after the start; a read that follows a PDL-buffer, SPC or map write | The advance made in the return's own step; the forced bit 1 omitted; MD delivered at the next step; the write mark not kept, so the H18 count misses the read |
| Images complete at every step | A run cut after every step, with a save and a load between, ends in the state of the uncut run, on the vectors and the fixtures | One pending field left out of the writer |
| Fetch source | A word fetched while the PROM is enabled, then executed from the control store after PROM-disable; a word written and then executed; the same across a state load and a reset; a bus reset leaves the mode register and the generation as they were; the step after a write that disables the PROM decodes PROM location 6, and after the change completes location 6 executes the control store's word | The generation increment removed from each mutator in turn; the increment moved from the completion of a PROM-disable change to the write; a bus reset that clears PROM-disable |
| Microload record | At the PROM's exit the lookup returns the `MCR1` record, whose key is the digest of the committed `MCR1` contents; after one word is written with the PROM disabled it returns nothing, and the boundary address and registers are not in force; it returns nothing while the PROM is enabled; a microprogram that rewrites every control-store word and meets no lookup point is charged no digest units | The digest kept across a generation change, so the lookup still returns the record; a lookup that succeeds with the PROM enabled; the digest computed before every step after a write, so the rewriting microprogram is charged for it |
| Experiment vectors ran | Each microprogram reaches its end address after the recorded number of steps | A vector with one result word changed; a program cut short, whose run must fail on the step count |
| Census | Every control-store word of the PROM and `MCR1` has a handler | A microload with one word changed to a reserved functional source is reported at that address |
| State image | Round trip of oracle exports; every reader rule has a rejected sample; a load given a PROM other than IDNT's is refused; libFuzzer over the reader | One rule's check removed at a time, the PROM check included: the test that expects that rule's sample to be rejected must fail |
| Devices | Each register's read and write; the disk transfer's bounds; each interrupt reaching JUMP condition 5; bus reset | A register at the wrong address; a CCW bound removed (the test's out-of-range CCW must stop); an interrupt not latched |
| Boundary stop | A run asked to stop at boundaries returns `BOUNDARY` before each boundary's work, and the call that resumes executes the DISPATCH: from power-on the Nth such stop has `icount` N - 1. An inhibited step, a word fetched from the PROM, a dispatch-memory write and a DISPATCH through another address are not boundaries; a word that OA modification turns into the boundary's DISPATCH is one | The stop taken at the first step of a call, so the run never advances; the budget tested before the boundary, so a boundary is passed unreported; the word tested before OA modification; the deliveries made before the stop, so the image differs from the export |
| Fixtures | Each window runs from entry to exit; the whole exit image and every boundary record are equal | An exit image with one register, one map entry and one memory word changed, each caught; a run that executes no steps fails on the boundary count |
| Boot | From power-on: the image at boundary 1 equals the oracle's; digests agree to the Listener; full images agree at checkpoints; a boot signal on a running machine reaches the Listener again; one on a machine stopped `FAULT` is refused | A seeded wrong step is located to its step by `lm compare` and the micro record; the `FAULT` refusal removed |
| T1 | T0 and T1 state equal at every boundary on the boot, the fixtures and generated microprograms; the test fails unless the steps under test were retired in compiled code; a block that writes the control store ahead of itself, and one that changes PROM-disable, complete that instruction and exit before the changed word; a dispatch-memory write followed by a dispatch; an OA-modified successor; a run given a step count stops at that count. A module offered to a machine whose control store differs in one word, or with another ABI version, retires no step. Two builds give identical bytes | Emitter faults, one per construct: a wrong ALU function, a register not written back before an exit, the status test omitted after one operation call, an exit taken before the instruction's sequencing is complete. A module entered at another generation; the key comparison removed, so the mismatched module retires steps |
| T2 | For every path, a state that passes its guards and one that fails each guard, both equal to T0's state at the next boundary; a dispatch-memory word changed under an installed path; the path counter proves the path ran | A path with one register write removed; a guard removed |
| Hostile input | T0 from random control-store contents and state for a bounded number of steps under ASan and UBSan; the emitter over random contents emits a module that `wasm-tools validate` accepts, or refuses | A bus bound removed: the fuzz corpus's out-of-range address must be reported by the sanitizer |

System tests (the error handler, forced collection, `DISK-SAVE` and
reboot, the window system) exercise microcode, not runtime code. They are
run in lockstep where the session is deterministic.

## 13. Risks

| Risk | Response |
|---|---|
| A hardware detail no document gives makes the PROM or microcode diverge | usim's source is a citable fact source; microprogram experiments confirm; the boot in lockstep with whole-state comparison finds the first wrong step; the loader of 5.3 covers a PROM-only dependency |
| Facts taken from usim copy its errors, and lockstep cannot see them | Each such fact is marked oracle-only and listed. The selected machine is usim running the real microcode; a workload that fails in both is a reference defect, recorded as one |
| The model misses an effect the CADR delays | The pending group lists every one the memo or usim shows; H17 and H18 test them; lockstep finds a missing one as a divergence |
| The clean-room hand-off slows every divergence | Locating is mechanical; the specification role's output is small and testable (4.4) |
| T0 in Wasm is slower than usim | Reported; a checkpoint start hides boot time; T1 is the response |
| T1 gains too little, or an engine cannot instantiate or optimise its module | H16 before the emitter is written; the landing rule; the product runs on T0 |
| A compiled microload is a derived work of AGPL code | Decision O4: it is never committed and ships as a separate asset with the AGPL notice and corresponding source |
| Tests and the fast start need AGPL data | Decisions O2 and O8: committed fixtures with provenance, and a checkpoint shipped as the disk is |
| A divergence is harder to read than an unimplemented operation | The micro record with the macroinstruction disassembly beside it; the specification role reads it against the microcode (4.4) |
| The reference's device behaviour differs from the CADR's (`TODO.md`) | A deviation the fork adopts; until then deterministic mode follows the reference and the discrepancy is recorded |
| An idle machine uses a full core | The host policy of 9.2, measured in the browser |
| Only V8 is measured | The measurement runs SpiderMonkey and JavaScriptCore; plan on 1.1 to 1.5 times native until then |

## 14. Decisions

The owner has decided each of these. O2, O4, O8 and O9 change the wording
of rules only the owner edits; appendix A.3 proposes the edits.

| | Decision | Reason |
|---|---|---|
| O1 | The macroinstruction interpreter and its tests are deleted at the start of the processor stage, before any engine code is written, under a git tag naming their last commit. The tree has one image codec and one memory layer throughout. Its eight contracts stay in `docs/microcode-notes/` as notes that specify no code | Agreement between two of our own engines proves nothing about the CADR, and code that is not built stops being true. The contracts are the only prose account of microcode 323 at macroinstruction level |
| O2 | The PROM and the `MCR1` control-store and dispatch-memory contents (about 137 KB) are committed under `tests/fixtures` as AGPL data with recorded provenance | Without them no fixture or boot test runs from a clean checkout |
| O3 | Deterministic time advances on macroinstruction boundaries. The choice is looked at again after G3 | It is the reference's rule, so the oracle needs no change and traces, event logs and fixture windows stay indexed by boundary |
| O4 | The compiled microload ships as a separate digest-verified asset with the AGPL notice and corresponding source. The build makes it reproducibly; it is never committed. The browser has no microcode compiler and runs T0 under any other control store | No compiler, compile limits or asynchronous installation at run time; the licence is met as the disk's is |
| O5 | T2 paths are specialised from the microcode itself, to be confirmed once T1 is measured. A distributed T2 artefact follows O4 | No second semantics, and exact state by construction |
| O6 | `design.md`'s success criterion 2 names no mechanism, and criterion 5 is about hardware features; A.3 gives the wording | A new function runs on whatever tier is installed; and the engine executes microinstructions, so a criterion that forbids them cannot stand |
| O7 | The PROM runs. The loader of 5.3 exists only as H9a's default | It costs the mode register, takes microload parsing out of the boot path, and tests the processor on every boot |
| O8 | The page ships a Listener checkpoint as a separate asset with the AGPL notice and corresponding source, as it ships the disk | Everything in it derives from the disk and the PROM. Without it every start is a cold boot, about 205 s at T0's target. Its time of day is behind by its age unless the guest asks the time server again (5.1, 9.2) |
| O9 | The implementation role may see microcode words a run executed, as data: the raw 48-bit word, its `cadr.dl` decode, the differing state values, the step and address. It never reads the microcode's source, listings or symbol files, and a divergence report carries no symbolic names; it uses the names the profile tables record as cited facts. Diagnosis stays with the specification role | Locating a divergence needs no knowledge of what the microcode does; naming its cause does |

## 15. Rejected alternatives

| Alternative | Why not |
|---|---|
| A C runtime that replaces the microcode | It must reproduce every surface Lisp observes from a written contract: some 500 operations with their traps and restarts, a pager and allocator whose table words must match the CADR's, restart tokens for the error handler. Appendix A.1 gives the size this reached |
| Shipping usim built for Wasm | It is the oracle: an engine cannot be checked against itself. It was not written for untrusted input, and only part of its tree has a usable licence |
| A macroinstruction runtime with a microinstruction emulator as its fallback | Control would pass between two machines whose states differ in kind. Converting at every hand-off needs a classification of every register as visible, hidden, derived or dead, argued one by one |
| Direct boot to the first macroinstruction, building the microarchitectural state | It must derive the map, the PDL buffer and the SPC stack as well as memory, and saves only the steps before the first macroinstruction |
| A cycle-accurate model | Nothing the guest observes depends on cycle time under virtual time; it would cost speed and a second evidence burden |
| T2 with a defined set of dead registers left unreproduced | The set is an open-ended list argued register by register |
| A microcode compiler in the browser | It puts the emitter and its limits in the deployed runtime and makes installation asynchronous: a module that finishes compiling must still be tied to the control store it was compiled from. A module built with the page needs one synchronous comparison (decision O4) |
| A second emitter producing native code | Two emitters to keep equivalent. Native is the development host; Node runs the Wasm tiers for tests |

## 16. References

1. Knight, Moon, Holloway, Steele, *CADR*, AI Memo 528:
   [DSpace 1721.1/5718](https://dspace.mit.edu/handle/1721.1/5718). The
   release carries it as `sys/doc/cadr.text`; that copy has a run of NUL
   bytes inside the paragraph on reading the OPC registers.
2. The tumbleweed edition of the
   [CADR manual](https://tumbleweed.nu/r/lm-3/uv/cadr.html).
3. [CADR schematics](https://tumbleweed.nu/lm-3/schematics.html).
4. Release `sys/doc`: `iob.text`, `disk.text`, `paging.text`, `nboot.text`,
   `mcrdoc.text`.
5. `/Volumes/Optaine/lispm/exp/ucspeed/REPORT.md` and
   `/Volumes/Optaine/lispm/exp/ehsurface/REPORT.md`: the two studies of
   section 1.2. They are on scratch storage; the speed report is cited by
   path and commit once it is in the results repository.
6. `profiles/100/evidence/E3.md`, `E5.md`, `E6.md`, `E11.md`: the
   boundary, disk synchrony, the boot sequence and the disk's partitions.

## Appendix A. Proposed edits to the tree, the documents and the plan

This appendix is not part of the design. It records what the design asks
of everything else, for the change that rewrites `design.md` in place and
for `plan.md` and `TODO.md`, where its content moves. None of these edits
is made by this document. Its `design.md` section numbers are those of
`design.md` at 52fa4de.

### A.1 What the design removes

The tree holds a macroinstruction runtime, built to plan stage S3; A.2
names its files. The design removes from it:

* **Eight contracts**, 14,764 lines: instruction, numbers, callee,
  nonlocal exit, stack group, allocator, pager, boot. The catalog's 493
  operation rows stand at 237 implemented, 42 specified and 214
  unverified.
* **The state contract's classification** of every register as
  Lisp-visible, hidden, derived or not modelled, its eight comparison
  exclusions (X1 to X8) and eight open decisions (D1 to D8); the loader
  words; `localp_known`; device parts that can be unknown.
* **The `xlate` cache** and its invalidation invariant; typed accesses
  and the transport of old-space and forwarded words in the funnel.
* **The handler rules** of design 7: no guest pointer in a C local across
  an allocation, no recursion on guest data, a state every trap can
  describe; one clock-read count for each microcode operation.
* **The work budget** of instruction contract 3.2: units of work and
  their opening and closing, the work count and limit L, the service
  count and limit S, `lm_mem_charge` and `lm_mem_charge_service`, the
  rule that every guest-sized loop charges, the terminal stop at a limit,
  and rows listed in `docs/compatibility.md` as limits of the runtime.
* **Direct boot**: `lm_boot`, the boot contract, the seven page-ins.
* **Continuation tokens** (design 5.4) and the provisional record shapes
  of design 5.3.
* **The FEF compiler** of design 9 and its tables.
* Evidence items E4 and E6 to E10 as obligations of the runtime.

### A.2 Code

Kept:

* `src/image/disk.c` (the disk label reader), `src/image/band.c` and
  `src/isa` as tool code (`lm label`, `lm band`, `census`, `disasm`, the
  divergence report);
* `src/image/disk_overlay.c`, the attached disk's whole-block reads and
  writes and its copy-on-write overlay;
* `src/core`: `sha256.c`, `word.c`, `objects.c`, `events.c`, `version.c`;
* `tools/lm`'s commands and the lockstep loop; the Ruby tools and
  extractors; the fuzz and seed harnesses.

Written for the engine:

* the processor, the physical store and the bus access, and the device
  models (disk controller, TV, I/O board, Chaosnet, bus interface) in
  `src/cadr`;
* the version 3 state image in `src/image/state_core.c` and
  `state_image.c`;
* the Chaosnet peer in `src/peer`;
* `src/host/wasm.c`'s exports; `lm boot`, `lm state`; the fixtures;
* the emitter in `src/aot`, linked into `lm` only;
* `tools/uasm`; under `tests/fixtures`, the PROM and the `MCR1`
  control-store and dispatch-memory contents with their AGPL notice (O2).

The macroinstruction interpreter and its memory layer are not part of the
tree (decision O1; the git tag `macro-interpreter` names their last
commit).

### A.3 Documents and rules

**`design.md`** is rewritten in place to this design; until then a marker
at its head says this document governs wherever the two conflict. The
rewrite:

* Sections 1 and 2: the execution model and the non-goal on custom
  microcode. Of the success criteria (decision O6), criterion 2 reads "A
  user edits a Zetalisp file in Zmacs, compiles it with the original
  compiler, loads and calls it, at interactive speed, entirely in the
  browser with no server", and criterion 5 reads "An unknown or
  unimplemented hardware feature stops with a precise report".
* Sections 3 to 9: the `cadr` table and this document's register, then
  this document's sections 3, 6, 8 and 11.
* Sections 10 and 11: power-on and version 3; the time rule without a
  clock-read count, no work budget, the device table of 8.2.
* Section 13.3: "on the order of a million macroinstructions per second"
  for the CADR is not supported; the bound is about 0.15 M/s.
* Section 15: the roles of 4.1 and 4.4, the committed fixtures and the
  page's assets, as the rule edits below word them.
* Sections 16 and 17: this document's risks and rejected alternatives.

**Rule edits proposed to the owner.** Agents do not edit `CLAUDE.md`.
Each item is a proposal; `design.md` 15 follows the same wording.

* **O2.** Licensing, "Historical images and disks are data, not source.
  Never commit them.":
  * add the exception that the boot PROM and the `MCR1` control-store and
    dispatch-memory contents are committed under `tests/fixtures` as AGPL
    data, with the AGPL notice and their `sources.lock` digests;
  * `design.md` 15, "Bands, disks and sources are data and are not
    committed", gains the same exception.
* **O4.** Design, T1 "has one emitter, used both at run time and to build
  the precompiled cache":
  * the emitter runs at build time only and is not in the deployed
    runtime;
  * its output is a build product, never committed, shipped under the
    asset rule below.
* **O4, O8.** Licensing, the page ships the release disk as a separate,
  digest-verified asset and "no other image is bundled without review":
  * name the assets: the release disk, the boot PROM, the compiled
    microload, the Listener checkpoint and the release pack the file
    peer fetches on demand (`chaosnet-peer.md` 6.5), each separate and
    digest-verified, with the AGPL notice and corresponding source;
  * nothing else is bundled without review.
* **O9.** Licensing, the implementation role "does not read the release
  sources, microcode or oracle code":
  * it does not read the release sources, oracle code, or the microcode's
    source, listings or symbol files;
  * it uses the addresses and names the profile's `ucode` table records as
    cited facts;
  * it may see microcode words a run executed, as data: the raw 48-bit
    word, its `cadr.dl` decode, the differing state values, the step and
    address;
  * diagnosis stays with the specification role.
* **4.1.** Licensing, the specification role "reads the release sources":
  it may also take facts from usim's source, with the exclusions of 4.1.
* **The design.** The opening paragraph, "One semantic implementation" and
  the handler test rule describe a runtime that replaces the microcode:
  the owner rewrites them to this design.

Other documents:

| Document | Change |
|---|---|
| `plan.md` | Stages S2 to S6 and the gates become A.4; its document list follows this table |
| `docs/machine-contract.md` | Written first: the step, each instruction class, memory cycles, the instruction stream, the fetch source, reset, with the facts of `cadr.dl` |
| `docs/state-contract.md` | Becomes the list of 3.1's elements with widths and the version 3 CPU record; the classification, X1 to X8 and D1 to D8 go |
| `docs/device-contract.md` | Register level throughout, with the device record's layout and each device's reset; `%DISK-OP` (2.5), key delivery (3.2), the tick handler (4), `%BEEP` (5.3), mouse tracking (7.2), the unknown-part rule (8) and the Chaosnet interrupt service (13.4, 13.5) go |
| `docs/lockstep.md`, `docs/fixtures.md`, `docs/reference.md` | Loading by section 6; the record of 7.1; the micro record; version 3 exports; the fork changes of 7.5; the roles of 4.4 |
| The eight contracts of A.1 | With the code they describe they move to `docs/microcode-notes/`, each headed by one line saying it specifies no code (O1) |
| `docs/compatibility.md` | Oracle-only facts; tested workloads; the lockstep limit of 5.2; the warm-boot facts of H20; T0 only under a control store other than the release's |
| `docs/build.md` | `check-seeded`; which tests need the microload; the module build and its reproducibility check |
| `TODO.md` | Items under the removed contracts and code are deleted with the code (O1) |

### A.4 Stages and gates

S0, S1 and S7 keep their packages. The first milestone is G2: System 100
boots to the Listener in the native build. G2w is the same in Wasm.

| Gate | Observable result |
|---|---|
| G1 | T0 reproduces every experiment vector and runs every regenerated fixture window to an equal exit image; the census finds no unhandled form |
| G2 | Native: the boot of `LOD2` from power-on reaches the Listener and runs a scripted session in lockstep, with whole images equal at checkpoints; ASan and UBSan once on the integrated tree |
| G2w | The Wasm core under Node runs the G2 replay with equal digests and equal final image |
| G3 | Native workstation: window system, Zmacs, compiler, error handler, forced collection, local files, `DISK-SAVE` and reboot |
| G4 | The same in a browser with a persistent disk |
| G5 | Measured tiers: each lands or stays off by 11.5's rule; all G3 behaviour holds with every landed tier on |
| G6 | Unchanged |

**S0, added: evidence for the hardware**

| ID | Package | Done when |
|---|---|---|
| S0.12 | `profiles/100/strata/cadr.dl` and its rules and tests: fields, sources, destinations, ALU table, conditions, map, bus map, microload format, each fact cited | Reviewed; unverified entries name their experiment |
| S0.13 | Microload census over the PROM and `MCR1` (H12) | A sorted, diffable report of forms by count |
| S0.14 | Fork: the four changes of 7.5; the S0.7 images exported again | Two runs give identical output; `tools/state-image` validates version 3 |
| S0.15 | `tools/uasm`, the scratch-disk builder and experiments H2 to H8, H17 | One evidence note and one vector set for each experiment |
| S0.16 | H1, H9, H13, H20: counts, PROM and reset facts, boot profile, the boot character; the `MCR1` microload record in the `ucode` table (3.6) | Evidence notes; the register updated in place |

**S2: the processor**

| ID | Package | Done when |
|---|---|---|
| S2.0 | Decision O1: the macro interpreter is tagged and deleted, and its contracts move to `docs/microcode-notes/` | `make check` passes without them |
| S2.1 | `docs/machine-contract.md` | Reviewed against S0.12 to S0.16 |
| S2.2 | `docs/device-contract.md` at register level, with the device record's layout | Reviewed; every register cites its source |
| S2.3 | Machine structure; state image version 3 reader and writer; fuzz target | Round-trips the oracle's exports; malformed images rejected; the cut-at-every-step test passes on an empty program |
| S2.4 | Decode; ALU, BYTE, Q | H2 to H4 vectors pass; seeds caught |
| S2.5 | Sequencing and the fetch source: JUMP, DISPATCH, SPC, POPJ, OA, control-store and dispatch-memory writes, the mode register, reset, the control-store digest and the lookup of the microload record | H5 vectors and the fetch-source and microload-record tests pass |
| S2.6 | Store and bus access; map; memory cycles; PDL buffer; instruction stream; interrupt control | H6 to H8 and H17 vectors pass; the H18 count is in place |
| S2.7 | Run loop, stops, boundary record; `lm run`, `lm dev trace`, `lm compare`, `lm dev trace --micro` on version 3; the fuzz target that runs T0 from arbitrary control store and state | A seeded wrong step is located to its step; the fuzz target runs its iteration budget clean |
| S2.8 | Fixtures regenerated for the committed windows; runner | Every window passes; seeds caught |

**Gate G1.**

**S3: boot to the Listener**

| ID | Package | Done when |
|---|---|---|
| S3.1 | Bus interface, interrupts and bus reset | Register tests |
| S3.2 | Disk controller registers over the transfer | Register tests; the PROM reads the label |
| S3.3 | IOB (keyboard, mouse, clock, beeper), TV, Chaosnet registers | Register tests |
| S3.4 | `lm_power_on`, the PROM image reader, `lm_boot_signal`, `lm boot` | The PROM loads `MCR1` and enters it; state equals the oracle's there |
| S3.5 | *(repeat)* One divergence of the lockstep from power-on, by 4.4: located, diagnosed by the specification role, fixed from its fact and vector | The vector fails before the fix and passes after, and the first divergence is at a later step. The package repeats until G2 |
| S3.6 | Keyboard replay and the framebuffer dump | A typed form's result appears in the dumped screen |
| S3.7 | Wasm exports and the Node host running the G2 replay | Digests and final image equal the native run |

**Gates G2 and G2w.**

**S4: whole system.** No engine package is expected; each is a session
verified in lockstep where deterministic, and each is where H18 and H19
collect their counts.

| ID | Package | Done when |
|---|---|---|
| S4.1 | Error handler: type, unbound-variable and argument errors, inspect and proceed | Session matches the reference |
| S4.2 | Window-system screens; mouse; interactive time | Frame dumps match; scripted pointer session |
| S4.3 | Collector on: forced flips during a workload | Images match at checkpoints |
| S4.4 | Chaosnet peer: time and read-only file service | The boot takes the date; `LOCAL-FILE` loads |
| S4.5 | Local files: Zmacs edit, save, compile, load | Scripted session passes |
| S4.6 | `DISK-SAVE`; a boot signal on the running machine | The saved band boots here and in usim; the signalled boot reaches the Listener |
| S4.7 | Fuzz and sanitizer pass; limits | Each fuzz target completes its fixed iteration budget with no crash or sanitizer report; the full suite passes under ASan and UBSan; every limit of 8.3 has a test that reaches it, and `docs/build.md` lists them |

**Gate G3.**

**S5: browser.** Plan S5.2 to S5.8, with the PROM and Listener-checkpoint
assets in S5.6 (O8), the idle policy in S5.2 and version 3 checkpoints in
S5.7. **Gate G4.**

**S6: speed**

| ID | Package | Done when |
|---|---|---|
| S6.1 | Measurement harness and the T0 baseline beside usim; H13's profile | Report in the results repository |
| S6.2 | Decode cache, measured against 11.2's bar | Lands or is dropped by 11.2's rule; the report in the results repository |
| S6.3 | H14 and H16; `docs/design-ucode-compiler.md` | Reviewed; referenced from `design.md` |
| S6.4 | Emitter in `lm dev compile`; the module build and its size bound | `MCR1` emits within the bound; two builds give identical bytes |
| S6.5 | Dispatcher, the key check, operation statuses | The fetch-source and microload-record tests pass with T1 on |
| S6.6 | T0/T1 equivalence harness with seeds | Passes; every seed caught |
| S6.7 | Measurement; if T1 lands, its module as a page asset with notice and source (O4) | Report; T1 lands or stays off |
| S6.8 | H15; T2's design document | Reviewed, or T2 closed with the histogram as the reason |
| S6.9 | *(repeat, measured)* T2 paths | Gain recorded for each |

**Gate G5.**
