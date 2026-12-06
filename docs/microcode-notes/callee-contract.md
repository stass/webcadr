# Callee contract: activating a function that is not a FEF

Specifies no code: microcode 323 implements what it describes. The design.md references are to design.md at 52fa4de.

This contract fixes what call activation (`lm_call_activate`, design.md
section 5.3; docs/microcode-notes/instruction-contract.md section 14.4) does for every
callee data type other than `DTP-FEF-POINTER`: the symbol's function
cell, the microcode entry, the closure and stack closure, the entity, the
instance and its method lookup, the select-method, the array called as a
function, the interpreted function, a number called as a function, and
the lexpr and fexpr calls that any of them may receive. It also fixes the
`MAKE-STACK-CLOSURE` instruction and the `%SET-SELF-MAPPING-TABLE` misc
instruction, which build the state these calls read, the three misc
instructions that reach a stack closure's variables through the
`LEXICAL-ENVIRONMENT` its call binds (4.3), and the two
amendments to sections 14.4 and 14.8 that non-FEF frames need. It is
written for the implementer of the T0 interpreter, who works from it, the
instruction contract and the profile tables alone.

Citations follow the instruction contract's conventions (its
introduction): `uc-call-return` is `sys/ucadr/uc-call-return.lisp`,
`uc-parameters`, `uc-macrocode`, `uc-array`, `uc-fctns` and
`uc-stack-closure` likewise, `qcom` is `sys/cold/qcom.lisp` and `coldut`
`sys/cold/coldut.lisp`. Numbers are octal unless marked decimal; bit
positions and sizes are decimal, as in the instruction contract. `s` is
the new frame (the word at `ipmark` when activation starts), `r` the
number of arguments and `fn` the word at `s`, as in 14.4 step 1. CDR codes
are named: `CDR-NORMAL` 0, `CDR-ERROR` 1, `CDR-NIL` 2, `CDR-NEXT` 3.
"Bits 30-31" of a word are its CDR code; its typed pointer is bits 0-29.
Error-table entries are `strata/ucode.dl` `error_table` entries, by address.

## 1. Shared steps

### 1.1 The dispatch

14.4 step 2 dispatches on the data type of `fn` (`D-QMRCL`,
uc-parameters 1477-1509). The CADR runs the leave of 14.4 step 3 (`QLLV`)
before the target for every entry that does not inhibit it. This contract
replaces the stop of 14.4 step 2 with the following table; FEF and the
halting types keep 14.4's rows.

| Data type | Leave first | Target | Section |
|---|---|---|---|
| `DTP-SYMBOL` | no | `QMRCL1` | 2 |
| `DTP-U-ENTRY` | yes | `QME1` | 3 |
| `DTP-CLOSURE`, `DTP-STACK-CLOSURE` | yes | `QCLS` | 4 |
| `DTP-ENTITY` | yes | `CALL-ENTITY` | 5 |
| `DTP-INSTANCE` | yes | `CALL-INSTANCE` | 6 |
| `DTP-SELECT-METHOD` | yes | `CALL-SELECT-METHOD` | 7 |
| `DTP-ARRAY-POINTER` | no | `QARYR` | 8 |
| `DTP-LIST`, `DTP-LOCATIVE` | yes | `INTP1` | 9 |
| `DTP-FIX`, `DTP-EXTENDED-NUMBER`, `DTP-SMALL-FLONUM`, `DTP-CHARACTER` | yes | `NUMBER-CALLED-AS-FUNCTION` | 10 |
| `DTP-STACK-GROUP` | yes | `SG-CALL` | stack-group contract 8.3 (`lm_sg_call`) |

**The leave** is 14.4 step 3, with one amendment (section 12.1).

**Redispatch.** Several targets end by dispatching again on a new
function word `g` (`QCLS2`, `CSM-6`, `QME2`, uc-call-return 399-401,
505-509, 705-709). The redispatch is `D-QMRCL` with I-ARG 1 and no leave:
the caller was left already, or the target never leaves it. The FEF row
then continues at 14.4 step 4, and `ap` := `s` there is the same frame.
A redispatch reaching a type whose row says "stop" stops as that row
does. Every dispatch therefore carries two facts: its I-ARG `ia` (0
from 14.4's dispatch and from 9 step 6, 1 from a redispatch) and its
leave (14.4 step 3's, 9 step 6's, or none). A symbol (section 2) passes
on the facts of the dispatch that reached it.

**The bound on an activation.** Redispatch chains, closure and instance
binding lists, select-method lists and hash probes are walked over
guest memory, and the CADR loops on a cycle in any of them (`CARCDR`
takes sequence breaks, but the runtime takes them only between
instructions, instruction contract 12.15). Every step of those walks
reads guest memory through the funnel, so the work budget of
instruction contract 3.2 bounds them: an activation is part of the
instruction that makes it, its reads add to that instruction's one
count, and the funnel's `LM_MEM_WORK_LIMIT` stops it with 3.2's
report (CE1). Section 4.2's walk is bounded the same way.

**Replacing the function word.** Where a step says "replace the slot
with `g`", the word at `s` := bits 30-31 of the word at `s` with the
typed pointer of `g` (`SELECTIVE-DEPOSIT ... Q-ALL-BUT-TYPED-POINTER`,
uc-call-return 506, 706), and the redispatch is on that word. Section 2
stores the whole word instead, as it says.

### 1.2 Finishing the frame

`FINISH-ENTERED-FRAME` (uc-call-return 95-106), called "finish" below:

1. `ap` := `s`.
2. The entry state at `s - 1` := `FIX` with `r mod 100` in
   `%%LP-ENS-NUM-ARGS-SUPPLIED` (8, 6), bit 16 (`%%LP-ENS-LCTYP`) kept
   from the word there, every other bit 0.

`ipmark` is already `s`. Finish is idempotent: section 5 runs it twice
(once at `CALL-ENTITY`, once at `QCLS`) with the same result. The FEF
entry of 14.4 step 4 rewrites the entry state again as 14.5 and 14.6
say.

### 1.3 Closure bindings

A closure, entity or instance call binds cells for the callee before it
is entered; the CADR marks these bindings with
`%%SPECPDL-CLOSURE-BINDING` (bit 31 of the lower word,
docs/microcode-notes/instruction-contract.md 15.2 and 15.10). They join the callee's
binding block, which its return pops (14.8 step 4). Three forms:

* **`bind-cell(c, v)`** (`QBND4-CLOSURE`, uc-macrocode 674-720): 15.4
  steps A and B on cell `c` with new value `v`, except that the lower
  word has bit 31 set. Step A's read is the typed read with location by
  `TRANSPORT-NO-EVCP-READ-WRITE`; step B's overflow check, block-start
  bit, the two pushes and the store at `L` are 15.4's, but `t` is not
  changed and the store has no GC write test (`CHECK-PAGE-WRITE-BIND`,
  uc-call-return 216, 425). Before step B the caller compares (below);
  a match skips the bind. Step A dispatches on the word the caller has
  already read; it is not read twice.
* **`bind-variable(x, v)`** for the A-memory variables `SELF`,
  `SELF-MAPPING-TABLE` and `LEXICAL-ENVIRONMENT` (`BIND-SELF`,
  `BIND-SELF-MAP`, `BIND-LEXICAL-ENVIRONMENT`, uc-call-return 130-173,
  435-455): no read through memory. 15.4 step B1's overflow check (trap
  `PDL-OVERFLOW SPECIAL` at 776, 1014 and 1251 respectively); lower word
  := bits 0-29 of the variable's word with bit 31 set, and bit 30 set
  (and `qbbfl` set) if `qbbfl` was clear; raw write it at `sb + 1`; upper
  word `DTP-LOCATIVE` with the variable's virtual address (`strata/ucode.dl`
  `a_memory_virtual_address` plus its A-memory index, `A-MEMORY-LOCATION-NAMES`,
  `sys/cold/qcom.lisp` 967), CDR code 0, at `sb + 2`; `sb` := `sb + 2`; then
  the variable := the typed pointer of `v`.
* **`save-variable(x)`** for `%METHOD-SUBROUTINE-POINTER` and
  `%METHOD-SEARCH-POINTER` (section 5 only, uc-call-return 367-390): as
  `bind-variable` but with no overflow check and no block-start bit (the
  preceding `bind-variable` has set `qbbfl`), and the variable keeps its
  value. The microcode's overflow check leaves 23 decimal words of slack
  (15.2), so these four words cannot pass the special PDL's end; the
  runtime's raw writes still bound them as 15.2 says.

## 2. Symbol: the function cell

`QMRCL1` (uc-call-return 118-127). No leave yet.

1. Typed read by `TRANSPORT` of the word at `pointer(fn) + 2`, the
   function cell (`strata/objects.dl` `objects_cell`). A trap is the typed
   read's (an undefined function's cell holds `DTP-NULL`, which
   `TRANSPORT` traps on: section 13); `ap`, `ipmark` and the frame are as
   the D-LAST push or CALL0 left them.
2. The word at `s` := `g`, the whole word the read returned, CDR-code
   bits included. When `g` is a FEF, 14.7 step 1 sets `fef` from this
   word, CDR code included, so `fef` equals the word at `ap` after the
   entry, as docs/state-contract.md section 2 at tag macro-interpreter defines it (the oracle
   export takes `fef` from the word at `M-AP`); nothing reads `fef`'s
   CDR code, but a state comparison does.
3. Dispatch again on `g` with the I-ARG and the leave of the dispatch
   that reached the symbol (1.1): the CADR re-executes that dispatch
   instruction and the instruction after it (uc-call-return 122-126):
   `QLLV` after 14.4's dispatch, `MLLV` after 9 step 6, nothing after a
   redispatch. The table of 1.1 then decides whether that leave runs
   before the next target.

## 3. Microcode entry

`QME1`, `QME1A`, `QME2` (uc-call-return 705-753). This is how a Lisp
function implemented by a misc routine, such as `CAR` called through
`FUNCALL`, is reached: the cold load stores `DTP-U-ENTRY u` in the
function cell of each such symbol, `FIX (n - 200)` in word `u` of
`MICRO-CODE-ENTRY-AREA` for misc instruction `n`, and the `%ARGS-INFO`
word in word `u` of `MICRO-CODE-ENTRY-ARGS-INFO-AREA` (coldut 840-854).
`u` := `pointer(fn)`. The leave has run.

1. If `u` >= the pointer field of `%NUMBER-OF-MICRO-ENTRIES` (`A-AMCENT`,
   A 41, `A-MEMORY-LOCATION-NAMES`, `sys/cold/qcom.lisp` 970): trap
   `MICRO-CODE-ENTRY-OUT-OF-RANGE` (1476), the frame not entered. The
   trap's argument (`M-D`) is `u` in the pointer field with bits 25-31
   of `A-AMCENT` above it, `FIX u` for a fixnum count. `QME1` builds it
   by a byte extract whose bits outside the field come from the A
   operand, `A-AMCENT` (716; the same idiom boxes a pointer at
   uc-stack-closure 45), and compares it with the whole word (717);
   the bits above the pointer are equal on both sides, so the test is
   on the pointer fields alone. The boot sets the word to the typed
   pointer of virtual 1031 (boot contract B12), `FIX 541` in the
   release band (LOD2 of the release disk read at virtual 1031), so
   every `u` from 541 traps.
2. `me` := raw read of the word at `A-V-MICRO-CODE-ENTRY-AREA + u`. The
   error flags `e` := 0.
3. If `me` is not `DTP-FIX`, the function is no longer microcoded
   (`QME2`): replace the slot with `me` and redispatch (1.1).
4. `ai` := raw read of the word at `A-V-MICRO-CODE-ENTRY-ARGS-INFO-AREA
   + u`. `%%ARG-DESC-MIN-ARGS` (6, 6) of `ai` > `r` sets the too-few
   flag; `%%ARG-DESC-MAX-ARGS` (0, 6) < `r` sets the too-many flag (qcom
   530-531). No rest bit and no `%%LP-ENS-LCTYP` is consulted (the
   microcode says so, 733): a lexpr call passes its rest list as one
   argument.
5. `ap` := `s`; the entry state at `s - 1` := `FIX` with `r mod 100` in
   `%%LP-ENS-NUM-ARGS-SUPPLIED` and every other bit 0 (bit 16 is
   cleared, unlike 1.2).
6. `n` := `pointer(me) + 200`, the misc number. The CADR reads word
   `pointer(me)` of `MICRO-CODE-SYMBOL-AREA`, the microcode address of
   misc `n`'s routine, which is microcode data, not band data (qcom 226);
   the runtime does not read it. `n` must lie in 200 to 777 and be a
   misc row of the catalog; otherwise stop with a report (CE2).
7. If `M-TRAP-ON-CALLS` is set: trap `CALL-TRAP` (676), the frame
   entered; the error flags survive the trap as in 14.7 step 2.
8. If `e` is not 0: push `FIX e` and trap `FUNCTION-ENTRY` (3213), as
   14.7 step 4.
9. Run misc `n` as a function with destination `D-RETURN`,
   `lm_misc_apply(vm, n, r, D-RETURN)` (Dependencies): its arguments are
   the `r` words `s + 1` to `sp`, which it pops as the MISC instruction
   would; its value is `t`, and the delivery to `D-RETURN` is
   `lm_return(vm, t)` (`MISC-TO-RETURN`, 752): with `ap` = `ipmark` =
   `s`, the frame returns by its call state as 14.8 says.

## 4. Closures and stack closures

### 4.1 Calling a closure

`QCLS`, `QCLS1`, `QCLS1-LEXICAL-ENVIRONMENT` (uc-call-return 392-455).
A closure is a list `(function . bindings)` addressed by the closure's
pointer: `DTP-CLOSURE` points to one in the heap, `DTP-STACK-CLOSURE` to
one in a frame's local block (4.2). The leave has run.

1. Finish (1.2).
2. `(g, l)` := the CAR-and-CDR step (docs/microcode-notes/instruction-contract.md 12.5)
   of `DTP-LIST pointer(fn)`: one typed read of the first word; the CDR
   by its CDR code. Traps are 12.5's.
3. The word at `s` := the typed pointer of `g`, CDR code 0.
4. Bind (`QCLS1`), while `l` is not `NIL`:
   * `(a, l)` := CAR-and-CDR of `l`.
   * If `l` is now `NIL`, `a` is a lexical environment
     (`QCLS1-LEXICAL-ENVIRONMENT`): if `a` equals the typed pointer of
     `LEXICAL-ENVIRONMENT`, nothing; otherwise
     `bind-variable(LEXICAL-ENVIRONMENT, a)`. The loop ends.
   * Otherwise `a` is the cell to bind: `(b, l)` := CAR-and-CDR of `l`,
     and `v` := `DTP-EXTERNAL-VALUE-CELL-POINTER` with the pointer of
     `b`, CDR code 0. Step A of `bind-cell(pointer(a), v)`; if the typed
     pointer of the word read equals `v`, skip the bind (the cell is
     already forwarded there; uc-call-return 421); otherwise finish
     `bind-cell`.
5. Redispatch on `g` (1.1).

Every binding of step 4 precedes the callee's FEF entry, so the callee's
own special bindings (14.10) follow them in the same block.

**`t` during the call.** The CADR walks the list in `M-T`: `QCLS` sets
`M-T` to `DTP-LIST pointer(fn)` before step 2's `CARCDR`, and every
`CARCDR` of steps 2 and 4 takes its input from `M-T` and leaves the cdr
there (uc-call-return 393-394, 405-410; instruction contract 12.5). So `t`
:= `DTP-LIST pointer(fn)`, CDR code 0, when step 2 begins, and from
then on `t` is the input of the CAR-and-CDR step running, or, between
steps, the cdr the last one returned (`l`). A trap or stop therefore
shows: at step 2, `DTP-LIST pointer(fn)` (12.5: the step's input);
at either CAR-and-CDR step of step 4, the `l` that step started from;
at `bind-cell`'s read or its `PDL-OVERFLOW SPECIAL`, the `l` returned
by the CAR-and-CDR step that produced `b`;
at `bind-variable(LEXICAL-ENVIRONMENT)`'s overflow, `NIL`. `bind-cell`
and `bind-variable` do not change `t` (1.3). The loop ends only when
`l` is `NIL` (`POPJ-EQUAL M-T A-V-NIL`, 405, or the
`LEXICAL-ENVIRONMENT` case, which `l` = `NIL` selects), so `t` is `NIL`
at step 5: a trap of the redispatch (a symbol's function cell, 2 step
1) shows `NIL`, and a FEF entry then sets `t` as 14.5 and 14.6 say. An
entity (5) reaches step 1 with `t` as the caller left it; its steps 2
and 3 do not change it (uc-call-return 364-390).

### 4.2 MAKE-STACK-CLOSURE

Row `QIND4 MAKE-STACK-CLOSURE`: non-destination group 4, sub-opcode 2,
no operand fetch (uc-macrocode 440-449); `MAKE-STACK-CLOSURE`,
`MAKE-STACK-CLOSURE-VECTOR` (uc-stack-closure 498-640). `a` := the
instruction's bits 0-8 (register and displacement), a local-block index;
`lp` := `ap +` the local block origin of the entry state at `ap - 1`;
`fw` := the word at `ap`; `nloc` := `%%FEFHI-MS-LOCAL-BLOCK-LENGTH` of
the raw word at `pointer(fw) + %FEFHI-MISC`. Let `k` = `lp + a` and
`top` := `sp - 1`, the highest slot that survives the pop of step 1.
The CADR writes wherever the indexes point; the runtime checks each
write where it is made and stops with a report there (CE7):

* before step 1: `fw` is a FEF the decoder accepts, and `k` to `k + 3`
  lie in `lp` to `min(lp + nloc - 1, top)`;
* in step 5: `d` lies in `lp + 1` to `min(lp + nloc - 1, top)`, each
  slot the walk writes (`c`, then `c - 1` for the list head) lies above
  `k + 3`, and the walk ends within `nloc` elements;
* in step 6, when the vector was built before or is `T`: `k + 3` lies
  below `pointer(word at d) - 1`, or below `d` for `T`.

A trap of step 5's typed reads therefore comes after steps 1 to 3, as
on the CADR.

1. `f` := the typed pointer of a pop.
2. Set `%%LP-ENS-UNSAFE-REST-ARG` (15, 1) in the entry state at `ap - 1`:
   the frame is marked so that tail recursion does not flush it.
3. Push `DTP-STACK-CLOSURE` pointer `k`, CDR code 0 (the raw push of
   docs/microcode-notes/instruction-contract.md 6.3).
4. If the typed pointer of the word at `k` is not `NIL`, the closure was
   built before: done.
5. The frame's closure vector `cv` (`MAKE-STACK-CLOSURE-VECTOR`). Let `d`
   = `lp + nloc - 2`, the next-to-last local.
   * If the typed pointer of the word at `d` is not `NIL`, `cv` := it.
   * Otherwise set the unsafe bit again (no change), then `spec` := the
     typed read by `TRANSPORT` of the word at `pointer(fw) + pw - 2`,
     `pw` being `%%FEFH-PC-IN-WORDS` of the raw header at `pointer(fw)`.
   * If `spec` is `NIL`: the word at `d` := `A-V-TRUE` (the symbol `T`,
     the empty vector) and `cv` := `T`.
   * Otherwise `spec` is a CDR-coded list of fixnums. `ev` :=
     `DTP-EXTERNAL-VALUE-CELL-POINTER` pointer `ap`, `CDR-NEXT`; `o` :=
     `lp - ap - 1`; `c` := `d`; `q` := `pointer(spec)`. Repeat: `w` :=
     the typed read by `TRANSPORT` of the word at `q`, with location
     `q'`; `i` := bits 0-9 of `w`, plus `o` if bit 24 (`%%Q-BOXED-SIGN-BIT`,
     qcom 52; the compiler sets it, `sys/sys/qcp1.lisp` 568) of `w` is set (a local rather than an argument); `c` := `c - 1`; the
     word at `c` := `ev` with pointer `ap + 1 + i`; `q` := `q' + 1`; until
     the CDR code of `w` is `CDR-NIL`. Then the word at `d - 1` (the
     first written) gets CDR code `CDR-NIL`; the word at `c - 1` :=
     `DTP-LIST` pointer `ap`, CDR code 0; the word at `d` := `DTP-LIST`
     pointer `c`, CDR code 0, and `cv` := that word.
6. The word at `k` := typed pointer of `f`, `CDR-NEXT`; at `k + 1` :=
   `DTP-LIST` pointer `k + 2`, `CDR-NIL`; at `k + 2` := typed pointer of
   `cv`, `CDR-NORMAL`; at `k + 3` := typed pointer of
   `LEXICAL-ENVIRONMENT`, `CDR-ERROR`.

All the slot writes are raw (the CADR writes the PDL buffer, with no
write test). `t` is unchanged; `pc` advances by one. The closure so made
is the list `(f (cv . lexical-environment))`: calling it (4.1) binds
`LEXICAL-ENVIRONMENT` to the cons at `k + 2`.

`STACK-CLOSURE-DISCONNECT`, `STACK-CLOSURE-UNSHARE` and
`STACK-CLOSURE-DISCONNECT-FIRST` (never executed in the S0.11 run), the
copy of a returned stack closure and of a frame's environment (14.8 step
5), and the typed write's stack-closure check (instruction contract
section 5) copy closures into the heap; they are not specified here and
stop as their sections say (TODO.md).

### 4.3 Variables of a higher context

The compiler reaches a variable of an enclosing function from a lexical
closure's body through three misc instructions, which read the
environment a closure call binds (4.1) and the closure vector
`MAKE-STACK-CLOSURE` builds (4.2). They live here, beside those two,
because their whole contract is that layout. Conventions are those of
instruction contract section 16 (misc numbers decimal with the octal
`DEFMIC` number after them, `sys/cold/defmic.lisp` 59-61; delivery,
pops, typed reads and addresses as its 16.2; error-table entries by
address); `uc-stack-closure` 650-745 is the routine.

| Row | Routine | Arguments (last at `sp`) | Result |
|---|---|---|---|
| `MISC 192` (300) `%LOAD-FROM-HIGHER-CONTEXT` | `XLOAD-FROM-HIGHER-CONTEXT` (667-715) | `e` | the variable's value |
| `MISC 193` (301) `%LOCATE-IN-HIGHER-CONTEXT` | `XLOCATE-IN-HIGHER-CONTEXT` (659-663) | `e` | a locative to the variable's cell |
| `MISC 194` (302) `%STORE-IN-HIGHER-CONTEXT` | `XSTORE-IN-HIGHER-CONTEXT` (650-657) | `v`, `e` | `v` |

`e` names the variable: bits 12-23 are `n`, the number of contexts to
go up (0 is the closure's own environment), bits 0-11 are `i`, the
index in that context's vector (uc-stack-closure 669-672). No bit of
`e` is checked, its data type included (the compiler pushes a `FIX`).
An environment is a cons `(cv . outer)`: `cv` the closure vector (4.2
step 5: a CDR-coded list whose elements are external-value-cell
pointers to the creating frame's slots) and `outer` the environment the
creating frame ran in (4.2 step 6, the word at `k + 3`).

**The walk** (`XLOAD-FROM-HIGHER-CONTEXT`, shared by the three rows).
Every word it reads is used whatever its data type: nothing checks that
an environment is a list or that `cv` is a vector (4.2 can leave `cv` =
`T`, and an `n` past the outermost environment reaches `NIL`); the reads
go wherever the pointers lead, within the funnel's bounds.

1. `n` := bits 12-23 of the word at `sp`, read raw and not popped (673).
   `a` := the pointer (bits 0-24) of `LEXICAL-ENVIRONMENT` (A 131,
   `A-MEMORY-LOCATION-NAMES`, `sys/cold/qcom.lisp` 1038; 675), whatever its data type.
2. `n` times (676-683): `w` := the typed read by `TRANSPORT` of the word
   at `a + 1`, the second word of the cons, read without consulting the
   first word's CDR code ("we know it is a two-Q cons cell", 677); `a`
   := `pointer(w)`.
3. Pop `e`; `i` := bits 0-11 of `e` (689).
4. `cv` := the typed read by `TRANSPORT` of the word at `a` (688-690),
   the car of the environment reached.
5. `q` := `pointer(cv) + i` (692-694).
6. `w` := the typed read by `TRANSPORT` of the word at `q` (693,
   712-715), with `L` the location of the word it returns (the CADR's
   `VMA` after the dispatch): for an element 4.2 wrote, `w` is the
   variable's value and `L` its slot in the creating frame, reached
   through the external-value-cell pointer. After a restart from a
   `TRANS-TRAP` of this read, `w` is the replacement word and `L` the
   kept `VMA` (the table below).

The microcode reads the words of steps 2, 4 and 6 with `PDL-FETCH`
(733-745), which takes the word from the PDL buffer when the address is
in it and otherwise reads memory with `CHECK-PAGE-READ`, and then
dispatches `TRANSPORT` on the word: the funnel's typed read of the same
word, since the runtime's PDL is memory (state contract section 4), as
CE8 treats the same pattern. The sums of steps 2 and 5 are 25-bit
addresses by instruction contract 16.2's rule: a sum that does not fit
stops (instruction contract section 1). The CADR keeps the low 25 bits
of step 5's sum (`Q-POINTER`, 694) and presents step 2's sum unmasked
(679), so for `a` = 2^25 - 1 its `VMA` is 2^25, whose effect is
unverified; the stop covers both. No bound is placed on `n`
(at most 4095) or `i` (at most 4095) beyond the funnel's: the reads
count toward the instruction's work budget (instruction contract 3.2),
and an address the funnel refuses stops with its status.

**The rows** then:

* `%LOAD-FROM-HIGHER-CONTEXT`: `t` := the typed pointer of `w`, CDR
  code 0 (715).
* `%LOCATE-IN-HIGHER-CONTEXT`: `t` := `DTP-LOCATIVE` pointer `L`, CDR
  code 0 (662-663).
* `%STORE-IN-HIGHER-CONTEXT`: `x` := `DTP-LOCATIVE` pointer `L`
  (653-654); pop `v` as the whole word, CDR code included, and `t` :=
  `v` (655: `PDL-POP`, not its typed pointer as `SETCAR` pops it); then
  instruction contract 19.3's CAR store with `x`, `v` and return value
  `r` = `v` (`XSETCAR1`, 656-657): on a locative it is 19.2's list store
  at `L`, which keeps the slot's CDR code, stores `v`'s typed pointer
  and runs the write test; `t` := `r`, the same whole word.

`pc` advances by one and `t` is delivered by instruction contract 6.6;
the operation changes nothing else (in particular not
`LEXICAL-ENVIRONMENT` and not the vector).

**Stops and halts.** All three rows follow instruction contract 19.11,
the rule of the list-store rows: a stop or halt anywhere in the row,
in the walk or in `%STORE`'s list store, leaves the state as at the
instruction's start, `pc` past it (`e`, and `%STORE`'s `v`, back on
the stack, `t` as the instruction before left it), with the funnel's
refusals rewound as instruction contract 3.2 says ("The state at the
stop"). The CADR has popped both words by the time its list store
runs, but no stop is guest-visible, so the runtime keeps the one rule
of the rows it shares the store with.

**Traps.** The typed reads of steps 2, 4 and 6 have the outcomes of
instruction contract 16.2: a `TRANS-TRAP` runs the protocol of its 4.1;
halts and stops are as "Stops and halts" above. A list store's write test is 19.2's.
Nothing else traps. The walk does not write `t`, so at its traps `t` is
as the instruction before left it; `e` is still on the stack (below the
words 4.1's protocol pushes) at a step 2 trap and popped at a step 4 or
6 trap; `%STORE`'s `v` is still on the stack at any of them.

| Row | Trap site | Resumes with | Live values |
|---|---|---|---|
| all three | `TRANS-TRAP` of step 2 | the read, the loop, the rest | `M-1` the levels left, this one included; `VMA` the location of the trapping word |
| all three | `TRANS-TRAP` of step 4 | the read, the rest | `M-C` = `i`; `VMA` the location of the trapping word |
| all three | `TRANS-TRAP` of step 6 | the read, the row's last step | `M-C` = `i`; `VMA` the location of the trapping word (`q`, or where a forward from `q` led), which becomes `L` |

The tokens at these sites (instruction contract 3.1) tell the step and
the row apart. Each of the three `TRANSPORT` dispatches pushes its own
address (`DISPATCH-PUSH-OWN-ADDRESS`, uc-parameters 320-321): 20667
(`XLOAD-FROM-HIGHER-CONTEXT-1+2`) for step 2, 20675
(`XLOAD-FROM-HIGHER-CONTEXT-2+2`) for step 4, 20710
(`XLOAD-FROM-HIGHER-CONTEXT-3`) for step 6 (uc-stack-closure 676-714).
`%LOCATE` and `%STORE` call the walk, so a trap inside it also holds
their return token, `XLOCATE-IN-HIGHER-CONTEXT+1` (20660) or
`XSTORE-IN-HIGHER-CONTEXT+1` (20653); `%LOAD` runs the walk as its own
body and holds none. The five are entries of `strata/ucode.dl`
`continuation_tokens`. Which further tokens a saved stack group shows
(`TRANS-TRAP`'s call of `TRANS-REALLY-TRAP`) is 3.1's provisional
default, and so are the step tokens until CE12's experiment reads a
saved block.

**The CADR's shortcut** (source 698-708; the assembled 323 microcode
at I-memory 20701-20707). After step 6's raw fetch, when the word at
`q` is a `DTP-EXTERNAL-VALUE-CELL-POINTER` with pointer `p`, the source
intends to skip the `TRANSPORT` dispatch when `p` lies in the PDL
buffer, setting `VMA` := `p` and `M-T` := `DTP-LOCATIVE` with the
pointer field of the PDL-buffer word at index `p -
A-PDL-BUFFER-VIRTUAL-ADDRESS`, an index formed without adding
`A-PDL-BUFFER-HEAD` as `PDL-FETCH` does (739-740). The source's range
test names two M operands (`PDL-INDEX M-2`, 703), and the assembled
instruction at 20705 instead compares an undecoded functional source
(26; `usim` reads it as 0) with A-memory 0 (`A-GARBAGE`, a scratch
register), so in the reference the shortcut is taken exactly when
`A-GARBAGE` is 0 there. Taken, it gives `%LOAD` a locative rather than
the variable's value; for `%LOCATE` and `%STORE` it agrees with step 6
whenever the word at `p` is not itself a forward. Whether it is taken
depends on a scratch register and, on hardware, an undefined source,
neither of them machine state, so the runtime cannot follow it and
always runs step 6. In the s27 fixture the buffer holds `p` and the
shortcut was still not taken: E4 shows the step 6 result. This is
CE12.

## 5. Entity

`CALL-ENTITY` (uc-call-return 364-390). An entity is a closure whose
call also binds `SELF` to it. The leave has run.

1. Finish (1.2).
2. `bind-variable(SELF, fn)`.
3. `save-variable(%METHOD-SUBROUTINE-POINTER)`, then
   `save-variable(%METHOD-SEARCH-POINTER)`, so that a select-method
   search under the entity restores them on return.
4. Section 4.1 from step 1, on `fn`.

## 6. Instance

### 6.1 Calling an instance

`CALL-INSTANCE` to `CALL-INSTANCE-4` (uc-call-return 177-249). Offsets in
the instance descriptor (the flavor's array, qcom 1354-1390):
`%INSTANCE-DESCRIPTOR-BINDINGS` 3, `-FUNCTION` 4, `-TYPENAME` 5,
`-MAPPING-TABLE-ALIST` 6. The leave has run.

1. Finish (1.2).
2. `h` := the typed read by `TRANSPORT-HEADER` of the word at
   `pointer(fn)`, with location `ia`. `dd` := `pointer(h)`, the
   descriptor's address. If `h` is not `DTP-INSTANCE-HEADER`: trap
   `DATA-TYPE-SCREWUP` (1036).
3. `bind-variable(SELF, i)` with `i` = `DTP-INSTANCE` pointer `ia`
   (provisional when the instance is forwarded, CE3).
4. `b` := the typed pointer of the typed read by `TRANSPORT` of the word
   at `dd + 3`. If `b` is `NIL`, go to step 6. If it is not `DTP-LIST`: trap `DATA-TYPE-SCREWUP` (1047), except that
   the types `SKIP-IF-LIST` halts on (the forwarding types,
   `DTP-SELF-REF-POINTER` and the unused codes, uc-parameters 1436-1459)
   stop with a report.
5. Bind the instance variables. `e` := `ia`; `p` := `pointer(b)`.
   Repeat:
   * `w` := the typed read by `TRANSPORT` of the word at `p`.
   * If `w` is `DTP-FIX`: `e` := `e + pointer(w)` (slots skipped), `p`
     := `p + 1`, and repeat; the CDR code is not examined (the microcode
     assumes such a word is never last, 242-249).
   * Otherwise `w` is a locative to the cell to bind. `e` := `e + 1`;
     `v` := `DTP-EXTERNAL-VALUE-CELL-POINTER` pointer `e`, CDR code 0.
     Read the cell at `pointer(w)` by `TRANSPORT-NO-EVCP` (211); if its
     typed pointer equals `v`, skip; otherwise `bind-cell(pointer(w),
     v)`, whose step A applies `TRANSPORT-NO-EVCP-READ-WRITE` to the
     word already read. `e` must stay below 2^25; the runtime stops
     with a report otherwise (the CADR's add carries into the type).
   * By the CDR code of `w` (`D-CALL-INSTANCE`, 234-239): `CDR-NEXT`:
     `p` := `p + 1` and repeat; `CDR-NIL`: done; `CDR-NORMAL` or
     `CDR-ERROR`: trap `DATA-TYPE-SCREWUP` (1067).
6. `fw` := the typed read by `TRANSPORT` of the word at `dd + 4`, whole.
   If it is `DTP-ARRAY-POINTER`, look the method up (6.2) in it.
   Otherwise redispatch on `fw` (`QCLS2`) without replacing the slot,
   which keeps the instance (12.1).

### 6.2 Method lookup in a hash array

`CALL-INSTANCE-ARRAY` to `CALL-FN-IN-MD` (uc-call-return 275-360), with
`ha` the hash array's word. Also entered from 8 for a funcallable hash
table.

1. If `r` = 0: trap `ZERO-ARGS-TO-SELECT-METHOD` (1107).
2. `m` := the raw word at `pointer(ha) - 6` (`%HASH-TABLE-MODULUS`, a
   leader element). If `m` is not `DTP-FIX`, the array is forwarded:
   go to step 7.
3. `n` := `pointer(m)`, the number of entries (a power of 2); `mask` :=
   `n - 1`. The runtime stops with a report unless `n` is a power of 2
   of at least 1 and the `3n` words from `base` (step 4) lie within the
   array's data as its header gives it (the CADR trusts the modulus).
4. `hd` := the raw header word at `pointer(ha)`; `base` := `pointer(ha)
   + 1 + %%ARRAY-LONG-LENGTH-FLAG` (11, 1) of `hd`, the first data word.
5. `key` := the typed pointer of the word at `s + 1`, the operation. `j`
   := `pointer(key) & mask`; `x` := `base + 3j`. Repeat: `k` := the
   typed pointer of the raw word at `x`. If `k` = `key`, go to step 6.
   If `k` is `DTP-NULL` pointer 0, go to step 7. `j` := `j + 1`; if `j`
   < `n`, `x` := `x + 3`, else `j` := 0 and `x` := `base`; repeat. The
   CADR probes until one of the two ends; the runtime stops with a report
   after `n` probes, where the CADR would loop forever (CE4).
6. Found. `lw` := the typed read by `TRANSPORT` of the word at `x + 1`,
   a locative to a function cell; `g` := the typed read by `TRANSPORT`
   of the word at `pointer(lw)`, whole; `mt` := the typed pointer of the
   typed read by `TRANSPORT` of the word at `x + 2`. If `mt` is not
   `NIL`: `bind-variable(SELF-MAPPING-TABLE, mt)`, and if `g` is not
   `DTP-SYMBOL`, set `%%LP-CLS-SELF-MAP-PROVIDED` (23, 1) in the call
   state at `s - 3`. Replace the slot with `g` and redispatch.
7. Not found. `g` := the raw word at `A-V-SUPPORT-ENTRY-VECTOR + 12`
   (`SVCFMETH`, uc-parameters 191), then passed through the `TRANSPORT`
   dispatch as a typed read of that word. Redispatch on `g` without
   replacing the slot.

### 6.3 SELF-MAPPING-TABLE at FEF entry

This replaces the stop of 14.4 step 4. When `%%FEFH-GET-SELF-MAPPING-TABLE`
is set in the header `h` and `%%LP-CLS-SELF-MAP-PROVIDED` is clear in the
call state at `ap - 3` (`ap` is already `s`),
`QLENTR-GET-SELF-MAPPING-TABLE` (uc-call-return 2293-2309) runs before the
error flags are cleared:

1. `o` := `%%FEFHI-MS-ARG-DESC-ORG` of the raw word at `pointer(fn) +
   %FEFHI-MISC`. `nm` := the typed pointer of the typed read by
   `TRANSPORT` of the word at `pointer(fn) + o - 1`, the method's flavor
   name, stored just before the ADL.
2. Push `fn`, the whole word.
3. `mt` := `get-mapping-table(nm)` (6.4), with `FIX pointer(h)` as its
   saved word.
4. Pop into `fn`. `bind-variable(SELF-MAPPING-TABLE, mt)`, also when `mt`
   is `NIL`.

### 6.4 get-mapping-table

`GET-SELF-MAPPING-TABLE` (uc-call-return 2320-2351), with flavor name
`nm` and a saved word `sv`:

1. `cur` := the typed pointer of `SELF-MAPPING-TABLE`. If `cur` is not
   `NIL`:
   * if `cur` = `nm`, the result is `cur`;
   * if `cur` is `DTP-ARRAY-POINTER`: `fl` := the typed read by
     `TRANSPORT` of the word at `pointer(cur) - 3` (leader element 1),
     then `tn` := the typed read by `TRANSPORT` of the word at
     `pointer(fl) + 5`, whole; if `tn` = `nm` (all 32 bits), the result
     is `cur`.
2. If `SELF` is not `DTP-INSTANCE`, the result is `NIL`.
3. `ih` := the typed read by `TRANSPORT` of the word at `pointer(SELF)`;
   `al` := the typed read by `TRANSPORT` of the word at `pointer(ih) +
   6`. Push `sv`; push `nm`; push `al`; `a` := `ASSQ` of the two pushed
   words, which it pops (`XASSQ`, uc-fctns 1909; `lm_misc_apply(vm,
   ASSQ, 2, D-IGNORE)`, which leaves `a` in `t`). If `a` is `NIL`: trap
   `NO-MAPPING-TABLE` (3347), with `sv` still pushed. Pop `sv`. The
   result is the CDDR of `a` (the CDR step, docs/microcode-notes/instruction-contract.md
   12.4, twice).

At 6.3, `sv` is `FIX pointer(h)` and the PDL holds `fn` beneath it, so a
trap inside step 3 sees both words above the arguments.

### 6.5 %SET-SELF-MAPPING-TABLE

Row `MISC 222` (misc 336), `XSET-SELF-MAPPING-TABLE` (uc-call-return
2357-2377). Compiled code uses it between pushing a method call's last
argument and activating it.

1. `SELF-MAPPING-TABLE` := the typed pointer of a pop.
2. If the instruction's destination is not 0 (it is D-LAST in compiled
   code), `t` := a pop: the call's last argument, which the D-LAST
   delivery pushes back and activates.
3. If the word at `ipmark` is `DTP-SYMBOL`, done. Otherwise set
   `%%LP-CLS-SELF-MAP-PROVIDED` in the call state at `ipmark - 3`.
4. The destination delivers `t` (docs/microcode-notes/instruction-contract.md 6.6).
   With destination 0, `t` is unchanged.

## 7. Select-method

`CALL-SELECT-METHOD` to `TRAP-FINISH-FRAME` (uc-call-return 462-545). A
select-method points to an alist whose elements are `(key . function)`,
`(list-of-keys . function)` or a symbol whose function cell holds a
further select-method searched as a subroutine; the list may end in a
non-`NIL` atom called when no key matches. The leave has run; the frame
is not finished. "Trap-finish" below is finish (1.2) then the trap.
`CAR`, `CDR` and the CAR-and-CDR step are docs/microcode-notes/instruction-contract.md
12.3 to 12.5 (without the sequence-break check the CADR skips here).
`MSP` is `%METHOD-SUBROUTINE-POINTER` and `MSE` `%METHOD-SEARCH-POINTER`,
A-memory variables.

1. If `r` = 0: trap-finish `ZERO-ARGS-TO-SELECT-METHOD` (1265).
2. `key` := the typed pointer of the word at `s + 1`. `l` := `DTP-LIST`
   pointer `pointer(fn)`. If `pointer(fn)` is 0, resume a search at
   step 5. Otherwise `MSP` := `NIL`.
3. Push `l`. `el` := `CAR(l)`. If `el` is not `DTP-LIST`, go to step 7.
   `kk` := `CAR(el)`. If `kk` = `key`, go to step 6. If `kk` is
   `DTP-LIST`: push `fn`; walk `kk` by CAR-and-CDR comparing each CAR
   with `key` (`XMEMQ1-NO-SB`); pop `fn`; on a match go to step 6.
4. No match: `l` := `CDR` of a pop. If `l` is `DTP-LIST`, go to step 3.
   If `MSP` is not `NIL`, go to step 8. If `l` is not `NIL`, `g` := `l`
   and go to step 9. Otherwise trap-finish `SELECTED-METHOD-NOT-FOUND`
   (1313).
5. (Resume.) Push `MSE` and go to step 4.
6. Found: `MSE` := a pop (the list cell where the search stopped); `g`
   := `CDR(el)`; go to step 9.
7. `el` is not a cons. If it is not `DTP-SYMBOL`: trap-finish
   `SELECT-METHOD-GARBAGE-IN-SELECT-METHOD-LIST` (1337), `l` still
   pushed. If `MSP` is not `NIL` (already in a subroutine): discard a
   pop and go to step 8. Otherwise `MSP` := a pop; `fc` := the typed read
   by `TRANSPORT` of the word at `pointer(el) + 2`, the symbol's
   function cell. If `fc` is `DTP-SYMBOL`, go to step 8. If it is not
   `DTP-SELECT-METHOD`: trap-finish `SELECT-METHOD-BAD-SUBROUTINE-CALL`
   (1347). Otherwise `l` := `DTP-LIST` pointer `pointer(fc)`; go to step
   3.
8. Return from the subroutine: push `MSP`; `MSP` := `NIL`; go to step 4.
9. Replace the slot with `g` and redispatch (`CSM-6`).

The search pushes at most one word at a time and has popped it at step
9, so a completed search leaves `sp` where it began. The CADR does not
take sequence breaks here and loops forever on a circular list; the
work budget of instruction contract 3.2 bounds the search (1.1, CE1).

## 8. Array called as a function

`QARYR`, `CALL-NAMED-STRUCTURE`, `CALL-HASH-TABLE`, `QARYR5` (uc-array
734-782; uc-call-return 267-269). No leave yet. `ia` is the dispatch's
I-ARG as 1.1 gives it: 0 from 14.4's dispatch and 9 step 6, 1 from a
redispatch, and through a symbol that of the dispatch that reached it.

1. Decode the array header of `fn` (`GAHD1`; `lm_array_decode`,
   Dependencies): its header word, rank `d` and data. Traps are the
   decoder's. The CADR goes on with the location the header was read
   from (`uc-array` 799-802); when that differs from `pointer(fn)` (a
   forwarded array) the runtime stops with a report (CE3).
2. If `%%ARRAY-NAMED-STRUCTURE-FLAG` (10, 1) is set in the header:
   * If `ia` = 0, the leave without the tail-recursion test (the CADR's
     `MLLV`, which goes to `QLLV-NOT-TAIL-REC`; 14.4 step 3 less its
     first item, saving `lm_ucall`'s tokens as 12.3 step 2 says when the
     call came through it).
   * If `%%ARRAY-LEADER-BIT` (17, 1) of the header is set and
     `%%ARRAY-LEADER-FUNCALL-AS-HASH-TABLE` (18, 1) of the raw word at
     `pointer(fn) - 1` is set: finish (1.2) and look the operation up
     (6.2) with `ha` := `fn`.
   * Otherwise (`CALL-NAMED-STRUCTURE`): the top word of the PDL (the
     last argument, or the function word when `r` = 0) gets CDR code
     `CDR-NIL`; push the typed pointer of `fn` with `CDR-NIL`, an extra
     last argument not linked to the others; `r` := `r + 1`; `g` := the
     raw word at `A-V-SUPPORT-ENTRY-VECTOR + 1`
     (`SVC-NAMED-STRUCTURE-INVOKE`, uc-parameters 182) passed through
     the `TRANSPORT` dispatch; redispatch on `g` without replacing the
     slot.
3. Otherwise the call is an array reference and no frame is entered.
   If `ia` = 1, stop with a report: the caller was left (and `M-QBBFL`
   cleared) or the frame finished, and `QARYR5` restores neither, so the
   CADR would continue with a lost binding-block bit or a stale `ap`
   (CE5).
4. If `d` is not `r`: trap `ARRAY-NUMBER-DIMENSIONS` (10747), whose
   restart is `QARYR`.
5. `t` := the element subscripted by the arguments `s + 1` to `s + r`,
   with `A-QLARYL` and `A-QLARYH` set, as `AR-1` and its relatives do
   (`ARRAY-DECODE-N-2`, `XAR-1-X`; `lm_array_ref`, Dependencies).
6. Pop the block (`QARYR5`, uc-array 769-782): `c` := the call state at
   `s - 3`. If `%%LP-CLS-ADI-PRESENT` is set in `c` (an ADI call of an
   array, such as a compiled `(MULTIPLE-VALUE-LIST (FUNCALL A 0))`), stop
   with a report naming the array, `s` and `c`, before anything below
   changes (CE9; the ADI case below). Otherwise `ipmark` := `s -
   %%LP-CLS-DELTA-TO-OPEN-BLOCK` of `c`; `sp` := `s - 4`; deliver `t` by
   `%%LP-CLS-DESTINATION` of `c` as 14.8 step 10 does. The new `ipmark`
   is checked as 14.8 step 7 checks it.

**The ADI case.** On the CADR, `QARYR5` calls `QRAD1` when `c` has
`%%LP-CLS-ADI-PRESENT` (uc-array 777-778), the routine a return uses
for its own block's ADI (`docs/microcode-notes/nonlocal-contract.md` 8.2). `QRAD1` works
on the frame at `M-AP` (uc-call-return 938-948), and at `QARYR5` that
is the caller's frame, since no frame was entered (`ap` is not `s`).
`MVR` first traps `STACK-CLOSURE-RETURN-TRAP` when `t` is a stack
closure (uc-call-return 1114-1115); otherwise it offers `t` to the ADI
below the caller's own call block (nonlocal
contract 6.2 with the call state at `ap - 3`, a block that need not
have ADI: a word there that is not a fixnum traps `DATA-TYPE-SCREWUP
ADI` and one with neither a return-info type nor the previous-ADI flag
halts `ILLOP`, uc-call-return 1118-1126), then flushes from `ap`
(nonlocal contract 3.3 with `f` := `ap`), which puts `sp` below the
caller's call block, and the delivery by `c`'s destination runs from
that `sp` while `ap` stays the caller's. The array call's own ADI, below `s`, is never offered the
value; it is left above the new `sp` with the rest of the caller's
frame. The CADR thus continues with `sp` below the active
frame, a state no other path produces, so the runtime stops instead;
this is the callee contract's (S3.5), not the nonlocal package's, which
offers values only to the frame returning.

## 9. Interpreted function

`INTP1` to `INTP21` (uc-call-return 33-84), for a list (a lambda
expression) or a locative. The interpreter is the guest's: activation
calls `APPLY-LAMBDA` with the function and the list of its arguments.
The leave has run.

1. Finish (1.2). `M-TRAP-ON-CALLS` is not consulted (the microcode
   leaves the check commented out, 39).
2. The argument list `al`:
   * `r` = 0: `NIL`.
   * `%%LP-ENS-LCTYP` set in the entry state (a lexpr call, section 11)
     and `r` = 1: the typed pointer of the word at `s + 1`, the rest
     list.
   * `%%LP-ENS-LCTYP` set and `r` > 1: the word at `s + r` gets CDR code
     `CDR-ERROR` and the word at `s + r - 1` gets `CDR-NORMAL`, so the
     spread arguments and the rest list form one list; then as the next
     case.
   * Otherwise: `DTP-LIST` pointer `s + 1`; the arguments' CDR codes
     (14.3) make them a list.
3. Open a micro-to-macro call block (`P3ZERO`, uc-call-return 10-28): `z`
   := `sp + 4`; push `FIX` with destination 4 (`D-MICRO`),
   `%%LP-CLS-DELTA-TO-OPEN-BLOCK` `z - ipmark` and
   `%%LP-CLS-DELTA-TO-ACTIVE-BLOCK` `z - ap` (both below 400, or stop as
   14.2 does); push `FIX 0` twice; `ipmark` := `z`.
4. Push the raw word at `A-V-SUPPORT-ENTRY-VECTOR + 3` (`SVCAPL`,
   uc-parameters 185, `APPLY-LAMBDA`), whole and not transported. Push
   the typed pointer of the word at `ap` with `CDR-NEXT`; push `al` with
   `CDR-NIL`.
5. The destination in the new call state becomes 2 (`D-RETURN`;
   `MMJCALR`, 2112-2116): the interpreter's value is the frame's value.
6. Activate the new block with `r` = 2 (`MMCAL4`): 14.4 from step 1,
   with `ia` = 0 and the leave without the tail-recursion test (`MLLV`,
   uc-call-return 556-577), the leave now leaving the interpreted frame `s`, whose function word is
   not a FEF (12.1).

## 10. Number called as a function

`NUMBER-CALLED-AS-FUNCTION` (uc-call-return 109-115). The leave has run.

1. Finish (1.2).
2. If `M-TRAP-ON-CALLS` is set: trap `CALL-TRAP` (676).
3. Trap `NUMBER-CALLED-AS-FUNCTION` (761), naming `fn`. The proceed
   continues with a function word `g` it supplies (the trap package,
   design 8.3): replace the slot with `g` and redispatch.

## 11. Lexpr and fexpr calls

A call block whose entry state has `%%LP-ENS-LCTYP` set passes its last
argument as a list of further arguments rather than one argument. Three
sources set the bit: `%OPEN-CALL-BLOCK` when its ADI has an
`ADI-FEXPR-CALL` entry (uc-call-return 1662-1684), the `%FEXPR-CALL`
family (1909-1926), and `INTERNAL-APPLY`, the microcode's `APPLY`
(12.4), for every callee whose `%ARGS-INFO` has a rest bit: it pushes
the whole argument list as one argument and sets the bit. The S0.11 run
executes `INTERNAL-APPLY` (catalog row `MISC 284`) in boot, the
`%FEXPR-CALL` family never, and `%OPEN-CALL-BLOCK` 207 decimal times.

Lexpr and fexpr entry belongs to this contract, the callee side of
activation, since `APPLY` reaches it for ordinary compiled functions
with a rest argument. The rows that set the bit own how they set it:
`INTERNAL-APPLY` in 12.4, `%OPEN-CALL-BLOCK` in the instruction
contract's section 21. By callee type:

* **FEF, fast option with a rest argument** (`QLFRA1`, `QLFRA3`,
  `SPREAD-REST-ARG-ONCE`, `QLFOA5`, uc-call-return 2224-2290). This
  replaces 14.5's stop. With `max` and `min` from 14.5:
  1. `sp_n` := `r - 1`, the spread arguments passed. If `sp_n` = `max`,
     go to step 4.
  2. If `sp_n` > `max`, the microcode halts (`ILLOP`): stop with a
     report.
  3. If the typed pointer of the word at `sp` (the rest list) is `NIL`:
     pop it, `r` := `sp_n`, and continue as 14.5's rest case from its
     step 2 with this `r`. Otherwise spread one element: `lst` := the
     word at `sp`; `x` := `CAR(lst)` (12.3); the word at `sp` := the
     typed pointer of `x` with `CDR-NEXT`; `y` := `CDR(lst)` (12.4); push
     the typed pointer of `y` with `CDR-NIL`; `r` := `r + 1`; go to step
     1.
  4. The entry state at `ap - 1` := `FIX` with `r mod 100` arguments
     and local block origin `r & 377` (the rest list at `ap + r` is the
     first local), every other bit 0 (bit 16 cleared). Then push `nloc - 1` NILs and bind as 14.5's rest case
     steps 4 and 5.
* **FEF through the ADL** (`QREW1`, `QBNDL2-NOT-REST`, `QBRA`, 2405-2510).
  Activation stops `UNIMPLEMENTED` naming the path, as 14.6 does
  (TODO.md).
* **Microcode entry:** no check; the list is one argument (3, step 4).
* **Interpreted function:** section 9, step 2.
* **Closure, entity, instance, select-method, symbol:** the bit is kept
  by finish (1.2) and read by the final callee. The array reference of
  8 step 3 ignores it.

## 12. Amendments to the call and return of section 14

### 12.1 Leaving a frame whose function word is not a FEF

The leave of 14.4 step 3 computes the exit PC relative to the word at
`ap`. When that word is not a `DTP-FEF-POINTER` (an interpreted frame of
9 step 6, or a FEF running in a frame whose slot keeps an instance
or array: 6.1 step 6 when the descriptor's function is a FEF, and 6.2
step 7 or 8 step 2 when the support-vector word is not a symbol; it is
normally a symbol, which replaces the slot through section 2), the CADR stores the low 15
bits regardless (uc-call-return 591-600): bits 0-14 := `(pc + 2 *
(pointer(fef) - pointer(word at ap))) mod 2^15`. The range check of 14.4
step 3 applies only when the word is a FEF.

### 12.2 Returning to such a frame

14.8 step 9 requires the word at `ap` of the frame returned to to be a
FEF. When it is not, and the destination code of 14.8 step 10 is 2
(`D-RETURN`), the frame is returned from at once: `M-QBBFL` and the
micro-stack check of step 9 are as 14.8 says, `fef` and `pc` are not
restored, and step 10 returns again. With any other code the runtime
stops with a report: the CADR would resume at an address computed from
a non-FEF word (uc-call-return 792-802), which is correct only when the
two pointers lie close (CE6).

### 12.3 The micro-to-macro call

A routine that calls Lisp from inside an instruction uses two
interfaces this contract provides (the instruction contract's 17.14
states their steps):

* `lm_ucall_open(vm)`: `P3ZERO` (uc-call-return 10-28), as 9 step 3
  opens its block: a call state with destination 4 (`D-MICRO`) and the
  deltas of 14.2, `FIX 0` twice, and `ipmark` set.
* `lm_ucall(vm, nargs, tokens, ntokens)`: `MMJCALL` (uc-call-return
  2107-2129). The caller has pushed the function word and `nargs`
  arguments above the open block; `tokens` is the micro-stack the CADR
  holds at the call, outermost first, its innermost entry the
  routine's own return token.
  1. **The `D-RETURN` form** (`MMJCALR`, 2107-2121). If the innermost
     token is 1530 (`QMDDR`: a MISC with `D-RETURN`, instruction
     contract 17.3, or a U-entry called as a function), drop it, and
     subtract 2 (`D-MICRO` - `D-RETURN`) from the
     `%%LP-CLS-DESTINATION` field of the open block's call state
     (`frame.json` `%LP-CALL-STATE` from `ipmark`), making it 2, so the
     callee's return returns again from the frame that called, with
     all its values (14.8 step 10, as 9 steps 5-6 do).
  2. **Activate** (`MMCALL`, `MMCAL4`, 2122-2129): activate the open
     block by instruction contract 14.4 from its step 1, whatever its
     function word is, with `nargs` arguments, except that 14.4 step
     3's leave is replaced by the micro leave `MLLV` (uc-call-return
     556-581, in the delay slot of `MMCAL4`'s `D-QMRCL` dispatch). The
     micro leave runs where 1.1's "Leave first" column puts it: at the
     dispatch for the types marked yes, after the function-cell read
     for a symbol (section 2's redispatch reaches the same dispatch),
     and not at all on the array path (section 8 step 2 runs it there
     for `ia` = 0). It saves the remaining tokens as the left frame's
     micro-stack block, first checking the special PDL and trapping
     1365 `PDL-OVERFLOW SPECIAL` (instruction contract 17.14); with no
     tokens left (the `D-RETURN` form's case for every caller the
     contracts name) it saves no block and makes no check. It never
     makes 14.4 step 3's tail-recursion test (`QLLV-NOT-TAIL-REC`), and
     it runs once per activation.

  `lm_ucall` returns to the run loop's dispatch instead of running the
  callee nested in the calling routine's host frame, and the callee (a
  U-entry's misc routine run inline by 3 step 9 included) and the
  `D-MICRO` continuation run from that dispatch. It is inside the
  instruction, not an instruction boundary: no budget, event or
  sequence-break check runs there, and instruction contract 3.2's work
  count is kept (17.7 step 5).

  A return to `D-MICRO` restores the block and runs its tokens from the
  innermost, each with `t` (stack-group contract 7.4).

`MMCALL` (2122) is the same without step 1. A routine the CADR reaches
through `CALL MMCALL` passes its call's return address as the innermost
token, which is never 1530, so `lm_ucall` serves it unchanged; the
runtime has no separate `MMCALL` interface. The numbers contract's
support-vector call (its 6.5) and `INTERNAL-APPLY` (12.4) are its
`MMJCALL` callers.

### 12.4 INTERNAL-APPLY (MISC 284)

`INTERNAL-APPLY` (`UAPLY`, `UAPFX`, `UAPLY4`, `UAPLY4R`, uc-call-return
2044-2101; `defmic` arguments `(FUNCTION ARGLIST)`) calls `FUNCTION`
with the elements of `ARGLIST` as its arguments, or, for a function
that takes a rest argument, with `ARGLIST` itself as a lexpr call
(section 11). It runs 3,645,318 times in the S0.11 boot. The MISC
dispatch has pushed the row's entry token (instruction contract 17.3:
none for `D-IGNORE`, 444, 1530 or 665); `e` names that list.

`f` := the typed pointer of the word at `sp - 1`, `L` := the typed
pointer of the word at `sp`. The routine pops neither.

1. **Arguments descriptor** (`XARGI0`, uc-call-return 3009-3053;
   `XARGI-DISPATCH`, uc-parameters 1831-1864). `g` := `f`; dispatch on
   the data type of `g`:
   * `DTP-SYMBOL`: `g` := the typed pointer of the word at `g + 2` (the
     function cell), read by the transporting read (`TRANSPORT`;
     instruction contract 4.1); repeat.
   * `DTP-CLOSURE`, `DTP-ENTITY`, `DTP-STACK-CLOSURE`: `g` := CAR of
     `g` taken as a `DTP-LIST` pointer (instruction contract 12.3);
     repeat.
   * `DTP-U-ENTRY`: read the word at `A-V-MICRO-CODE-ENTRY-AREA` + the
     pointer of `g` (raw). If it is not a `DTP-FIX`, `g` := its typed
     pointer after the transporting read, and repeat; otherwise `ai` :=
     the word at `A-V-MICRO-CODE-ENTRY-ARGS-INFO-AREA` + the pointer of
     `g`, by the transporting read (section 3 step 4 reads the same
     word raw).
   * `DTP-FEF-POINTER`: `ai` := the word at `g` + `%FEFHI-FAST-ARG-OPT`
     (`strata/fef.dl`), by the transporting read.
   * `DTP-ARRAY-POINTER`, `DTP-STACK-GROUP`, `DTP-NULL`, `DTP-FIX`,
     `DTP-EXTENDED-NUMBER`, `DTP-LOCATIVE`, `DTP-LIST`,
     `DTP-SMALL-FLONUM`, `DTP-SELECT-METHOD`, `DTP-INSTANCE`,
     `DTP-CHARACTER`: neither rest bit is set (the array row reads the
     array header by the `TRANSPORT-HEADER` read and keeps only its
     rank; the others return a constant). For the array, the read is
     made, and a trap there stops as "Traps and stops" says.
   * Any other data type: the CADR halts (`ILLOP`); stop with a report
     naming the type.

   The walk's reads add to the instruction's work count (1.1, CE1),
   as the activation of step 5 does.
   `rest` := bit 21 (`%%ARG-DESC-QUOTED-REST`) or bit 20
   (`%%ARG-DESC-EVALED-REST`) of `ai` (`strata/fef.dl`); no other bit of `ai`
   is used.
2. **Open the block.** `lm_ucall_open(vm)`.
3. **Lexpr call** (`UAPFX`, 2079-2085), when `rest`: the entry state
   word just pushed := `DTP-FIX` with `%%LP-ENS-LCTYP` (bit 16,
   `frame.json`) set and every other bit 0; push `f` (CDR code 0); push
   `L` (CDR code 0); `r` := 1.
4. **Spread** (`UAPLY1`-`UAPLY6`, 2057-2077), when not `rest`: push `f`
   (CDR code 0); `r` := 0; `x` := `L`. While `x` is a `DTP-LIST`: push
   the typed pointer of CAR of `x` (instruction contract 12.3) with `CDR-NEXT`;
   `y` := CDR of `x` (instruction contract 12.4); `r` := `r + 1`; if `y` is not a `DTP-LIST`, set the CDR
   code of the word at `sp` to `CDR-NIL` (the rest of the word kept) and
   leave the loop; otherwise `x` := `y`. A final atom other than a list
   is ignored, and an `L` that is not a list gives `r` = 0. A data type
   the CADR's `SKIP-IF-LIST` dispatch halts on (uc-parameters 1428-1458:
   the forwarding types, `DTP-SELF-REF-POINTER` and the unused codes)
   in `L` or in a CDR stops with a report. Each push follows instruction
   contract section 1's bound (a push past the regular PDL's limit
   stops, state contract D6), which also ends a circular list. The
   CADR checks no room here, so a long spread may differ (CE11).
5. **Call** (`UAPLY4`, 2086-2097). If the innermost token of `e` is
   1530: `lm_ucall(vm, r, e)`, which takes the `D-RETURN` form of 12.3
   step 1. Otherwise `lm_ucall` with `r` and the tokens `e` followed by
   3116 (`CALL MMCAL4` at `UAPLY4R`, 2098, so its return address
   `UAPLY4R+1` is the innermost token; `strata/ucode.dl`
   `continuation_tokens`).

**The return** (`UAPLY4R+1`, 2099-2101): the continuation of token
3116, `lm_cont_apply_return(vm, t)`, runs when the called function
returns to `D-MICRO`. The return has set `sp` to the word below the
call block, which is `L`'s word. `sp` := `sp - 2`, removing `L` and `f`;
`t` is the value. The tokens of `e` then run with `t` (stack-group
contract 7.4): the instruction's destination receives the value. In the
`D-RETURN` form no token runs: the callee's return returns from the
frame that ran `INTERNAL-APPLY`, and `f` and `L` go with that frame.

**Traps and stops.** On the CADR the transporting reads of step 1 and
the CAR and CDR steps of step 4 trap as instruction contract 4.1, 12.3
and 12.4 say (a function cell or list cell holding `DTP-NULL` or
`DTP-TRAP`, for example), with the micro-stack holding `e`, the
routine's own return points (`XARGI0`'s, `QCAR`'s or `QCDR`'s) and the
transporter's. Which of those a saved stack group shows is instruction
contract 3.1 item 2's provisional point, so until CE10 closes the
runtime stops at such a trap with a report naming the row, the step
and the trap's error-table entry instead of raising it. `lm_ucall`'s
special-PDL check traps as 12.3 says. The activation then traps, stops
or proceeds by its callee's section; a stack-group function goes to
the stack-group contract's 8.3 with the frame already left by step 2 of
12.3.

## 13. Errors

| Condition | Where | Trap or stop | State at the trap |
|---|---|---|---|
| Undefined function | 2 step 1 | the typed read's trap on the `DTP-NULL` function cell | not left; frame not entered |
| Too few or too many arguments, FEF | 14.7 step 4 | `FUNCTION-ENTRY` (3213) | frame entered, `FIX e` pushed |
| Too few or too many arguments, microcode entry | 3 step 8 | `FUNCTION-ENTRY` (3213) | as for a FEF |
| Microcode entry out of range | 3 step 1 | `MICRO-CODE-ENTRY-OUT-OF-RANGE` (1476) | left; not entered |
| No argument to an instance's hash lookup | 6.2 step 1 | `ZERO-ARGS-TO-SELECT-METHOD` (1107) | finished |
| No argument to a select-method | 7 step 1 | `ZERO-ARGS-TO-SELECT-METHOD` (1265) | finished |
| No method found | 7 step 4 | `SELECTED-METHOD-NOT-FOUND` (1313) | finished |
| Bad select-method list | 7 step 7 | 1337, 1347 | finished, one word pushed for 1337 |
| Bad instance | 6.1 steps 2, 4, 5 | `DATA-TYPE-SCREWUP` (1036, 1047, 1067) | finished, bindings so far made |
| No mapping table | 6.4 step 3 | `NO-MAPPING-TABLE` (3347) | entered; two words pushed (6.3) |
| Array rank differs from `r` | 8 step 4 | `ARRAY-NUMBER-DIMENSIONS` (10747) | not left |
| Array called with ADI | 8 step 6 | stop with a report (CE9) | not left; the block not popped |
| Number called | 10 | `NUMBER-CALLED-AS-FUNCTION` (761) | finished |
| Special PDL full | 1.3 | `PDL-OVERFLOW SPECIAL` (600, 776, 1014, 1251) | the bindings made so far |
| Debugger call trap | 3 step 7, 10 step 2, 14.7 | `CALL-TRAP` (676) | entered or finished |

An interpreted function's argument errors are the guest interpreter's.
A wrong-argument trap from the misc routine of 3 step 9 is the misc
routine's, raised inside the entered frame.

## 14. Worked examples

The caller in each: `fef` = `FEF-POINTER 600000`, `ap` = 5000, `ipmark`
= `ap`, `sp` = 5004, `pc` = 20; `M-QBBFL` = 0; no trap-on-calls.

**E1. `(FUNCALL #'CAR X)` through a microcode entry.** The caller's
`CALL` pushes the block at 5005-5010 with the function `DTP-U-ENTRY 12`
(say), `ipmark` = 5010; D-LAST pushes `X` = `DTP-LIST 700000`,
`CDR-NIL`, at 5011. Activation: `r` = 1, `s` = 5010. The leave writes
the caller's exit state at 4776. `12` < `%NUMBER-OF-MICRO-ENTRIES`; word
12 of `MICRO-CODE-ENTRY-AREA` is `FIX 42` (misc 242, `CAR`,
`sys/cold/defmic.lisp` 28); the args-info word has min 1, max 1. `ap` :=
5010; the entry state at 5007 := `FIX` with 1 argument (word `FIX 400`).
`lm_misc_apply(vm, 242, 1, D-RETURN)` pops 5011 and leaves `CAR` of `X`
in `t`; its delivery, `lm_return`, pops the frame: `sp` := 5004,
`ipmark` and `ap` := 5000, and delivers `t` by the caller's destination.

**E2. A closure `(F A-CELL A-VALUE)`.** `fn` = `DTP-CLOSURE 710000`;
the words at 710000-710002 are `F` (`FEF-POINTER 620000`, `CDR-NEXT`),
`DTP-LOCATIVE 1234` (the symbol `A`'s value cell, `CDR-NEXT`) and
`DTP-LIST 720000` (`CDR-NIL`, the closure's value cell). With one
argument at 5011: finish sets `ap` := 5010 and the entry state `FIX
400`. The slot at 5010 := `FEF-POINTER 620000`. The binding loop reads
the cell 1234 (`w`, say `DTP-FIX 5`), pushes the lower word `w` with
bits 30 and 31 set and the upper `DTP-LOCATIVE 1234`, sets `qbbfl`, and
stores `DTP-EXTERNAL-VALUE-CELL-POINTER 720000` with `w`'s CDR code in
1234. The redispatch enters `F` at 14.4 step 4; its return pops the
binding (14.8 step 4).

**E3. MAKE-STACK-CLOSURE 2** in a frame with `ap` = 5000, local block
origin 3 (`lp` = 5003), `nloc` = 12 (locals 5003-5014), whose FEF's
closure specification is the one-element list `FIX 0`, `CDR-NIL`
(argument 0), and whose locals 5005-5014 are `NIL`; `f` was pushed at
5015. `k` = 5005, `d` = 5013. Pop `f` (`sp` = 5014); set bit 15 of the
entry state at 4777; push `DTP-STACK-CLOSURE 5005` at 5015. The word at
5005 is `NIL`, and so is the word at 5013, so build the vector: `c` :=
5012, the word at 5012 := `DTP-EXTERNAL-VALUE-CELL-POINTER 5001`, first
with `CDR-NEXT`, then with `CDR-NIL`; 5011 := `DTP-LIST 5000`; 5013 :=
`DTP-LIST 5012`, which is `cv`. Then 5005 := `f`, `CDR-NEXT`; 5006 :=
`DTP-LIST 5007`, `CDR-NIL`; 5007 := `DTP-LIST 5012`, `CDR-NORMAL`; 5010
:= `LEXICAL-ENVIRONMENT`, `CDR-ERROR`. The four slots end at 5010, below
5011, so the check of 4.2 passes. A later call of the closure binds
`LEXICAL-ENVIRONMENT` to `DTP-LIST 5007`.

**E4. `%LOAD-FROM-HIGHER-CONTEXT` in the s27 run's `CLO`**
(`tests/fixtures/100/s27/call-1035007658`; `CLO` is in section 15's
table). `CLO`'s frame has `ap` = 634267 and its argument `X` = `FIX 5`
at 634270. At boundary 1035007661 its `MAKE-STACK-CLOSURE 0` (056000)
pops the function `FEF-POINTER 27660052` and pushes `DTP-STACK-CLOSURE
634271`, so `k` = 634271 and the environment cons is at `k + 2` =
634273, its car the vector `cv`, whose one element (the specification
`(FIX 0)`, argument 0) is `DTP-EXTERNAL-VALUE-CELL-POINTER 634270`.
`APP1` calls the closure with `FIX 1`; 4.1 binds `LEXICAL-ENVIRONMENT`
to `DTP-LIST 634273`, and the closure's frame has `ap` = 634311. At
boundary 1035007666 the closure runs 055300, `MISC 192` with
destination 1 (push), with `sp` = 634313 holding `e` = `FIX 0`
(`31200000000`, `CDR-NEXT`). `n` = 0, so step 2 does nothing; `a` =
634273; pop `e` (`sp` = 634312), `i` = 0; `cv` := the word at 634273;
`q` := `pointer(cv)` (a word of `CLO`'s local block; the fixture
does not record its address); the typed read at `q` follows the external-value-cell
pointer to 634270 and returns `FIX 5`, `L` = 634270. `t` := `FIX 5`,
pushed with `CDR-NEXT`: the reference's next boundary has `sp` = 634313
and `31200000005` on top, and the following instruction (031600, the
`+ X Y`) leaves `FIX 6`. The words of `cv` are this derivation's, from
4.2 and `CLO`'s source; the fixture records the boundaries, not those
PDL words.

## 15. Fixtures

S3.5 is done when each callee type has a fixture compared with the
reference (docs/fixtures.md; docs/lockstep.md), checking the frame words
`s - 3` to `sp`, the special PDL and the A-memory variables named here at
the activation's end:

| Fixture | Exercises |
|---|---|
| `(FUNCALL #'CAR X)` and `(FUNCALL #'CAR)` | 3 and its `FUNCTION-ENTRY` trap |
| a call of a symbol whose function is another symbol | 2 and redispatch |
| an undefined function | 2 step 1's trap |
| `LET-CLOSED` closure called with one argument | 4.1 |
| `(DEFUN CLO (X) (APP1 (FUNCTION (LAMBDA (Y) (+ X Y)))))` (the s27 run's `CLO`, `tests/fixtures/100/s27/call-1035007658`) | 4.2 and 4.1 for a stack closure, 4.3's `%LOAD-FROM-HIGHER-CONTEXT` |
| a closure two levels deep that reads, locates and sets a variable of the outermost function (`SETQ` and `LOCF` in the inner lambda) | 4.3 with `n` = 1, `%LOCATE-IN-HIGHER-CONTEXT` and `%STORE-IN-HIGHER-CONTEXT` |
| a closure over a local (`LET` variable) of the creating function | 4.2's local case (bit 24) |
| an entity | 5 |
| `SEND` to a flavor instance, a known and an unknown message | 6.1, 6.2, 6.3, 6.5 |
| a `DEFSELECT` select-method, a hit, a subroutine hit and a miss | 7 |
| a select-method whose entry is a symbol naming a FEF that binds a special | 2 after a redispatch (no second leave) |
| `(FUNCALL ARRAY 3)`, a named structure, a funcallable hash table | 8 |
| `(FUNCALL '(LAMBDA (X) X) 1)` | 9 and 12.2 |
| `(FUNCALL 3)` | 10 |
| `(APPLY F '(1 2 3))` with `F` a fast-option FEF taking `(A &REST B)` | 11 |

## 16. Unverified points

* **CE1. Endless redispatch or search.** The CADR loops; the runtime
  stops when the work budget of instruction contract 3.2 is spent. Experiment: none needed
  for agreement (the reference never finishes); a fixture with a
  circular select-method list confirms the runtime's stop. Default as
  given.
* **CE2. Microcode entries past the base microcode.** The runtime maps a
  microcode entry to misc `pointer(me) + 200` without reading
  `MICRO-CODE-SYMBOL-AREA`, so a band whose user microcode (`mlap.lisp`
  allocates symbol-area indexes from 600) redefined an entry differs.
  Experiment: compare the band's `MICRO-CODE-SYMBOL-AREA` words 0-577
  against the misc table at boot. Default: stop for an index above 577.
* **CE3. `SELF` for a forwarded instance.** Step 3 of 6.1 uses the
  header's location; whether the CADR keeps `DTP-INSTANCE` in that word
  (it binds the VMA register) is unverified. Experiment: a fixture
  calling an instance whose header was forwarded by `STRUCTURE-FORWARD`.
  Default: stop with a report when `ia` differs from `pointer(fn)`.
* **CE4. A full hash table.** The CADR probes forever; the runtime
  stops after `n` probes. Default as given.
* **CE5. An array reached after a leave.** Experiment: a closure over
  an array (`(CLOSURE NIL ARRAY)`) called in the reference. Default:
  stop.
* **CE6. Non-FEF frames.** 12.2 assumes only `D-RETURN` returns reach a
  non-FEF frame in System 100. Experiment: the unknown-message and
  named-structure fixtures of section 15. Default: stop as given.
* **CE7. Stack-closure slot layout.** The CADR writes the four closure
  slots and the closure vector wherever the instruction's index and the
  FEF's local count put them; the compiler (`sys/sys/qcp1.lisp`) is
  expected to keep them apart and inside the local block. Experiment:
  the s27 `CLO` fixture and a census of `MAKE-STACK-CLOSURE` indexes
  against `nloc` and the specification length in the band's FEFs. If no
  System 100 FEF violates the check, the stop is never taken. Default:
  stop as 4.2 says.

* **CE8. The `TRANSPORT` dispatch on a raw read.** 6.2 step 7 and 8 step
  2 read the support vector raw and then dispatch `TRANSPORT` on the
  word read; the runtime treats this as a typed read of the same word.
  Experiment: the unknown-message fixture. Default as given.

* **CE9. An array called with ADI.** Section 8's ADI case is read from
  `QARYR5` and `QRAD1`; no fixture reaches it. Experiment: a compiled
  `(MULTIPLE-VALUE-LIST (FUNCALL A 0))` with `A` a one-dimensional
  array, run in the reference from a frame with and without ADI of its own, recording
  the trap, halt or PDL pointer after the call. Default: stop (8 step
  6); if the reference shows a path that leaves a consistent stack, the
  runtime follows it instead.

* **CE10. A trap inside INTERNAL-APPLY.** 12.4 stops where the CADR
  traps in its descriptor walk or its spread, because the tokens a
  saved stack group shows there are unproven. Experiment: in the
  reference, `(APPLY 'F '(1 2))` with `F`'s function cell `DTP-NULL`,
  and `(APPLY #'LIST L)` with a car of `L` holding `DTP-NULL`; export
  the trapping stack group and read its top frame's block and
  `SG-TRAP-MICRO-PC`. The tokens found become the sites' continuation
  (instruction contract 3.1) and are added to `strata/ucode.dl`
  `continuation_tokens`. Default: the stop.

* **CE11. A long spread.** `UAPLY5` pushes with no room check
  (uc-call-return 2062-2073), and the PDL buffer's headroom is 400
  octal words (uc-parameters 301-306), so a longer spread may overwrite
  live buffer words on the CADR before frame entry checks. Experiment:
  in the reference, `APPLY` of an interpreted `&REST` function (no
  rest bit, so spread) to a 400-element list, then compare the PDL.
  Default: the runtime spreads up to the regular PDL's limit and stops
  there (state contract D6); a differential fixture keeps spreads
  within the headroom.

* **CE12. The shortcut of 4.3.** The assembled microcode skips step
  6's `TRANSPORT` dispatch when the vector element is an
  external-value-cell pointer and a misassembled test at I-memory 20705
  (an undecoded functional source against `A-GARBAGE`) passes; its
  `%LOAD` result is then a locative built from a PDL-buffer word chosen
  without the buffer's head offset (4.3). The runtime always
  transports. The s27 fixture's `%LOAD` (E4) shows the transported
  value. Experiment: run E4's `CLO` and the two-level fixture of
  section 15 in `usim`, recording `A-MEM 0` at 20705 and whether 20706
  (the shortcut's `POPJ-AFTER-NEXT`, `ucadr.sym`
  `XLOAD-FROM-HIGHER-CONTEXT-2` 20673 + 13) is reached, with `M-T`
  after it. The boundary trace cannot show a visit to 20706, so the
  experiment run, not the routine comparison, tells a shortcut apart: a
  lockstep divergence at a `%LOAD` whose reference run passed 20706 is
  a reference artefact driven by state outside the machine state, not a
  runtime error, and its fixture is rebuilt from a run that does not
  take the shortcut. The step tokens of 4.3 (20667, 20675, 20710) are
  read from the assembled microcode; the experiment of 3.1 (a stack
  group exported at a `TRANS-TRAP` in the walk) confirms them and any
  transporter token above them. Default: step 6 as given.

## 17. Dependencies

* **Misc primitives (instruction contract section 16):**
  `lm_misc_apply(vm, n, k, dest)`: run misc `n` on the `k` words on top
  of the PDL, which it pops as the MISC instruction does (a misc with a
  rest argument receives `k` as its argument count; one that cannot
  take a count stops), as a MISC instruction with destination `dest`:
  its value is left in `t` and delivered to `dest` by instruction
  contract 6.6 (`D-RETURN` for 3 step 9, whose delivery is the frame's
  return, instruction contract 17.14); it completes, traps or stops as
  the misc row says; a misc whose behaviour reads the executing
  instruction's other fields stops as not callable from a frame.
  `lm_array_decode(vm, a)`: `GAHD1` for 8 step 1. `lm_array_ref(vm, a,
  r)`: the subscript check and element read of `AR-1`, `AR-2` and
  `AREF` for 8 step 5, setting `A-QLARYL` and `A-QLARYH`.
* **Trap package (design 8.3):** the proceeds of `CALL-TRAP`,
  `NUMBER-CALLED-AS-FUNCTION` (a new function word) and the typed
  read's trap on a function cell (a replacement word, stored and
  redispatched as 2 steps 2 and 3).
* **Stack groups (docs/microcode-notes/stack-group-contract.md, S3.7):** `SG-CALL`
  (its 8.3, the `DTP-STACK-GROUP` row of 1.1); the micro-to-macro
  continuation (`D-MICRO`, a saved micro-stack) that a misc routine
  calling Lisp leaves, run by its 7.4, which calls this contract's
  `lm_cont_apply_return(vm, t)` (12.4) for token 3116.
* **Nonlocal exits (docs/microcode-notes/nonlocal-contract.md, S3.6):** ADI on a call
  block (8 step 6, 14.8 step 6) and `%OPEN-CALL-BLOCK` with ADI.

## 18. Catalog rows

`profiles/100/catalog/contracts.json` gives `QIND4 MAKE-STACK-CLOSURE`
(4.2), `MISC 192` `%LOAD-FROM-HIGHER-CONTEXT`, `MISC 193`
`%LOCATE-IN-HIGHER-CONTEXT` and `MISC 194` `%STORE-IN-HIGHER-CONTEXT`
(4.3), `MISC 222` `%SET-SELF-MAPPING-TABLE` (6.5) and `MISC 284`
`INTERNAL-APPLY` (12.4) with this contract.
The activation paths of sections 2 to 11 have no row of their own: they
are reached from `QICALL CALL`, `QICAL0 CALL0` and every D-LAST
delivery.
