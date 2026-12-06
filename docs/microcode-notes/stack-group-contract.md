# Stack-group contract: switching, resuming and sequence breaks

Specifies no code: microcode 323 implements what it describes. The design.md references are to design.md at 52fa4de.

This contract fixes what the runtime does when control passes from one
stack group to another: the stack-group object and the state it holds
while switched out, the leave and enter routines every switch shares,
the two miscellaneous instructions that switch (`STACK-GROUP-RESUME`,
`STACK-GROUP-RETURN`), the call of a stack group as a function, the
return out of a stack group's first frame, and the sequence break,
which is a switch to the scheduler that no instruction asks for (plan
S3.7 and S3.8; design 5.3, 5.4 and 8.3). It is written for the
implementer of the T0 interpreter, who works from it and the profile
tables alone; every statement cites the System 100 microcode or Lisp it
comes from.

Citations name files of the System 100 release by path and line:
`uc-stack-groups` is `sys/ucadr/uc-stack-groups.lisp`, `uc-call-return`
`sys/ucadr/uc-call-return.lisp`, `uc-page-fault`
`sys/ucadr/uc-page-fault.lisp`, `uc-interrupt`
`sys/ucadr/uc-interrupt.lisp`, `uc-macrocode`
`sys/ucadr/uc-macrocode.lisp`, `uc-parameters`
`sys/ucadr/uc-parameters.lisp`, `proces` `sys/sys2/proces.lisp`,
`sgfctn` `sys/sys/sgfctn.lisp`, `ltop` `sys/sys/ltop.lisp`, `ucadr.sym`
`sys/ubin/ucadr.sym`. Numbers are octal unless marked decimal. State
fields are those of `docs/state-contract.md` section 2.1; `A n` (and
`M n`, the same word for n below 40) is the
word at A-memory address n of the machine's A-memory (`lm_t`
`a_memory`; its words 0-37 are the M-memory); word fields are those of
`profiles/100/strata/word.dl`. Steps, traps and stops are given in the order
the microcode takes them, as in `docs/microcode-notes/instruction-contract.md`.

## 1. Rows and scope

| Row | Misc | Microcode | Section |
|---|---|---|---|
| `STACK-GROUP-RETURN` | 537 (351 decimal) | `SG-RETURN` (uc-stack-groups 494-523) | 8.2 |
| `STACK-GROUP-RESUME` | 542 (354 decimal) | `SG-RESUME` (480-491) | 8.1 |
| call of a `DTP-STACK-GROUP` | (activation, 14.4 step 2) | `SG-CALL` (386-447) | 8.3 |
| return out of the first frame | (14.8 step 7) | `QMXSG` (uc-call-return 921-933) | 8.4 |
| sequence break | (at a boundary) | `SBSER` (uc-page-fault 104-124) | 10 |

The misc numbers and argument counts are `strata/misc.dl`'s (defmic 232,
236). System 100 has no `%STACK-GROUP-RETURN-MULTI`: neither `strata/misc.dl`
nor the microcode defines it, so it has no row.

Outside this contract: the trap entry (`TRAP`, uc-interrupt 8-26), which
uses this contract's leave and enter (section 4, 5) but owns
`A-TRAP-MICRO-PC`, `%%SG-ST-PROCESSING-ERROR` and the error handler's
continuation (design 8.3); the debug and single-step dispatch loops
(`%%SG-ST-INST-DISP` other than main, section 5 step 12); stack-group
metering (state contract D3); and the device side of the 60 Hz,
keyboard and Chaosnet interrupts, which only raise the request this
contract delivers (section 9).

## 2. The stack-group object

A stack group is an array of type `ART-STACK-GROUP-HEAD` with a leader;
a `DTP-STACK-GROUP` word points at its header. Leader word i of the
stack group at address a is at a - 2 - i (`sg.json` `saved_block`
`rule`; E7 confirms on every group of four exported states). The
leader's 41 (decimal) words are `sg.json` `leader`; the microcode divides
them into three groups (uc-stack-groups 5-13):

* **Static**, read on every entry and never written by a switch:
  `SG-REGULAR-PDL` (1), `SG-REGULAR-PDL-LIMIT` (2), `SG-SPECIAL-PDL` (3),
  `SG-SPECIAL-PDL-LIMIT` (4), and `SG-INITIAL-FUNCTION-INDEX` (5), which
  only the return out of the first frame reads (8.4).
* **Saved block**: leader words 12 (`SG-STATE`) to 50 (`SG-PDL-PHASE`),
  31 decimal words, written as one block on every leave and read as one
  on every entry (`saved_block`; section 3).
* **Lisp-owned**: `SG-NAME`, `SG-UCODE`, `SG-TRAP-TAG`,
  `SG-RECOVERY-HISTORY`, `SG-FOOTHOLD-DATA`: no switch reads or writes
  them.

**The state word.** `SG-STATE` is a fixnum with the fields of `sg.json`
`state_fields`: the current state in bits 0-5, `SAFE` (bit 9), the
instruction dispatch (bits 10-11, `inst_dispatches`), the swap control
bits `SWAP-SV-OF-SG-THAT-CALLS-ME` (bit 20) and `SWAP-SV-ON-CALL-OUT`
(bit 21), and `IN-SWAPPED-STATE` (bit 22), set while the group's special
bindings are swapped out (section 6). The running group's state word is
`A-SG-STATE` (A 50, Lisp-visible `%CURRENT-STACK-GROUP-STATE`); the
leader copy is stale while the group runs.

**The states and their checks.** The state field is six bits, but every
dispatch on it uses its low four bits (uc-stack-groups 393, 447, 487,
506). Two dispatch tables decide what a state allows: `TRAP-ON-BAD-SG-STATE`
(369-383), the check before a switch to the group, and `D-SG-ENTER`
(450-464), what entering the group in that state does (section 7).

| Code | State | Check before switching to it | On entry |
|---|---|---|---|
| 0 | `SG-STATE-ERROR` | halt (`ILLOP`): stop | halt: stop |
| 1 | `SG-STATE-ACTIVE` | trap `WRONG-SG-STATE` | halt: stop |
| 2 | `SG-STATE-RESUMABLE` | allowed | continue at its PC; `t` is its own (7.1) |
| 3 | `SG-STATE-AWAITING-RETURN` | allowed | `t` := the value; return from its top frame (7.2) |
| 4 | `SG-STATE-INVOKE-CALL-ON-RETURN` | allowed | activate its open call (7.3) |
| 5 | `SG-STATE-INTERRUPTED-DIRTY` | halt: stop | halt: stop |
| 6 | `SG-STATE-AWAITING-ERROR-RECOVERY` | trap `WRONG-SG-STATE` | halt: stop |
| 7 | `SG-STATE-AWAITING-CALL` | allowed | `t` := the value; continue at its PC (7.1) |
| 10 | `SG-STATE-AWAITING-INITIAL-CALL` | allowed | activate its open call (7.3) |
| 11 | `SG-STATE-EXHAUSTED` | trap `WRONG-SG-STATE` | halt: stop |
| 12-17 | | halt: stop | halt: stop |
| 20-77 | | the CADR uses the low four bits | stop (SG2) |

A state field of 20 or more is never written by the microcode or by
System 100's Lisp (`sgfctn` 97 and the switch routines store states 0-11
only); the runtime stops with a report naming the field instead of
aliasing it (a deliberate divergence on a corrupted word; SG2).

## 3. The saved state

Every leave writes the saved block, and every entry reads it, word by
word as follows (uc-stack-groups 30-150 and 215-355; `sg.json`
`saved_state`). "Index" means a regular- or special-PDL position as a
`DTP-FIX` whose pointer field is the offset from the PDL array's data
origin, `QLPDLO` or `QLBNDO` below; a negative index is the pointer
field's two's complement in 25 bits (the pointer field, `word.dl`).

| Leader word | Written on leave | Read on entry |
|---|---|---|
| 12 `SG-STATE` | `A-SG-STATE` after the leave's state change (4 steps 3-4) | `A-SG-STATE` (5 step 4) |
| 13 `SG-PREVIOUS-STACK-GROUP` | A 51 | A 51 |
| 14 `SG-CALLING-ARGS-POINTER` | A 52 | A 52 |
| 15 `SG-CALLING-ARGS-NUMBER` | A 53 | A 53 |
| 16 `SG-TRAP-AP-LEVEL` | `trap_ap_level` | `trap_ap_level` |
| 17 `SG-REGULAR-PDL-POINTER` | index of `sp` | `sp` |
| 20 `SG-SPECIAL-PDL-POINTER` | index of `sb`, after the block of 4 step 6 | `sb` |
| 21 `SG-AP` | index of `ap` | `ap` |
| 22 `SG-IPMARK` | index of `ipmark` | `ipmark` |
| 23 `SG-TRAP-MICRO-PC` | A 54 | A 54 |
| 24 `SG-SAVED-QLARYH` | A 77 | A 77 |
| 25 `SG-SAVED-QLARYL` | A 100 | A 100 |
| 26 `SG-SAVED-M-FLAGS` | `DTP-FIX`, pointer field = `M-FLAGS` (A 26) with bit 17 (`%%M-FLAGS-STACK-GROUP-SWITCH`) set | `M-FLAGS` := the whole word, then bit 17 cleared (5 steps 9, 13) |
| 27-43 `SG-AC-K` to `SG-AC-ZR` except `SG-AC-T` | `DTP-FIX` 0 | ignored |
| 35 `SG-AC-T` | `t`, the whole word | `t`, only for state 2 (7.1) |
| 44, 45 `SG-AC-2`, `SG-AC-1` | `DTP-FIX` 0 | ignored |
| 46 `SG-VMA-M1-M2-TAGS` | `DTP-FIX` 0 | ignored |
| 47 `SG-SAVED-VMA` | `DTP-LOCATIVE` 0 | ignored |
| 50 `SG-PDL-PHASE` | index of `sp` | ignored |

The words written as constants and ignored on entry hold the CADR's
working registers and PDL-buffer pointer at the switch; the runtime has
none of them. They are state-contract exclusion X4: the comparison does
not read them, Lisp only copies them (the error handler's foothold,
`sys/eh/eh.lisp` 261-270), and `SG-PDL-PHASE` is recomputed by Lisp when
it moves a stack (X4). The values chosen are what the CADR writes on
the stack-group call path for `SG-SAVED-VMA` (uc-stack-groups 419) and
keep every word a valid fixnum or locative. The trap package overwrites
the ones its error-table entry names (design 8.3, Dependencies).

**Beyond the leader** a switched-out group holds, in its own arrays:
its regular PDL up to `sp` (frames in the layout of `frame.json`), its
special PDL up to `sb` (bindings, and the micro-stack blocks of design
5.4), and, while `IN-SWAPPED-STATE` is set, its own values of its bound
cells in the lower words of its binding pairs (section 6). The top
frame's exit state carries its saved PC and binding-block bit (4 step
7). These are the design 5.4 tokens' homes: the historical format holds
every runtime continuation as a micro-stack block (section 7.4), so the
runtime needs no state the historical format cannot hold.

**The machine's per-group registers.** These change on every switch:
`sp`, `sb`, `ap`, `ipmark`, `fef`, `pc`, `t`, `trap_ap_level`,
`M-FLAGS` (A 26), A 50-54, A 77, A 100, `A-QCSTKG` (A 46, Lisp-visible
`%CURRENT-STACK-GROUP`), and the derived PDL limits `A-QLPDLO`,
`A-QLPDLH`, `A-QLBNDO`, `A-QLBNDH`, `A-QLBNDRH` (A 457-463, state
contract section 1: derived from the current group, section 5 step 2).
The switch's temporary `A-SG-TEM2` (A 437) is written before it is
read (434-437), so it is not modelled (state contract section 1.2).
`A-SG-TEM` (A 440) and `A-SG-TEM1` (A 441) share their words with the
throw's `A-CATCH-COUNT` and `A-CATCH-ACTION`, and both outlive the
instruction that wrote them: a sequence break, a trap and an exhaustion
copy A 441 into the Lisp-visible A 52 without setting it (section 7,
SG4), and a throw to a tag that is not found reads both (state contract
section 1.2). They are the hidden fields `catch_count` (A 440) and
`catch_action` (A 441) of state contract section 2.1, which a saved
image carries. Every step of this contract that writes A 440 or A 441
writes that field.

## 4. Leave: `lm_sg_leave(vm, state, swap, tokens)`

`SGLV` (uc-stack-groups 30-150) with the micro-stack save of `MLLV`
(uc-call-return 556-577) and the frame leave of `QLLV-NOT-TAIL-REC`
(590-601). `state` is the state the group is left in, `swap` whether
its bindings are swapped out, `tokens` the continuations pending above
the base, innermost first (section 7.4; empty at a boundary and for a
misc instruction with destination `D-IGNORE`). `pc` is the halfword
index at which the group continues: the instruction after the
switching one, or the boundary's instruction for a sequence break.

1. `g` := A 46. If its data type is not `DTP-STACK-GROUP`: stop
   (`ILLOP`, 38).
2. `M-FLAGS` bit 17 := 1 (35).
3. The state field of A 50 := `state` (40).
4. If `swap`: swap the bindings out (section 6.1), then set bit 22 of
   A 50 (`SGLV3`-`SGLV4`, 63-100). The walk runs before step 6 adds a
   block, so it never sees the group's own new block.
5. The values of section 3 are taken now, except `SG-SPECIAL-PDL-POINTER`
   (step 9): `sp`, `ap`, `ipmark`, `M-FLAGS` with bit 17 set, `t`, before
   step 7 clears `M-QBBFL`.
6. **Save the micro-stack** (`MLLV`, uc-call-return 556-577). If
   `tokens` is not empty: if more than 40 tokens are pending, stop with
   a report (40 octal, 32 decimal, is the CADR's micro-stack depth,
   `CC-MICRO-STACK` in `sys/cc/lcadrd.lisp` 82, so no CADR block is
   longer; `MLLV` keeps its own return, so the CADR saves at most 37); if `sb` + 40 >= `A-QLBNDH` (the 25-bit difference not
   negative, 559-561), stop (`ILLOP`: `MLLV` calls the trap entry with
   `M-FLAGS` bit 17 set, which turns the trap into a halt, uc-interrupt
   10-11; by then steps 2-4 have changed the state word and swapped the
   bindings). The two checks together keep the block inside the
   special PDL array: the `n` <= 40 words go to `sb + 1` to `sb + n` <=
   `sb` + 40 < `A-QLBNDH` <= `A-QLBNDRH`, the array's end (section 11;
   `A-QLBNDH` never exceeds it, 5 step 2).
   Otherwise push each token, innermost first, as a raw write at `sb +
   1`, `sb` := `sb + 1`: a `DTP-FIX` whose pointer field is the token,
   with bit 30 (`%%SPECPDL-BLOCK-START-FLAG`, `frame.json`
   `specpdl_fields`) set on the first word pushed only; then set bit 17
   (`%%LP-EXS-MICRO-STACK-SAVED`) of the exit state at `ap - 2` (raw).
   The innermost token is therefore the lowest, flagged word (E7).
7. **Leave the top frame** (`QLLV-NOT-TAIL-REC`, 590-601). The exit
   state at `ap - 2`, read raw: bits 0-14 := (`pc` + 2 x
   (pointer(`fef`) - pointer(word at `ap`))) mod 100000, the formula of
   instruction contract 14.4 step 3 (the word at `ap` may be a stack
   group or other non-FEF, and the formula is applied to it unchanged;
   such a frame's PC is not read again, 7.2); bit 16 := `M-FLAGS` bit
   0 (`M-QBBFL`); the other bits are kept. Raw write. `M-QBBFL` := 0
   (601); the entry of the next group reloads `M-FLAGS` anyway.
8. **Clean the regular PDL** (`PDL-BUFFER-MAKE-ROOM`, 141-142, which
   writes the PDL buffer out through the original `sp`, not the words
   `SGLV` pushed above it, with the dumper's write test on each word,
   uc-page-fault 1463-1468): `lm_alloc_clean_pdl(vm, A-QLPDLO, sp)`
   (allocator contract sections 10 and 12), ascending, each word given
   the write test as a store at its own address, except that a
   `DTP-STACK-CLOSURE` word is passed over, as the dumper's test lets it
   through (`STACK-CLOSURE-TRAP-REALLY`, uc-stack-closure 31-34). A
   pointer into the extra PDL held only on this group's stack is copied
   out now, before another group's purge can reuse its storage. The
   CADR dumps only the words still in its buffer, and the runtime
   cleans from the origin; words below the buffer were tested when they
   left it, so the two differ only in when a copy is made (allocator
   contract U1). The order is the CADR's: after the bindings are
   swapped (step 4, whose writes have their own tests) and after steps
   6-7, before the saved block (step 9), so a copy the clean makes
   precedes the copies of step 9's tests. A stop inside the clean (an
   allocation the allocator cannot make) leaves the group with steps
   2-7 done.
9. Write the saved block (`SG-WRITE-BLOCK-FROM-PDL-BUFFER`, 152-159):
   the 31 (decimal) words of section 3 at `g - 2 - 12` down to `g - 2 - 50`, each
   a raw write followed by the typed write's write test (design 4.5).
   `SG-SPECIAL-PDL-POINTER` is the index of `sb` after step 6.
10. `M-FLAGS` bit 17 := 0 (150).

The CADR also writes `A-LAST-STACK-GROUP` (34), which only metering
reads (state contract D3); the runtime does not. The rest of the
PDL-buffer dump (moving words into memory, the phase word) has no
runtime counterpart: the runtime's PDL words are already in memory.

## 5. Enter: `lm_sg_enter(vm, g)`

`SGENT` (uc-stack-groups 215-355) with `SG-LOAD-STATIC-STATE` (172-203).
`g` is the stack group to enter; A 46 := `g` first (436, 522). Returns
`old`, the state field `g` held before entry.

1. If the data type of `g` is not `DTP-STACK-GROUP`: stop (`ILLOP`,
   175). `M-FLAGS` bit 17 := 1 (216).
2. **Static state.** Read `SG-REGULAR-PDL` and `SG-SPECIAL-PDL` by a
   typed read (the `TRANSPORT` kind, 178, 192), each must be a
   `DTP-ARRAY-POINTER`, and take each array's data origin and length
   (`GAHD1`; Dependencies, `lm_array_decode`). Read the two limits raw;
   each must be a `DTP-FIX`. Then `A-QLPDLO` := the regular origin,
   `A-QLPDLH` := origin + min(length, limit); `A-QLBNDO` := the special
   origin, `A-QLBNDRH` := origin + length, `A-QLBNDH` := origin +
   min(length, limit), where limit is the limit word's pointer field. A
   limit above its array's length is not an error: the CADR takes the
   length (186-188 for the regular PDL; 200-204 for the special PDL,
   where `POPJ-GREATER-THAN` returns before its delay slot when the limit
   is greater and otherwise runs it and returns, the reading the same
   form needs in `SFLUNPK-T-2`, uc-arith 735-737, so as not to run on
   into `SFLPACK-P`). This is the boot's rule too (boot contract B14).
   Each high limit
   is the first address past its stack, the convention of state
   contract section 3. The CADR's
   error-table annotations `SG-REG-PDL` and `SG-SPECIAL-PDL` (181, 195)
   mark the array accesses; a non-array there is a stop.
3. Read the saved block, leader words 12 to 50, raw (the reads of
   `SG-LOAD-BLOCK-INTO-PDL-BUFFER` dispatch `TRANSPORT-AC`, 166, which
   for the fixnums and the values saved here returns the word; any
   other outcome is a stop).
4. A 50 := `SG-STATE`; A 51-53 := words 13-15; `trap_ap_level` := word
   16 (228-233).
5. `sp` := `A-QLPDLO` + index(17), `sb` := `A-QLBNDO` + index(20),
   `ap` := `A-QLPDLO` + index(21), `ipmark` := `A-QLPDLO` + index(22),
   each index checked against its array (section 11) before the sum
   (236-245). Each is guest-writable
   (section 11): otherwise stop with a report.
6. **Restore the macro PC** (`QLLENT`, 259-261). If the word at `ap`,
   read raw, is a `DTP-FEF-POINTER`: it must open as a FEF
   (`lm_fef_open`, as instruction contract 14.4 step 4); `fef` := it,
   `pc` := `%%LP-EXS-EXIT-PC` of the exit state at `ap - 2`, and
   `localp_known` := true, since `QLLENT` also sets `A-LOCALP` from the
   frame's entry state (uc-call-return 699-702; state contract D7). If it
   is not a FEF, `fef` and `pc` are left for 7.2 or 7.3 to set; a state
   whose entry continues at the PC (2, 7) then stops with a report (the
   CADR would fetch from the previous group's location counter).
7. If the instruction-dispatch field of A 50 is not 0
   (`SG-MAIN-DISPATCH`): stop `UNIMPLEMENTED` (the debug and single-step
   loops, 267-272, are outside this contract).
8. **Restore the micro-stack** (`QMMPOP`, uc-call-return 907-918). If
   bit 17 of the exit state at `ap - 2` is set: clear it (raw write),
   then pop words from `sb` down, `sb` := `sb - 1` for each, until one
   with bit 30 set has been popped; each must be a `DTP-FIX` (otherwise
   stop, `ILLOP` 915), and must not lie below `A-QLBNDO` (stop with a
   report). A block of more than 40 words stops with a report (the CADR's
   micro-stack depth, 4 step 6), and each popped word must be a token of 7.4's
   closed set with pointer-field bits 14-24 clear, checked as it is
   popped. The tokens, listed upward from the flagged (lowest) word, are
   the pending continuations, innermost first (section 7.4).
9. A 54 := word 23; A 77 := word 24; A 100 := word 25; `M-FLAGS` :=
   word 26, the whole word (280-284).
10. If bit 22 of A 50 is set: swap the bindings in (section 6.2), then
    clear bit 22 of A 50 (286-325).
11. `t` := word 35 (`SG-AC-T`), the CADR's restore of `M-T` (327-331);
    sections 7.1 and 7.2 override it for states 7 and 3.
12. **Become active** (343-355). `old` := the state field of A 50. The
    state field of A 50 := 1 (`ACTIVE`); write A 50 to leader word 12,
    raw.
13. `M-FLAGS` bit 17 := 0 (351).
14. If `M-FLAGS` bit 18 (`%%M-FLAGS-DEFERRED-SEQUENCE-BREAK`) is set:
    the reinstatement test of instruction contract 15.6 (`SB-REINSTATE`,
    352): if the typed pointer of A 63 (`INHIBIT-SCHEDULING-FLAG`) is
    `NIL`, `sb_request` := 1 and bit 18 := 0.

The CADR checks the PDL buffer can hold the active frame (`SGENT1`,
257: `PDL-OVERFLOW REGULAR`, key 26440); the runtime has no buffer and
does not (state contract D6). It restores `VMA`, `M-1`, `M-2` and the
other `M` registers from the block (327-349); the runtime has none of
them (section 3).

## 6. Swapping bindings

The words are those of `frame.json` `special_pdl_records`: a binding is
a lower word (the displaced value, bit 30 marking a block's first
binding) and an upper word, a `DTP-LOCATIVE` to the bound cell; a
micro-stack block is a run of `DTP-FIX` words whose lowest is flagged by
bit 30. Every read below is by the `TRANSPORT-NO-EVCP` access kind
(design 4.5), so a cell holding an external-value-cell pointer is not
followed; every write is a raw write followed by the write test. A cell
may lie in the A-memory window (as `INHIBIT-SCHEDULING-FLAG`'s does);
the window device's reads are pure, so the swap reads and writes it
through the funnel like any cell.

**Swap one pair** at upper word address `u`: `c` := pointer of the word
at `u`; `d` := the word at `u - 1`; `z` := the word at `c`. Write `c`
:= typed pointer of `d` with the CDR code of `z`; write `u - 1` :=
typed pointer of `z` with the other bits (CDR code: the binding flags)
of `d`. A swap exchanges the cell's value with the saved one and keeps
each word's own flag bits.

### 6.1 Swap out (`SGLV3`, uc-stack-groups 66-98)

`j` := `sb`. While `j` > `A-QLBNDO`: read the word at `j`.
* If its data type is `DTP-LOCATIVE`: swap the pair at `j`; `j` := `j - 2`.
* Otherwise it is the top of a micro-stack block: while the word at `j`
  has bit 30 clear, `j` := `j - 1` (stop at `A-QLBNDO`); then `j` :=
  `j - 1` past the flagged word.

The walk goes from the innermost binding outward, so a cell bound twice
ends with its outermost saved value.

### 6.2 Swap in (`SGENT3`-`SGENT6`, 289-325)

`a` := `A-QLBNDO`. Loop: `a` := `a + 1`; if `a` > `sb`, done. Read the
word at `a`.
* If bit 30 is set, it is the first word of a binding block or of a
  micro-stack block: loop.
* Else if its data type is `DTP-LOCATIVE`: swap the pair at `a`; `a` :=
  `a + 1`; loop.
* Else (inside a micro-stack block): advance `a` while the word at `a +
  1` has bit 30 clear and `a + 1` < `sb`; loop.

The walk goes from the outermost binding inward, the reverse of 6.1, so
each cell ends with the group's innermost value. Both walks stay within
`A-QLBNDO` to `sb`, which section 11 bounds by the special PDL array,
and visit each word at most once.

## 7. Entry by state: `D-SG-ENTER`

After `lm_sg_enter`, the switch sets the linkage and dispatches on `old`
(`SG-ENTER`, `SG-ENTER-1`, `SG-ENTER-NO-PREV`, 430-464, 518-523): A 52
:= A-SG-TEM1 (A 441) and A 53 := `DTP-FIX` `r`, the argument count of
a call (8.3); a resume, a return, an exhaustion and a sequence break
store the CADR's stale `M-R` there, and the runtime stores `DTP-FIX` 0
(SG7). The value transmitted is A-SG-TEM
(A 440). Then:

### 7.1 States 2 and 7: continue

State 7 (`AWAITING-CALL`): `t` := A 440. State 2 (`RESUMABLE`): `t` is
the group's own `SG-AC-T` (5 step 11; the dispatch entry inhibits the transfer,
447-448, 455). Run the pending tokens (7.4), then the next boundary is
the group's instruction at `pc`.

### 7.2 State 3: return from the top frame

`t` := A 440, then `lm_return` from instruction contract 14.8 step 2
(`QMDDR0`, uc-call-return 757; the open-block check of step 1 is not
made). The top frame is the frame of the group's own stack-group call
(8.3), whose function word is a stack group, so its exit state is not
read; the return restores the caller from its exit state and delivers
`t` by the frame's destination. After the return, run the tokens left
pending by step 8 of section 5 (7.4).

### 7.3 States 4 and 10: activate the open call

`SG-ENTER-CALL` (467-474): `r` := `sp - ipmark`; activate the call
block at `ipmark` as instruction contract 14.4 does from its step 1, but
without the leave of step 3 (the dispatch's `NO-OP`, 474), so the
callee's frame is entered and `fef` and `pc` become the callee's. `t` keeps
the group's `SG-AC-T` (5 step 11). A preset group (`STACK-GROUP-PRESET`, `sgfctn` 83-97) has `ap`
= `ipmark` = 3 and the initial function and its arguments pushed from
index 3, so this enters the group's first frame, whose call state has
both deltas 0 (8.4). Then run the pending tokens (normally none).

### 7.4 Continuation tokens

Between boundaries the CADR keeps continuations on its micro-stack;
the runtime keeps them as a list of design 5.4 tokens, empty at every
boundary (the microcode checks the micro-stack holds only its base at
the start of an entry, 264-265, and at the main loop). A leave saves the
list as a block (4 step 6); an entry restores the top frame's block
(5 step 8); a return restores the caller's block (instruction contract
14.8 step 9, which the stack-group package completes here: the popped
tokens are pushed in front of the list). After the operation that
switched has finished, the runtime runs the list from the innermost
token, each with `t` as its value:

The tokens are the entries of `strata/ucode.dl` `continuation_tokens`, the
one registry of them: each entry gives the token's label, offset and
address and the contract section that gives its continuation, and a
contract that names a new token adds it there. A token runs by its
entry:

| Token | Runs |
|---|---|
| `M-T-TO-STACK` (uc-macrocode 518) | push the typed pointer of `t` with `CDR-NEXT`, the misc `D-PDL` delivery |
| `QMDDL` (uc-macrocode 799) | the misc `D-LAST` delivery: push with `CDR-NIL` and activate (instruction contract 14.4) |
| `QMDDR` (uc-call-return 756) | the misc `D-RETURN` delivery: `lm_return(vm, t)` from 14.8 step 1 |
| any other registry entry | the continuation of the section its `contract` field names: `XUWR1+1` the throw action's return (`docs/microcode-notes/nonlocal-contract.md` 9.6), `UAPLY4R+1` `lm_cont_apply_return(vm, t)`, `INTERNAL-APPLY`'s return (callee contract 12.4), `M-T-TO-CPDL` and `POP-PP-J` the numbers call-out's (`docs/microcode-notes/numbers-contract.md` 6.5), the EQUAL tokens the routine's resume (instruction contract 17.8) |
| an error-table key or a `RESTART` address | trap and restart (design 5.4), by the trap package (Dependencies) |
| anything else | stop with a report naming the token |

A token whose run stops (any funnel status, the work budget's
`LM_MEM_WORK_LIMIT` included, or a stop of the continuation it runs)
ends the loop: no further token runs, the stop propagates to the
operation that started the loop, and the state is as left at the
stop (instruction contract 3.2). The loop's work is counted in the
unit that runs it: the switching instruction, or the sequence break
of section 10.

A misc instruction that switches pushes the token of its destination
before the switch, as the CADR's misc dispatch does (`D-MISC-DEST`,
uc-macrocode 505-512, whose targets each make a `CALL 0` to the
routine): `M-T-TO-STACK` for `D-PDL`, `QMDDR` for `D-RETURN` (the return
of `MISC-TO-RETURN`'s call), `QMDDL` for `D-LAST` (the return of
`MISC-TO-LAST`'s), and nothing for `D-IGNORE`. The token words seen in
the band and three exported states are `M-T-TO-STACK`, `QMDDR` and
`UAPLY4R+1` (E7), each with pointer-field bits 14-24 clear; a token word
with any of those bits set stops with a report (design 5.4).

## 8. The operations

### 8.1 `STACK-GROUP-RESUME` (MISC 542): `SG-RESUME`

Arguments: the stack group `sg` and the value `v`, pushed in that
order.

1. Pop `v` (A 440 := its typed pointer), pop `sg` (`m` := its typed
   pointer) (482-483). A 441 := `NIL` (484).
2. Check `m`'s state: read leader word 12 of `m` raw (`GET-SG-STATE`,
   362-367; `m` is not checked to be a stack group first: if its data
   type is not `DTP-STACK-GROUP` the runtime stops with a report, since
   the CADR would read a word at an arbitrary address). Dispatch the
   state field by the check column of section 2: trap `WRONG-SG-STATE`
   with key 26635 (488) or stop. The trap is taken with both arguments
   popped.
3. `lm_sg_leave(vm, 7, true, d)`, `d` the token of the instruction's
   destination (7.4) (489-490).
4. Enter `m` without setting the previous group (`SG-ENTER-NO-PREV`,
   520-523): `lm_sg_enter(vm, m)`, then section 7.

A 51 of the resumed group is its own, unchanged: a resume does not
record who resumed it. The value of the instruction, if the resumed-from
group is ever continued, is the value transmitted to it then (7.1).

### 8.2 `STACK-GROUP-RETURN` (MISC 537): `SG-RETURN`

Argument: the value `v`.

1. A 441 := `NIL`. If `SAFE` (bit 9) of A 50 is clear: trap
   `SG-RETURN-UNSAFE`, key 26642 (497-499). The argument is still
   pushed.
2. `p` := A 51, the previous group; read its state as
   8.1 step 2 does. If the state is 7: trap `WRONG-SG-STATE` key 26646;
   if 10: trap key 26647; otherwise dispatch the check column: trap key
   26650 or stop (500-507).
3. Pop `v`; A 440 := its whole word (510; the CADR does not mask it).
4. `lm_sg_leave(vm, 7, true, d)` (511-513), then enter `p` as 8.1
   step 4 (514-523).

### 8.3 Calling a stack group

Activation of a call block whose function is a `DTP-STACK-GROUP`
(instruction contract 14.4 step 2 routes it here; the caller has been
left by step 3). `s` := `ipmark`, `r` := `sp - ipmark`, `m` := the word
at `s`.

1. **Enter the frame** (`FINISH-ENTERED-FRAME`, uc-call-return 95-106):
   `ap` := `s`; the entry state at `ap - 1` := `DTP-FIX` with
   `%%LP-ENS-NUM-ARGS-SUPPLIED` = `r` and `%%LP-ENS-LCTYP` kept from the
   old word, every other bit 0. `r` above 77 (the field's six bits)
   stops with a report.
2. Read `m`'s state word as 8.1 step 2 (`SG-CALL`, 390-393) and
   dispatch the check column: trap `WRONG-SG-STATE` key 26564, or stop.
3. **Safety** (395-400): if `m`'s `SAFE` bit is set, its state is not 7,
   and the `SAFE` bit of A 50 is set, its state must be 10, or trap
   `WRONG-SG-STATE` key 26571.
4. **Arguments** (402-410): if `r` = 0, A 440 := `NIL` and A 441 :=
   `NIL`; otherwise A 440 := the typed pointer of the word at `ap + 1`,
   the first argument, and A 441 := `DTP-LOCATIVE` `ap + 1`
   (`CONVERT-PDL-BUFFER-ADDRESS`, uc-call-return 3059-3064, deposits the
   address into a locative). The other arguments stay on the PDL: the
   argument list is the stack list A 441 points at.
5. **Leave** (412-423): the state for the caller is 3
   (`AWAITING-RETURN`); swap its bindings if `SWAP-SV-ON-CALL-OUT`
   (bit 21) of A 50 is set or `SWAP-SV-OF-SG-THAT-CALLS-ME` (bit 20) of
   `m`'s state word is; otherwise not. `lm_sg_leave(vm, 3, swap,
   tokens)`, `tokens` those pending at the activation: none, because
   an instruction has none and `lm_ucall`'s leave (callee contract
   12.3 step 2, `MLLV`) has already saved a micro-to-macro caller's
   tokens, `INTERNAL-APPLY`'s among them, as the left frame's block.
6. **Enter** (`SG-ENTER`, 430-437): A 437 := A 46; `lm_sg_enter(vm,
   m)`; A 51 := A 437, the caller. Then section 7 with this `r`.

The caller waits in the frame of step 1. When it is later resumed or
returned to in state 3, 7.2 returns from that frame, and the caller
receives the transmitted value at the call's destination.

### 8.4 Return out of the first frame

Instruction contract 14.8 step 7 finds `do` = 0: the frame is the
group's first, entered by 7.3 (`QMXSG`, uc-call-return 921-933). The
steps before it have popped the frame's binding block and set `sp` to
`ap - 4`.

1. `sp` := `ap` (921).
2. Read `SG-INITIAL-FUNCTION-INDEX` of A 46 by a typed read (the
   `TRANSPORT` kind); it must be a `DTP-FIX` whose pointer field is the
   index of `ap`, or stop (`ILLOP`, 924-931).
3. A 440 := `t` (928). `lm_sg_leave(vm, 11, true, none)`: the group is
   `EXHAUSTED` (932-933; `SG-RETURN-2`, uc-stack-groups 512-513).
4. Enter A 51, the previous group, as 8.1 step 4. No state check is
   made before entry; entering a group in a halting state stops (section
   2), and a previous group that is not a stack group stops at 5 step 1.

## 9. Sequence-break requests

`sb_request` is the CADR's interrupt-control bit 26 (state contract).
Four things set it; each also needs its source enabled in
`%SEQUENCE-BREAK-SOURCE-ENABLE` (M 34, `M-SB-SOURCE-ENABLE`; bits
`uc-parameters` 545-552, `SB-ON` in `proces` 1032-1060):

| Source | Enable | Sets `sb_request` when | Owner |
|---|---|---|---|
| 60 Hz clock | bit 3 (`M-SBS-CLOCK`, `:CLOCK` 10) | the tick handler finds the countdown expired (below) | `docs/device-contract.md` section 4 step 4 |
| Unibus input (the keyboard) | bit 1 (`M-SBS-UNIBUS`, `:UNIBUS` 2) | the interrupt handler stores a word into a channel whose buffer-end word has `%%UNIBUS-CSR-SB-ENABLE` set (uc-interrupt 143-146) | `docs/device-contract.md` 3.2 |
| Chaosnet receive | bit 2 (`M-SBS-CHAOS`, `:CHAOS` 4) | a packet is received (`sys/ucadr/uc-chaos.lisp` 79-80) | `docs/device-contract.md` section 13 |
| reinstatement | none | `INHIBIT-SCHEDULING-FLAG` returns to `NIL` with a break deferred | instruction contract 15.6; section 5 step 14 |

Bit 0 (`:CALL`) is obsolete: no microcode sets a request from it.

**The clock** (`INTRX0`, uc-interrupt 307-327), which the device
contract's 60 Hz tick (`lm_devices_tick`, its section 4) runs as its
step 4. At each boundary at
which one or more 60 Hz ticks fall due (design 11.1; the reference
raises one TV interrupt for several ticks due at one boundary,
`docs/reference.md`), the handler runs once:

* If `tv_clock_counter` (A 363) is greater than 0 as a signed 32-bit
  word: `tv_clock_counter` := `tv_clock_counter - 1`.
* Otherwise: `tv_clock_counter` := `A-TV-CLOCK-RATE` (A 170) - 1, and
  if bit 3 of M 34 is set, `sb_request` := 1.

Whether it runs at all is the device contract's (section 4: the tick
handler runs only under that section's TV interrupt condition; state
contract D5).

## 10. Taking a sequence break

**Where.** The CADR tests the request at the memory cycles that allow a
break: the instruction fetch of the main loop (`QMLP`, uc-macrocode
9-25) and the reads inside `CARCDR` and `QCDR-SB` (`sys/ucadr/uc-fctns.lisp`
50-59, 108-114). The runtime takes it at boundaries only (state
contract D8; instruction contract U8). A request raised inside an
instruction (by reinstatement, 5 step 14 or 15.6) is taken at the
boundary that instruction reaches; the CADR's reinstatement rewrites
the location counter to force the main loop's fetch (`SB-REINSTATE`,
uc-call-return 2753-2759), which is that boundary. A request raised by a
tick at boundary N is taken at boundary N + 1, after one instruction:
the CADR services the TV interrupt during the next instruction and
tests the request at the fetch after it. The second rule is provisional
(SG1).

**What replaces the stop.** The interpreter's boundary check
(`nothing_due`, `src/core/interp.c`) stops `UNIMPLEMENTED` on a pending
`sb_request`. It is replaced by `lm_sb_take(vm)`. A boundary's work is
done once, when the instruction before it completes, in this order:
`lm_sb_take`, then the boundary's ticks and events (design 11.1), so a
request raised inside the instruction is taken at this boundary and a
tick's request waits one instruction, as above. A run that resumes at a
boundary whose work is done starts with the next instruction, so where
a budget splits a run does not change it; a state image saved there
carries a waiting request in `sb_request`. The state recorded for the
boundary (the lockstep record, `docs/lockstep.md`) is the state after
the take: the reference's boundary is the dispatch of the scheduler's
first instruction.

**`lm_sb_take(vm)`** (`SBSER`, uc-page-fault 104-124). If `sb_request` is
0, return.

1. If any of bits 14-17 of `M-FLAGS` (`M-FLAGS-NO-SEQUENCE-BREAK`,
   `uc-parameters` 475) is set: stop (`ILLOP`, 105-106). None is set at a
   boundary in the runtime.
2. `sb_request` := 0 (107).
3. If A 63 (`INHIBIT-SCHEDULING-FLAG`), compared as a whole word, is
   not the `NIL` word: `M-FLAGS` bit 18 := 1 and return (`SB-DEFER`,
   121-123). The break waits for reinstatement.
4. `M-FLAGS` bit 18 := 0 (110).
5. If the typed pointer of A 101 (`%SCHEDULER-STACK-GROUP`) equals A 46:
   stop (`ILLOP`, 111-112; "the scheduler should have deferred").
6. `A-QLBNDH` := `A-QLBNDRH` (113). The raised limit only widens 4 step
   6's check, which has no tokens here, so it has no effect the
   comparison can see; the next entry reloads the limit.
7. `lm_sg_leave(vm, 2, true, none)`: the group is `RESUMABLE` with its
   bindings swapped, at `pc`, the boundary's instruction (the CADR backs
   its location counter up to refetch it, uc-macrocode 18-23).
8. A 440 := `NIL`; enter A 101 as 8.3 step 6 (`SG-ENTER`, 117-119): A
   437 := A 46, `lm_sg_enter`, A 51 := the interrupted group, A 52 :=
   A 441 (stale, SG4), A 53 := `DTP-FIX` 0 (SG7); then section 7 by the
   scheduler's state.

**The work budget.** The take is one unit of work of instruction
contract 3.2, its own and no instruction's: the dispatcher opens
it before step 1, and everything through step 8 adds
to that unit's count: the binding swap of step 7 (section 6), the
entry, and the pending tokens section 7 runs (7.4), a trap-and-restart
token that resumes a trapped instruction's continuation included,
however long that continuation walks. Any funnel status inside the
take, `LM_MEM_WORK_LIMIT` and `LM_MEM_SERVICE_LIMIT` included, ends it:
`lm_sb_take` returns false with the stop recorded as 3.2's stop of a
boundary step (the step named as the sequence break, the boundary's
`icount`, and the innermost token running when tokens run), and the
state is as the take left it at the refused access (3.2). The
boundary's tick and deliveries are units of their own and do not run
after the stop.

No instruction executes: `icount` and virtual time do not advance, and
the next step is the scheduler's instruction. The scheduler runs under
`WITHOUT-INTERRUPTS` (`proces` 704), so a request raised while it runs is
deferred, and a process that waits leaves `INHIBIT-SCHEDULING-FLAG`
bound to `T` in its own swapped bindings (`ltop` 863-872).

**The scheduler's side.** In System 100 the scheduler resumes a process
with `STACK-GROUP-RESUME` and destination `D-IGNORE` (`proces` 786),
and a process gives up the processor by calling the scheduler as a
function (`ltop` 872, `proces` 524). So a process interrupted by a
break is `RESUMABLE` (7.1, its own `t`), a process that waited is
`AWAITING-RETURN` (7.2), and the scheduler, left by its own resume,
is `AWAITING-CALL` with no block (7.1; E7 finds no block in the
scheduler in any state).

## 11. Bounds and stops

Every value this contract reads from a leader or a PDL is guest-writable.
Before using them:

* `g`, `m`, A 46, A 51, A 101: data type `DTP-STACK-GROUP`, and the
  leader words read lie in mapped memory (a fault is the pager's, a
  device is a stop).
* The PDL arrays: `DTP-ARRAY-POINTER` to an array whose data lies in
  mapped memory; limits `DTP-FIX` (a limit above the length is taken
  as the length, 5 step 2).
* Entry (5 step 5), with the exclusive high limits of state contract
  section 3: `A-QLPDLO` + 3 <= `ap` <= `ipmark` <= `sp` <
  `A-QLPDLH`; `A-QLBNDO` - 1 <= `sb` < `A-QLBNDRH` (the array's end; a trap may
  leave a group above its soft limit `A-QLBNDH`, uc-interrupt 21). A preset group (`ap`
  = 3) meets the first. Otherwise stop with a report.
* Leave (4): the same bounds hold for the running group by the call and
  binding contracts; the block push of 4 step 6 is bounded by its
  two checks, the token count and the room below `A-QLBNDH`.
* A micro-stack block popped (5 step 8) stays at or above `A-QLBNDO`.
* The swap walks (6) stay between `A-QLBNDO` and `sb`; each upper word's
  locative is followed by the typed read, which stops or faults on an
  address it cannot serve. Their reads and writes, and the token loop
  of 7.4, go through the funnel, so the work budget of instruction
  contract 3.2 bounds them in the unit that runs them.
* Leader word 5 (8.4) and the state words: `DTP-FIX`, or stop.

## 12. Interfaces

```c
/* Leave the current group (section 4). */
bool lm_sg_leave(lm_t *vm, unsigned state, bool swap,
    const uint32_t *tokens, unsigned ntokens);
/* Enter group g (section 5); *old gets its previous state field. */
bool lm_sg_enter(lm_t *vm, lm_q_t g, unsigned *old);
/* The switches of section 8, each including section 7. */
bool lm_sg_call(lm_t *vm, const uint32_t *tokens, unsigned ntokens);
bool lm_sg_exhaust(lm_t *vm);              /* 8.4, from 14.8 step 7 */
/* Section 10: take a pending sequence break at a boundary. */
bool lm_sb_take(lm_t *vm);
```

Each returns false when it stopped or trapped, with the stop recorded
as the interpreter's other steps record it. The rows of 8.1 and 8.2 are
misc handlers built on these. The tokens of 7.4 are run by one iterative
loop (never by recursion, so a chain of `1530` returns uses no host
stack), which
the misc handlers, `lm_sg_call`, `lm_sg_exhaust` and `lm_return` share.

## 13. Dependencies

* Instruction contract 14.4 (S2.7): activation calls `lm_sg_call` for a
  `DTP-STACK-GROUP` function, after the leave of its step 3; 14.8 step 7
  calls `lm_sg_exhaust` when `do` = 0; 14.8 step 9 returns the caller's
  popped tokens (5 step 8's pop) instead of stopping, and the return's
  caller runs them (7.4).
* Callee contract (S3.5): `lm_cont_apply_return(vm, t)` (its 12.4),
  the continuation of token 3116, `INTERNAL-APPLY`'s return; and
  `lm_ucall` (its 12.3), whose leave saves the caller's tokens before
  a stack-group function reaches 8.3.
* Trap package (design 8.3): `lm_trap(vm, key, continuation)` enters
  the error handler through `lm_sg_leave(vm, 6, true, tokens)` and the
  enter of 8.3 step 6 with A 45; it sets `A-TRAP-MICRO-PC` and
  `%%SG-ST-PROCESSING-ERROR` and writes the `SG-AC-*` words its error
  table names. `lm_trap_restart(vm, token)` runs an error-table key or
  restart address found in a block (7.4).
* Allocator contract (`docs/microcode-notes/allocator-contract.md`, S3.3):
  `lm_alloc_clean_pdl(vm, first, last)`, the write test on each regular
  PDL word from `first` to `last` ascending, never exempt as a store
  into the stack (its section 12), called by 4 step 8; and
  `lm_alloc_write_test`, the write test after each raw write of
  sections 4 and 6.
* Misc primitives (the instruction contract's array rows):
  `lm_array_decode(vm, a)`, `GAHD1`, the same interface the callee
  contract (section 17) names, giving an array's data origin and length
  as `GAHD1` computes them, here for a PDL array with a leader.
* Non-local contract (S3.6): writes `catch_action` (A 441, the CADR's
  `A-CATCH-ACTION`, shared with `A-SG-TEM1`; section 3) where the throw
  microcode does, so the stale word of 10 step 8 is the CADR's.
* Device contract (`docs/device-contract.md`, S3.4 and S3.12): its 60
  Hz tick (`lm_devices_tick`, section 4) runs the clock countdown of
  section 9, under its own section 4 conditions, and its
  keyboard delivery (3.2) and Chaosnet receive (13) set `sb_request`
  when section 9's conditions hold; the run loop calls `lm_sb_take` at
  a boundary where the request holds.

## 14. Worked examples

From the S0.7 Listener export (`s07v2-listener`, boundary 250000000);
leader and PDL words read with the exported page hash table and the
band (as in E7). Addresses octal.

**A process that waited.** The Keyboard process's group is at 10444530.
Its leader: `SG-STATE` (at 10444514) `FIX 34000003`: state 3
(`AWAITING-RETURN`), bits 20, 21 and 22 set; `SG-REGULAR-PDL-POINTER`,
`SG-AP` and `SG-IPMARK` all `FIX 202`; `SG-SPECIAL-PDL-POINTER` `FIX
45`; `SG-SAVED-M-FLAGS` `FIX 402042` (bits 1, 5, 10 and 17: the
switch flag is set, `M-QBBFL` clear); `SG-SAVED-VMA` `LOCATIVE 0`. The
regular PDL's data starts at 2674043. At index 172 is the caller's
function, `FEF-POINTER 2332552` (`PROCESS-WAIT`'s frame); at 177-202
the call block of `(FUNCALL SCHEDULER-STACK-GROUP)`: call state `FIX
4010` (destination 0, `D-IGNORE`; both deltas 10), exit state `FIX
53431`, entry state `FIX 0` (no arguments), function `STACK-GROUP
7745014`, the scheduler. This is 8.3: the caller's leave wrote `FIX
200135` at index 170 (exit PC 135, bit 16 set: the frame had bound
`INHIBIT-SCHEDULING-FLAG`), step 1 entered the frame at 202 with
`r` = 0, and 4 step 7 wrote the exit state of the stack-group frame:
(135 + 2 x (2332552 - 7745014)) mod 100000 = 53431, as exported. The
group's state word has bits 20 and 21 set, so 8.3 step 5 swapped: the
special PDL (data at 10444536) ends with the pair at indices 44-45,
lower word `SYMBOL 5` with bit 30 set and upper word `LOCATIVE
176776063`, the A-memory window word for A 63. The lower word holds the
group's own value of `INHIBIT-SCHEDULING-FLAG`, `T`, bound by
`PROCESS-WAIT`'s `WITHOUT-INTERRUPTS`. No exit state has bit 17 set:
the `FUNCALL` was an instruction, so no tokens.

**Resuming it.** The scheduler, running (its `SG-STATE` is stale at
`FIX 14000001`), executes `STACK-GROUP-RESUME` with `D-IGNORE`, `sg` =
`STACK-GROUP 10444530`, `v` = `NIL` (8.1). The check passes (state 3).
The scheduler is left in state 7 with no block. Enter: `A-QLPDLO` =
2674043, `A-QLPDLH` = 2674043 + 14700 = 2710743 (limit 14700, length
15000), `A-QLBNDO` = 10444536, `A-QLBNDRH` = 10450536, `A-QLBNDH` =
10450476 (limit 3740); `sp` = `ap` = `ipmark` = 2674245, `sb` =
10444603. The word at `ap` is a stack group, so `fef` and `pc` wait for
7.2. Bit 22 is set: 6.2 swaps every pair back from index 1 up, the pair
at 44-45 last; A 63 becomes `SYMBOL 5` again and the lower word the
scheduler's value. A 50 := `FIX 14000001` (state 1); written to the
leader. `old` = 3: 7.2 sets `t` := `NIL` and returns from the frame at
2674245: call state 4010 gives `ipmark` = `ap` = 2674235 (index 172),
`sp` = 2674241, destination `D-IGNORE`; the caller's exit state `FIX
200135` gives `M-QBBFL` = 1, `fef` = `FEF-POINTER 2332552`, `pc` = 135.
`PROCESS-WAIT` continues after its `FUNCALL`.

**A clock break.** A process runs with `INHIBIT-SCHEDULING-FLAG` =
`NIL`, `%SEQUENCE-BREAK-SOURCE-ENABLE` = 10 (`SB-ON :CLOCK`, `proces`
1115), `tv_clock_counter` = 0 and `A-TV-CLOCK-RATE` = 103. A tick falls
due at boundary N: `tv_clock_counter` := 102, `sb_request` := 1. The
instruction at N runs; at boundary N + 1, with `pc` = P, `lm_sb_take`
leaves the group in state 2 with its bindings swapped and its top
frame's exit PC = P, then enters the scheduler (A 101, `STACK-GROUP
7745014`), whose state is 7: `t` := `NIL`, and the scheduler's
`STACK-GROUP-RESUME` completes with no value delivered. A 51 := the
process's group. When the scheduler later resumes it (state 2), `t` is
its `SG-AC-T` and execution continues at P.

**A deferred break.** As above, but the process is inside
`WITHOUT-INTERRUPTS`: A 63 is `T`. `lm_sb_take` clears `sb_request` and
sets `M-FLAGS` bit 18; nothing switches. When the `UNBIND` that pops
the binding runs (instruction contract 15.11, `UNBIND-1`), the
reinstatement sets `sb_request` again, and the break is taken at the
boundary that instruction reaches.

**An exhausted group.** A preset group with initial function F returns
from F's frame: 14.8 reaches step 7 with call state `FIX 0` (both
deltas 0, as the scheduler's own first frame at index 0 shows). 8.4
checks `SG-INITIAL-FUNCTION-INDEX` = `FIX 3` against `ap`'s index 3,
transmits `t`, leaves the group `EXHAUSTED` and enters A 51.

## 15. Unverified points

* **SG1. The boundary of a clock break.** 10 takes a tick's request one
  instruction after the tick's boundary. On the CADR the TV interrupt is
  serviced at the first memory cycle after the boundary that allows
  interrupts, and the request is tested at the next main-loop fetch,
  which the stream hardware skips when the next instruction is the
  second halfword of the word already fetched (uc-macrocode 6-7).
  Whether writing the interrupt-control register forces that fetch (as
  the reinstatement's explicit location-counter write does) is not
  visible in the microcode. Experiment: the lockstep (design 13.1) over
  a window with clock breaks, comparing the boundary at which A 46
  changes. Default: N + 1; if the reference differs, the comparison
  defines the rule (for example, the first boundary at an even `pc` or
  after a transfer).
* **SG2. State fields 20-77.** The runtime stops; the CADR dispatches on
  the low four bits. No source writes such a field; a corrupted state
  word is the only way. Default: stop.
* **SG4. The stale `A-SG-TEM1`.** A sequence break, a trap and an
  exhaustion (8.4) store A 441 into A 52 without setting it. It is `NIL`
  when the last switch was a resume, a return or a call with no
  arguments, a locative after a call with arguments; a throw writes
  `A-CATCH-ACTION` there (uc-call-return 1245, 1284, 1367, 1400, 1484).
  The disk save also writes it (`A-COPY-BAND-TEM1`, uc-cold-disk 191,
  the band's starting track) and does not restore it when it swaps the
  world in again (175-176), so the next break sees that track. The runtime holds the
  word as the hidden field `catch_action`, with A 440 as `catch_count`,
  and these writers
  (section 3, Dependencies), and a saved image carries it (state
  contract 6.1), so a break after an image is loaded sees the CADR's
  value. Experiment: the lockstep over a break after a throw, and over
  a `THROW-N` to a tag that is not seen (its trap reads both words). If it
  cannot be run, the default is this contract: the field is kept and
  compared.
* **SG6. Binding contents while swapped.** That the lower word of a
  swapped pair holds the group's own value is confirmed for one pair
  (the Keyboard example); `frame.json` `special_pdl_records` remains
  provisional for the rest (design 5.3, E7).
* **SG7. `%CURRENT-STACK-GROUP-CALLING-ARGS-NUMBER` after a switch that
  is not a call.** `SG-ENTER-1` stores the pointer field of `M-R`
  (uc-stack-groups 440), which only a call sets (`SG-ENTER-CALL` and
  `QMRCL`); after a resume, a return, an exhaustion or a break the
  Lisp-visible A 53 holds whatever an earlier routine left in `M-R`. The
  runtime has no `M-R` and stores `DTP-FIX` 0. Experiment: the lockstep
  over a scheduler switch, reading A 53. If it differs, the state
  contract classifies A 53 after such a switch (an exclusion with a
  predicate, as X4).

## 16. Catalog rows

`profiles/100/catalog/contracts.json` gives `MISC 351`
(`STACK-GROUP-RETURN`, misc 537) and `MISC 354` (`STACK-GROUP-RESUME`,
misc 542), keyed by the decimal misc number as the catalog is, status
`specified`, citing sections 8.2 and 8.1.
