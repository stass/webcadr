# Numbers contract: bignum, flonum and small-flonum arithmetic

This contract fixes what the runtime does with numbers that are not
fixnums: how bignums, flonums and small flonums are laid out, how the
generic arithmetic dispatches on the types of its operands, what each
operation computes bit for bit, which results are consed and through
which interface, and where an operation traps, calls out to Lisp or
stops (design.md section 7, plan S3.11). It continues
`docs/instruction-contract.md` section 13 at the points where the
fixnum path leaves for "the bignum and flonum paths" (13.3, 13.9, 16.6):
every `UNIMPLEMENTED` stop those sections name for a number-class
operand, or for the overflow of `+ - * /`, `1+`, `1-`, `SETE-1+`,
`SETE-1-`, `MINUS` and `ABS`, is replaced by the behaviour given here.
DPB's bignum cases (13.8 steps 6-8) are not: they stay stops (section
1). It is written
for the implementer of the T0 interpreter, who works from it and the
profile tables alone.

All numbers are octal unless marked decimal; bit positions are decimal,
counted from bit 0. Citations name files of the System 100 release:
`uc-arith` is `sys/ucadr/uc-arith.lisp` (the line numbers of the
release file), `uc-parameters` `sys/ucadr/uc-parameters.lisp`,
`uc-alloc` `sys/ucadr/uc-storage-allocation.lisp`, `uc-array`
`sys/ucadr/uc-array.lisp`, `defmic` `sys/cold/defmic.lisp`, `rat`
`sys/sys2/rat.lisp`. Microcode labels are given so the reader can find
the routine. Word fields are those of `profiles/100/word.json`; number
fields are those of `profiles/100/objects.json` `numbers`. State fields
are those of `docs/state-contract.md` section 6.1. Error-table entries
are named as in `docs/instruction-contract.md` section 13: I-memory
address in octal, name and arguments as `ucode.json` `error_table`
gives them. A "unit in the last place" (ulp) is the value of bit 0 of a
mantissa.

## 1. Scope and rows

| Row | Routine | Operation |
|---|---|---|
| `QIND1 + - * /`, `QIND2 = > <`, `SETE-1+`, `SETE-1-`, `MISC 213 1+`, `214 1-`, `217 ZEROP`, `236 PLUSP`, `237 MINUSP`, `265`-`267 INTERNAL-< > =` | as in instruction contract 13.1 | the non-fixnum operands and the fixnum overflows of those rows (sections 6, 7) |
| `MISC 273 *PLUS`, `274 *DIF`, `275 *TIMES`, `276 *QUO` | `XMADD`, `XMSUB`, `XMMUL`, `XMDIV` (uc-arith 1019-1091) | `a + b`, `a - b`, `a * b`, `a / b` truncated, result in `t` |
| `MISC 370 *MAX`, `371 *MIN` | `XMAX`, `XMIN` (1402-1430) | the larger, the smaller (the number-class operands; the fixnum path is instruction contract 16.6) |
| `MISC 329 EQL` | `XEQL` (1318-1348) | EQ, or `=` for numbers of the same kind (section 8) |
| `MISC 407 ABS`, `239 MINUS` | `XABS`, `XMINUS` (887-902) | the absolute value of `a`, `-a` (the number-class operand and the overflow at `-2^24`, 5.7; the fixnum path is instruction contract 16.6) |
| `MISC 228 ODDP`, `229 EVENP` | `XODDP`, `XEVENP` (934-950) | T if `a` odd, even |
| `MISC 396 HAULONG` | `XHAUL` (998-1014) | the number of significant bits of `a`'s magnitude |
| `MISC 423 FIX` | `XFIX` (970-975) | the floor of `a`, an integer |
| `MISC 199 INTERNAL-FLOAT` | `XINTERNAL-FLOAT` (977-986) | `a` as a flonum |
| `MISC 425 SMALL-FLOAT` | `XSMALL-FLOAT` (988-996) | `a` as a small flonum |
| `MISC 299 FLOAT-EXPONENT`, `300 FLOAT-FRACTION`, `301 SCALE-FLOAT` | `XFLOAT-EXPONENT`, `XFLOAT-FRACTION`, `XSCALE-FLOAT` (863-883) | a float's exponent, its fraction, and `a * 2^n` |
| `MISC 305 %DIV` | `XDIV`, `QDIV` (1225-1288) | `a / b` as a rational in lowest terms |
| `MISC 541 %RATIO-CONS` | `XRATIO-CONS`, `MAKE-RATIONAL` (1290-1315) | a rational from two words, unchecked |

The misc names, numbers (catalog, decimal) and argument lists are
`defmic` 66, 98-99, 110, 146-149, 172-174, 182, 210, 253-254, 279,
290, 306, 309 and 445. `*PLUS` to `*QUO` are the misc forms of the ND1
`+ - * /`: the same routines entered after popping `b` into `t`
(`XMADD` 1020, then `QIADD`), with a return that pops the pushed result
again (`POP-PP-J`, 777-779), so the result is in `t` and the stack
holds neither argument.

Outside this contract, each listed in `TODO.md`: the remainder `\`
(`XREM`), `INTERNAL-\\` (GCD) and every bignum GCD (`uc-hacks`), `^`
(`XUPARROW`), `ASH`, the logical rows and `*BOOLE` with a bignum or a
float operand, LDB and DPB of a bignum, DPB's bignum results on a
fixnum word (instruction contract 13.8 steps 6-8: a byte past bit 31
`XDPB2A`, a byte that changes the sign, a result outside the fixnum
range at `RETURN-M-1`), `INTERNAL-FLOOR-1` and
`INTERNAL-FLOOR-2`, `%FLOAT-DOUBLE`, `%MULTIPLY-FRACTIONS`,
`%DIVIDE-DOUBLE`, `%REMAINDER-DOUBLE`, `BIGNUM-TO-ARRAY`,
`ARRAY-TO-BIGNUM`, `%COMPLEX-CONS` (`uc-array` 1359) and the obsolete
two-argument `FLOAT` (`MISC 424`, decimal; `defmic` lines 307-308, whose routine reads
only the word at `sp`). Each of these stops `UNIMPLEMENTED` when it
reaches a non-fixnum path. `%DIV` with a bignum operand also stops
there (section 7.6), because it needs the bignum GCD.

## 2. Representations

`objects.json` `numbers` carries the fields and constants below
(`fields`, `constants`), each with its citation in uc-arith.

**Fixnum.** Instruction contract 13.2. `NEGATIVE-SETZ` is -2^24 and
`POSITIVE-SETZ` is 2^24 (uc-parameters 127-128); the fixnums are the
integers from `NEGATIVE-SETZ` to `POSITIVE-SETZ` - 1. A `DTP-CHARACTER`
word is a fixnum to every routine here, as in 13.3.

**Extended number.** A `DTP-EXTENDED-NUMBER` word points at a header,
a `DTP-HEADER` word whose header type (bits 19-23, `word.json`
`header_types`) says which: `%HEADER-TYPE-FLONUM` (4),
`%HEADER-TYPE-COMPLEX` (5), `%HEADER-TYPE-BIGNUM` (6),
`%HEADER-TYPE-RATIONAL` (7). The header's rest field is bits 0-18
(`HEADER-REST-FIELD`, uc-arith 558).

**Bignum.** Header type 6; `BIGNUM-HEADER-SIGN` (bit 18) is the sign,
1 negative; `BIGNUM-HEADER-LENGTH` (bits 0-17) is `n`, the number of
digit words that follow. Digit `i` (1 to `n`) is the word at header + `i`;
digit 1 is the least significant. A digit is raw: its magnitude bits
are bits 0-30, bit 31 is 0, and it has no data type or CDR code. The
value is `(-1)^sign * sum(digit_i * 2^(31*(i-1)))`. A **canonical**
bignum has `n` >= 1, a non-zero top digit, and a value outside the
fixnum range; every bignum this contract makes is canonical (section
5.1). The object is `n + 1` words (`objects.json` `sizes`, kind
`bignum`). The header word carries CDR code 0.

**Flonum.** Header type 4, two words. The header holds
`HEADER-FLONUM-EXPONENT` (bits 8-18), an 11-bit exponent `E`, and
`HEADER-FLONUM-HIGH-MANTISSA` (bits 0-7), bits 24-31 of the mantissa
`m`; the second word is `DTP-FIX` with `m`'s bits 0-23 in bits 0-23
(`FLONUM-HEADER-HIGH-MANTISSA` 24-31 and `FLONUM-HEADER-LOW-MANTISSA`
0-23 name the same bits within `m`). `m` is a 32-bit two's-complement
fraction with the binary point after the sign bit, and the value is
`(m / 2^31) * 2^(E - 2000)` (`FLONUM-EXPONENT-EXCESS` 2000, that is
1024 decimal, uc-arith 604). A **normalized** mantissa has bits 31 and
30 different: `1/2 <= m/2^31 < 1` or `-1 <= m/2^31 < -1/2`. Zero is
`m` = 0 with `E` = 0. As consed here (`FLOPACK`, 788-812) the header
has CDR code `CDR-NEXT` and the second word CDR code `CDR-NIL`.

**Small flonum.** A `DTP-SMALL-FLONUM` word, nothing in memory. Its
pointer holds `SMALL-FLONUM-EXPONENT` (bits 17-24), an 8-bit exponent
in excess 200, and bits 0-16, bits 14-30 of the same 32-bit mantissa
form with the sign bit dropped (`FLONUM-SMALL-MANTISSA-FIELD`, 17 bits
at 14). The dropped sign is the complement of pointer bit 16 (mantissa
bit 30), which holds for normalized mantissas. Pointer 0 (exponent 0)
is zero. `SMALL-FLONUM-EXPONENT-OFFSET` (1600) converts the excess-200
exponent to excess 2000; `SMALL-FLONUM-MAX-EXPONENT` is 377 (uc-arith
568-583).

**Rational and complex.** Header type 7 or 5, rest field 0, then two
boxed words: numerator and denominator, or real and imaginary part.
Their arithmetic is Lisp (section 6.5); this contract conses rationals
only (section 7.6).

**Guest-written values.** Every field above is guest-writable through
`%P-STORE-CONTENTS`, `%P-DPB` and the like, so an operand need not be
canonical or normalized. The routines below are defined on every bit
pattern: they read the fields as given and run the steps as written.
The exceptions, where the microcode's result would depend on hardware
behaviour this contract does not fix, stop with a report (section 11).

## 3. The internal float form

Float arithmetic works on a pair `(m, E)`: `m` a 32-bit signed
mantissa as in section 2, `E` an exponent in excess 2000, held as an
unbounded integer while the operation runs (the microcode's 32-bit
register never wraps for the values reachable here). Zero is `(0, 0)`.

### 3.1 Unpacking

* **Flonum** (`ARITH-FLO`, 1623-1628; `ARITH-FLO-ANY`, 2015-2023;
  `ARITH-ANY-FLO`, 2090-2096; `GET-FLONUM`, 824-837): `E` from the
  header's bits 8-18; `m` = header bits 0-7 shifted to bits 24-31, OR
  the second word's bits 0-23. The header is read through the
  transporting header read (section 9.1), the second word as a raw
  word. Nothing is checked: a zero exponent with a non-zero mantissa,
  or an unnormalized mantissa, is used as it stands.
* **Small flonum** (`SFLUNPK-P-1`, 723-729; `SFLUNPK-T-2`, 732-738): the
  exponent field `x`; `m` = pointer bits 0-16 at bits 14-30, bits 0-13
  zero. `x` = 0: `E` = 0 and bit 31 of `m` is 0, so pointer 0 is `(0,
  0)` but a guest-made word with exponent 0 and non-zero bits 0-16 is a
  positive, non-zero pair with exponent 0 (it is not zero to `ZEROP`,
  and packing it underflows). Otherwise `E = x + 1600` and bit 31 = 1
  when pointer bit 16 is 0.
* **Fixnum** (`XFLOAT` 983-985, `ARITH-FIX-SFL` 1854-1857,
  `ARITH-FIX-FLO` 2109-2113, `GET-FLONUM-1-CHAR` 844-848): the fixnum's
  value `x` (13.2) normalized by 3.2 from `m = x`, `E = 2036`, `q` = 0.
  The result is exact: a fixnum has at most 25 significant bits.
* **Bignum** (`FLOAT-A-BIGNUM`, 2651-2702): with `n` the length, `t` the
  top digit and `s` digit `n - 1` (0 when `n` = 1), and `h` the number
  of significant bits of `t` (its `HAULONG`, 1 to 31):
  1. `h` = 31: `m = t`.
  2. `h` < 31: `m = t * 2^(31 - h) + floor(s / 2^h)` (31 bits, bit 30
     set), and the round bit is bit `h - 1` of `s`. If it is 1, `m`
     increases by 1; if that makes `m` = 2^31, `m` becomes 2^30 and
     the exponent below increases by 1.
  3. `E = 31*(n - 1) + h + 2000` (decimal 1024), plus 1 after a carry
     in step 2.
  4. A negative bignum's pair is negated by `FNEG` (3.3).

  `s` is read (before `t`) even when `h` = 31, but then only its bit
  31 would round, and that bit is 0 in every digit this contract
  accepts. Digits below `s` are never read: the conversion truncates,
  and rounds only on the one bit after the 31 kept bits when `h` < 31
  (half up, no sticky bits). A top digit of 0 gives `h` = 0, outside the
  routine's range: the runtime stops (section 11).

### 3.2 Normalizing and rounding (`FNORM`, `FRND`)

`FNORM` (2153-2224) takes `(m, E)` and `q`, 32 discarded bits below
`m`: the 64-bit two's-complement value `m * 2^32 + q` scaled so that
`m`'s binary point is after bit 31, with exponent `E + 1`. All shifts
below move the 64-bit pair `(m, q)` exactly: a left shift moves `q`'s
bit 31 into `m`'s bit 0 and shifts a 0 into `q`.

1. Look at `m`'s bits 28-31. If they are all 0 or all 1, shift left 3,
   `E = E - 3`; if `m` is now 0, the result is `(0, 0)` and `q` is
   dropped; otherwise repeat step 1.
2. `E = E + 1`. Then by bits 28-31: `0001` and `1110` shift left 2,
   `E = E - 2`; `0010`, `0011`, `1100`, `1101` shift left 1, `E = E -
   1`; the rest (`m` is normalized) are left as they are.
3. **Round** (`FRND`, 2212-2224): if `q` < 2^31 (unsigned), done. If `q`
   = 2^31 exactly and `m` is even, done. Otherwise `m = m + 1`
   computed in 33 bits, then renormalized: if the sum is 2^31 the pair
   becomes `(2^30, E + 1)`; if it is no longer normalized (`m` was
   `101...1` and became `-2^30`), it becomes `(-2^31 + 1, E - 1)`
   (example F13). The mechanism (`FRND2`, `FRND3`, `FRND4`): the
   rounding add shifts the 33-bit sum right once, its bit 0 going into
   `q`'s bit 31 and the old `q` shifted right below it; the
   renormalization then shifts left twice, the first restoring the
   sum's bit 0 (0 here, the sum being `-2^30`) and the second bringing
   in the old `q`'s bit 31, the round bit, which is 1 on this path. So
   the result is not `-2^31`. Otherwise `(m + 1, E)`.

So, for an input whose discarded bits are all in `q`, the result is
the exact value rounded to the nearest 32-bit normalized mantissa,
ties to even, except when rounding a negative mantissa up reaches -1/2
(step 3's `-2^31 + 1`). The microcode's comment (uc-arith 590-598) claims
proper rounding and does not mention this case. Overflow and underflow are not
checked here; `E` may leave 1 to 3777, and packing checks it (3.4).

### 3.3 Negation (`FNEG1`, `FNEG2`, 2249-2275)

`(m, E)` becomes `(-m, E)`, except: `m` = -2^31 (-1) becomes `(2^30, E
+ 1)`, and `m` = 2^30 (+1/2) becomes `(-2^31, E - 1)`, so a normalized
input stays normalized. `(0, E)` becomes `(0, E)`.

### 3.4 Packing

**Flonum** (`FLOPACK`, 794-820). In this order:

1. `E` <= 0: if `m` = 0, continue with `E` unchanged (a zero with a
   negative `E`, which only `SCALE-FLOAT` makes, is packed with `E mod
   2^11` in the exponent field). Otherwise floating
   underflow: if the A-memory word `A-ZUNDERFLOW` (uc-parameters 723,
   `docs/state-contract.md`) is NIL (its typed pointer equals
   `A-V-NIL`'s), trap 13530 `FLOATING-EXPONENT-UNDERFLOW FLO`; if it is
   not NIL, or the error handler proceeds, continue with `(0, 0)`.
2. `E` >= 4000 (2048 decimal): trap 13514 `FLOATING-EXPONENT-OVERFLOW
   FLO`. The entry has no restart.
3. Cons two words (section 9.2) at address `p`; write `p + 1` = `DTP-FIX`,
   `CDR-NIL`, pointer = `m`'s bits 0-23; then `p` = `DTP-HEADER`,
   `CDR-NEXT`, header type 4, `E` in bits 8-18, `m`'s bits 24-31 in
   bits 0-7. The result is `DTP-EXTENDED-NUMBER` pointer `p`, CDR code 0.

A flonum is always consed anew, even when the operation returns its
operand's value (`ABS` of a positive flonum, `INTERNAL-FLOAT` of a
flonum).

**Small flonum** (`SFLPACK-P`, 741-772):

1. **Round to 17 bits.** If bit 13 of `m` is 1, and bits 0-12 are not
   all 0 or bit 14 is 1, then `m = m + 2^13` and renormalize as in 3.2
   step 3: any sum of 2^31 or more (at most 2^31 + 2^13 - 1) becomes
   `(2^30, E + 1)` once step 2 clears bits 0-13 (`SFLPCK0`, 746-747;
   `FRND1` and `D-FRND`, 2217-2235). Otherwise no change.
   This is round to nearest, ties to even, on the 17 bits 14-30.
2. Clear bits 0-13 of `m`. If `m` is now 0, the result is
   `DTP-SMALL-FLONUM` pointer 0, pushed with `CDR-NEXT` and in `t`.
3. `x = E - 1600`. The word `DTP-SMALL-FLONUM` with pointer bits 0-16 =
   `m`'s bits 14-30 is pushed (CDR code `CDR-NEXT`) and is `t`.
4. `x` <= 0: underflow, as flonum step 1 with entry 13501
   `FLOATING-EXPONENT-UNDERFLOW SFL`; the result (pushed word and `t`)
   becomes `DTP-SMALL-FLONUM` pointer 0, `CDR-NEXT`.
5. Otherwise the exponent field (bits 17-24) of the pushed word and of
   `t` is `x`'s low 8 bits; then, if `x` > 377, trap 13504
   `FLOATING-EXPONENT-OVERFLOW SFL` (no restart), with that word on the
   stack.

`SFLPACK-T` (775-779) is the same followed by a pop: the result is in
`t` only. Which of the two a routine uses is stated where it matters
(section 6.1).

## 4. Float operations

Each takes two pairs `(m1, E1)` (the first operand) and `(m2, E2)` and
gives a pair (3.2's rounding included), or `t` = T or NIL.

### 4.1 Addition and subtraction (`FADD`, `FSUB`, 2132-2191)

`FSUB` negates the second operand (3.3) and adds. `FADD`:

1. If `E1 < E2`, exchange the operands. Let `d = E1 - E2`.
2. `d` = 0: `q` = 0. `d` from 1 to 31 (decimal): `q` = `m2`'s low `d`
   bits placed at the top of `q` (`m2 * 2^(32-d) mod 2^32`), and `m2`
   shifts right `d` bits arithmetically.
3. `d` = 32 (decimal): if `m2` = -2^31, set `m2` = -1 and `q` = 0 and
   continue at step 5; otherwise the result is `(m1, E1)` unchanged.
4. `d` > 32: the result is `(m1, E1)` unchanged, unrounded.
5. The 33-bit sum `m1 + m2` is shifted right one bit into `m`, its bit
   0 entering `q` at bit 31 (`q` shifts right one), and the pair is
   normalized and rounded by 3.2 with exponent `E1`.

For `d` <= 31 the result is the exact sum rounded to nearest, ties to
even. For larger `d` the smaller operand is dropped without rounding;
the one exception, `d` = 32 with a smaller mantissa of exactly -1,
subtracts one ulp of the larger (example F8).

### 4.2 Multiplication (`FMPY`, 2337-2357)

The 64-bit signed product `p = m1 * m2` (`MPY`, uc-arith 33-39). Its
high word `h` = `floor(p / 2^32)`; if `h` = 0 the result is `(0, 0)`.
Otherwise `m = h`, `q = p mod 2^32`, `E = E1 + E2 - 2000 + 1`; by
`m`'s bits 29-31, `000` and `111` shift `(m, q)` left 2 (`E - 2`),
`001` and `110` shift left 1 (`E - 1`); then round as 3.2 step 3. For
normalized operands this is the exact product rounded to nearest, ties
to even.

### 4.3 Division (`FDIV`, 2292-2334)

1. `m2` = 0: trap 14670 `DIVIDE-BY-ZERO` (no restart).
2. `m1` = 0: the result is `(m1, E1)`, that is the dividend's pair.
3. Note the result's sign; negate each negative operand (3.3).
4. `E = E1 + 2000 - E2`. If `m1` = `m2`: the quotient is `(2^30, E +
   1)`, go to step 7. If `m1` > `m2`: `m1 = floor(m1 / 2)`, `E = E + 1`.
5. `Q = floor(m1 * 2^31 / m2)`, `R` the remainder. Round: let `H =
   floor(m2 / 2)`; `R < H` keeps `Q`; `R > H`, or `R = H` with `Q` odd,
   adds 1 to `Q` and renormalizes as 3.2 step 3.
6. The pair is `(Q, E)`.
7. If the result is negative, negate it (3.3).

The halving in step 4 drops `m1`'s low bit, and step 5 compares with
`floor(m2 / 2)`, so the result is not always the correctly rounded
quotient (a recorded property, not an error to fix). Step 5 needs `m1 <
m2` after step 4, which holds for normalized operands; an unnormalized
divisor can break it, and the runtime stops (section 11).

### 4.4 Comparisons, minimum and maximum (2361-2413)

* **`=` and EQL** (`FEQL`): T when `E1 = E2` and `m1 = m2`, else NIL.
  Unnormalized equal values with different fields compare unequal.
* **`>`** (`FGRP`): by signs (bit 31) first: `m1` negative and `m2` not:
  NIL; `m2` negative and `m1` not: T. Both non-negative: T when `E1 >
  E2`, or `E1 = E2` and `m1 > m2`. Both negative: T when `E1 < E2`, or
  `E1 = E2` and `m1 > m2`.
* **`<`** (`FLSP`): the mirror image (T when the first is the smaller by
  the same order).
* **`*MAX`, `*MIN`** (`FMAX`, `FMIN`): the second operand's pair when
  `<` (for MAX) or `>` (for MIN) holds, else the first's; packed by
  `FLOPACK` or `SFLPACK-T` per the format of 6.1, result in `t` only.

A float zero `(0, 0)` compares as non-negative with exponent 0.

## 5. Bignum operations

### 5.1 Making a result canonical (`BCLEANUP`, 4001-4031)

A bignum result is built in a freshly consed object of `L + 1` words
(header length `L`). When it is complete, with `k` the index of its top
non-zero digit:

1. `k` <= 1 and the value fits a fixnum (digit 1 < 2^24, or digit 1 =
   2^24 and the sign is negative): the result is that fixnum, and the
   whole object is returned to the allocator (section 9.3). A zero
   result is `FIX 0` (the subtraction of equal magnitudes returns `FIX
   0` before consing anything, `BSUB-L`, 2918-2930).
2. Otherwise, if `k` < `L`, the header's length becomes `k` (the
   header word is rewritten: `DTP-HEADER`, type 6, sign, length `k`,
   CDR code 0) and the `L - k` words after the new top digit are
   returned to the allocator.

### 5.2 Addition and subtraction (`BADD`, `BSUB`, 2849-2982)

The magnitudes are added when the operation and the signs make them
add (`+` with equal signs, `-` with different ones) and subtracted
otherwise; the result is the exact sum or difference.

* **Adding magnitudes** of lengths `i` and `j`: cons `max(i, j) + 2`
  words; the result's sign is the first operand's (for `-`, the first
  operand's). Digits are added from 1 up with carry. If the final carry
  is 0, the header length is reduced by 1 and one word returned
  (section 9.3); otherwise the carry is the top digit.
* **Subtracting magnitudes:** compare the magnitudes; equal gives `FIX
  0`. The smaller is subtracted from the larger, the result's sign is
  the larger's sign as seen by the operation (for `a - b` with `|b| >
  |a|` the sign is flipped). Lengths `i` > `j` (or `j` > `i`): cons
  `max(i, j) + 1` words (`BSUB-OK`, `BSUB-SWITCH`, 2932-2948). Equal
  lengths: find the highest digit index `d` at which the magnitudes
  differ (`BSUB-L`, 2918-2927, counting down from the top) and cons
  `d + 1` words, the digits above `d` being equal and cancelling; so
  `(2^62 + 5) - (2^62 + 3)` conses 2 words. The difference is made
  canonical by 5.1 (it may become a fixnum).

**Fixnum with bignum** (`FXBADD`, `BFXADD`, `BFXSUB`, `FXBSUB`,
3510-3552): for `x + b`, `b + x` and `b - x`, a fixnum `x` of 0 returns
the bignum operand itself (no new object, `FXBRETQ`). Every other case
takes the magnitude path above with `|x|` as a one-digit magnitude,
consing `n + 2` words to add and `n + 1` to subtract. `x - b` is
`x + (-b)`: `FXBSUB` flips `b`'s sign and enters past the zero test, so
`0 - b` conses a negated copy: for a positive `b` the subtraction path
(`n + 1` words, then 5.1); for a negative `b` the addition path (`n + 2`
words, then the final carry is 0 and one word is returned, `BADD4`).
`1+` and `1-` of a bignum are the same with `x` = 1 and -1.

### 5.3 Multiplication (`BMPY`, 2985-3054; `BFXMPY`, 3561-3613)

The exact product. Bignum times bignum: after section 11's result-size
and work-limit checks, cons `i + j + 1` words, sign
the XOR of the signs; if the top digit is 0, the length becomes `i + j
- 1` and one word is returned. Fixnum `x` times bignum (either order):
`x` = 0 gives `FIX 0`; `x` = -1 and the bignum has one digit equal to
2^24 gives `FIX -2^24` (`FIX 100000000`) without looking at the
bignum's sign (a canonical such bignum is `+2^24`; a non-canonical
`-2^24` gives the same word); otherwise cons `n + 2` words, sign
flipped when `x` < 0, length reduced by one (one word returned) when
the top digit is 0.

### 5.4 Division (`BIDIV`, 3057-3093; `BFXIDIV`, 3726-3748; `FXBIDIV`, 3781-3790)

Integer division (`/`, `*QUO`) truncated toward zero: the quotient's
magnitude is `floor(|a| / |b|)`, its sign the XOR of the signs, made
canonical by 5.1; the remainder is discarded.

* **Fixnum by bignum:** `FIX 0`, except `-2^24` divided by the positive
  one-digit bignum 2^24, which is `FIX -1`.
* **Bignum by fixnum** `y`: `y` = 0 traps 16702 `DIVIDE-BY-ZERO`
  (`BFXDIV1`, `ARG-POPPED M-Q M-T`), nothing consed; otherwise cons `n + 1` words for the quotient
  and make it canonical.
* **Bignum by bignum:** if the divisor is longer, `FIX 0`. A one-digit
  divisor takes the bignum-by-fixnum path with that digit as `y`.
  Otherwise the quotient is computed by long division in base 2^31
  (Knuth's algorithm D: the divisor is normalized so that its top digit
  has bit 30 set). The objects consed, in order (section 9.2): the
  quotient, `i - j + 2` words; a working copy of the dividend, `i + 2`
  words (header length `i + 1`); and, unless the divisor's top digit
  already has 31 significant bits, a normalized copy of the divisor,
  `j + 1` words. Both temporaries are positive: their headers have
  sign 0 whatever the operands' signs (`BIDIV-REMAINDER-COMMON`,
  3179-3183, 3196-3201). Afterwards both temporaries are returned to the
  allocator, last consed first (section 9.3): the divisor copy, `j + 1`
  words, if it was made (`BIDIV-REMAINDER-COMMON`'s end, 3367-3373),
  then the dividend copy, `i + 2` words (`BIDIV-1`, 3082-3085). Each is
  then the last block of its region, so the free pointer moves back and
  no filler is written. The quotient is made canonical by 5.1. Section
  11's work budget check is made before the quotient's cons.

### 5.5 Comparisons, minimum and maximum (2729-2842, 3792-3814)

* **`=`, EQL** (`BEQL`): T when the headers' rest fields are equal and
  every digit is equal, else NIL. A fixnum and a bignum are never `=`
  (`XFALSE` in `D-FIXNUM-BIGNUM-OPS` and `D-BIGNUM-FIXNUM-OPS`).
* **`>`, `<`** (`BGRP`, `BLSP`): by sign first, then by length (longer
  is larger in magnitude), then digit by digit from the top. Against a
  fixnum, a positive bignum is larger than every fixnum and a negative
  one smaller (`BFXGRP` and the like).
* **`*MAX`, `*MIN`**: the larger or smaller operand itself, by the same
  order; nothing is consed. Against a fixnum the fixnum is returned as a
  fresh `DTP-FIX` word with its value.

### 5.6 One-operand operations (2498-2645)

| Operation | Result |
|---|---|
| `ABS` | a positive bignum itself; a negative one copied (`n + 1` words) with the sign cleared |
| `MINUS` | the positive one-digit bignum 2^24 gives `FIX 100000000`; otherwise a copy with the sign flipped |
| `ZEROP` | NIL |
| `PLUSP`, `MINUSP` | by the sign bit |
| `ODDP`, `EVENP` | by bit 0 of digit 1 |
| `1+`, `1-` | 5.2 with the fixnum 1 or -1 |
| `FIX` | the bignum itself |
| `INTERNAL-FLOAT` | 3.1 then `FLOPACK` |
| `SMALL-FLOAT` | 3.1 then `SFLPACK-T` |
| `HAULONG` | `31*(n - 1)` + the significant bits of the top digit, a fixnum |

### 5.7 Fixnum overflow (`FIX-OVERFLOW`, `FIX-2-WORD-OVERFLOW`, 667-718)

A fixnum result `r` outside the fixnum range (instruction contract
13.2, 13.4) becomes a bignum of `|r|`'s magnitude and `r`'s sign: one
digit when `|r|` < 2^31, else two (only a product reaches two). The
overflows of `MINUS` and `ABS` at `-2^24` (instruction contract 16.6)
and of `%DIV`'s parts (7.6) are among them: each gives the one-digit
bignum 2^24. Cons
`digits + 1` words; digit 1 is `|r|`'s bits 0-30 and digit 2 the bits
above. The new bignum is the row's result and is delivered exactly as
the fixnum result would have been (pushed with `CDR-NEXT` and in `t`
for the ND1 rows; in `t` for the misc rows, and stored by `SETE-1+` and
`SETE-1-`), except that a `%DIV` part is pushed as 7.6 says.

## 6. Generic dispatch

### 6.1 Classes and result format

Each operand is classified by data type as in instruction contract
13.3; the number class splits by kind:

| Kind | Data type | Header type |
|---|---|---|
| fixnum | `DTP-FIX`, `DTP-CHARACTER` | |
| small flonum | `DTP-SMALL-FLONUM` | |
| flonum | `DTP-EXTENDED-NUMBER` | 4 |
| bignum | `DTP-EXTENDED-NUMBER` | 6 |
| out (Lisp) | `DTP-EXTENDED-NUMBER` | 5, 7 |
| halt | `DTP-EXTENDED-NUMBER` whose header is not `DTP-HEADER`, or whose header type is 0-3 or 10-37 | |

A halt-kind extended number halts the CADR (`ILLOP`, uc-arith 1600,
1955, 2040; `D-XNM-ARG`, 1606-1620); the runtime stops (section 11).

For a two-operand arithmetic operation (`+ - * /`, `*MAX`, `*MIN`) the
kind of the result:

| `a` \ `b` | fixnum | small flonum | flonum | bignum |
|---|---|---|---|---|
| fixnum | 13.4, or 5.7 on overflow | small flonum | flonum | integer (5) |
| small flonum | small flonum | small flonum | flonum | flonum |
| flonum | flonum | flonum | flonum | flonum |
| bignum | integer (5) | flonum | flonum | integer (5) |

A float result of `+ - * /` is packed by `SFLPACK-P` or `FLOPACK`
and delivered as the fixnum result is (pushed with `CDR-NEXT` and in
`t` for ND1; `*PLUS` to `*QUO` then pop it). Float `*MAX` and `*MIN`
pack into `t` only. The pushed word always has `CDR-NEXT`; `t` keeps
the CDR code the routine that made the result gave it: `CDR-NEXT` from
`FIXPACK-P` (642-646), `SFLPACK-P` and `RETURN-ZERO` (3554), CDR code
0 for a flonum (`FLOPACK`), a bignum (`BNCONS`, 2537-2539; also the
bignum `FXBRETQ` returns, 3513-3516) and a fixnum made by a bignum path
(`BCLEANUP-1`, 4017-4019). `POP-PP-J` (777-779) leaves `t` as it is,
so `*PLUS` to `*QUO` and `%DIV` hand their destination that `t`.

`/` of two floats is `FDIV`, not a truncation.
Mixed operands are converted to pairs first (3.1): a fixnum or bignum
operand is floated exactly as 3.1 says. A bignum with a small flonum
gives a flonum (`ARITH-BIG-SFL`, 2459; `ARITH-SFL-BIG`, 2482).

When the operands' order is reversed internally (a float `a` with a
fixnum `b`: `ARITH-SFL-FIX`, `ARITH-FLO-FIX`, 1865-1890; a float `a`
with a bignum `b`: `ARITH-FLO-BIG`, 2482-2496), the reverse table
`D-REVERSE-FLONUM-OPS` (1913-1927) restores the meaning: `-` adds the
negation of the reversed first, `/` swaps back, `>` and `<` exchange.
The results are those of the forward operation on `(a, b)`; the
implementer computes them in that order.

### 6.2 Comparisons

`=`, `>`, `<` (ND2 and `INTERNAL-= > <`) follow the same table, with
the comparisons of 4.4 for a float pair and 5.5 for integers; the
result is T or NIL in `t` as in 13.4. Nothing is consed. A fixnum and a
float are compared as floats, after 3.1's exact conversion; a bignum
and a float likewise, after 3.1's conversion of the bignum (which can
round, so a bignum may compare `=` to a float it does not equal
exactly).

### 6.3 One-operand operations on floats (`D-FLONUM-1ARG`, 1649-1667)

The operand is unpacked (3.1) and the result packed in the operand's
format (`SFLPACK-T` for a small flonum, `FLOPACK` for a flonum),
except where stated:

| Operation | Result |
|---|---|
| `ABS` | `(m, E)` if `m` >= 0, else 3.3's negation |
| `MINUS` | 3.3's negation |
| `ZEROP`, `PLUSP`, `MINUSP` | T or NIL by `m` = 0, > 0, < 0; nothing packed |
| `1+`, `1-` | `FADD` with `(2^30, 2001)` (1.0) or `(-2^31, 2000)` (-1.0) |
| `FIX` | 7.3 |
| `INTERNAL-FLOAT` | packed as a flonum (a copy for a flonum) |
| `SMALL-FLOAT` | packed as a small flonum |
| `HAULONG`, `ODDP`, `EVENP` | the operand, already popped, is repacked as a new flonum by `FLOPACK-P` (a small flonum becomes a flonum here): `t` is that flonum (CDR code 0) and it is pushed with `CDR-NEXT` (`M-T-TO-STACK`); then trap 13714 `ARGTYP INTEGER PP T`, no restart (`XHAULFLO`, 1012-1014; `D-FLONUM-1ARG`, 1662-1665). `FLOPACK`'s underflow trap (3.4 step 1) can come first |

### 6.4 Where an operand's type is checked

Two-operand rows classify `a` first (the word at `sp`), then `b` (`t`);
the first that is of the wrong type or the halt class decides. A
wrong-type `a` traps with the row's `PP 0` entry of 13.5 (or the
entries below), nothing popped. For `b`, the entry depends on `a`'s
kind:

| `a` | Entry for a wrong-type `b` | State at the trap |
|---|---|---|
| fixnum | the row's `M-T 1` entry of 13.5 | 13.5 |
| small flonum | 14420 `ARGTYP NUMBER M-T 1 ARITH-SFL-ANY` | `a` not popped; restart at `ARITH-SFL-ANY` reclassifies `t` |
| flonum | 14515 `ARGTYP NUMBER M-T 1 ARITH-FLO-ANY` | `a` popped; the restart at 14514 reclassifies `t` and completes `a`'s mantissa from the flonum's second word, which it finds in `MD` (registers in section 10) |
| bignum | 15062 `ARGTYP NUMBER M-T 1`, no restart | `a` popped |
| out | none: the call-out of 6.5 is made without looking at `b` | |

The rows not in 13.5: `*MAX` 14221 `ARGTYP NUMBER PP 0 XMAX`, 14223
`ARGTYP NUMBER M-T 1 XMAX0`; `*MIN` 14230, 14232 likewise; `%DIV` 14065
`ARGTYP NUMBER PP 0 QDIV`, 14067 `ARGTYP NUMBER M-T 1 QDIV0`; EQL
has none: its entry 14166 `ARGTYP NUMBER PP 0 XEQL` annotates a
`D-NUMARG1` dispatch (uc-arith 1339-1344) that runs only on a
`DTP-EXTENDED-NUMBER` word, which the table sends to `ARITH-XNM-ANY`
(1475-1482), so it is never taken (section 8 step 3); `*PLUS` to `*QUO` use `+ - * /`'s. One-operand
rows: `ABS` 13611, `MINUS` 13616, `ODDP` 13641, `EVENP` 13646, `FIX`
13663, `INTERNAL-FLOAT` 13666, `SMALL-FLOAT` 13674, `HAULONG` 13702,
each `ARGTYP NUMBER PP T` with the routine's own restart tag (`XABS`
and so on), nothing popped.

### 6.5 Calling out to Lisp (`ARITH-OUT`, `ARITH-OUT-ANY`, `ARITH-ANY-OUT`, 1633-1643, 1999-2012, 2066-2085)

When an operand is a rational or complex number, the operation is
Lisp's. The runtime opens a call to the function in the support vector
(`docs/state-contract.md`; support-vector index `SVCNUM1` = 7 for one
operand, `SVCNUM2` = 10 for two, uc-parameters 188-189), read through
the transporting read, with arguments:

1. the operation code, `DTP-FIX`, `CDR-NEXT`: for one operand
   `ARITH-1ARG-ABS` 0, `MINUS` 1, `ZEROP` 2, `PLUSP` 3, `MINUSP` 4,
   `ADD1` 5, `SUB1` 6, `FIX` 7, `FLOAT` 10, `SMALL-FLOAT` 11,
   `HAULONG` 12, `ODDP` 16, `EVENP` 17; for two `ARITH-2ARG-ADD` 0,
   `SUB` 1, `MUL` 2, `IDIV` 3, `=` 4, `>` 5, `<` 6, `MIN` 7, `MAX` 10,
   `DIV` 12, `EQL` 13 (uc-arith 505-544);
2. the operand(s) as typed pointers (data type and pointer of the word
   named here, with a new CDR code): one operand `CDR-NIL`; two
   operands `a` `CDR-NEXT` and `b` `CDR-NIL`.
   * One operand: the original word (`M-I`, `ARITH-XNM` 1595, pushed at
     1641).
   * `a`: a fixnum `a` is reboxed as `DTP-FIX` from its value (a
     character becomes `DTP-FIX`, `ARITH-ANY-OUT` 2066-2071); any other
     `a` is the original word (`M-J`: `ARITH-XNM-ANY` 1950 for an
     extended number, `ARITH-SFL-ANY` 1825 for a small flonum).
   * `b` when `a` is of the out kind (`ARITH-OUT-ANY`, 1999-2012): the
     word in `t`, which was not read.
   * `b` of the out kind after a fixnum, small-flonum, flonum or bignum
     `a` (`ARITH-ANY-XNM`, 2033-2038): `b`'s data type with the address
     the transporting header read ended at (`M-T` := `VMA`); for a
     forwarded number that is the new address, not the original
     pointer (the transporter replaces only the pointer field of `VMA`,
     uc-transporter 241-244, 256-268).

The call is the micro-to-macro call of the call package (Dependencies):
the arguments of the instruction have been consumed as the routine's
own pops say (two-operand rows: `a` popped, `b` taken from `t`).
`lm_ucall_open(vm)`; push the function word read from the vector, then
the arguments above; `lm_ucall(vm, n, tokens, ntokens)` with `n` 2
(one operand, `ARITH-OUT` 1643) or 3 (two, `I-ARG 3` at 2011 and
2084). `tokens` is the micro-stack the CADR holds at that point
(`ucode.json` `continuation_tokens`, octal addresses), outermost first:

1. the row's entry continuation: for a MISC row the token its
   destination pushes (none for `D-IGNORE`, 444 `M-T-TO-STACK` for
   `D-PDL`, 1530 `QMDDR` for `D-RETURN`, 665 `QMDDL` for `D-LAST`;
   instruction contract 17.3's table); nothing for the `QIND1` and
   `QIND2` rows, which the instruction loop enters with only its base
   entry;
2. for `*PLUS`, `*DIF`, `*TIMES`, `*QUO` and `%DIV`: 13506 `POP-PP-J`,
   which `XTCADD`, `XTCSUB`, `XTCMUL`, `XTCDIV` and `XDIV` push by name
   (uc-arith 1021, 1037, 1053, 1078, 1227);
3. for the operation codes `ADD`, `SUB`, `MUL`, `IDIV` and `DIV`: 13416
   `M-T-TO-CPDL`, pushed in the delay slot of the `D-ARITH-OUT-RETURN`
   dispatch (2011-2012, 2084-2085), whose other entries (`=`, `>`, `<`,
   `MIN`, `MAX`, `BOOLE`, `EQL`) inhibit it (1981-1993); no row of
   this contract calls out with `BOOLE`. The one-operand
   `ARITH-OUT` pushes nothing.

When the Lisp function returns to `D-MICRO`, the tokens run innermost
first with its value as `t` (stack-group contract 7.4):

* 13416 `M-T-TO-CPDL` (uc-arith 679-682): push the typed pointer of `t`
  with `CDR-NEXT`; `t` unchanged.
* 13506 `POP-PP-J` (777-779): pop one word and discard it; `t`
  unchanged.
* the entry tokens as instruction contract 17.3 says; with none left
  the instruction ends with `t`.

So the value finishes the instruction as the routine's result would
have: for the `QIND1` rows it is pushed with `CDR-NEXT` and is `t`, for
`*PLUS` to `*QUO` and `%DIV` it is `t` and goes to the destination
after the pushed copy is popped again, and for the other rows it is `t`
and goes to the destination. A row whose innermost token is 1530 (a
comparison, `*MAX`, `*MIN`, `EQL` or a one-operand row, with `D-RETURN`)
takes `MMJCALL`'s `D-RETURN` form (callee contract 12.3): the Lisp
function returns from the frame that ran the row, with all its values.

`SETE-1+` and `SETE-1-` with an out-kind operand stop `UNIMPLEMENTED`
naming the row before the call is opened. On the CADR their routine
returns to `STOCYC` (`QISP1`, `QISM1`, uc-macrocode 623-630), which
computes the store address from the macroinstruction register, and the
Lisp function's own instructions have replaced that register by then
(the source says a call-out clobbers `M-INST-DEST` and every M register,
uc-arith 1112): the address stored to is not the row's (NU7). The vector holds the
symbols `NUMERIC-ONE-ARGUMENT` and `NUMERIC-TWO-ARGUMENTS`
(`SUPPORT-VECTOR-CONTENTS`, `sys/cold/qdefs.lisp` 292-301; the
functions are `rat` 223 and 297); the word read is pushed as the
function, so the call goes through the symbol's function cell as any
call of a symbol does. The runtime calls whatever word the vector
holds.

## 7. Conversions

### 7.1 `INTERNAL-FLOAT`

A fixnum: 3.1 then `FLOPACK`. A small flonum or flonum: unpack, then
`FLOPACK` (a new flonum). A bignum: 5.6. Out kind: 6.5 with code 10.

### 7.2 `SMALL-FLOAT`

A fixnum: 3.1 then `SFLPACK-T`. A small flonum: unpacked and repacked,
which returns the same pointer when the exponent field is not 0, and
pointer 0 for pointer 0; a word with exponent 0 and non-zero bits 0-16
underflows (3.1). A flonum: unpack, then `SFLPACK-T` (rounds to
17 bits; may trap on the exponent). A bignum: 5.6.

### 7.3 `FIX` (`XFIX`; `FLONUM-FIX-FLOOR`, 1774-1818)

A fixnum gives `DTP-FIX` with its value (a character becomes `DTP-FIX`).
A bignum gives itself. A float `(m, E)`, with `k = E - 2000` (decimal
`E - 1024`):

1. `k` <= 0: `FIX 0` if `m` >= 0, else `FIX 177777777` (-1).
2. 1 <= `k` <= 24 (decimal): `DTP-FIX` with value `floor(m / 2^(31 -
   k))`, the floor of the float's value. It always fits.
3. `k` >= 25 (decimal): a bignum. First `(m, E)` is replaced by its
   absolute value (`FLONUM-ABS`, which for `m` = -2^31 gives `(2^30, E
   + 1)`, and `k` is recomputed). The magnitude is `floor(|m| * 2^(k -
   31))` and the sign is the float's: this truncates toward zero, so
   for 25 <= `k` <= 30 a negative non-integral float is not floored
   (`FIX` of -2^25 - 1/2 is -2^25; example F12). Cons `w + 1` words,
   `w = ceil(k / 31)`, write the digits (low digits 0), then make it
   canonical (`BIGNUM-DPB-CLEANUP`, 3981-3997, then 5.1). If every digit
   is 0 (only an unnormalized `m` gets here), the result is `FIX 0` for
   a positive float and `FIX 177777777` (-1) for a negative one.

### 7.4 `FLOAT-EXPONENT`, `FLOAT-FRACTION`, `SCALE-FLOAT`

These coerce their operand with `GET-FLONUM` (824-861), which looks
only at the word's data type, not at the classes of 6.1:

1. `DTP-EXTENDED-NUMBER`: the header is read by the transporting header
   read; its header-type field decides, whatever the header word's own
   data type (the routine does not check that it is `DTP-HEADER`).
   Flonum or bignum: the pair of 3.1. Any other header type, rational
   and complex included, halts (`ILLOP`, 851): the runtime stops
   (section 11).
2. `DTP-SMALL-FLONUM`, `DTP-CHARACTER`, `DTP-FIX`: the pair of 3.1.
3. Every other data type, the halt class of instruction contract 13.3
   (`DTP-NULL`, `DTP-HEADER` and the rest) included, traps 13552
   `ARGTYP NUMBER PP T GET-FLONUM` (839-843), nothing popped, restart
   `GET-FLONUM`. There is no halt for these words and no call-out.

* **`FLOAT-EXPONENT`:** `DTP-FIX` with value `E - 2000` (zero gives
  -2000).
* **`FLOAT-FRACTION`:** `(m, 2000)` packed by `FLOPACK`, always a
  flonum. Zero gives a flonum with exponent 2000 and mantissa 0, not
  the canonical zero.
* **`SCALE-FLOAT x n`:** `n` (at `sp`) must pass `TRAP-UNLESS-FIXNUM`,
  else trap 13600 `ARGTYP FIXNUM M-T 2`; it is popped. Then `x`'s pair
  with `E = E + n` (n's value, 13.2) is packed by `SFLPACK-T` if `x`
  was a small flonum and by `FLOPACK` otherwise (a fixnum or bignum `x`
  gives a flonum). A zero `x` packs `(0, n)` (3.4 step 1 for `n` <= 0).
  Both arguments are popped and `t` = `n` (its typed pointer, CDR code
  0) before the pack (`XSCALE-FLOAT`, 873-882). For a flonum the pack's
  traps come before its cons, so they see `t` = `n`; for a small flonum
  `SFLPACK-T` writes `t` and pushes it before its checks, so at 13501
  `t` and the pushed word are the small flonum with exponent field 0 and
  at 13504 the word with the exponent's low 8 bits (3.4 steps 4-5), each
  with `CDR-NEXT`.

### 7.5 `HAULONG` of a fixnum

`XHAUL` (1004-1010): `DTP-FIX` with the number of significant bits of
`|x|`: 0 for 0, 25 decimal for -2^24.

### 7.6 `%DIV` and `%RATIO-CONS`

**`%DIV a b`** (`QDIV`, 1229-1288), fixnum operands (values `x`, `y`):

1. `x` = 0: `FIX 0` (also when `y` = 0).
2. `y` = 1: `a`'s value as `DTP-FIX`.
3. `y` < 0: `x = -x`, `y = -y` (in 32 bits, so `-2^24` becomes 2^24).
4. Divide (`DIV`, instruction contract 13.4): `y` = 0 traps 12732
   `DIVIDE-BY-ZERO`. A zero remainder gives the quotient, packed by
   `FIXPACK-P` (only `-2^24 / -1` overflows, to the bignum 2^24 of
   5.7).
5. Otherwise `g` = gcd(`y`, remainder) = gcd(`|x|`, `y`); the numerator
   is `x / g` and the denominator `y / g` (positive). Each is packed by
   `FIXPACK-P` (`QDIV-REL-PRIME-1`, 1268-1271), the denominator first,
   and pushed with `CDR-NEXT`, so the numerator is the word at `sp` and
   the denominator the word below it, the order `MAKE-RATIONAL` pops
   them in. A part equal to 2^24 overflows (5.7):
   it becomes the one-digit bignum 2^24, consed (2 words) before the
   rational, and its `EXTENDED-NUMBER` word is pushed instead. This
   happens only with `g` = 1 and step 3's negation of `-2^24`: `%DIV 1
   -2^24` gives the denominator bignum 2^24 and `%DIV -2^24 -3` the
   numerator bignum 2^24. The result is a rational consed by
   `MAKE-RATIONAL` (below) from the two pushed words.

The result is pushed at `a`'s slot and popped again (`POP-PP-J`,
777-779, which drops the word and leaves `t`), so it is `t` with the
CDR code the packing routine gave `M-T`. By kind:

| Result | Pushed word | `t` | Source |
|---|---|---|---|
| fixnum (steps 1, 2, 4) | `CDR-NEXT` | `CDR-NEXT` | `FIXPACK-P`, 642-646 |
| bignum 2^24 (step 4's overflow) | `CDR-NEXT` | CDR code 0 | `FIX-OVERFLOW`, `M-T-TO-CPDL`, 667-682; `BNCONS`, 2530-2537 |
| rational (step 5) | CDR code 0 | CDR code 0 | `MAKE-RATIONAL`'s `M-T`, then `PDL-PUSH M-T`, 1272-1274 |
| small flonum | `CDR-NEXT` | `CDR-NEXT` | `SFLPACK-P`, 741-766 |
| flonum | `CDR-NEXT` | CDR code 0 | `FLOPACK-P`, 792-812; `M-T-TO-STACK`, uc-macrocode 518-520 |

A float operand: `FDIV` (4.3), packed as 6.1 says. A bignum
operand (with a fixnum or bignum): the runtime stops `UNIMPLEMENTED`
(the bignum GCD is outside this contract). Out kind: 6.5 with code 12.

**`%RATIO-CONS num den`** (`XRATIO-CONS`, 1290-1294): no type check.
The two argument words change places on the stack: pop `den` (the word
at `sp`) into `M-A` and `num` into `M-B`, push `M-A`, push `M-B`, each
the whole word, CDR code included. `den` is now in `num`'s old slot and
`num` at `sp`, the order `MAKE-RATIONAL` takes. `MAKE-RATIONAL` pops
both; the result is `t`. `M-A` keeps `den`; `M-B` is 3, the cons
length `MAKE-RATIONAL` sets (1299-1300).

**`MAKE-RATIONAL`** (1298-1315). Input: the numerator word at `sp` and
the denominator word below it (the source comment notes that this order
is not the expected one, 1296-1297). Cons three words at `p` (`SCONS-T`,
as 9.2); store the word popped first (the numerator) at `p + 1` and the
word popped next (the denominator) at `p + 2`, each the whole word as it
lay on the stack, CDR code included, by plain stores with no
extra-PDL write test; then `p` = `DTP-HEADER`, header type 7, rest 0, CDR
code 0. The result is `DTP-EXTENDED-NUMBER` pointer `p`, CDR code 0, in
`t`. The two popped words stay above `sp` as they were (the numerator
above the denominator). `CHECK-PAGE-WRITE` after each store is only
the page-fault and interrupt check (uc-parameters 220); the write test
is the separate `GC-WRITE-TEST` (364-371), which `MAKE-RATIONAL` does
not issue. So a part that points into the extra PDL is kept as it is
and goes stale when the extra PDL is next reset, as on the CADR; reads
through it still go through the access funnel.

## 8. EQL and `=` across types

`EQL` (`XEQL`, 1318-1348), with `a` below `b` on the stack (`b` popped
into `t`):

1. Different data types: NIL (`a` popped). So `EQL` of `FIX 1` and
   `CHARACTER 1`, or of 1 and 1.0, is NIL.
2. The same data type, not `DTP-EXTENDED-NUMBER`: `EQ` of the two words'
   data type and pointer (the S2.4 `EQ`); so two small flonums are EQL
   exactly when their pointers are equal.
3. Both `DTP-EXTENDED-NUMBER`: read both headers through the
   transporting header read; if their data type and pointer fields
   differ, NIL (a bignum and a flonum, two bignums of different sign or
   length, two flonums of different exponents or high mantissa bits).
   Otherwise the operation `ARITH-2ARG-EQL`, entered at the
   `D-NUMARG1` dispatch on `a` (1339-1344): `ARITH-XNM-ANY` (1949-1957)
   pops `a`, reads its header again through the transporting header
   read and classifies it by 6.1. Two flonums compare by `FEQL`, two
   bignums by `BEQL`, rationals and complex numbers by the call-out of
   6.5 with code 13. Two equal header words of the halt kind (6.1: not
   `DTP-HEADER`, or header type 0-3 or 10-37) halt the CADR there
   (`ILLOP`, 1955, or the `D-XNM-ARG-1` table, 1961-1975); the runtime
   takes section 11's halt stop. Two different header words give `NIL`
   in step 3 whatever their kind, with no halt.

`=` (section 6.2) converts across kinds; EQL never does.

## 9. Memory: reads, conses and returns

### 9.1 Reads

An extended number's header is read with the access funnel's
transporting header read (`TRANSPORT-HEADER`, design 4.5), and the
routine continues with the transported address (a forwarded number is
followed). Digit words, a flonum's second word and a rational's parts
are read as raw words at that address plus their offset. Every read
goes through the funnel, so a page fault or a read of an unmapped page
behaves as the funnel says; a bignum whose header length runs past
mapped memory ends in such a fault, not in an unchecked read.

### 9.2 Conses

Every object this contract makes (flonum, bignum, rational, the
division temporaries) is consed by `lm_alloc` (Dependencies) as
`SCONS-T` does (uc-alloc 196-199): `words` contiguous structure words
in the area named by `A-NUM-CNSADF` (uc-parameters 636, the extra-PDL
area or a regular area, as the guest sets it), or, when
`A-NUM-CNSADF` is NIL, in the default area `A-CNSADF`. The order of conses
within one operation is as stated in sections 3.4, 5 and 7, and each
object's words are written only after its cons returns. A cons may
trap, transport or switch stack groups as the allocator contract says;
no operand is held as a host pointer across it: the routine keeps
operands as guest words and rereads them after the cons.

**Roots.** A cons in the extra PDL may overflow it, and the allocator
then purges the extra PDL (allocator contract section 6), copying out
every object a live word points to. The words on the stack are purged
there anyway. Every other extended-number pointer the operation still
uses after the cons is passed to `lm_alloc` as a named root, tagged
with the CADR register that holds it at that cons, and read back from
the root afterwards; the purge order (and so where copies land) follows
the tags. The roots of each cons:

| Cons | Roots |
|---|---|
| a bignum result of two bignums (`BADD2`, `BSUB-OK`, `BMPY`; uc-arith 2857-2859, 2947, 2985-2988) | `M-Q` and `M-R`: the two operands as the routine has arranged them at that point (adding: `M-R` the longer, `b` at equal lengths, and `M-Q` the other; subtracting: `M-Q` the larger magnitude, `M-R` the smaller; multiplying: `M-Q` = `a`, `M-R` = `b`) |
| a bignum result of a bignum and a fixnum, and the one-operand copies (`BFXADD-SUB`, `BFXADD-ADD`, `BFXMPY-1`, `BFXIDIV-1`, `BIGNUM-COPY`, `BIGNUM-COPY-EXPAND`; 3526, 3536, 3578, 3736, 2561, 2588) | `M-Q`: the bignum operand |
| the `BIDIV` quotient (3076) | `M-Q` the dividend, `M-R` the divisor |
| the dividend copy (3179) | the same, and `M-A` the quotient |
| the divisor copy (3198) | the same, and `M-D` the dividend copy |
| a flonum, small-flonum or overflow bignum, `FIX`'s bignum, a rational | none: the operands are unpacked into numbers before the cons, and a rational's parts are on the stack |

A cons that names no roots holds none across the allocation.

### 9.3 Returns (`UN-CONS`, uc-alloc 1619-1662)

Words a result no longer needs (5.1, 5.2, 5.3, 5.4) are handed back by
`lm_alloc_uncons` (Dependencies) with their address and count. That
interface either moves the region's free pointer back (when the words
are the last allocated) or overwrites the first returned word with an
`ART-32B` array header covering the rest, so the region stays
parseable. Which it does is the allocator's; this contract only says
when and with what words. Every return here is of the end of the
object consed last in its region: the words after a result's top
digit (5.1, 5.2, 5.3), the two division temporaries in the reverse of
their consing, then the trim of the quotient, which is last again once
they are gone (5.4). So the free pointer moves back, unless something
else was allocated in that region after the block. Within one
operation only an extra-PDL purge does that (allocator contract
section 6: the objects it copies out are consed in the region after
the ones it copies first, so a copied-out temporary may no longer be
last). Only then is the filler written, and a returned block longer
than 2000 words (index length above `%ARRAY-MAX-SHORT-INDEX-LENGTH`,
1777) makes the CADR halt (`UN-CONS-FILL`, uc-alloc 1653-1656): the
allocator stops there (allocator contract section 8 step 3).

## 10. Traps

Every trap is the microcode's `TRAP` with the entry named, as in
instruction contract 13.5, and the error handler sees the state the
entry describes. The entries this contract adds:

| Entry | Where | Restart |
|---|---|---|
| 13501 `FLOATING-EXPONENT-UNDERFLOW SFL` | 3.4 small flonum step 4 | continues with zero |
| 13504 `FLOATING-EXPONENT-OVERFLOW SFL` | 3.4 small flonum step 5 | none |
| 13514 `FLOATING-EXPONENT-OVERFLOW FLO` | 3.4 flonum step 2 | none |
| 13530 `FLOATING-EXPONENT-UNDERFLOW FLO` | 3.4 flonum step 1 | continues with zero |
| 14670 `DIVIDE-BY-ZERO` | 4.3 step 1 | none |
| 16702 `DIVIDE-BY-ZERO`, `ARG-POPPED M-Q M-T` | 5.4 bignum by fixnum 0 (`BFXDIV1`) | none |
| 12732 `DIVIDE-BY-ZERO` | 7.6 step 4 | none |
| 13714 `ARGTYP INTEGER PP T` | 6.3 `HAULONG`, `ODDP`, `EVENP` of a float | none |
| 13552 `ARGTYP NUMBER PP T GET-FLONUM` | 7.4 | `GET-FLONUM` |
| 13600 `ARGTYP FIXNUM M-T 2` | 7.4 `SCALE-FLOAT` | none named |
| the `ARGTYP` entries of 6.4 | wrong-type operands | as listed |

A trap that happens after an operand was unpacked (the float traps,
`DIVIDE-BY-ZERO`, the second-operand entries) leaves the operands
popped as the routine had popped them at that point: a two-operand row
has popped `a` (except a small-flonum `a` at entry 14420) and holds
`b` in `t`. The registers the restart tags need (`M-A` the operation
code, `M-Q` and `M-C` a flonum `a`'s header address and rest field,
`M-1` and `M-I` an unpacked pair) are saved by the trap package as for
13.5 (`docs/state-contract.md` X4); the runtime hands it those values.
At 14515 (`ARITH-FLO-ANY`, a flonum `a`, wrong-type `b`) `a` is only
partly unpacked: `M-I` holds its exponent and `M-1` only the
mantissa's high bits from the header (the trap entry suppresses the
instruction that deposits the low bits, uc-arith 2019-2023). The
restart at 14514 deposits them from `MD`, which holds the flonum's
second word because resuming the stack group rereads memory at the
saved `VMA` (uc-stack-groups 349). So the saved state for this entry
also has `VMA` = `M-Q + 1`, the address of `a`'s second word.
A continued underflow trap resumes the pack with zero and finishes the
instruction.

## 11. Stops

The runtime stops with a report naming the row, `P`, the reason and the
operands, in the state at the instruction's start after its operand
fetch (as instruction contract 13.9), for:

* **halt:** an operand of the halt class (13.3) or the halt kind
  (6.1), except on the rows of 7.4: there a halt-class word traps
  13552 and an extended number is decided by its header type alone
  (7.4 item 1), halting for a header type other than flonum or
  bignum, rationals and complex numbers included; a returned block too
  long for the filler (9.3).
* **`UNIMPLEMENTED`:** the operations listed outside this contract in
  section 1 when they reach a non-fixnum path; `%DIV` with a bignum
  operand.
* **result too long:** a bignum result, or the dividend copy of 5.4
  (header length `i + 1`), whose header length would exceed
  777777 (2^18 - 1, the width of `BIGNUM-HEADER-LENGTH`), checked
  before the cons: the microcode would deposit the length over the sign
  and header-type bits and leave an unparseable object. So no cons here
  is larger than 1000000 words (2^18).
* **work budget** (instruction contract 3.2's check ahead of the
  work), for the two bignum operations whose work is the product of
  their operands' lengths. Bignum times bignum (5.3), `i` and `j`
  digits: `s = i * j` steps, one per digit product (`BMPY-LOOP-1`
  multiplies each digit of one operand by each digit of the other
  once, uc-arith 3007-3039). Bignum divided by bignum (5.4) with
  `2 <= j <= i`: `s = (i - j + 1) * j` steps (`BIDIV-LOOP` runs once
  per quotient digit, `i - j + 1` times, and each pass multiplies and
  subtracts the `j` divisor digits in `BIDIV-MPY-LOOP`, 3264-3365;
  the rare add-back pass of `BIDIV-ONCE-IN-716MILLION` is not in `s`).
  From the check until its result is made (the conses, the loops,
  the frees and 5.1's canonical form), the operation spends at most
  `W = 8 * (s + i + j + 8)` work units of instruction contract 3.2:
  at most eight a step (a step's digit reads and the accumulator's
  read and write, and an add-back step's as many again), eight a digit
  of the operands for the linear work (the copies, the quotient's
  digits, a pass's top-digit reads) and 64 for the conses' headers.
  The operands' pops and header reads come before the check and are
  already in the count; the delivery after the result is not in `W`
  (3.2). The check admits the operation when `W` is at most the
  budget left, `lm_mem_work_left()` (L minus the count at the
  check), so it holds inside an inline callee whose caller has spent
  part of the budget as at an instruction's start. With L = 2^24 - 1
  no operation with `s + i + j + 8` above 2^21 - 1 (2097151 decimal)
  is admitted anywhere. `W` is computed exactly from the header
  lengths (`s` reaches 2^34, past 32 bits: two 2^16-digit operands
  give 2^32) after every result-too-long check of the operation, the
  dividend copy's included, and before the first cons; past the
  budget left the runtime stops, nothing consed, naming `W` and the
  budget left. An admitted operation therefore does not reach the
  work limit before its result is made (NU8): it conses only if its
  loops will finish. The allocator's region walk inside each cons is
  outside `W`, as 3.2 says, and the budget backstops it. When both apply, result too long is the reason
  reported. The result-size limit alone lets `s` reach about 2^34
  (two operands of 2^17 digits; a dividend of 2^18 - 2 digits by a
  divisor of half that), and the CADR runs those loops with no
  sequence-break test at more than 40 microinstructions per step (31
  `MULTIPLY-STEP`s alone, 3022 and 3339), so the CADR would finish,
  after more than 2^39 microinstructions; the runtime's limit is
  that of 3.2. The largest square product that passes at an
  instruction's start is of two 1447-digit (44,857-bit) bignums (12,
  B8). The other bignum
  operations are linear in their operands, so the result-size limit
  bounds them at 2^18 digit steps, and the budget bounds them without
  a check ahead.
* **unsupported operand:** a bignum operand whose top digit is 0,
  whose header length is 0, or one of whose digits has bit 31 set,
  where 3.1 or 5 would read it (the
  microcode's loops assume `n` >= 1 and a non-zero top digit); a float
  division whose step 5 would see `m1 >= m2` (4.3), which only
  unnormalized operands reach. These are values Lisp never makes; the
  microcode's result there depends on divide-step hardware behaviour
  this contract does not fix. The runtime checks a bignum operand's
  whole shape before the operation changes anything, on every path
  that reads it: a stricter policy than the CADR's, whose compares at
  equal length (`BEQL1`, 2731-2739; `BSHFFL`, 2747-2758, from `BMAX` and
`BMIN`, 2810-2842), copies
  (`BIGNUM-COPY`, 2560-2569), floating (`FLOAT-A-BIGNUM`, 2651-2702,
  which reads only digits `n` and `n - 1`) and `ODDP`/`EVENP`
  (`BIGNUM-ODDP`, 2635-2645, which reads only the word at `p + 1`) give
  defined results for a zero top digit or a digit with bit 31 set. The
  stop is chosen because Lisp never makes such a bignum; NU1 shows
  whether any workload does.

## 12. Worked examples

Words are written as in instruction contract 8; a flonum is shown as
its two words `header second`, a bignum as `header digit1 digit2...`.
`1.0` is `(10000000000, 2001)`, packed `31611000500 21200000000`.
The flonum values below were computed from the rules of sections 3 and
4; the pairs of F1, F2 and F10 agree with the exponents and
mantissas E10 decoded (E10 records no packed second word).

* **F1. FLOAT of 1.** `x` = 1: 3.2 shifts left 30 (decimal), `E` = 2036
  - 36 + 1 = 2001: `(10000000000, 2001)` = 1.0.
* **F2. 1.5.** `1.0 + 0.5` with `(10000000000, 2000)`: `d` = 1, exact:
  `(14000000000, 2001)`, packed `31611000540 21200000000` (E10). As a
  small flonum: pointer `100700000`; `-1.5s0` is `100500000`, which
  unpacks to `(24000000000, 2001)`.
* **F3. Cancellation.** `1.0 - 1.0`: `(0, 0)`, packed `31610000000
  21200000000`.
* **F4. Fixnum extremes.** `INTERNAL-FLOAT` of `FIX 77777777`:
  `(17777777600, 2030)`; of `FIX 100000000` (-2^24): `(20000000000,
  2030)`.
* **F5. Tie to even.** `1.0 + 2^-31` (`(10000000000, 1742)`, `d` = 37,
  that is 31 decimal): the addend is exactly half an ulp, `m1` is even:
  `(10000000000, 2001)`. `1.0 + 3*2^-32` (`(14000000000, 1742)`):
  three quarters of an ulp: `(10000000001, 2001)`.
* **F6. Division.** `1/3`: `(12525252525, 1777)`, packed `31610777525
  21225252525`. `-1/3`: `(25252525253, 1777)`. `1/1`: `m1 = m2`, so
  `(10000000000, 2001)`.
* **F7. Product.** `(-1.0) * (-1.0)`, both `(20000000000, 2000)`: `p` =
  2^62, `h` = 2^30: `(10000000000, 2001)` = 1.0.
* **F8. The `d` = 32 case.** `1.0 + (20000000000, 1741)` (-2^-31, `d` =
  40 octal): `m2` becomes -1; the result is `(17777777776, 2000)`, that
  is `1 - 2^-30`, where the exact sum `1 - 2^-31` is
  `(17777777777, 2000)`. With `(20000000000, 1740)` (`d` = 41): `(m1,
  E1)` unchanged.
* **F9. Small-flonum rounding.** From `1 + 2^-17` (`(10000020000,
  2001)`): bit 13 set, bits 0-12 zero, bit 14 zero: no rounding,
  pointer `100600000`. From `1 + 3*2^-18`: rounds up to `100600001`.
  From `1 + 2^-16 + 2^-17`: tie with bit 14 set: rounds up to
  `100600002`. `1.5s0 + 1.5s0` is `101300000`.
* **F10. 0.1.** `1/10` gives `(14631463146, 1775)`, packed `31610776546
  21231463146`, as E10 observed.
* **F11. Float range.** `SMALL-FLOAT` of `(17777740000, 2177)` gives
  `177777777`, the largest small flonum; of `(17777760000, 2177)`
  rounding carries to exponent 400: trap 13504. A flonum product whose
  `E` reaches 4000: trap 13514. `SMALL-FLOAT` of `(10000000000, 1600)`
  (`x` = 0): underflow, trap 13501 when `A-ZUNDERFLOW` is NIL, else
  pointer 0.
* **F12. FIX.** `FIX` of 1.5: `k` = 1: `FIX 1`. Of -1.5 (`(24000000000,
  2001)`): `floor(-3*2^29 / 2^30)` = -2: `FIX 177777776`. Of -2^25 - 1/2,
  `(27777777760, 2032)` (`k` = 26 decimal): the magnitude `floor((2^30
  + 16) / 2^5)` (decimal) = 2^25 is truncated, so the result is the bignum
  `01615000001 200000000` (-2^25), two words consed, where the floor is
  -2^25 - 1.
* **F13. Rounding up to -1/2.** `(27777777777, 2001)` (-1 - 2^-30)
  `+ (10000000000, 1742)` (2^-31): an exact tie with an odd mantissa
  rounds up to `-2^30` and renormalizes to `(20000000001, 2000)`, that
  is -1 + 2^-31, not -1.0 (3.2 step 3).
* **B1. Overflow to a bignum.** `+` with `FIX 77777777` at 5010 and the
  local `FIX 1` (instruction contract N3): cons 2 words at `p`; `p` =
  `01614000001`, `p + 1` = `100000000`; the word at 5010 is
  `EXTENDED-NUMBER p/NEXT` and `t` = `EXTENDED-NUMBER p` (CDR code 0).
  With `FIX 100000000` and the local `FIX 177777777` the sum -2^24 - 1
  gives `01615000001 100000001`.
* **B2. Product overflow.** `FIX 10000 * FIX 10000` = 2^24:
  `01614000001 100000000`. `FIX 40000000 * FIX 40000000` = 2^46: two
  digits, `01614000002 0 100000`.
* **B3. Back to a fixnum.** The bignum 2^24 `-` `FIX 1`: cons 2 words,
  digit `77777777`; 5.1 makes it `FIX 77777777` and returns the 2
  words. `MINUS` of the bignum 2^24 is `FIX 100000000` with nothing
  consed.
* **B4. Carry into a new digit.** The bignum `01614000001 17777777777`
  (2^31 - 1) `+ FIX 1`: cons 3 words; digit 1 = 0, carry 1: `01614000002
  0 1`, nothing returned.
* **B5. Float of a bignum.** 2^100, `01614000004 0 0 0 200` (E10):
  `t` = 200, `h` = 8, `s` = 0: `(10000000000, 2145)`.
* **B6. Bignum by fixnum.** The bignum 2^24 `/ FIX 2`: cons 2 words,
  quotient digit `40000000`; 5.1 makes it `FIX 40000000` and returns
  the words. `/ FIX 0`: trap `DIVIDE-BY-ZERO` with nothing consed.
* **B7. Comparison.** `<` of `FIX 77777777` and the bignum 2^24: T.
  `=` of the same: NIL. `=` of `FIX 1` and 1.0: T. `EQL` of the same:
  NIL. `EQL` of two distinct flonums 1.0: T.
* **B8. The work budget check** (section 11; lengths decimal).
  `*TIMES` of two 1447-digit bignums: the result fits (2895 words),
  `s + i + j + 8` = 2093809 + 2894 + 8 = 2096711 and `W` = 8 x
  2096711 = 16773688. As an instruction of its own the count at the
  check is the operands' pops and header reads, a few units, and the
  budget left is about 16777215 minus those, above `W`: cons 2895
  words and multiply. Run inside an inline callee whose caller has
  already spent 4000 units, the budget left is below 16773215, under
  `W`: the runtime stops `UNIMPLEMENTED` naming `*TIMES`, the operands,
  `W` and the budget left, nothing consed. Two 1448-digit bignums:
  2096704 + 2896 + 8 = 2099608 and `W` = 16796864, above L itself, so
  the runtime stops wherever the row runs, nothing consed, the state as
  at the instruction's start. `*QUO`
  of a 4096-digit dividend by a 2049-digit divisor: `s` = (4096 -
  2049 + 1) x 2049 = 4196352, also a stop. Two 65536-digit bignums:
  the result fits (131073 words) and `s` is 2^32, a stop; a count
  kept in 32 bits would wrap to 0 and pass.
* **R1. `%DIV`.** `FIX 6` by `FIX 177777774` (-4): signs moved, `x` =
  -6, `y` = 4, remainder -2, `g` = 2: a rational `p` = `01616000000`
  (`DTP-HEADER`, type 7), `p + 1` = `FIX 177777775/NEXT` (-3), `p + 2`
  = `FIX 2/NEXT`. `FIX 6` by `FIX 3`: `FIX 2`. `FIX 0` by `FIX 0`: `FIX
  0`.

## 13. Unverified points

* **NU1. Multiply and divide steps.** The float product (4.2) and the
  bignum algorithms rest, like instruction contract 13.11 AU2, on the
  multiply- and divide-step hardware giving the exact signed 64-bit
  product and the exact unsigned quotient and remainder. Experiment:
  the boundary fixture of S3.11 (examples F5-F11, B1-B7) run in the
  reference and compared bit for bit, words consed included. Default:
  the exact values.
* **NU2. The `d` = 32 rule and the division rounding.** F8 and 4.3's
  rounding are read from `FADD3` and `FDIV`; they differ from correct
  rounding, which is what makes them worth a fixture. The same fixture
  runs F8, F13 and a division whose remainder equals `floor(m2 / 2)` with
  `m2` odd. Default: as written.
* **NU3. `FIX` of a large negative float.** 7.3 step 3's truncation is
  read from `FLONUM-BIGFIX`; the fixture runs F12. Default: as written.
* **NU4. Words the division leaves.** 5.4 returns both temporaries, so
  the words they occupied lie above the region's free pointer: the
  dividend copy's (the normalized remainder in its low digits, zeros
  above) and the divisor copy's (the normalized divisor). Their
  contents rest on reading Knuth's algorithm as the microcode runs it.
  Experiment: the fixture divides `(expt 2 100)` by `(+ (expt 2 40) 1)`
  and compares the region word for word, the words above the free
  pointer included. Default: those contents; if the reference differs,
  the lockstep excludes the words above the free pointer from the
  comparison, and this point records it.
* **NU5. CDR codes of a rational's parts.** 7.6 reads `MAKE-RATIONAL`
  as writing the pushed words whole, so `%DIV`'s numerator and
  denominator carry `CDR-NEXT`. E10's `s09-e10` export holds `E10I`
  (`-2\6`); decoding its parts' CDR codes confirms it. Default: as
  written.
* **NU6. Not exercised.** The S0.11 trace runs none of the float
  traps, the call-out of 6.5 or a bignum division. Each is covered by
  the S3.11 fixture: one row per trap entry of section 10 and one
  rational operand per two-operand row.
* **NU7. `SETE-1+` of a rational.** 6.5 reads from the source that the
  CADR stores the Lisp function's value through whatever
  macroinstruction last ran, so the runtime stops instead. Experiment:
  in the reference, `SETE-1+` on a local holding the rational `1\2`,
  then read the local and the word the last instruction of
  `NUMERIC-ONE-ARGUMENT` addresses. The local unchanged and a stray
  write confirm the stop; the local holding `3\2` means the CADR
  restores the register, and the row then returns to a `STOCYC` token
  that stores `t` by 13.6 step 3. Default: the stop.
* **NU8. Work units of a bignum step.** Section 11's bound `W`,
  eight work units a step and a digit, plus 64, is the runtime's
  accounting, not observed: the contract fixes results, not the
  order or number of digit reads. Experiment: run the longest
  product and the longest division section 11 admits, the division
  with operands that take the add-back pass on every quotient digit,
  and compare the work count of instruction contract 3.2 spent from
  the check until the result is made with `W`. The pops and header
  reads before the check are in the count the check reads, and the
  delivery after the result is outside `W` by 3.2's rule. Measure
  too the allocator's region walk in the conses, on an area with many
  full regions, which `W` leaves out: if it can pass the margin
  between `W` and the budget left, add its bound to `W`. Default: as
  specified; if the experiment shows the count passing `W`, raise the
  factor to what it measures.

## 14. Catalog rows

`profiles/100/catalog/contracts.json` gives 16 misc rows of section 1 with
this document as their contract, status `specified`: `*PLUS`, `*DIF`,
`*TIMES`, `*QUO`, `EQL`, `ODDP`, `EVENP`, `HAULONG`, `FIX`,
`INTERNAL-FLOAT`, `SMALL-FLOAT`, `FLOAT-EXPONENT`, `FLOAT-FRACTION`,
`SCALE-FLOAT`, `%DIV` and `%RATIO-CONS`. The rows whose fixnum path is
another contract keep that contract and its status, and their stops
naming S3.11 are specified here: the rows of instruction contract 13.1,
and `*MAX`, `*MIN`, `ABS` and `MINUS` (`MISC 370`, `371`, `407`, `239`),
whose contract is instruction contract 16.6 and whose traps name this
document for their number-class operands and their overflow.

## 15. Dependencies

From the allocator contract (`docs/allocator-contract.md`, S3.3):

* `lm_alloc(vm, STRUCTURE, spec, words, false, roots, &a)`, `roots`
  the named, register-tagged roots of 9.2 (allocator contract sections
  6 and 12):
  `SCONS-T`; cons `words` contiguous structure words in the area
  `spec` names, `spec` being `A-NUM-CNSADF`, or `A-CNSADF` when that
  is NIL (9.2). May trap, transport or switch stack groups; the caller
  holds no host pointer across it and rereads its roots after it.
* `lm_alloc_uncons(vm, a, k)`: `UN-CONS`; hand back the `k` words at
  `a`, the last words of an object consed by `lm_alloc`, as 9.3 says
  (allocator contract section 8).

From the access funnel (design 4.5): the transporting header read and
raw word reads and writes, as the other contracts use them.

From the call package (`docs/callee-contract.md` 12.3):

* `lm_ucall_open(vm)` (`P3ZERO`), then, after pushing the
  support-vector function and `count` argument words,
  `lm_ucall(vm, count, tokens, ntokens)` (`MMJCALL`, callee contract
  12.3: when the innermost token is 1530 it takes the `D-RETURN` form,
  which saves no block) with the tokens 6.5 lists; the stack-group
  package runs them at the `D-MICRO` return (stack-group contract 7.4),
  with the continuations of 13416 and 13506 that 6.5 gives.

From the trap package (design 8.3): `TRAP` with an error-table entry
and the saved registers of section 10, as instruction contract 13.5
uses it.
