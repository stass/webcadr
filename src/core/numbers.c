/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The number paths of the generic arithmetic (docs/numbers-contract.md;
 * section numbers below are that contract's): the bignum, flonum and
 * small-flonum representations (2), the internal float form with its
 * normalization, negation and packing (3), the float arithmetic and
 * comparisons (4), the bignum arithmetic, comparison and one-operand rows
 * (5), the fixnum overflow (5.7), the dispatch (6), the conversions and
 * %DIV's rationals (7). A rational or complex operand (6.5) never reaches
 * these routines: the rows stop on it before.
 *
 * Every routine decides first, reading its operands but changing nothing,
 * so that a stop leaves the state as the instruction found it (11); then
 * it enters the state the microcode runs in (the operands popped, t set,
 * num_entry_t) and only then conses and writes. A cons may purge the
 * extra PDL and move an operand (9.2): the bignum operands it still needs
 * are passed as the allocator's roots and their digits are read again
 * through those roots, never through a copy taken before the cons.
 *
 * Every loop over guest digits is bounded by a header length of at most
 * 2^18 - 1 (BIGNUM-HEADER-LENGTH); every guest read and write goes through
 * the memory funnel.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/objects_table.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * A-memory registers (docs/state-contract.md 1): A-NUM-CNSADF, where a
 * number is consed (9.2), and A-ZUNDERFLOW, non-NIL when a float underflow
 * continues with zero (3.4).
 */
#define A_INDEX(vaddr) ((vaddr) - LM_WINDOW_BASE)
#define A_NUM_CNSADF   A_INDEX(LM_AVAR_NUMBER_CONS_AREA)
#define A_ZUNDERFLOW   A_INDEX(LM_AVAR_ZUNDERFLOW)

/* Bignum fields (2; objects.json numbers). */
#define DIGIT_BITS  31
#define DIGIT_MASK  UINT32_C(0x7fffffff)
#define DIGIT_BIT31 UINT32_C(0x80000000)
#define BIG_SIGN    (UINT32_C(1) << LM_OBJ_NUM_BIGNUM_HEADER_SIGN_POS)
#define BIG_LENGTH  ((UINT32_C(1) << LM_OBJ_NUM_BIGNUM_HEADER_LENGTH_SIZE) - 1u)
#define SETZ        (UINT32_C(1) << 24) /* POSITIVE-SETZ, -NEGATIVE-SETZ */

/* Float fields and exponents (2, 3). */
#define EXCESS          LM_OBJ_NUM_FLONUM_EXPONENT_EXCESS /* 2000 */
#define FIXNUM_EXPONENT (EXCESS + 036)                    /* 2036 (3.1) */
#define FLONUM_E_LIMIT  04000
#define FLONUM_E_MASK   \
	((UINT32_C(1) << LM_OBJ_NUM_HEADER_FLONUM_EXPONENT_SIZE) - 1u)
#define FLONUM_LOW_MASK \
	((UINT32_C(1) << LM_OBJ_NUM_FLONUM_HEADER_LOW_MANTISSA_SIZE) - 1u)
#define FLONUM_HIGH_MASK \
	((UINT32_C(1) << LM_OBJ_NUM_HEADER_FLONUM_HIGH_MANTISSA_SIZE) - 1u)
#define SFL_E_MASK      \
	((UINT32_C(1) << LM_OBJ_NUM_SMALL_FLONUM_EXPONENT_SIZE) - 1u)
#define SFL_FRAC_MASK   \
	((UINT32_C(1) << LM_OBJ_NUM_FLONUM_SMALL_MANTISSA_FIELD_SIZE) - 1u)
#define SFL_FRAC_POS    LM_OBJ_NUM_FLONUM_SMALL_MANTISSA_FIELD_POS /* 14 */
#define SFL_SIGN_BIT    (UINT32_C(1) << 16) /* mantissa bit 30, pointer bit 16 */

static const char WORK_LIMIT[] =
    "a bignum product or long division of 2^24 or more digit steps: the "
    "work limit (instruction contract 3.2, numbers contract 11)";
static const char RATIO_BIGNUM[] =
    "%DIV with a bignum operand needs the bignum GCD, outside the numbers "
    "contract (7.6)";
static const char UNNORMALIZED[] =
    "a float division whose dividend mantissa is not below the divisor's "
    "after FDIV step 4 (unnormalized operands): the microcode's result is "
    "undefined (numbers contract 11)";
static const char GET_FLONUM_HALT[] =
    "GET-FLONUM of an extended number neither a flonum nor a bignum: the "
    "microcode halts (ILLOP; numbers contract 7.4)";
static const char NOT_AN_OPERATION[] =
    "a number routine given an operation it does not define";
static const char NOT_A_NUMBER[] =
    "a number routine given an operand of no number kind";
static const char UNSUPPORTED[] =
    "a bignum of length 0, with a top digit of 0 or a digit with bit 31 "
    "set: the microcode's result is undefined (numbers contract 11)";
static const char TOO_LONG[] =
    "a bignum result longer than BIGNUM-HEADER-LENGTH holds (numbers "
    "contract 11)";

/* One number operation: its instruction, entry and operands for reports. */
typedef struct ctx {
	lm_t *vm;
	const insn_t *in;
	const num_entry_t *entry;
	lm_q_t ops[2];
	size_t nops;
} ctx_t;

/* A float as the microcode computes with it: (m, E), E in excess 2000. */
typedef struct fpair {
	int32_t m;
	int64_t e;
} fpair_t;

/* Which packing a float result takes (6.1). */
typedef enum { FMT_SMALL, FMT_FLONUM } fmt_t;

/*
 * A bignum magnitude as an addition sees it, or a fixnum's as one digit:
 * `ref` is the bignum (0 for a fixnum), the allocator's root across a
 * cons; `neg` is the sign the operation gives the operand.
 */
typedef struct mag {
	lm_q_t ref;
	uint32_t n;
	uint32_t fix;
	bool neg;
} mag_t;

static bool
stop(const ctx_t *c, lm_run_t reason, const char *what)
{
	return lm_t0_arith_stop(c->vm, c->in, reason, what, c->ops, c->nops);
}

static bool
trap(const ctx_t *c, const char *entry)
{
	return lm_t0_arith_trap(c->vm, c->in, entry, c->ops, c->nops);
}

/* u read as a 32-bit two's-complement number, without an
 * implementation-defined conversion. */
static int32_t
s32(uint32_t u)
{
	return u & DIGIT_BIT31 ? -(int32_t)(~u & DIGIT_MASK) - 1 : (int32_t)u;
}

static lm_q_t
fix_word(int64_t v)
{
	return lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX,
	    (uint32_t)v & LM_Q_POINTER_MASK);
}

static lm_q_t
ext_word(lm_vaddr_t p)
{
	return lm_q_make(LM_CDR_NORMAL, LM_DTP_EXTENDED_NUMBER, p);
}

/* ---- Classification (6.1) ---- */

numkind_t
lm_t0_num_type(lm_q_t q)
{
	switch (lm_q_data_type(q)) {
	case LM_DTP_FIX:
	case LM_DTP_CHARACTER:
		return NK_FIXNUM;
	case LM_DTP_SMALL_FLONUM:
		return NK_SMALL_FLONUM;
	case LM_DTP_EXTENDED_NUMBER:
		return NK_EXTENDED;
	case LM_DTP_SYMBOL:
	case LM_DTP_LOCATIVE:
	case LM_DTP_LIST:
	case LM_DTP_U_ENTRY:
	case LM_DTP_FEF_POINTER:
	case LM_DTP_ARRAY_POINTER:
	case LM_DTP_STACK_GROUP:
	case LM_DTP_CLOSURE:
	case LM_DTP_SELECT_METHOD:
	case LM_DTP_INSTANCE:
	case LM_DTP_INSTANCE_HEADER:
	case LM_DTP_ENTITY:
	case LM_DTP_STACK_CLOSURE:
		return NK_WRONG;
	default:
		return NK_HALT;
	}
}

static numkind_t
header_kind(lm_q_t h)
{
	if (lm_q_data_type(h) != LM_DTP_HEADER)
		return NK_HALT;
	switch ((h & LM_HEADER_TYPE_FIELD_MASK) >> LM_HEADER_TYPE_FIELD_POS) {
	case LM_HEADER_TYPE_FLONUM:
		return NK_FLONUM;
	case LM_HEADER_TYPE_BIGNUM:
		return NK_BIGNUM;
	case LM_HEADER_TYPE_COMPLEX:
	case LM_HEADER_TYPE_RATIONAL:
		return NK_OUT;
	default:
		return NK_HALT;
	}
}

bool
lm_t0_num_classify(lm_t *vm, const insn_t *in, lm_q_t q, lm_q_t t_at_trap,
    num_t *n)
{
	lm_q_t h = 0;
	lm_vaddr_t at = 0;

	*n = (num_t){ .word = q, .kind = lm_t0_num_type(q) };
	if (n->kind != NK_EXTENDED)
		return true;
	if (!lm_t0_read_typed(vm, in, lm_q_pointer(q), LM_KIND_TRANSPORT_HEADER,
	    t_at_trap, &h, &at))
		return false;
	n->header = h;
	n->ref = ext_word(at);
	n->kind = header_kind(h);
	return true;
}

/* ---- Memory: reads, conses, writes and returns (9) ---- */

/* The state the routine runs in (num_entry_t). */
static bool
enter(const ctx_t *c)
{
	lm_t *vm = c->vm;
	const num_entry_t *e = c->entry;

	/* The push writes at sp + 1, the slot; the pop leaves sp below it. */
	vm->state.sp = e->slot - 1u;
	if (e->push && !lm_t0_push(vm, c->in, e->t))
		return false;
	vm->state.sp = e->slot - 1u;
	vm->state.t = typed_pointer(e->t);
	return true;
}

static bool
read_word(const ctx_t *c, lm_q_t ref, uint32_t i, lm_q_t *w)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!lm_t0_form_address(c->vm, c->in, lm_q_pointer(ref), i, &va))
		return false;
	if ((status = lm_mem_read(va, w)) != LM_MEM_OK)
		return lm_t0_mem_stop(c->vm, c->in, status,
		    "a number's read stopped");
	return true;
}

static bool
write_word(const ctx_t *c, lm_vaddr_t va, lm_q_t w)
{
	lm_mem_status_t status = lm_mem_write(va, w);

	return status == LM_MEM_OK || lm_t0_mem_stop(c->vm, c->in, status,
	    "a number's write stopped");
}

/* SCONS-T (9.2): `words` structure words in A-NUM-CNSADF's area. */
static bool
cons(const ctx_t *c, uint32_t words, alloc_roots_t *roots, lm_vaddr_t *p)
{
	return lm_t0_alloc(c->vm, c->in, ALLOC_STRUCTURE,
	    c->vm->a_memory[A_NUM_CNSADF], words, false, roots, p);
}

static bool
uncons(const ctx_t *c, lm_vaddr_t a, uint32_t k)
{
	return lm_t0_alloc_uncons(c->vm, c->in, a, k);
}

/* ---- Bignums (2, 5) ---- */

static uint32_t
big_length(const num_t *n)
{
	return n->header & BIG_LENGTH;
}

static bool
big_negative(const num_t *n)
{
	return (n->header & BIG_SIGN) != 0;
}

static lm_q_t
big_header(bool neg, uint32_t length)
{
	return lm_q_make(LM_CDR_NORMAL, LM_DTP_HEADER,
	    ((uint32_t)LM_HEADER_TYPE_BIGNUM << LM_HEADER_TYPE_FIELD_POS) |
	    (neg ? BIG_SIGN : 0) | length);
}

/* Digit i (1 the least significant) of the bignum at ref, a raw word. */
static bool
read_digit(const ctx_t *c, lm_q_t ref, uint32_t i, uint32_t *d)
{
	lm_q_t w = 0;

	if (!read_word(c, ref, i, &w))
		return false;
	*d = w;
	return true;
}

/*
 * The canonical shape the microcode's loops assume of an operand whose
 * digits they read (11): a length of at least 1, no digit with bit 31
 * set, a top digit other than 0.
 */
static bool
big_check(const ctx_t *c, const num_t *n)
{
	const uint32_t len = big_length(n);
	uint32_t d = 0;

	if (len == 0)
		return stop(c, LM_STOP_UNIMPLEMENTED, UNSUPPORTED);
	for (uint32_t i = 1; i <= len; i++) {
		if (!read_digit(c, n->ref, i, &d))
			return false;
		if (d & DIGIT_BIT31)
			return stop(c, LM_STOP_UNIMPLEMENTED, UNSUPPORTED);
	}
	return d != 0 || stop(c, LM_STOP_UNIMPLEMENTED, UNSUPPORTED);
}

static bool
checked(const ctx_t *c, const num_t *n)
{
	return n->kind != NK_BIGNUM || big_check(c, n);
}

static mag_t
mag_of(const num_t *n, bool flip)
{
	int32_t x;

	if (n->kind == NK_BIGNUM)
		return (mag_t){ .ref = n->ref, .n = big_length(n),
		    .neg = big_negative(n) != flip };
	x = lm_q_fixnum_value(n->word);
	return (mag_t){ .n = 1, .neg = (x < 0) != flip,
	    .fix = (uint32_t)(x < 0 ? -(int64_t)x : x) };
}

/* Digit i of a magnitude, 0 past its length. */
static bool
mag_digit(const ctx_t *c, const mag_t *m, uint32_t i, uint32_t *d)
{
	*d = 0;
	if (i > m->n)
		return true;
	if (m->ref == 0) {
		*d = m->fix;
		return true;
	}
	return read_digit(c, m->ref, i, d);
}

/*
 * The roots of a cons with two magnitudes (9.2): two bignums in M-Q and
 * M-R as the routine has arranged them; a bignum with a fixnum in M-Q.
 */
static void
roots_of(alloc_roots_t *roots, mag_t *q, mag_t *r)
{
	if (q->ref != 0 && r->ref != 0) {
		roots->reg[ROOT_M_Q] = &q->ref;
		roots->reg[ROOT_M_R] = &r->ref;
	} else {
		roots->reg[ROOT_M_Q] = q->ref != 0 ? &q->ref : &r->ref;
	}
}

/*
 * Adding magnitudes (5.2): max(i, j) + 2 words, the sign x's; a final
 * carry of 0 shortens the result by one digit and returns its word.
 */
static bool
add_mags(const ctx_t *c, mag_t *x, mag_t *y, lm_q_t *result)
{
	const uint32_t top = x->n > y->n ? x->n : y->n;
	alloc_roots_t roots = { 0 };
	uint32_t dx, dy, carry = 0;
	lm_vaddr_t p;

	mag_t *longer = x->n > y->n ? x : y, *other = longer == x ? y : x;

	/* M-R the longer operand, y at equal lengths; M-Q the other. */
	roots_of(&roots, other, longer);
	if (!enter(c) || !cons(c, top + 2u, &roots, &p) ||
	    !write_word(c, p, big_header(x->neg, top + 1u)))
		return false;
	for (uint32_t i = 1; i <= top; i++) {
		uint64_t s;

		if (!mag_digit(c, x, i, &dx) || !mag_digit(c, y, i, &dy))
			return false;
		s = (uint64_t)dx + dy + carry;
		carry = (uint32_t)(s >> DIGIT_BITS);
		if (!write_word(c, p + i, (uint32_t)s & DIGIT_MASK))
			return false;
	}
	if (!write_word(c, p + top + 1u, carry))
		return false;
	*result = ext_word(p);
	return carry != 0 || (write_word(c, p, big_header(x->neg, top)) &&
	    uncons(c, p + top + 1u, 1));
}

/*
 * BSUB's comparison of magnitudes (5.2): *cmp is the sign of |x| - |y|
 * and *len the length the difference is consed with: the longer length,
 * or at equal lengths the highest digit index at which they differ.
 */
static bool
compare_mags(const ctx_t *c, const mag_t *x, const mag_t *y, int *cmp,
    uint32_t *len)
{
	uint32_t dx, dy;

	if (x->n != y->n) {
		*cmp = x->n > y->n ? 1 : -1;
		*len = x->n > y->n ? x->n : y->n;
		return true;
	}
	for (uint32_t i = x->n; i >= 1; i--) {
		if (!mag_digit(c, x, i, &dx) || !mag_digit(c, y, i, &dy))
			return false;
		if (dx != dy) {
			*cmp = dx > dy ? 1 : -1;
			*len = i;
			return true;
		}
	}
	*cmp = 0;
	*len = 0;
	return true;
}

/*
 * BCLEANUP (5.1) of the len-digit result at p with sign neg, whose top
 * non-zero digit is k and first digit d1.
 */
static bool
cleanup(const ctx_t *c, lm_vaddr_t p, uint32_t len, bool neg, uint32_t k,
    uint32_t d1, lm_q_t *result)
{
	if (k <= 1 && (d1 < SETZ || (d1 == SETZ && neg))) {
		*result = fix_word(neg ? -(int64_t)d1 : (int64_t)d1);
		return uncons(c, p, len + 1u);
	}
	*result = ext_word(p);
	if (k == len)
		return true;
	return write_word(c, p, big_header(neg, k)) &&
	    uncons(c, p + k + 1u, len - k);
}

/*
 * Subtracting magnitudes (5.2): the smaller from the larger, the sign the
 * larger's; equal magnitudes are FIX 0 with nothing consed.
 */
static bool
sub_mags(const ctx_t *c, mag_t *x, mag_t *y, lm_q_t *result)
{
	alloc_roots_t roots = { 0 };
	mag_t *big, *small;
	uint32_t len, db, ds, d1 = 0, k = 0, borrow = 0;
	lm_vaddr_t p;
	int cmp;

	if (!compare_mags(c, x, y, &cmp, &len))
		return false;
	if (cmp == 0) {
		*result = fix_word(0);
		return enter(c);
	}
	big = cmp > 0 ? x : y;
	small = cmp > 0 ? y : x;
	/* M-Q the larger magnitude, M-R the smaller. */
	roots_of(&roots, big, small);
	if (!enter(c) || !cons(c, len + 1u, &roots, &p) ||
	    !write_word(c, p, big_header(big->neg, len)))
		return false;
	for (uint32_t i = 1; i <= len; i++) {
		int64_t diff;
		uint32_t d;

		if (!mag_digit(c, big, i, &db) || !mag_digit(c, small, i, &ds))
			return false;
		diff = (int64_t)db - ds - borrow;
		borrow = diff < 0;
		d = (uint32_t)(diff + (borrow ? INT64_C(1) << DIGIT_BITS : 0));
		if (!write_word(c, p + i, d))
			return false;
		if (d != 0)
			k = i;
		if (i == 1)
			d1 = d;
	}
	return cleanup(c, p, len, big->neg, k, d1, result);
}

/*
 * a + b or a - b of two integers, at least one a bignum (5.2): the
 * magnitudes add when the operation and the signs make them add.
 */
static bool
big_add(const ctx_t *c, const num_t *a, const num_t *b, bool subtract,
    lm_q_t *result)
{
	mag_t x, y;

	/* FXBRETQ: x + b, b + x and b - x of a fixnum 0 return b itself. */
	if (!subtract && a->kind == NK_FIXNUM &&
	    lm_q_fixnum_value(a->word) == 0) {
		*result = b->ref;
		return enter(c);
	}
	if (b->kind == NK_FIXNUM && lm_q_fixnum_value(b->word) == 0) {
		*result = a->ref;
		return enter(c);
	}
	x = mag_of(a, false);
	y = mag_of(b, subtract);
	/* A sum's length is known from the headers: checked first (11). */
	if (x.neg == y.neg && (x.n >= BIG_LENGTH || y.n >= BIG_LENGTH))
		return stop(c, LM_STOP_UNIMPLEMENTED, TOO_LONG);
	if (!checked(c, a) || !checked(c, b))
		return false;
	if (x.neg == y.neg)
		return add_mags(c, &x, &y, result);
	return sub_mags(c, &x, &y, result);
}

/* The order of two integers, at least one a bignum (5.5): -1, 0, 1. */
static bool
big_order(const ctx_t *c, const num_t *a, const num_t *b, int *order)
{
	mag_t x, y;
	uint32_t len;
	int cmp;

	if (a->kind == NK_FIXNUM) {
		*order = big_negative(b) ? 1 : -1;
		return true;
	}
	if (b->kind == NK_FIXNUM) {
		*order = big_negative(a) ? -1 : 1;
		return true;
	}
	if (big_negative(a) != big_negative(b)) {
		*order = big_negative(a) ? -1 : 1;
		return true;
	}
	x = mag_of(a, false);
	y = mag_of(b, false);
	if (x.n == y.n && (!big_check(c, a) || !big_check(c, b)))
		return false;
	if (!compare_mags(c, &x, &y, &cmp, &len))
		return false;
	*order = big_negative(a) ? -cmp : cmp;
	return true;
}

/* BEQL (5.5): equal rest fields and equal digits. */
static bool
big_equal(const ctx_t *c, const num_t *a, const num_t *b, bool *equal)
{
	mag_t x, y;
	uint32_t len;
	int cmp;

	*equal = false;
	if (a->kind != NK_BIGNUM || b->kind != NK_BIGNUM ||
	    (a->header & LM_HEADER_REST_FIELD_MASK) !=
	    (b->header & LM_HEADER_REST_FIELD_MASK))
		return true;
	if (!big_check(c, a) || !big_check(c, b))
		return false;
	x = mag_of(a, false);
	y = mag_of(b, false);
	if (!compare_mags(c, &x, &y, &cmp, &len))
		return false;
	*equal = cmp == 0;
	return true;
}

/* BIGNUM-COPY (5.6): n + 1 words, the digits copied, the sign neg. */
static bool
big_copy(const ctx_t *c, const num_t *q, bool neg, lm_q_t *result)
{
	alloc_roots_t roots = { 0 };
	mag_t m = mag_of(q, false);
	lm_vaddr_t p;
	uint32_t d;

	if (!big_check(c, q))
		return false;
	roots.reg[ROOT_M_Q] = &m.ref;
	if (!enter(c) || !cons(c, m.n + 1u, &roots, &p) ||
	    !write_word(c, p, big_header(neg, m.n)))
		return false;
	for (uint32_t i = 1; i <= m.n; i++) {
		if (!mag_digit(c, &m, i, &d) || !write_word(c, p + i, d))
			return false;
	}
	*result = ext_word(p);
	return true;
}

/* ---- The internal float form (3) ---- */

/*
 * FRND (3.2 step 3): rounds (m, q) to nearest, ties to even; a carry out
 * of the top renormalizes as the microcode's FRND2-FRND4 do.
 */
static fpair_t
frnd(int32_t m, uint32_t q, int64_t e)
{
	int64_t s;

	if (q < DIGIT_BIT31 || (q == DIGIT_BIT31 && (m & 1) == 0))
		return (fpair_t){ m, e };
	s = (int64_t)m + 1;
	if (s == INT64_C(1) << 31)
		return (fpair_t){ INT32_C(1) << 30, e + 1 };
	if (s == -(INT64_C(1) << 30))
		return (fpair_t){ INT32_MIN + 1, e - 1 };
	return (fpair_t){ (int32_t)s, e };
}

/*
 * FNORM (3.2): normalizes the 64-bit pair (m, q) with exponent e and
 * rounds. Step 1's loop shifts three bits out of the 64-bit pair each
 * time and returns zero once m is 0, so it runs at most 22 times.
 */
static fpair_t
fnorm(int32_t m, uint32_t q, int64_t e)
{
	uint64_t v = ((uint64_t)(uint32_t)m << 32) | q;
	unsigned top;

	for (;;) {
		top = (unsigned)(v >> 60);
		if (top != 0 && top != 0xf)
			break;
		v <<= 3;
		e -= 3;
		if ((v >> 32) == 0)
			return (fpair_t){ 0, 0 };
	}
	e += 1;
	if (top == 0x1 || top == 0xe) {
		v <<= 2;
		e -= 2;
	} else if (top == 0x2 || top == 0x3 || top == 0xc || top == 0xd) {
		v <<= 1;
		e -= 1;
	}
	return frnd(s32((uint32_t)(v >> 32)), (uint32_t)v, e);
}

/* FNEG (3.3): a normalized input stays normalized. */
static fpair_t
fneg(fpair_t f)
{
	if (f.m == INT32_MIN)
		return (fpair_t){ INT32_C(1) << 30, f.e + 1 };
	if (f.m == INT32_C(1) << 30)
		return (fpair_t){ INT32_MIN, f.e - 1 };
	return (fpair_t){ -f.m, f.e };
}

/* The number of significant bits of a non-zero digit, 1 to 31. */
static unsigned
haulong(uint32_t d)
{
	unsigned h = 0;

	for (; d != 0 && h < DIGIT_BITS; d >>= 1)
		h++;
	return h;
}

/*
 * FLOAT-A-BIGNUM (3.1): the top 31 bits, rounded on the one bit below
 * them (half up, no sticky bits) when the top digit has fewer than 31.
 */
static bool
big_float(const ctx_t *c, const num_t *n, fpair_t *f)
{
	const uint32_t len = big_length(n);
	uint32_t s = 0, t = 0, m, h, carry = 0;

	if (len == 0)
		return stop(c, LM_STOP_UNIMPLEMENTED, UNSUPPORTED);
	if ((len > 1 && !read_digit(c, n->ref, len - 1u, &s)) ||
	    !read_digit(c, n->ref, len, &t))
		return false;
	if (t == 0 || ((s | t) & DIGIT_BIT31) != 0)
		return stop(c, LM_STOP_UNIMPLEMENTED, UNSUPPORTED);
	h = haulong(t);
	m = t;
	if (h < DIGIT_BITS) {
		m = (t << (DIGIT_BITS - h)) | (s >> h);
		if ((s >> (h - 1u)) & 1u && ++m == DIGIT_BIT31) {
			m = UINT32_C(1) << 30;
			carry = 1;
		}
	}
	*f = (fpair_t){ (int32_t)m,
	    (int64_t)DIGIT_BITS * (len - 1u) + h + EXCESS + carry };
	if (big_negative(n))
		*f = fneg(*f);
	return true;
}

/* Unpacking (3.1): a fixnum, small flonum, flonum or bignum as a pair. */
static bool
unpack(const ctx_t *c, const num_t *n, fpair_t *f)
{
	const uint32_t p = lm_q_pointer(n->word);
	uint32_t x, m;
	lm_q_t low = 0;

	switch (n->kind) {
	case NK_FIXNUM:
		*f = fnorm(lm_q_fixnum_value(n->word), 0, FIXNUM_EXPONENT);
		return true;
	case NK_SMALL_FLONUM:
		x = (p >> LM_OBJ_NUM_SMALL_FLONUM_EXPONENT_POS) & SFL_E_MASK;
		m = (p & SFL_FRAC_MASK) << SFL_FRAC_POS;
		if (x != 0 && (p & SFL_SIGN_BIT) == 0)
			m |= DIGIT_BIT31;
		*f = (fpair_t){ s32(m), x == 0 ? 0 : (int64_t)x +
		    LM_OBJ_NUM_SMALL_FLONUM_EXPONENT_OFFSET };
		return true;
	case NK_FLONUM:
		if (!read_word(c, n->ref, 1, &low))
			return false;
		m = ((n->header & FLONUM_HIGH_MASK) <<
		    LM_OBJ_NUM_FLONUM_HEADER_HIGH_MANTISSA_POS) |
		    (low & FLONUM_LOW_MASK);
		*f = (fpair_t){ s32(m),
		    (n->header >> LM_OBJ_NUM_HEADER_FLONUM_EXPONENT_POS) &
		    FLONUM_E_MASK };
		return true;
	case NK_BIGNUM:
		return big_float(c, n, f);
	default:
		return stop(c, LM_STOP_FAULT, NOT_A_NUMBER);
	}
}

/* A-ZUNDERFLOW is NIL: an underflow traps (3.4). */
static bool
underflow_traps(const ctx_t *c)
{
	return is_nil(c->vm, c->vm->a_memory[A_ZUNDERFLOW]);
}

/* FLOPACK (3.4): a new two-word flonum, result in *result. */
static bool
flopack(const ctx_t *c, fpair_t f, lm_q_t *result)
{
	lm_vaddr_t p;
	uint32_t m;

	if (f.e <= 0 && f.m != 0) {
		if (underflow_traps(c))
			return trap(c, "13530 FLOATING-EXPONENT-UNDERFLOW FLO");
		f = (fpair_t){ 0, 0 };
	}
	if (f.e >= FLONUM_E_LIMIT)
		return trap(c, "13514 FLOATING-EXPONENT-OVERFLOW FLO");
	m = (uint32_t)f.m;
	if (!cons(c, 2, NULL, &p) ||
	    !write_word(c, p + 1u, lm_q_make(LM_CDR_NIL, LM_DTP_FIX,
	    m & FLONUM_LOW_MASK)) ||
	    !write_word(c, p, lm_q_make(LM_CDR_NEXT, LM_DTP_HEADER,
	    ((uint32_t)LM_HEADER_TYPE_FLONUM << LM_HEADER_TYPE_FIELD_POS) |
	    (((uint32_t)f.e & FLONUM_E_MASK) <<
	    LM_OBJ_NUM_HEADER_FLONUM_EXPONENT_POS) |
	    (m >> LM_OBJ_NUM_FLONUM_HEADER_HIGH_MANTISSA_POS))))
		return false;
	*result = ext_word(p);
	return true;
}

/*
 * SFLPACK-T (3.4): the small flonum is pushed with CDR-NEXT at sp + 1 (a
 * trap leaves it there) and popped into t, which is *result.
 */
static bool
sflpack_t(const ctx_t *c, fpair_t f, lm_q_t *result)
{
	lm_t *vm = c->vm;
	uint32_t m = (uint32_t)f.m, x;
	lm_q_t w;
	int64_t s;

	if ((m & 0x2000u) != 0 && ((m & 0x1fffu) != 0 || (m & 0x4000u) != 0)) {
		/* Round up and renormalize as 3.2 step 3. A sum of 2^31 or
		 * more (below 2^31 + 2^13) is (2^30, E + 1) once bits 0-13 are
		 * cleared; one from -2^30 up becomes (-2^31 + 1, E - 1), which
		 * the clearing makes -2^31. Either is the rounded value. */
		s = (int64_t)f.m + 0x2000;
		if (s >= INT64_C(1) << 31)
			f = (fpair_t){ INT32_C(1) << 30, f.e + 1 };
		else if (f.m < -(INT32_C(1) << 30) && s >= -(INT64_C(1) << 30))
			f = (fpair_t){ INT32_MIN + 1, f.e - 1 };
		else
			f.m = (int32_t)s;
		m = (uint32_t)f.m;
	}
	m &= ~UINT32_C(0x3fff);
	w = lm_q_make(LM_CDR_NEXT, LM_DTP_SMALL_FLONUM,
	    (m >> SFL_FRAC_POS) & SFL_FRAC_MASK);
	x = 0;
	if (m == 0) {
		w = lm_q_make(LM_CDR_NEXT, LM_DTP_SMALL_FLONUM, 0);
	} else if (f.e - LM_OBJ_NUM_SMALL_FLONUM_EXPONENT_OFFSET <= 0) {
		if (!lm_t0_push(vm, c->in, w))
			return false;
		vm->state.t = w;
		if (underflow_traps(c))
			return trap(c, "13501 FLOATING-EXPONENT-UNDERFLOW SFL");
		vm->state.sp--;
		w = lm_q_make(LM_CDR_NEXT, LM_DTP_SMALL_FLONUM, 0);
	} else {
		x = (uint32_t)(f.e - LM_OBJ_NUM_SMALL_FLONUM_EXPONENT_OFFSET);
		w |= (x & SFL_E_MASK) << LM_OBJ_NUM_SMALL_FLONUM_EXPONENT_POS;
	}
	if (!lm_t0_push(vm, c->in, w))
		return false;
	vm->state.t = w;
	if (x > LM_OBJ_NUM_SMALL_FLONUM_MAX_EXPONENT)
		return trap(c, "13504 FLOATING-EXPONENT-OVERFLOW SFL");
	vm->state.sp--;
	*result = w;
	return true;
}

static bool
pack(const ctx_t *c, fmt_t fmt, fpair_t f, lm_q_t *result)
{
	return fmt == FMT_SMALL ? sflpack_t(c, f, result) :
	    flopack(c, f, result);
}

/* 4.4: a > b by sign, then exponent, then mantissa. */
static bool
fgreater(fpair_t a, fpair_t b)
{
	if (a.m < 0 && b.m >= 0)
		return false;
	if (b.m < 0 && a.m >= 0)
		return true;
	if (a.m >= 0)
		return a.e > b.e || (a.e == b.e && a.m > b.m);
	return a.e < b.e || (a.e == b.e && a.m > b.m);
}

static bool
is_float(numkind_t k)
{
	return k == NK_SMALL_FLONUM || k == NK_FLONUM;
}

/* The kinds the number routines take; the rows stop on the others. */
static bool
is_number(numkind_t k)
{
	return k == NK_FIXNUM || k == NK_BIGNUM || is_float(k);
}

/* ---- Bignum multiplication and division (5.3, 5.4) ---- */

/*
 * The work limit (11; instruction contract 3.2) of a product of i and j
 * digits (i * j steps) or a long division (rows = i - j + 1, j steps
 * each): counted exactly in 64 bits before the first cons.
 */
#define BIGNUM_WORK_LIMIT (UINT64_C(1) << 24)

static bool
within_work_limit(uint32_t rows, uint32_t j)
{
	return (uint64_t)rows * j < BIGNUM_WORK_LIMIT;
}

/* Writes digit i of the bignum at ref, a raw word. */
static bool
write_digit(const ctx_t *c, lm_q_t ref, uint32_t i, uint32_t d)
{
	return write_word(c, lm_q_pointer(ref) + i, d);
}

/*
 * BMPY (5.3): i + j + 1 words, the sign the XOR of the signs; the digits
 * are accumulated in the product, which starts at 0. A top digit of 0
 * shortens it by one digit and returns that word.
 */
static bool
big_mul_big(const ctx_t *c, const num_t *a, const num_t *b, lm_q_t *result)
{
	alloc_roots_t roots = { 0 };
	mag_t x = mag_of(a, false), y = mag_of(b, false);
	const bool neg = x.neg != y.neg;
	const uint32_t len = x.n + y.n;
	uint32_t dx, dy, dr, top;
	lm_q_t prod;
	lm_vaddr_t p;

	if (len > BIG_LENGTH)
		return stop(c, LM_STOP_UNIMPLEMENTED, TOO_LONG);
	if (!within_work_limit(x.n, y.n))
		return stop(c, LM_STOP_UNIMPLEMENTED, WORK_LIMIT);
	if (!big_check(c, a) || !big_check(c, b))
		return false;
	/* M-Q = a, M-R = b. */
	roots.reg[ROOT_M_Q] = &x.ref;
	roots.reg[ROOT_M_R] = &y.ref;
	if (!enter(c) || !cons(c, len + 1u, &roots, &p) ||
	    !write_word(c, p, big_header(neg, len)))
		return false;
	prod = ext_word(p);
	for (uint32_t k = 1; k <= len; k++) {
		if (!write_digit(c, prod, k, 0))
			return false;
	}
	for (uint32_t i = 1; i <= x.n; i++) {
		uint64_t carry = 0;

		if (!mag_digit(c, &x, i, &dx))
			return false;
		for (uint32_t j = 1; j <= y.n; j++) {
			uint64_t s;

			if (!mag_digit(c, &y, j, &dy) ||
			    !read_digit(c, prod, i + j - 1u, &dr))
				return false;
			s = (uint64_t)dx * dy + dr + carry;
			carry = s >> DIGIT_BITS;
			if (!write_digit(c, prod, i + j - 1u,
			    (uint32_t)s & DIGIT_MASK))
				return false;
		}
		if (!write_digit(c, prod, i + y.n, (uint32_t)carry))
			return false;
	}
	if (!read_digit(c, prod, len, &top))
		return false;
	*result = prod;
	return top != 0 || (write_word(c, p, big_header(neg, len - 1u)) &&
	    uncons(c, p + len, 1));
}

/*
 * BFXMPY (5.3): the fixnum x times the bignum q, in either order. x = 0 is
 * FIX 0; x = -1 times a one-digit 2^24 is FIX -2^24 whatever q's sign;
 * otherwise n + 2 words, the sign flipped for a negative x, a top digit of
 * 0 returned.
 */
static bool
big_mul_fix(const ctx_t *c, int32_t x, const num_t *q, lm_q_t *result)
{
	alloc_roots_t roots = { 0 };
	mag_t m = mag_of(q, x < 0);
	const uint32_t ux = (uint32_t)(x < 0 ? -(int64_t)x : x);
	uint64_t carry = 0;
	uint32_t d = 0;
	lm_vaddr_t p;

	if (x == 0) {
		*result = fix_word(0);
		return enter(c);
	}
	if (x == -1 && m.n == 1) {
		if (!read_digit(c, m.ref, 1, &d))
			return false;
		if (d == SETZ) {
			*result = fix_word(-(int64_t)SETZ);
			return enter(c);
		}
	}
	if (m.n >= BIG_LENGTH)
		return stop(c, LM_STOP_UNIMPLEMENTED, TOO_LONG);
	if (!big_check(c, q))
		return false;
	roots.reg[ROOT_M_Q] = &m.ref;
	if (!enter(c) || !cons(c, m.n + 2u, &roots, &p) ||
	    !write_word(c, p, big_header(m.neg, m.n + 1u)))
		return false;
	for (uint32_t i = 1; i <= m.n; i++) {
		uint64_t s;

		if (!mag_digit(c, &m, i, &d))
			return false;
		s = (uint64_t)ux * d + carry;
		carry = s >> DIGIT_BITS;
		if (!write_word(c, p + i, (uint32_t)s & DIGIT_MASK))
			return false;
	}
	if (!write_word(c, p + m.n + 1u, (uint32_t)carry))
		return false;
	*result = ext_word(p);
	return carry != 0 || (write_word(c, p, big_header(m.neg, m.n)) &&
	    uncons(c, p + m.n + 1u, 1));
}

static bool
big_mul(const ctx_t *c, const num_t *a, const num_t *b, lm_q_t *result)
{
	if (a->kind == NK_FIXNUM)
		return big_mul_fix(c, lm_q_fixnum_value(a->word), b, result);
	if (b->kind == NK_FIXNUM)
		return big_mul_fix(c, lm_q_fixnum_value(b->word), a, result);
	return big_mul_big(c, a, b, result);
}

/*
 * BFXIDIV (5.4): the bignum q divided by the magnitude y (1 to 2^31 - 1)
 * of sign yneg, from the top digit down: n + 1 words, made canonical.
 */
static bool
big_div_digit(const ctx_t *c, const num_t *q, uint32_t y, bool yneg,
    lm_q_t *result)
{
	alloc_roots_t roots = { 0 };
	mag_t m = mag_of(q, yneg);
	uint64_t rem = 0;
	uint32_t d, k = 0, d1 = 0;
	lm_vaddr_t p;

	roots.reg[ROOT_M_Q] = &m.ref;
	if (!enter(c) || !cons(c, m.n + 1u, &roots, &p) ||
	    !write_word(c, p, big_header(m.neg, m.n)))
		return false;
	for (uint32_t i = m.n; i >= 1; i--) {
		uint64_t cur;
		uint32_t qd;

		if (!mag_digit(c, &m, i, &d))
			return false;
		cur = (rem << DIGIT_BITS) | d;
		qd = (uint32_t)(cur / y);
		rem = cur % y;
		if (!write_word(c, p + i, qd))
			return false;
		if (qd != 0 && k == 0)
			k = i;
		if (i == 1)
			d1 = qd;
	}
	return cleanup(c, p, m.n, m.neg, k, d1, result);
}

/*
 * The digits 1 to n of src shifted left s bits (0 to 30) into the digits
 * 1 to n of dst; a digit past src's length is 0.
 */
static bool
shift_copy(const ctx_t *c, const mag_t *src, lm_q_t dst, uint32_t n,
    unsigned s)
{
	uint32_t d, below = 0;

	for (uint32_t k = 1; k <= n; k++) {
		if (!mag_digit(c, src, k, &d) || !write_digit(c, dst, k,
		    ((d << s) & DIGIT_MASK) | (below >> (DIGIT_BITS - s))))
			return false;
		below = d;
	}
	return true;
}

/*
 * One step of algorithm D (Knuth, TAOCP 4.3.1) in base 2^31: the quotient
 * digit *qd at position k of u (the dividend copy) divided by v (n digits,
 * its top digit's bit 30 set); u's digits k to k + n become the partial
 * remainder. Positions count from 0, so position k is guest digit k + 1.
 * The estimate is corrected by the two top digits of v (D3) and, when the
 * product still exceeds the dividend, by one add-back (D6), which leaves
 * the top digit 0.
 */
static bool
bidiv_step(const ctx_t *c, lm_q_t u, lm_q_t v, uint32_t n, uint32_t k,
    uint32_t *qd)
{
	uint32_t ut, u1, u2, vt, vs, du, dv;
	uint64_t num, qhat, rhat, carry = 0, borrow = 0;
	int64_t diff;

	if (!read_digit(c, u, k + n + 1u, &ut) ||
	    !read_digit(c, u, k + n, &u1) ||
	    !read_digit(c, u, k + n - 1u, &u2) ||
	    !read_digit(c, v, n, &vt) || !read_digit(c, v, n - 1u, &vs))
		return false;
	num = ((uint64_t)ut << DIGIT_BITS) | u1;
	qhat = num / vt;
	rhat = num % vt;
	while (qhat > DIGIT_MASK || qhat * vs > ((rhat << DIGIT_BITS) | u2)) {
		qhat--;
		rhat += vt;
		if (rhat > DIGIT_MASK)
			break;
	}
	for (uint32_t t = 1; t <= n; t++) {
		uint64_t pr;

		if (!read_digit(c, v, t, &dv) || !read_digit(c, u, k + t, &du))
			return false;
		pr = qhat * dv + carry;
		carry = pr >> DIGIT_BITS;
		diff = (int64_t)du - (int64_t)(pr & DIGIT_MASK) -
		    (int64_t)borrow;
		borrow = diff < 0;
		if (!write_digit(c, u, k + t, (uint32_t)(diff +
		    (borrow ? INT64_C(1) << DIGIT_BITS : 0))))
			return false;
	}
	diff = (int64_t)ut - (int64_t)carry - (int64_t)borrow;
	if (diff >= 0) {
		*qd = (uint32_t)qhat;
		return write_digit(c, u, k + n + 1u, (uint32_t)diff);
	}
	/* The estimate was one too large: add v back (D6). */
	*qd = (uint32_t)(qhat - 1u);
	carry = 0;
	for (uint32_t t = 1; t <= n; t++) {
		uint64_t s;

		if (!read_digit(c, v, t, &dv) || !read_digit(c, u, k + t, &du))
			return false;
		s = (uint64_t)du + dv + carry;
		carry = s >> DIGIT_BITS;
		if (!write_digit(c, u, k + t, (uint32_t)s & DIGIT_MASK))
			return false;
	}
	/* The partial remainder is now below v: its top digit is 0. */
	return write_digit(c, u, k + n + 1u, 0);
}

/*
 * BIDIV's long division (5.4) of |a| by |b|, lengths i >= j >= 2. Conses
 * the quotient (i - j + 2 words), the dividend copy shifted left by s so
 * that the divisor's top digit has bit 30 set (i + 2 words, header length
 * i + 1) and, when s > 0, the divisor copy shifted alike (j + 1 words),
 * each with the roots of 9.2; then returns the copies, last consed first,
 * and makes the quotient canonical (5.1). The dividend copy is left
 * holding the normalized remainder below zeros (NU4).
 */
static bool
big_div_long(const ctx_t *c, const num_t *a, const num_t *b, lm_q_t *result)
{
	alloc_roots_t roots = { 0 };
	mag_t x = mag_of(a, false), y = mag_of(b, false);
	const uint32_t i = x.n, j = y.n, m = i - j;
	const bool neg = x.neg != y.neg;
	lm_q_t quo = 0, rem = 0, div = 0;
	uint32_t vt, qd, top = 0, d1 = 0;
	lm_vaddr_t p;
	unsigned s;

	if (!read_digit(c, y.ref, j, &vt))
		return false;
	s = DIGIT_BITS - haulong(vt);
	/* The quotient: M-Q the dividend, M-R the divisor. */
	roots.reg[ROOT_M_Q] = &x.ref;
	roots.reg[ROOT_M_R] = &y.ref;
	if (!enter(c) || !cons(c, m + 2u, &roots, &p) ||
	    !write_word(c, p, big_header(neg, m + 1u)))
		return false;
	quo = ext_word(p);
	/* The dividend copy: the same, and M-A the quotient. */
	roots.reg[ROOT_M_A] = &quo;
	if (!cons(c, i + 2u, &roots, &p) ||
	    !write_word(c, p, big_header(x.neg, i + 1u)))
		return false;
	rem = ext_word(p);
	if (!shift_copy(c, &x, rem, i + 1u, s))
		return false;
	/* The divisor copy: the same, and M-D the dividend copy. */
	if (s > 0) {
		roots.reg[ROOT_M_D] = &rem;
		if (!cons(c, j + 1u, &roots, &p) ||
		    !write_word(c, p, big_header(y.neg, j)))
			return false;
		div = ext_word(p);
		if (!shift_copy(c, &y, div, j, s))
			return false;
	} else {
		div = y.ref;
	}
	for (uint32_t k = m + 1u; k-- > 0;) {
		if (!bidiv_step(c, rem, div, j, k, &qd) ||
		    !write_digit(c, quo, k + 1u, qd))
			return false;
		if (qd != 0 && top == 0)
			top = k + 1u;
		if (k == 0)
			d1 = qd;
	}
	if ((s > 0 && !uncons(c, lm_q_pointer(div), j + 1u)) ||
	    !uncons(c, lm_q_pointer(rem), i + 2u))
		return false;
	return cleanup(c, lm_q_pointer(quo), m + 1u, neg, top, d1, result);
}

/*
 * Integer division truncated toward zero (5.4): a fixnum by a bignum is
 * FIX 0 but for -2^24 by the positive one-digit 2^24; a bignum by a
 * fixnum or a one-digit bignum divides by that digit; a longer divisor
 * gives FIX 0 and a shorter one the long division.
 */
static bool
big_div(const ctx_t *c, const num_t *a, const num_t *b, lm_q_t *result)
{
	uint32_t d = 0;
	int32_t y;

	if (a->kind == NK_FIXNUM) {
		*result = fix_word(0);
		if (lm_q_fixnum_value(a->word) == -(int32_t)SETZ &&
		    !big_negative(b) && big_length(b) == 1) {
			if (!read_digit(c, b->ref, 1, &d))
				return false;
			if (d == SETZ)
				*result = fix_word(-1);
		}
		return enter(c);
	}
	if (b->kind == NK_FIXNUM) {
		y = lm_q_fixnum_value(b->word);
		if (y == 0)
			return enter(c) && trap(c, "16702 DIVIDE-BY-ZERO");
		return big_check(c, a) && big_div_digit(c, a,
		    (uint32_t)(y < 0 ? -(int64_t)y : y), y < 0, result);
	}
	if (big_length(b) > big_length(a)) {
		*result = fix_word(0);
		return enter(c);
	}
	if (big_length(b) > 1 && big_length(a) >= BIG_LENGTH)
		return stop(c, LM_STOP_UNIMPLEMENTED, TOO_LONG);
	if (big_length(b) > 1 && !within_work_limit(big_length(a) -
	    big_length(b) + 1u, big_length(b)))
		return stop(c, LM_STOP_UNIMPLEMENTED, WORK_LIMIT);
	if (!big_check(c, a) || !big_check(c, b))
		return false;
	if (big_length(b) > 1)
		return big_div_long(c, a, b, result);
	return read_digit(c, b->ref, 1, &d) &&
	    big_div_digit(c, a, d, big_negative(b), result);
}

/* ---- Float arithmetic (4.1-4.3) and FIX (7.3) ---- */

/* x shifted right n bits (0 to 31), its sign copied into the vacated
 * bits, without leaving the shift of a negative number to C. */
static int32_t
asr(int32_t x, unsigned n)
{
	return s32((uint32_t)((uint64_t)(int64_t)x >> n));
}

/* FADD (4.1); FSUB is FADD of the negated second operand (3.3). */
static fpair_t
fadd(fpair_t x, fpair_t y)
{
	int32_t m2;
	uint32_t q = 0;
	uint64_t sum;
	int64_t d;

	if (x.e < y.e) {
		const fpair_t t = x;

		x = y;
		y = t;
	}
	d = x.e - y.e;
	m2 = y.m;
	if (d >= 1 && d <= 31) {
		q = (uint32_t)y.m << (32 - d);
		m2 = asr(y.m, (unsigned)d);
	} else if (d == 32 && y.m == INT32_MIN) {
		m2 = -1;
	} else if (d >= 32) {
		return x;
	}
	/* The 33-bit sum shifted right one into m, its bit 0 into q. */
	sum = (uint64_t)((int64_t)x.m + m2);
	q = (q >> 1) | ((uint32_t)(sum & 1u) << 31);
	return fnorm(s32((uint32_t)(sum >> 1)), q, x.e);
}

/* FMPY (4.2): the 64-bit product, normalized by at most two places. */
static fpair_t
fmpy(fpair_t x, fpair_t y)
{
	uint64_t v = (uint64_t)((int64_t)x.m * y.m);
	int64_t e = x.e + y.e - EXCESS + 1;
	unsigned top;

	if ((v >> 32) == 0)
		return (fpair_t){ 0, 0 };
	top = (unsigned)(v >> 61);
	if (top == 0 || top == 7) {
		v <<= 2;
		e -= 2;
	} else if (top == 1 || top == 6) {
		v <<= 1;
		e -= 1;
	}
	return frnd(s32((uint32_t)(v >> 32)), (uint32_t)v, e);
}

/*
 * FDIV (4.3) steps 2-7 of x by y, y's mantissa not 0: false when step 5
 * would see m1 >= m2, which only unnormalized operands reach (11).
 */
static bool
fdiv(fpair_t x, fpair_t y, fpair_t *r)
{
	const bool neg = (x.m < 0) != (y.m < 0);
	uint64_t m1, m2, qt, rm;
	int64_t e;

	if (x.m == 0) {
		*r = x;
		return true;
	}
	if (x.m < 0)
		x = fneg(x);
	if (y.m < 0)
		y = fneg(y);
	e = x.e + EXCESS - y.e;
	m1 = (uint32_t)x.m;
	m2 = (uint32_t)y.m;
	if (m1 == m2) {
		*r = (fpair_t){ INT32_C(1) << 30, e + 1 };
	} else {
		if (m1 > m2) {
			m1 >>= 1;
			e++;
		}
		if (m1 >= m2)
			return false;
		qt = (m1 << 31) / m2;
		rm = (m1 << 31) % m2;
		/* Round against floor(m2 / 2), ties to even; renormalize a
		 * carry out as 3.2 step 3. */
		if ((rm > m2 / 2 || (rm == m2 / 2 && (qt & 1u) != 0)) &&
		    ++qt == UINT64_C(1) << 31) {
			qt = UINT64_C(1) << 30;
			e++;
		}
		*r = (fpair_t){ (int32_t)qt, e };
	}
	if (neg)
		*r = fneg(*r);
	return true;
}

/*
 * FIX of a float (7.3): the floor as a fixnum for an exponent k up to 24;
 * beyond, the magnitude truncated, consed as w + 1 words with w =
 * ceil(k / 31) and made canonical. All-zero digits give FIX 0 or -1 by
 * the float's sign, and the words are returned as 5.1 returns a fixnum's.
 */
static bool
float_fix(const ctx_t *c, fpair_t f, lm_q_t *result)
{
	const bool neg = f.m < 0;
	int64_t k = f.e - EXCESS, sh;
	uint32_t w, mag, lo, hi = 0, at = 1, d, d1 = 0, top = 0;
	lm_vaddr_t p;

	if (k <= 0) {
		*result = fix_word(neg ? -1 : 0);
		return true;
	}
	if (k <= 24) {
		*result = fix_word(asr(f.m, (unsigned)(31 - k)));
		return true;
	}
	/* FLONUM-ABS, k recomputed; the magnitude is |m| * 2^(k - 31), so
	 * bit 0 of |m| lands at bit sh = k - 31 of it: digit sh / 31 + 1 holds
	 * the low part (lo) and the next digit the rest (hi); for sh < 0 the
	 * low bits are shifted out of digit 1. The caller has entered. */
	if (neg)
		f = fneg(f);
	k = f.e - EXCESS;
	mag = (uint32_t)f.m;
	sh = k - DIGIT_BITS;
	w = (uint32_t)((k + DIGIT_BITS - 1) / DIGIT_BITS);
	lo = sh < 0 ? mag >> -sh : mag;
	if (sh > 0) {
		at = (uint32_t)(sh / DIGIT_BITS) + 1u;
		lo = (mag << (sh % DIGIT_BITS)) & DIGIT_MASK;
		hi = mag >> (DIGIT_BITS - sh % DIGIT_BITS);
	}
	if (!cons(c, w + 1u, NULL, &p) || !write_word(c, p, big_header(neg, w)))
		return false;
	for (uint32_t i = 1; i <= w; i++) {
		d = i == at ? lo : i == at + 1u ? hi : 0;
		if (!write_word(c, p + i, d))
			return false;
		if (d != 0)
			top = i;
		if (i == 1)
			d1 = d;
	}
	if (top == 0) {
		*result = fix_word(neg ? -1 : 0);
		return uncons(c, p, w + 1u);
	}
	return cleanup(c, p, w, neg, top, d1, result);
}

/* ---- The two-operand rows (6.1, 6.2) ---- */

static bool
float_binary(const ctx_t *c, binop_t op, const num_t *a, const num_t *b,
    lm_q_t *result)
{
	const fmt_t fmt = a->kind != NK_FLONUM && a->kind != NK_BIGNUM &&
	    b->kind != NK_FLONUM && b->kind != NK_BIGNUM ? FMT_SMALL :
	    FMT_FLONUM;
	fpair_t x, y, r;

	if (!unpack(c, a, &x) || !unpack(c, b, &y))
		return false;
	switch (op) {
	case OP_ADD:
		r = fadd(x, y);
		break;
	case OP_SUB:
		r = fadd(x, fneg(y));
		break;
	case OP_MUL:
		r = fmpy(x, y);
		break;
	case OP_DIV:
	case OP_RATIO:
		if (y.m == 0)
			return enter(c) && trap(c, "14670 DIVIDE-BY-ZERO");
		if (!fdiv(x, y, &r))
			return stop(c, LM_STOP_UNIMPLEMENTED, UNNORMALIZED);
		break;
	case OP_EQL:
		*result = truth(c->vm, x.e == y.e && x.m == y.m);
		return enter(c);
	case OP_GRP:
		*result = truth(c->vm, fgreater(x, y));
		return enter(c);
	case OP_LSP:
		*result = truth(c->vm, fgreater(y, x));
		return enter(c);
	case OP_MAX:
		return enter(c) && pack(c, fmt, fgreater(y, x) ? y : x, result);
	case OP_MIN:
		return enter(c) && pack(c, fmt, fgreater(x, y) ? y : x, result);
	default:
		return stop(c, LM_STOP_FAULT, NOT_AN_OPERATION);
	}
	return enter(c) && pack(c, fmt, r, result);
}

/* *MAX and *MIN choose an operand itself; a fixnum as a fresh DTP-FIX. */
static lm_q_t
chosen(const num_t *n)
{
	return n->kind == NK_BIGNUM ? n->ref :
	    fix_word(lm_q_fixnum_value(n->word));
}

static bool
integer_binary(const ctx_t *c, binop_t op, const num_t *a, const num_t *b,
    lm_q_t *result)
{
	bool equal;
	int order;

	switch (op) {
	case OP_ADD:
	case OP_SUB:
		return big_add(c, a, b, op == OP_SUB, result);
	case OP_MUL:
		return big_mul(c, a, b, result);
	case OP_DIV:
		return big_div(c, a, b, result);
	case OP_RATIO:
		return stop(c, LM_STOP_UNIMPLEMENTED, RATIO_BIGNUM);
	case OP_EQL:
		if (!big_equal(c, a, b, &equal))
			return false;
		*result = truth(c->vm, equal);
		return enter(c);
	case OP_GRP:
	case OP_LSP:
	case OP_MAX:
	case OP_MIN:
		if (!big_order(c, a, b, &order))
			return false;
		if (op == OP_GRP || op == OP_LSP)
			*result = truth(c->vm, op == OP_GRP ? order > 0 : order < 0);
		else
			*result = chosen((op == OP_MAX ? order < 0 : order > 0) ?
			    b : a);
		return enter(c);
	default:
		return stop(c, LM_STOP_FAULT, NOT_AN_OPERATION);
	}
}

bool
lm_t0_num_binary(lm_t *vm, const insn_t *in, binop_t op,
    const num_entry_t *e, const num_t *a, const num_t *b, lm_q_t *result)
{
	const ctx_t c = { .vm = vm, .in = in, .entry = e,
	    .ops = { a->word, b->word }, .nops = 2 };

	if (!is_number(a->kind) || !is_number(b->kind))
		return stop(&c, LM_STOP_FAULT, NOT_A_NUMBER);
	if (!nil_t_known(vm, in))
		return false;
	if (is_float(a->kind) || is_float(b->kind))
		return float_binary(&c, op, a, b, result);
	return integer_binary(&c, op, a, b, result);
}

/* ---- The one-operand rows (5.6, 6.3, 7.1-7.3) ---- */

/* 1.0 and -1.0, the operands 1+ and 1- add to a float (6.3). */
static const fpair_t PLUS_ONE = { INT32_C(1) << 30, EXCESS + 1 };
static const fpair_t MINUS_ONE = { INT32_MIN, EXCESS };

/*
 * A float operand, or a fixnum one of INTERNAL-FLOAT and SMALL-FLOAT
 * (7.1, 7.2): unpacked, the result packed in the operand's format unless
 * the row names one.
 */
static bool
float_unary(const ctx_t *c, unop_t op, const num_t *q, lm_q_t *result)
{
	const fmt_t fmt = q->kind == NK_SMALL_FLONUM ? FMT_SMALL : FMT_FLONUM;
	lm_q_t repacked;
	fpair_t f;

	if (!unpack(c, q, &f))
		return false;
	switch (op) {
	case OP_ZEROP:
		*result = truth(c->vm, f.m == 0);
		return enter(c);
	case OP_PLUSP:
		*result = truth(c->vm, f.m > 0);
		return enter(c);
	case OP_MINUSP:
		*result = truth(c->vm, f.m < 0);
		return enter(c);
	case OP_ABS:
		return enter(c) && pack(c, fmt, f.m >= 0 ? f : fneg(f), result);
	case OP_MINUS:
		return enter(c) && pack(c, fmt, fneg(f), result);
	case OP_1PLUS:
		return enter(c) && pack(c, fmt, fadd(f, PLUS_ONE), result);
	case OP_1MINUS:
		return enter(c) && pack(c, fmt, fadd(f, MINUS_ONE), result);
	case OP_FIX:
		return enter(c) && float_fix(c, f, result);
	case OP_FLOAT:
		return enter(c) && flopack(c, f, result);
	case OP_SMALL_FLOAT:
		return enter(c) && sflpack_t(c, f, result);
	case OP_ODDP:
	case OP_EVENP:
	case OP_HAULONG:
		/* XHAULFLO: repacked as a flonum and pushed, then the trap. */
		return enter(c) && flopack(c, f, &repacked) &&
		    lm_t0_push(c->vm, c->in,
		    lm_q_with_cdr_code(repacked, LM_CDR_NEXT)) &&
		    trap(c, "13714 ARGTYP INTEGER PP T");
	}
	return stop(c, LM_STOP_FAULT, NOT_AN_OPERATION);
}

static bool
big_unary(const ctx_t *c, unop_t op, const num_t *q, lm_q_t *result)
{
	const num_t one = { .word = fix_word(op == OP_1PLUS ? 1 : -1),
	    .kind = NK_FIXNUM };
	uint32_t d = 0;
	fpair_t f;

	switch (op) {
	case OP_1PLUS:
	case OP_1MINUS:
		return big_add(c, q, &one, false, result);
	case OP_ZEROP:
		*result = truth(c->vm, false);
		return enter(c);
	case OP_PLUSP:
	case OP_MINUSP:
		*result = truth(c->vm, big_negative(q) == (op == OP_MINUSP));
		return enter(c);
	case OP_ABS:
		if (!big_negative(q)) {
			*result = q->ref;
			return enter(c);
		}
		return big_copy(c, q, false, result);
	case OP_MINUS:
		if (!big_negative(q) && big_length(q) == 1) {
			if (!read_digit(c, q->ref, 1, &d))
				return false;
			if (d == SETZ) {
				*result = fix_word(-(int64_t)SETZ);
				return enter(c);
			}
		}
		return big_copy(c, q, !big_negative(q), result);
	case OP_ODDP:
	case OP_EVENP:
		/* Bit 0 of digit 1, once the shape is one 11 accepts. */
		if (!big_check(c, q) || !read_digit(c, q->ref, 1, &d))
			return false;
		*result = truth(c->vm, (d & 1u) == (op == OP_ODDP));
		return enter(c);
	case OP_HAULONG:
		/* 31 bits a digit below the top digit's significant bits. */
		if (big_length(q) == 0)
			return stop(c, LM_STOP_UNIMPLEMENTED, UNSUPPORTED);
		if (!read_digit(c, q->ref, big_length(q), &d))
			return false;
		if (d == 0 || (d & DIGIT_BIT31) != 0)
			return stop(c, LM_STOP_UNIMPLEMENTED, UNSUPPORTED);
		*result = fix_word((int64_t)DIGIT_BITS * (big_length(q) - 1u) +
		    haulong(d));
		return enter(c);
	case OP_FIX:
		*result = q->ref;
		return enter(c);
	case OP_FLOAT:
		return unpack(c, q, &f) && enter(c) && flopack(c, f, result);
	case OP_SMALL_FLOAT:
		return unpack(c, q, &f) && enter(c) && sflpack_t(c, f, result);
	}
	return stop(c, LM_STOP_FAULT, NOT_AN_OPERATION);
}

bool
lm_t0_num_unary(lm_t *vm, const insn_t *in, unop_t op, const num_entry_t *e,
    const num_t *q, lm_q_t *result)
{
	const ctx_t c = { .vm = vm, .in = in, .entry = e,
	    .ops = { q->word }, .nops = 1 };
	const bool floats = op == OP_FLOAT || op == OP_SMALL_FLOAT;

	if (!is_number(q->kind) || (q->kind == NK_FIXNUM && !floats))
		return stop(&c, LM_STOP_FAULT, NOT_A_NUMBER);
	if (!nil_t_known(vm, in))
		return false;
	if (q->kind == NK_BIGNUM)
		return big_unary(&c, op, q, result);
	return float_unary(&c, op, q, result);
}

/* ---- Fixnum overflow (5.7) ---- */

/* The bignum of the value r, outside the fixnum range: one or two digits. */
static bool
overflow_bignum(const ctx_t *c, int64_t r, lm_q_t *result)
{
	const uint64_t mag = r < 0 ? (uint64_t)-r : (uint64_t)r;
	const uint32_t digits = mag >> DIGIT_BITS ? 2 : 1;
	lm_vaddr_t p;

	if (!cons(c, digits + 1u, NULL, &p) ||
	    !write_word(c, p, big_header(r < 0, digits)) ||
	    !write_word(c, p + 1u, (uint32_t)mag & DIGIT_MASK) ||
	    (digits == 2 && !write_word(c, p + 2u,
	    (uint32_t)(mag >> DIGIT_BITS))))
		return false;
	*result = ext_word(p);
	return true;
}

bool
lm_t0_num_overflow(lm_t *vm, const insn_t *in, const num_entry_t *e,
    int64_t r, lm_q_t *result)
{
	const ctx_t c = { .vm = vm, .in = in, .entry = e };

	return nil_t_known(vm, in) && enter(&c) &&
	    overflow_bignum(&c, r, result);
}

/* ---- %DIV and MAKE-RATIONAL (7.6) ---- */

/* FIXPACK-P's value: a fixnum, or the bignum of 5.7 outside the range. */
static bool
fixpack(const ctx_t *c, int64_t v, lm_q_t *w)
{
	if (lm_fixnum_in_range(v)) {
		*w = fix_word(v);
		return true;
	}
	return overflow_bignum(c, v, w);
}

/* The greatest common divisor of a and b, b not 0 (Euclid). */
static int64_t
gcd(int64_t a, int64_t b)
{
	while (b != 0) {
		const int64_t r = a % b;

		a = b;
		b = r;
	}
	return a;
}

bool
lm_t0_num_ratio(lm_t *vm, const insn_t *in, const num_entry_t *e, lm_q_t a,
    lm_q_t b, lm_q_t *result)
{
	const ctx_t c = { .vm = vm, .in = in, .entry = e, .ops = { a, b },
	    .nops = 2 };
	int64_t x = lm_q_fixnum_value(a), y = lm_q_fixnum_value(b), r, g;
	lm_q_t num, den;

	if (!nil_t_known(vm, in) || !enter(&c))
		return false;
	if (x == 0 || y == 1) {
		*result = fix_word(x);
		return true;
	}
	if (y < 0) {
		x = -x;
		y = -y;
	}
	if (y == 0)
		return trap(&c, "12732 DIVIDE-BY-ZERO");
	if ((r = x % y) == 0)
		return fixpack(&c, x / y, result);
	/* In lowest terms; the denominator packed first, then the numerator,
	 * pushed numerator below denominator for MAKE-RATIONAL. den is held
	 * across num's FIXPACK only as a fixnum: both parts overflow only for
	 * x = y = 2^24, which the remainder 0 above has taken. */
	g = gcd(y, r < 0 ? -r : r);
	if (!fixpack(&c, y / g, &den) || !fixpack(&c, x / g, &num) ||
	    !lm_t0_push(vm, in, lm_q_with_cdr_code(num, LM_CDR_NEXT)) ||
	    !lm_t0_push(vm, in, lm_q_with_cdr_code(den, LM_CDR_NEXT)) ||
	    !lm_t0_num_make_rational(vm, in, e->slot, result))
		return false;
	vm->state.sp = e->slot - 1u;
	return true;
}

bool
lm_t0_num_make_rational(lm_t *vm, const insn_t *in, lm_vaddr_t slot,
    lm_q_t *result)
{
	static const char what[] = "a rational's part could not be stored";
	const ctx_t c = { .vm = vm, .in = in };
	lm_q_t num, den;
	lm_vaddr_t p;

	/* The parts are read before the cons, so that a bad stack address
	 * stops first, and again after it, since a purge rewrites them. */
	if (!lm_t0_pdl_read(vm, in, slot, 0, &num) ||
	    !lm_t0_pdl_read(vm, in, slot, 1, &den) ||
	    !cons(&c, 3, NULL, &p) ||
	    !lm_t0_pdl_read(vm, in, slot, 0, &num) ||
	    !lm_t0_pdl_read(vm, in, slot, 1, &den) ||
	    !lm_t0_write_tested(vm, in, p + 1u, num, what) ||
	    !lm_t0_write_tested(vm, in, p + 2u, den, what) ||
	    !write_word(&c, p, lm_q_make(LM_CDR_NORMAL, LM_DTP_HEADER,
	    (uint32_t)LM_HEADER_TYPE_RATIONAL << LM_HEADER_TYPE_FIELD_POS)))
		return false;
	*result = ext_word(p);
	return true;
}

/* ---- FLOAT-EXPONENT, FLOAT-FRACTION, SCALE-FLOAT (7.4) ---- */

bool
lm_t0_num_float_part(lm_t *vm, const insn_t *in, fltop_t op,
    const num_entry_t *e, const num_t *x, lm_q_t n, lm_q_t *result)
{
	const ctx_t c = { .vm = vm, .in = in, .entry = e,
	    .ops = { x->word, n }, .nops = op == FLT_SCALE ? 2 : 1 };
	num_t y = *x;
	fpair_t f;

	/* GET-FLONUM decides an extended number by its header type alone. */
	if (lm_q_data_type(x->word) == LM_DTP_EXTENDED_NUMBER) {
		switch ((x->header & LM_HEADER_TYPE_FIELD_MASK) >>
		    LM_HEADER_TYPE_FIELD_POS) {
		case LM_HEADER_TYPE_FLONUM:
			y.kind = NK_FLONUM;
			break;
		case LM_HEADER_TYPE_BIGNUM:
			y.kind = NK_BIGNUM;
			break;
		default:
			return stop(&c, LM_STOP_HALT, GET_FLONUM_HALT);
		}
	}
	if (!nil_t_known(vm, in) || !unpack(&c, &y, &f))
		return false;
	switch (op) {
	case FLT_EXPONENT:
		*result = fix_word(f.e - EXCESS);
		return enter(&c);
	case FLT_FRACTION:
		return enter(&c) &&
		    flopack(&c, (fpair_t){ f.m, EXCESS }, result);
	case FLT_SCALE:
		f.e += lm_q_fixnum_value(n);
		return enter(&c) && pack(&c, y.kind == NK_SMALL_FLONUM ?
		    FMT_SMALL : FMT_FLONUM, f, result);
	}
	return stop(&c, LM_STOP_FAULT, NOT_AN_OPERATION);
}
