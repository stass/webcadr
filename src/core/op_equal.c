/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The structural comparisons of docs/instruction-contract.md section 17:
 * EQUAL, EQUALP and PUSH-CDR-IF-CAR-EQUAL, which run one routine (17.4),
 * and the two primitives that routine uses, %STRING-EQUAL (17.6) and
 * INTERNAL-CHAR-EQUAL (17.5). Section numbers below are the contract's.
 *
 * The routine. The CADR recurses on its micro-stack; here the recursion
 * is a loop over the level n, the pending pairs on the guest's regular
 * PDL as on the CADR, two words a level (C7), and nothing of it in host
 * state but the counts of cdr steps that bound each level's walk (17.4,
 * Bounds). A car comparison nests while d0 + n < 10, d0 being the entry
 * depth (17.3), so the level never passes 10.
 *
 * What needs S3.5 and S3.7 stops LM_STOP_UNIMPLEMENTED: the guest call of
 * 17.7 (the depth-10 call through SVC-EQUAL or SVC-EQUALP, and arrays
 * through SVC-EQUALP-ARRAY), so no token list is ever resumed (17.8); and
 * a trap inside the routine or inside PUSH-CDR-IF-CAR-EQUAL, whose
 * continuation is a saved micro-stack block (17.10). Such a trap leaves
 * the state its step defines and keeps its name in the report, whose text
 * names the block's innermost token. The traps of the misc rows
 * %STRING-EQUAL and INTERNAL-CHAR-EQUAL, which save no block, are guest
 * traps as in sections 12 and 16.
 *
 * Stops and halts (17.11) of EQUAL, EQUALP and PUSH-CDR-IF-CAR-EQUAL
 * leave the state as the steps have left it; those of %STRING-EQUAL and
 * INTERNAL-CHAR-EQUAL restore sp and t to the instruction's start, the
 * only state they change before their delivery (13.9).
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * The micro-stack depth at which a car comparison calls the guest instead
 * of nesting (17.3, 17.13 EQ1): levels run from 0 to 10 - d0.
 */
#define GUEST_CALL_DEPTH 10u
#define LEVELS (GUEST_CALL_DEPTH + 1u)

/* Bits 0-24 of a word: the CADR's 25-bit count (17.6 step 7). */
#define COUNT_MASK LM_Q_POINTER_MASK

/* The data types 17.2 names. */
#define NUMBER_TYPES ((1u << LM_DTP_FIX) | (1u << LM_DTP_EXTENDED_NUMBER) | \
	(1u << LM_DTP_SMALL_FLONUM))
#define NUMBER_HALT_TYPES ((1u << LM_DTP_TRAP) | \
	(1u << LM_DTP_GC_FORWARD) | (1u << LM_DTP_EXTERNAL_VALUE_CELL_POINTER) | \
	(1u << LM_DTP_ONE_Q_FORWARD) | (1u << LM_DTP_HEADER_FORWARD) | \
	(1u << LM_DTP_BODY_FORWARD) | (1u << LM_DTP_SELF_REF_POINTER) | \
	(7u << 29))

/* The routine's mode (17.1): the CADR's M-C, T for EQUAL. */
typedef enum { MODE_EQUAL, MODE_EQUALP } equal_mode_t;

/*
 * A comparison in progress (17.3): its mode, its entry depth d0, its
 * level n, the cdr steps each level has taken, and the second argument
 * for the report of an unbounded walk.
 */
typedef struct routine {
	equal_mode_t mode;
	unsigned     d0;
	unsigned     n;
	uint32_t     steps[LEVELS];
	lm_q_t       x0;
} routine_t;

/* The arguments of the string comparison of 17.6, steps 7 and 8. */
typedef struct strings {
	string_operand_t s1, s2;
	uint32_t         q1, q2; /* the start indices, as popped (step 4) */
	lm_q_t           count;  /* M-J: NIL, or the count's typed pointer */
	bool             case_matters; /* else the case variable decides */
} string_args_t;

/* The reports of a guest call, by the support-vector entry it uses (17.2). */
static const char CALL_SVC_EQUAL[] =
    "a car comparison at micro-stack depth 10 calls SVC-EQUAL (instruction contract 17.7), which needs S3.5 and S3.7";
static const char CALL_SVC_EQUALP[] =
    "a car comparison at micro-stack depth 10 calls SVC-EQUALP (instruction contract 17.7), which needs S3.5 and S3.7";
static const char CALL_SVC_EQUALP_ARRAY[] =
    "an array comparison calls SVC-EQUALP-ARRAY (instruction contract 17.7), which needs S3.5 and S3.7";

/* The continuations of the traps inside the routine (17.10). */
static const char TOKEN_CAR_X[] =
    "a trap in EQUAL's CAR step on x saves the token list 6461 for its continuation (instruction contract 17.10), which needs S3.5 and S3.7";
static const char TOKEN_CAR_Y[] =
    "a trap in EQUAL's CAR step on y saves the token list 6464 for its continuation (instruction contract 17.10), which needs S3.5 and S3.7";
static const char TOKEN_CDR_P[] =
    "a trap in EQUAL's CDR step on the pair's y saves the token list 6471 for its continuation (instruction contract 17.10), which needs S3.5 and S3.7";
static const char TOKEN_CDR_Q[] =
    "a trap in EQUAL's CDR step on the pair's x saves the token list 6474 for its continuation (instruction contract 17.10), which needs S3.5 and S3.7";
static const char TOKEN_STRING[] =
    "a trap in the displaced setup of EQUAL's string comparison (C6) has no continuation in instruction contract 17.10; it would save a micro-stack block, which needs S3.5 and S3.7";
static const char TOKEN_CARCDR[] =
    "a trap in PUSH-CDR-IF-CAR-EQUAL's CAR-and-CDR step saves the token list 635 for its continuation (instruction contract 17.10), which needs S3.5 and S3.7";

/* Whether a and b are the same object: their typed pointers (12.2). */
static bool
same_object(lm_q_t a, lm_q_t b)
{
	return typed_pointer(a) == typed_pointer(b);
}

static bool
type_in(lm_q_t q, uint32_t types)
{
	return (types >> lm_q_data_type(q)) & 1u;
}

/* TRAP-UNLESS-FIXNUM (13.3): a fixnum or a character passes. */
static bool
fixnum_word(lm_q_t q)
{
	return lm_q_data_type(q) == LM_DTP_FIX ||
	    lm_q_data_type(q) == LM_DTP_CHARACTER;
}

static bool
letter(unsigned c)
{
	return (c >= 0101u && c <= 0132u) || (c >= 0141u && c <= 0172u);
}

/*
 * The character comparison of 17.2 and 17.5 step 4 on bits 0-7: the same
 * code, or c1 a letter and c2 the same letter in the other case.
 */
static bool
chars_match(lm_q_t ch1, lm_q_t ch2)
{
	unsigned c1 = LM_FIELD_GET(ch1, CH_CHAR), c2 = LM_FIELD_GET(ch2, CH_CHAR);

	return c1 == c2 || ((c1 ^ c2) == 040u && letter(c1));
}

/* A 32-bit word as the CADR's ALU compares it: signed (17.6). */
static int32_t
signed_word(uint32_t w)
{
	return (int32_t)w;
}

/*
 * A step inside the routine stopped. A guest trap there has a saved
 * micro-stack block for its continuation (17.10), which needs S3.5 and
 * S3.7: the trap's state and name are kept and the report's text is
 * replaced by `what`, which names the block. Any other stop passes
 * through. Returns false.
 */
static bool
report_token_block_trap(lm_t *vm, const char *what)
{
	if (vm->state.stop.trap != NULL)
		vm->state.stop.what = what;
	return false;
}

/*
 * 13.9: a stop of a misc-only row (not a guest trap) leaves sp and t as
 * at the instruction's start.
 */
static bool
rewind_unless_trap(lm_t *vm, lm_vaddr_t sp, lm_q_t t)
{
	if (vm->state.stop.trap == NULL) {
		vm->state.sp = sp;
		vm->state.t = t;
	}
	return false;
}

/* Whether case matters to a comparison the case variable decides (17.2). */
static bool
case_variable(lm_t *vm, const insn_t *in, bool *matters)
{
	lm_q_t v;
	lm_mem_status_t status =
	    lm_mem_read(LM_AVAR_ALPHABETIC_CASE_AFFECTS_STRING_COMPARISON, &v);

	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the read of ALPHABETIC-CASE-AFFECTS-STRING-COMPARISON stopped");
	*matters = !is_nil(vm, v);
	return true;
}

/*
 * 17.6 steps 7 and 8: the lengths c1 and c2 left from the starts, the
 * count k, and the k pairs of characters, string1's read first.
 */
static bool
compare_substrings(lm_t *vm, const insn_t *in, const string_args_t *s,
    bool *equal)
{
	int32_t c1 = signed_word(s->s1.length - s->q1);
	int32_t c2 = signed_word(s->s2.length - s->q2);
	bool case_matters = s->case_matters;
	uint32_t k;
	lm_q_t m1, m2;

	*equal = false;
	if (is_nil(vm, s->count)) {
		if (c1 != c2)
			return true;
		k = (uint32_t)c2 & COUNT_MASK;
	} else {
		if (!fixnum_word(s->count))
			return lm_t0_trap(vm, in, "17503 ARGTYP FIXNUM M-J 4",
			    s->count);
		if (signed_word(s->count) > c2 || signed_word(s->count) > c1)
			return true;
		k = s->count & COUNT_MASK;
	}
	if (k > 0 && !case_matters && !case_variable(vm, in, &case_matters))
		return false;
	for (uint32_t i = 0; i < k; i++) {
		if (!lm_t0_string_element(vm, in, &s->s1, s->s1.start + i, &m1) ||
		    !lm_t0_string_element(vm, in, &s->s2, s->s2.start + i, &m2))
			return false;
		if (lm_q_pointer(m1) == lm_q_pointer(m2))
			continue;
		if (case_matters || !chars_match(m1, m2))
			return true;
	}
	*equal = true;
	return true;
}

/*
 * The header reads of C5 and C6 (XEQUAL-READ-HEADERS): x's, then y's,
 * whatever their data types; a TRANS-TRAP has no restart.
 */
static bool
read_headers(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t y, lm_q_t *hx,
    lm_q_t *hy)
{
	static const char what[] =
	    "a TRANS-TRAP in EQUAL's header read has no restart (instruction contract 17.4)";

	return lm_t0_read_no_restart(vm, in, lm_q_pointer(x),
	    LM_KIND_TRANSPORT_HEADER, what, hx) &&
	    lm_t0_read_no_restart(vm, in, lm_q_pointer(y),
	    LM_KIND_TRANSPORT_HEADER, what, hy);
}

/* C5: two extended numbers. */
static bool
extended_numbers(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t y, lm_q_t *r)
{
	lm_q_t hx, hy;

	if (!read_headers(vm, in, x, y, &hx, &hy))
		return false;
	if (LM_FIELD_GET(hx, HEADER_TYPE_FIELD) != LM_FIELD_GET(hy, HEADER_TYPE_FIELD)) {
		*r = nil(vm);
		return true;
	}
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "EQUAL of two extended numbers of one type is the generic = of S3.11 (instruction contract 17.4 C5)",
	    NULL, x);
}

static bool
string_type(unsigned type)
{
	return type == LM_ART_STRING || type == LM_ART_FAT_STRING;
}

/*
 * C6 step 2: string1 x and string2 y from index 0, count NIL. 17.6 takes
 * string2 first; case matters in mode EQUAL, the variable decides in
 * EQUALP. The arguments are not pushed and the variable is not written:
 * nothing observes them (17.6 notes).
 */
static bool
c6_strings(lm_t *vm, const insn_t *in, const routine_t *rt, lm_q_t x, lm_q_t y,
    lm_q_t *r)
{
	string_args_t s = {.count = nil(vm), .case_matters = rt->mode == MODE_EQUAL};
	bool equal;

	if (!lm_t0_string_operand(vm, in, y, 0,
	    "17466 ARRAY-NUMBER-DIMENSIONS M-D 1 M-A", &s.s2) ||
	    !lm_t0_string_operand(vm, in, x, 0,
	    "17477 ARRAY-NUMBER-DIMENSIONS M-D 1 M-A", &s.s1) ||
	    !compare_substrings(vm, in, &s, &equal))
		return report_token_block_trap(vm, TOKEN_STRING);
	*r = truth(vm, equal);
	return true;
}

/* C6: two arrays. */
static bool
arrays(lm_t *vm, const insn_t *in, const routine_t *rt, lm_q_t x, lm_q_t y,
    lm_q_t *r)
{
	lm_q_t hx, hy;
	unsigned rx, ry, tx, ty;

	if (!read_headers(vm, in, x, y, &hx, &hy))
		return false;
	rx = LM_FIELD_GET(hx, ARRAY_NUMBER_DIMENSIONS);
	ry = LM_FIELD_GET(hy, ARRAY_NUMBER_DIMENSIONS);
	tx = LM_FIELD_GET(hx, ARRAY_TYPE_FIELD);
	ty = LM_FIELD_GET(hy, ARRAY_TYPE_FIELD);
	if (rx != ry) {
		*r = nil(vm);
		return true;
	}
	if (rx == 1 && string_type(tx) && string_type(ty))
		return c6_strings(vm, in, rt, x, y, r);
	if ((rx == 1 && tx == LM_ART_1B && ty == LM_ART_1B) ||
	    rt->mode == MODE_EQUALP)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    CALL_SVC_EQUALP_ARRAY, NULL, x);
	*r = nil(vm);
	return true;
}

/*
 * C2 step 1 in mode EQUALP: the number-halt types halt, two numbers
 * other than two fixnums need S3.11. Sets *decided, with *r, when the
 * step ends the comparison.
 */
static bool
equalp_numbers(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t y, bool *decided,
    lm_q_t *r)
{
	*decided = false;
	if (type_in(x, NUMBER_HALT_TYPES) ||
	    (type_in(x, NUMBER_TYPES) && type_in(y, NUMBER_HALT_TYPES)))
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "EQUALP of a number-halt data type: the microcode halts (ILLOP; instruction contract 17.4 C2)",
		    NULL, type_in(x, NUMBER_HALT_TYPES) ? x : y);
	if (!type_in(x, NUMBER_TYPES) || !type_in(y, NUMBER_TYPES))
		return true;
	if (lm_q_data_type(x) != LM_DTP_FIX || lm_q_data_type(y) != LM_DTP_FIX)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "EQUALP of numbers other than two fixnums is the generic = of S3.11 (instruction contract 17.4 C2)",
		    NULL, x);
	*decided = true;
	*r = nil(vm);
	return true;
}

/*
 * C7's start: the pair pushed, x then y, and the CAR steps on x and then
 * y; *x and *y become the cars to compare, b (of y) and a (of x).
 */
static bool
push_pair(lm_t *vm, const insn_t *in, lm_q_t *x, lm_q_t *y)
{
	lm_q_t a;

	if (!lm_t0_push(vm, in, *x) || !lm_t0_push(vm, in, *y))
		return false;
	vm->state.t = *x;
	if (!lm_t0_car_step(vm, in))
		return report_token_block_trap(vm, TOKEN_CAR_X);
	a = vm->state.t;
	vm->state.t = *y;
	if (!lm_t0_car_step(vm, in))
		return report_token_block_trap(vm, TOKEN_CAR_Y);
	*x = vm->state.t;
	*y = a;
	return true;
}

/*
 * C1 to C7 on *x and *y at the routine's level. Either the comparison
 * ends (*nests false) with the result *r, or C7 has pushed the pair and
 * *x and *y are the cars to compare at the next level (*nests true).
 */
static bool
compare(lm_t *vm, const insn_t *in, const routine_t *rt, lm_q_t *x, lm_q_t *y,
    bool *nests, lm_q_t *r)
{
	unsigned type = lm_q_data_type(*x);
	bool decided;

	*nests = false;
	if (same_object(*x, *y)) {                                 /* C1 */
		*r = truth(vm, true);
		return true;
	}
	if (rt->mode == MODE_EQUALP) {                             /* C2 */
		if (!equalp_numbers(vm, in, *x, *y, &decided, r))
			return false;
		if (decided)
			return true;
		if (type != lm_q_data_type(*y)) {
			*r = nil(vm);
			return true;
		}
		if (type == LM_DTP_CHARACTER) {
			*r = truth(vm, chars_match(*y, *x));
			return true;
		}
	} else {                                                   /* C3 */
		if (type != lm_q_data_type(*y)) {
			*r = nil(vm);
			return true;
		}
		if (type == LM_DTP_EXTENDED_NUMBER)
			return extended_numbers(vm, in, *x, *y, r);
	}
	if (type == LM_DTP_ARRAY_POINTER)                          /* C4 */
		return arrays(vm, in, rt, *x, *y, r);
	switch (atom_class(*x)) {
	case ATOM_NO:                                              /* C7 */
		*nests = true;
		return push_pair(vm, in, x, y);
	case ATOM_YES:
		*r = nil(vm);
		return true;
	case ATOM_HALTS:
	default:
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "EQUAL of an atom-halt data type: the microcode halts (ILLOP; instruction contract 17.4 C4)",
		    NULL, *x);
	}
}

/*
 * C8 at the routine's level with equal cars: pop p, the pair's y, and
 * take its cdr e; pop q, the pair's x, and take its cdr f; the level goes
 * on with x := f and y := e. The level's walk is bounded (17.4, Bounds).
 */
static bool
cdrs(lm_t *vm, const insn_t *in, routine_t *rt, lm_q_t *x, lm_q_t *y)
{
	lm_q_t p, q, e;

	if (rt->steps[rt->n] == LIST_MAX_LINKS)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "EQUAL's walk of one level did not end within 2^24 cdr steps (instruction contract 17.4); the address is the second argument",
		    NULL, rt->x0);
	rt->steps[rt->n]++;
	if (!lm_t0_pop(vm, in, &p))
		return false;
	vm->state.t = typed_pointer(p);
	if (!lm_t0_cdr_step(vm, in))
		return report_token_block_trap(vm, TOKEN_CDR_P);
	e = vm->state.t;
	if (!lm_t0_pop(vm, in, &q))
		return false;
	vm->state.t = typed_pointer(q);
	if (!lm_t0_cdr_step(vm, in))
		return report_token_block_trap(vm, TOKEN_CDR_Q);
	*x = vm->state.t;
	*y = e;
	return true;
}

/*
 * The routine (17.4): pops x, the word at sp, then y, and compares them
 * in `mode` with entry depth d0 (17.3), the result into *result.
 */
static bool
routine(lm_t *vm, const insn_t *in, equal_mode_t mode, unsigned d0,
    lm_q_t *result)
{
	routine_t rt = {.mode = mode, .d0 = d0};
	lm_q_t x, y, r;
	bool nests;

	if (!lm_t0_pop(vm, in, &x) || !lm_t0_pop(vm, in, &y))
		return false;
	x = typed_pointer(x);
	y = typed_pointer(y);
	rt.x0 = x;
	for (;;) {
		if (!compare(vm, in, &rt, &x, &y, &nests, &r))
			return false;
		if (nests) {
			if (rt.d0 + rt.n >= GUEST_CALL_DEPTH)
				return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
				    rt.mode == MODE_EQUAL ? CALL_SVC_EQUAL :
				    CALL_SVC_EQUALP,
				    NULL, x);
			rt.steps[++rt.n] = 0;
			continue;
		}
		/* C9 and C8: hand r down to the pending level, if any. */
		for (;;) {
			if (rt.n == 0) {
				*result = r;
				return true;
			}
			rt.n--;
			if (!is_nil(vm, r))
				break;
			vm->state.sp -= 2; /* the pair is dropped */
		}
		if (!cdrs(vm, in, &rt, &x, &y))
			return false;
	}
}

/* EQUAL and EQUALP (17.1): d0 is 0 for D-IGNORE, else 1 (17.3). */
static bool
misc_equal(lm_t *vm, const insn_t *in, equal_mode_t mode)
{
	lm_q_t r;

	if (!nil_t_known(vm, in) ||
	    !routine(vm, in, mode, in->op.dest == DEST_IGNORE ? 0u : 1u, &r))
		return false;
	vm->state.t = r;
	return lm_t0_deliver(vm, in);
}

/* EQUAL, MISC 221 (17.1, 17.4). */
bool
lm_t0_op_equal(lm_t *vm, const insn_t *in)
{
	return misc_equal(vm, in, MODE_EQUAL);
}

/* EQUALP, MISC 466 (17.1, 17.4). */
bool
lm_t0_op_equalp(lm_t *vm, const insn_t *in)
{
	return misc_equal(vm, in, MODE_EQUALP);
}

/*
 * PUSH-CDR-IF-CAR-EQUAL, ND4 (17.9): for a list at sp, push its cdr and
 * leave EQUAL of the operand and its car in t, popping the cdr again when
 * that is NIL; for anything else pop it and leave NIL.
 */
bool
lm_t0_op_push_cdr_if_car_equal(lm_t *vm, const insn_t *in)
{
	lm_q_t operand, list, car, cdr, r;

	if (!nil_t_known(vm, in) || !lm_t0_fetch_operand(vm, in))
		return false;
	operand = vm->state.t;
	if (!lm_t0_pop(vm, in, &list))
		return false;
	if (lm_q_data_type(list) != LM_DTP_LIST) {
		vm->state.t = nil(vm);
		return true;
	}
	vm->state.t = typed_pointer(list);
	if (!lm_t0_car_and_cdr_step(vm, in, &car))
		return report_token_block_trap(vm, TOKEN_CARCDR);
	cdr = vm->state.t;
	if (!lm_t0_push(vm, in, cdr) || !lm_t0_push(vm, in, car) ||
	    !lm_t0_push(vm, in, operand) ||
	    !routine(vm, in, MODE_EQUAL, 1u, &r))
		return false;
	if (!is_nil(vm, r)) {
		vm->state.t = r;
		return true;
	}
	vm->state.t = nil(vm);
	vm->state.sp--; /* the cdr */
	return true;
}

/*
 * The index at sp must pass TRAP-UNLESS-FIXNUM, else `entry` traps with
 * nothing more popped; then it is popped and *q is its pointer.
 */
static bool
pop_index(lm_t *vm, const insn_t *in, const char *entry, uint32_t *q)
{
	lm_q_t x;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &x))
		return false;
	if (!fixnum_word(x))
		return lm_t0_trap(vm, in, entry, typed_pointer(x));
	vm->state.sp--;
	*q = lm_q_pointer(x);
	return true;
}

/* %STRING-EQUAL's steps 1 to 8 (17.6), the result into *equal. */
static bool
string_equal(lm_t *vm, const insn_t *in, bool *equal)
{
	string_args_t s = {.case_matters = false};
	lm_q_t count, str;

	if (!lm_t0_pop(vm, in, &count))
		return false;
	s.count = typed_pointer(count);
	return pop_index(vm, in, "17463 ARGTYP FIXNUM PP 3 XSTRING-EQUAL",
	    &s.q2) &&
	    lm_t0_pop(vm, in, &str) &&
	    lm_t0_string_operand(vm, in, str, s.q2,
	    "17466 ARRAY-NUMBER-DIMENSIONS M-D 1 M-A", &s.s2) &&
	    pop_index(vm, in, "17474 ARGTYP FIXNUM PP 1", &s.q1) &&
	    lm_t0_pop(vm, in, &str) &&
	    lm_t0_string_operand(vm, in, str, s.q1,
	    "17477 ARRAY-NUMBER-DIMENSIONS M-D 1 M-A", &s.s1) &&
	    compare_substrings(vm, in, &s, equal);
}

/*
 * %STRING-EQUAL, MISC 270 (17.6): string1, index1, string2, index2 and
 * count, the case variable deciding whether case matters.
 */
bool
lm_t0_op_string_equal(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t sp = vm->state.sp;
	const lm_q_t t = vm->state.t;
	bool equal;

	if (!nil_t_known(vm, in))
		return false;
	if (!string_equal(vm, in, &equal))
		return rewind_unless_trap(vm, sp, t);
	vm->state.t = truth(vm, equal);
	return lm_t0_deliver(vm, in);
}

/*
 * INTERNAL-CHAR-EQUAL, MISC 268 (17.5): ch2 is popped into t as the whole
 * word; ch1, then ch2, must pass TRAP-UNLESS-FIXNUM.
 */
bool
lm_t0_op_internal_char_equal(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t sp = vm->state.sp;
	const lm_q_t t = vm->state.t;
	lm_q_t ch1;

	if (!nil_t_known(vm, in))
		return false;
	if (!lm_t0_pop(vm, in, &vm->state.t) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &ch1))
		return rewind_unless_trap(vm, sp, t);
	if (!fixnum_word(ch1))
		return lm_t0_trap(vm, in, "12654 ARGTYP FIXNUM PP 0 FIXGET",
		    typed_pointer(ch1));
	vm->state.sp--;
	if (!fixnum_word(vm->state.t))
		return lm_t0_trap(vm, in, "12656 ARGTYP FIXNUM M-T 1 FIXGET0",
		    typed_pointer(vm->state.t));
	vm->state.t = truth(vm, chars_match(ch1, vm->state.t));
	return lm_t0_deliver(vm, in);
}
