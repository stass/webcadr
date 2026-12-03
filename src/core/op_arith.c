/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Fixnum arithmetic, comparison and logic: the ND1 group, the ND2
 * comparisons and SETE-1+/SETE-1-, and the misc rows INTERNAL-= > <, 1+,
 * 1-, ZEROP, PLUSP, MINUSP, LDB and DPB (docs/instruction-contract.md
 * section 13); MINUS, ABS, *MAX and *MIN, which section 16.6 defines by the
 * same operand classes, traps and stops; and section 18 part A's `\`,
 * *LOGAND to *LOGIOR, LSH, ASH, *BOOLE, %LOGLDB and %LOGDPB. Section
 * numbers below are the contract's.
 *
 * Each handler reads its operand words, decides the outcome from them
 * without touching the machine (classify, then compute), and only then
 * changes the state: the result is delivered, or the state is set as the
 * contract gives it at the trap (13.5, 13.8) before lm_t0_trap() stops, or the
 * operation stops with the state as it found it (13.9). Values are the
 * 25-bit fixnums sign-extended to int32_t (13.2) and every result is
 * computed in int64_t or uint32_t, where it cannot overflow.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/word.h"

#include "interp_internal.h"

/* How a numeric routine's dispatch treats an operand's data type (13.3). */
typedef enum numclass {
	NUM_FIXNUM, /* DTP-FIX or DTP-CHARACTER: the fixnum path */
	NUM_NUMBER, /* a bignum or flonum: the number path (S3.11) */
	NUM_WRONG,  /* the routine's ARGTYP trap */
	NUM_HALT,   /* ILLOP: the CADR halts */
} numclass_t;

/* The outcome of a computation on fixnum values. */
typedef enum fixres {
	FIX_DONE,
	FIX_OVERFLOW,       /* outside the fixnum range: a bignum (5.7) */
	FIX_DIVIDE_BY_ZERO, /* the DIVIDE-BY-ZERO trap (13.5) */
} fixres_t;

/* The ARGTYP entries of a two-operand operation (13.5). */
typedef struct argtyp2 {
	const char *a_wrong; /* argument 0, `a`, the pushed operand */
	const char *b_wrong; /* argument 1, `b`, in t */
} argtyp2_t;

static const argtyp2_t binop_traps[] = {
	[OP_ADD] = {"13717 ARGTYP NUMBER PP 0 QIADD",
	    "13721 ARGTYP NUMBER M-T 1 QIADD0"},
	[OP_SUB] = {"13726 ARGTYP NUMBER PP 0 QISUB",
	    "13730 ARGTYP NUMBER M-T 1 QISUB0"},
	[OP_MUL] = {"13735 ARGTYP NUMBER PP 0 QIMUL",
	    "13737 ARGTYP NUMBER M-T 1 QIMUL0"},
	[OP_DIV] = {"13752 ARGTYP NUMBER PP 0 QIDIV",
	    "13754 ARGTYP NUMBER M-T 1 QIDIV0"},
	[OP_AND] = {"12337 ARGTYP (FIXNUM BIGNUM) PP 0 QIAND0",
	    "12341 ARGTYP (FIXNUM BIGNUM) M-T 1 QIAND1"},
	[OP_XOR] = {"12361 ARGTYP (FIXNUM BIGNUM) PP 0 QIXOR0",
	    "12363 ARGTYP (FIXNUM BIGNUM) M-T 1 QIXOR1"},
	[OP_IOR] = {"12350 ARGTYP (FIXNUM BIGNUM) PP 0 QIIOR0",
	    "12352 ARGTYP (FIXNUM BIGNUM) M-T 1 QIIOR1"},
	[OP_EQL] = {"14174 ARGTYP NUMBER PP 0 QIEQL",
	    "14176 ARGTYP NUMBER M-T 1 QIEQL0"},
	[OP_GRP] = {"14203 ARGTYP NUMBER PP 0 QIGRP",
	    "14205 ARGTYP NUMBER M-T 1 QIGRP0"},
	[OP_LSP] = {"14212 ARGTYP NUMBER PP 0 QILSP",
	    "14214 ARGTYP NUMBER M-T 1 QILSP0"},
	[OP_MAX] = {"14221 ARGTYP NUMBER PP 0 XMAX",
	    "14223 ARGTYP NUMBER M-T 1 XMAX0"},
	[OP_MIN] = {"14230 ARGTYP NUMBER PP 0 XMIN",
	    "14232 ARGTYP NUMBER M-T 1 XMIN0"},
	[OP_RATIO] = {"14065 ARGTYP NUMBER PP 0 QDIV",
	    "14067 ARGTYP NUMBER M-T 1 QDIV0"},
};

/* The ARGTYP entry of a one-operand operation (13.5, 16.6). */
static const char *const unop_traps[] = {
	[OP_1PLUS]  = "13653 ARGTYP NUMBER PP T X1PLS",
	[OP_1MINUS] = "13657 ARGTYP NUMBER PP T X1MNS",
	[OP_ZEROP]  = "13622 ARGTYP NUMBER PP T XZEROP",
	[OP_PLUSP]  = "13627 ARGTYP NUMBER PP T XPLUSP",
	[OP_MINUSP] = "13634 ARGTYP NUMBER PP T XMINUSP",
	[OP_MINUS]  = "13616 ARGTYP NUMBER PP T XMINUS",
	[OP_ABS]    = "13611 ARGTYP NUMBER PP T XABS",
	[OP_ODDP]   = "13641 ARGTYP NUMBER PP T XODDP",
	[OP_EVENP]  = "13646 ARGTYP NUMBER PP T XEVENP",
	[OP_HAULONG] = "13702 ARGTYP NUMBER PP T XHAUL",
	[OP_FIX]    = "13663 ARGTYP NUMBER PP T XFIX",
	[OP_FLOAT]  = "13666 ARGTYP NUMBER PP T XFLOAT",
	[OP_SMALL_FLOAT] = "13674 ARGTYP NUMBER PP T XSMALL-FLOAT",
};

static const char DIVIDE_BY_ZERO[] = "12732 DIVIDE-BY-ZERO";

static const char NUMBER_PATH[] =
    "a bignum or flonum operand: the microcode's number path (S3.11)";
static const char OVERFLOW[] =
    "a result outside the fixnum range: the microcode makes a bignum (S3.11)";
static const char EQL_14166[] =
    "EQL of two extended numbers of one header that is not a number's: "
    "which of them reach 14166 ARGTYP NUMBER PP 0 XEQL is not given "
    "(numbers contract 6.4, 8)";
static const char HALT_TYPE[] =
    "an operand of a data type on which the microcode halts (ILLOP)";
static const char HALT_KIND[] =
    "an extended number whose header is not a number's: the microcode "
    "halts (ILLOP)";
static const char CALL_OUT[] =
    "a rational or complex operand: the call-out to Lisp (numbers "
    "contract 6.5) needs the call package's micro-to-macro call (S3.11)";

/* The entries for a wrong-type b after a number-class a (numbers 6.4). */
static const char SFL_B_WRONG[] = "14420 ARGTYP NUMBER M-T 1 ARITH-SFL-ANY";
static const char FLO_B_WRONG[] = "14515 ARGTYP NUMBER M-T 1 ARITH-FLO-ANY";
static const char BIG_B_WRONG[] = "15062 ARGTYP NUMBER M-T 1";

/* The byte specifier's fields (13.8). */
#define BYTE_SIZE_MASK  077u
#define BYTE_POS_SHIFT  6
#define BYTE_POS_MASK   0777777u
#define BYTE_SIZE_LIMIT 24u

static numclass_t
numarg_class(lm_q_t q)
{
	switch (lm_t0_num_type(q)) {
	case NK_FIXNUM:
		return NUM_FIXNUM;
	case NK_WRONG:
		return NUM_WRONG;
	case NK_HALT:
		return NUM_HALT;
	default:
		return NUM_NUMBER;
	}
}

/* TRAP-UNLESS-FIXNUM (13.3): a fixnum or a character passes. */
static bool
fixnum_word(lm_q_t q)
{
	return numarg_class(q) == NUM_FIXNUM;
}

/* The fixnum word with the low 25 bits of r, CDR code 0. */
static lm_q_t
fix_word(uint32_t type, int64_t r)
{
	return lm_q_make(LM_CDR_NORMAL, type, (uint32_t)r & LM_Q_POINTER_MASK);
}

/* The low 25 bits of u read as a fixnum value (13.2). */
static int32_t
fixnum_of_bits(uint32_t u)
{
	return lm_q_fixnum_value(lm_q_make(0, LM_DTP_FIX, u & LM_Q_POINTER_MASK));
}

/* u read as a 32-bit two's-complement number. */
static int64_t
signed32(uint32_t u)
{
	return u & UINT32_C(0x80000000) ? (int64_t)u - (INT64_C(1) << 32) :
	    (int64_t)u;
}

/*
 * The operations of 13.4 on the values x and y. The full product of two
 * 25-bit values fits in 49 bits, so "bits 24-55 of the 64-bit product
 * all equal" is the fixnum range test. C division truncates toward zero,
 * the rule of 13.4, and -2^24 / -1 = 2^24 is computed without overflow.
 * The logical rows act on the 32-bit values; sign-extended operands give
 * a sign-extended result, so they never leave the range.
 */
static fixres_t
binop_value(binop_t op, int32_t x, int32_t y, int64_t *r)
{
	const uint32_t ux = (uint32_t)x, uy = (uint32_t)y;

	switch (op) {
	case OP_ADD: *r = (int64_t)x + y; break;
	case OP_SUB: *r = (int64_t)x - y; break;
	case OP_MUL: *r = (int64_t)x * y; break;
	case OP_DIV:
		if (y == 0)
			return FIX_DIVIDE_BY_ZERO;
		*r = (int64_t)x / y;
		break;
	case OP_AND: *r = fixnum_of_bits(ux & uy); break;
	case OP_XOR: *r = fixnum_of_bits(ux ^ uy); break;
	case OP_IOR: *r = fixnum_of_bits(ux | uy); break;
	case OP_EQL: *r = x == y; break;
	case OP_GRP: *r = x > y; break;
	case OP_LSP: *r = x < y; break;
	case OP_MAX: *r = x >= y ? x : y; break;
	case OP_MIN: *r = x <= y ? x : y; break;
	case OP_RATIO: *r = 0; break; /* binary() takes %DIV to numbers.c */
	}
	return lm_fixnum_in_range(*r) ? FIX_DONE : FIX_OVERFLOW;
}

static fixres_t
unop_value(unop_t op, int32_t x, int64_t *r)
{
	switch (op) {
	case OP_1PLUS:  *r = (int64_t)x + 1; break;
	case OP_1MINUS: *r = (int64_t)x - 1; break;
	case OP_ZEROP:  *r = x == 0; break;
	case OP_PLUSP:  *r = x > 0; break;
	case OP_MINUSP: *r = x < 0; break;
	case OP_MINUS:  *r = -(int64_t)x; break;
	case OP_ABS:    *r = x < 0 ? -(int64_t)x : x; break;
	case OP_ODDP:   *r = (x & 1) != 0; break;
	case OP_EVENP:  *r = (x & 1) == 0; break;
	case OP_HAULONG:
		/* The significant bits of |x| (numbers contract 7.5). */
		*r = 0;
		for (int64_t m = x < 0 ? -(int64_t)x : x; m != 0; m >>= 1)
			(*r)++;
		break;
	case OP_FIX:    *r = x; break;
	case OP_FLOAT:
	case OP_SMALL_FLOAT:
		*r = 0; /* unary() takes a fixnum to numbers.c */
		break;
	}
	return lm_fixnum_in_range(*r) ? FIX_DONE : FIX_OVERFLOW;
}

/* Adds the operand words, in argument order, to the stop report. */
static bool
report_operands(lm_t *vm, const lm_q_t *ops, size_t n)
{
	lm_stop_t *s = &vm->state.stop;

	const size_t room = sizeof(s->operands) / sizeof(s->operands[0]);

	for (size_t i = 0; i < n && s->noperands < room; i++)
		s->operands[s->noperands++] = ops[i];
	return false;
}

/* A stop of 13.9: the state is as the operation found it. */
static bool
arith_stop(lm_t *vm, const insn_t *in, lm_run_t reason, const char *what,
    const lm_q_t *ops, size_t n)
{
	lm_t0_stop_at(vm, in, reason, what, NULL, 0);
	return report_operands(vm, ops, n);
}

bool
lm_t0_arith_stop(lm_t *vm, const insn_t *in, lm_run_t reason,
    const char *what, const lm_q_t *ops, size_t n)
{
	return arith_stop(vm, in, reason, what, ops, n);
}

/* The stop for an operand that leaves the fixnum path without a trap. */
static bool
off_path_stop(lm_t *vm, const insn_t *in, numclass_t cls, const lm_q_t *ops,
    size_t n)
{
	return cls == NUM_NUMBER ?
	    arith_stop(vm, in, LM_STOP_UNIMPLEMENTED, NUMBER_PATH, ops, n) :
	    arith_stop(vm, in, LM_STOP_HALT, HALT_TYPE, ops, n);
}

/* A trap of 13.5 or 13.8; the caller has set the state at the trap. */
static bool
arith_trap(lm_t *vm, const insn_t *in, const char *entry, const lm_q_t *ops,
    size_t n)
{
	lm_t0_trap(vm, in, entry, 0);
	return report_operands(vm, ops, n);
}

bool
lm_t0_arith_trap(lm_t *vm, const insn_t *in, const char *entry,
    const lm_q_t *ops, size_t n)
{
	return arith_trap(vm, in, entry, ops, n);
}

/* The same, with the value the trap leaves in M-1. */
static bool
arith_trap_m1(lm_t *vm, const insn_t *in, const char *entry,
    const lm_q_t *ops, size_t n, int32_t m1)
{
	arith_trap(vm, in, entry, ops, n);
	vm->state.stop.has_m1 = true;
	vm->state.stop.m1 = m1;
	return false;
}

/* Whether a two-operand operation is a logical row (13.4). */
static bool
is_logical(binop_t op)
{
	return op == OP_AND || op == OP_XOR || op == OP_IOR;
}

/* Whether a two-operand operation answers T or NIL. */
static bool
is_comparison(binop_t op)
{
	return op == OP_EQL || op == OP_GRP || op == OP_LSP;
}

/*
 * The stop for an operand of the out or halt kind (numbers contract 6.1,
 * 6.5, 11).
 */
static bool
kind_stop(lm_t *vm, const insn_t *in, const num_t *n, const lm_q_t *ops,
    size_t k)
{
	if (n->kind == NK_OUT)
		return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED, CALL_OUT,
		    ops, k);
	return arith_stop(vm, in, LM_STOP_HALT,
	    lm_q_data_type(n->word) == LM_DTP_EXTENDED_NUMBER ? HALT_KIND :
	    HALT_TYPE, ops, k);
}

/*
 * A wrong-type b: the entry and the state depend on a's kind (13.5;
 * numbers contract 6.4). A fixnum a leaves its value in M-1, a flonum a
 * the mantissa's high bits from its header (the rest of the registers
 * that entry saves are the trap package's).
 */
static bool
b_wrong(lm_t *vm, const insn_t *in, binop_t op, lm_vaddr_t a_sp,
    const num_t *a, const lm_q_t *ops)
{
	vm->state.sp = a_sp - 1;
	vm->state.t = typed_pointer(ops[1]);
	switch (a->kind) {
	case NK_FIXNUM:
		return arith_trap_m1(vm, in, binop_traps[op].b_wrong, ops, 2,
		    lm_q_fixnum_value(a->word));
	case NK_SMALL_FLONUM:
		vm->state.sp = a_sp;
		return arith_trap(vm, in, SFL_B_WRONG, ops, 2);
	case NK_FLONUM:
		return arith_trap_m1(vm, in, FLO_B_WRONG, ops, 2,
		    (int32_t)signed32((a->header & 0377u) << 24));
	default:
		return arith_trap(vm, in, BIG_B_WRONG, ops, 2);
	}
}

/*
 * The logical rows (13.4): a bignum or float operand leaves the fixnum
 * path for routines outside the numbers contract (its section 1).
 */
static bool
logical(lm_t *vm, const insn_t *in, binop_t op, lm_vaddr_t a_sp,
    const lm_q_t *ops, lm_q_t *result)
{
	numclass_t cls;
	int64_t r;

	if ((cls = numarg_class(ops[0])) == NUM_WRONG) {
		vm->state.sp = a_sp;
		vm->state.t = typed_pointer(ops[1]);
		return arith_trap(vm, in, binop_traps[op].a_wrong, ops, 2);
	}
	if (cls != NUM_FIXNUM)
		return off_path_stop(vm, in, cls, ops, 2);
	if ((cls = numarg_class(ops[1])) == NUM_WRONG) {
		vm->state.sp = a_sp - 1;
		vm->state.t = typed_pointer(ops[1]);
		return arith_trap_m1(vm, in, binop_traps[op].b_wrong, ops, 2,
		    lm_q_fixnum_value(ops[0]));
	}
	if (cls != NUM_FIXNUM)
		return off_path_stop(vm, in, cls, ops, 2);
	binop_value(op, lm_q_fixnum_value(ops[0]), lm_q_fixnum_value(ops[1]),
	    &r);
	*result = fix_word(LM_DTP_FIX, r);
	return true;
}

/*
 * 13.4 steps 2-4 and numbers contract 6: a is the word at a_sp and b the
 * second operand. Classifies a (reading an extended number's header),
 * then b, and computes. Returns true with the result word in *result (CDR
 * code 0, but for a small flonum SFLPACK made): from the fixnum path with
 * the machine unchanged (*number false), or from a number path, a fixnum
 * overflow or %DIV of two fixnums (numbers.c) with a popped and t = b
 * (*number true). Otherwise it has trapped, with t = b
 * and sp = a_sp (a wrong, or b wrong after a small flonum) or a_sp - 1;
 * or it has stopped with the machine unchanged (13.9).
 */
static bool
binary(lm_t *vm, const insn_t *in, binop_t op, lm_vaddr_t a_sp, lm_q_t a,
    lm_q_t b, lm_q_t *result, bool *number)
{
	const lm_q_t ops[2] = {a, b};
	const num_entry_t e = { .slot = a_sp, .t = b };
	num_t na, nb;
	int64_t r;

	*number = false;
	if (is_logical(op))
		return logical(vm, in, op, a_sp, ops, result);
	if (!lm_t0_num_classify(vm, in, a, typed_pointer(b), &na))
		return false;
	if (na.kind == NK_WRONG) {
		vm->state.sp = a_sp;
		vm->state.t = typed_pointer(b);
		return arith_trap(vm, in, binop_traps[op].a_wrong, ops, 2);
	}
	if (na.kind == NK_HALT || na.kind == NK_OUT)
		return kind_stop(vm, in, &na, ops, 2);
	if (!lm_t0_num_classify(vm, in, b, typed_pointer(b), &nb))
		return false;
	if (nb.kind == NK_WRONG)
		return b_wrong(vm, in, op, a_sp, &na, ops);
	if (nb.kind == NK_HALT || nb.kind == NK_OUT)
		return kind_stop(vm, in, &nb, ops, 2);
	if (na.kind != NK_FIXNUM || nb.kind != NK_FIXNUM) {
		*number = true;
		return lm_t0_num_binary(vm, in, op, &e, &na, &nb, result);
	}
	if (op == OP_RATIO) {
		*number = true;
		return lm_t0_num_ratio(vm, in, &e, a, b, result);
	}
	switch (binop_value(op, lm_q_fixnum_value(a), lm_q_fixnum_value(b),
	    &r)) {
	case FIX_DONE:
		if (!is_comparison(op)) {
			*result = fix_word(LM_DTP_FIX, r);
			return true;
		}
		if (!nil_t_known(vm, in))
			return false;
		*result = truth(vm, r != 0);
		return true;
	case FIX_OVERFLOW:
		*number = true;
		return lm_t0_num_overflow(vm, in, &e, r, result);
	case FIX_DIVIDE_BY_ZERO:
		vm->state.sp = a_sp - 1;
		vm->state.t = typed_pointer(b);
		return arith_trap(vm, in, DIVIDE_BY_ZERO, ops, 2);
	}
	return false;
}

/* How a one-operand routine ended (unary). */
typedef enum unary_end {
	UNARY_DONE,    /* the fixnum path: *result; the machine is unchanged */
	UNARY_NUMBER,  /* a number path: *result; the operand popped (unary) */
	UNARY_WRONG,   /* a wrong type: the caller traps with unop_traps[op] */
	UNARY_STOPPED, /* trapped or stopped (13.9) */
} unary_end_t;

/* Whether a one-operand operation answers T or NIL. */
static bool
is_predicate(unop_t op)
{
	return op == OP_ZEROP || op == OP_PLUSP || op == OP_MINUSP ||
	    op == OP_ODDP || op == OP_EVENP;
}

/*
 * The one-operand routines X1PLS to XMINUSP (13.7), XMINUS and XABS
 * (16.6), and XODDP, XEVENP, XHAUL, XFIX, XFLOAT and XSMALL-FLOAT (numbers
 * contract 5.6, 6.3, 7) on the word q at `slot`; for SETE-1+ and SETE-1- (`push`) q is
 * not on the PDL, and a number path pushes it at slot first, as those
 * rows hand it to X1PLS and X1MNS (13.6). The trap of a wrong type is
 * left to the caller, since SETE-1+ and SETE-1- push their operand before
 * it.
 */
static unary_end_t
unary(lm_t *vm, const insn_t *in, unop_t op, lm_vaddr_t slot, bool push,
    lm_q_t q, lm_q_t *result)
{
	const num_entry_t e = { .slot = slot, .push = push, .t = q };
	num_t n;
	int64_t r;

	if (!lm_t0_num_classify(vm, in, q, typed_pointer(q), &n))
		return UNARY_STOPPED;
	switch (n.kind) {
	case NK_FIXNUM:
		/* INTERNAL-FLOAT and SMALL-FLOAT float a fixnum (7.1, 7.2). */
		if (op == OP_FLOAT || op == OP_SMALL_FLOAT)
			return lm_t0_num_unary(vm, in, op, &e, &n, result) ?
			    UNARY_NUMBER : UNARY_STOPPED;
		break;
	case NK_WRONG:
		return UNARY_WRONG;
	case NK_HALT:
	case NK_OUT:
		kind_stop(vm, in, &n, &q, 1);
		return UNARY_STOPPED;
	default:
		return lm_t0_num_unary(vm, in, op, &e, &n, result) ?
		    UNARY_NUMBER : UNARY_STOPPED;
	}
	if (unop_value(op, lm_q_fixnum_value(q), &r) != FIX_DONE)
		return lm_t0_num_overflow(vm, in, &e, r, result) ?
		    UNARY_NUMBER : UNARY_STOPPED;
	if (!is_predicate(op)) {
		*result = fix_word(LM_DTP_FIX, r);
		return UNARY_DONE;
	}
	if (!nil_t_known(vm, in))
		return UNARY_STOPPED;
	*result = truth(vm, r != 0);
	return UNARY_DONE;
}

/* QIND1 sub-opcode 0: ILLOP after the operand fetch (13.4). */
bool
lm_t0_op_nd1_unused(lm_t *vm, const insn_t *in)
{
	return lm_t0_fetch_operand(vm, in) &&
	    lm_t0_stop_at(vm, in, LM_STOP_HALT,
	    "ND1 sub-opcode 0: the microcode halts (ILLOP)", NULL, 0);
}

/* How an ND1 row leaves t (13.4 step 5). */
typedef enum t_after {
	T_PACKED, /* FIXPACK-P: the pushed word, CDR-NEXT (+ - * /) */
	T_RESULT, /* the result, CDR code 0; M-T-TO-CPDL pushes it (logic) */
} t_after_t;

/*
 * An ND1 routine's end (13.4 step 5): popping a and pushing the result
 * replaces the word at a_sp, with CDR code CDR-NEXT, and sets t. A number
 * path's result leaves t as numbers.c gave it (numbers contract 12, B1).
 */
static bool
nd1_result(lm_t *vm, const insn_t *in, lm_vaddr_t a_sp, lm_q_t result,
    bool number, t_after_t leaves)
{
	lm_mem_status_t status;

	if ((status = lm_mem_write(a_sp,
	    lm_q_with_cdr_code(result, LM_CDR_NEXT))) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "the push of the result stopped");
	vm->state.t = leaves == T_PACKED && !number ?
	    lm_q_with_cdr_code(result, LM_CDR_NEXT) : result;
	return true;
}

/* The ND1 rows (13.4): b is fetched into t, a is the word at sp. */
static bool
nd1(lm_t *vm, const insn_t *in, binop_t op, t_after_t leaves)
{
	lm_q_t a, result;
	lm_vaddr_t a_sp;
	bool number;

	if (!lm_t0_fetch_operand(vm, in) ||
	    !lm_t0_pdl_read(vm, in, a_sp = vm->state.sp, 0, &a) ||
	    !binary(vm, in, op, a_sp, a, vm->state.t, &result, &number) ||
	    !nd1_result(vm, in, a_sp, result, number, leaves))
		return false;
	vm->state.sp = a_sp;
	return true;
}

bool
lm_t0_op_add(lm_t *vm, const insn_t *in)
{
	return nd1(vm, in, OP_ADD, T_PACKED);
}

bool
lm_t0_op_sub(lm_t *vm, const insn_t *in)
{
	return nd1(vm, in, OP_SUB, T_PACKED);
}

bool
lm_t0_op_mul(lm_t *vm, const insn_t *in)
{
	return nd1(vm, in, OP_MUL, T_PACKED);
}

bool
lm_t0_op_div(lm_t *vm, const insn_t *in)
{
	return nd1(vm, in, OP_DIV, T_PACKED);
}

bool
lm_t0_op_logand(lm_t *vm, const insn_t *in)
{
	return nd1(vm, in, OP_AND, T_RESULT);
}

bool
lm_t0_op_logxor(lm_t *vm, const insn_t *in)
{
	return nd1(vm, in, OP_XOR, T_RESULT);
}

bool
lm_t0_op_logior(lm_t *vm, const insn_t *in)
{
	return nd1(vm, in, OP_IOR, T_RESULT);
}

/* The ND2 comparisons (13.4): pops a; t is T or NIL; nothing is pushed. */
static bool
nd2_compare(lm_t *vm, const insn_t *in, binop_t op)
{
	lm_q_t a, result;
	lm_vaddr_t a_sp;
	bool number;

	if (!lm_t0_fetch_operand(vm, in) ||
	    !lm_t0_pdl_read(vm, in, a_sp = vm->state.sp, 0, &a) ||
	    !binary(vm, in, op, a_sp, a, vm->state.t, &result, &number))
		return false;
	vm->state.sp = a_sp - 1;
	vm->state.t = result;
	return true;
}

bool
lm_t0_op_eql(lm_t *vm, const insn_t *in)
{
	return nd2_compare(vm, in, OP_EQL);
}

bool
lm_t0_op_greater(lm_t *vm, const insn_t *in)
{
	return nd2_compare(vm, in, OP_GRP);
}

bool
lm_t0_op_less(lm_t *vm, const insn_t *in)
{
	return nd2_compare(vm, in, OP_LSP);
}

/*
 * SETE-1+ and SETE-1- (13.6): the fetched operand is pushed, X1PLS or
 * X1MNS pops it and leaves the result in t, which is stored to the
 * instruction's address. A wrong type traps with the copy pushed; a stop
 * comes before the push.
 */
static bool
sete_step(lm_t *vm, const insn_t *in, unop_t op)
{
	lm_q_t result;

	if (!lm_t0_fetch_operand(vm, in))
		return false;
	switch (unary(vm, in, op, vm->state.sp + 1, true, vm->state.t,
	    &result)) {
	case UNARY_DONE:
		if (!lm_t0_push(vm, in, vm->state.t))
			return false;
		vm->state.sp--;
		vm->state.t = result;
		return lm_t0_store_operand(vm, in);
	case UNARY_NUMBER:
		vm->state.t = result;
		return lm_t0_store_operand(vm, in);
	case UNARY_WRONG:
		return lm_t0_push(vm, in, vm->state.t) &&
		    arith_trap(vm, in, unop_traps[op], &vm->state.t, 1);
	case UNARY_STOPPED:
		break;
	}
	return false;
}

bool
lm_t0_op_sete_1plus(lm_t *vm, const insn_t *in)
{
	return sete_step(vm, in, OP_1PLUS);
}

bool
lm_t0_op_sete_1minus(lm_t *vm, const insn_t *in)
{
	return sete_step(vm, in, OP_1MINUS);
}

/*
 * INTERNAL-= > < (13.7), *MAX and *MIN (16.6), *LOGAND to *LOGIOR (18.A4):
 * b is the word at sp, a the word below it. The entry pops b into t; then
 * the routine pops a and compares, giving T or NIL, or computes, packed as
 * DTP-FIX.
 */
static bool
misc_binary(lm_t *vm, const insn_t *in, binop_t op)
{
	const lm_vaddr_t a_sp = vm->state.sp - 1;
	lm_q_t a, b, result;
	bool number;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &b) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -1, &a) ||
	    !binary(vm, in, op, a_sp, a, b, &result, &number))
		return false;
	vm->state.sp = a_sp - 1;
	vm->state.t = result;
	return lm_t0_deliver(vm, in);
}

bool
lm_t0_op_internal_eql(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_EQL);
}

bool
lm_t0_op_internal_greater(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_GRP);
}

bool
lm_t0_op_internal_less(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_LSP);
}

bool
lm_t0_op_max(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_MAX);
}

bool
lm_t0_op_min(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_MIN);
}

/*
 * *LOGAND, *LOGXOR and *LOGIOR (18.A4): the misc entries pop b into t and
 * fall into the ND1 rows' routines, which leave the result in t; the
 * misc entry does not push it.
 */
bool
lm_t0_op_m_logand(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_AND);
}

bool
lm_t0_op_m_logxor(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_XOR);
}

bool
lm_t0_op_m_logior(lm_t *vm, const insn_t *in)
{
	return misc_binary(vm, in, OP_IOR);
}

/*
 * 1+, 1-, ZEROP, PLUSP, MINUSP (13.7), MINUS and ABS (16.6): pop the word
 * at sp, deliver t: the number, packed as DTP-FIX, or T or NIL for the
 * predicates.
 */
static bool
misc_unary(lm_t *vm, const insn_t *in, unop_t op)
{
	const lm_vaddr_t slot = vm->state.sp;
	lm_q_t q, result;

	if (!lm_t0_pdl_read(vm, in, slot, 0, &q))
		return false;
	switch (unary(vm, in, op, slot, false, q, &result)) {
	case UNARY_DONE:
	case UNARY_NUMBER:
		break;
	case UNARY_WRONG:
		return arith_trap(vm, in, unop_traps[op], &q, 1);
	case UNARY_STOPPED:
		return false;
	}
	vm->state.sp = slot - 1;
	vm->state.t = result;
	return lm_t0_deliver(vm, in);
}

bool
lm_t0_op_1plus(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_1PLUS);
}

bool
lm_t0_op_1minus(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_1MINUS);
}

bool
lm_t0_op_zerop(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_ZEROP);
}

bool
lm_t0_op_plusp(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_PLUSP);
}

bool
lm_t0_op_minusp(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_MINUSP);
}

bool
lm_t0_op_minus(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_MINUS);
}

bool
lm_t0_op_abs(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_ABS);
}

/*
 * ODDP, EVENP, HAULONG, FIX, INTERNAL-FLOAT and SMALL-FLOAT (numbers
 * contract 5.6, 6.3, 7.1-7.3, 7.5): one-operand routines like 1+.
 */
bool
lm_t0_op_oddp(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_ODDP);
}

bool
lm_t0_op_evenp(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_EVENP);
}

bool
lm_t0_op_haulong(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_HAULONG);
}

bool
lm_t0_op_fix(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_FIX);
}

bool
lm_t0_op_internal_float(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_FLOAT);
}

bool
lm_t0_op_small_float(lm_t *vm, const insn_t *in)
{
	return misc_unary(vm, in, OP_SMALL_FLOAT);
}

/*
 * *PLUS, *DIF, *TIMES and *QUO (numbers contract 1): the ND1 routines
 * entered with b popped into t and a at sp. The routine replaces a with
 * the result as the ND1 row does, and POP-PP-J pops it again: t is as the
 * ND1 row leaves it, sp is below a, and t goes to the destination.
 */
static bool
misc_nd1(lm_t *vm, const insn_t *in, binop_t op)
{
	const lm_vaddr_t a_sp = vm->state.sp - 1;
	lm_q_t a, b, result;
	bool number;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &b) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -1, &a) ||
	    !binary(vm, in, op, a_sp, a, b, &result, &number) ||
	    !nd1_result(vm, in, a_sp, result, number, T_PACKED))
		return false;
	vm->state.sp = a_sp - 1;
	return lm_t0_deliver(vm, in);
}

bool
lm_t0_op_m_plus(lm_t *vm, const insn_t *in)
{
	return misc_nd1(vm, in, OP_ADD);
}

bool
lm_t0_op_m_dif(lm_t *vm, const insn_t *in)
{
	return misc_nd1(vm, in, OP_SUB);
}

bool
lm_t0_op_m_times(lm_t *vm, const insn_t *in)
{
	return misc_nd1(vm, in, OP_MUL);
}

bool
lm_t0_op_m_quo(lm_t *vm, const insn_t *in)
{
	return misc_nd1(vm, in, OP_DIV);
}

/*
 * %DIV (numbers contract 7.6): b popped into t, a at sp; the operands
 * classified as for /, a float operand divided by FDIV, two fixnums by
 * QDIV (numbers.c). The result is pushed at a's slot as the path left it
 * and popped again, and t goes to the destination.
 */
bool
lm_t0_op_ratio_div(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t a_sp = vm->state.sp - 1;
	lm_q_t a, b, result;
	lm_mem_status_t status;
	bool number;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &b) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -1, &a) ||
	    !binary(vm, in, OP_RATIO, a_sp, a, b, &result, &number))
		return false;
	if ((status = lm_mem_write(a_sp, result)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the push of the result stopped");
	vm->state.sp = a_sp - 1;
	vm->state.t = result;
	return lm_t0_deliver(vm, in);
}

/*
 * %RATIO-CONS num den (numbers contract 7.6): MAKE-RATIONAL of the two
 * words as they are on the stack, unchecked; pops both.
 */
bool
lm_t0_op_ratio_cons(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t slot = vm->state.sp - 1;
	lm_q_t result;

	if (!lm_t0_num_make_rational(vm, in, slot, &result))
		return false;
	vm->state.sp = slot - 1;
	vm->state.t = result;
	return lm_t0_deliver(vm, in);
}

/*
 * EQL (numbers contract 8): b popped into t, a at sp. Words of different
 * data types are NIL; of one type other than DTP-EXTENDED-NUMBER, EQ; two
 * extended numbers are NIL when their headers differ (data type and
 * pointer), and otherwise = of their kind: FEQL, BEQL, or Lisp's for a
 * rational or complex number (6.5, a stop here). Pops both.
 */
bool
lm_t0_op_xeql(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t a_sp = vm->state.sp - 1;
	lm_q_t ops[2], result;
	num_entry_t e;
	num_t na, nb;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &ops[1]) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -1, &ops[0]) ||
	    !nil_t_known(vm, in))
		return false;
	e = (num_entry_t){ .slot = a_sp, .t = ops[1] };
	if (lm_q_data_type(ops[0]) != lm_q_data_type(ops[1])) {
		result = truth(vm, false);
	} else if (lm_q_data_type(ops[0]) != LM_DTP_EXTENDED_NUMBER) {
		result = truth(vm, typed_pointer(ops[0]) == typed_pointer(ops[1]));
	} else {
		if (!lm_t0_num_classify(vm, in, ops[0], typed_pointer(ops[1]),
		    &na) || !lm_t0_num_classify(vm, in, ops[1],
		    typed_pointer(ops[1]), &nb))
			return false;
		if (typed_pointer(na.header) != typed_pointer(nb.header))
			result = truth(vm, false);
		else if (na.kind == NK_OUT)
			return kind_stop(vm, in, &na, ops, 2);
		else if (na.kind != NK_FLONUM && na.kind != NK_BIGNUM)
			return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED,
			    EQL_14166, ops, 2);
		else if (!lm_t0_num_binary(vm, in, OP_EQL, &e, &na, &nb,
		    &result))
			return false;
	}
	vm->state.sp = a_sp - 1;
	vm->state.t = result;
	return lm_t0_deliver(vm, in);
}

/* GET-FLONUM's data types (numbers contract 7.4); every other traps. */
static bool
get_flonum_type(lm_q_t q)
{
	switch (lm_q_data_type(q)) {
	case LM_DTP_FIX:
	case LM_DTP_CHARACTER:
	case LM_DTP_SMALL_FLONUM:
	case LM_DTP_EXTENDED_NUMBER:
		return true;
	default:
		return false;
	}
}

/*
 * FLOAT-EXPONENT and FLOAT-FRACTION x, SCALE-FLOAT x n (numbers contract
 * 7.4). SCALE-FLOAT pops n into t first and traps unless it is a fixnum.
 * x of a type GET-FLONUM refuses traps at sp, nothing more popped. The
 * routine pops x and t goes to the destination.
 */
static bool
float_part(lm_t *vm, const insn_t *in, fltop_t op)
{
	const bool scale = op == FLT_SCALE;
	const lm_vaddr_t slot = vm->state.sp - (scale ? 1u : 0u);
	lm_q_t ops[2] = { 0, 0 }, result;
	num_entry_t e;
	num_t x;

	if (!lm_t0_pdl_read(vm, in, slot, 0, &ops[0]) ||
	    (scale && !lm_t0_pdl_read(vm, in, slot, 1, &ops[1])))
		return false;
	if (scale) {
		if (!fixnum_word(ops[1])) {
			vm->state.sp = slot;
			vm->state.t = typed_pointer(ops[1]);
			return arith_trap(vm, in, "13600 ARGTYP FIXNUM M-T 2",
			    ops, 2);
		}
	}
	if (!get_flonum_type(ops[0])) {
		if (scale) {
			vm->state.sp = slot;
			vm->state.t = typed_pointer(ops[1]);
		}
		return arith_trap(vm, in, "13552 ARGTYP NUMBER PP T GET-FLONUM",
		    ops, scale ? 2 : 1);
	}
	e = (num_entry_t){ .slot = slot, .t = scale ? ops[1] : ops[0] };
	if (!lm_t0_num_classify(vm, in, ops[0], typed_pointer(e.t), &x) ||
	    !lm_t0_num_float_part(vm, in, op, &e, &x, ops[1], &result))
		return false;
	vm->state.sp = slot - 1;
	vm->state.t = result;
	return lm_t0_deliver(vm, in);
}

bool
lm_t0_op_float_exponent(lm_t *vm, const insn_t *in)
{
	return float_part(vm, in, FLT_EXPONENT);
}

bool
lm_t0_op_float_fraction(lm_t *vm, const insn_t *in)
{
	return float_part(vm, in, FLT_FRACTION);
}

bool
lm_t0_op_scale_float(lm_t *vm, const insn_t *in)
{
	return float_part(vm, in, FLT_SCALE);
}

/*
 * x shifted right n bits (n at most 31), its sign copied into the vacated
 * bits, as a bit pattern; a shift of a negative number is not left to the
 * C implementation.
 */
static uint32_t
shift_right_signed(int32_t x, unsigned n)
{
	const uint32_t u = (uint32_t)x >> n;

	return x < 0 ? u | ~(UINT32_MAX >> n) : u;
}

/*
 * LDB (13.8): the word at sp, the byte specifier below it. The byte is
 * floor(x / 2^p) mod 2^s; a position of 32 or more gives s copies of the
 * sign, so the shift is clamped to 31.
 */
bool
lm_t0_op_ldb(lm_t *vm, const insn_t *in)
{
	lm_q_t spec, word;
	uint32_t s, p;
	int32_t x;
	numclass_t cls;

	/* Each operand is read when its step checks it; a report gives those read. */
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &word))
		return false;
	if ((cls = numarg_class(word)) == NUM_WRONG)
		return arith_trap(vm, in, "6737 ARGTYP NUMBER PP 1 XLDB", &word, 1);
	if (cls != NUM_FIXNUM)
		return off_path_stop(vm, in, cls, &word, 1);
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, -1, &spec))
		return false;
	const lm_q_t ops[2] = {spec, word};
	x = lm_q_fixnum_value(word);
	s = lm_q_pointer(spec) & BYTE_SIZE_MASK;
	p = (lm_q_pointer(spec) >> BYTE_POS_SHIFT) & BYTE_POS_MASK;
	if (!fixnum_word(spec) || s > BYTE_SIZE_LIMIT) {
		vm->state.sp--;
		return arith_trap_m1(vm, in, fixnum_word(spec) ?
		    "6744 ARGTYP FIXNUM-FIELD PP 0 XLDB0" :
		    "6741 ARGTYP FIXNUM PP 0 XLDB0", ops, 2, x);
	}
	vm->state.sp -= 2;
	vm->state.t = fix_word(LM_DTP_FIX, s == 0 ? 0 :
	    shift_right_signed(x, p > 31 ? 31 : p) & ((UINT32_C(1) << s) - 1));
	return lm_t0_deliver(vm, in);
}

/*
 * DPB (13.8): the word at sp, the byte specifier at sp - 1, the new byte
 * at sp - 2. r is x with bits p to p + s - 1 replaced, in 32 bits; a byte
 * past bit 31, a change of sign and a fixnum result out of range are the
 * microcode's bignum paths. A character word gives a character, unchecked.
 */
bool
lm_t0_op_dpb(lm_t *vm, const insn_t *in)
{
	lm_q_t byte, spec, word;
	uint32_t s, p, mask, ux, ur;
	int32_t x;
	numclass_t cls;

	/*
	 * Each operand is read when its step checks it: the new byte, the word,
	 * then the specifier. A report gives the operands read so far.
	 */
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, -2, &byte))
		return false;
	if (!fixnum_word(byte))
		return arith_trap(vm, in, "7124 ARGTYP FIXNUM (PP -2) 0 XDPB", &byte, 1);
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &word))
		return false;
	const lm_q_t read[2] = {byte, word};
	if ((cls = numarg_class(word)) == NUM_WRONG)
		return arith_trap(vm, in, "7126 ARGTYP NUMBER PP T XDPB", read, 2);
	if (cls != NUM_FIXNUM)
		return off_path_stop(vm, in, cls, read, 2);
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, -1, &spec))
		return false;
	const lm_q_t ops[3] = {byte, spec, word};
	x = lm_q_fixnum_value(word);
	ux = (uint32_t)x;
	s = lm_q_pointer(spec) & BYTE_SIZE_MASK;
	p = (lm_q_pointer(spec) >> BYTE_POS_SHIFT) & BYTE_POS_MASK;
	if (!fixnum_word(spec) || s > BYTE_SIZE_LIMIT) {
		vm->state.sp--;
		return arith_trap_m1(vm, in, fixnum_word(spec) ?
		    "7133 ARGTYP FIXNUM-FIELD PP 0 XDPB0" :
		    "7130 ARGTYP FIXNUM PP 1 XDPB0", ops, 3, x);
	}
	if (s == 0) {
		vm->state.sp -= 3;
		vm->state.t = fix_word(LM_DTP_FIX, x);
		return lm_t0_deliver(vm, in);
	}
	if (p + s > 32)
		return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a byte past bit 31: DPB's bignum path (S3.11)", ops, 3);
	mask = ((UINT32_C(1) << s) - 1) << p;
	ur = (ux & ~mask) | ((lm_q_pointer(byte) << p) & mask);
	if ((ur ^ ux) & UINT32_C(0x80000000))
		return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED, OVERFLOW, ops, 3);
	if (lm_q_data_type(word) != LM_DTP_CHARACTER &&
	    !lm_fixnum_in_range(signed32(ur)))
		return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED, OVERFLOW, ops, 3);
	vm->state.sp -= 3;
	vm->state.t = fix_word(lm_q_data_type(word) == LM_DTP_CHARACTER ?
	    LM_DTP_CHARACTER : LM_DTP_FIX, ur);
	return lm_t0_deliver(vm, in);
}

/*
 * Section 18 part A. The microcode builds part of a byte or ALU
 * instruction from data for LSH, ASH, *BOOLE, %LOGLDB and %LOGDPB; the
 * runtime computes the closed forms of 18.A2 instead, in uint32_t with
 * every shift count below 32.
 */

/* The width of a word's pointer and the 2^25 it wraps at (section 1). */
#define POINTER_BITS ((uint32_t)LM_Q_POINTER_SIZE)
#define POINTER_SPAN (LM_Q_POINTER_MASK + 1u)

/* %LOGLDB's and %LOGDPB's byte specifier: two 6-bit fields (18.A8). */
#define LOGBYTE_POS_MASK 077u
/* The position from which %LOGLDB's rotation is unverified (FQ2). */
#define LOGLDB_POS_LIMIT 32u

/* The largest left shift ASH takes on the fixnum path (18.A6 step 6). */
#define ASH_LEFT_LIMIT 6

/* *BOOLE's function: fn's bits 0-3, the ALU function field (18.A7). */
#define BOOLE_FN_MASK 017u

/* How XREM sorts an argument by its data type (18.A3 step 2). */
static numclass_t
rem_class(lm_q_t q)
{
	switch (lm_q_data_type(q)) {
	case LM_DTP_FIX:
	case LM_DTP_CHARACTER:
		return NUM_FIXNUM;
	case LM_DTP_EXTENDED_NUMBER:
		return NUM_NUMBER;
	default:
		return NUM_WRONG;
	}
}

/*
 * `\` (18.A3): b at sp, a below it. Both are popped before either is
 * checked, b first; a trap leaves b, whole, in t (M-T). Every type other
 * than a fixnum, a character or an extended number traps, so `\` never
 * halts. The remainder has the sign of a, C's x % y; |r| < |y| fits.
 */
bool
lm_t0_op_rem(lm_t *vm, const insn_t *in)
{
	lm_q_t a, b;
	numclass_t cls;
	int32_t x, y;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &b) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -1, &a))
		return false;
	const lm_q_t ops[2] = {a, b};
	if ((cls = rem_class(b)) == NUM_FIXNUM)
		cls = rem_class(a);
	if (cls == NUM_NUMBER)
		return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED, NUMBER_PATH, ops, 2);
	x = lm_q_fixnum_value(a);
	y = lm_q_fixnum_value(b);
	vm->state.sp -= 2;
	vm->state.t = b;
	if (cls == NUM_WRONG)
		return arith_trap(vm, in, "13273 ARGTYP (FIXNUM BIGNUM) M-I NIL",
		    ops, 2);
	if (y == 0)
		return arith_trap_m1(vm, in, DIVIDE_BY_ZERO, ops, 2, x);
	vm->state.t = fix_word(LM_DTP_FIX, x % y);
	return lm_t0_deliver(vm, in);
}

/*
 * LSH's shift (18.A5 step 4) of the pointer u by the count k, a 25-bit
 * signed number: left by k when k is 0 to 24, right by 2^25 - k, zero
 * filled, when that is 1 to 24, and 0 for any longer shift.
 */
static uint32_t
lsh_pointer(uint32_t u, uint32_t k)
{
	if (k <= POINTER_BITS - 1)
		return (u << k) & LM_Q_POINTER_MASK;
	if (k >= POINTER_SPAN - (POINTER_BITS - 1))
		return u >> (POINTER_SPAN - k);
	return 0;
}

/*
 * LSH (18.A5): nbits at sp, n below it. Each is checked by
 * TRAP-UNLESS-FIXNUM before the next is read: nbits with nothing popped,
 * then n with nbits popped. Any type passes the check or traps, so LSH
 * never halts and has no number path.
 */
bool
lm_t0_op_lsh(lm_t *vm, const insn_t *in)
{
	lm_q_t n, nbits;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &nbits))
		return false;
	if (!fixnum_word(nbits))
		return arith_trap(vm, in, "12272 ARGTYP FIXNUM PP 1 XLSH", &nbits, 1);
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, -1, &n))
		return false;
	const lm_q_t ops[2] = {n, nbits};
	if (!fixnum_word(n)) {
		vm->state.sp--;
		return arith_trap(vm, in, "12274 ARGTYP FIXNUM PP 0 XLSH0", ops, 2);
	}
	vm->state.sp -= 2;
	vm->state.t = fix_word(LM_DTP_FIX,
	    lsh_pointer(lm_q_pointer(n), lm_q_pointer(nbits)));
	return lm_t0_deliver(vm, in);
}

/*
 * ASH (18.A6): nbits at sp, n below it. nbits goes through
 * TRAP-UNLESS-FIXNUM with nothing popped; n through D-NUMARG with nbits
 * popped and its value c in M-1. A right shift (c <= 0) copies the sign in
 * and always fits; a left shift of 1 to 6 places stops where the product
 * leaves the fixnum range, and one of 7 or more always stops: the
 * microcode makes a bignum on both paths (S3.11, FQ4).
 */
bool
lm_t0_op_ash(lm_t *vm, const insn_t *in)
{
	lm_q_t n, nbits;
	numclass_t cls;
	int32_t c, x;
	int64_t r;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &nbits))
		return false;
	if (!fixnum_word(nbits))
		return arith_trap(vm, in, "12535 ARGTYP FIXNUM PP 1 XASH", &nbits, 1);
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, -1, &n))
		return false;
	const lm_q_t ops[2] = {n, nbits};
	c = lm_q_fixnum_value(nbits);
	if ((cls = numarg_class(n)) == NUM_WRONG) {
		vm->state.sp--;
		return arith_trap_m1(vm, in, "12540 ARGTYP NUMBER PP 0 XASH1",
		    ops, 2, c);
	}
	if (cls != NUM_FIXNUM)
		return off_path_stop(vm, in, cls, ops, 2);
	x = lm_q_fixnum_value(n);
	if (c > ASH_LEFT_LIMIT)
		return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a left shift of 7 places or more: ASH's bignum path (S3.11)",
		    ops, 2);
	if (c > 0) {
		r = (int64_t)x * (INT64_C(1) << c);
		if (!lm_fixnum_in_range(r))
			return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED, OVERFLOW,
			    ops, 2);
	} else {
		/* The shifted pattern's value always lies in the fixnum range. */
		r = fixnum_of_bits(shift_right_signed(x,
		    c < -31 ? 31u : (uint32_t)-c));
	}
	vm->state.sp -= 2;
	vm->state.t = fix_word(LM_DTP_FIX, r);
	return lm_t0_deliver(vm, in);
}

/*
 * The CADR ALU's boolean function f (0-15) of the A operand x and the M
 * operand y (18.A7 step 6): f's bits select the minterms x AND y, (NOT x)
 * AND y, x AND (NOT y) and (NOT x) AND (NOT y), and the result is their OR.
 */
static uint32_t
alu_boole(uint32_t f, uint32_t x, uint32_t y)
{
	return (f & 1u ? x & y : 0) | (f & 2u ? ~x & y : 0) |
	    (f & 4u ? x & ~y : 0) | (f & 8u ? ~x & ~y : 0);
}

/*
 * *BOOLE (18.A7): b at sp, a below it, fn below a. b and a are popped,
 * fn is checked by TRAP-UNLESS-FIXNUM and popped, and a is pushed back
 * into fn's slot (CDR code 0) before D-NUMARG1 classifies it; then a is
 * popped and D-FIXNUM-NUMARG2 classifies b. A stop for the number or halt
 * class of a or b comes before anything changes (13.9).
 */
bool
lm_t0_op_boole(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t sp = vm->state.sp;
	lm_q_t fn, a, b;
	numclass_t cls;
	lm_mem_status_t status;
	bool a_decides;

	if (!lm_t0_pdl_read(vm, in, sp, 0, &b) ||
	    !lm_t0_pdl_read(vm, in, sp, -1, &a) ||
	    !lm_t0_pdl_read(vm, in, sp, -2, &fn))
		return false;
	const lm_q_t ops[3] = {fn, a, b};
	if (!fixnum_word(fn)) {
		vm->state.sp = sp - 2;
		vm->state.t = typed_pointer(b);
		return arith_trap(vm, in, "12370 ARGTYP FIXNUM PP 0 XBOOLE", ops, 3);
	}
	/* The first of a and b to leave the fixnum path decides. */
	cls = numarg_class(a);
	a_decides = cls != NUM_FIXNUM;
	if (!a_decides)
		cls = numarg_class(b);
	if (cls == NUM_NUMBER || cls == NUM_HALT)
		return off_path_stop(vm, in, cls, ops, 3);
	/*
	 * fn popped and a pushed back: a's typed pointer replaces fn in the
	 * slot just read, written before anything else changes so that a
	 * failed write stops with the state as found.
	 */
	if ((status = lm_mem_write(sp - 2, typed_pointer(a))) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the push of *BOOLE's first operand stopped");
	vm->state.sp = sp - 2;
	vm->state.t = typed_pointer(b);
	if (cls == NUM_WRONG && a_decides)
		return arith_trap(vm, in,
		    "12374 ARGTYP (FIXNUM BIGNUM) PP 1 XBOOLE1", ops, 3);
	vm->state.sp--;
	if (cls == NUM_WRONG)
		return arith_trap_m1(vm, in,
		    "12376 ARGTYP (FIXNUM BIGNUM) M-T 2 XBOOLE2", ops, 3,
		    lm_q_fixnum_value(a));
	vm->state.t = fix_word(LM_DTP_FIX, alu_boole(lm_q_pointer(fn) & BOOLE_FN_MASK,
	    (uint32_t)lm_q_fixnum_value(a), (uint32_t)lm_q_fixnum_value(b)));
	return lm_t0_deliver(vm, in);
}

/* The 32-bit word u rotated right by n places, n below 32. */
static uint32_t
rotate_right(uint32_t u, uint32_t n)
{
	return n == 0 ? u : (u >> n) | (u << (32u - n));
}

/*
 * %LOGLDB (18.A8): the word at sp, of any type, ppss below it. The byte is
 * the 32-bit pointer u rotated right by p, its low s bits: above bit 24 it
 * reads zeros, and past bit 31 it wraps to u's low bits. A position above
 * 32 would make the microcode's rotation field reach other fields of its
 * built instruction, which no source defines: the runtime stops (FQ2).
 */
bool
lm_t0_op_logldb(lm_t *vm, const insn_t *in)
{
	lm_q_t spec, word;
	uint32_t u, s, p;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &word) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -1, &spec))
		return false;
	const lm_q_t ops[2] = {spec, word};
	u = lm_q_pointer(word);
	s = lm_q_pointer(spec) & BYTE_SIZE_MASK;
	p = (lm_q_pointer(spec) >> BYTE_POS_SHIFT) & LOGBYTE_POS_MASK;
	if (!fixnum_word(spec) || s > POINTER_BITS) {
		vm->state.sp--;
		return arith_trap_m1(vm, in, fixnum_word(spec) ?
		    "6731 ARGTYP FIXNUM-FIELD PP 0" : "6726 ARGTYP FIXNUM PP 0",
		    ops, 2, (int32_t)u);
	}
	if (s != 0 && p > LOGLDB_POS_LIMIT)
		return arith_stop(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%LOGLDB at a position above 32 (bits 6-11 of the first "
		    "operand): the CADR's result is unverified (instruction "
		    "contract 18.A12 FQ2)", ops, 2);
	vm->state.sp -= 2;
	vm->state.t = fix_word(LM_DTP_FIX, s == 0 ? 0 :
	    rotate_right(u, p % 32u) & ((UINT32_C(1) << s) - 1));
	return lm_t0_deliver(vm, in);
}

/*
 * %LOGDPB (18.A8): the word at sp, ppss below it, the value below that.
 * Neither the word nor ppss is checked; the value goes through
 * TRAP-UNLESS-FIXNUM with the other two popped. Bits p to
 * min(p + s, 25) - 1 of the word's pointer take the value's low bits; the
 * word keeps its data type, so the result need not be a fixnum.
 */
bool
lm_t0_op_logdpb(lm_t *vm, const insn_t *in)
{
	lm_q_t value, spec, word, result;
	uint32_t s, p, mask;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &word) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -1, &spec) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, -2, &value))
		return false;
	const lm_q_t ops[3] = {value, spec, word};
	if (!fixnum_word(value)) {
		vm->state.sp -= 2;
		return arith_trap(vm, in, "7101 ARGTYP FIXNUM PP 0", ops, 3);
	}
	s = lm_q_pointer(spec) & BYTE_SIZE_MASK;
	p = (lm_q_pointer(spec) >> BYTE_POS_SHIFT) & LOGBYTE_POS_MASK;
	result = typed_pointer(word);
	if (s != 0 && p < POINTER_BITS) {
		const uint32_t width = (p + s > POINTER_BITS ? POINTER_BITS : p + s) - p;

		mask = ((UINT32_C(1) << width) - 1) << p;
		result = (result & ~mask) | ((lm_q_pointer(value) << p) & mask);
	}
	vm->state.sp -= 3;
	vm->state.t = result;
	return lm_t0_deliver(vm, in);
}
