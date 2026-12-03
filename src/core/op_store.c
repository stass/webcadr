/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The misc primitives of docs/instruction-contract.md sections 19.2 to
 * 19.8: the list stores RPLACA, RPLACD, SETCAR and SETCDR, the symbol
 * cell locations, FBOUNDP, the type predicates, ARRAY-LENGTH, ASSQ and
 * the pointer subprimitives. Section numbers below are the contract's.
 *
 * Every row runs through run_row: it records sp, t and the argument words
 * at the instruction's start, runs the row's body, which pops its
 * arguments and leaves the result in t, and delivers t (6.6). A guest
 * trap leaves the state the body reached, which is the state 19.10 gives
 * at the trap; every other stop or halt restores sp, t and the argument
 * words (19.11, as 13.9), so no body has to undo its own pops and pushes.
 * A store already made is not undone; the bodies make their stores last,
 * but for RPLACD's CDR-NEXT path (19.3), whose allocation and copy precede
 * the forwarding write.
 *
 * The continuation's live values (M-A, M-S, M-T, VMA ...) are host locals
 * here, as in op_list.c and op_array.c (TODO.md).
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/pager.h"
#include "lm/region.h"
#include "lm/word.h"

#include "interp_internal.h"

/* The symbol cells, from the symbol's pointer (19.4, 19.3). */
#define VALUE_CELL    1u
#define FUNCTION_CELL 2u
#define PLIST_CELL    3u
#define PACKAGE_CELL  4u

/* Cdr-of-symbol mode 3 (12.2): the cdr of a symbol is its property list. */
#define CDR_SYM_PLIST 3u

/* The most arguments a row of this file takes (%P-DPB's three). */
#define MAX_ARGS 3u

/* sp, t and the argument words at the instruction's start (19.11). */
typedef struct start {
	lm_vaddr_t sp;
	lm_q_t     t;
	unsigned   n;
	lm_q_t     arg[MAX_ARGS]; /* arg[n - 1] was at sp */
} start_t;

typedef bool body_fn_t(lm_t *vm, const insn_t *in);

/*
 * After a stop that is not a guest trap: sp, t and the arguments as at
 * the instruction's start, pc past it. The stop's report is kept.
 */
static void
rewind_to(lm_t *vm, const insn_t *in, const start_t *s)
{
	const lm_stop_t stop = vm->state.stop;
	lm_mem_status_t status = LM_MEM_OK;

	vm->state.sp = s->sp;
	vm->state.t = s->t;
	for (unsigned i = 0; i < s->n && status == LM_MEM_OK; i++)
		status = lm_mem_write(s->sp - (s->n - 1u - i), s->arg[i]);
	if (status != LM_MEM_OK)
		lm_t0_mem_stop(vm, in, status, "restoring the arguments stopped");
	else
		vm->state.stop = stop;
}

/*
 * One row of n arguments: its body, then the delivery. `needs_nil` for a
 * row that may produce or test NIL or T.
 */
static bool
run_row(lm_t *vm, const insn_t *in, unsigned n, bool needs_nil,
    body_fn_t *body)
{
	start_t s = {.sp = vm->state.sp, .t = vm->state.t, .n = n};

	if (needs_nil && !nil_t_known(vm, in))
		return false;
	for (unsigned i = 0; i < n; i++) {
		if (!lm_t0_pdl_read(vm, in, s.sp, (int64_t)i - (int64_t)(n - 1u),
		    &s.arg[i]))
			return false;
	}
	if (!body(vm, in)) {
		if (vm->state.stop.trap == NULL)
			rewind_to(vm, in, &s);
		return false;
	}
	return lm_t0_deliver(vm, in);
}

/* A raw pop of a typed pointer: the CDR code cleared. */
static bool
pop_typed(lm_t *vm, const insn_t *in, lm_q_t *q)
{
	if (!lm_t0_pop(vm, in, q))
		return false;
	*q = typed_pointer(*q);
	return true;
}

/* The word at sp, not popped. */
static bool
peek(lm_t *vm, const insn_t *in, lm_q_t *q)
{
	return lm_t0_pdl_read(vm, in, vm->state.sp, 0, q);
}

/* A raw read (section 1); a funnel status stops. */
static bool
raw_read(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t status = lm_mem_read(va, q);

	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "a raw read stopped");
}

static lm_q_t
fix(uint32_t n)
{
	return lm_q_make(0, LM_DTP_FIX, n & LM_Q_POINTER_MASK);
}

/* TRAP-UNLESS-FIXNUM (13.3): a fixnum or a character passes. */
static bool
fixnum_word(lm_q_t q)
{
	return lm_q_data_type(q) == LM_DTP_FIX ||
	    lm_q_data_type(q) == LM_DTP_CHARACTER;
}

static bool
instance_stop(lm_t *vm, const insn_t *in, lm_q_t x)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "a list store into an instance sends it :SET-CAR or :SET-CDR (S2.7; instruction contract 19.11)",
	    NULL, typed_pointer(x));
}

/*
 * The list store (19.2, QRAR4): the typed TRANSPORT-WRITE store of v's
 * typed pointer at va, keeping the CDR code of the word it replaces, with
 * the write test and the allocator's extra-PDL barrier.
 */
bool
lm_t0_list_store(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t v)
{
	return lm_t0_write_typed(vm, in, va, LM_KIND_TRANSPORT_WRITE,
	    typed_pointer(v), "the list store stopped");
}

/* The CAR store (19.3, XSETCAR1): the car of x := v. */
static bool
car_store(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t v)
{
	switch (lm_q_data_type(x)) {
	case LM_DTP_LIST:
	case LM_DTP_LOCATIVE:
		return lm_t0_list_store(vm, in, lm_q_pointer(x), v);
	case LM_DTP_INSTANCE:
		return instance_stop(vm, in, x);
	default:
		return lm_t0_trap(vm, in, "6333 ARGTYP CONS M-S 0 RPLACA",
		    typed_pointer(x));
	}
}

/* A raw write after the write test (lm_mem_write_tested). */
static bool
tested_write(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t word)
{
	return lm_t0_write_tested(vm, in, va, word,
	    "a store of RPLACD's forwarding path stopped");
}

/*
 * RPLACD-CDR-NEXT (19.3 step 3): the cell of x at l, whose word is w, has
 * no cdr word, so a new full cons in l's area gets w's car and v, and l
 * becomes a header forward to it. *r, the row's return value, is pushed
 * first and is the word popped last. Everything live across the
 * allocation is on the PDL, which the extra-PDL purge visits, so the
 * allocation names no roots; each word is popped back after it. The
 * representation type is read before the pushes, while l's page is known
 * to be mapped (19.13), and acted on after them, as step 2 orders.
 */
static bool
forward_cell(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t v, lm_q_t *r,
    lm_q_t w, lm_vaddr_t l)
{
	lm_q_t loc = lm_q_make(0, lm_q_data_type(x), l), car, cdr_word, at;
	uint32_t rep, area;
	lm_vaddr_t c, cdr;
	lm_mem_status_t status;

	if ((status = lm_pager_representation(vm, l, &rep)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the representation type of the cell's page stopped");
	if (!lm_t0_push(vm, in, *r) || !lm_t0_push(vm, in, loc))
		return false;
	if (rep != LM_REGION_REPRESENTATION_TYPE_LIST)
		return lm_t0_trap(vm, in,
		    "6414 RPLACD-WRONG-REPRESENTATION-TYPE M-S", typed_pointer(x));
	if (!lm_t0_push(vm, in, w) || !lm_t0_push(vm, in, v))
		return false;
	if ((status = lm_area_number(vm, l, &area)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the area of the cell stopped");
	if (!lm_t0_alloc(vm, in, ALLOC_LIST,
	    area == LM_REGION_NONE ? nil(vm) : fix(area), 2, false, NULL, &c) ||
	    !lm_t0_form_address(vm, in, c, 1, &cdr))
		return false;
	/* Step 5: v into the new cdr, then w's car into the new car. */
	if (!lm_t0_pop(vm, in, &cdr_word) ||
	    !tested_write(vm, in, cdr,
	    lm_q_with_cdr_code(typed_pointer(cdr_word), LM_CDR_ERROR)))
		return false;
	if (!lm_t0_pop(vm, in, &car) ||
	    !tested_write(vm, in, c,
	    lm_q_with_cdr_code(typed_pointer(car), LM_CDR_NORMAL)))
		return false;
	/* Step 6: the old cell forwards to the new cons. */
	if (!lm_t0_pop(vm, in, &at) ||
	    !tested_write(vm, in, lm_q_pointer(at),
	    lm_q_make(0, LM_DTP_HEADER_FORWARD, c)))
		return false;
	/* Step 7: the return value is the word popped. */
	if (!lm_t0_pop(vm, in, r))
		return false;
	*r = typed_pointer(*r);
	return true;
}

/*
 * The cons store (19.3, QRDR3) of the list x, by the CDR code of its
 * cell; *r is the row's return value, which the forwarding path keeps on
 * the stack and pops back.
 */
static bool
cons_store(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t v, lm_q_t *r)
{
	lm_q_t w;
	lm_vaddr_t l, cdr;

	if (!lm_t0_read_typed(vm, in, lm_q_pointer(x), LM_KIND_TRANSPORT_CDR,
	    vm->state.t, &w, &l))
		return false;
	switch (lm_q_cdr_code(w)) {
	case LM_CDR_NORMAL:
		return lm_t0_form_address(vm, in, l, 1, &cdr) &&
		    lm_t0_list_store(vm, in, cdr, v);
	case LM_CDR_ERROR:
		return lm_t0_trap(vm, in, "6375 BAD-CDR-CODE VMA",
		    lm_q_make(0, lm_q_data_type(x), l));
	case LM_CDR_NIL:
		/*
		 * Nothing is stored, but the write test runs on the unchanged
		 * car: an untested store (%MAKE-LIST's fill) can have left w
		 * pointing into the extra PDL, and the test copies it out.
		 */
		if (is_nil(vm, v))
			return lm_t0_alloc_write_test(vm, in, l, w);
		return forward_cell(vm, in, x, v, r, w, l);
	default: /* LM_CDR_NEXT */
		return forward_cell(vm, in, x, v, r, w, l);
	}
}

/*
 * The CDR store (19.3, XSETCDR1): the cdr of x := v. A symbol in
 * cdr-of-symbol mode 3 runs it again on a locative to its property cell,
 * which is the list store at that cell.
 */
static bool
cdr_store(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t v, lm_q_t *r)
{
	lm_q_t flags;
	lm_vaddr_t cell;
	lm_mem_status_t status;

	switch (lm_q_data_type(x)) {
	case LM_DTP_LOCATIVE:
		return lm_t0_list_store(vm, in, lm_q_pointer(x), v);
	case LM_DTP_SYMBOL:
		if ((status = lm_mem_read(LM_MVAR_MODE_FLAGS, &flags)) != LM_MEM_OK)
			return lm_t0_mem_stop(vm, in, status,
			    "the read of %MODE-FLAGS stopped");
		if (LM_FIELD_GET(flags, M_FLAGS_CDR_SYM_MODE) != CDR_SYM_PLIST)
			return lm_t0_trap(vm, in, "6366 ARGTYP CONS M-S 0 RPLACD",
			    typed_pointer(x));
		return lm_t0_form_address(vm, in, lm_q_pointer(x), PLIST_CELL,
		    &cell) && lm_t0_list_store(vm, in, cell, v);
	case LM_DTP_INSTANCE:
		return instance_stop(vm, in, x);
	case LM_DTP_LIST:
		return cons_store(vm, in, x, v, r);
	default:
		return lm_t0_trap(vm, in, "6365 ARGTYP CONS M-S 0 RPLACD",
		    typed_pointer(x));
	}
}

bool
lm_t0_rplacd(lm_t *vm, const insn_t *in, lm_q_t x, lm_q_t v)
{
	lm_q_t r = typed_pointer(x);

	return nil_t_known(vm, in) &&
	    cdr_store(vm, in, typed_pointer(x), typed_pointer(v), &r);
}

/* The four list stores (19.3): pop v, then x. */
static bool
pop_x_v(lm_t *vm, const insn_t *in, lm_q_t *x, lm_q_t *v)
{
	return pop_typed(vm, in, v) && pop_typed(vm, in, x);
}

static bool
rplaca_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x, v;

	if (!pop_x_v(vm, in, &x, &v) || !car_store(vm, in, x, v))
		return false;
	vm->state.t = x;
	return true;
}

static bool
setcar_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x, v;

	if (!pop_x_v(vm, in, &x, &v) || !car_store(vm, in, x, v))
		return false;
	vm->state.t = v;
	return true;
}

static bool
rplacd_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x, v, r;

	if (!pop_x_v(vm, in, &x, &v))
		return false;
	r = x;
	if (!cdr_store(vm, in, x, v, &r))
		return false;
	vm->state.t = r;
	return true;
}

static bool
setcdr_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x, v, r;

	if (!pop_x_v(vm, in, &x, &v))
		return false;
	r = v;
	if (!cdr_store(vm, in, x, v, &r))
		return false;
	vm->state.t = r;
	return true;
}

/* RPLACA, MISC 215: the CAR store, t := x. */
bool
lm_t0_op_rplaca(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 2, false, rplaca_body);
}

/* RPLACD, MISC 216: the CDR store, t := x. */
bool
lm_t0_op_rplacd(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 2, true, rplacd_body);
}

/* SETCAR, MISC 468: the CAR store, t := v. */
bool
lm_t0_op_setcar(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 2, false, setcar_body);
}

/* SETCDR, MISC 469: the CDR store, t := v. */
bool
lm_t0_op_setcdr(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 2, true, setcdr_body);
}

/*
 * The symbol at sp, popped into *sym; else `entry` traps, the argument
 * not popped (19.4).
 */
static bool
pop_symbol(lm_t *vm, const insn_t *in, const char *entry, lm_q_t *sym)
{
	if (!peek(vm, in, sym))
		return false;
	if (lm_q_data_type(*sym) != LM_DTP_SYMBOL)
		return lm_t0_trap(vm, in, entry, typed_pointer(*sym));
	return pop_typed(vm, in, sym);
}

/* XCL1 (19.4): t := a locative to cell k of the symbol; nothing read. */
static bool
cell_location(lm_t *vm, const insn_t *in, uint32_t k)
{
	lm_q_t sym;
	lm_vaddr_t cell;

	if (!pop_symbol(vm, in, "7773 ARGTYP SYMBOL PP T", &sym) ||
	    !lm_t0_form_address(vm, in, lm_q_pointer(sym), k, &cell))
		return false;
	vm->state.t = lm_q_make(0, LM_DTP_LOCATIVE, cell);
	return true;
}

static bool
value_cell_location_body(lm_t *vm, const insn_t *in)
{
	return cell_location(vm, in, VALUE_CELL);
}

static bool
package_cell_location_body(lm_t *vm, const insn_t *in)
{
	return cell_location(vm, in, PACKAGE_CELL);
}

/* VALUE-CELL-LOCATION, MISC 241. */
bool
lm_t0_op_value_cell_location(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, false, value_cell_location_body);
}

/* PACKAGE-CELL-LOCATION, MISC 536. */
bool
lm_t0_op_package_cell_location(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, false, package_cell_location_body);
}

/*
 * FBOUNDP (19.4): NIL if the function cell, read by TRANSPORT-IVC (which
 * returns a DTP-NULL word without trapping), holds DTP-NULL, else T.
 */
static bool
fboundp_body(lm_t *vm, const insn_t *in)
{
	lm_q_t sym, q;
	lm_vaddr_t cell;

	if (!pop_symbol(vm, in, "10155 ARGTYP SYMBOL PP 0 XBOUNP1", &sym) ||
	    !lm_t0_form_address(vm, in, lm_q_pointer(sym), FUNCTION_CELL,
	    &cell) ||
	    !lm_t0_read_typed(vm, in, cell, LM_KIND_TRANSPORT_IVC, vm->state.t,
	    &q, NULL))
		return false;
	vm->state.t = truth(vm, lm_q_data_type(q) != LM_DTP_NULL);
	return true;
}

/* FBOUNDP, MISC 380. */
bool
lm_t0_op_fboundp(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, true, fboundp_body);
}

/*
 * NUMBERP (19.5, POPJ-IF-NOT-NUMBER): T for a fixnum, an extended number
 * or a small flonum; the types the dispatch halts on stop; NIL else.
 */
static bool
numberp_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x;

	if (!pop_typed(vm, in, &x))
		return false;
	switch (lm_q_data_type(x)) {
	case LM_DTP_FIX:
	case LM_DTP_EXTENDED_NUMBER:
	case LM_DTP_SMALL_FLONUM:
		vm->state.t = truth(vm, true);
		return true;
	case LM_DTP_TRAP:
	case LM_DTP_GC_FORWARD:
	case LM_DTP_EXTERNAL_VALUE_CELL_POINTER:
	case LM_DTP_ONE_Q_FORWARD:
	case LM_DTP_HEADER_FORWARD:
	case LM_DTP_BODY_FORWARD:
	case LM_DTP_SELF_REF_POINTER:
		break;
	default:
		if (lm_q_data_type(x) > LM_DTP_CHARACTER)
			break;
		vm->state.t = truth(vm, false);
		return true;
	}
	return lm_t0_stop_at(vm, in, LM_STOP_HALT,
	    "NUMBERP of a data type its dispatch halts on (ILLOP; instruction contract 19.5)",
	    NULL, x);
}

/* NUMBERP, MISC 235. */
bool
lm_t0_op_numberp(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, true, numberp_body);
}

/* FIXNUMP (19.5): T for DTP-FIX, NIL for every other data type. */
static bool
fixnump_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x;

	if (!pop_typed(vm, in, &x))
		return false;
	vm->state.t = truth(vm, lm_q_data_type(x) == LM_DTP_FIX);
	return true;
}

/* FIXNUMP, MISC 512. */
bool
lm_t0_op_fixnump(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, true, fixnump_body);
}

/*
 * STRINGP (19.5): T for an array pointer whose header, read by
 * TRANSPORT-HEADER, has rank 1 and type ART-STRING or ART-FAT-STRING;
 * the header's own data type is not checked.
 */
static bool
stringp_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x, h;
	uint32_t type;

	if (!pop_typed(vm, in, &x))
		return false;
	if (lm_q_data_type(x) != LM_DTP_ARRAY_POINTER) {
		vm->state.t = truth(vm, false);
		return true;
	}
	if (!lm_t0_read_typed(vm, in, lm_q_pointer(x),
	    LM_KIND_TRANSPORT_HEADER, vm->state.t, &h, NULL))
		return false;
	type = LM_FIELD_GET(h, ARRAY_TYPE_FIELD);
	vm->state.t = truth(vm,
	    LM_FIELD_GET(h, ARRAY_NUMBER_DIMENSIONS) == 1 &&
	    (type == LM_ART_STRING || type == LM_ART_FAT_STRING));
	return true;
}

/* STRINGP, MISC 381. */
bool
lm_t0_op_stringp(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, true, stringp_body);
}

/*
 * NAMED-STRUCTURE-P (19.5): the symbol naming a named-structure array,
 * from its slot (lm_t0_named_structure_slot, steps 2 to 4) read by
 * TRANSPORT: the symbol itself, or a closure's function when that is a
 * symbol (the CAR step's read); NIL for anything else. The name of the
 * popped x goes into *name; t is left alone until the row's end.
 */
bool
lm_t0_named_structure_name(lm_t *vm, const insn_t *in, lm_q_t x,
    lm_q_t *name)
{
	lm_q_t r;
	lm_vaddr_t slot;
	bool named;

	*name = truth(vm, false);
	if (lm_q_data_type(x) != LM_DTP_ARRAY_POINTER)
		return true;
	if (!lm_t0_named_structure_slot(vm, in, x, &named, &slot))
		return false;
	if (!named)
		return true;
	if (!lm_t0_read_typed(vm, in, slot, LM_KIND_TRANSPORT, vm->state.t, &r,
	    NULL))
		return false;
	/* A closure names its structure by its function, the CAR step's read. */
	if (lm_q_data_type(r) == LM_DTP_CLOSURE &&
	    !lm_t0_read_typed(vm, in, lm_q_pointer(r), LM_KIND_TRANSPORT,
	    vm->state.t, &r, NULL))
		return false;
	if (lm_q_data_type(r) == LM_DTP_SYMBOL)
		*name = typed_pointer(r);
	return true;
}

static bool
named_structure_p_body(lm_t *vm, const insn_t *in)
{
	lm_q_t x, name;

	if (!pop_typed(vm, in, &x) ||
	    !lm_t0_named_structure_name(vm, in, x, &name))
		return false;
	vm->state.t = name;
	return true;
}

/* NAMED-STRUCTURE-P, MISC 510. */
bool
lm_t0_op_named_structure_p(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, true, named_structure_p_body);
}

/* ARRAY-LENGTH (19.6): GAHDR on the popped array, its index length. */
static bool
array_length_body(lm_t *vm, const insn_t *in)
{
	lm_q_t a, n;

	if (!pop_typed(vm, in, &a) ||
	    !lm_t0_array_index_length(vm, in, a, &n))
		return false;
	vm->state.t = n;
	return true;
}

/* ARRAY-LENGTH, MISC 361. */
bool
lm_t0_op_array_length(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 1, false, array_length_body);
}

/*
 * ASSQ (19.8): the first element of the alist whose car is the key, or
 * NIL. Each link's cdr is pushed across the CAR step on its element, where
 * a trap finds it. A walk of LIST_MAX_LINKS links is a circular alist.
 */
static bool
assq_body(lm_t *vm, const insn_t *in)
{
	lm_q_t alist, k, e, key, cdr;

	if (!pop_typed(vm, in, &alist) || !pop_typed(vm, in, &k))
		return false;
	vm->state.t = alist;
	for (uint32_t links = 0; !is_nil(vm, vm->state.t); links++) {
		if (links == LIST_MAX_LINKS)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "ASSQ's alist did not end within 2^24 links (instruction contract 19.8)",
			    NULL, alist);
		if (!lm_t0_car_and_cdr_step(vm, in, &e) ||
		    !lm_t0_push(vm, in, vm->state.t))
			return false;
		vm->state.t = e;
		if (!lm_t0_car_step(vm, in))
			return false;
		key = typed_pointer(vm->state.t);
		if (!pop_typed(vm, in, &cdr))
			return false;
		vm->state.t = key == k ? e : cdr;
		if (key == k)
			break;
	}
	return true;
}

/* ASSQ, MISC 210. */
bool
lm_t0_op_assq(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 2, true, assq_body);
}

/* %POINTER-DIFFERENCE (19.7): FIX of p1 - p2, modulo 2^25; no trap. */
static bool
pointer_difference_body(lm_t *vm, const insn_t *in)
{
	lm_q_t p1, p2;

	if (!lm_t0_pop(vm, in, &p2) || !lm_t0_pop(vm, in, &p1))
		return false;
	vm->state.t = fix(lm_q_pointer(p1) - lm_q_pointer(p2));
	return true;
}

/* %POINTER-DIFFERENCE, MISC 408. */
bool
lm_t0_op_pointer_difference(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 2, false, pointer_difference_body);
}

/* The 32-bit word u rotated right by n places, n below 32. */
static uint32_t
rotate_right(uint32_t u, uint32_t n)
{
	return n == 0 ? u : (u >> n) | (u << (32u - n));
}

/*
 * The pointer subprimitives' common start (19.7 steps 1 and 2): pop the
 * pointer, read its word raw into *u (unboxed data included, wherever it
 * is mapped), and check the ppss at sp, not popping it; `entry` traps a
 * ppss that is not a fixnum. *s and *p are its size and position fields.
 */
static bool
pointer_word(lm_t *vm, const insn_t *in, const char *entry, lm_vaddr_t *va,
    lm_q_t *u, uint32_t *s, uint32_t *p)
{
	lm_q_t pointer, ppss;

	if (!lm_t0_pop(vm, in, &pointer))
		return false;
	*va = lm_q_pointer(pointer);
	if (!raw_read(vm, in, *va, u) || !peek(vm, in, &ppss))
		return false;
	if (!fixnum_word(ppss))
		return lm_t0_trap(vm, in, entry, typed_pointer(ppss));
	*s = ppss & 077u;
	*p = (ppss >> 6) & 077u;
	return true;
}

/*
 * %P-LDB (19.7): s bits of the whole word at the pointer, from bit p'.
 * A position above 32 stops (MQ2).
 */
static bool
p_ldb_body(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t va;
	lm_q_t u, ppss;
	uint32_t s, p;

	if (!pointer_word(vm, in, "6726 ARGTYP FIXNUM PP 0", &va, &u, &s, &p))
		return false;
	if (s == 0) {
		vm->state.t = fix(0);
		return lm_t0_pop(vm, in, &ppss);
	}
	if (s > 25)
		return lm_t0_trap(vm, in, "6731 ARGTYP FIXNUM-FIELD PP 0", s);
	if (!lm_t0_pop(vm, in, &ppss))
		return false;
	if (p > 32)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%P-LDB with a position above 32 is unverified (instruction contract 19.12 MQ2)",
		    NULL, p);
	vm->state.t = fix(rotate_right(u, p % 32u) &
	    ((UINT32_C(1) << s) - 1u));
	return true;
}

/* %P-LDB, MISC 314. */
bool
lm_t0_op_p_ldb(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 2, false, p_ldb_body);
}

/*
 * %P-DPB (19.7): bits p' to p' + s - 1 of the word at the pointer := the
 * value's low s bits, by a raw write. Size 0 writes nothing and gives the
 * word's pointer bits. A byte past bit 31 stops (MQ3).
 */
static bool
p_dpb_body(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t va;
	lm_q_t u, ppss, value;
	uint32_t s, p, mask;
	lm_mem_status_t status;

	if (!pointer_word(vm, in, "7112 ARGTYP FIXNUM PP 1", &va, &u, &s, &p))
		return false;
	if (s == 0) {
		vm->state.t = fix(u);
		return lm_t0_pop(vm, in, &ppss) && lm_t0_pop(vm, in, &value);
	}
	if (!lm_t0_pop(vm, in, &ppss) || !lm_t0_pop(vm, in, &value))
		return false;
	if (s + p > 32)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%P-DPB of a byte past bit 31 is unverified (instruction contract 19.12 MQ3)",
		    NULL, (p << 6) | s);
	mask = (uint32_t)(((UINT64_C(1) << s) - 1u) << p);
	if ((status = lm_mem_write(va, (u & ~mask) | ((value << p) & mask))) !=
	    LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "the write of %P-DPB stopped");
	vm->state.t = truth(vm, false);
	return true;
}

/* %P-DPB, MISC 315. */
bool
lm_t0_op_p_dpb(lm_t *vm, const insn_t *in)
{
	return run_row(vm, in, 3, true, p_dpb_body);
}
