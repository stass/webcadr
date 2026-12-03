/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The one-dimensional array reads, the array leader and the instance slot
 * accessors of docs/instruction-contract.md section 16, in their MISC and
 * AREFI-NEW forms, and LENGTH's array case (16.5 step 5). Section numbers
 * below are the contract's.
 *
 * Every row reads its array through one of the two header decodes of
 * 16.7: the one-dimensional decode (decode_1: AR-1, COMMON-LISP-AR-1) or
 * the general header read (gahdr: the leader rows, LENGTH). An element is
 * read by its array type (16.8), a leader slot or an instance slot by a
 * TRANSPORT read.
 *
 * Outcomes. A trap leaves the state the contract gives at the trap
 * (16.12) and stops, the error handler (S3) not existing yet; the
 * continuation's live values (M-A, M-B, M-E, M-Q, M-S ...) are host
 * locals here, as in op_list.c (TODO.md). A stop of 16.13 (an indirect
 * array, whose walk is 18.B4's, a float or complex element, a non-header
 * under GAHDR, a write test that would copy) restores sp and t to the
 * instruction's start, the only state these rows change before their
 * last step; the stops of section 1 (a funnel status on any other
 * read) leave the state as far as the instruction got.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/objects_table.h"
#include "lm/word.h"

#include "interp_internal.h"

/* sp and t at the instruction's start (or LENGTH's call), for 16.13. */
typedef struct start {
	lm_vaddr_t sp;
	lm_q_t     t;
} start_t;

/* What a header decode leaves (16.7): M-B's header, L, M-E and M-S. */
typedef struct array {
	lm_q_t     h; /* the header word */
	lm_vaddr_t l; /* its location */
	lm_vaddr_t e; /* where the data (or the displacement words) begin */
	uint32_t   s; /* the index length */
} array_t;

/* The trap entries of an AR-1 row (16.9); index is NULL for AREFI-NEW. */
typedef struct ar_row {
	const char *index;
	const char *subscript;
	const char *bad_type;
	bool        common_lisp; /* the COMMON-LISP column of 16.8 */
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
 * The displaced setup (16.7): the length at E + 1 and the displacement
 * word at E, both by TRANSPORT; an indirect array stops, its walk being
 * 18.B4's (16.13).
 */
static bool
displaced_setup(lm_t *vm, const insn_t *in, const start_t *s, array_t *ar)
{
	lm_vaddr_t va;
	lm_q_t len, w;

	if (!address_at(vm, in, ar->e, 1, &va) ||
	    !structure_read(vm, in, va, LM_KIND_TRANSPORT, &len, NULL) ||
	    !structure_read(vm, in, ar->e, LM_KIND_TRANSPORT, &w, NULL))
		return false;
	if (lm_q_data_type(w) == LM_DTP_ARRAY_POINTER)
		return stop_at_start(vm, in, s, LM_STOP_UNIMPLEMENTED,
		    "an indirect array needs the walk of instruction contract 18.B4 (16.13)",
		    typed_pointer(w));
	ar->s = lm_q_pointer(len);
	ar->e = lm_q_pointer(w);
	return true;
}

/* The one-dimensional decode (16.7) of the array a for the index q. */
static bool
decode_1(lm_t *vm, const insn_t *in, const start_t *s, const ar_row_t *row,
    lm_q_t a, uint32_t q, array_t *ar)
{
	lm_q_t m, len;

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
	if (q >= ar->s)
		return lm_t0_trap(vm, in, row->subscript, q);
	return true;
}

/*
 * A byte element (16.8): element q of b bits, n = 32 / b to a word, the
 * first in the low bits of the word read raw at E + floor(q / n). The
 * widths are word.json's array_bits_per_element, which 16.8 agrees with
 * for these types.
 */
static bool
read_byte(lm_t *vm, const insn_t *in, const array_t *ar, unsigned type,
    uint32_t q, uint32_t *byte)
{
	unsigned b = lm_array_bits_per_element[type];
	unsigned n = 32u / b;
	lm_vaddr_t va;
	lm_q_t w;

	if (!address_at(vm, in, ar->e, q / n, &va) || !raw_read(vm, in, va, &w))
		return false;
	*byte = (w >> ((q % n) * b)) & ((1u << b) - 1u);
	return true;
}

/* The element read of 16.8 into t: element q of the decoded array. */
static bool
read_element(lm_t *vm, const insn_t *in, const start_t *s, const ar_row_t *row,
    const array_t *ar, uint32_t q)
{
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
		if (!read_byte(vm, in, ar, type, q, &byte))
			return false;
		vm->state.t = lm_q_make(0, LM_DTP_FIX, byte);
		return true;
	case LM_ART_STRING:
		if (!read_byte(vm, in, ar, type, q, &byte))
			return false;
		vm->state.t = lm_q_make(0, row->common_lisp ? LM_DTP_CHARACTER :
		    LM_DTP_FIX, byte);
		return true;
	case LM_ART_HALF_FIX:
		if (!read_byte(vm, in, ar, type, q, &byte))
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
		if (!address_at(vm, in, ar->e, q, &va) ||
		    !lm_t0_read_typed(vm, in, va, LM_KIND_TRANSPORT, vm->state.t,
		    &w, NULL))
			return false;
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
		return lm_t0_trap(vm, in, row->bad_type, lm_q_pointer(ar->h));
	}
}

/* AR-1 and COMMON-LISP-AR-1 (16.9): MISC with row->index, else AREFI-NEW. */
static bool
ar_1(lm_t *vm, const insn_t *in, const ar_row_t *row)
{
	start_t s = start_of(vm);
	uint32_t q;
	lm_q_t a;
	array_t ar;

	if (row->index == NULL)
		q = arefi_k(&in->op);
	else if (!pop_fixnum_index(vm, in, row->index, &q))
		return false;
	return lm_t0_pop(vm, in, &a) &&
	    decode_1(vm, in, &s, row, typed_pointer(a), q, &ar) &&
	    read_element(vm, in, &s, row, &ar, q) && lm_t0_deliver(vm, in);
}

bool
lm_t0_op_ar_1(lm_t *vm, const insn_t *in)
{
	return ar_1(vm, in, &MISC_AR_1);
}

bool
lm_t0_op_common_lisp_ar_1(lm_t *vm, const insn_t *in)
{
	return ar_1(vm, in, &MISC_COMMON_LISP_AR_1);
}

bool
lm_t0_op_arefi_ar_1(lm_t *vm, const insn_t *in)
{
	return ar_1(vm, in, &AREFI_AR_1);
}

bool
lm_t0_op_arefi_common_lisp_ar_1(lm_t *vm, const insn_t *in)
{
	return ar_1(vm, in, &AREFI_COMMON_LISP_AR_1);
}

/*
 * The general header read GAHDR (16.7) of the array a. A word other than
 * a header halts (ILLOP), which the runtime reports as a stop of 16.13.
 */
static bool
gahdr(lm_t *vm, const insn_t *in, const start_t *s, lm_q_t a, array_t *ar)
{
	unsigned rank;
	lm_q_t len;

	if (lm_q_data_type(a) != LM_DTP_ARRAY_POINTER &&
	    lm_q_data_type(a) != LM_DTP_STACK_GROUP)
		return lm_t0_trap(vm, in, "10767 ARGTYP ARRAY M-A NIL GAHDR",
		    typed_pointer(a));
	if (!structure_read(vm, in, lm_q_pointer(a), LM_KIND_TRANSPORT_HEADER,
	    &ar->h, &ar->l))
		return false;
	if (lm_q_data_type(ar->h) != LM_DTP_ARRAY_HEADER)
		return stop_at_start(vm, in, s, LM_STOP_HALT,
		    "GAHDR read a word that is not an array header (ILLOP; instruction contract 16.7)",
		    ar->l);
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
 * LENGTH of an array (16.5 step 5), the hook interp_internal.h declares:
 * GAHDR on `word`, which LENGTH has pushed back and popped again, and the
 * fill pointer, the index length or the displaced length into *out as a
 * fixnum. It fails after a guest trap (a TRANS-TRAP in the header read,
 * 18.B5) or a stop; LENGTH keeps a trap's state and restores the state
 * at the instruction's start after a stop.
 */
bool
lm_t0_array_length(lm_t *vm, const insn_t *in, lm_q_t word, lm_q_t *out)
{
	start_t s = start_of(vm);
	array_t ar;
	lm_vaddr_t va;
	lm_q_t q;

	if (!gahdr(vm, in, &s, typed_pointer(word), &ar))
		return false;
	if (ar.h & LM_ARRAY_LEADER_BIT_MASK) {
		if (!address_at(vm, in, ar.l, -2, &va) || !raw_read(vm, in, va, &q))
			return false;
		if (lm_q_data_type(q) == LM_DTP_FIX) {
			*out = lm_q_make(0, LM_DTP_FIX, lm_q_pointer(q));
			return true;
		}
	}
	if (!(ar.h & LM_ARRAY_DISPLACED_BIT_MASK)) {
		*out = lm_q_make(0, LM_DTP_FIX, ar.s);
		return true;
	}
	if (!address_at(vm, in, ar.e, 1, &va) || !raw_read(vm, in, va, &q))
		return false;
	*out = lm_q_make(0, LM_DTP_FIX, lm_q_pointer(q));
	return true;
}
