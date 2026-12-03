/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The number paths of the generic arithmetic (docs/numbers-contract.md;
 * section numbers below are that contract's): the bignum, flonum and
 * small-flonum representations (2), the internal float form with its
 * normalization, negation and packing (3), the float comparisons (4.4),
 * bignum addition, subtraction, comparison and the one-operand rows (5.1,
 * 5.2, 5.5, 5.6), the fixnum overflow (5.7) and the dispatch (6).
 * Bignum products and quotients (5.3, 5.4) and float arithmetic (4.1-4.3,
 * and 1+ and 1- of a float) stop UNIMPLEMENTED naming S3.11.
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

static const char NUMBER_PATH[] =
    "a bignum or flonum operand: the microcode's number path (S3.11)";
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

/* ---- The two-operand rows (6.1, 6.2) ---- */

static bool
float_binary(const ctx_t *c, binop_t op, const num_t *a, const num_t *b,
    lm_q_t *result)
{
	const fmt_t fmt = a->kind != NK_FLONUM && a->kind != NK_BIGNUM &&
	    b->kind != NK_FLONUM && b->kind != NK_BIGNUM ? FMT_SMALL :
	    FMT_FLONUM;
	fpair_t x, y;

	switch (op) {
	case OP_EQL:
	case OP_GRP:
	case OP_LSP:
	case OP_MAX:
	case OP_MIN:
		break;
	default:
		return stop(c, LM_STOP_UNIMPLEMENTED, NUMBER_PATH);
	}
	if (!unpack(c, a, &x) || !unpack(c, b, &y))
		return false;
	switch (op) {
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
		return stop(c, LM_STOP_UNIMPLEMENTED, NUMBER_PATH);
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

/* ---- The one-operand rows (5.6, 6.3) ---- */

static bool
float_unary(const ctx_t *c, unop_t op, const num_t *q, lm_q_t *result)
{
	const fmt_t fmt = q->kind == NK_SMALL_FLONUM ? FMT_SMALL : FMT_FLONUM;
	fpair_t f;

	if (op == OP_1PLUS || op == OP_1MINUS)
		return stop(c, LM_STOP_UNIMPLEMENTED, NUMBER_PATH);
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
	default:
		return stop(c, LM_STOP_FAULT, NOT_AN_OPERATION);
	}
}

static bool
big_unary(const ctx_t *c, unop_t op, const num_t *q, lm_q_t *result)
{
	const num_t one = { .word = fix_word(op == OP_1PLUS ? 1 : -1),
	    .kind = NK_FIXNUM };
	uint32_t d = 0;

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
	}
	return stop(c, LM_STOP_FAULT, NOT_AN_OPERATION);
}

bool
lm_t0_num_unary(lm_t *vm, const insn_t *in, unop_t op, const num_entry_t *e,
    const num_t *q, lm_q_t *result)
{
	const ctx_t c = { .vm = vm, .in = in, .entry = e,
	    .ops = { q->word }, .nops = 1 };

	if (!is_number(q->kind) || q->kind == NK_FIXNUM)
		return stop(&c, LM_STOP_FAULT, NOT_A_NUMBER);
	if (!nil_t_known(vm, in))
		return false;
	if (is_float(q->kind))
		return float_unary(&c, op, q, result);
	return big_unary(&c, op, q, result);
}

/* ---- Fixnum overflow (5.7) ---- */

bool
lm_t0_num_overflow(lm_t *vm, const insn_t *in, const num_entry_t *e,
    int64_t r, lm_q_t *result)
{
	const ctx_t c = { .vm = vm, .in = in, .entry = e };
	const uint64_t mag = r < 0 ? (uint64_t)-r : (uint64_t)r;
	const uint32_t digits = mag >> DIGIT_BITS ? 2 : 1;
	lm_vaddr_t p;

	if (!nil_t_known(vm, in) || !enter(&c) ||
	    !cons(&c, digits + 1u, NULL, &p) ||
	    !write_word(&c, p, big_header(r < 0, digits)) ||
	    !write_word(&c, p + 1u, (uint32_t)mag & DIGIT_MASK) ||
	    (digits == 2 && !write_word(&c, p + 2u,
	    (uint32_t)(mag >> DIGIT_BITS))))
		return false;
	*result = ext_word(p);
	return true;
}
