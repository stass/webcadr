# Instruction contract: operand fetch, destination delivery and branches

This contract fixes, for every macroinstruction that carries a source
address or a destination, what the operand fetch reads and changes, what
delivery to each destination changes, and the order of the phases
(design.md section 6); and for the branches, which carry neither, what
they test and where they go (section 11). It is written for the implementer of the T0
interpreter, who works from it and the profile tables alone; every
statement cites the System 100 microcode or compiler it comes from.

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
Section 11 gives the branches themselves (S2.6). The other
operations (CAR, arithmetic, calls, binding) are later packages; where a destination hands over to the call and return
package, the contract stops at that interface and says "S2.7".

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
`QIBRN` rows, `BR` to `BR-ILL-7` (section 11). CAR to CAAR, ND1 and ND2
fetch by section 4, MISC and AREFI deliver by section 6, and SET-NIL and
SET-ZERO store by section 5; they get their rows with their operations.

Two ND3 address paths are not section 4 and are left to their
operations' rows: `PUSH-E` computes a locative to the address without
reading through it as section 4 does (dispatch `QADCM3`, uc-macrocode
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
