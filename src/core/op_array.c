/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The array element reads and stores of one to three dimensions, the
 * array leader and the instance slot accessors of
 * docs/instruction-contract.md sections 16 and 18 part B, in their MISC,
 * AREFI-NEW and old AREFI misc forms, LENGTH's array case (16.5 step 5),
 * the string operands and element reads of %STRING-EQUAL (17.6), the
 * header decodes of ARRAY-LENGTH and NAMED-STRUCTURE-P (19.5, 19.6),
 * whose rows are op_store.c's, and AP-1's element locative (20.6).
 * Section numbers below are the contract's.
 *
 * Every row reads its array through one of three header decodes: the
 * one-dimensional decode (decode_1, 16.7: the rank-1 element rows), the
 * multi-dimensional decode (decode_n, 18.B3: the rank-2 and rank-3 rows)
 * or the general header read (gahdr, 16.7: the leader rows, LENGTH, and
 * decode_n's first step). A displaced array's data is found by the
 * displaced setup, and an indirect array's by the walk of 18.B4. An
 * element is then read (16.8) or stored (18.B2) by the named array's
 * type; a leader slot or an instance slot by a TRANSPORT read.
 *
 * Outcomes. A trap leaves the state the contract gives at the trap
 * (16.12, 18.B6) and stops, the error handler (S3) not existing yet; the
 * continuation's live values (M-A, M-B, M-E, M-Q, M-S ...) are host
 * locals here, as in op_list.c (TODO.md). A stop of 16.13 or 18.B7 (a
 * float or complex element, a non-header under GAHDR, a write test that
 * would copy, the indirect walk's bounds, traps and halts) restores sp
 * and t to the instruction's start, the only state these rows change
 * before their last step; the stops of section 1 (a funnel status on any
 * other access) leave the state as far as the instruction got.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/objects_table.h"
#include "lm/word.h"

#include "interp_internal.h"

/* sp and t at the instruction's start (or LENGTH's call), for 16.13. */
typedef struct start {
	lm_vaddr_t sp;
	lm_q_t     t;
} start_t;

/*
 * What a header decode leaves (16.7, 18.B3): M-B's header, L, M-E, M-S
 * and, for the element rows, M-Q.
 */
typedef struct array {
	lm_q_t     h; /* the header word */
	lm_vaddr_t l; /* its location */
	lm_vaddr_t e; /* where the data (or the displacement words) begin */
	uint32_t   s; /* the index length */
	uint32_t   q; /* the element index, which an indirect offset moves */
} array_t;

/*
 * The trap entries and the operand order of an element row (16.9,
 * 18.B3). index is the MISC index check, used only at rank 1 (the rank-2
 * and rank-3 rows check their subscripts in decode_n); NULL means the
 * index is the immediate k (AREFI-NEW, old AREFI). A value_below row (AS)
 * finds its value under the array and pops it only at the store (18.B3
 * MISC AS-1 step 3); the other store rows (SET) pop it into t first.
 * %STRING-EQUAL's element read (17.6) has no continuation: a TRANS-TRAP
 * on a Q element and a bad array type stop there instead of trapping.
 */
typedef struct ar_row {
	const char *index;
	const char *subscript;
	const char *bad_type;
	bool        common_lisp;     /* the COMMON-LISP column of 16.8 */
	bool        value_below;
	bool        no_continuation; /* %STRING-EQUAL's read (17.6) */
} ar_row_t;

static const ar_row_t MISC_AR_1 = {
	.index = "10275 ARGTYP FIXNUM PP 1 XAR-1",
	.subscript = "10277 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10300 BAD-ARRAY-TYPE M-B",
};
static const ar_row_t MISC_COMMON_LISP_AR_1 = {
	.index = "10303 ARGTYP FIXNUM PP 1 XCOMMON-LISP-AR-1",
	.subscript = "10305 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10306 BAD-ARRAY-TYPE M-B",
	.common_lisp = true,
};
static const ar_row_t AREFI_AR_1 = {
	.subscript = "10431 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10300 BAD-ARRAY-TYPE M-B",
};
static const ar_row_t AREFI_COMMON_LISP_AR_1 = {
	.subscript = "10436 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10306 BAD-ARRAY-TYPE M-B",
	.common_lisp = true,
};
/* AR-2 and AR-3 return into XCOMMON-LISP-AR-1-X and take its entries. */
static const ar_row_t MISC_AR_N = {
	.subscript = "10305 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10306 BAD-ARRAY-TYPE M-B",
	.common_lisp = true,
};
/* AP-1 (20.6): its element is never read, so it has no bad-type entry. */
static const ar_row_t MISC_AP_1 = {
	.index = "10326 ARGTYP FIXNUM PP 1 XAP-1",
	.subscript = "10330 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
};
#define AP_1_NUMERIC "10333 NUMBER-ARRAY-NOT-ALLOWED M-A"
/* SET-AR-1 (its index entry), SET-AR-2 and SET-AR-3 (18.B3). */
static const ar_row_t MISC_SET_AR = {
	.index = "10314 ARGTYP FIXNUM PP 1 XSET-AR-1",
	.subscript = "10316 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10317 BAD-ARRAY-TYPE M-B",
};
static const ar_row_t AREFI_SET_AR_1 = {
	.subscript = "10431 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10317 BAD-ARRAY-TYPE M-B",
};
/* AS-1 (its index entry), AS-2 and AS-3 (18.B3). */
static const ar_row_t MISC_AS = {
	.index = "10321 ARGTYP FIXNUM PP 1 XAS-1",
	.subscript = "10323 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10324 BAD-ARRAY-TYPE M-B",
	.value_below = true,
};
/* MISC AS-1 in the old AREFI form, misc 64-79 (18.B3). */
static const ar_row_t OLD_AREFI_AS_1 = {
	.subscript = "10364 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A",
	.bad_type = "10324 BAD-ARRAY-TYPE M-B",
	.value_below = true,
};

/* The rank traps (18.B3 step 3) and subscript checks (step 4) by rank. */
static const char *const RANK_TRAP[4] = {
	[2] = "10562 ARRAY-NUMBER-DIMENSIONS M-D 2 M-A ARRAY-DECODE-2-NEW-ARRAY-RESTART",
	[3] = "10625 ARRAY-NUMBER-DIMENSIONS M-D 3 M-A ARRAY-DECODE-3-NEW-ARRAY-RESTART",
};
static const char *const SUBSCRIPT_TYPE_TRAP[4][3] = {
	[2] = {"10563 ARGTYP FIXNUM M-Q 1 ARRAY-DECODE-2-ERROR-RESTART AR-2",
	    "10564 ARGTYP FIXNUM M-J 2 ARRAY-DECODE-2-ERROR-RESTART AR-2"},
	[3] = {"10626 ARGTYP FIXNUM M-Q 1 ARRAY-DECODE-3-ERROR-RESTART AR-3",
	    "10627 ARGTYP FIXNUM M-J 2 ARRAY-DECODE-3-ERROR-RESTART AR-3",
	    "10630 ARGTYP FIXNUM M-I 3 ARRAY-DECODE-3-ERROR-RESTART AR-3"},
};

#define STORE_NOT_FIXNUM "11640 ARGTYP FIXNUM M-T 0"

/*
 * The indirect walk's bounds (18.B4): an index or length of 2^25 or
 * more, an offset of 2^24 or more (negative), and 2^24 links.
 */
#define WALK_LIMIT  (LM_Q_POINTER_MASK + 1u)
#define WALK_OFFSET (1u << 24)
#define WALK_LINKS  (1u << 24)
/*
 * The AR-1 column, read by %STRING-EQUAL with no index check (17.6). It
 * names no trap entries: read_element must test no_continuation before
 * using bad_type, and never reach subscript (decode_1's) for it.
 */
static const ar_row_t STRING_EQUAL_READ = {.no_continuation = true};

/* The instance-type traps of the MISC and AREFI-NEW forms (16.11). */
#define MISC_NOT_INSTANCE  "4074 ARGTYP INSTANCE PP 0 XINSTANCE-LOC %INSTANCE-LOC"
#define AREFI_NOT_INSTANCE "10410 ARGTYP INSTANCE PP 0 XINSTANCE-LOC %INSTANCE-LOC"

/*
 * The header bits the one-dimensional decode compares (16.7 step 3): the
 * long flag, the rank, the displaced bit and the data type.
 */
#define DECODE_MASK (LM_ARRAY_LONG_LENGTH_FLAG_MASK | \
	LM_ARRAY_NUMBER_DIMENSIONS_MASK | LM_ARRAY_DISPLACED_BIT_MASK | \
	LM_Q_DATA_TYPE_MASK)
#define RANK_1_HEADER (lm_q_make(0, LM_DTP_ARRAY_HEADER, \
	1u << LM_ARRAY_NUMBER_DIMENSIONS_POS))

/* HALF-FIX's sign extension of a 16-bit byte into the pointer (16.8). */
#define HALF_FIX_SIGN 0x8000u
#define HALF_FIX_HIGH 0x1FF0000u

static start_t
start_of(const lm_t *vm)
{
	return (start_t){vm->state.sp, vm->state.t};
}

/* A stop of 16.13: sp and t as at the start. */
static bool
stop_at_start(lm_t *vm, const insn_t *in, const start_t *s, lm_run_t reason,
    const char *what, uint32_t address)
{
	vm->state.sp = s->sp;
	vm->state.t = s->t;
	return lm_t0_stop_at(vm, in, reason, what, NULL, address);
}

/* The same for a funnel status, with the funnel's report. */
static bool
mem_stop_at_start(lm_t *vm, const insn_t *in, const start_t *s,
    lm_mem_status_t status, const char *what)
{
	vm->state.sp = s->sp;
	vm->state.t = s->t;
	return lm_t0_mem_stop(vm, in, status, what);
}

/*
 * base + delta as a 25-bit pointer (16.2); a result outside 0 to 2^25 - 1
 * stops (section 1).
 */
static bool
address_at(lm_t *vm, const insn_t *in, uint32_t base, int64_t delta,
    lm_vaddr_t *va)
{
	int64_t a = (int64_t)base + delta;

	if (a < 0 || a > (int64_t)LM_Q_POINTER_MASK)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "an address does not fit in the 25-bit pointer", NULL, base);
	*va = (lm_vaddr_t)a;
	return true;
}

/* A raw read (16.2); a funnel status stops (section 1). */
static bool
raw_read(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t status = lm_mem_read(va, q);

	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "an array or instance read stopped");
}

/*
 * A typed read of a header or of a displaced array's descriptor words
 * (16.2): a TRANS-TRAP outcome runs 4.1's protocol with t unchanged, the
 * continuation of 18.B5.
 */
static bool
structure_read(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t *q, lm_vaddr_t *where)
{
	return lm_t0_read_typed(vm, in, va, kind, vm->state.t, q, where);
}

/*
 * The raw write after the write test of the SET forms (16.10, 16.11),
 * with the allocator's extra-PDL barrier. A write test the funnel leaves
 * open (LM_MEM_UNIMPLEMENTED, a stack closure) is a stop of 16.13; any
 * other status is section 1's.
 */
static bool
tested_store(lm_t *vm, const insn_t *in, const start_t *s, lm_vaddr_t va,
    lm_q_t word)
{
	lm_mem_status_t status = lm_t0_write_tested_status(vm, in, va, word);

	if (status == LM_MEM_OK)
		return true;
	if (status == LM_MEM_UNIMPLEMENTED)
		return mem_stop_at_start(vm, in, s, status,
		    "a write test that would copy (instruction contract 16.13)");
	return lm_t0_mem_stop(vm, in, status, "an array or instance store stopped");
}

/* TRAP-UNLESS-FIXNUM (13.3): a fixnum or a character passes. */
static bool
fixnum_word(lm_q_t q)
{
	return lm_q_data_type(q) == LM_DTP_FIX ||
	    lm_q_data_type(q) == LM_DTP_CHARACTER;
}

/*
 * The index at sp must pass TRAP-UNLESS-FIXNUM, else `entry` traps with
 * nothing popped; then it is popped and *q is its pointer (16.9, 16.10).
 */
static bool
pop_fixnum_index(lm_t *vm, const insn_t *in, const char *entry, uint32_t *q)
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

/*
 * GAHDR from its step 2 (16.7) on the header ar->h read at ar->l: a word
 * other than a header halts (ILLOP), which the runtime reports as a stop
 * at the start naming `section`; else E and S by step 3, the long length
 * read raw.
 */
static bool
gahdr_layout(lm_t *vm, const insn_t *in, const start_t *s, const char *halt,
    array_t *ar)
{
	unsigned rank;
	lm_q_t len;

	if (lm_q_data_type(ar->h) != LM_DTP_ARRAY_HEADER)
		return stop_at_start(vm, in, s, LM_STOP_HALT, halt, ar->l);
	rank = LM_FIELD_GET(ar->h, ARRAY_NUMBER_DIMENSIONS);
	ar->s = LM_FIELD_GET(ar->h, ARRAY_INDEX_LENGTH_IF_SHORT);
	if (!address_at(vm, in, ar->l, rank == 0 ? 1 : rank, &ar->e))
		return false;
	if (ar->h & LM_ARRAY_LONG_LENGTH_FLAG_MASK) {
		lm_vaddr_t va;

		if (!address_at(vm, in, ar->l, 1, &va) || !raw_read(vm, in, va, &len) ||
		    !address_at(vm, in, ar->e, 1, &ar->e))
			return false;
		ar->s = lm_q_pointer(len);
	}
	return true;
}

/*
 * The general header read GAHDR (16.7) of the array a: the type check
 * (trap 10767), the TRANSPORT-HEADER read, then gahdr_layout.
 */
static bool
gahdr(lm_t *vm, const insn_t *in, const start_t *s, lm_q_t a, array_t *ar)
{
	if (lm_q_data_type(a) != LM_DTP_ARRAY_POINTER &&
	    lm_q_data_type(a) != LM_DTP_STACK_GROUP)
		return lm_t0_trap(vm, in, "10767 ARGTYP ARRAY M-A NIL GAHDR",
		    typed_pointer(a));
	return structure_read(vm, in, lm_q_pointer(a), LM_KIND_TRANSPORT_HEADER,
	    &ar->h, &ar->l) &&
	    gahdr_layout(vm, in, s,
	    "GAHDR read a word that is not an array header (ILLOP; instruction contract 16.7)",
	    ar);
}

/*
 * A typed read inside the indirect walk. The CADR would take a TRANS-TRAP
 * here with the walk's saved words on the stack; the runtime stops
 * instead (18.B4, 18.B9 BQ5), as for any other trap in the walk.
 */
static bool
walk_read(lm_t *vm, const insn_t *in, const start_t *s, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t *q, lm_vaddr_t *where)
{
	lm_mem_status_t status = lm_mem_read_typed(va, kind, q, where);

	if (status == LM_MEM_OK)
		return true;
	if (status == LM_MEM_TRAP)
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "a TRANS-TRAP inside the indirect-array walk (instruction contract 18.B4, 18.B9 BQ5)",
		    va);
	return lm_t0_mem_stop(vm, in, status, "an indirect-array read stopped");
}

/*
 * Step 1 of the walk (18.B4): when bit 0 of hb is set, the offset at
 * eb + 2 moves both the length and the index.
 */
static bool
walk_offset(lm_t *vm, const insn_t *in, const start_t *s, lm_q_t hb,
    lm_vaddr_t eb, uint32_t *length, uint32_t *q)
{
	lm_vaddr_t va;
	lm_q_t off;
	uint32_t d;

	if ((hb & 1u) == 0)
		return true;
	if (!address_at(vm, in, eb, 2, &va) ||
	    !walk_read(vm, in, s, va, LM_KIND_TRANSPORT, &off, NULL))
		return false;
	if (!fixnum_word(off))
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "an indirect array's offset is not a fixnum: the CADR traps 11313 inside the walk (instruction contract 18.B4, 18.B9 BQ5)",
		    va);
	d = lm_q_pointer(off);
	if (d >= WALK_OFFSET)
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "an indirect array's offset is negative (instruction contract 18.B4, 18.B9 BQ5)",
		    va);
	*length += d;
	*q += d;
	if (*length >= WALK_LIMIT || *q >= WALK_LIMIT)
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "an indirect array's offset index or length reaches 2^25 (instruction contract 18.B4)",
		    va);
	return true;
}

/*
 * The indirect walk (18.B4), from the displaced setup of the array ar
 * names: x the array pointer read at E, found at eb, and ar->s the length
 * read at E + 1. It leaves the target's data address in ar->e and the
 * offset index and controlling length in ar->q and ar->s; ar->h stays the
 * named array's header, whose type the element access uses.
 */
static bool
indirect_walk(lm_t *vm, const insn_t *in, const start_t *s, array_t *ar,
    lm_q_t x, lm_vaddr_t eb)
{
	unsigned o = LM_FIELD_GET(ar->h, ARRAY_TYPE_FIELD);
	lm_q_t hb = ar->h;

	for (uint32_t link = 0;; link++) {
		array_t target;
		uint32_t dl;
		lm_q_t w;
		lm_vaddr_t va;

		if (link == WALK_LINKS)
			return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
			    "an indirect-array chain reaches 2^24 links (instruction contract 18.B4)",
			    ar->l);
		if (!walk_offset(vm, in, s, hb, eb, &ar->s, &ar->q))
			return false;
		dl = ar->s;
		if (!walk_read(vm, in, s, lm_q_pointer(x),
		    LM_KIND_TRANSPORT_HEADER, &target.h, &target.l) ||
		    !gahdr_layout(vm, in, s,
		    "the indirect-array walk read a word that is not an array header (ILLOP; instruction contract 18.B4)",
		    &target))
			return false;
		if (target.h & LM_ARRAY_DISPLACED_BIT_MASK) {
			if (!address_at(vm, in, target.e, 1, &va) || !raw_read(vm, in, va, &w))
				return false;
			target.s = lm_q_pointer(w);
		}
		/* Step 3: the smaller length when the types agree. */
		ar->s = LM_FIELD_GET(target.h, ARRAY_TYPE_FIELD) == o && dl >= target.s ?
		    target.s : dl;
		if (!(target.h & LM_ARRAY_DISPLACED_BIT_MASK)) {
			ar->e = target.e;
			return true;
		}
		if (!walk_read(vm, in, s, target.e, LM_KIND_TRANSPORT, &w, &eb))
			return false;
		if (lm_q_data_type(w) != LM_DTP_ARRAY_POINTER) {
			ar->e = lm_q_pointer(w);
			return true;
		}
		x = w;
		hb = target.h;
	}
}

/*
 * The displaced setup's reads (16.7): the length at E + 1 into ar->s and
 * the displacement word at E into *w, found at *where, both by TRANSPORT
 * (a TRANS-TRAP in either is 18.B5's).
 */
static bool
displaced_words(lm_t *vm, const insn_t *in, array_t *ar, lm_q_t *w,
    lm_vaddr_t *where)
{
	lm_vaddr_t va;
	lm_q_t len;

	if (!address_at(vm, in, ar->e, 1, &va) ||
	    !structure_read(vm, in, va, LM_KIND_TRANSPORT, &len, NULL) ||
	    !structure_read(vm, in, ar->e, LM_KIND_TRANSPORT, w, where))
		return false;
	ar->s = lm_q_pointer(len);
	return true;
}

/*
 * The displaced setup (16.7): the data begin where the displacement word
 * points; an array pointer there makes the array indirect (18.B4).
 */
static bool
displaced_setup(lm_t *vm, const insn_t *in, const start_t *s, array_t *ar)
{
	lm_vaddr_t where;
	lm_q_t w;

	if (!displaced_words(vm, in, ar, &w, &where))
		return false;
	if (lm_q_data_type(w) == LM_DTP_ARRAY_POINTER)
		return indirect_walk(vm, in, s, ar, w, where);
	ar->e = lm_q_pointer(w);
	return true;
}

/* The decode's last step (16.7 step 4, 18.B3 step 7): q below S. */
static bool
subscript_check(lm_t *vm, const insn_t *in, const ar_row_t *row,
    const array_t *ar)
{
	if (ar->q >= ar->s)
		return lm_t0_trap(vm, in, row->subscript, ar->q);
	return true;
}

/* The one-dimensional decode (16.7) of the array a for the index q. */
static bool
decode_1(lm_t *vm, const insn_t *in, const start_t *s, const ar_row_t *row,
    lm_q_t a, uint32_t q, array_t *ar)
{
	lm_q_t m, len;

	ar->q = q;
	if (lm_q_data_type(a) != LM_DTP_ARRAY_POINTER &&
	    lm_q_data_type(a) != LM_DTP_STACK_GROUP)
		return lm_t0_trap(vm, in,
		    "10456 ARGTYP ARRAY M-A 0 FALL-THROUGH AREF", a);
	if (!structure_read(vm, in, lm_q_pointer(a),
	    LM_KIND_TRANSPORT_HEADER, &ar->h, &ar->l) ||
	    !address_at(vm, in, ar->l, 1, &ar->e))
		return false;
	m = ar->h & DECODE_MASK;
	if (m == RANK_1_HEADER) {
		ar->s = LM_FIELD_GET(ar->h, ARRAY_INDEX_LENGTH_IF_SHORT);
	} else if (m == (RANK_1_HEADER | LM_ARRAY_LONG_LENGTH_FLAG_MASK)) {
		if (!raw_read(vm, in, ar->e, &len) ||
		    !address_at(vm, in, ar->l, 2, &ar->e))
			return false;
		ar->s = lm_q_pointer(len);
	} else if (lm_q_data_type(ar->h) != LM_DTP_ARRAY_HEADER) {
		return lm_t0_trap(vm, in, "10471 DATA-TYPE-SCREWUP ARRAY",
		    typed_pointer(ar->h));
	} else if (LM_FIELD_GET(ar->h, ARRAY_NUMBER_DIMENSIONS) != 1) {
		return lm_t0_trap(vm, in,
		    "10473 ARRAY-NUMBER-DIMENSIONS M-S 1 M-A ARRAY-DECODE-1-A",
		    LM_FIELD_GET(ar->h, ARRAY_NUMBER_DIMENSIONS));
	} else if (!displaced_setup(vm, in, s, ar)) {
		/* Rank 1 and a header: what differs is the displaced bit. */
		return false;
	}
	return subscript_check(vm, in, row, ar);
}

/*
 * The multi-dimensional decode (18.B3) for a row of rank 2 or 3: pop the
 * subscripts into M-Q, M-J, M-I by A-ARRAY-INDEX-ORDER, then the array;
 * GAHDR, the rank and subscript checks, the combined index, the displaced
 * setup and the subscript check.
 */
static bool
decode_n(lm_t *vm, const insn_t *in, const start_t *s, const ar_row_t *row,
    unsigned rank, array_t *ar)
{
	lm_q_t order, sub[3], reg[3], a, w;
	lm_mem_status_t status;
	lm_vaddr_t va;
	bool row_major;

	if (!vm->nil_known)
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "A-ARRAY-INDEX-ORDER is compared with NIL, which needs the boot contract (A-V-NIL; instruction contract 18.B3)",
		    0);
	status = lm_mem_read(LM_AVAR_ARRAY_INDEX_ORDER, &order);
	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "an A-memory read stopped");
	row_major = order != vm->nil;
	/* Step 1: sub[i] is subscript i + 1, the last at sp popped first. */
	for (unsigned i = rank; i-- > 0;) {
		if (!lm_t0_pop(vm, in, &sub[i]))
			return false;
	}
	for (unsigned i = 0; i < rank; i++)
		reg[i] = typed_pointer(row_major ? sub[rank - 1 - i] : sub[i]);
	if (!lm_t0_pop(vm, in, &a) || !gahdr(vm, in, s, typed_pointer(a), ar))
		return false;
	if (LM_FIELD_GET(ar->h, ARRAY_NUMBER_DIMENSIONS) != rank)
		return lm_t0_trap(vm, in, RANK_TRAP[rank],
		    LM_FIELD_GET(ar->h, ARRAY_NUMBER_DIMENSIONS));
	for (unsigned i = 0; i < rank; i++) {
		if (!fixnum_word(reg[i]))
			return lm_t0_trap(vm, in, SUBSCRIPT_TYPE_TRAP[rank][i], reg[i]);
	}
	/*
	 * Step 5, modulo 2^25 in unsigned arithmetic: M-I or M-J times the
	 * word at E - 1, plus the next register, then (rank 3) times the
	 * word at E - 2 plus M-Q.
	 */
	ar->q = lm_q_pointer(reg[rank - 1]);
	for (unsigned j = 1; j < rank; j++) {
		if (!address_at(vm, in, ar->e, -(int64_t)j, &va) ||
		    !raw_read(vm, in, va, &w))
			return false;
		ar->q = (ar->q * lm_q_pointer(w) + lm_q_pointer(reg[rank - 1 - j])) &
		    LM_Q_POINTER_MASK;
	}
	if ((ar->h & LM_ARRAY_DISPLACED_BIT_MASK) &&
	    !displaced_setup(vm, in, s, ar))
		return false;
	return subscript_check(vm, in, row, ar);
}

/*
 * A byte element (16.8, 18.B2): element q of b bits, n = 32 / b to a
 * word, the first in the low bits of the word w read raw at E + floor(q /
 * n); *va is that word's address, *shift the element's first bit, *mask
 * its bits in place. The widths are word.json's array_bits_per_element,
 * which 16.8 agrees with for these types.
 */
static bool
byte_word(lm_t *vm, const insn_t *in, const array_t *ar, unsigned type,
    lm_vaddr_t *va, lm_q_t *w, unsigned *shift, uint32_t *mask)
{
	unsigned b = lm_array_bits_per_element[type];
	unsigned n = 32u / b;

	*shift = (ar->q % n) * b;
	*mask = ((1u << b) - 1u) << *shift;
	return address_at(vm, in, ar->e, ar->q / n, va) &&
	    raw_read(vm, in, *va, w);
}

/* The byte element q of the decoded array into *byte (16.8). */
static bool
read_byte(lm_t *vm, const insn_t *in, const array_t *ar, unsigned type,
    uint32_t *byte)
{
	lm_vaddr_t va;
	lm_q_t w;
	unsigned shift;
	uint32_t mask;

	if (!byte_word(vm, in, ar, type, &va, &w, &shift, &mask))
		return false;
	*byte = (w & mask) >> shift;
	return true;
}

/* The element read of 16.8 into t: element ar->q of the decoded array. */
static bool
read_element(lm_t *vm, const insn_t *in, const start_t *s, const ar_row_t *row,
    const array_t *ar)
{
	uint32_t q = ar->q;
	unsigned type = LM_FIELD_GET(ar->h, ARRAY_TYPE_FIELD);
	uint32_t byte;
	lm_vaddr_t va;
	lm_q_t w;

	switch (type) {
	case LM_ART_1B:
	case LM_ART_2B:
	case LM_ART_4B:
	case LM_ART_8B:
	case LM_ART_16B:
	case LM_ART_FAT_STRING:
		if (!read_byte(vm, in, ar, type, &byte))
			return false;
		vm->state.t = lm_q_make(0, LM_DTP_FIX, byte);
		return true;
	case LM_ART_STRING:
		if (!read_byte(vm, in, ar, type, &byte))
			return false;
		vm->state.t = lm_q_make(0, row->common_lisp ? LM_DTP_CHARACTER :
		    LM_DTP_FIX, byte);
		return true;
	case LM_ART_HALF_FIX:
		if (!read_byte(vm, in, ar, type, &byte))
			return false;
		vm->state.t = lm_q_make(0, LM_DTP_FIX,
		    (byte & HALF_FIX_SIGN) != 0 ? HALF_FIX_HIGH | byte : byte);
		return true;
	case LM_ART_32B:
		if (!address_at(vm, in, ar->e, q, &va) || !raw_read(vm, in, va, &w))
			return false;
		vm->state.t = lm_q_make(0, LM_DTP_FIX, lm_q_pointer(w));
		return true;
	case LM_ART_Q:
	case LM_ART_Q_LIST:
	case LM_ART_STACK_GROUP_HEAD:
	case LM_ART_SPECIAL_PDL:
	case LM_ART_REG_PDL:
		if (!address_at(vm, in, ar->e, q, &va))
			return false;
		if (row->no_continuation) {
			if (!lm_t0_read_no_restart(vm, in, va, LM_KIND_TRANSPORT,
			    "a TRANS-TRAP in %STRING-EQUAL's element read has no continuation (instruction contract 17.6)",
			    &w))
				return false;
		} else if (!lm_t0_read_typed(vm, in, va, LM_KIND_TRANSPORT,
		    vm->state.t, &w, NULL)) {
			return false;
		}
		vm->state.t = typed_pointer(w);
		return true;
	case LM_ART_FLOAT:
	case LM_ART_FPS_FLOAT:
	case LM_ART_COMPLEX_FLOAT:
	case LM_ART_COMPLEX:
	case LM_ART_COMPLEX_FPS_FLOAT:
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "a float or complex array element needs S3.11 (instruction contract 16.13)",
		    type);
	default:
		/* ART-ERROR and the unused codes 20-31 */
		if (row->no_continuation)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a bad array type in %STRING-EQUAL reaches a trap with no error-table entry (instruction contract 17.6)",
			    NULL, type);
		return lm_t0_trap(vm, in, row->bad_type, lm_q_pointer(ar->h));
	}
}

/* A raw pop whose typed pointer becomes t: the SET forms' value (16.10). */
static bool
pop_into_t(lm_t *vm, const insn_t *in)
{
	lm_q_t v;

	if (!lm_t0_pop(vm, in, &v))
		return false;
	vm->state.t = typed_pointer(v);
	return true;
}

/* A raw write (18.B2); a funnel status stops (section 1). */
static bool
raw_write(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t status = lm_mem_write(va, q);

	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "an array store stopped");
}

/*
 * The byte store (18.B2, QSANUM): the raw read of the word, the value
 * check, the raw write of the word with the element's bits replaced by
 * the value's low bits and every other bit kept.
 */
static bool
store_byte(lm_t *vm, const insn_t *in, const array_t *ar, unsigned type)
{
	lm_q_t v = vm->state.t, w;
	lm_vaddr_t va;
	unsigned shift;
	uint32_t mask;

	if (!byte_word(vm, in, ar, type, &va, &w, &shift, &mask))
		return false;
	if (!fixnum_word(v))
		return lm_t0_trap(vm, in, STORE_NOT_FIXNUM, v);
	return raw_write(vm, in, va, (w & ~mask) | ((lm_q_pointer(v) << shift) & mask));
}

/* The store column of 18.B2: how an array type stores its element. */
typedef enum store_kind {
	STORE_BAD,    /* ART-ERROR and the unused codes: BAD-ARRAY-TYPE */
	STORE_NUMBER, /* the float and complex types: S3.11 */
	STORE_BYTE,   /* the byte types: QSANUM */
	STORE_32B,    /* raw write of the whole word */
	STORE_Q,      /* the whole word after the write test */
	STORE_Q_LIST, /* the slot's CDR code kept, after the write test */
} store_kind_t;

static store_kind_t
store_kind(unsigned type)
{
	switch (type) {
	case LM_ART_FLOAT:
	case LM_ART_FPS_FLOAT:
	case LM_ART_COMPLEX_FLOAT:
	case LM_ART_COMPLEX:
	case LM_ART_COMPLEX_FPS_FLOAT:
		return STORE_NUMBER;
	case LM_ART_1B:
	case LM_ART_2B:
	case LM_ART_4B:
	case LM_ART_8B:
	case LM_ART_STRING:
	case LM_ART_16B:
	case LM_ART_HALF_FIX:
	case LM_ART_FAT_STRING:
		return STORE_BYTE;
	case LM_ART_32B:
		return STORE_32B;
	case LM_ART_Q:
	case LM_ART_STACK_GROUP_HEAD:
	case LM_ART_SPECIAL_PDL:
	case LM_ART_REG_PDL:
		return STORE_Q;
	case LM_ART_Q_LIST:
		return STORE_Q_LIST;
	default:
		return STORE_BAD;
	}
}

/*
 * The element store of 18.B2 of the value v, t's typed pointer, as
 * element ar->q. A bad type traps first; then an AS row pops its value
 * into t (the store dispatch's next instruction, 18.B2), and the store
 * is the instruction's last memory access.
 */
static bool
store_element(lm_t *vm, const insn_t *in, const start_t *s, const ar_row_t *row,
    const array_t *ar)
{
	unsigned type = LM_FIELD_GET(ar->h, ARRAY_TYPE_FIELD);
	store_kind_t kind = store_kind(type);
	lm_vaddr_t va;
	lm_q_t w;

	if (kind == STORE_BAD)
		/* the value not popped */
		return lm_t0_trap(vm, in, row->bad_type, lm_q_pointer(ar->h));
	if (kind == STORE_NUMBER)
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "a float or complex array element store needs S3.11 (instruction contract 18.B7)",
		    type);
	if (row->value_below && !pop_into_t(vm, in))
		return false;
	switch (kind) {
	case STORE_BYTE:
		return store_byte(vm, in, ar, type);
	case STORE_32B:
		return address_at(vm, in, ar->e, ar->q, &va) &&
		    raw_write(vm, in, va, vm->state.t);
	case STORE_Q:
		return address_at(vm, in, ar->e, ar->q, &va) &&
		    tested_store(vm, in, s, va, vm->state.t);
	case STORE_Q_LIST:
		return address_at(vm, in, ar->e, ar->q, &va) &&
		    raw_read(vm, in, va, &w) &&
		    tested_store(vm, in, s, va,
		    (w & LM_Q_CDR_CODE_MASK) | vm->state.t);
	default:
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "an array store kind with no store", NULL, type);
	}
}

/*
 * The immediate index k: an AREFI-NEW instruction's (16.9), or bits 0-3
 * of an old AREFI misc number (18.B3).
 */
static uint32_t
immediate_k(const insn_t *in)
{
	return in->op.form == LM_FORM_AREFI ? arefi_k(&in->op) :
	    misc_arefi_k(&in->op);
}

/*
 * Pop the subscripts and the array of a row of rank `rank` and decode
 * them: rank 1 by 16.7 with the index popped through row->index's check
 * or the immediate k, ranks 2 and 3 by 18.B3.
 */
static bool
pop_and_decode(lm_t *vm, const insn_t *in, const start_t *s,
    const ar_row_t *row, unsigned rank, array_t *ar)
{
	uint32_t q;
	lm_q_t a;

	if (rank != 1)
		return decode_n(vm, in, s, row, rank, ar);
	if (row->index == NULL)
		q = immediate_k(in);
	else if (!pop_fixnum_index(vm, in, row->index, &q))
		return false;
	return lm_t0_pop(vm, in, &a) &&
	    decode_1(vm, in, s, row, typed_pointer(a), q, ar);
}

/* The element reads (16.9, 18.B3): decode, read into t, deliver. */
static bool
read_row(lm_t *vm, const insn_t *in, const ar_row_t *row, unsigned rank)
{
	start_t s = start_of(vm);
	array_t ar;

	return pop_and_decode(vm, in, &s, row, rank, &ar) &&
	    read_element(vm, in, &s, row, &ar) && lm_t0_deliver(vm, in);
}

/*
 * AP-1, MISC 385 (20.6): a locative to element q of a rank-1 array, by
 * the one-dimensional decode with the indirect walk; nothing is read at
 * the element. By SKIP-IF-NUMERIC-ARRAY on the named array's type: a Q
 * type gives the locative, a numeric type traps 10333 (ART-COMPLEX
 * included, its words boxed), and ART-ERROR and the unused types 20-31
 * reach a TRAP with no error-table entry, which stops (20.10 PQ4).
 */
bool
lm_t0_op_ap_1(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);
	array_t ar;
	lm_vaddr_t va;
	lm_q_t a;
	uint32_t q;
	unsigned type;

	if (!pop_fixnum_index(vm, in, MISC_AP_1.index, &q) ||
	    !lm_t0_pop(vm, in, &a))
		return false;
	a = typed_pointer(a);
	if (!decode_1(vm, in, &s, &MISC_AP_1, a, q, &ar))
		return false;
	type = LM_FIELD_GET(ar.h, ARRAY_TYPE_FIELD);
	switch (type) {
	case LM_ART_Q:
	case LM_ART_Q_LIST:
	case LM_ART_STACK_GROUP_HEAD:
	case LM_ART_SPECIAL_PDL:
	case LM_ART_REG_PDL:
		if (!address_at(vm, in, ar.e, ar.q, &va))
			return false;
		vm->state.t = lm_q_make(0, LM_DTP_LOCATIVE, va);
		return lm_t0_deliver(vm, in);
	case LM_ART_1B:
	case LM_ART_2B:
	case LM_ART_4B:
	case LM_ART_8B:
	case LM_ART_16B:
	case LM_ART_32B:
	case LM_ART_STRING:
	case LM_ART_HALF_FIX:
	case LM_ART_FLOAT:
	case LM_ART_FPS_FLOAT:
	case LM_ART_FAT_STRING:
	case LM_ART_COMPLEX_FLOAT:
	case LM_ART_COMPLEX:
	case LM_ART_COMPLEX_FPS_FLOAT:
		return lm_t0_trap(vm, in, AP_1_NUMERIC, a);
	default:
		return stop_at_start(vm, in, &s, LM_STOP_UNIMPLEMENTED,
		    "AP-1 of ART-ERROR or an unused array type reaches a TRAP with no error-table entry (instruction contract 20.6, 20.10 PQ4)",
		    type);
	}
}

/*
 * The element stores (18.B3): a SET row pops its value into t first, an
 * AS row at the store; decode, store, deliver t.
 */
static bool
store_row(lm_t *vm, const insn_t *in, const ar_row_t *row, unsigned rank)
{
	start_t s = start_of(vm);
	array_t ar;

	return (row->value_below || pop_into_t(vm, in)) &&
	    pop_and_decode(vm, in, &s, row, rank, &ar) &&
	    store_element(vm, in, &s, row, &ar) && lm_t0_deliver(vm, in);
}

bool
lm_t0_op_ar_1(lm_t *vm, const insn_t *in)
{
	return read_row(vm, in, &MISC_AR_1, 1);
}

bool
lm_t0_op_common_lisp_ar_1(lm_t *vm, const insn_t *in)
{
	return read_row(vm, in, &MISC_COMMON_LISP_AR_1, 1);
}

bool
lm_t0_op_arefi_ar_1(lm_t *vm, const insn_t *in)
{
	return read_row(vm, in, &AREFI_AR_1, 1);
}

bool
lm_t0_op_arefi_common_lisp_ar_1(lm_t *vm, const insn_t *in)
{
	return read_row(vm, in, &AREFI_COMMON_LISP_AR_1, 1);
}

bool
lm_t0_op_ar_2(lm_t *vm, const insn_t *in)
{
	return read_row(vm, in, &MISC_AR_N, 2);
}

bool
lm_t0_op_ar_3(lm_t *vm, const insn_t *in)
{
	return read_row(vm, in, &MISC_AR_N, 3);
}

bool
lm_t0_op_set_ar_1(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &MISC_SET_AR, 1);
}

bool
lm_t0_op_set_ar_2(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &MISC_SET_AR, 2);
}

bool
lm_t0_op_set_ar_3(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &MISC_SET_AR, 3);
}

bool
lm_t0_op_as_1(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &MISC_AS, 1);
}

bool
lm_t0_op_as_2(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &MISC_AS, 2);
}

bool
lm_t0_op_as_3(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &MISC_AS, 3);
}

bool
lm_t0_op_arefi_set_ar_1(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &AREFI_SET_AR_1, 1);
}

bool
lm_t0_op_old_arefi_as_1(lm_t *vm, const insn_t *in)
{
	return store_row(vm, in, &OLD_AREFI_AS_1, 1);
}

/* The leader address (16.10) of element q of the array GAHDR read. */
static bool
leader_slot(lm_t *vm, const insn_t *in, const array_t *ar, uint32_t q,
    lm_vaddr_t *slot)
{
	lm_vaddr_t va;
	lm_q_t len;

	if (!(ar->h & LM_ARRAY_LEADER_BIT_MASK))
		return lm_t0_trap(vm, in, "12121 ARRAY-HAS-NO-LEADER M-A XFLAD1-RESTART",
		    ar->l);
	if (!address_at(vm, in, ar->l, -1, &va) || !raw_read(vm, in, va, &len))
		return false;
	if (q >= LM_FIELD_GET(len, ARRAY_LEADER_LENGTH))
		return lm_t0_trap(vm, in, "12125 SUBSCRIPT-OOB M-Q RMD XFLAD1-A", q);
	return address_at(vm, in, ar->l, -(int64_t)q - 2, slot);
}

/* Pop the array, GAHDR, the leader address of element q (16.10). */
static bool
pop_leader_slot(lm_t *vm, const insn_t *in, const start_t *s, uint32_t q,
    lm_vaddr_t *slot)
{
	lm_q_t a;
	array_t ar;

	return lm_t0_pop(vm, in, &a) && gahdr(vm, in, s, typed_pointer(a), &ar) &&
	    leader_slot(vm, in, &ar, q, slot);
}

/* The leader read: TRANSPORT at the slot into t, deliver (16.10). */
static bool
read_leader(lm_t *vm, const insn_t *in, const start_t *s, uint32_t q)
{
	lm_vaddr_t slot;
	lm_q_t w;

	if (!pop_leader_slot(vm, in, s, q, &slot) ||
	    !lm_t0_read_typed(vm, in, slot, LM_KIND_TRANSPORT, vm->state.t, &w,
	    NULL))
		return false;
	vm->state.t = typed_pointer(w);
	return lm_t0_deliver(vm, in);
}

/*
 * The leader store of t, which holds the value: the whole word with CDR
 * code 0, after the write test, the slot not read first (16.10).
 */
static bool
write_leader(lm_t *vm, const insn_t *in, const start_t *s, uint32_t q)
{
	lm_vaddr_t slot;

	return pop_leader_slot(vm, in, s, q, &slot) &&
	    tested_store(vm, in, s, slot, typed_pointer(vm->state.t)) &&
	    lm_t0_deliver(vm, in);
}

#define LEADER_INDEX "12115 ARGTYP FIXNUM PP 1"

bool
lm_t0_op_array_leader(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);
	uint32_t q;

	return pop_fixnum_index(vm, in, LEADER_INDEX, &q) &&
	    read_leader(vm, in, &s, q);
}

bool
lm_t0_op_set_array_leader(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);
	uint32_t q;

	return pop_into_t(vm, in) &&
	    pop_fixnum_index(vm, in, LEADER_INDEX, &q) &&
	    write_leader(vm, in, &s, q);
}

/*
 * AP-LEADER, MISC 388 (21.5): ARRAY-LEADER's index check, pops, GAHDR
 * and leader address (16.10); t := a locative to the slot, which is not
 * read.
 */
bool
lm_t0_op_ap_leader(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);
	lm_vaddr_t slot;
	uint32_t q;

	if (!pop_fixnum_index(vm, in, LEADER_INDEX, &q) ||
	    !pop_leader_slot(vm, in, &s, q, &slot))
		return false;
	vm->state.t = lm_q_make(0, LM_DTP_LOCATIVE, slot);
	return lm_t0_deliver(vm, in);
}

bool
lm_t0_op_arefi_array_leader(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);

	return read_leader(vm, in, &s, arefi_k(&in->op));
}

bool
lm_t0_op_arefi_set_array_leader(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);

	return pop_into_t(vm, in) && write_leader(vm, in, &s, arefi_k(&in->op));
}

/*
 * The word at sp must be an instance, else `entry` traps with it not
 * popped; then it is popped into *inst (16.11).
 */
static bool
pop_instance(lm_t *vm, const insn_t *in, const char *entry, lm_q_t *inst)
{
	lm_q_t x;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &x))
		return false;
	if (lm_q_data_type(x) != LM_DTP_INSTANCE)
		return lm_t0_trap(vm, in, entry, typed_pointer(x));
	vm->state.sp--;
	*inst = typed_pointer(x);
	return true;
}

/*
 * The slot locative (16.11) of slot i of the instance inst, into *loc.
 * Sets t (M-T) to the instance with the header's location as pointer.
 */
static bool
slot_locative(lm_t *vm, const insn_t *in, lm_q_t inst, uint32_t i,
    lm_q_t *loc)
{
	lm_q_t h, size;
	lm_vaddr_t l, va;

	if (!structure_read(vm, in, lm_q_pointer(inst),
	    LM_KIND_TRANSPORT_HEADER, &h, &l))
		return false;
	if (lm_q_data_type(h) != LM_DTP_INSTANCE_HEADER)
		return lm_t0_trap(vm, in, "4101 DATA-TYPE-SCREWUP DTP-INSTANCE-HEADER",
		    typed_pointer(h));
	vm->state.t = lm_q_make(0, lm_q_data_type(inst), l);
	if (!address_at(vm, in, lm_q_pointer(h), LM_OBJ_INSTANCE_SIZE_WORD, &va) ||
	    !raw_read(vm, in, va, &size))
		return false;
	if (i == 0)
		return lm_t0_trap(vm, in, "4105 ARGTYP PLUSP M-1 1 NIL %INSTANCE-LOC", i);
	if (i >= lm_q_pointer(size))
		return lm_t0_trap(vm, in,
		    "4107 SUBSCRIPT-OOB M-1 M-2 XINSTANCE-LOC-RESTART M-T", i);
	if (!address_at(vm, in, l, i, &va))
		return false;
	*loc = lm_q_make(0, LM_DTP_LOCATIVE, va);
	return true;
}

/*
 * The slot read: pop the instance (entry its type trap), the locative,
 * TRANSPORT at it into t, deliver (16.11). t at a transport trap is the
 * locative, which the microcode reads from M-T.
 */
static bool
read_slot(lm_t *vm, const insn_t *in, const char *entry, uint32_t i)
{
	lm_q_t inst, loc, w;

	if (!pop_instance(vm, in, entry, &inst) ||
	    !slot_locative(vm, in, inst, i, &loc) ||
	    !lm_t0_read_typed(vm, in, lm_q_pointer(loc), LM_KIND_TRANSPORT, loc,
	    &w, NULL))
		return false;
	vm->state.t = typed_pointer(w);
	return lm_t0_deliver(vm, in);
}

bool
lm_t0_op_instance_ref(lm_t *vm, const insn_t *in)
{
	lm_q_t x;

	return lm_t0_pop(vm, in, &x) &&
	    read_slot(vm, in, MISC_NOT_INSTANCE, lm_q_pointer(x));
}

bool
lm_t0_op_arefi_instance_ref(lm_t *vm, const insn_t *in)
{
	return read_slot(vm, in, AREFI_NOT_INSTANCE, arefi_k(&in->op) + 1);
}

/*
 * MISC SET-%INSTANCE-REF (16.11): the value's typed pointer is stored by
 * the typed write of kind TRANSPORT-WRITE, which keeps the slot's CDR
 * code. The write is made as its parts, as op_bind.c's are: the
 * TRANSPORT-WRITE read of the slot (so a TRANS-TRAP on it runs 4.1's
 * protocol, t the locative), then the raw write after the write test of
 * the merged word where the read ended.
 */
bool
lm_t0_op_set_instance_ref(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);
	lm_q_t v, x, inst, loc, old;
	lm_vaddr_t where;

	if (!lm_t0_pop(vm, in, &v) || !lm_t0_pop(vm, in, &x) ||
	    !pop_instance(vm, in, MISC_NOT_INSTANCE, &inst) ||
	    !slot_locative(vm, in, inst, lm_q_pointer(x), &loc) ||
	    !lm_t0_read_typed(vm, in, lm_q_pointer(loc), LM_KIND_TRANSPORT_WRITE,
	    loc, &old, &where) ||
	    !tested_store(vm, in, &s, where,
	    (old & LM_Q_CDR_CODE_MASK) | typed_pointer(v)))
		return false;
	vm->state.t = typed_pointer(v);
	return lm_t0_deliver(vm, in);
}

/*
 * AREFI-NEW SET-%INSTANCE-REF (16.11): the value is written whole with
 * CDR code 0 after the write test, the slot not read first.
 */
bool
lm_t0_op_arefi_set_instance_ref(lm_t *vm, const insn_t *in)
{
	start_t s = start_of(vm);
	lm_q_t v, inst, loc;

	if (!lm_t0_pop(vm, in, &v) ||
	    !pop_instance(vm, in, AREFI_NOT_INSTANCE, &inst) ||
	    !slot_locative(vm, in, inst, arefi_k(&in->op) + 1, &loc) ||
	    !tested_store(vm, in, &s, lm_q_pointer(loc), typed_pointer(v)))
		return false;
	vm->state.t = typed_pointer(v);
	return lm_t0_deliver(vm, in);
}

/*
 * The index length of the array GAHDR read (ARRAY-LENGTH, 19.6): S, or
 * for a displaced array the length word at E + 1, read raw, into *out as
 * a fixnum.
 */
static bool
index_length(lm_t *vm, const insn_t *in, const array_t *ar, lm_q_t *out)
{
	lm_vaddr_t va;
	lm_q_t q;

	if (!(ar->h & LM_ARRAY_DISPLACED_BIT_MASK)) {
		*out = lm_q_make(0, LM_DTP_FIX, ar->s);
		return true;
	}
	if (!address_at(vm, in, ar->e, 1, &va) || !raw_read(vm, in, va, &q))
		return false;
	*out = lm_q_make(0, LM_DTP_FIX, lm_q_pointer(q));
	return true;
}

/*
 * The active length of the array GAHDR read (16.5 step 5, ARRAY-ACTIVE-
 * LENGTH): the fill pointer when the leader's word 0 is a fixnum, else
 * the index length, into *out as a fixnum.
 */
static bool
active_length(lm_t *vm, const insn_t *in, const array_t *ar, lm_q_t *out)
{
	lm_vaddr_t va;
	lm_q_t q;

	if (ar->h & LM_ARRAY_LEADER_BIT_MASK) {
		if (!address_at(vm, in, ar->l, -2, &va) || !raw_read(vm, in, va, &q))
			return false;
		if (lm_q_data_type(q) == LM_DTP_FIX) {
			*out = lm_q_make(0, LM_DTP_FIX, lm_q_pointer(q));
			return true;
		}
	}
	return index_length(vm, in, ar, out);
}

/*
 * LENGTH of an array (16.5 step 5), the hook interp_internal.h declares:
 * GAHDR on `word`, which LENGTH has pushed back and popped again, and its
 * active length. It fails after a guest trap (a TRANS-TRAP in the header
 * read, 18.B5) or a stop; LENGTH keeps a trap's state and restores the
 * state at the instruction's start after a stop.
 */
bool
lm_t0_array_length(lm_t *vm, const insn_t *in, lm_q_t word, lm_q_t *out)
{
	start_t s = start_of(vm);
	array_t ar;

	return gahdr(vm, in, &s, typed_pointer(word), &ar) &&
	    active_length(vm, in, &ar, out);
}

/*
 * A string operand of %STRING-EQUAL (17.6 steps 3 and 4, or 6), the hook
 * interp_internal.h declares: GAHDR on `word` (trap 10767), its active
 * length, the rank check (`rank_trap`, whose argument is the rank), then
 * the data origin by the displaced setup of 16.7 for a displaced array,
 * whose indirect walk (18.B4) may move the start index q.
 */
bool
lm_t0_string_operand(lm_t *vm, const insn_t *in, lm_q_t word, uint32_t q,
    const char *rank_trap, string_operand_t *out)
{
	start_t s = start_of(vm);
	array_t ar;
	unsigned rank;

	if (!gahdr(vm, in, &s, typed_pointer(word), &ar) ||
	    !active_length(vm, in, &ar, &out->length))
		return false;
	rank = LM_FIELD_GET(ar.h, ARRAY_NUMBER_DIMENSIONS);
	if (rank != 1)
		return lm_t0_trap(vm, in, rank_trap, rank);
	ar.q = q;
	if ((ar.h & LM_ARRAY_DISPLACED_BIT_MASK) &&
	    !displaced_setup(vm, in, &s, &ar))
		return false;
	out->h = ar.h;
	out->e = ar.e;
	out->start = ar.q;
	return true;
}

/*
 * Element q of a string operand by the AR-1 column of 16.8, with no index
 * check (17.6 step 8), into *out; t is left as it was.
 */
bool
lm_t0_string_element(lm_t *vm, const insn_t *in, const string_operand_t *str,
    uint32_t q, lm_q_t *out)
{
	start_t s = start_of(vm);
	array_t ar = {.h = str->h, .e = str->e, .q = q};

	if (!read_element(vm, in, &s, &STRING_EQUAL_READ, &ar))
		return false;
	*out = vm->state.t;
	vm->state.t = s.t;
	return true;
}

/* ARRAY-LENGTH (19.6): GAHDR on `word` and its index length into *out. */
bool
lm_t0_array_index_length(lm_t *vm, const insn_t *in, lm_q_t word,
    lm_q_t *out)
{
	start_t s = start_of(vm);
	array_t ar;

	return gahdr(vm, in, &s, typed_pointer(word), &ar) &&
	    index_length(vm, in, &ar, out);
}

/*
 * GAHDR (16.7) on the array word a for the rows of other files, and, with
 * `displaced` and the header's displaced bit set, the displaced setup
 * without the indirect walk: an indirect array leaves out->indirect set
 * and out->e at its displacement words, for the caller to refuse.
 */
bool
lm_t0_gahdr(lm_t *vm, const insn_t *in, lm_q_t a, bool displaced,
    array_header_t *out)
{
	start_t s = start_of(vm);
	array_t ar = {0};
	lm_vaddr_t where;
	lm_q_t w;

	if (!gahdr(vm, in, &s, typed_pointer(a), &ar))
		return false;
	*out = (array_header_t){.h = ar.h, .l = ar.l, .e = ar.e, .s = ar.s};
	if (!displaced || !(ar.h & LM_ARRAY_DISPLACED_BIT_MASK))
		return true;
	if (!displaced_words(vm, in, &ar, &w, &where))
		return false;
	out->s = ar.s;
	if (lm_q_data_type(w) == LM_DTP_ARRAY_POINTER)
		out->indirect = true;
	else
		out->e = lm_q_pointer(w);
	return true;
}

/*
 * Element 0 of the array whose header h is at l, by the one-dimensional
 * decode entered at its step 2 with the rank forced to 1
 * (ARRAY-DECODE-1-FORCE-A-Q, 19.5 step 4): E past the dimension words,
 * then 16.7 step 3 on h with its rank field 1, without a subscript check.
 * *e is element 0's address (an indirect walk, 18.B4, moves it by its
 * offset), and *present false when the index length is 0.
 */
static bool
element_0(lm_t *vm, const insn_t *in, const start_t *s, lm_q_t h,
    lm_vaddr_t l, bool *present, lm_vaddr_t *e)
{
	unsigned rank = LM_FIELD_GET(h, ARRAY_NUMBER_DIMENSIONS);
	lm_q_t m = ((h & ~LM_ARRAY_NUMBER_DIMENSIONS_MASK) |
	    (1u << LM_ARRAY_NUMBER_DIMENSIONS_POS)) & DECODE_MASK;
	array_t ar = {.h = h, .l = l, .q = 0};
	lm_vaddr_t va;
	lm_q_t len;

	if (!address_at(vm, in, l, rank == 0 ? 1 : rank, &ar.e))
		return false;
	if (m == RANK_1_HEADER) {
		ar.s = LM_FIELD_GET(h, ARRAY_INDEX_LENGTH_IF_SHORT);
	} else if (m == (RANK_1_HEADER | LM_ARRAY_LONG_LENGTH_FLAG_MASK)) {
		if (!address_at(vm, in, l, 1, &va) || !raw_read(vm, in, va, &len) ||
		    !address_at(vm, in, ar.e, 1, &ar.e))
			return false;
		ar.s = lm_q_pointer(len);
	} else if (lm_q_data_type(h) != LM_DTP_ARRAY_HEADER) {
		return lm_t0_trap(vm, in, "10471 DATA-TYPE-SCREWUP ARRAY",
		    typed_pointer(h));
	} else if (!displaced_setup(vm, in, s, &ar)) {
		return false;
	}
	*present = ar.s != 0;
	return address_at(vm, in, ar.e, ar.q, e);
}

/*
 * Steps 2 to 4 of NAMED-STRUCTURE-P (19.5) on the array pointer x: the
 * address of the slot naming the structure into *slot, *named false when
 * the array is not a named structure or has no such slot. Leader element 1
 * when the array has a leader with at least two elements, else element 0.
 * The leader length is read raw; the header by TRANSPORT-HEADER, again
 * for element 0, as the CADR does.
 */
bool
lm_t0_named_structure_slot(lm_t *vm, const insn_t *in, lm_q_t x,
    bool *named, lm_vaddr_t *slot)
{
	start_t s = start_of(vm);
	lm_vaddr_t l, va;
	lm_q_t h, q;

	*named = false;
	if (!structure_read(vm, in, lm_q_pointer(x), LM_KIND_TRANSPORT_HEADER,
	    &h, &l))
		return false;
	if (!(h & LM_ARRAY_NAMED_STRUCTURE_FLAG_MASK))
		return true;
	if (h & LM_ARRAY_LEADER_BIT_MASK) {
		if (!address_at(vm, in, l, -1, &va) || !raw_read(vm, in, va, &q))
			return false;
		*named = lm_q_pointer(q) > 1;
		return !*named || address_at(vm, in, l, -3, slot);
	}
	return structure_read(vm, in, lm_q_pointer(x), LM_KIND_TRANSPORT_HEADER,
	    &h, &l) && element_0(vm, in, &s, h, l, named, slot);
}
