# Instruction contract: operand fetch, destination delivery, data operations and branches

This contract fixes, for every macroinstruction that carries a source
address or a destination, what the operand fetch reads and changes, what
delivery to each destination changes, and the order of the phases
(design.md section 6); for the data movement, list and predicate
operations, what they do between fetch and delivery (section 12); and
for the branches, which carry neither, what they test and where they go
(section 11). It is written for the implementer of the T0 interpreter,
who works from it and the profile tables alone; every statement cites
the System 100 microcode or compiler it comes from.

Citations name files of the System 100 release by path and line:
`uc-macrocode` is `sys/ucadr/uc-macrocode.lisp`, `uc-parameters`
`sys/ucadr/uc-parameters.lisp`, `uc-call-return`
`sys/ucadr/uc-call-return.lisp`, `disass` `sys/sys2/disass.lisp`,
`defmic` `sys/cold/defmic.lisp`. Microcode labels are given with them
so the reader can find the routine; the labels are the names the `isa`
and `transport` tables already use. Numbers are octal unless marked
decimal. State fields are those of `docs/state-contract.md` section 6.1
(`fef`, `pc`, `ap`, `ipmark`, `sp`, `t`); word fields are those of
`profiles/100/word.json`.

The contract covers the address modes of `isa.json` `address_modes`
(one-word and extended), the store side of the same addresses, the four
destination codes, and what `t` means to the conditional branches.
Section 11 gives the branches themselves (S2.6) and section 12 the data
movement, list and predicate operations (S2.4). The other operations
(arithmetic, calls, binding) are later packages; where a destination
hands over to the call and return package, the contract stops at that interface and says "S2.7".

## 1. Words and the typed pointer

A word is 32 bits: the CDR code in bits 30-31, the data type in bits
25-29, the pointer in bits 0-24 (uc-parameters 92-103). The **typed
pointer** of a word is its bits 0-29, with the CDR code bits zero
(`Q-TYPED-POINTER`). CDR codes: `CDR-NEXT` 3, `CDR-NIL` 2 (`word.json`).

An address formed from a word adds to the whole word on the CADR; only
the address bits reach memory. The runtime forms every address as
`pointer(word) + displacement` and passes it to the access funnel
(`include/lm/mem.h`), which routes and bounds-checks it. No mode below
checks the displacement against the size of the object it indexes; the
CADR makes no such check either, and the funnel keeps a wild address
inside guest memory or stops with its own status. The sum is taken in
the 25-bit pointer field; a sum that does not fit in 25 bits has no
defined meaning (the CADR's map ignores the carry, `transport.json`
`direct_addresses`), and the runtime stops with a report on it. No
compiled code forms one.

**The regular PDL bounds every PDL address.** A LOCAL, ARG or PDL-POP
read, a LOCAL or ARG store, and a pop must address a word at or below
`sp` and at or above the origin of the current stack group's regular PDL
(`sg.json` `regular_pdl_structure`). A word above `sp` is not machine
state (`docs/state-contract.md` exclusion X8): the CADR reads or writes
whatever its PDL buffer holds there, which the runtime cannot reproduce,
and a raw write there would bypass the GC write test. A word below the
origin is not on the PDL at all. The compiler allocates every local and
argument slot at entry and balances its pops, so no compiled code
crosses either bound; the runtime stops with a report when an address
would. Pushes are bounded by open decision D6 of the state contract.

Two kinds of read appear below:

* **Typed read** (`TRANSPORT`): `lm_mem_read_typed(va,
  LM_KIND_TRANSPORT, ...)`. The microcode's `DISPATCH TRANSPORT
  READ-MEMORY-DATA` (`QADR4`, uc-macrocode 216-218). The outcome of each
  data type is `transport.json` `actions` for access `TRANSPORT`: it
  returns the word, follows external-value-cell, one-Q, header and body
  forwards, traps `TRANS-TRAP` on `DTP-TRAP` and `DTP-FREE` (and on
  `DTP-NULL` outside old space), halts on `DTP-GC-FORWARD`, and stops
  `UNIMPLEMENTED` on `DTP-SELF-REF-POINTER` and on a pointer into old
  space (the funnel's `LM_MEM_UNIMPLEMENTED` and
  `LM_MEM_NEEDS_TRANSPORT`).
* **Raw read**: `lm_mem_read(va, ...)`. The word is used as stored: the
  microcode reads the PDL buffer or memory without a transport dispatch.

## 2. Inputs

The interpreter has the decoded instruction (`include/lm/decode.h`
`lm_op_t`) and the machine state. The fields this contract uses:

| Field | Use |
|---|---|
| `form` | `LM_FORM_MAIN` (CALL to CAAR) and `LM_FORM_MISC` and `LM_FORM_AREFI` carry a destination; MAIN, ND1, ND2 and ND3 carry an address. CALL and CALL0 do not deliver at the instruction: they record the destination in the call block for the return (S2.7) |
| `raw` | The first halfword. The address the microcode uses is always taken from it (section 4.9) |
| `len` | 2 for an extended-address instruction (section 4.9) |
| `reg` | The register field, bits 6-8 of `raw` (`M-INST-REGISTER`, uc-parameters 526). When `len` is 2 the decoder fills `reg`, `offset` and `index` from the second halfword; the interpreter takes them from `raw` instead (section 4.9) |
| `offset` | Bits 0-5 of `raw` (`M-INST-DELTA`, uc-parameters 527) for a one-word address |
| `index` | For registers 0-3, the whole displacement, bits 0-8 of `raw` (`M-INST-ADR`, uc-parameters 524), 0 to 377 |
| `mode` | `lm_amode_t`; for a one-word address it selects section 4.1-4.8 |
| `dest` | Bits 14-15 of `raw` (`M-INST-DEST`, uc-parameters 519) |

`pc` has already been advanced past the first halfword when the operand
is fetched: the CADR's `LOCATION-COUNTER` holds the next instruction's
address at dispatch (uc-macrocode 86-88).

## 3. Phase order

Every instruction with an address and a destination runs three phases in
this order, and the order is observable (design.md section 6):

1. **Fetch.** Compute the address from the register field, read the
   operand, pop if the mode pops, and set `t` to the operand (section 4).
   A trap or stop here leaves the state as section 4 says for the mode.
2. **Operate.** The operation transforms `t` (MOVE leaves it; CAR
   replaces it with its car, and so on). Not part of this contract.
3. **Deliver.** Dispatch on the destination code with the result in `t`
   (section 6).

The CADR builds the same order out of micro-subroutine returns: the
opcode's routine calls the address dispatch (`QADCM1`, `QADCM4` or
`QADCM5`), which returns into the operation, which returns into the
destination dispatch `QMDTBD` (uc-macrocode 370-406 for CAR to MOVE).
A pop in the fetch therefore happens before a push in the delivery:
`MOVE D-PDL PDL-POP` leaves `sp` unchanged (example E7).

## 4. Operand fetch

The register field selects the routine through the dispatch `QADCM1`
(uc-macrocode 129-137; `isa.json` `registers`). MOVE uses `QADCM4`
(155-162) and ND1 and ND2 use `QADCM5` (142-149): the same routines,
`QADCM4` entering with the 6-bit offset already loaded, which for
register 0 equals the 9-bit displacement because the register bits are
zero. The result is the same for all three.

Dynamic frequencies are from the S0.11 run (`evidence/S0.11.md`,
`evidence/S0.11-histogram.txt`, 345000000 decimal instructions; the
percentage is of the 207798204 decimal executed instructions of the
MAIN, ND1, ND2 and ND3 groups, which all carry an address):

| Mode | `reg`, offset | Address | Read | `t` after | Pops | Traps | Share |
|---|---|---|---|---|---|---|---|
| FEF | 0-3, any | `pointer(word at ap) + index` | typed | typed pointer | no | transport | 22.5% |
| QAQT | 4, any | `constants origin + offset` | typed | typed pointer | no | transport | 2.1% |
| LOCAL | 5, any | `ap + local origin + offset` | raw | typed pointer | no | none | 68.8% |
| ARG | 6, any | `ap + 1 + offset` | raw | typed pointer | no | none | 4.9% |
| PDL-POP | 7, 77 | `sp` | raw | typed pointer | yes | none | 1.6% |
| SELF | 7, 0-37 | `pointer(SELF) + 1 + offset` | typed | typed pointer | no | SELF-NOT-INSTANCE, transport | 0 |
| SELF-MAP | 7, 40-67 | `pointer(SELF) + 1 + map[offset]` | typed | typed pointer | no | SELF-NOT-INSTANCE, transport | 0 |
| undefined | 7, 70-76 | none | none | section 4.8 | no | SELF-NOT-INSTANCE or ILLEGAL-INSTRUCTION | 0 |
| extended | `len` 2 | as register 7, offset 76 | | | | | 0 |

No SELF, SELF-MAP, undefined or extended operand ran in the S0.11 trace;
their rows rest on the microcode alone (section 9).

### 4.1 FEF (registers 0-3)

`QAFE`, `QAFE1`, `QADR4` (uc-macrocode 213-218). The displacement is the
whole 9-bit field (`index`, 0 to 377), so the four register values
address the first 400 words of the function.

* Address: the pointer field of the word at `ap` (the frame's `%LP-FEF`
  slot, `frame.json` `call_block`, index 0) plus `index`. The base is
  the word at `ap`, not the `fef` state field: the microcode reads it
  from the frame (`QAFE1`). The two are equal except after a store into
  the frame's `%LP-FEF` slot (`docs/state-contract.md` section 2).
* Read: typed (`TRANSPORT`). A FEF slot that holds an
  external-value-cell pointer, as the compiler stores for a special
  variable (`sys/sys/qclap.lisp` 83-87), is followed to the value cell,
  and the value found there is the operand.
* `t`: the typed pointer of the word the read returns.
* Pops: none. `sp` unchanged.
* Traps: the `TRANSPORT` outcomes of section 1, with the funnel's
  stops for the outcomes it does not run (`illegal` halts, old space and
  `DTP-SELF-REF-POINTER` stop `UNIMPLEMENTED`; the latter's outcome is
  unverified, `transport.json` `self_reference`, and the compiler stores
  such pointers for SELF-REF quote entries, `sys/sys/qclap.lisp` 98).
  A `TRANS-TRAP` (for example an unbound special, `DTP-NULL` in the
  value cell) runs the **transport trap protocol**
  (`TRANS-REALLY-TRAP`, `sys/ucadr/uc-transporter.lisp` 143-151):
  1. Before trapping, push two words with CDR code 0: first a
     `DTP-FIX` word whose pointer is the pointer of the word that
     trapped, then a `DTP-FIX` word whose pointer is that word's data
     type. `sp` rises by 2. The guest's error handler reads the trapping
     word from these two (`sys/eh/ehf.lisp`, `trans-trap-decode`), since
     the CADR keeps it in MD, which a stack group does not save.
  2. Trap `TRANS-TRAP`. `t` is what the mode had set before the read
     (for FEF and QAQT, its value from before the instruction); `pc` is
     past the instruction.
  3. Restart (`TRANS-TRAP-RESTART`, the `RESTART` entry after it): the
     error handler leaves the replacement word pushed on top of the two.
     Pop it, then pop and discard the two words of step 1. The
     replacement is the word read, used as it is: it is not dispatched
     through the transport again (`TRANS-TRAP` returns through the
     drop-through entry, uc-transporter 132-136; `transport.json`
     `trap_restart`), so a forward, `DTP-NULL` or `DTP-TRAP` replacement
     is not followed or trapped on. `t` becomes its typed pointer and
     the instruction continues with its operate phase.
  The trap entry and restart themselves are the trap package's (design
  8.3); this protocol is what the operand fetch hands it.

### 4.2 QAQT (register 4)

`QAQT`, `QAQT1`, then `QADR4` (uc-macrocode 249-251). The disassembler
names no mode; it prints the constant (`disass` 175-176).

* Address: the constants origin plus the 6-bit `offset`. The constants
  origin is the microcode's `A-V-CONSTANTS-AREA` (uc-parameters 1070),
  the origin of the area `CONSTANTS-AREA` (`sys/cold/qcom.lisp` 249), a
  constant of the booted world that the boot contract (S3.1) supplies
  (`docs/state-contract.md` section 1.2, A 366-427).
* Read: typed (`TRANSPORT`), as in 4.1, with the same traps and restart.
* `t`: the typed pointer of the word read. Pops: none.

### 4.3 LOCAL (register 5)

`QADLOC`, `QADLOC1` (uc-macrocode 237-240).

* Address: `ap` plus the local block origin plus `offset`. The local
  block origin is the field `%%LP-ENS-MACRO-LOCAL-BLOCK-ORIGIN` (bits
  0-7) of the entry state word at `ap - 1` (`%LP-ENTRY-STATE`,
  `frame.json`). The microcode keeps the sum `ap + origin` in
  `A-LOCALP`; the runtime derives it (`docs/state-contract.md` section
  1.2, A 433); the two differ only after a guest store into the frame's
  entry-state word, which compiled code does not make (the runtime
  follows its derivation and the lockstep would show such a store as a
  divergence). At the first macroinstruction of a boot `A-LOCALP` is 0,
  not the derived value (open decision D7): until the boot contract
  settles it, a LOCAL operand before the first frame returns stops with
  a report.
* Read: raw. The microcode reads the PDL buffer word directly; the
  comment at `QADLOC` says a local cannot be an invisible pointer.
* `t`: the typed pointer of the slot. Pops: none.

### 4.4 ARG (register 6)

`QADARG`, `QADARG1` (uc-macrocode 243-246).

* Address: `ap + 1 + offset`: the arguments start at index 1 from the
  frame pointer (`%LP-INITIAL-LOCAL-BLOCK-OFFSET`, `frame.json`
  `call_block_layout` `first_argument`).
* Read: raw. `t`: the typed pointer of the slot. Pops: none.

The address is bounded by the regular PDL as section 1 says.

### 4.5 PDL-POP (register 7, offset 77)

`QADPDL`, `QADPDL1` (uc-macrocode 256-259; `isa.json` `register_7`
`pop`).

* Read: raw, the word at `sp`.
* `t`: its typed pointer (the popped word's CDR code is dropped).
* Pops: `sp` decreases by 1, in the fetch phase, before the operation
  and the delivery.
* Traps: none. The CADR does not check the pop against the frame; the
  runtime checks only the PDL bound of section 1.

### 4.6 SELF (register 7, offsets 0-37)

`QADPDLT` (uc-macrocode 263-275).

1. `SELF` is the Lisp-visible variable `SELF` (`ucode.json`
   `a_memory_variables`, A-memory word 61, `A-SELF`), read from its
   A-memory window word in guest memory.
2. If bits 25-31 of `SELF` (data type and CDR code together) are not
   `DTP-INSTANCE` with CDR code 0, the instruction traps
   `SELF-NOT-INSTANCE` (error table, `ucode.json` `error_table`, an
   `error` entry with no arguments and no restart). At the trap `t` is
   the word `SELF` with its pointer field zero (the microcode loads
   that into `M-T` for the test, uc-macrocode 266) and `sp` is unchanged.
3. Address: `pointer(SELF) + 1 + offset`, the instance's slot `offset`
   after its header word.
4. Read: typed (`TRANSPORT`), as in 4.1; at a `TRANS-TRAP` `t` is
   the word `SELF` with its pointer field zero. `t`: the typed pointer of the
   word read. Pops: none (the microcode pops and pushes back,
   uc-macrocode 258, 264; there is no net effect).

### 4.7 SELF-MAP (register 7, offsets 40-67)

`QADPDLT` and `QADPDLT-MAPPED` (uc-macrocode 263-290).

1. The `SELF` check of 4.6, step 2, with the same trap.
2. The mapping table is the Lisp-visible variable `SELF-MAPPING-TABLE`
   (`ucode.json`, A-memory word 134, `A-SELF-MAPPING-TABLE`), a 16-bit
   array. Raw read of the word at `pointer(SELF-MAPPING-TABLE) + 1 +
   (offset >> 1)`; the slot number `j` is that word's bits 0-15 when
   `offset` is even and bits 16-31 when it is odd (uc-macrocode
   281-287). That is element `offset` of the array's data, which starts
   one word after the array pointer.
3. Address: `pointer(SELF) + 1 + j`. Read: typed (`TRANSPORT`); at a
   `TRANS-TRAP` `t` is the plain number `offset >> 1`, all other bits
   zero (the microcode leaves it in `M-T`, uc-macrocode 281).
   `t`: the typed pointer of the word read. Pops: none.

The disassembler prints this mode as `SELF-MAP|n` with `n = offset -
40` (`disass` 191-194), while the microcode indexes the table by
`offset` itself. The contract follows the microcode (section 9, U2).

### 4.8 Undefined register-7 offsets (70-76)

`QADPDLT-MAPPED` (uc-macrocode 277-279): the `SELF` check of 4.6 runs
first (and traps `SELF-NOT-INSTANCE` when `SELF` is not an instance);
otherwise the instruction traps `ILLEGAL-INSTRUCTION` (an `error` entry,
no restart). At either trap `t` is the word `SELF` with its pointer
field zero and `sp` is unchanged. The decoder marks these modes
`LM_AMODE_UNDEFINED`; the interpreter runs this path for them, it does
not stop `UNIMPLEMENTED`.

### 4.9 Extended addresses

An instruction of the MAIN, ND1, ND2 or ND3 groups whose first halfword
has the displacement 776 (register 7, offset 76) is two halfwords long
(`isa.json` `instruction_length`), and the second halfword carries a
register and a 10-bit offset (`extended_address`). The compiler emits
this, as the source `EXTEND`, for a LOCAL or ARG index above 77
(`defmic` 609; `sys/sys/qcp2.lisp` 2168-2190; `sys/sys/qclap.lisp`
82, 101-108).

Microcode 323 has no extended-address path. The first halfword reaches
the register-7 routine with offset 76 like any one-word address, which
traps as section 4.8 says; no operand path of the microcode advances
the instruction stream (the long branch and the stack-group resume
do, uc-macrocode 559, 572, 578 and uc-call-return 698).
So the runtime does what the microcode does: it ignores `ext` and the
decoder's extended `mode`, `reg` and `offset`, and executes section 4.8
for offset 76, with `pc` past the first halfword only (the CADR's
location counter has moved one halfword). On the store side register
7 traps at once, without the `SELF` check, so an extended store takes
section 5's stop for register 7. This is provisional (section 9, U1).

## 5. Store to an address

The ND3 forms `MOVEM` and `POP` store `t` to an address, and `SET-NIL`
and `SET-ZERO` store `NIL` or `FIX 0` through the same path (uc-macrocode
639-643; their rows are S2.4's). The dispatch is `D-ND3`
(uc-macrocode 423-430: `QIMVM` and `QIPOP`). The address is the
instruction's source address, read through the store dispatch `QADCM2`
(uc-macrocode 165-176), and the same rules of section 4 locate it.
`MOVEM` first sets `t` to the whole word at `sp`, CDR code included,
without popping (`QIMVM`, 306); `POP` sets `t` to the whole word at `sp`
and decreases `sp` by 1 (`QIPOP`, 302). Then:

| `reg` | Store | `t` after |
|---|---|---|
| 0-3 (FEF) | Typed write: `lm_mem_write_typed(va, LM_KIND_TRANSPORT_WRITE, t)` at `pointer(word at ap) + index`. It follows forwards by the `TRANSPORT-WRITE` outcomes (`transport.json`), stores the typed pointer of `t` with the CDR code of the word it replaces, and runs the GC write test on the stored word (`QSTFE`, `XSET2`, uc-macrocode 312-324) | typed pointer of `t` |
| 5 (LOCAL) | Raw write of the whole word `t`, CDR code included, at the LOCAL address of 4.3 (`QSTLOC`, 327-329) | unchanged |
| 6 (ARG) | Raw write of the whole word `t` at the ARG address of 4.4 (`QSTARG`, 332-334) | unchanged |
| 4, 7 | The dispatch traps (`P-BIT TRAP`, uc-macrocode 172, 175). The error table has no entry at the trapping dispatch (the table, `ucode.json` `error_table`, has no entry between I-memory 301 and 535 octal), so what the guest's error handler does with it is not known. The runtime stops `UNIMPLEMENTED` with a report naming the store; `POP` has already popped | unchanged |

The GC write test of a FEF store has outcomes the funnel does not run:
storing a `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE` or `DTP-ARRAY-POINTER`
that points into the extra-PDL area (`extra_pdl_check`), or a
`DTP-STACK-CLOSURE` (`stack_closure_check`), makes the CADR copy the
object out first, which allocates (`transport.json` `actions` for
`GC-WRITE-TEST`). The funnel stops `LM_MEM_UNIMPLEMENTED` on them, and
so does the store, until the allocator work (S3) defines the copy.

The `TRANSPORT-WRITE` outcomes differ from `TRANSPORT`: a `DTP-NULL`,
`DTP-TRAP` or `DTP-FREE` word in the target is overwritten, not
trapped on, so a store into an unbound special succeeds.

## 6. Destination delivery

### 6.1 Codes

The destination is two bits (`%%MACRO-DEST-FIELD`, `defmic` 614;
`isa.json` `destination_field`). The compiler's names and their codes
(`defmic` 616-625, in units of 40000 octal of the instruction word):

| Code | Names | Delivery | Changes |
|---|---|---|---|
| 0 | `D-IGNORE`, `D-INDS` | none | nothing beyond `t` |
| 1 | `D-PDL`, `D-NEXT` | push | `sp`, the word at the new `sp` |
| 2 | `D-RETURN` | return from the frame | S2.7 |
| 3 | `D-LAST` | push the last argument, activate the call | the word pushed, then S2.7 |

The microcode's dispatch is `QMDTBD` (uc-parameters 1340-1349), on
`M-INST-DEST` for the MAIN forms (`QIMOVE1`, uc-macrocode 404-406, and
the same dispatch after CAR to CAAR) and for the AREFI forms
(`sys/ucadr/uc-array.lisp` 182). Each use is followed by a push of `M-T`
with `CDR-NEXT`, which only code 1 executes.

### 6.2 Code 0: ignore (`D-IGNORE`, `D-INDS`)

The result stays in `t` and nothing else changes (`QMDTBD` entry 0:
return at once, the push not executed). `D-INDS` is the same code: the
"indicators" are `t` (section 7).

### 6.3 Code 1: push (`D-PDL`, `D-NEXT`)

`sp` increases by 1 and the word at the new `sp` becomes the typed
pointer of `t` with CDR code `CDR-NEXT` (3): `(3 << 30) | (t &
0x3FFFFFFF)` (`QMDTBD` entry 1 executes the push that follows the
dispatch, uc-macrocode 405-406). `t` keeps the result, without the CDR
code bits it already lacks. `D-NEXT`, an argument of an open call, is
the same push: the open call block at `ipmark` gains an argument because
the words above it are its arguments (design.md section 5.3); neither
`ipmark` nor the block changes. The push is a raw write. A push past the
regular PDL's limit follows open decision D6 of the state contract (the
runtime stops with a report where the push would pass `A-QLPDLH`).

### 6.4 Code 2: return (`D-RETURN`)

Hands `t` to the return package: `lm_return(vm, t)` (design.md section
5.3), the microcode's `QMDDR` (`QMDTBD` entry 2; uc-call-return 756).
`t` is a typed pointer with the CDR code bits zero, which `QMDDR`
requires (its entry comment, uc-call-return 755, demands the bits above
the typed pointer be zero). Everything after that point is S2.7: the unwind-protect check
when `ap` differs from `ipmark`, popping the frame, restoring `ap`,
`ipmark`, `pc` and `fef`, and delivering `t` to the destination recorded
in the frame's call state.

### 6.5 Code 3: last argument (`D-LAST`)

`sp` increases by 1 and the word at the new `sp` becomes the typed
pointer of `t` with CDR code `CDR-NIL` (2), marking it the last
argument (`QMDDL`, uc-macrocode 799-800). Then the call at `ipmark` is
activated: `lm_call_activate(vm)` (design.md section 5.3; `QMRCL`,
uc-macrocode 803-808, which takes the argument count as `sp - ipmark`
and the function as the word at `ipmark`). Activation, including what
`t` holds afterwards, is S2.7.

### 6.6 Miscellaneous instructions

A MISC instruction dispatches on the same two bits before it runs the
operation (`D-MISC-DEST`, uc-macrocode 501, 506-512), with the same four
outcomes: code 0 runs the operation and leaves its result in `t`; code
1 pushes the typed pointer of the result with `CDR-NEXT`
(`M-T-TO-STACK`, 516-520); code 2 enters `QMDDR` (S2.7) and code 3
`QMDDL` (6.5). The instructions of `isa.json` `required_destinations`
accept only the codes listed there, because they rely on how the
dispatch leaves the micro-stack; their own rows (S2.4 onwards) state
what they do with another code.

### 6.7 Codes recorded in a frame

A frame's call state records the destination of its call in
`%%LP-CLS-DESTINATION` (`frame.json`), and a return delivers through the
same `QMDTBD` (`QIMOVE-EXIT`, uc-call-return 803-806). That table also
has code 4, `D-MICRO` (return to the microcode that made the call), and
codes 5-7, which halt (`ILLOP`). Only codes 0-3 occur in an instruction.
The handling of codes 4-7 belongs to S2.7.

## 7. `t` and the indicators

The CADR has no indicator bits. "Indicators" is the compiler's name for
`M-T` (`D-INDS` has code 0, `defmic` 618): the result of an instruction
is left in `M-T` whatever its destination, and the conditional branches
test `M-T` (`docs/state-contract.md` section 1.1, M 12). The state field
is `t`.

What sets `t`, from this contract's paths: every operand fetch (section
4) sets it to the operand's typed pointer; a store (section 5) sets it
as its table says; delivery codes 0, 1 and 3 leave it as the operate
phase left it; code 2 and an activation leave it to S2.7.

The contract for the branches (S2.6), on `t` as the previous
instruction left it (`QBRNL` to `QBRNNP`, uc-macrocode 567-597;
`isa.json` `branch_conditions`):

* **NIL test** (`NILIND`): true when bits 0-29 of `t` equal the typed
  pointer of `NIL` (`A-V-NIL`, a constant of the booted world). The CDR
  code bits of `t` are ignored.
* **Atom test** (`ATOMIND`): on the data type of `t` (`SKIP-IF-ATOM`,
  uc-parameters 1351-1385). `DTP-LIST` is not an atom. `DTP-SYMBOL`,
  `DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE`, `DTP-U-ENTRY`,
  `DTP-FEF-POINTER`, `DTP-ARRAY-POINTER`, `DTP-STACK-GROUP`,
  `DTP-CLOSURE`, `DTP-SMALL-FLONUM`, `DTP-SELECT-METHOD`,
  `DTP-INSTANCE`, `DTP-ENTITY`, `DTP-STACK-CLOSURE` and
  `DTP-CHARACTER` are atoms. Every other data type, and the unused
  codes, halt the microcode (`ILLOP`); the runtime stops with a report
  there.
* The branches that pop (`pop` in `branch_conditions`) pop the stack
  when the branch is not taken; the pop does not change `t`.

## 8. Worked examples

The values are invented. Addresses and words are octal; a word is
written `DATA-TYPE pointer` with its CDR code after a slash when it is
not zero (`/NEXT` 3, `/NIL` 2). In every example `ap` = 5000, the word
at `ap` is `FEF-POINTER 200000`, the entry state at 4777 has local block
origin 3, `ipmark` = 5000, `sp` = 5010 and the word at 5010 is `FIX
7/NEXT`, unless the example says otherwise. `t` before is `FIX 1`.

**E1. FEF.** `MOVE D-IGNORE FEF|12`. The word at 200012 is
`EXTERNAL-VALUE-CELL-POINTER 300100`, and the word at 300100 is
`SYMBOL 400000/NIL`. The typed read follows the forward. After: `t` =
`SYMBOL 400000` (the CDR code dropped), `sp` = 5010, memory unchanged,
`pc` + 1.

**E2. FEF, unbound special.** As E1, but the word at 300100 is
`NULL 300077`. Before the trap the words `FIX 300077` (at 5011) and
`FIX 1` (at 5012, the data-type code of `DTP-NULL`) are pushed; `sp` =
5012, `t` = `FIX 1`. If the error handler proceeds, it pushes `FIX 42`
(`sp` 5013); the restart pops it and the two words (`sp` 5010), `t`
becomes `FIX 42`, and the instruction's delivery runs.

**E3. QAQT.** `MOVE D-PDL` register 4, offset 5, with the constants
origin 1000. The word at 1005 is `FIX 0`. After: `t` = `FIX 0`, `sp` =
5011, the word at 5011 = `FIX 0/NEXT`.

**E4. LOCAL.** `MOVE D-PDL LOCAL|2`. The address is 5000 + 3 + 2 =
5005; the word there is `LIST 123456/NIL`. After: `t` = `LIST 123456`,
`sp` = 5011, word at 5011 = `LIST 123456/NEXT`.

**E5. ARG.** `MOVE D-IGNORE ARG|0`. The address is 5001; the word there
is `FIX 3/NEXT`. After: `t` = `FIX 3`, `sp` = 5010.

**E6. PDL-POP.** `MOVE D-IGNORE PDL-POP`. After: `t` = `FIX 7`, `sp` =
5007; the word at 5010 is no longer state.

**E7. PDL-POP then push.** `MOVE D-PDL PDL-POP`. The fetch pops (`sp`
5007), the delivery pushes (`sp` 5010). After: `t` = `FIX 7`, the word
at 5010 = `FIX 7/NEXT`.

**E8. SELF.** `SELF` = `INSTANCE 600000`; `MOVE D-IGNORE` register 7,
offset 4. The word at 600005 is `FIX 11`. After: `t` = `FIX 11`.

**E9. SELF, not an instance.** `SELF` = `SYMBOL 400000` (NIL, say),
same instruction. Trap `SELF-NOT-INSTANCE`; `t` = `SYMBOL 0`, `sp` =
5010.

**E10. SELF-MAP.** `SELF` = `INSTANCE 600000`, `SELF-MAPPING-TABLE` =
`ARRAY-POINTER 700000`; register 7, offset 43. The word at 700000 + 1 +
21 = 700022 holds 000005 in bits 16-31 and 000002 in bits 0-15; offset
43 is odd, so `j` = 5. The word at 600006 is `FIX 2`. After: `t` =
`FIX 2`.

**E11. Undefined offset.** Register 7, offset 72, `SELF` an instance:
trap `ILLEGAL-INSTRUCTION`; `t` = `INSTANCE 0`, `sp` = 5010.

**E12. Extended address.** The halfwords `MOVE D-PDL` with displacement
776, then a second halfword naming LOCAL 100. With `SELF` =
`INSTANCE 600000` the instruction traps `ILLEGAL-INSTRUCTION` as E11,
with `pc` one halfword past the instruction's start; the second
halfword is not used.

**E13. D-RETURN.** `MOVE D-RETURN LOCAL|0`, the word at 5003 being
`FIX 5`. Fetch: `t` = `FIX 5`. Delivery: `lm_return(vm, FIX 5)`; the
rest is S2.7.

**E14. D-LAST.** `ipmark` = 5006 (an open call block, its function at
5006, one argument at 5007, the word at 5010 a second); `MOVE D-LAST
ARG|1`, the word at 5002 being `FIX 4`. Fetch: `t` = `FIX 4`. Delivery:
`sp` = 5011, the word at 5011 = `FIX 4/NIL`, then
`lm_call_activate(vm)` with three arguments (5011 - 5006); the rest is
S2.7.

**E15. D-IGNORE after CAR.** `CAR D-IGNORE LOCAL|1`: fetch sets `t` to
the word at 5004, the operation replaces `t` with its car; delivery
changes nothing more. A following `BR-NIL` tests that car.

**E16. Store: MOVEM to a local.** `MOVEM LOCAL|0`. `t` = the word at
5010 with its CDR code, `FIX 7/NEXT`; the word at 5003 becomes `FIX
7/NEXT`; `sp` = 5010; `t` = `FIX 7/NEXT`.

**E17. Store: POP to a special.** `POP FEF|12` with the FEF slot of E1
and the word at 300100 `NULL 300077/NIL`. `sp` = 5007; the write follows
the forward to 300100 and stores `FIX 7/NIL` there (the target's CDR
code, the value's typed pointer); `t` = `FIX 7`.

## 9. Unverified points and open questions

* **U1. Extended addresses trap.** Section 4.9 rests on reading the
  microcode: no macrocode path reads an operand from a second halfword,
  and offset 76 of register 7 reaches the trap. No extended-address
  instruction ran in the S0.11 trace. Experiment: run in the reference a
  fixture FEF with `MOVE D-PDL` and an extended LOCAL address (with
  `SELF` an instance and not) and compare the trap and state; the
  adapter's count of displacement 776 over a boot and Listener session
  shows whether any System 100 code depends on it. If the reference
  reads the extended operand instead, the contract changes to read it
  as section 4.3 or 4.4 with the 10-bit offset. Until then the runtime
  traps as specified.
* **U2. The SELF-MAP index.** The microcode reads mapping-table element
  `offset`, the disassembler names element `offset - 40`. Experiment:
  the reference over a fixture whose method reads a mapped instance
  variable. No such operand ran in the S0.11 trace; the default is the
  microcode's reading.
* **U3. SELF and SELF-MAP at all.** No register-7 operand other than
  PDL-POP ran in the S0.11 trace (instance variables were reached
  through AREFI-NEW forms instead). Rows that depend on them are
  `specified` from the microcode only until a fixture exercises them;
  the runtime follows this contract meanwhile.
* **U4. Store to register 4 or 7.** The microcode traps with no
  error-table entry (section 5). Experiment: a fixture `MOVEM` with
  register 4 in the reference shows what the error handler makes of it.
  Default: stop `UNIMPLEMENTED`.
* **U5. Self-reference pointers in a FEF.** A FEF operand that is a
  `DTP-SELF-REF-POINTER` stops `UNIMPLEMENTED` until the transport
  table's `self_reference` outcome is settled by the lockstep (S2.4).
* **U6. The constants origin and `A-LOCALP` at boot.** Both come from
  the boot contract (S3.1); `A-LOCALP` is open decision D7 of the state
  contract.
* **Q1. Operands above `sp`.** Section 4.4 stops on a LOCAL or ARG
  address above `sp`. If a fixture or the lockstep shows compiled code
  that reads such a slot, the contract must define its value.

## 10. Catalog rows

`profiles/100/catalog/contracts.json` gives the rows whose whole effect
is the data movement above: `QIMOVE MOVE` (sections 3, 4, 6), `QIND3
MOVEM` and `QIND3 POP` (sections 4 and 5). It also gives the eight
`QIBRN` rows, `BR` to `BR-ILL-7` (section 11), and the rows of section
12.1 (section 12). The other rows that fetch by section 4, deliver by
section 6 or store by section 5 get their rows with their operations.

Two ND3 address paths are not section 4: `PUSH-E` (section 12.9)
computes a locative to the address without reading through it as
section 4 does (dispatch `QADCM3`, uc-macrocode
179-192: FEF slots are followed by `TRANSPORT-WRITE`, LOCAL and ARG
give a locative to the PDL slot, registers 4 and 7 trap), and the BIND
forms locate the cell to bind with one level of indirection through
the FEF (dispatch `QADCM6`, 197-206).

## 11. Branches

The branch group is opcode 14 (`QIBRN`, uc-macrocode 529-530; the
microcode's opcode table sends 14 and 34 there, uc-macrocode 103 and
119). The sub-opcode, bits 13-15 of the first halfword
(`M-INST-SUB-OPCODE`, uc-parameters 520; the decoder's `sub`), selects
the kind through the dispatch `BRDTAB` (uc-macrocode 537-544; `isa.json`
`branches`). A branch has no source address and no destination: it
reads `t` and, for two kinds, pops the stack; it never changes `t`, and
it neither traps nor allocates.

### 11.1 Kinds

`P` is the halfword index of the branch's first halfword, so `pc` is
`P + 1` when the branch runs (section 2). "Taken" sets `pc` to the
target (11.2); "not taken" sets `pc` to `P + len`, past the second
halfword of a long branch (11.3). Section 7 defines the NIL and atom
tests; the bullets below add what a branch does at their edges.

| `sub` | Name | Routine | Taken when | Not taken also | Compiler condition (`QB2`) |
|---|---|---|---|---|---|
| 0 | `BR` | `QBRALW` (549) | always | (never not taken) | `(ALWAYS NIL NIL)` |
| 1 | `BR-NIL` | `QBRNL` (567-568) | `t` is NIL | nothing | `(NILIND TRUE NIL)` |
| 2 | `BR-NOT-NIL` | `QBRNNL` (575-579) | `t` is not NIL | nothing | `(NILIND FALSE NIL)` |
| 3 | `BR-NIL-POP` | `QBRNLP` (589-592) | `t` is NIL; no pop | pops 1 | `(NILIND TRUE T)` |
| 4 | `BR-NOT-NIL-POP` | `QBRNNP` (594-597) | `t` is not NIL; no pop | pops 1 | `(NILIND FALSE T)` |
| 5 | `BR-ATOM` | `QBRAT` (581-583) | `t` is an atom | nothing | `(ATOMIND TRUE NIL)` |
| 6 | `BR-NOT-ATOM` | `QBRNAT` (585-587) | `t` is not an atom | nothing | `(ATOMIND FALSE NIL)` |
| 7 | `BR-ILL-7` | `ILLOP` (544) | section 11.6 | | none |

Routine lines are uc-macrocode. The compiler's encoding of each
condition is `QB2`'s table (`sys/sys/qclap.lisp` 1103-1114), whose third
element is the pop flag: true when the branch pops one word if it is
not taken (qclap 62-66).

* **NIL test.** Bits 0-29 of `t` equal the typed pointer of NIL
  (`A-V-NIL`); `t`'s CDR code bits are ignored (the microcode compares
  `Q-TYPED-POINTER M-T`). A `t` that `MOVEM` or `POP` left with a CDR
  code (section 5) is tested the same way.
* **Atom test.** By the data type of `t` (`SKIP-IF-ATOM`, section 7). A
  data type for which that dispatch halts (`ILLOP`) stops the runtime
  with a report naming the branch, `P` and `t`; `pc`, `sp` and `t` stay
  as the branch found them.
* **Pop.** `sp` decreases by 1; the word at the old `sp` is discarded
  unread (the microcode moves the PDL buffer word into `M-GARBAGE`). The
  pop is bounded by the regular PDL origin as section 1 says: where it
  would cross it the runtime stops with a report, before any change. The
  pop happens only when the branch is not taken: the taken path jumps to
  `QBRALW` first, and the pop sits in the `JUMP-XCT-NEXT` slot of the
  not-taken path (uc-macrocode 590-592, 595-597).

Dynamic counts per row are in `profiles/100/catalog/catalog.json`
(`counts`); `BR-ILL-7` never ran.

### 11.2 Target

The decoder gives the displacement and the target relative to `P`
(`include/lm/decode.h` `branch_disp`, `branch_target`):

* **Short** (`len` 1; the displacement field `D`, bits 0-8 of `raw`, is
  not 777): the displacement `d` is `D` for `D` below 400 and `D - 1000`
  for `D` from 400 to 776; the target is `P + 1 + d`.
* **Long** (`len` 2, `D` = 777): `d` is the second halfword `ext` read as
  a 16-bit two's-complement number (`ext - 200000` for `ext` from 100000
  up); the target is `P + 2 + d`.

In the decoder's terms the target is `P + branch_target` in both cases.
The arithmetic is the microcode's. `QIBRN` loads `M-B` with the
displacement field times two plus an indeterminate low bit
(`M-INST-ADR-*2+X`, uc-parameters 525: a byte offset whose low bit the
location counter ignores, uc-macrocode 530-532). `QBRALW` tests the
field's top bit (bit 9 of `M-B`, uc-macrocode 549). Clear, it adds `M-B`
to the location counter, which already holds `P + 1` (`QBRLZ2`,
550-552). Set, `QBRLZ1` (555-565) compares `M-B` with 1776. Below, it
copies bit 9 of `M-B` into bits 10-31 and returns to `QBRLZ2`, which gives
`D - 1000`. At 1776 or above (`D` = 777) it advances the instruction
stream (the location counter now holds `P + 2`), loads `M-B` with the
second halfword times two, copies its bit 16 (the halfword's bit 15)
into bits 17-31, and returns to `QBRLZ2`. The compiler agrees:
it encodes a short branch as the distance from `P` less 1 and a long one
as that distance less 2 (`QB2`, qclap 1116, 1125-1132).

The decoder and the microcode both read `D` = 400 as -400 (target
`P - 377`); the guest disassembler reads it as +400 (`disass` 85;
`isa.json` `branch_displacement`), and the decoder marks such a branch
`unverified`. The contract follows the microcode (section 11.8, BU1). The
compiler never emits it: it refuses a short distance of 0 or of more
than 376 in magnitude (qclap 1129), so its short displacements lie in
-377 to 375.

`branch_disp` and `branch_target` are signed. The interpreter computes
the target in signed arithmetic (`P` is below 2^25 and `branch_target`
lies in -77776 to 100001, so 32 bits do not overflow) and checks it
before it changes `pc` (11.4).

### 11.3 The second halfword

The interpreter fetches the second halfword of a long branch together
with the first, before it changes any state (the decoder takes it as
`ext`). Both paths of the microcode read it: the taken path in `QBRLZ1`,
the not-taken path in `QBRNOT` (uc-macrocode 571-573, and 577-579 for
`BR-NOT-NIL`), which advances past it whenever `M-B` is 1776 or above.
So a not-taken long branch leaves `pc` = `P + 2`, and a not-taken long
`BR-NIL-POP` or `BR-NOT-NIL-POP` pops and skips the second halfword. A
second halfword at or past the FEF's limit PC is a code fetch failure
(`LM_MEM_CODE_BOUND`): the runtime stops with a report naming `P`, before
any change. The compiler emits a long branch's two halfwords together
inside the code, so compiled code does not meet the stop.

When several stops apply they are reported in the microcode's order,
which decides the kind and its test before it touches the second
halfword: first `BR-ILL-7` (11.6), then the atom dispatch's halt (11.1),
then a second halfword past the limit PC, then a pop below the PDL
origin or a target outside the code (11.4). The decoder fills `ext` for a
`BR-ILL-7` with `D` = 777; the stop does not use it.

### 11.4 Target outside the code

The CADR adds the displacement to the location counter without a bound:
a target outside the function's code runs whatever halfwords lie there.
The runtime runs instructions only from the FEF's start PC up to its
limit PC (`fef.json` `start_pc`, `limit_pc`; design.md section 4.5, code
fetch). A taken branch whose target `P + branch_target` is negative,
below the start PC, or at or above the limit PC stops with a report
naming the FEF, `P` and the target; `pc`, `sp` and `t` stay as the
branch found them. The check is the branch's own: the code fetch bounds
only the limit PC, so a target in the FEF's header or constants would
otherwise run them as instructions. Every compiled target is a tag in
the function's code (`QB2` computes the distance from the tag's address,
qclap 1116), so compiled code does not reach the stop (section 11.8,
BU2). The not-taken path needs no check of its own: the next
instruction's code fetch checks `P + len`.

A branch to itself (a long `BR` whose second halfword is 177776, target
`P`) is a legal loop, not a stop. The CADR leaves it only through the
sequence-break and interrupt check at the top of its main loop (`QMLP`,
uc-macrocode 9), which runs before every instruction; the runtime's
instruction boundary, with its budget and event checks, does the same
after every branch, taken or not.

### 11.5 Code that crosses a page

Nothing is special about a branch whose target, or whose second
halfword, lies on another page than the branch. Every halfword the
interpreter runs, a long branch's second halfword and the instruction at
a target included, comes through the code fetch of the access funnel
(`lm_mem_fetch_code`, design.md section 4.5), which reads the word as
stored (no transport) and translates its page like any other virtual
access; a page that is not resident is the pager's
(`LM_MEM_PAGE_FAULT`). The CADR does the same: the main loop and the
instruction-stream advance read the instruction word through the map and
service a page fault before they continue (`QMLP`, uc-macrocode 9-11;
`INSTRUCTION-STREAM-FETCHER`, 75-78), and a taken branch starts the read
of its target's word in the cycle after it loads the location counter
(`QBRLZ2`, 550-552). A page fault during a branch's fetches is serviced
before the branch changes any state (11.3), so the branch then runs
once, as it would without the fault.

### 11.6 `BR-ILL-7`

Sub-opcode 7 dispatches to `ILLOP` (`BRDTAB`, uc-macrocode 544), which
halts the CADR (`sys/ucadr/uc-cadr.lisp` 88); there is no error-table
entry and no guest trap. The decoder marks it `LM_OP_INVALID`, without a
displacement. The runtime stops with a report naming the halfword and
`P`; nothing changes. The compiler has no condition for it (`QB2`), and
it never ran in the traced run.

### 11.7 Worked examples

Values are invented and numbers octal, in the notation of section 8.
The FEF's start PC is 40 and its limit PC 2000; NIL is `SYMBOL 400000`;
`sp` = 5010 with the word there `FIX 7/NEXT`. A branch halfword is
`sub * 20000 + 14000 + D`.

* **B1. BR, short forward.** At `P` = 100 the halfword 14012 (`BR`,
  `D` = 12). Target 100 + 1 + 12 = 113: `pc` = 113; `t` and `sp`
  unchanged.
* **B2. BR-NIL taken.** At `P` = 100 the halfword 34012, `t` = `SYMBOL
  400000`: `pc` = 113. With `t` = `SYMBOL 400000/NIL`, as `MOVEM` can
  leave it, the branch is still taken.
* **B3. BR-NIL not taken.** As B2 with `t` = `FIX 0`: `pc` = 101.
* **B4. BR-NIL-POP not taken.** At `P` = 100 the halfword 74012, `t` =
  `FIX 3`: `sp` = 5007, `pc` = 101, `t` = `FIX 3`.
* **B5. BR-NOT-NIL-POP taken.** At `P` = 100 the halfword 114012, `t` =
  `FIX 3`: `pc` = 113, `sp` = 5010.
* **B6. Short backward.** At `P` = 100 the halfword 14770 (`D` = 770,
  `d` = 770 - 1000 = -10). Target 100 + 1 - 10 = 71.
* **B7. Displacement 400.** At `P` = 600 the halfword 14400. Target
  600 + 1 - 400 = 201 (the guest disassembler would print 1201). The
  decoder marks it `unverified`; the runtime branches to 201.
* **B8. Long, taken.** At `P` = 1000 the halfwords 14777 and 177400
  (`d` = 177400 - 200000 = -400). Target 1000 + 2 - 400 = 402.
* **B9. Long, not taken, with pop.** At `P` = 1000 the halfwords 74777
  and 000600 (`BR-NIL-POP`), `t` = `FIX 3`: `sp` = 5007, `pc` = 1002.
  With `t` = NIL it is taken to 1000 + 2 + 600 = 1602, `sp` = 5010.
* **B10. BR-ATOM.** At `P` = 100 the halfword 134012. With `t` = `LIST
  123456`: not taken, `pc` = 101. With `t` = `FIX 5`: `pc` = 113. With
  `t` = `NULL 300077`: the atom dispatch halts on `DTP-NULL`, so the
  runtime stops with a report; `pc` (101), `t` and `sp` stay as the
  branch found them.
* **B11. Target past the code.** At `P` = 1770 the halfword 14010:
  target 1770 + 1 + 10 = 2001, at or above the limit PC 2000. Stop with
  a report; nothing changes.
* **B12. Across a page.** The FEF starts at word 377600 (pages are 400
  words). At `P` = 377, the high half of word 377600 + 177 = 377777, the
  last word of its page, is a long `BR` 14777; its second halfword, `P`
  = 400, is the low half of word 400000, on the next page, which is not
  resident. The fetch of the second halfword faults, the pager brings
  the page in, and the branch then runs; no state changes in between.
* **B13. BR-ILL-7.** The halfword 174012: stop with a report; nothing
  changes.

### 11.8 Unverified points

* **BU1. The sign of displacement 400.** The microcode's sign test reads
  `D` = 400 as negative; the disassembler reads it as positive (11.2).
  The compiler never emits it, and the decoder marks it. Experiment: run
  in the reference a fixture FEF with a `BR` of `D` = 400 and compare
  the PC after it (E2's comparison with the guest's `DISASSEMBLE` shows
  only the disassembler's reading). Until the fixture runs, the runtime
  follows the microcode.
* **BU2. Targets outside the code.** Section 11.4 stops where the CADR
  runs whatever lies at the target. Experiment: an adapter watch over a
  boot and Listener session for a taken branch whose target lies outside
  its FEF's start and limit PC; if one fires, the contract must say what
  runs there. Default: stop.
* **BU3. The long branch's targets.** `isa.json` `long_branch` derives
  the marker from the microcode and the targets and sign from the
  disassembler; section 11.2 reads the same targets and sign from
  `QBRLZ1`. Experiment: the lockstep over a boot and Listener session
  compares the target of every long branch it runs; if it
  disagrees, the reference wins and the table is corrected. Until then
  the runtime follows section 11.2.

## 12. Data movement, list and predicate operations (S2.4)

This section gives the operate phase (section 3, phase 2) of the rows in
12.1. Fetch, store and delivery are sections 4 to 6 and are not restated
here. A further file is cited: `uc-fctns` is `sys/ucadr/uc-fctns.lisp`.
Error-table entries are `ucode.json` `error_table` entries, named by
their name and arguments.

### 12.1 Rows

Counts are the S0.11 run's (`catalog/frequency.txt`, rank and total,
decimal). A MISC row's number is decimal, as in the catalog; the octal
DEFMIC number follows the name.

| Row | Name | Section | Rank | Count |
|---|---|---|---|---|
| `QICAR CAR` | CAR | 12.6 | 4 | 16241715 |
| `QICAAR CAAR` | CAAR | 12.6 | 6 | 12180589 |
| `QIND2 SETE-CDR` | SETE-CDR | 12.8 | 8 | 10130293 |
| `QIND2 EQ` | EQ | 12.11 | 10 | 8678250 |
| `MISC 183` | CADDDR (267) | 12.7 | 11 | 8381622 |
| `QIND3 SET-NIL` | SET-NIL | 12.9 | 12 | 8361194 |
| `QIND4 PUSH-NUMBER` | PUSH-NUMBER | 12.10 | 13 | 7627991 |
| `QICADR CADR` | CADR | 12.6 | 21 | 4818066 |
| `MISC 171` | CADDR (253) | 12.7 | 22 | 4817604 |
| `MISC 226` | NOT, NULL (342) | 12.11 | 23 | 4557243 |
| `MISC 153` | POPPDL-11 (231) | 12.12 | 32 | 2059392 |
| `MISC 411` | EQ (633) | 12.11 | 39 | 1000226 |
| `MISC 343` | %P-CONTENTS-OFFSET (527) | 12.12 | 43 | 509239 |
| `MISC 264` | MEMQ (410) | 12.11 | 48 | 233235 |
| `MISC 146` | POPPDL-2 (222) | 12.12 | 53 | 22916 |
| `MISC 148` | POPPDL-4 (224) | 12.12 | 54 | 22800 |
| `MISC 292` | %P-DATA-TYPE (444) | 12.12 | 56 | 15699 |
| `MISC 227` | ATOM (343) | 12.11 | 72 | 2162 |
| `QICDR CDR` | CDR | 12.6 | 80 | 1493 |
| `QICDDR CDDR` | CDDR | 12.6 | 112 | 288 |
| `QIND3 SET-ZERO` | SET-ZERO | 12.9 | 131 | 157 |
| `QICDAR CDAR` | CDAR | 12.6 | 134 | 150 |
| `QIND3 PUSH-E` | PUSH-E | 12.9 | 182 | 48 |
| `QIND2 SETE-CDDR` | SETE-CDDR | 12.8 | 186 | 44 |
| `QIND4 PUSH-CDR-STORE-CAR-IF-CONS` | PUSH-CDR-STORE-CAR-IF-CONS | 12.10 | 211 | 19 |

The MISC rows are the data-movement, list and predicate rows among the
40 most executed MISC rows, with ATOM added. The rows of these kinds
left out are listed in 12.13.

### 12.2 Shared definitions

**`NIL` and `T`.** `NIL` is the typed pointer `A-V-NIL` and `T` the
typed pointer `A-V-TRUE`, constants of the booted world that the boot
contract supplies (`docs/state-contract.md` section 1.2, A 142-145). An
operation that returns `T` or `NIL` sets `t` to that typed pointer, CDR
code 0 (`XTRUE`, uc-macrocode 612; `XFALSE`, uc-fctns 99).

**Same object.** "`a` is `b`" compares bits 0-29 of the two words (the
typed pointers); CDR codes never take part.

**Error modes.** The CAR and CDR of a symbol or a number depend on four
2-bit fields of `%MODE-FLAGS` (`M-FLAGS`, `docs/state-contract.md`
section 1.1, M 26; `frame.json` `m_flags_fields`; uc-parameters
439-456): car-of-symbol mode in bits 1-2, car-of-number mode in bits
3-4, cdr-of-symbol mode in bits 5-6, cdr-of-number mode in bits 7-8.
The microcode's initial values are 1, 0, 1, 0 (uc-parameters 487-490),
and the guest changes them with `SET-ERROR-MODE` (`sys/sys/qmisc.lisp`
52-59). A step reads them from the state each time; it never assumes
the initial values.

**Typed read with location.** A typed read (section 1) returns a word.
The CDR step (12.4), PUSH-E (12.9) and %P-CONTENTS-OFFSET (12.12) also
need its **location**: the address the word was read from, which after a
forward is not the address the read started at. The microcode keeps it
in `VMA`, whose pointer each forward replaces while its data type is
kept (`TRANS-INVZ` and `TRANS-BFWD`, `sys/ucadr/uc-transporter.lisp`
238-245 and 258-268). The funnel's typed read (`include/lm/mem.h`)
reports the location with the word: the address of the word returned,
after the last forward it followed by the `forward_addresses` rule. No
operation below follows a forward itself.

**Argument-type trap.** A step that meets an object it cannot take traps
with the error-table entry `ARGTYP` whose arguments are `CONS M-T T CAR
CAR` (the CAR step) or `CONS M-T T CDR CDR` (the CDR step) (uc-fctns 26,
36, 39, 43, 70, 83, 86, 89). At the trap `t` is the object (its typed
pointer), `pc` is past the instruction, and `sp` and memory are as the
instruction has left them so far: a fetch pop, a MISC argument pop and
an earlier step have taken effect. The **restart** is the error-table
restart the entry names (`RESTART CAR` and `RESTART CDR`, at I-memory
3027 and 3045 decimal in `ucode.json`, just before the steps' entry
points): the error handler leaves a replacement object in `t` (it writes
the saved `M-T`), the step runs again from its type dispatch on that
`t`, and the instruction then continues with its remaining steps and
its delivery.

**Transport trap in a step.** A `TRANS-TRAP` in a step's typed read runs
the protocol of section 4.1 (two words pushed, the trap, a restart with
a replacement word used as read), with `t` holding the step's input at
the trap.

**Continuations.** A trap inside an instruction switches to the error
handler's stack group, and a restart resumes the instruction where it
trapped. On the CADR what survives the switch is the micro-stack and
the registers the stack group saves (`SG-AC-*` and the saved `VMA`,
`SG-SAVED-VMA`, `sg.json` `saved_state`). The runtime keeps nothing in host locals
across a trap: each trap site hands the trap package (design 8.3) a
**continuation**, made of the row, the next step and the live values
under the names of the CADR registers that hold them, and the trap
package saves and restores those values with the stack group as the
CADR does. These registers are therefore live state at these sites
(`docs/state-contract.md` open decision D1; 12.15, U10). The error
handler also reads some of them for its message (the error table's
`DEFAULT-ARG-LOCATIONS` annotations).

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| CAR to CDDR | any step | the trapped step, the rest of 12.6's steps, the delivery | `t` |
| CADDR, CADDDR | any step | the trapped step, the rest, the delivery | `t`; `M-A` the argument (uc-fctns 282-286, 482-487) |
| SETE-CDR, SETE-CDDR | any step | the trapped step, the rest, the store | `t` |
| MEMQ | the CAR-and-CDR step | that step, then the comparison of 12.11 | `t`; `M-C` the item `x`; `M-D` the link; `M-B` the list as popped (uc-fctns 2143-2154) |
| PUSH-CDR-STORE-CAR-IF-CONS | the CAR-and-CDR step | that step, the push, the store | `t` |
| %P-CONTENTS-OFFSET | the read of step 1 | step 2 | `M-B` the offset; `VMA` the location `L` of step 1 (uc-fctns 1700-1704) |

At a trap in either read of %P-CONTENTS-OFFSET, `t` is what the
previous instruction left: the operation sets it only at the end.
`BAD-CDR-CODE` names no restart; its argument `VMA`, the location `L`
with `t`'s data type, is handed over with it.

### 12.3 The CAR step

`QCAR` and its dispatches (uc-fctns 24-45; `CAR-PRE-DISPATCH` 148-179;
`CAR-SYM-DISPATCH` 231-236; `CAR-NUM-DISPATCH` 240-245). Input and
output are `t`. On the data type of `t`:

| Data type of `t` | Result |
|---|---|
| `DTP-LIST`, `DTP-LOCATIVE` | Typed read (`TRANSPORT`) at `pointer(t)`; `t` := the typed pointer of the word returned (uc-fctns 28-31) |
| `DTP-SYMBOL` | By the car-of-symbol mode. 1: `NIL` if `t` is `NIL`, else the argument-type trap. 2: `NIL`. 0 and 3: the argument-type trap |
| `DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-CHARACTER` | By the car-of-number mode. 1: `NIL`. 0, 2 and 3: the argument-type trap (mode 2 is "whatever it is" in the field's comment, uc-parameters 444-447, but its dispatch entry traps) |
| `DTP-INSTANCE` | Out of scope (12.13): the CADR sends the instance a message (`QCARCDR-INSTANCE`, uc-fctns 47-51). The runtime stops `UNIMPLEMENTED` |
| every other data type, and the unused codes | The argument-type trap |

The read's outcomes are the `TRANSPORT` column of `transport.json`: a
list cell holding an external-value-cell pointer or a one-Q, header or
body forward is followed to the word it names; `DTP-TRAP`, `DTP-FREE`
and new-space `DTP-NULL` take the transport trap; `DTP-GC-FORWARD`
halts; old space and `DTP-SELF-REF-POINTER` stop `UNIMPLEMENTED`
(section 1).

### 12.4 The CDR step

`QCDR` and its dispatches (uc-fctns 68-107; `CDR-PRE-DISPATCH` 184-215;
`CDR-CDR-DISPATCH` 222-227; `CDR-SYM-DISPATCH` 249-254;
`CDR-NUM-DISPATCH` 258-263). On the data type of `t`:

**`DTP-LIST`.** Two parts.

1. Typed read by `TRANSPORT-CDR` at `pointer(t)`, giving the word `w`
   and its location `L` (12.2). This access kind exists to find the CDR
   code, not the car: in new space it follows only header and body
   forwards, and returns every other word as it is without trapping,
   `DTP-NULL`, `DTP-TRAP`, `DTP-FREE`, external-value-cell pointers and
   one-Q forwards included (`transport.json` `actions` for
   `TRANSPORT-CDR`; `TRANS-OQF`, uc-transporter 252-256). In old space
   a one-Q or header forward stops `LM_MEM_NEEDS_TRANSPORT`.
   `DTP-GC-FORWARD` halts and `DTP-SELF-REF-POINTER` stops, as in
   section 1.
2. Dispatch on the CDR code of `w`:

| CDR code of `w` | Name | Result |
|---|---|---|
| 3 | `CDR-NEXT` | `t` keeps its data type and gets the pointer `L + 1`: the word after the car is the next cons, and nothing more is read. `t` := `(t & ~0x1FFFFFF) | (L + 1)`, with section 1's rule when `L + 1` does not fit in 25 bits (uc-fctns 79) |
| 2 | `CDR-NIL` | `t` := `NIL` (`CDR-IS-NIL`, uc-fctns 97-100) |
| 0 | `CDR-NORMAL` | Typed read (`TRANSPORT`) at `L + 1`; `t` := the typed pointer of the word returned. This read forwards and traps as the CAR step's does (`CDR-FULL-NODE`, uc-fctns 91-95) |
| 1 | `CDR-ERROR` | Trap `BAD-CDR-CODE` with the argument `VMA`, which is the location `L` with `t`'s data type. The entry names no restart. `t` is unchanged (uc-fctns 76-77) |

**`DTP-LOCATIVE`.** As the CAR step: a typed read (`TRANSPORT`) at
`pointer(t)`, `t` := its typed pointer. The cdr of a locative is the
contents of the cell it points to (the dispatch entry goes to the CAR
read, uc-fctns 198).

**`DTP-SYMBOL`.** By the cdr-of-symbol mode:

* 1: `NIL` if `t` is `NIL`, else the argument-type trap. 0: the trap.
* 2: `t` is unchanged, the symbol itself (`NIL` for `NIL`). The field's
  comment says mode 2 gives `NIL`, but the dispatch entry returns the
  symbol (uc-fctns 81-82, 252); the contract follows the microcode
  (12.15, U7).
* 3, the property list: `NIL` gives `NIL`. Any other symbol: `t` becomes
  a `DTP-LOCATIVE` whose pointer is `pointer(t) + 3` (the symbol's
  property-list cell; section 1's rule if the sum does not fit in 25
  bits) and the CDR step runs again on it, so `t` := the
  typed pointer of that cell's contents by a `TRANSPORT` read (`QCDPRP`,
  uc-fctns 103-107).

**`DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-CHARACTER`.** By the
cdr-of-number mode, as the CAR step's number row, with the CDR entry.

**`DTP-INSTANCE`.** Out of scope, as in the CAR step.

**Every other data type, and the unused codes.** The argument-type trap.

### 12.5 The CAR-and-CDR step

`CARCDR` (uc-fctns 111-128; the dispatch `SKIP-IF-LIST`, uc-parameters
1426-1459). Input `t`; output the car and the cdr of `t`. MEMQ and
PUSH-CDR-STORE-CAR-IF-CONS use it. On the data type of `t`:

* `DTP-LIST`: the car is the CAR step's result and the cdr the CDR
  step's, both on `t`. The microcode reads the cell once: when the
  `TRANSPORT` read followed no forward it takes the CDR code from the
  word read, and otherwise it runs the whole CDR step (uc-fctns
  113-121). Both give the result above, since a word the `TRANSPORT`
  read returns without forwarding is one that `TRANSPORT-CDR` returns
  too. One case differs: when the car read takes the transport trap
  before following any forward and is restarted, the cdr is taken from
  the CDR code of the replacement word, by the table of 12.4 with `L` =
  `pointer(t)` (the replacement is in the register the CDR code is read
  from, and the location is unchanged; 12.15, U11). The read allows a
  sequence break
  (`CHECK-PAGE-READ-SEQUENCE-BREAK`, uc-parameters 250-251; 12.15, U8).
* `DTP-GC-FORWARD`, `DTP-EXTERNAL-VALUE-CELL-POINTER`,
  `DTP-ONE-Q-FORWARD`, `DTP-HEADER-FORWARD`, `DTP-BODY-FORWARD`,
  `DTP-SELF-REF-POINTER` and the unused codes: the microcode halts
  (`ILLOP`); the runtime stops with a report.
* Every other data type (`CARCDR-NOT-LIST`, uc-fctns 123-128): push `t`
  as a whole word (a raw push, CDR code 0, `sp` + 1), run the CAR step
  on `t` and keep the car, pop the pushed word back into `t`, then run
  the CDR step on it. An argument-type trap in the car part therefore
  finds the extra word on the stack; one in the cdr part does not.

### 12.6 CAR, CDR, CAAR, CADR, CDAR, CDDR (main opcodes)

`QICDDR` to `QICDAR` (uc-macrocode 370-401). Fetch by section 4 (the
dispatch `QADCM1`), run the steps below on `t` in the order given,
deliver by section 6:

| Row | Steps | Result |
|---|---|---|
| CAR | CAR | `(car x)` |
| CDR | CDR | `(cdr x)` |
| CAAR | CAR, CAR | `(car (car x))` |
| CADR | CDR, CAR | `(car (cdr x))` |
| CDAR | CAR, CDR | `(cdr (car x))` |
| CDDR | CDR, CDR | `(cdr (cdr x))` |

Stack effect: the fetch's (PDL-POP pops 1) and the delivery's. A trap in
a step stops the instruction before its delivery; the restart (12.2)
finishes the steps and delivers. After D-IGNORE or D-PDL, `t` is the
result; D-LAST and D-RETURN leave it to S2.7 (sections 6.4, 6.5).

### 12.7 CADDR and CADDDR (MISC 171 and 183)

`XCADDR` (uc-fctns 484-487) and `XCADDDR` (284-290). Pop the argument (a
raw pop within section 1's bound); `t` := its typed pointer. CADDR runs
the steps CDR, CDR, CAR; CADDDR runs CDR, CDR, CDR, CAR. Deliver `t` by
section 6.6. Stack effect: pops 1, then the delivery's. Traps: the
steps', with the argument handed over as `M-A` (12.2).

### 12.8 SETE-CDR and SETE-CDDR (ND2)

`QISCDR` and `QISCDDR` (uc-macrocode 618-622; `QCDDR`, uc-fctns 312).
Fetch by section 4, run CDR (SETE-CDR) or CDR, CDR (SETE-CDDR), then
store `t` to the same address by section 5 (`STOCYC`, which locates the
address again from the instruction through `QADCM2`). There is no
delivery: an ND2 instruction has no destination field. `t` after is
section 5's: for a FEF slot the stored typed pointer; for a local or an
argument the result, which has CDR code 0, so the slot is written with
CDR code 0. A PDL-POP operand pops in the fetch, and the store then
reaches register 7 and stops as section 5 says. After a step's restart
(12.2) the store follows.

### 12.9 SET-NIL, SET-ZERO and PUSH-E (ND3)

**SET-NIL and SET-ZERO** (`QISETN`, `QISETZ`, uc-macrocode 639-643). No
fetch. `t` := `NIL` (SET-NIL) or `DTP-FIX` 0 with CDR code 0
(SET-ZERO), then `t` is stored to the instruction's address by section
5, whose table gives `t` after and the traps.

**PUSH-E** (`QIPSHE`, uc-macrocode 635-637; the dispatch `QADCM3`,
179-192; `QEAFE` 222-231; `QVMALCL` and `QVMAARG` 337-364). Pushes a
locative to the instruction's address without reading through it as a
fetch would. `t` is unchanged and there is no delivery. By the register
field:

* 0-3 (FEF): typed read by `TRANSPORT-WRITE` at `pointer(word at ap) +
  index` (section 4.1's address). It follows every forward and does not
  trap on `DTP-NULL`, `DTP-TRAP` or `DTP-FREE` (`transport.json`). Push
  a word with CDR code `CDR-NEXT`, data type `DTP-LOCATIVE` and as
  pointer the read's location (12.2). For a special variable's FEF slot
  this is a locative to its value cell, bound or not.
* 5 (LOCAL) and 6 (ARG): push a word with CDR code `CDR-NEXT`, data
  type `DTP-LOCATIVE` and as pointer the slot's address by section 4.3
  or 4.4; nothing is read. Then set bit 15 (`%%LP-ENS-UNSAFE-REST-ARG`,
  `frame.json`) of the entry-state word at `ap - 1`, by a raw read and
  write that keep its other bits; the bit records that a pointer into
  the frame exists. Section 4.3's D7 rule applies to LOCAL.
* 4 and 7: trap `ILLEGAL-INSTRUCTION` (the error-table entry after the
  dispatch, uc-macrocode 637), with no restart and nothing pushed.

Stack effect: pushes 1, except at the trap.

### 12.10 PUSH-NUMBER and PUSH-CDR-STORE-CAR-IF-CONS (ND4)

**PUSH-NUMBER** (uc-macrocode 452-456). No fetch. Let `n` be bits 0-8
of `raw` (`M-INST-ADR`, 0 to 777). Push the word with CDR code
`CDR-NEXT`, data type `DTP-FIX` and pointer `n`, and set `t` to that
same word, CDR code bits included: `t` = `(3 << 30) | (DTP-FIX << 25) |
n`. It is the one row here that leaves CDR code bits in `t`; section 7's
tests ignore them. Stack effect: pushes 1.

**PUSH-CDR-STORE-CAR-IF-CONS** (uc-macrocode 762-775). No fetch.

1. Pop the word at `sp`; `t` := its typed pointer.
2. If its data type is not `DTP-LIST`: `t` := `NIL`, and the instruction
   ends.
3. Otherwise run the CAR-and-CDR step (12.5) on `t`. Push the cdr as a
   whole word, CDR code 0 (not `CDR-NEXT`: the push copies the result
   register as it is). `t` := the car, and `t` is stored to the
   instruction's address by section 5.
4. `t` := `T`.

Stack effect: pops 1, and pushes 1 when the popped word is a list. The
push comes before the store, so a store that stops (register 4 or 7,
section 5) leaves the cdr pushed.

### 12.11 Predicates: EQ, NOT, ATOM and MEMQ

**EQ, ND2** (`QIEQ`, uc-macrocode 608-613). Fetch by section 4, then pop
the word at `sp`; `t` := `T` if `t` is the popped word, else `NIL`. No
delivery. Stack effect: pops 1, and 1 more when the operand is PDL-POP
(the fetch pops first, so `EQ PDL-POP` compares the top two words).

**EQ, MISC 411** (`XMEQ`, uc-macrocode 605-613). Pop the second
argument, then the first; `t` := `T` if they are the same object, else
`NIL`; deliver by 6.6. Pops 2.

**NOT and NULL, MISC 226** (`XNOT`, uc-fctns 1983-1986). Pop the
argument; `t` := `T` if it is `NIL`, else `NIL`; deliver. Pops 1.

**ATOM, MISC 227** (`XATOM`, uc-fctns 1988-1991; `SKIP-IF-ATOM`,
uc-parameters 1351-1385). Pop the argument; on its data type,
`DTP-LIST` gives `NIL` and the atom types of section 7 give `T`; every
other data type and the unused codes halt the microcode (`ILLOP`), and
the runtime stops with a report. Deliver. Pops 1.

**MEMQ, MISC 264** (`XMEMQ`, uc-fctns 2143-2154). Arguments `(X LIST)`.
Pop `LIST` into `t`, then `X` into `x`, both as typed pointers. Then
repeat:

1. If `t` is `NIL`, the result is `NIL`.
2. `link` := `t`; run the CAR-and-CDR step on `t`; `t` := the cdr.
3. If the car is `x`, the result is `link`.

Deliver the result. Pops 2. A list that ends in an atom other than `NIL`
takes that atom into the CAR-and-CDR step, whose CAR step traps or not
by the error modes.

**MEMQ's yield point.** A circular list never ends the loop, and the
guest controls the list, so the loop has a yield point that keeps a
slice bounded (design.md section 11). Each iteration charges one unit of
the CPU budget. Before step 2, when the budget is spent or an event is
pending, the instruction yields: it pushes `x`, then `t` (raw pushes,
CDR code `CDR-NEXT`, within open decision D6), sets `pc` back to the
MEMQ halfword, and ends the slice without retiring the instruction.
Running it again walks on from the tail `t`; the result is the same,
since MEMQ of a tail that holds `x` returns the same link and MEMQ of
one that does not returns `NIL`. The CADR's corresponding point is the
sequence break its CAR-and-CDR read allows (12.5; 12.15, U8).

### 12.12 POPPDL-n, %P-CONTENTS-OFFSET and %P-DATA-TYPE

**POPPDL-2, POPPDL-4 and POPPDL-11, MISC 146, 148 and 153** (`XPOPIP`
to `XPOPIP-1`, uc-call-return 2795-2824; `POP-OPEN-CALL` 2901-2908).
The count `n` is the low four bits of the misc number, which is the
name's suffix read in octal (2, 4, and 11 octal = 9). `sp` := `sp - n`,
within section 1's bound. Then, while `sp < ipmark`, flush the open
call block at `ipmark`: if `ap` equals `ipmark`, trap
`ILLEGAL-INSTRUCTION` (no restart; `sp` already lowered); otherwise
`ipmark` := `ipmark` minus the field `%%LP-CLS-DELTA-TO-OPEN-BLOCK`
(bits 8-15) of the call-state word at `ipmark - 3` (`%LP-CALL-STATE`,
`frame.json`), read raw. The call-state word is guest-writable, so the
runtime checks each new `ipmark`: it must be below the old one and at
or above `ap`, else the runtime stops with a report. This bounds the
loop and every call-state read; the compiler's blocks always satisfy
it (a block is opened above the frame and above the block before it),
while the CADR would follow any delta around its PDL buffer. The
popped words are not examined. `t` is unchanged, and the delivery of
6.6 delivers it as it is, CDR code bits included: after PUSH-NUMBER
they are `CDR-NEXT`, so a POPPDL with D-RETURN would hand `lm_return` a
`t` that does not meet 6.4's precondition (12.15, Q3).

**%P-CONTENTS-OFFSET, MISC 343** (`XOMR` and `XOMR0`, uc-fctns
1695-1704). Arguments `(POINTER OFFSET)`. Pop the offset `o`, then the
pointer `p`, as whole words with no type check.

1. Typed read by `TRANSPORT-HEADER` at `pointer(p)`. It follows header
   and body forwards, takes the transport trap of 4.1 on `DTP-TRAP`,
   `DTP-FREE` and new-space `DTP-NULL`, and halts on a new-space
   external-value-cell pointer or one-Q forward (`transport.json`
   `actions`). Keep its location `L`.
2. Typed read (`TRANSPORT`) at `(L + pointer(o)) mod 2^25`; `t` := the
   typed pointer of the word returned. The sum wraps, unlike section 1's
   rule: the CADR adds the two whole words (uc-fctns 1705), and System
   100 passes negative offsets, which reach the word before `L`
   (`(%P-CONTENTS-OFFSET x -1)`, `sys/sys/eval.lisp` 1417 and 2262).
   The 25-bit result goes to the funnel, which maps it as it maps any
   pointer (`transport.json` `direct_addresses`; 12.15, U9).

Deliver. Pops 2.

**%P-DATA-TYPE, MISC 292** (`XPDATP` and `XPDAT1`, uc-fctns 1638-1646).
Pop the argument `p` (whole word, no type check). Raw read at
`pointer(p)`: there is no transport dispatch, so a forward or a
`DTP-NULL` there is neither followed nor trapped on. `t` := the word
with CDR code 0, data type `DTP-FIX` and as pointer the data type of the
word read (bits 25-29, 0 to 37). Deliver. Pops 1.

### 12.13 Out of scope

* **CAR or CDR of an instance.** The CADR sends the instance a message
  (`INSTANCE-INVOKE-1`, uc-fctns 47-51), which needs the call package
  (S2.7) and instance invocation (`TODO.md`). The runtime stops
  `UNIMPLEMENTED` naming the row.
* **`QIND4 PUSH-CDR-IF-CAR-EQUAL`** (uc-macrocode 742-760; one
  execution in S0.11) calls `EQUAL` (`XEQUAL`), a structural comparison
  specified with the `EQUAL` row (`TODO.md`). It stays `unverified`.
* **Pointer and byte subprimitives** among the 40 most executed MISC
  rows, `%POINTER-DIFFERENCE`, `%MAKE-POINTER-OFFSET` and `%P-LDB`,
  compute on pointer fields or bytes rather than move data; they belong
  with the arithmetic and logic of S2.5.
* **Old space.** Every `LM_MEM_NEEDS_TRANSPORT` above waits for the
  collector (S3).
* **The other ND rows.** BIND-NIL, BIND-POP and the obsolete BIND are
  S2.8; SETE-1+, SETE-1- and the ND1 rows are S2.5; the stack-closure
  rows of ND4 belong to the stack-closure work.
* **Other MISC rows of these kinds** (`M-CAR`, `M-CDR`, the other CxR
  forms, `SYMBOLP`, `%DATA-TYPE` and the like) are outside the 40 most
  executed MISC rows and stay `unverified`. Their microcode reuses the
  steps above, so each is a short row to add.

### 12.14 Worked examples

The values are invented. The state is section 8's (`ap` 5000, local
block origin 3, `sp` 5010 holding `FIX 7/NEXT`, `t` `FIX 1`), with the
error modes at their initial values, `NIL` = `SYMBOL 2000` and `T` =
`SYMBOL 2005`. Memory holds the CDR-coded list `(1 2 3)` at 100000 (the
words `FIX 1/NEXT`, `FIX 2/NEXT`, `FIX 3/NIL`) and a full node at 200000
(`FIX 7` with CDR code 0, then `LIST 100000`). The local at 5003
(`LOCAL|0`) holds `LIST 100000`.

**E18. CAR.** `CAR D-PDL LOCAL|0`. Fetch: `t` = `LIST 100000`. CAR: the
word at 100000 is `FIX 1/NEXT`, so `t` = `FIX 1`. Push: the word at 5011
= `FIX 1/NEXT`, `sp` = 5011.

**E19. CDR, CDR-NEXT.** `CDR D-IGNORE LOCAL|0`. The word at 100000 has
CDR code 3: `t` = `LIST 100001`; 100001 is not read.

**E20. CDDR, CDR-NIL.** `CDDR D-IGNORE LOCAL|0`: the first CDR gives
`LIST 100001`, the second `LIST 100002`. A CDR of that finds CDR code 2
and gives `NIL`.

**E21. CDR, CDR-NORMAL.** CDR with `t` = `LIST 200000`: the word there
has CDR code 0, so the word at 200001 is read: `t` = `LIST 100000`.

**E22. Forwarded cell.** The word at 100001 is `HEADER-FORWARD 300000`;
300000 holds `FIX 2` (CDR code 0) and 300001 holds `LIST 400100`. CAR of
`LIST 100001`: the `TRANSPORT` read follows the forward, `t` = `FIX 2`.
CDR of `LIST 100001`: `TRANSPORT-CDR` follows it too, `L` = 300000, CDR
code 0, so 300001 is read: `t` = `LIST 400100`. CDR of `LIST 100000`
still gives `LIST 100001`, because the word at 100000 is not forwarded.

**E23. One-Q forward in a cell.** The word at 100000 is `ONE-Q-FORWARD
500000/NEXT`, and 500000 holds `FIX 9`. CAR of `LIST 100000` = `FIX 9`
(followed). CDR of `LIST 100000` = `LIST 100001`: `TRANSPORT-CDR`
returns the forward itself, whose CDR code is 3.

**E24. CAR of NIL and of a number.** CAR with `t` = `SYMBOL 2000` gives
`NIL` (car-of-symbol mode 1). CAR with `t` = `FIX 5` traps `ARGTYP`
(car-of-number mode 0) with `t` = `FIX 5` and `pc` past the
instruction. If the error handler proceeds with `LIST 100000` in `t`,
the CAR step runs again, `t` = `FIX 1`, and the delivery runs.

**E25. CDR-ERROR.** CDR of `LIST 600000`, whose word has CDR code 1:
trap `BAD-CDR-CODE` with `VMA` = `LIST 600000`; `t` is unchanged.

**E26. SETE-CDR.** `SETE-CDR LOCAL|0`: the fetch gives `LIST 100000`,
CDR gives `LIST 100001`, and the word at 5003 becomes `LIST 100001`
with CDR code 0; `t` = `LIST 100001`, `sp` = 5010.

**E27. EQ.** `EQ LOCAL|0` with the word at 5010 `LIST 100000/NEXT`:
the fetch gives `LIST 100000`, the pop gives the same typed pointer
(`sp` 5007): `t` = `SYMBOL 2005`.

**E28. PUSH-NUMBER.** `PUSH-NUMBER 12`: the word at 5011 =
`FIX 12/NEXT`, `sp` = 5011, `t` = `FIX 12/NEXT`.

**E29. PUSH-E.** `PUSH-E LOCAL|2`: the word at 5011 = `LOCATIVE
5005/NEXT`, `sp` = 5011; bit 15 of the word at 4777 is set; `t` stays
`FIX 1`.

**E30. MEMQ.** The item `FIX 3/NEXT` was pushed at 5011 and the list
`LIST 100000/NEXT` at 5012 (`sp` 5012). `MEMQ` with D-IGNORE pops both
(`sp` 5010) and walks the links `LIST 100000` (car `FIX 1`), `LIST
100001` (car `FIX 2`) and `LIST 100002` (car `FIX 3`, the item): `t` =
`LIST 100002`.

**E31. POPPDL-4.** `sp` = 5020 and `ipmark` = 5016, an open block whose
call-state word at 5013 has the delta field 16. POPPDL-4: `sp` = 5014,
which is below 5016, so the block is flushed: `ipmark` = 5016 - 16 =
5000 = `ap`. `sp` is not below 5000, so the loop ends.

**E32. %P-CONTENTS-OFFSET.** Arguments `ARRAY-POINTER 700000` and
`FIX 2`. The word at 700000 is an array header, which the
`TRANSPORT-HEADER` read returns, so `L` = 700000; the word at 700002 is
`FIX 44`: `t` = `FIX 44`.

**E33. %P-DATA-TYPE.** Argument `LOCATIVE 300100`, whose word is
`NULL 300077`: `t` = `FIX 1`, the data-type code of `DTP-NULL`; nothing
traps.

### 12.15 Unverified points and open questions

* **U7. CDR of a symbol in cdr-of-symbol mode 2.** The microcode returns
  the symbol, while its field comment says `NIL`. Only a guest that has
  called `SET-ERROR-MODE` reaches it. Experiment: a fixture with that
  mode taking the CDR of a symbol other than `NIL`, in the reference.
  Default: the microcode's reading.
* **U8. Sequence breaks inside a step.** The CAR-and-CDR step's read is
  a point where the CADR takes a pending sequence break inside the
  instruction (MEMQ, PUSH-CDR-STORE-CAR-IF-CONS). The runtime takes
  sequence breaks at instruction boundaries only, so a request pending
  during a long MEMQ is taken after it. Experiment: the lockstep with a
  sequence-break request raised during a MEMQ over a long list; if the
  reference switches inside it, the comparison defines the equivalence
  (the same switch, at the next instruction boundary). Default:
  boundaries only. MEMQ's yield point (12.11) ends the slice at such a
  point without a switch inside the instruction; the stack then holds
  `x` and the tail rather than the popped arguments, which only an
  error handler examining `M-B` could tell apart.
* **U9. The width of the %P-CONTENTS-OFFSET wrap.** 12.12 wraps the sum
  modulo 2^25 and lets the funnel map the result; the CADR's map reads
  fewer address bits, so a sum that differs only above them reaches the
  same word on both. Experiment: the lockstep over the interpreter's
  special binding (`sys/sys/eval.lisp` 1417), whose offset is -1.
  Default: modulo 2^25.
* **U10. Registers at a trap.** The continuations of 12.2 make `M-A`,
  `M-B`, `M-C`, `M-D` and the saved `VMA` live across a trap at the
  sites listed; whether anything else depends on them is open decision
  D1 of the state contract. Experiment: the lockstep over fixtures that
  trap in CADDR, MEMQ and %P-CONTENTS-OFFSET and are proceeded, comparing
  the saved stack-group words and the results. Default: save and
  restore the values listed.
* **U11. A transport trap in the CAR-and-CDR step's read.** 12.5 takes
  the cdr from the replacement word's CDR code after a restart in the
  car read when no forward had been followed, reading the microcode:
  the replacement is restored into the register the CDR code comes from
  (`sys/ucadr/uc-transporter.lisp` 143-151) and the location test then
  passes (uc-fctns 116). Experiment: a fixture whose MEMQ list has an
  unbound marker (`DTP-NULL`) as a car, proceeded in the reference.
  Default: the microcode's reading.
* **Q3. CDR code bits in `t` at a return.** PUSH-NUMBER leaves
  `CDR-NEXT` bits in `t` and POPPDL delivers `t` unchanged, so
  `POPPDL-n D-RETURN` after PUSH-NUMBER would reach `lm_return` with
  bits 6.4 requires to be zero. The compiler is not known to emit that
  sequence. S2.7 decides whether `lm_return` masks them; until then the
  runtime stops with a report there.
