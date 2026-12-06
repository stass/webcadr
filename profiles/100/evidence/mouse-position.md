# Mouse position in A memory

Question: where the guest keeps the mouse cursor's position, in what
format and units, how a change of the I/O board's counters moves it, and
whether the host may read it between slices, so that the page can track
an absolute pointer by closed loop (read the position, send a relative
`mouse` event toward the host pointer).

Sources (spec role): microcode 323's symbol table `sys/ubin/ucadr.sym`
(the assembly of the release's microcode, `docs/source-map.md`),
`sys/ucadr/uc-track-mouse.lisp`, `sys/cold/qcom.lisp`
(`A-MEMORY-LOCATION-NAMES`, 967-1040), `sys/window/mouse.lisp` and
`sys/window/shwarm.lisp`. Numbers are octal unless marked decimal.

## Addresses

From `ucadr.sym` (`A-MEM` entries):

| Symbol | A memory | Meaning |
|---|---|---|
| `A-MOUSE-CURSOR-STATE` | 115 | 0 when tracking is off; 1 to 3 the cursor's drawing state (`qcom` 1026); a tagged fixnum, read by its pointer field (the checkpoint holds 01200000003: `DTP-FIX`, 3) |
| `A-MOUSE-X` | 116 | cursor column, relative to the mouse sheet (`qcom` 1027) |
| `A-MOUSE-Y` | 117 | cursor row, relative to the mouse sheet |
| `A-MOUSE-CURSOR-X-OFFSET`, `-Y-OFFSET` | 120, 121 | pattern's top left to its reference point |
| `A-MOUSE-X-SPEED`, `A-MOUSE-Y-SPEED` | 124, 125 | time-averaged speed (`qcom` 1033-1034) |
| `A-MOUSE-INTERNAL-X`, `-Y` | 542, 543 | internal position, untagged 32-bit |
| `A-MOUSE-PREVIOUS-INTERNAL-X`, `-Y` | 544, 545 | internal position last reported |
| `A-MOUSE-X-FRACTION`, `-Y-FRACTION` | 546, 547 | 1/1024ths carried between readings |
| `A-MOUSE-CURSOR-X`, `-Y` | 550, 551 | where the microcode last drew the cursor pattern |
| `A-MOUSE-LAST-H1`, `-H2` | 552, 553 | the words of 764104 and 764106 at the last reading |
| `MOUSE-X-SCALE-ARRAY`, `MOUSE-Y-SCALE-ARRAY` | 1700, 1720 | speed breaks and factors (`qcom` 1337-1338) |

`MOUSE-X` and `MOUSE-Y` are A-memory variables: `A-MEMORY-LOCATION-NAMES`
lists the A-memory words from 40 in order, and Lisp's `TV:MOUSE-X` and
`TV:MOUSE-Y` are those words (116, 117), not separate cells. Lisp cannot
hold a position that differs from `A-MOUSE-X`/`A-MOUSE-Y`. `MOUSE-INPUT`
keeps `MOUSE-LAST-X`/`MOUSE-LAST-Y` as its own previous reading
(`mouse.lisp` 81-85); that is history, not the position.

## Format and units

`A-MOUSE-X` and `A-MOUSE-Y` are fixnums: the microcode writes them as
`Q-POINTER` of the new value with data type `DTP-FIX`
(`uc-track-mouse` 268, 280), so the value is the 25-bit pointer field,
bit 24 its sign (`%%Q-POINTER` 0031 and `%%Q-BOXED-SIGN-BIT` 3001,
`qcom` 52-54; the microcode's `Q-POINTER` and `BOXED-SIGN-BIT`,
`uc-parameters` 97, 125). They are pixels of the mouse sheet, origin its top
left. The default mouse sheet is the main screen, at the top left of the
768-wide frame buffer, whose height is the screen's less the who-line's
(`shwarm` 1934-1939). The arrow's reference point is (`A-MOUSE-X`,
`A-MOUSE-Y`); the pattern is drawn at that point less the offsets
(`uc-track-mouse` 286-294, into 550 and 551), confined to the sheet
(`XOR-MOUSE-CURSOR-0`, 46-56).

## Scaling

Each reading (`TRACK-MOUSE`, 137-281) takes each counter's change as a
signed 12-bit value `d` (173-182). The speed becomes
`s - floor(s/16) - 1 + 4|d|` (`s` the old speed; the decay step is
skipped when `s` is 0) (183-208). The factor `f` is the one paired with
the first break greater than the new speed (pairs of break, factor at
1700 and 1720; 210-218, 231-239). The internal position moves by
`floor((d*f + fraction) / 1024)`, the remainder kept as the fraction
(220-228, 241-249). `MOUSE-SPEED-HACK` (`mouse.lisp` 222-236) stores
X factor `floor(2*scale*1024/3)` and Y factor `floor(3*scale*1024/5)`.
The defaults give, per count:

| New speed | X factor (gain) | Y factor (gain) |
|---|---|---|
| below 80 | 341 (1/3) | 307 (0.3) |
| 80 to 119 | 682 (2/3) | 614 (0.6) |
| 120 to 179 | 1024 (1) | 921 (0.9) |
| 180 to 319 | 1706 (5/3) | 1536 (1.5) |
| 320 and above | 2730 (8/3) | 2457 (2.4) |

The external position follows the internal one with one pixel of
hysteresis: when internal less previous-internal is not -1, 0 or 1,
`A-MOUSE-X` moves by that whole difference and previous-internal catches
up (251-281). So `A-MOUSE-X` moves in steps of at least 2 from rest, and
a 1-pixel correction alone does not show until more motion in the same
direction arrives.

The mapping is sign-preserving and monotone in `d` for a fixed state,
with a gain between 1/3 and 8/3 that grows with the speed the same event
raises. A proportional loop that sends `d` = error therefore overshoots
at speed (loop gain above 2 diverges). The simple convergent choice is
to send `k` times the error with `k*8/3` at most 1 (`k` = 3/8): no
overshoot in any tier, slower at low speed. Inverting the table from the
speed and fraction (124/125, 546/547) and the factors (1700/1720) is
faster but must predict how many readings of decay pass before the guest
reads the counters, which varies.

The microcode does not clip the position (229-230: clipping is left to
Lisp). Lisp clamps it to [0, width-1] by [0, height-1] of the mouse
sheet: `MOUSE-INPUT` (`mouse.lisp` 92-112) when the mouse process next
runs, and `MOUSE-WARP` (485-497) when a program warps it. Until the
mouse process runs, a reading may lie outside the sheet: a host clamps
both its target and the reading to the sheet before taking their
difference, or a correction computed from 790 lands after Lisp has
already moved the cursor back to 767.

## Reading between slices

`TRACK-MOUSE` runs in the 60-cycle work of the Xbus interrupt handler
(`uc-interrupt` 320), microcode with no macroinstruction inside it, so at
a macroinstruction boundary it has either not started or finished. A
slice can end anywhere, however: `lm_run` stops when its step budget runs
out, not only at a boundary (`docs/microcode-engine.md`). A read after
such a slice can fall inside `TRACK-MOUSE`, after it has stored 552/553
(176, 180) and before X and Y (268, 280), or between X and Y. Lisp's
writes (`MOUSE-INPUT`'s clamp, `MOUSE-WARP`, `MOUSE-SET-SHEET`) also set
X and Y in separate macroinstructions.

Motion the host sent but the guest has not read yet is in the counters,
not in A memory. What `TRACK-MOUSE` stores, and so what a host compares:

- It reads 764104 and then 764106 as whole bus words (140-151). A Unibus
  register reads into bits 15-0 with bits 31-16 zero (device contract
  1). 764104 is the Y counter in bits 11-0 and the tail, middle and head
  switches in bits 12-14; bit 15 reads 0. 764106 is the X counter in
  bits 11-0; bits 15-12, the raw encoder inputs, read 0 (device contract
  7.1). usim (`iob.c` 89-98) lays out the counters and switches the same
  way but puts the encoder inputs in 764106 bits 12-15 and clears the
  switch bits when 764104 is read; the comparison below holds for either,
  since 552 and 553 hold whatever the board returned.
- It stores each word unmasked: it subtracts the old copy from the word
  and adds the old copy back into `A-MOUSE-LAST-H1` (175-176) and
  `A-MOUSE-LAST-H2` (179-180), so 552 and 553 equal the words read, bit
  for bit, untagged. Only the deltas derived from them are masked
  (177-178, 181-182). Nothing else writes 552 or 553: they appear only in
  `uc-track-mouse` (148, 175-180) and their initial 0 (`uc-parameters`
  1250-1251). Lisp's own reads of 764104 (`MOUSE-REG1`, `mouse.lisp` 41,
  used by `MOUSE-BUTTONS` when the buttons buffer is empty) leave them
  alone; such a read clears CSR bit 4, which `TRACK-MOUSE` ignores.

So 552 and 553 equal the board's words exactly when no event has changed
the board since the last bus read by `TRACK-MOUSE`. They differ in two
legitimate cases, both of which mean "not yet read": an event arrived
after the last reading, or a slice ended between the bus reads (140-151)
and the stores (176, 180) and the host then offered an event. Events
whose sum leaves both words as they were (+1 then -1, same switches)
compare equal, which is right: nothing is outstanding. At a cold boot
552, 553 and the board all hold 0 before any reading, also with nothing
outstanding. The comparison has no false "not current" that persists:
the next reading stores the board's words.

The comparison does not cover the part of `TRACK-MOUSE` after the
stores: a slice that ends between 180 and 280 shows 552/553 equal to the
board with X or Y not yet moved. The rule therefore looks one slice
further: a reading at slice end N is current when 552 and 553 equal the
board's words at both N-1 and N and the host offered no event between
them. A `TRACK-MOUSE` that stored the words by N-1 has finished by N, and
one that runs in slice N with nothing new in the counters moves nothing.
This holds as long as a slice outlasts the rest of `TRACK-MOUSE` (about
a hundred microinstructions to the Y store at 280), which a slice of any
useful length does.

A rule using only 115-117 and the host's own event history does not
replace the comparison: the host knows when it offered its last event
but not whether the guest has read the counters since. A reading every
tick is guest time, a slice can be shorter than a tick, and a consumed
event can leave X and Y unchanged (low gain, hysteresis), so "X and Y
steady since my last event" can hold with the event still in the
counters. The comparison is exact and cheap; the host keeps it.

Readings stop altogether when `A-MOUSE-CURSOR-STATE` is 0 (139: a cold
boot leaves it 0) or when the guest reads the counters only at disk
completions (without `(si:setup-cpt)`, device contract 7.3). A host that
sees no current reading within a few frames stops correcting until one
arrives, and while 115 is 0 it does not run the loop. The counts
outstanding between two readings add up, so the bound below applies to
their sum.

The host's view, at a slice end and without side effects: A memory 115,
116, 117, 552 and 553 as raw 32-bit words, and the words a bus read of
764104 and 764106 would return (bits 31-16 zero) without the read's
effect of clearing CSR bit 4. A reading at slice end N is current when
552 and 553 equal those two words at N-1 and at N and the host offered
no event between them; 116 and 117 at N are then the position.

## Experiment

`lm boot --load-state` from the Listener checkpoint
(`assets/listener-sys-100-0.state`, which ran `(si:setup-cpt)`, so the
counters are read every tick), replaying
`tests/fixtures/100/listener-checkpoint.events` and then `mouse` lines at
boundaries 225,100,000 + n*100,000, with state images saved 50,000
boundaries after each; A memory read from the images' AMEM section. Two
runs, each from the checkpoint; each row starts from the row above it in
the same run.

| Run | After | X, Y | internal X, Y | Agrees with |
|---|---|---|---|---|
| both | checkpoint | 760, 923 | 0, 0 | `MOUSE-WARP` to (width-8, height-16) at boot (`mouse.lisp` 460-461) |
| 1 | `mouse 30 0` | 767, 923 | 30, 0 | speed 120, factor 1024; 790 clamped to 767 by Lisp |
| 1 | `mouse 0 -30` | 767, 896 | 30, -27 | factor 921: -27630/1024, fraction 18 |
| 1 | `mouse -1 1` | 767, 896 | 29, -27 | factor 341, fraction 683; X held by the hysteresis |
| 1 | `mouse -2000 -2000` | 0, 0 | -4199607, -4199130 | off by -2^22 each |
| 2 | `mouse 0 -1500` | 760, 0 | 0, -3600 | factor 2457; -3600 clamped to 0 |
| 2 | `mouse -1700 0` | 0, 0 | -4198837, -3600 | expected -4533: off by -2^22 |
| 2 | `mouse 1700 0` | 767, 0 | 0, -3600 | expected +4533: off by +2^22 |
| 2 | `mouse 0 1500` | 767, 938 | 0, 0 | clamped to 938: the main screen is 939 rows |

The scale arrays read 80, 341, 120, 682, 180, 1024, 320, 1706, 16777215, 2730
(X) and 80, 307, 120, 614, 180, 921, 320, 1536, 16777215, 2457 (Y): the
defaults. The last break is `MOST-POSITIVE-FIXNUM`, 2^24-1, so it is greater
than any speed; the comparison (215, 236) is between whole words with
the same tag, so their 25-bit pointer fields compare unsigned. Cursor X/Y at 550/551 equal X/Y (offsets 0) in
every image.

## Results

- Verified (experiment): the addresses of X, Y, speeds, internals and
  scale arrays; fixnum format; origin top left of the main screen;
  sheet 768 by 939; the scaling and hysteresis for |`d`*`f`| up to
  3.7 million; Lisp's clamp to [0, 767] by [0, 938].
- Verified (experiment): at |`d`*`f`| of 4.6 million and above the
  internal position moves by an extra 2^22 in the direction of `d`.
- Derived from source, and agreeing with both rows in sign and size:
  the jump is the guest's own arithmetic, not a fixnum-width artifact
  of the analysis (the internal words are untagged). The microcode
  divides `M-TEM` = `d`*`f` + fraction by 1024 with a byte load of bits
  31-10 into bits 21-0 that takes bits 31-22 from `A-TEM`
  (`uc-track-mouse` 227, 248), and `A-TEM` is `M-TEM`, location 33
  (`ucadr.sym`), so those bits are the dividend's own bits 31-22. They
  are all sign copies, making the load an arithmetic shift, exactly
  when -2^22 <= `M-TEM` < 2^22; outside it the result is off by a
  multiple of 2^22 toward the sign of `d` (exactly 2^22 while
  |`M-TEM`| < 2^23). The fraction is 0 to 1023, so at the top X factor
  2730 |`d`| up to 1536 is exact and 1537 is not. A host keeps the counts
  outstanding per reading within 1024, which is below the threshold
  under any factor table that tops out at 2730.
- Provisional, derived from source: a reading is consistent when 552
  and 553 equal the board's words at two successive slice ends with no
  event offered between them. The experiment that confirms it: a moving session saving a
  state image at every slice end of one tick, checking X, Y against the
  internal words and 552/553 against the board's counters. If it cannot
  be run, the rule stands as the safe default: it can only delay a
  correction.
- A mouse sheet other than the main screen (`MOUSE-SET-SHEET`) moves the
  origin and the clamp; the host does not know its bounds. A loop that
  sees no progress toward its target for a few readings treats the
  position as clamped and stops.
- Limitations: the loop undoes a guest warp (`MOUSE-WARP`, a menu moving
  the cursor) unless it corrects only when the host pointer moves. The
  addresses belong to microcode 323; a host uses them only with that
  microload and treats the values as untrusted (sign-extend the 25-bit
  field, bound the counts it sends).
