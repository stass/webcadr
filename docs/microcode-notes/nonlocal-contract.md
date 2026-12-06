# Nonlocal exit contract: catch, throw, unwind-protect and multiple values

Specifies no code: microcode 323 implements what it describes. The design.md references are to design.md at 52fa4de.

This contract gives, at the level of frame words, how System 100 compiled
code opens a catch, throws to it, runs unwind-protect cleanup handlers,
unwinds special bindings and call blocks on the way, and returns multiple
values to the forms that ask for them (plan.md S3.6). It completes the
return of `docs/microcode-notes/instruction-contract.md` section 14.8 at the two points
section 14.11 assigns to S3.6 (section 8 here) and specifies the misc
rows of section 2.

It follows the conventions of the instruction contract: numbered steps
in the order the microcode runs them, octal numbers unless marked
decimal, `frame.json` and `strata/ucode.dl` for every field and table,
`uc-call-return` for `sys/ucadr/uc-call-return.lisp` and `qcp2` for
`sys/sys/qcp2.lisp` of the System 100 release, and "stop with a report"
for a case the runtime refuses rather than guesses. A word written "`FIX
n`" is data type `DTP-FIX` (5), pointer `n`, CDR code 0; "`x/NEXT`" is
`x` with CDR code `CDR-NEXT` (3); "`x|P`" is `x` with bit 30 set (the
ADI flag of section 3.1, which is the low bit of the CDR code). `NIL`
and `T` are the typed pointers `A-V-NIL` and `A-V-TRUE` (instruction
contract 12.2). `A-V-NIL` is `DTP-SYMBOL` pointer 0, `600000000`
(uc-parameters 788; the boot's `nil`, boot contract 7; no
microinstruction writes it and the runtime does not model A 142 as
writable, state contract 1.2), which 4.2, 4.4, 4.5 and 6.5 rely on: the
list slot word is `NIL`, and a datum whose pointer is 0 is `NIL`. "`a`
is `b`" compares the typed pointers, bits 0-29 (12.2). `ap`, `ipmark`,
`sp`, `sb`, `t`, `fef`, `pc`, `qbbfl` (`M-QBBFL`, bit 0 of `M-FLAGS`)
are as in sections 14 and 15 of the instruction contract.

The package defines these operations, used by both tiers (design 5.3):

```c
void lm_catch_entry(lm_t *vm);                 /* 5: the *CATCH entry   */
void lm_return_open(lm_t *vm, lm_q_t value);   /* 8.1: 14.8 step 1      */
void lm_return_adi(lm_t *vm);                  /* 8.2: 14.8 step 6      */
void lm_throw(lm_t *vm, lm_q_t value);         /* 9.1 step 5            */
bool lm_mv_offer(lm_t *vm, lm_vaddr_t cs,
                 lm_q_t value, lm_mv_mode_t mode); /* 6.2: MVR, true = more */
```

`lm_mv_mode_t` has three values, `LM_MV_NEXT`, `LM_MV_NONE` and
`LM_MV_LAST` (the microcode's `M-S` 0, 1 and 2). `lm_throw` takes the
value already popped and the three `A-CATCH-` words already set.

Each completes, traps with a continuation or stops with a report, as the
interpreter's other operation steps do.

## 1. State this package reads and writes

| Name | Where | Use |
|---|---|---|
| `catch_tag` | `A-CATCH-TAG` (A 437, `state.json`), a temporary every throw writes before reading | the tag a throw looks for |
| `catch_count` | `lm_state_t` field `catch_count`, the word `A-CATCH-COUNT` (A 440, `state.json`) | frames left before an `*UNWIND-STACK` resumes, or `NIL` |
| `catch_action` | `lm_state_t` field `catch_action`, the word `A-CATCH-ACTION` (A 441, `state.json`) | a function to call instead of resuming, or `NIL` |
| `o` | `A-QLBNDO` | the special PDL's origin (instruction contract 15.2) |
| call block | `ap - 3` to `ap`, and at `ipmark` | the four words of 14 (call state `cs`, exit state, entry state, function) |
| ADI | below a call block | section 3 |

A throw leaves the three `A-CATCH-` words holding the values it ran
with. A 440 and A 441 are also the stack-group switch's `A-SG-TEM` and
`A-SG-TEM1`, and a throw to a tag that is not found reads them without
setting them (9.2), so `catch_count` and `catch_action` are hidden
state fields that a saved image carries (state contract 1.2 and 6.1;
`docs/microcode-notes/stack-group-contract.md` section 3 and SG4).

Call-state fields used here
(`frame.json` `state_fields`, bit position and size in decimal):
`%%LP-CLS-DELTA-TO-ACTIVE-BLOCK` (0, 8) `da`, `%%LP-CLS-DELTA-TO-OPEN-BLOCK`
(8, 8) `do`, `%%LP-CLS-DESTINATION` (16, 4) `dest`, `%%LP-CLS-ADI-PRESENT`
(20, 1), `%%LP-CLS-TRAP-ON-EXIT` (22, 1); exit-state `%%LP-EXS-EXIT-PC`
(0, 15) and bit 16 (`%%LP-EXS-PC-STATUS`, the saved `qbbfl`).

**The `*CATCH` function word.** A catch block's function word is
`DTP-U-ENTRY` (17 octal) pointer 0, the word `3600000000`: microcode
entry number `*CATCH-U-CODE-ENTRY-#`, assigned 0 (`uc-parameters` 165,
`ubin/ucadr.sym` 2904). "A catch block" below is an open block whose
function word is this word; its first argument (the word at the block's
frame pointer plus 1) is its tag. A tag of `T` marks an unwind-protect, a
tag of `NIL` a catch-all.

## 2. Rows

Misc numbers in octal; catalog ids are `MISC` and the decimal number
(`strata/misc.dl`, `sys/cold/defmic.lisp`).

| Misc | Name | Args (popped, top last) | Section |
|---|---|---|---|
| 376 | `%CALL-MULT-VALUE` | function, count | 4.3 |
| 377 | `%CALL0-MULT-VALUE` | function, count | 4.3 |
| 543 | `%CALL-MULT-VALUE-LIST` | function | 4.4 |
| 544 | `%CALL0-MULT-VALUE-LIST` | function | 4.4 |
| 456 | `%CATCH-OPEN` | restart PC | 4.1 |
| 457 | `%CATCH-OPEN-MV` | restart PC, count | 4.2 |
| 465 | `%CATCH-OPEN-MV-LIST` | restart PC | 4.2 |
| 466 | `*CATCH`, `CATCH` | tag, value | 5 |
| 400 | `%RETURN-2` | (reads two words) | 7.1 |
| 401 | `%RETURN-3` | (reads three words) | 7.1 |
| 402 | `%RETURN-N` | values, count | 7.2 |
| 403 | `RETURN-NEXT-VALUE` | value | 7.3 |
| 404 | `RETURN-LIST` | list | 7.4 |
| 447 | `THROW-N` | tag, values, count | 7.5 |
| 554 | `THROW-SPREAD` | tag, list | 7.6 |
| 756 | `RETURN-N-KEEP-CONTROL` | values, count | 7.5 |
| 757 | `RETURN-SPREAD-KEEP-CONTROL` | list | 7.6 |
| 470 | `*THROW`, `THROW` | tag, value | 9 |
| 636 | `*UNWIND-STACK` | tag, value, count, action | 9 |
| 655 | `%UNWIND-PROTECT-CONTINUE` | value, tag, count, action | 10.3 |
| 670 | `POP-OPEN-CALL` | restart PC or 0 | 10.2 |

**The destination of an opener.** The seven openers of section 4 use
their instruction's destination field as the destination of the block
they open, not as a place to deliver a value (`FLUSH-DESTINATION-RETURN-PC`,
`uc-call-return` 2031-2039; `CBM`, `uc-macrocode` 466). They deliver
nothing, and `t` is left as each says. Likewise `%RETURN-2`,
`%RETURN-3`, `%RETURN-N`, `*THROW`, `*UNWIND-STACK` and the leaving
paths of `%UNWIND-PROTECT-CONTINUE` and `RETURN-NEXT-VALUE` leave the
frame or jump and never deliver to their own destination; the compiler
emits the first five with `D-IGNORE` (qcp2 804, 780) and
`%UNWIND-PROTECT-CONTINUE` with the form's destination (901).

**The keep-control rows deliver.** `THROW-N`, `THROW-SPREAD`,
`RETURN-N-KEEP-CONTROL` and `RETURN-SPREAD-KEEP-CONTROL` end as every
misc row does: their routines return (`POPJ`, uc-call-return 1315-1320,
1346-1359) through the misc destination dispatch (`D-MISC-DEST`,
uc-macrocode 497-521; `MISC-TO-RETURN`, uc-call-return 752), so they
deliver `t` to their own destination by instruction contract 6.6 when
7.5 step 4 or 7.6 has finished. `D-IGNORE` delivers nothing; `D-PDL`
pushes the typed pointer of `t` with `CDR-NEXT` above the word the row
pushed; `D-RETURN` returns `t` from the frame; `D-LAST` pushes it with
`CDR-NIL` and activates the open block. The compiler emits the four
with `D-IGNORE` where it builds them itself (qcp2 508, 512, 823, 830,
849, 852). `THROW-SPREAD` is also a Lisp function (`sys/cold/defmic.lisp`
247, with a `QINTCMP` property, qcfile 827-828), so a call of it in user
code compiles to a MISC with the form's destination (qcp2 151-175),
and `APPLY` reaches it through the microcode entry with `D-RETURN`
(callee contract 3 step 9); the other three are not Lisp functions.

Out of scope: `%OPEN-CALL-BLOCK` and `%ACTIVATE-OPEN-CALL-BLOCK` with
lexpr or fexpr ADI and the `%FEXPR-CALL` family are instruction
contract section 21's and 14.13 CQ2's, and the entry they lead to is
callee contract section 11; `STACK-GROUP-RETURN` and returning out of a stack
group's first frame are S3.7's.

## 3. Additional information (ADI)

### 3.1 Layout

ADI is a run of two-word pairs directly below a call block, present when
the block's call state has `%%LP-CLS-ADI-PRESENT` (`frame.json`
`adi_layout`, provisional there). For a block whose function word is at
`f`, the highest pair is the words `f - 5` (datum) and `f - 4` (info);
the next pair is `f - 7`, `f - 6`; and so on.

* The **info word** is a fixnum: `%%ADI-TYPE` bits 20-22, and bit 30
  (`%%ADI-PREVIOUS-ADI-FLAG`) always set. For `ADI-RETURN-INFO` (1) it
  also holds `%%ADI-RET-STORING-OPTION` bits 17-19,
  `%%ADI-RET-NUM-VALS-TOTAL` bits 6-11 and
  `%%ADI-RET-NUM-VALS-EXPECTING` bits 0-5; for `ADI-RESTART-PC` (2),
  `%%ADI-RPC-MICRO-STACK-LEVEL` bits 0-5 (`frame.json` `adi_fields`,
  `adi_kinds`, `adi_storing_options`).
* The **datum word** holds the pair's datum. Its bit 30 is set when
  another pair lies below it and clear on the lowest pair.

Walking down ("the next pair"): from an info word at `k`, the datum is
at `k - 1`; if bit 30 of the datum is set, the next info word is at
`k - 2`, otherwise there is none.

### 3.2 The pairs each opener pushes

| Kind (type) | Datum | Info word fields | Pushed by |
|---|---|---|---|
| `ADI-BIND-STACK-LEVEL` (5) | `FIX (sb - o)`, low 25 bits (the pointer field), bit 30 clear | type only | `SBPL-ADI` (1856-1864): every catch opener |
| `ADI-RESTART-PC` (2) | the popped restart PC word with bit 30 set | micro-stack level (section 15, NU1) | every catch opener (1847-1854) |
| `ADI-RETURN-INFO` (1), `ADI-ST-BLOCK` (1) | `DTP-LOCATIVE` to the first value slot | total and expecting := low 6 bits of the count | `LMVRB` (1979-1995) |
| `ADI-RETURN-INFO`, `ADI-ST-MAKE-LIST` (3) | `DTP-LOCATIVE` to a slot holding `NIL` | storing option only | `XCMVL` (1934-1949), `XCTOMVL` (1883-1906) |
| `ADI-RETURN-INFO`, `ADI-ST-INDIRECT` (4) | `DTP-LOCATIVE` to another frame's highest info word, or `NIL` | storing option only | `LMVRB-RETURN-1`, `LMVRB-THROW-ONE-VALUE` (2010-2029) |

When an `ADI-RETURN-INFO` pair has received the last value it expects,
its type becomes 7 (`ADI-USED-UP-RETURN-INFO`) and later walks pass it
(6.3).

### 3.3 Flushing ADI

**Flush the ADI of the block at `f`** (`QRAD1R`, `QRAD2`, 944-949): `j`
:= `f - 5`. Repeat: `sp` := `j - 1`; if bit 30 of the word at `j` is
clear, stop; otherwise `j` := `j - 2`. Each word read is a raw read of
the regular PDL; a `j - 1` below the regular PDL's origin stops with a
report. Afterwards `sp` is the word below the lowest datum, so value
slots pushed before the ADI (4.2 to 4.4) stay on the stack.

## 4. Opening blocks with ADI

All openers end with **open** (`XCTO1` and `CBM0`, `uc-call-return`
1964-1968, `uc-macrocode` 466-484): `lm_call_open(vm, fn, dest)` of
instruction contract 14.2 with `dest` the instruction's destination
field, then set `%%LP-CLS-ADI-PRESENT` in the new call state at `sp - 3`.
The block's deltas are counted from its function word as in 14.2, so the
ADI below it does not change them. `fn` is pushed as a whole word: for
`%CALL-MULT-VALUE` and its relatives it is the popped word, CDR code
included (`(M-T) PDL-POP`, 1936, 1961; `CBM` pushes `M-T`), not the
typed pointer a CALL's operand fetch gives; `lm_call_open` pushes the
word it is given whole (instruction contract 14.2). `t` := `fn`.

### 4.1 `%CATCH-OPEN` (`XCTO`, 1841-1854)

1. `r` := the typed pointer of the popped word (the restart PC).
2. Push `FIX ((sb - o) & 177777777)`; push the bind-level info word
   `FIX|P` with type 5, `11224000000`.
3. Push `r|P`; push the restart info word `FIX|P` with type 2 and the
   micro-stack level `msl` (15, NU1): `11210000000 + msl`.
4. Open with `fn` = the `*CATCH` word `3600000000`.

### 4.2 `%CATCH-OPEN-MV` and `%CATCH-OPEN-MV-LIST` (`XCTOM`, `XCTOMVL`)

`%CATCH-OPEN-MV` (1866-1881):

1. `n` := the typed pointer of the popped word (the count).
2. `r` := the typed pointer of the popped word (the restart PC).
3. **Make the receiver** from `n` (4.5): `(dk, di)`, the datum and info
   words.
4. Steps 2 and 3 of 4.1.
5. Push `dk|P`; push `di`.
6. Open with the `*CATCH` word.

`%CATCH-OPEN-MV-LIST` (1883-1906): `r` := the typed pointer of the
popped word; push `DTP-SYMBOL` pointer 0 with `CDR-NEXT`, which is
`NIL/NEXT` (the list slot `s`); `dk` := `DTP-LOCATIVE` `s`; `di` :=
`11205400000` (`RETURN-INFO`, `ADI-ST-MAKE-LIST`); then steps 4 to 6.

### 4.3 `%CALL-MULT-VALUE` and `%CALL0-MULT-VALUE` (`XCMV`, `XC0MV`)

1. `n` := the typed pointer of the popped word.
2. `fn` := the popped word, whole.
3. Make the receiver from `n` (4.5); push `dk` (bit 30 as 4.5 gives it,
   clear for a block); push `di`.
4. Open with `fn`.
5. `%CALL0-MULT-VALUE` then activates the block with no arguments:
   `lm_call_activate(vm)` (instruction contract 14.4; `XC0MV1` makes
   `QMRCL` the continuation, 1951-1956).

### 4.4 `%CALL-MULT-VALUE-LIST` and `%CALL0-MULT-VALUE-LIST` (`XCMVL`)

1. `fn` := the popped word, whole.
2. Push `DTP-SYMBOL` pointer 0 with `CDR-NEXT`, `NIL/NEXT`, at `s`.
3. Push `DTP-LOCATIVE` `s` (bit 30 clear); push `11205400000`.
4. Open with `fn`; the `0` form then activates as 4.3 step 5.

### 4.5 Making the receiver (`LMVRB`, 1979-2029)

By `n`:

* **`n` is `NIL`** (the values go where a throw to the tag on the top of
  the stack would deliver them, `LMVRB-THROW`): `catch_tag` := the typed
  pointer of the word at `sp`, which stays. Search for the catch by the
  uncaught-only variant of 9.2; `a` := the catch block found.
* **`n` is `T`** (the values go to the receiver of the current frame,
  `LMVRB-RETURN`): `a` := `ap`.
* **For both `T` and `NIL`:** `m` := find the receiver from the call
    state at `a - 3` (6.1). If its call state has `%%LP-CLS-ADI-PRESENT`, `dk` :=
    `DTP-LOCATIVE` `m - 1` (that block's highest info word); otherwise
    `dk` := `NIL`. `di` := `11206000000` (`RETURN-INFO`,
    `ADI-ST-INDIRECT`). Nothing is pushed here.
* **Otherwise** a count: `n` must be a `DTP-FIX` with pointer 1 to 77;
  otherwise stop with a report (15, NU4). `di` := `11204400000` plus
  `(n << 6) + n` (`RETURN-INFO`, `ADI-ST-BLOCK`, total and expecting
  `n`). Push `NIL/NEXT` `n` times, the value slots `v` to `v + n - 1`
  with `v` the first; `dk` := `DTP-LOCATIVE` `v`.

In %CATCH-OPEN-MV the datum is pushed with bit 30 set (`XCTOM1` via
1881); in %CALL-MULT-VALUE with bit 30 as made here (clear).

## 5. The `*CATCH` entry: normal completion

A catch block is activated like any call: its body's value is pushed
with `D-LAST` (the block's tag was pushed with `D-NEXT` as its first
argument), and `lm_call_activate` (14.4) dispatches on `DTP-U-ENTRY`.
The dispatch runs the leave of 14.4 step 3 (the caller's exit PC and
`qbbfl` are saved and `qbbfl` cleared), then S3.5's microcode-entry
activation (`QME1`, `uc-call-return` 716-753; `docs/microcode-notes/callee-contract.md`
section 3): it checks the entry, sets `ap` := the block, writes the
entry state `FIX` with the argument count in
`%%LP-ENS-NUM-ARGS-SUPPLIED` and nothing else, runs misc 466 as a
function and returns its value.

**`lm_catch_entry`** (`XCATCH`, 1232-1235), also misc 466 executed
directly:

1. `t` := the typed pointer of the popped word (the value).
2. Pop and discard one word (the tag).
3. Reached through the entry: `lm_return(vm, t)` (14.8), whose step 6
   is 8.2 below. Executed as a misc instruction: deliver `t` by
   instruction contract 6.6.

Through the return the catch block's ADI receives `t` (6.2, mode
`last`), the ADI is flushed (3.3), and `t` goes to the block's
destination in the frame that opened it, at the PC saved when the block
was activated: the instruction after the body's last instruction, which
the compiler makes the restart PC (`RESTART-TAG` follows the body, qcp2
1467). The normal exit and a throw therefore continue at the same PC
with the same stack (section 14, N1 and N2).

## 6. Finding the receiver and offering a value

### 6.1 Find the receiver (`FIND-MVR-FRAME`, 1048-1063)

From a call-state address `k`: read the call state at `k` (raw). If its
`dest` is not 2 (`D-RETURN`), the receiver is the block whose call state
is at `k`; return `k`. Otherwise `da` := its delta to the active block;
if `da` = 0, stop with a report (the CADR halts, `ILLOP`, 1063);
otherwise `k` := `k - da` and repeat. Each `k` must lie in the regular
PDL between its origin and `sp`, else stop with a report.

The receiver wants multiple values when its call state has
`%%LP-CLS-ADI-PRESENT`; the caller of this step tests it. For a frame
at `ap` the start is `ap - 3`.

### 6.2 Offer a value (`MVR`, 1093-1198)

`lm_mv_offer(vm, cs, x, mode)`: offer the value `x` to the ADI of the
block whose call state is at `cs`, which has `%%LP-CLS-ADI-PRESENT`.
`mode` is `next` (`M-S` = 0), `none` (`M-S` = 1, from `RETURN-LIST` of
`NIL`) or `last` (`M-S` = 2, from the return, 8.2). It answers `more`
(`M-I` nonzero: the receiver takes another value) or `done` (`M-I` = 0).
Apart from step 1, `x` is not changed.

1. If the data type of `x` is `DTP-STACK-CLOSURE`, the CADR first
   replaces `x`, in `M-T`, by a copy of the closure in the heap
   (`STACK-CLOSURE-RETURN-TRAP`, 1114-1115, 827-832): the write test's
   stack-closure branch with `VMA` = `NIL`, which always copies, or
   reuses the forward an earlier copy left, and stores nothing
   (uc-stack-closure 18-47). `x` becomes the `DTP-CLOSURE` of the copy,
   CDR code 0, and the offer goes on with it, so the caller's `t` is the
   copy too. The CADR's copy also leaves one word pushed (the `FIX`
   CDR code pushed at uc-stack-closure 37, which the `NIL` path does
   not pop), harmless at a return (`QMDDR` resets `sp`) but not at an
   offer, where `XRETN1` indexes the later values from the moved `sp`
   (966-974); see NU12. This is the copy of instruction contract 14.8
   step 5 (callee contract 4.2, TODO.md): the runtime stops
   `UNIMPLEMENTED` naming the stack-closure copy, with nothing
   changed.
2. `k` := `cs - 1`, the highest info word.
3. **Pair** (`MVR0`): `w` := the word at `k`, raw. If its data type is
   not `DTP-FIX`, the CADR traps `DATA-TYPE-SCREWUP ADI` (error table
   2046) with no proceed; the runtime stops with a report (15, NU5).
   If `%%ADI-TYPE` of `w` is `ADI-RETURN-INFO`, dispatch on its storing
   option (`D-MVR`, `uc-parameters` 2209-2219): 1 to 6.3, 3 to 6.4, 4 to
   6.5; 0, 2 and 5 to 7 halt on the CADR: stop with a report.
4. **Next pair** (`MVR1`): if bit 30 of `w` is clear, stop with a report
   (`ILLOP`). `d` := the word at `k - 1`, raw. If bit 30 of `d` is set,
   `k` := `k - 2` and go to step 3. Otherwise answer `done`.

### 6.3 Store into a block (`MVRB`, 1151-1170)

1. `m` := `%%ADI-RET-NUM-VALS-EXPECTING` of `w`. If `m` = 0, stop with
   a report (the CADR halts: too many values). `m` := `m - 1`.
2. Write at `k` (raw): `w` with the expecting field := `m`, and, if
   `m` = 0, `%%ADI-TYPE` := 7.
3. `p` := the word at `k - 1`, raw. It must be a `DTP-LOCATIVE` whose
   pointer lies between the regular PDL's origin and `sp`; otherwise
   stop with a report (the CADR passes it through `TRANSPORT`, which
   does nothing to such a word). Write `p + 1` (the whole word plus 1)
   at `k - 1`.
4. Read the word `s` at `pointer(p)` raw and write there bits 30-31 of
   `s` with bits 0-29 of `x`, then the GC write test (as instruction
   contract 15.9 step 5).
5. Answer `more` if `m` > 0, else `done`.

`mode` is not read: a `none` offer stores `x` (`NIL`) like any value.

### 6.4 Make a list (`MVRC`, 1172-1198)

* `mode` `none` (`MVRC1`): write `w` with `%%ADI-TYPE` := 7 at `k`;
  answer `more`. The list is not touched.
* Otherwise: `c` := a new cons with car the typed pointer of `x` and
  cdr `NIL` (`XNCONS`; S3.3, section 13). `d` := the word at `k - 1` by
  a typed read (`TRANSPORT`): a locative to the list slot (first value)
  or the last cons of the list (later values). Write at `k - 1` bits
  30-31 of `d` with bits 0-29 of `c`. Then `RPLACD` `d` with `c`
  (`XSETCDR1`; section 13): for a locative this stores `c` into the
  slot. Answer `more`.

A make-list receiver never runs out; its list ends where the values end.

### 6.5 Indirect (`MVRIND`, 1136-1149)

If `mode` is `last`, answer without doing anything (the answer is not
read). Otherwise `d` := the word at `k - 1`, raw; if its pointer is 0
(`NIL`), answer `done`; otherwise `k` := `pointer(d)`, which must lie in
the regular PDL at or above its origin and below the old `k` (else stop
with a report: a link to itself or upward would loop, on the CADR
forever), and go to 6.2 step 3. The indirections the openers build
always point to a lower frame. The indirection is how a frame forwards the values
of a call it makes to its own receiver (4.5, `T` and `NIL`).

## 7. Returning values

In this section "return `x`" is `lm_return(vm, x)` from 14.8 step 1
(`t` := `x`, then return);
the instruction ends there. `rv` := find the receiver from `ap - 3`
(6.1), and "wants" means its call state has `%%LP-CLS-ADI-PRESENT`.
"Offer" is 6.2 to the receiver `rv` with mode `next`.

### 7.1 `%RETURN-2` and `%RETURN-3` (`XRET2`, `XRET3`, 1005-1016)

The values are the top two (three) words of the stack, the first lowest.
Nothing is popped. `%RETURN-3`: `x` := the word at `sp - 2`, whole; if
the receiver wants, offer `x`; if it does not want or answers `done`,
return `x`. Then, and directly for `%RETURN-2`: `x` := the word at `sp -
1`, whole; the same test, returning `x`. Otherwise return the word at
`sp`, whole. The value returned keeps its CDR code bits (14.8, "The CDR
code bits of `t`").

### 7.2 `%RETURN-N` (`XRETN`, 951-980)

1. If the word at `sp` is not `DTP-FIX`, trap `ARGTYP FIXNUM PP NIL`
   (error table 1714) with nothing popped and no proceed.
2. `n` := the pointer of the popped word. The values are the words `sp
   - n + 1` to `sp`. If `n` = 0 or `sp - n + 1` is not above `ap`, stop
   with a report (the CADR reads above `sp` for 0; 15, NU3).
3. If the receiver does not want: `sp` := `sp - n + 1`, then pop: the
   word popped is the first value; return it whole.
4. Otherwise for `i` from 1 to `n - 1`: offer the word at `sp - n + i`;
   if the answer is `done`, return that word. Then return the word at
   `sp` (the last value). `sp` is not lowered on this path.

### 7.3 `RETURN-NEXT-VALUE` (`XRNV`, 1018-1024)

`x` := the popped word, whole. If the receiver wants, offer `x`; if the
answer is `more`, `t` := `x` and deliver `t` by instruction contract 6.6
(the frame keeps running). Otherwise return `x`.

### 7.4 `RETURN-LIST` (`XRETURN-LIST`, 984-1003)

`l` := the typed pointer of the popped word.

* `l` is `NIL` (`RETURN-NO-VALUES`): if the receiver wants, offer `NIL`
  with mode `none`. Then deliver `t` := `NIL` by 6.6 (the compiler emits
  only `D-RETURN`, qcp2 842, which returns it).
* The receiver does not want: `t` := the CAR step on `l` (instruction
  contract 12.3); deliver by 6.6.
* Otherwise, repeat: run the CAR-and-CDR step on `l` (12.5, `CARCDR`):
  `a` its car, `c` its cdr. If `c` is `NIL`, `t` := `a` and deliver by
  6.6. Otherwise offer `a`; if `done`, `t` := `a` and deliver by 6.6;
  else `l` := `c`.

The steps' own traps (`ARGTYP CONS`, transport) are 12.3 to 12.5's;
a trap inside the loop is 12.1's. The loop reads the list through the
funnel, so the work budget of instruction contract 3.2 bounds it; its
stop leaves the state as the loop left it, the offers made so far kept
(as for a trap after an offer, NU10). With a make-list receiver each
element also conses, so on a circular list the budget is spent or the
receiver's cons runs out of storage, whichever comes first, the latter
stopping or trapping as the allocator contract says (the CADR runs on
until storage runs out).

### 7.5 `THROW-N` and `RETURN-N-KEEP-CONTROL` (1288-1320)

These forward the values of a `VALUES` form to the receiver of a catch
(`THROW-N`) or of the current frame (`RETURN-N-KEEP-CONTROL`) and leave
one value on the stack for the `*THROW` or return that follows (qcp2
816-829). The stack is `..., [tag,] v1, ..., vn, FIX n`.

1. `n` := the pointer of the word at `sp` (not popped), whatever its
   data type: neither row checks the type (1290, 1301), unlike 7.2 step
   1; the compiler always pushes `FIX n` (qcp2 507, 511, 822, 829). `n`
   is checked as 7.2 step 2 checks it, with the values at `sp - n` to
   `sp - 1`.
2. `THROW-N`: `catch_tag` := the typed pointer of the word at `sp - n -
   1`; search by the uncaught-only variant of 9.2; `a` := the catch
   block.
   `RETURN-N-KEEP-CONTROL`: `a` := `ap`.
3. `m` := find the receiver from `a - 3` (6.1).
4. If it wants: pop `n`; for `i` from 1 to `n - 1` offer the word at
   `sp - n + i` to `m` (mode `next`), stopping at `done`; `x` := the word
   at which it stopped, or the word at `sp`; `sp` := `sp - n`; push `x`
   whole. `t` := `x`.
5. If it does not want: the CADR lowers `sp` by a register value minus
   1 without popping `n` (`XTHROW-N-SINGLE-VALUE`, 1318-1320). For
   `RETURN-N-KEEP-CONTROL` the value is `n`: `sp` := `sp - n + 1`, which
   leaves `v1` and `v2` on the top for `n` >= 2. For `THROW-N` the
   register has been overwritten by the search with a PDL-buffer index.
   `t` is not changed on this path. The runtime stops `UNIMPLEMENTED`
   with a report on both (15, NU2).
6. Deliver `t` to the instruction's destination (section 2, "The
   keep-control rows deliver").

### 7.6 `THROW-SPREAD` and `RETURN-SPREAD-KEEP-CONTROL` (1322-1359)

The list form of 7.5. `l` := the typed pointer of the popped word.
`THROW-SPREAD`: `catch_tag` := the typed pointer of the word at `sp`
(not popped); search by the uncaught-only variant of 9.2; `a` := the
catch. `RETURN-SPREAD-KEEP-CONTROL`:
`a` := `ap`. `m` := find the receiver from `a - 3`.

* It does not want: `t` := the CAR step on `l`; push `t`.
* `l` is `NIL`: offer `NIL` to `m` with mode `none`; push `NIL`.
* Otherwise: as the loop of 7.4 (with its bound) with `m` as the
  receiver, ending with `t` := the value it stops at; push `t`.

The push is `t` with CDR code 0 (`(PDL-PUSH) M-T`).

## 8. Returns with open blocks or ADI (14.8 steps 1 and 6)

### 8.1 Open blocks at a return (`QMDDR-THROW`, 1479-1486)

Replaces the stop of instruction contract 14.8 step 1 (`ap` differs from
`ipmark`). `lm_return_open(vm, t)`: `catch_tag` := `FIX 0`,
`catch_action` := `NIL`, `catch_count` := `NIL`; then the unwind loop of
9.3 with `t` as the value. A tag of `FIX 0` skips every open block but
an unwind-protect (9.3 step 2), so a return runs the cleanup of each
unwind-protect open in the frame, innermost first, and then, when `ap`
equals `ipmark`, continues the return at 14.8 step 2 (9.4 step 1).
Without an unwind-protect this drops the open blocks and returns.

### 8.2 ADI at a return (`QRAD1`, 936-949)

Replaces the stop of 14.8 step 6 (`%%LP-CLS-ADI-PRESENT` set in `c`).
`lm_return_adi(vm)`, after `sp` := `ap - 4`:

1. `sp` := `ap` while the offer runs (`QRAD1`, 938). Offer `t` with mode
   `last` to the ADI of the returning block, whose call state is at `ap -
   3` (6.2): the frame's own ADI, not the receiver of 6.1. The answer is
   not read.
2. Flush the ADI of the block at `ap` (3.3).

Then 14.8 continues at step 7 with `sp` below the ADI. In 8.2 `t` is
the value being returned, so a receiver gets the last value through the
return itself. The micro-stack-saved and stack-group cases of 14.8 stay
as they are.

## 9. Throw and unwind

### 9.1 Entry

**`*THROW`** (`XTHROW`, 1363-1374). The CADR's restart for the error
handler is `XTHROW` itself (`RESTART *THROW`, error table 2237).

1. `catch_action` := `NIL`. If function metering is enabled
   (instruction contract 14.4 step 4), stop as open decision D3 says
   (the CADR runs this assignment in the meter call's delay slot).
2. `catch_count` := `NIL`.
3. `t` := the typed pointer of the popped word (the value).
4. `catch_tag` := the typed pointer of the popped word (the tag).
5. If `catch_tag` is `T` or `FIX 0`, go to the unwind loop (9.3).
   Otherwise search (9.2), then the unwind loop.

**`*UNWIND-STACK`** (`XUWSTK`, 1280-1286; restart 2160): `catch_action`
:= the typed pointer of the popped word; the metering stop of step 1;
`catch_count` := the typed pointer of the popped word; then steps 3 to
5.

`lm_throw(vm, value)` is steps 3 to 5 with the three words already set.

### 9.2 Search (`XTHC0`, `FIND-CATCH`, 1375-1477)

The search runs before any frame or block is changed (the arguments are
already popped and the `A-CATCH-` words set) and finds whether the tag
is caught. Words are read raw (the CADR reads PDL-buffer words directly and
transports a word read from memory, which for frame words never
forwards); every address read must lie between the regular PDL's origin
and `sp`, else stop with a report.

1. `d` := 0; `b` := `ap`; `a` := `ipmark`. If `a` differs from `b`, go
   to step 3.
2. **Active** (`FIND-CATCH1`): `c` := the call state at `a - 3`. If its
   `da` = 0, the search fails: go to step 5. `b` := `b - da`. Go to
   step 4.
3. **Open** (`FIND-CATCH2`): if the word at `a` is the `*CATCH` word and
   the word at `a + 1` (which must be at or below `sp`, 12) is
   `catch_tag` or `NIL`, the search succeeds with
   `a`: go to step 5. Otherwise `c` := the call state at `a - 3`.
4. **Down** (`FIND-CATCH4`): if `%%LP-CLS-TRAP-ON-EXIT` is set in `c`,
   `d` := `a`. `a` := `a - do` of `c`; it must stay above the PDL's
   origin and below its old value, else stop with a report. If `a` = `b`
   go to step 2, else step 3.
5. If the search failed, or succeeded with `d` nonzero (a frame marked
   trap-on-exit would be passed), trap `THROW-TRAP` (error table 2263,
   `XTHC-ERROR`, 1387-1401) with `M-A` := `catch_tag`, `M-B` :=
   `catch_count`, `M-C` := `catch_action`, `M-D` := `DTP-LOCATIVE`
   pointer `d`, `M-E` := `NIL` on failure or `FIX a` on success, `t`
   unchanged. Its proceed sets `catch_tag`, `catch_count` and
   `catch_action` from `M-A`, `M-B` and `M-C` and runs the search again
   from step 1. Otherwise the search returns `a`.

**The uncaught-only variant** (`FIND-CATCH-CHECK`, 1404-1408), used by
4.5, `THROW-N` and `THROW-SPREAD`, runs the same walk but traps only when
the search fails: a success with `d` nonzero returns `a` without a trap
(the trap then comes at the `*THROW` that follows). Its proceed also
runs the search again; the instruction's popped words and partial
results are held in the continuation (12.1).

The search compares the tag only with a block's first argument: an
unwind-protect (tag `T`) matches only a throw of `T`, which does not
search. A catch-all (`NIL`) matches every tag.

### 9.3 The unwind loop (`XTHRW7`, `XTHRW2`, 1487-1504, 1601-1606)

Runs with `t` the value and the three `A-CATCH-` words set. Repeat:

1. If `ap` equals `ipmark`, unwind the active frame (9.4).
2. `i` := `ipmark`. The block at `i` is resumed (9.5) when its function
   word is the `*CATCH` word and its tag `g` (the typed pointer of the
   word at `i + 1`) satisfies, in this order: `g` is `T` (an
   unwind-protect: always resumed); else not when `catch_tag` is `FIX 0`
   or `T`; else `g` is `NIL` (catch-all) or `g` is `catch_tag`.
3. Otherwise skip it: `ipmark` := `i - do` of the call state at `i - 3`,
   with the bound check of instruction contract 12.12 (below `i`, at or
   above `ap`).

Skipped blocks are not popped; their words go when the frame below is
unwound or resumed.

### 9.4 Unwind the active frame (`XTHRW1`, `XTHRW1A`, `XTHRW1B`, 1608-1645)

1. If `catch_tag` is `FIX 0` (a return, 8.1), continue the return at
   14.8 step 2 (`QMDDR0`) with `t`; the loop ends.
2. If `catch_count` is not `NIL`: `catch_count` := `(catch_count - 1)
   mod 2^32` (the whole word). If bit 23 of the result is set (the
   count was 0), the count has run out (`XUWR1`): if `catch_action` is
   not `NIL`, call it (9.6); otherwise continue the return of this frame
   at 14.8 step 2 with `t`. The loop ends.
3. If `qbbfl` is set, `lm_unbind_block(vm)` (instruction contract 15.9).
4. `c` := the call state at `ap - 3`. `ipmark` := `ap - do`; `sp` := `ap
   - 4`. If `da` = 0 the throw has passed the stack group's first frame:
   call the action (9.6). If `%%LP-CLS-ADI-PRESENT` is set in `c`, flush
   the ADI (3.3) without offering a value.
5. `ap` := `ap - da`; the new `ap` and the `ipmark` of step 4 are both
   checked as 14.8 step 7 checks them. `qbbfl` := bit
   16 of the exit state at the new `ap - 2`. If
   `%%LP-EXS-MICRO-STACK-SAVED` is set there, stop `UNIMPLEMENTED`
   naming S3.5 and S3.7 (the CADR restores the saved micro-stack,
   `QMMPOP`, 1639).
6. Back to the loop (9.3).

An unwound frame's exit trap is not taken, its value is not delivered,
its stack closures are not copied (14.8 step 5 is not run), and `fef`
and `pc` are not restored until a block is resumed. Frames passed by a
throw of `T` or `FIX 0` are not checked for trap-on-exit (the search of
9.2, which checks, does not run for them).

### 9.5 Resume a catch block (`XTHRW4` to `XTHRW6E`, 1505-1599)

Resume the block at `i`, whose tag is `g`. `cs` := the call state at
`i - 3`.

1. **Find the restart pair.** If `%%LP-CLS-ADI-PRESENT` is clear in `cs`,
   there is none: go to step 5. Otherwise `e` := `i - 4`. Repeat: the
   word at `e` must be `DTP-FIX`, else stop with a report (the CADR
   traps `DATA-TYPE-SCREWUP ADI`, error table 2373, no proceed; 15,
   NU5). If its type is `ADI-RESTART-PC`, go to step 2. Otherwise
   (`XTHRW8`) bit 30 of the word at `e` must be set (else stop with a
   report, `ILLOP`); if bit 30 of the datum at `e - 1` is clear, there
   is none: go to step 5; else `e` := `e - 2`.
2. **Restart PC.** The word at `ap` must be a `DTP-FEF-POINTER` (else
   the CADR halts: stop with a report). In the exit state at `ap - 2`,
   `%%LP-EXS-EXIT-PC` := the low 15 bits of the pointer of the datum at
   `e - 1`; other bits unchanged. The micro-stack level in the info word
   is not read (the runtime has no micro-stack; design 5.4).
3. **Bindings** (`XTHRW6`). `lv` := the pointer of the word at `e - 3`
   (the bind-level datum below the restart pair, 25 bits), sign-extended
   from bit 24 (`BOXED-SIGN-BIT`, 1545): an empty special PDL, `sb - o` =
   -1, is stored as `177777777` and reads back as -1. `target` := `o + lv`. If `target` > `sb`, stop with a report
   (the CADR halts). Otherwise `lm_unbind_to(vm, target)` (instruction
   contract 15.9; it stops when `qbbfl` is clear before an unbind). Then
   bit 16 of the exit state at `ap - 2` := `qbbfl`.
4. Go to step 6.
5. **No restart pair** (`XTHRW9`): the CADR resumes the frame that
   opened the block instead, `i` := `i - da` of `cs`, which for a
   well-formed block is `ap` (the runtime stops with a report if it is
   not), with no binding restore and no binding-block pop. If `qbbfl` is set
   the runtime stops with a report (the frame's binding block would be
   left on the special PDL; 15, NU7). Compiled code always opens a catch
   with a restart pair (4.1, 4.2).
6. `ap` := `i`.
7. If `catch_tag` is not `T` and `catch_action` is not `NIL`, call the
   action (9.6).
8. **Values.** If `g` is neither `T` nor `NIL` (an ordinary catch),
   `x` := `t`. Otherwise (`XTHRW6E`) the block receives four values,
   the value, the tag, the count and the action: `rv` := find the
   receiver from `ap - 3` (6.1); if it wants, offer `t`, then
   `catch_tag`, then `catch_count` (mode `next` each), stopping at the
   first `done`; `x` := the value at which it stopped, or `catch_action`
   when all three were taken. If it does not want, `x` := `t`.
9. **Leave the block as a frame** (`QMEX1`, 808-813): `c` := the call
   state at `ap - 3` (`cs`, except after step 5), then
   14.8 steps 5 to 10 with `t` := `x`: no exit trap and no binding-block
   pop (step 3 has unbound to the catch's level). In step 6 the block's
   ADI receives `x` with mode `last` and is flushed (8.2); step 7 sets
   `ipmark` := `ap - do` and `ap` := `ap - da` (the frame that opened the
   block); step 9 restores `qbbfl` from bit 16 written in step 3 and
   `pc` := the restart PC written in step 2; step 10 delivers `x` by the
   block's destination.

After a resume the frame that opened the catch runs at the restart PC
with `sp` below the block's ADI (and any value slots the opener pushed
still there, holding the values), `ipmark` at the block that was open
before the catch, and the special PDL at the level it had when the catch
was opened.

### 9.6 The action (`XUWR2`, 1647-1657)

When a throw calls `catch_action` the CADR opens a micro-to-macro call
block with destination `D-MICRO` (`P3ZERO`, 11-28), pushes the action
(its typed pointer, CDR code 0, as `A-CATCH-ACTION` is always stored)
and `t` with `CDR-NIL` (1650-1651), and jumps to `MMCALL` with one
argument (1652), which leaves the current frame with the micro-stack
above the base saved as a block (`MLLV`) and activates the action. When
the action returns to `D-MICRO` the block comes back and its innermost
entry runs with the action's value as `t`. The runtime makes the same
call with the call package's entries and the stack-group package's
token list:

1. `lm_ucall_open(vm)`; push `catch_action` (CDR code 0) and `t`
   (`CDR-NIL`); `lm_ucall(vm, 1, tokens, n)` (instruction contract
   17.14, S3.5) with the token list below.
2. Before any of the three calls the throw has emptied the micro-stack
   of the misc instruction that started it, so no destination token
   (stack-group contract 7.4's `M-T-TO-STACK`, `QMDDR`, `QMDDL`) remains:
   * **The count ran out** (9.4 step 2). `XTHRW1` pops the whole
     micro-stack before `XTHRW1A` (1608-1612), and `XUWR1` then calls
     `XUWR2` (1644), so the list is one token, 2535, `XUWR1` + 1
     (`ucadr.sym` 2757 gives `XUWR1` 2534), whose instruction is `JUMP
     QMDDR0` (1645). When it runs, the return of the frame that was
     active at the call continues at 14.8 step 2 with `t` the action's
     value, as step 2's no-action case does with the thrown value.
   * **A catch was found** (9.5 step 7; a jump to `XUWR2`, 1562).
     `XTHRW5` has popped the micro-stack to the level the catch's ADI
     recorded, or to empty through `XTHRW9` (1530-1536, 1590-1599); the
     list is what lies above the base at that level.
   * **The throw passed the stack group's first frame** (9.4 step 4; a
     jump, 1628, after `XTHRW1` emptied the micro-stack): the list is
     empty, and the source says the action must not return
     (1653-1657).
3. The nonlocal package supplies token 2535's continuation (the return
   above); its entry in `strata/ucode.dl` `continuation_tokens` (the token
   registry of stack-group contract 7.4) names this section. S3.5 owns
   `lm_ucall`; S3.7 restores and runs the list when the action returns.

**Provisional (NQ-A).** Two points the source does not settle: what
lies above the base at the catch ADI's recorded level in the second
case, and what the CADR does when the action returns into an empty
list in the third. Experiment: the lockstep over a process reset
(`sys2/proces.lisp` 214) and an error handler throw with an action
(`eh/eh.lisp` 954), reading the saved block of the frame the action is
called from. Default: the second case's list is empty (a compiled catch
is opened at an instruction boundary, where the micro-stack holds only
its base), and an action that returns into an empty list stops
`UNIMPLEMENTED` with a report naming 9.6.

`*UNWIND-STACK` with an action (the error handler and process reset,
`sys2/proces.lisp` 214, `eh/eh.lisp` 954) is the only source.

## 10. Unwind-protect

### 10.1 The compiled shape (qcp2 860-901)

`(UNWIND-PROTECT body cleanup...)` compiles to:

1. `MOVE D-PDL` the restart PC; `MOVE D-PDL` `FIX 4`;
   `MISC D-IGNORE %CATCH-OPEN-MV` (4.2: four value slots, then the
   bind-level, restart and block-receiver pairs, then a catch block with
   destination 0).
2. `MOVE D-PDL` `T` (the block's tag).
3. The body to `D-LAST` (or `D-RETURN` when the whole form returns).
4. The restart PC: the cleanup forms, each to `D-IGNORE`.
5. `MISC dest %UNWIND-PROTECT-CONTINUE`.

On a normal exit the body's value activates the block, the `*CATCH`
entry returns it (5) and 8.2 stores it in the first slot: the slots hold
`value, NIL, NIL, NIL`. When a throw or a return passes the block, 9.5
resumes it with `value, tag, count, action` in the slots. Either way the
cleanup runs at the restart PC with the four slots on the top of the
stack.

### 10.2 `POP-OPEN-CALL` (`XPOP-OPEN-CALL`, 2915-2943)

Emitted with `D-IGNORE` to leave catch and unwind-protect blocks
without completing them, when a `GO` or `RETURN` jumps out (qcp2
2083-2099): the argument is 0 for a catch, the restart PC for an
unwind-protect.

1. If `ap` equals `ipmark`, trap `ILLEGAL-INSTRUCTION` (error table
   4021), no restart, nothing popped.
2. `t` := the pointer of the popped word (25 bits, data type 0).
3. `ipmark` := `ipmark - do` of the call state at `ipmark - 3`, with the
   bound check of 12.12. The block's words stay on the stack (`sp`
   unchanged).
4. If `t` = 0, deliver `t` by 6.6; done.
5. Otherwise (an unwind-protect): `x` := `2 * pc` (the byte offset of
   the instruction after this one); `pc` := `t`, checked as a branch
   target (instruction contract 11.4); push `FIX x`, `FIX 1`, `NIL`,
   `NIL`, each CDR code 0; `t` := `2 * t`; deliver `t` by 6.6.

The cleanup then runs with `FIX x, FIX 1, NIL, NIL` as its four slots,
and `%UNWIND-PROTECT-CONTINUE` returns to the instruction after the
`POP-OPEN-CALL`. Neither the block's ADI nor its bindings are touched:
an open block has no bindings of its own (2895-2898), and the compiler
unbinds to its own levels.

### 10.3 `%UNWIND-PROTECT-CONTINUE` (`XUWPCON`, 1242-1278)

1. `catch_action` := the typed pointer of the popped word; `catch_count`
   := the typed pointer of the popped word; `g` := the typed pointer of
   the popped word (the tag); `t` := the typed pointer of the popped
   word (the value).
2. `g` is `NIL` (normal exit): deliver `t` by 6.6.
3. `g` is `FIX 1` (from `POP-OPEN-CALL`): `t` := `pointer(t)` (data
   type 0); `pc` := `t / 2`; the instruction's destination is not
   delivered to. A `pointer(t)` that is
   odd or not a valid target (11.4) stops with a report (15, NU8).
4. Otherwise: metering as 9.1 step 1; `catch_tag` := `g`; continue as
   9.1 step 5 (tag `T` or `FIX 0` straight to the unwind loop, any other
   tag searched first). The CADR pushes `g` and pops it again
   (1252-1253); the stack is the same afterwards.

A cleanup reached by a return (8.1) gets the tag `FIX 0`, so step 4
resumes the return; reached by a throw it rethrows the same tag, value,
count and action.

## 11. How compiled forms use these operations

| Form | Code (qcp2) | Values end |
|---|---|---|
| `(CATCH tag body)` | restart PC; `%CATCH-OPEN` with the form's destination (`D-IGNORE`, `D-PDL` or `D-RETURN`); tag `D-NEXT`; body `D-LAST`; restart tag (1405-1467) | delivered by the block's destination |
| `(CATCH ...)` for N values | `%CATCH-OPEN-MV` with `FIX n`, destination `D-IGNORE` | in the `n` slots |
| `(MULTIPLE-VALUE-BIND (v...) form ...)` | the call of `form` with `MULTIPLE-VALUE` ADI: `%CALL-MULT-VALUE` or `%CALL0-MULT-VALUE` with `FIX n`, `D-IGNORE` (692-711; `qclap` 884-892) | in the `n` slots, popped into the variables |
| `(MULTIPLE-VALUE-LIST form)` | `%CALL-MULT-VALUE-LIST` or `%CALL0-...` (`D-IGNORE`), then the list in the slot (771-775) | the list slot |
| `(MULTIPLE-VALUE-PROG1 form ...)` to `D-RETURN` | `form` with target `RETURN`: count `T` (4.5), values forwarded to the frame's own receiver; the last left on the stack; the rest; `MOVE D-RETURN PDL-POP` (747-758) | the frame's receiver |
| `(VALUES a b ...)` to `D-RETURN` | `%RETURN-2`, `%RETURN-3`, or `FIX n` and `%RETURN-N` (797-809) | the frame's receiver |
| `(VALUES-LIST l)` to `D-RETURN` | `RETURN-LIST` with `D-RETURN` (842) | the frame's receiver |
| `(VALUES ...)` thrown or forwarded | `THROW-N`, `RETURN-N-KEEP-CONTROL`, `THROW-SPREAD`, `RETURN-SPREAD-KEEP-CONTROL` (816-829, 865-871) | the catch's or frame's receiver |
| `(*THROW tag form)` | tag `D-PDL`; form with target `THROW`; `MISC D-IGNORE *THROW` (777-781) | the catch's receiver |
| `(CATCH ...)` thrown or forwarded | `%CATCH-OPEN-MV` with count `NIL` or `T` (indirect receiver, 4.5), destination `D-PDL` (1421-1426) | the catch's or frame's receiver; the last value on the stack |
| `(MULTIPLE-VALUE-LIST (CATCH ...))` | `%CATCH-OPEN-MV-LIST`, destination `D-IGNORE` (1418-1420) | the list slot |

A callee that returns one value to a receiver wanting several stores it
in the first slot through 8.2 and leaves the other slots `NIL`.

## 12. Bounds and guest-writable values

Every word this package reads from a frame or ADI is guest-writable.
The runtime checks, and stops with a report on failure:

* every PDL address read or written lies between the regular PDL's
  origin and `sp` (instruction contract section 1), including the ADI
  words of 3.3, 6.2 and 9.5, the slot a block receiver stores into
  (6.3), and the targets of an indirect link (6.5);
* every walk moves strictly down: `ipmark` in 9.2, 9.3 and 10.2, `k` in
  6.1, 6.2 and 6.5, `j` in 3.3, `e` in 9.5; so each loop ends;
* `ap` restored in 9.4 and 9.5 as 14.8 step 7 checks it;
* counts: 4.5 (1 to 77), 7.2 (`n` >= 1 within the frame), 7.5 (as 7.2);
* the special PDL level of 9.5 step 3 at or below `sb`, and every unbind
  under 15.9's checks;
* a restart PC of 9.5 step 2, 10.2 or 10.3 as a branch target (11.4)
  when it becomes `pc`.

Every push is section 6.3's raw push with its PDL bound (open decision
D6 of the state contract). The CADR's halts (`ILLOP`) on a corrupted
ADI, and its `DATA-TYPE-SCREWUP` traps, are stops with a report here, a
deliberate divergence only on a corrupted stack.

Three bounds are deliberate divergences on reachable words:

* A catch block's tag at `i + 1` above `sp` (a block opened and its tag
  expression throwing or returning before the tag is pushed, as in
  `(CATCH (*THROW 'X 1) ...)`): the CADR compares the stale word above
  the stack; the runtime stops with a report (NU11).
* A block receiver's locative outside the regular PDL (6.3): the CADR
  stores through any address; the openers only ever build one into the
  PDL, so the runtime stops (NU11).
* Words of frames read during the search (9.2) are compared raw. The
  CADR transports a word it reads from memory rather than the PDL
  buffer, which differs only for an old-space tag during a collection
  (NU11; S3.3 decides whether frames can hold one).

### 12.1 Traps inside an instruction

A trap after an instruction has popped its arguments or changed an ADI
cannot be proceeded by running the instruction again. Each such site
names its continuation (instruction contract 12.2):

| Site | Live values | Proceed |
|---|---|---|
| `THROW-TRAP` in 9.2 from `*THROW`, `*UNWIND-STACK`, `%UNWIND-PROTECT-CONTINUE` | `t`; the `A-CATCH-` words from `M-A` to `M-C` | search again (9.2 step 1), then the unwind loop |
| `THROW-TRAP` in 4.5 (count `NIL`) | the popped count and restart PC or function word, which opener | search again, then the rest of 4.5 and the opener |
| `THROW-TRAP` in 7.5, 7.6 | `n` (not popped) or the popped list | search again, then the rest of the step |
| `ARGTYP CONS` and transport traps in the CAR and CAR-and-CDR steps of 7.4, 7.6, after an offer has changed the receiver | the receiver, the remaining list | stop `UNIMPLEMENTED` with a report (NU10) |
| allocation or `RPLACD` traps in 6.4, after the datum at `k - 1` is rewritten | the receiver, `x`, `c` | stop `UNIMPLEMENTED` with a report (NU10) |

Before any offer has changed an ADI, the CAR traps of 7.4 and 7.6 take
12.3's continuation with the popped list held.

## 13. Dependencies

* **S2.7** (instruction contract 14): `lm_call_open` and
  `lm_call_activate` (14.2, 14.4) for the openers; `lm_return` from step
  1 and its continuation at step 2 (`QMDDR0`) for 8.1 and 9.4; the steps
  5 to 10 of 14.8, entered with `c` given, for 9.5 step 9. These are
  one routine with three entry points, so every frame pop of a throw
  runs the same steps as a return.
* **S2.8** (instruction contract 15.9): `lm_unbind_block(vm)` for 9.4
  step 3 and `lm_unbind_to(vm, d)` for 9.5 step 3.
* **S3.5** (`docs/microcode-notes/callee-contract.md` section 3): the activation of a
  `DTP-U-ENTRY` function word, which runs the leave of 14.4 step 3,
  `QME1`'s checks, sets `ap` and the entry state, and runs the misc row
  named by the entry's `MICRO-CODE-ENTRY-AREA` word through
  `lm_misc_apply(vm, n, r, D-RETURN)`, whose delivery is `lm_return(vm,
  t)`. For entry 0 that row is misc 466 (`*CATCH`), whose operation is
  `lm_catch_entry` (5). The action call of 9.6
  uses `lm_ucall_open(vm)` and `lm_ucall(vm, nargs, tokens, ntokens)`
  (`docs/microcode-notes/callee-contract.md` 12.3), whose token list carries the throw's
  continuation.
* **The stack-closure copy** (instruction contract 14.8 step 5, callee
  contract 4.2, TODO.md): the copy of a
  `DTP-STACK-CLOSURE` into the heap with `VMA` = `NIL`, answering the
  `DTP-CLOSURE` of the copy, for 6.2 step 1.
* **S3.7** (`docs/microcode-notes/stack-group-contract.md` 7.4): restores the block when
  the action returns and runs its tokens, 2535 among them by its
  `continuation_tokens` entry (9.6), whose continuation this package
  supplies.
* **S3.3** (`docs/microcode-notes/allocator-contract.md`): the operation of its row
  `MISC 244` `NCONS` (`XNCONS`), `lm_cons(vm, car, NIL)` (allocator
  contract 12):
  a cons with the given car and cdr `NIL` in the default cons area by
  `lm_alloc` (section 3 there), returning its `DTP-LIST` typed pointer
  or trapping as allocation does (6.4).
* **Section 19.3 of the instruction contract** (misc primitives):
  `lm_rplacd(vm, x, v)`, the `RPLACD` step `XSETCDR1`, for `x` a
  `DTP-LIST` (the cons's cdr, by its CDR code) or a `DTP-LOCATIVE`. For a
  locative the CADR's dispatch `QRDCDT` sends it to the CAR store
  (`QRAR4`, uc-fctns 885): the word at the locative's pointer gets `v`'s
  typed pointer and keeps its own CDR code, so M5's slot stays
  `CDR-NEXT` (uc-fctns 884, 706-713; NU10's fixture checks it); 6.4 never passes another
  type, since the openers build only these two.
* **S3.7** (`docs/microcode-notes/stack-group-contract.md`): a throw past a stack
  group's first frame (9.4 step 4, `da` = 0) and frames with a saved
  micro-stack (9.4 step 5).
* **The trap package** (design 8.3): the `THROW-TRAP` continuation of
  9.2 step 5.

## 14. Worked examples

The frame of instruction contract 14.12 throughout: `fef` =
`FEF-POINTER 600000`, `ap` = `ipmark` = 5000, `sp` = 5004, the exit
state at 4776 `FIX 0`, `qbbfl` = 0; `o` = 3000000 and `sb` = 3000011.
`FOO` is a symbol, the instruction at halfword 40 runs with `pc` 41, and
the restart PC is `FIX 50` unless the example says otherwise. `msl` is
taken as 0 (NU1). Values are invented.

**N1. A catch that completes.** `(CATCH 'FOO 7)` to `D-PDL`:
`MOVE D-PDL FEF|n` pushes `FIX 50/NEXT` at 5005. `MISC D-PDL
%CATCH-OPEN`: pop it (`sp` 5004); 5005 = `1200000011` (level 11), 5006 =
`11224000000`, 5007 = `11200000050`, 5010 = `11210000000`; open: `z` =
5014, `do` = `da` = 14, 5011 = `1204206014` (destination 1, ADI), 5012 =
5013 = `FIX 0`, 5014 = `3600000000`; `ipmark` = `sp` = 5014. `MOVE
D-NEXT` pushes `FOO/NEXT` at 5015. `MOVE D-LAST` at halfword 47 pushes
`FIX 7/NIL` at 5016 and activates: 4776 := `FIX 50`, `qbbfl` := 0, `ap`
:= 5014, 5013 := `FIX 1000` (two arguments). The entry pops `t` = `FIX
7` and the tag (`sp` 5014) and returns: `c` is the word at 5011; `sp` := 5010; ADI:
offer `FIX 7` to 5011 with mode `last`: 5010 is a restart info word,
5007 has bit 30, 5006 is a bind-level info word, 5005 lacks bit 30:
`done`. Flush: `j` = 5007, `sp` 5006; `j` = 5005, `sp` 5004, bit 30
clear. `ipmark` := 5000, `ap` := 5000, `qbbfl` := 0, `pc` := 50,
destination 1: 5005 = `FIX 7/NEXT`, `sp` = 5005.

**N2. A throw in the same frame.** As N1 to 5015; the body is `(*THROW
'FOO 9)`: `FOO` at 5016, `FIX 9` at 5017, `MISC D-IGNORE *THROW`. `t`
= `FIX 9`, `catch_tag` = `FOO`, `sp` 5015, `catch_count` =
`catch_action` = `NIL`. Search: `a` = 5014 differs from `b` = 5000; the
word at 5014 is the `*CATCH` word and 5015 is `FOO`: found, `d` = 0.
Loop: `ap` differs from `ipmark`; the block at 5014 is resumed. `e` =
5010 is the restart pair; 4776 := `FIX 50`; `lv` = 11, `target` =
3000011 = `sb`: nothing unbound; bit 16 of 4776 := 0. `ap` := 5014. An
ordinary catch: `x` = `FIX 9`. Leave: `sp` := 5010; ADI offer `done`;
flush to `sp` 5004; `ipmark` = `ap` = 5000; `pc` 50; 5005 = `FIX
9/NEXT`. The final state equals N1's but for the value.

**N3. Bindings inside the catch.** As N2, but between 5015 and the
throw the frame binds two specials (`sb` = 3000015, `qbbfl` = 1, the
first binding flagged as a block start). The resume unbinds both
(`lm_unbind_to(vm, 3000011)`), which clears `qbbfl`; bit 16 of 4776 :=
0; the leave restores `qbbfl` = 0 from it.

**N4. A throw through a frame.** `(CATCH 'FOO (G))` with `G` =
`FEF-POINTER 660000` (fast, no arguments, no locals). As N1 to 5015;
`CALL0 D-LAST FEF|11` at halfword 47: `z` = 5021, `do` = 5, `da` = 21;
5016 = `1200602421`, 5017 = 5020 = `FIX 0`, 5021 = `G`; activate: 4776
:= `FIX 50`, `ap` = `ipmark` = 5021. `G` pushes `FOO` and `FIX 9` and
throws (`sp` 5021). Search: `a` = `b` = 5021; active: `c` is the word at 5016, `b`
:= 5000; down: `a` := 5014, differs from `b`: the catch, found. Loop:
`ap` equals `ipmark`: unwind `G`: `ipmark` := 5014, `sp` := 5015, no
ADI, `ap` := 5000, `qbbfl` := bit 16 of 4776, 0. Loop: resume 5014 as
N2: 5005 = `FIX 9/NEXT`, `pc` 50.

**N5. Unwind-protect, normal exit.** `(UNWIND-PROTECT 7 cleanup)` to
`D-PDL`, restart PC `FIX 60`. 5005 = `FIX 60/NEXT`, 5006 = `FIX
4/NEXT`; `%CATCH-OPEN-MV` pops both (`sp` 5004); slots 5005 to 5010 =
`NIL/NEXT`; 5011 = `1200000011`, 5012 = `11224000000`, 5013 =
`11200000060`, 5014 = `11210000000`, 5015 = `13200005005` (locative to
5005, bit 30), 5016 = `11204400404`; open: `z` = 5022, `do` = `da` =
22, 5017 = `1204011022` (destination 0), 5022 = `3600000000`. `MOVE D-PDL
'T` at 5023; `MOVE D-LAST FEF|7` at halfword 57 pushes 5024 and
activates (4776 := `FIX 60`, `ap` = 5022). Return of `FIX 7`: `sp` :=
5016; offer `last`: 5016 is a block receiver with `m` = 4: 5016 :=
`11204400403`, 5015 := `13200005006`, 5005 := `FIX 7/NEXT`. Flush: `j`
= 5015 (`sp` 5014), 5013 (`sp` 5012), 5011 (`sp` 5010, bit 30 clear).
`ipmark` = `ap` = 5000, `pc` 60, destination 0. The cleanup runs; then
`MISC D-PDL %UNWIND-PROTECT-CONTINUE` pops `NIL` (5010), `NIL` (5007),
`NIL` (5006), `FIX 7` (5005); the tag is `NIL`: 5005 = `FIX 7/NEXT`.

**N6. A throw through an unwind-protect.** As N1 to 5015 (catch `FOO`
at 5014), then an unwind-protect opened in the catch's body with
restart `FIX 60`: slots 5016 to 5021, level pair 5022 and 5023, restart
pair 5024 and 5025, receiver pair 5026 (`LOC 5016|P`) and 5027
(`11204400404`), block 5030 to 5033 with 5030 = `1204007433` (`do` 17,
`da` 33); `T` at 5034. The body throws `FIX 9` to `FOO` (`sp` 5034).
Search: 5033's tag `T` does not match; down by 17 to 5014: found. Loop:
5033 is an unwind-protect: resume it. 5027 is not a restart pair; 5026
has bit 30; 5025 is: 4776 := `FIX 60`; level from 5022. `ap` := 5033.
`g` is `T`: the receiver from 5030 (destination 0) wants: offer `FIX 9`
(5016), `FOO` (5017), `NIL` (5020), all `more`; `x` := `NIL`. Leave:
`sp` := 5027; offer `last`: 5021 := `NIL`, 5027 := `11234400400`;
flush to `sp` 5021; `ipmark` := 5033 - 17 = 5014; `ap` := 5000; `pc` 60.
The cleanup runs; `%UNWIND-PROTECT-CONTINUE` pops `NIL`, `NIL`, `FOO`,
`FIX 9` (`sp` 5015) and throws again: the catch at 5014 is resumed as
N2, 5005 = `FIX 9/NEXT`, `pc` 50.

**N7. A return through an unwind-protect.** In N5's frame, a body to
`D-RETURN`: `MOVE D-RETURN FEF|7` with `ipmark` 5022. 8.1: `catch_tag`
:= `FIX 0`; the loop resumes the block at 5022 (tag `T`) with `FIX 7`,
`FIX 0`, `NIL`, `NIL` in 5005 to 5010; the cleanup runs at 60;
`%UNWIND-PROTECT-CONTINUE` pops them and goes to the loop with `FIX 0`;
`ap` = `ipmark` = 5000: the frame returns `FIX 7` from 14.8 step 2.

**N8. `POP-OPEN-CALL` out of an unwind-protect.** In N5's frame at
`ipmark` 5022, a `GO` out of the body: `MOVE D-PDL FEF|r` at halfword 52
pushes `FIX 60`; `MISC D-IGNORE POP-OPEN-CALL` at 53 (`pc` 54): `t` := 60;
`ipmark` := 5000; `pc` := 60; push `FIX 130` (`2 * 54`), `FIX 1`,
`NIL`, `NIL`. The cleanup runs; `%UNWIND-PROTECT-CONTINUE` pops them and
sets `pc` := 54. The block's words remain for the `POPPDL` that follows.

**M1. `MULTIPLE-VALUE-BIND (A B) (F)`.** `F` = `FEF-POINTER 670000`
(fast, no arguments, no locals) does `PUSH-NUMBER 1`, `PUSH-NUMBER 2`,
`MISC D-IGNORE %RETURN-2`. Caller: 5005 = `F/NEXT`, 5006 = `FIX
2/NEXT`; `MISC D-IGNORE %CALL0-MULT-VALUE`: pop both (`sp` 5004); slots
5005, 5006 = `NIL/NEXT`; 5007 = `3200005005`, 5010 = `11204400202`;
open: 5011 = `1204006014`, 5014 = `F/NEXT` (whole word); activate: `ap`
= `ipmark` = 5014. `F` pushes 5015 = `FIX 1/NEXT`, 5016 = `FIX 2/NEXT`.
`%RETURN-2`: receiver from 5011, destination 0: itself; wants. Offer
`FIX 1/NEXT`: 5010 := `11204400201`, 5007 := `3200005006`, 5005 := `FIX
1/NEXT`; `more`. Return `FIX 2/NEXT`: `sp` := 5010; offer `last`: 5010
:= `11234400200`, 5007 := `3200005007`, 5006 := `FIX 2/NEXT`; flush:
`j` = 5007, `sp` 5006, bit 30 clear. `ipmark` = `ap` = 5000;
destination 0; `t` = `FIX 2/NEXT`. The caller's slots hold 1 and 2.

**M2. One value to two slots.** As M1, but `F` ends `MOVE D-RETURN
FEF|k` with `FIX 5`: the return offers `FIX 5` with mode `last`: 5005
:= `FIX 5/NEXT`, 5010 := `11204400201`; 5006 stays `NIL/NEXT`.

**M3. A caller that wants one value.** `F` of M1 called by `CALL0 D-PDL
FEF|n` (no ADI): `%RETURN-2` finds the receiver without ADI and returns
`FIX 1/NEXT`; the caller's 5005 = `FIX 1/NEXT`.

**M4. Through a `D-RETURN` frame.** `H` calls `F` of M1 with `CALL0
D-RETURN`; `H` was called by M1's `%CALL0-MULT-VALUE`. `F`'s
`%RETURN-2` finds the receiver by chaining from `F`'s call state
(destination 2) by its `da` to `H`'s, which has the ADI: `FIX 1` goes to
the first slot. `F` returns `FIX 2` to destination 2, so `H` returns it
at once; `H`'s return stores it in the second slot (8.2).

**M5. `MULTIPLE-VALUE-LIST (F)`.** `%CALL0-MULT-VALUE-LIST` pushes 5005
= `DTP-SYMBOL 0/NEXT`, 5006 = `3200005005`, 5007 = `11205400000`, and
the block at 5010 to 5013. `F`'s first offer conses `c1` = `(1)`, 5006
:= `c1`'s typed pointer, and stores `c1` into 5005; the return of `FIX
2` conses `c2` = `(2)` and sets the cdr of `c1` to `c2`; the flush
leaves `sp` = 5005, which holds the list `(1 2)`.

## 15. Unverified points

The numbers are stable names, cited from code and tests: a point that
evidence settles leaves the list and its number is not reused.

* **NU1. The micro-stack level in a restart pair.** `%CATCH-OPEN` stores
  the CADR's micro-stack pointer (1849, 1875, 1900), which depends on
  the dispatch of a misc instruction and is not machine state the
  runtime keeps. It is never read back by the runtime (9.5 step 2), but
  the word is guest-visible. Provisional value: 0 for a misc executed
  from the instruction loop. Experiment: a reference fixture that opens
  a catch and reads the info word at `f - 4`, at each destination. If
  the reference differs, the runtime stores its value; if it varies by
  context, the lockstep excludes bits 0-5 of the word with a reason.
* **NU2. The single-value paths of `THROW-N` and
  `RETURN-N-KEEP-CONTROL`.** By the microcode as read (7.5 step 5) they
  lower `sp` by a register value minus one without popping the count:
  for `RETURN-N-KEEP-CONTROL` this leaves the first two values on top;
  for `THROW-N` the register holds a PDL-buffer index the runtime does
  not have. Either is a microcode bug or a misreading, and both are
  reachable from compiled code: `(*THROW tag (VALUES a b))` caught by a
  single-value catch emits `THROW-N` (qcp2 777-781, 816-822), and a
  `MULTIPLE-VALUE-PROG1` of `VALUES` returned to a single-value caller
  emits `RETURN-N-KEEP-CONTROL`. Experiment: reference fixtures `(CATCH
  'X (*THROW 'X (VALUES 1 2)))` and `(F)` with `F` ending in
  `(MULTIPLE-VALUE-PROG1 (VALUES 1 2) 3)`, called for one value,
  comparing `sp`, the top words and the value delivered. Default: stop
  `UNIMPLEMENTED` with a report; if the reference shows the reading, the
  runtime follows it for `RETURN-N-KEEP-CONTROL` and keeps the stop for
  `THROW-N`, whose amount depends on PDL-buffer state.
* **NU3. `%RETURN-N` with a count of 0.** The CADR reads the word above
  `sp`. The compiler emits `RETURN-LIST NIL` for `(VALUES)` (qcp2 802),
  so the count is at least 4 in compiled code. Default: stop.
* **NU4. Counts outside 1 to 77 in 4.5.** The CADR deposits the count
  in 6-bit fields and pushes `max(n, 1)` slots; a count of 0 then halts
  at the first stored value. Default: stop at the opener. Experiment:
  the S1.8 FEF census of `MULTIPLE-VALUE` counts in System 100 code.
* **NU5. `DATA-TYPE-SCREWUP ADI` and the ADI halts.** The CADR traps or
  halts on a non-fixnum or unflagged ADI word in the middle of a return
  or a throw. Compiled code never builds one; the runtime stops instead.
  No experiment needed unless the lockstep meets one.
* **NU7. A catch block without a restart pair.** Only a catch called as
  an ordinary function (not opened by 4.1 or 4.2) has none; the CADR
  then returns from the opening frame without popping its binding block.
  Experiment: none in compiled code; the interpreter's `CATCH` in the
  S3.10 Listener run. Default: as 9.5 step 5, stopping when `qbbfl` is
  set.
* **NU8. The return offset of `POP-OPEN-CALL`.** 10.2 pushes `2 * pc`
  with `pc` the halfword after the instruction, from the CADR's byte
  location counter; 10.3 divides it back. Experiment: N8 as a reference
  fixture, comparing the pushed word and the final `pc`. Default as
  given.
* **NU9. The ADI layout as a whole** (`frame.json` `adi_layout`,
  provisional): N1, N5, N6 and M1 run as reference fixtures, comparing
  every word from the slots to the block, close it. If the fixtures
  cannot run, the layout as given stands and the lockstep over boot and
  Listener, which opens catches and multiple-value calls, is the check.
* **NU10. Traps in the middle of a multiple-value step.** A CAR, cons
  or `RPLACD` trap after an offer has changed an ADI (12.1) has no
  restart the runtime can build without the CADR's micro-stack. Default:
  stop. Experiment: a fixture returning `(VALUES-LIST l)` with an
  improper `l` to a `MULTIPLE-VALUE-LIST` caller, in the reference, to
  see the trap and its proceed. The same fixture checks the slot's CDR
  code after the locative `RPLACD` of 6.4.
* **NU11. The deliberate bounds of section 12** (a tag above `sp`, a
  block receiver outside the PDL, raw comparison during the search).
  Experiment: the lockstep over boot and Listener showing none taken;
  `(CATCH (*THROW 'X 1) 2)` as a reference fixture shows the CADR's
  result for the first. Default: stop.

* **NU12. The word a stack-closure copy leaves on the PDL** (6.2 step
  1). By the source the copy at an offer leaves one `FIX` pushed, so the
  offers that follow in `%RETURN-N`, `THROW-N` or
  `RETURN-N-KEEP-CONTROL` read shifted values and `RETURN-NEXT-VALUE`
  leaves an extra word in the frame. Experiment: on the reference,
  `%RETURN-N` with a stack closure among the first values, to a
  multiple-value receiver, comparing `sp` and the receiver's slots.
  Default: stop, as 6.2 step 1 does.

## 16. Catalog rows

`profiles/100/catalog/contracts.json` gives the 21 rows of section 2
(`MISC 254`, `255`, `256` to `260`, `295`, `302`, `303`, `309`, `310`,
`312`, `355`, `356`, `364`, `414`, `429`, `440`, `494`, `495`) with
this contract and status `specified`.
