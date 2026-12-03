/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The property-list rows (INTERNAL-GET-2, INTERNAL-GET-3,
 * GET-LOCATION-OR-NIL, GETL), NTHCDR, NTH and their safe forms, and
 * TYPEP-STRUCTURE-OR-FLAVOR of docs/instruction-contract.md section 20,
 * built on the list steps of section 12 (op_list.c). AP-1 (20.6) is in
 * op_array.c, with the decode it shares. Section numbers below are the
 * contract's.
 *
 * Every row counts the links its walks follow toward one budget per
 * instruction (20.2): a walk that reaches 2^24 links stops.
 *
 * Outcomes. A trap leaves the state the contract gives at the trap and
 * stops, the error handler (S3) not existing yet. The continuation 20.8
 * hands the trap package (the step to resume, the rest of the row's walk,
 * the live registers M-A, M-B, M-D, M-E, M-S, M-1, M-I) is not recorded:
 * those values are host locals here, as in op_list.c (TODO.md). Every
 * other stop and halt (20.9) leaves the state as at the instruction's
 * start, pc past it: sp, t and the argument words, which the row's pushes
 * may have overwritten, are written back.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/state_layout.h"
#include "lm/word.h"

#include "interp_internal.h"

/* A symbol's property cell, from its pointer (20.2, PLGET2). */
#define SYMBOL_PLIST_CELL 3u

/* BOXED-SIGN-BIT: bit 24 of a fixnum's pointer, set when negative (20.5). */
#define BOXED_SIGN_BIT (1u << 24)

/* SVC-DEFSTRUCT-DESCRIPTION, entry 2 of the support vector (20.7, 17.2). */
#define SVC_DEFSTRUCT_DESCRIPTION 2u

/* The element of a structure description TYPEP follows (20.7, PQ2). */
#define DESCRIPTION_INCLUDE 13u

/*
 * %INSTANCE-DESCRIPTOR-DEPENDS-ON-ALL, the word of an instance descriptor
 * listing the names of all the flavor's components (20.7, PQ3).
 */
#define DESCRIPTOR_DEPENDS_ON_ALL 14u

/* The invoke stops (20.2), by the operation the CADR would send. */
static const char INVOKE_GET[] =
    "the property list of an instance or a named structure sends it :GET, which needs S3.5 (instruction contract 20.2)";
static const char INVOKE_GET_LOCATION[] =
    "the property list of an instance or a named structure sends it :GET-LOCATION-OR-NIL, which needs S3.5 (instruction contract 20.2)";
static const char INVOKE_GETL[] =
    "the property list of an instance or a named structure sends it :GETL, which needs S3.5 (instruction contract 20.2)";

/*
 * A row's run: what it found at the instruction's start, for the stops of
 * 20.9, and the walk budget of 20.2.
 */
typedef struct run {
	lm_vaddr_t sp;
	lm_q_t     t;
	lm_q_t     args[3]; /* the argument words, args[0] the deepest */
	unsigned   nargs;
	uint32_t   links;   /* the links walked so far */
	lm_q_t     walking; /* the list or object the current walk began at */
} run_t;

/* The rows of 20.5: their trap entries and what follows the walk. */
typedef struct nth_row {
	const char *not_fixnum; /* TRAP-UNLESS-FIXNUM fails */
	const char *negative;   /* BOXED-SIGN-BIT set */
	bool        safe;       /* the safe CDR and CAR (CDR-SAFE, CAR-SAFE) */
	bool        nth;        /* a CAR step after the walk */
} nth_row_t;

static const nth_row_t NTHCDR = {
	.not_fixnum = "6257 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR0",
	.negative = "6261 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR0",
};
static const nth_row_t NTH = {
	.not_fixnum = "6257 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR0",
	.negative = "6261 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR0",
	.nth = true,
};
static const nth_row_t NTHCDR_SAFE = {
	.not_fixnum = "6315 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR-SAFE-0",
	.negative = "6317 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR-SAFE-0",
	.safe = true,
};
static const nth_row_t NTH_SAFE = {
	.not_fixnum = "6315 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR-SAFE-0",
	.negative = "6317 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR-SAFE-0",
	.safe = true,
	.nth = true,
};

/* Whether a and b are the same object: their typed pointers (12.2). */
static bool
same_object(lm_q_t a, lm_q_t b)
{
	return typed_pointer(a) == typed_pointer(b);
}

/* TRAP-UNLESS-FIXNUM (13.3): a fixnum or a character passes. */
static bool
fixnum_word(lm_q_t q)
{
	return lm_q_data_type(q) == LM_DTP_FIX ||
	    lm_q_data_type(q) == LM_DTP_CHARACTER;
}

/* A raw pop of a typed pointer. */
static bool
pop_typed(lm_t *vm, const insn_t *in, lm_q_t *q)
{
	if (!lm_t0_pop(vm, in, q))
		return false;
	*q = typed_pointer(*q);
	return true;
}

/* Records the start of a row with nargs arguments on the stack. */
static bool
run_start(lm_t *vm, const insn_t *in, unsigned nargs, run_t *r)
{
	*r = (run_t){.sp = vm->state.sp, .t = vm->state.t, .nargs = nargs};
	if (!nil_t_known(vm, in))
		return false;
	for (unsigned i = 0; i < nargs; i++)
		if (!lm_t0_pdl_read(vm, in, r->sp, -(int64_t)(nargs - 1 - i),
		    &r->args[i]))
			return false;
	return true;
}

/*
 * Ends a row: deliver t when its steps completed; after a stop or halt
 * that is not a guest trap, the state as at the start (20.9): sp, t and
 * the argument words, which the row's pushes may have overwritten. The
 * stop's report is kept unless a write back itself stops.
 */
static bool
run_end(lm_t *vm, const insn_t *in, const run_t *r, bool completed)
{
	lm_mem_status_t status;

	if (completed)
		return lm_t0_deliver(vm, in);
	if (vm->state.stop.trap != NULL)
		return false;
	vm->state.sp = r->sp;
	vm->state.t = r->t;
	for (unsigned i = 0; i < r->nargs; i++)
		if ((status = lm_mem_write(r->sp - (r->nargs - 1 - i),
		    r->args[i])) != LM_MEM_OK)
			return lm_t0_mem_stop(vm, in, status,
			    "restoring the arguments at the instruction's start stopped");
	return false;
}

/*
 * Counts one link toward the budget of 20.2: when the count reaches 2^24
 * the row stops, before that link is walked.
 */
static bool
count_link(lm_t *vm, const insn_t *in, run_t *r)
{
	if (++r->links == LIST_MAX_LINKS)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the row's walks reached 2^24 links (instruction contract 20.2)",
		    NULL, typed_pointer(r->walking));
	return true;
}

/* The CDR step (12.4) and the CAR-and-CDR step (12.5), counted. */
static bool
cdr_step(lm_t *vm, const insn_t *in, run_t *r)
{
	return count_link(vm, in, r) && lm_t0_cdr_step(vm, in);
}

static bool
car_and_cdr_step(lm_t *vm, const insn_t *in, run_t *r, lm_q_t *car)
{
	return count_link(vm, in, r) && lm_t0_car_and_cdr_step(vm, in, car);
}

static bool
invoke_stop(lm_t *vm, const insn_t *in, const char *what, lm_q_t o)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, what, NULL,
	    typed_pointer(o));
}

/*
 * The named-structure check of the property list of an array (20.2):
 * NAMED-STRUCTURE-P on o. The CADR saves M-A, M-E, M-D and M-B on the
 * stack around it, words that are state only at a trap inside it (or if
 * o points into the stack where they land, which this does not model:
 * TODO.md). 20.2
 * stops at such a trap in GETL (M-D and M-E unset) and
 * GET-LOCATION-OR-NIL (M-E unset). The runtime also stops in the GET rows
 * and TYPEP's GET: 20.2 says their four registers hold the row's values,
 * but 20.3 sets no M-A before the check (TODO.md). So the saved words are
 * never seen and are not pushed. The stop names the check; the inner
 * trap's name is not kept.
 */
static bool
named_structure_check(lm_t *vm, const insn_t *in, lm_q_t o, lm_q_t *name)
{
	if (lm_t0_named_structure_name(vm, in, o, name))
		return true;
	if (vm->state.stop.trap != NULL)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a trap inside the named-structure check of a property list would hand the error handler saved registers no state defines (instruction contract 20.2)",
		    NULL, typed_pointer(o));
	return false;
}

/*
 * The property list of o (20.2, PLGET) into *p. An instance, or an array
 * that is a named structure, would be sent a message: the invoke stop
 * naming `invoke`.
 */
static bool
property_list(lm_t *vm, const insn_t *in, run_t *r, lm_q_t o,
    const char *invoke, lm_q_t *p)
{
	lm_vaddr_t cell;
	lm_q_t q;

	switch (lm_q_data_type(o)) {
	case LM_DTP_SYMBOL:
		if (!lm_t0_form_address(vm, in, lm_q_pointer(o), SYMBOL_PLIST_CELL,
		    &cell) ||
		    !lm_t0_read_typed(vm, in, cell, LM_KIND_TRANSPORT, vm->state.t,
		    &q, NULL))
			return false;
		*p = typed_pointer(q);
		return true;
	case LM_DTP_LIST:
	case LM_DTP_LOCATIVE:
		/* A disembodied property list: its cdr, a locative's contents. */
		vm->state.t = o;
		r->walking = o;
		if (!cdr_step(vm, in, r))
			return false;
		*p = vm->state.t;
		return true;
	case LM_DTP_INSTANCE:
		return invoke_stop(vm, in, invoke, o);
	case LM_DTP_ARRAY_POINTER:
		if (!named_structure_check(vm, in, o, &q))
			return false;
		if (!is_nil(vm, q))
			return invoke_stop(vm, in, invoke, o);
		*p = nil(vm);
		return true;
	default:
		*p = nil(vm);
		return true;
	}
}

/*
 * Steps 4 to 7 of 20.3 on the property list in t: *found, with t the link
 * after the matching indicator (whose car is the value); else t is NIL.
 */
static bool
plist_find(lm_t *vm, const insn_t *in, run_t *r, lm_q_t k, bool *found)
{
	lm_q_t i;

	*found = false;
	r->walking = vm->state.t;
	while (!is_nil(vm, vm->state.t)) {
		if (!car_and_cdr_step(vm, in, r, &i))
			return false;
		if (same_object(i, k)) {
			*found = true;
			return true;
		}
		if (!cdr_step(vm, in, r))
			return false;
	}
	return true;
}

/*
 * The GET of 20.3 steps 3 to 7: the value of o's property k into t, or
 * the default e.
 */
static bool
get(lm_t *vm, const insn_t *in, run_t *r, lm_q_t o, lm_q_t k, lm_q_t e)
{
	lm_q_t p;
	bool found;

	if (!property_list(vm, in, r, o, INVOKE_GET, &p))
		return false;
	vm->state.t = p;
	if (!plist_find(vm, in, r, k, &found))
		return false;
	if (!found) {
		vm->state.t = e;
		return true;
	}
	return lm_t0_car_step(vm, in);
}

/* INTERNAL-GET-2 and INTERNAL-GET-3 (20.3): nargs 2 or 3. */
static bool
internal_get(lm_t *vm, const insn_t *in, unsigned nargs)
{
	run_t r;
	lm_q_t e, k, o;

	if (!run_start(vm, in, nargs, &r))
		return false;
	e = nil(vm);
	return run_end(vm, in, &r,
	    (nargs == 2 || pop_typed(vm, in, &e)) && pop_typed(vm, in, &k) &&
	    pop_typed(vm, in, &o) && get(vm, in, &r, o, k, e));
}

/* INTERNAL-GET-2, MISC 208. */
bool
lm_t0_op_internal_get_2(lm_t *vm, const insn_t *in)
{
	return internal_get(vm, in, 2);
}

/* INTERNAL-GET-3, MISC 530. */
bool
lm_t0_op_internal_get_3(lm_t *vm, const insn_t *in)
{
	return internal_get(vm, in, 3);
}

/*
 * GET-LOCATION-OR-NIL, MISC 470 (20.3): a locative to the cell holding
 * the value, nothing read there; NIL when not found.
 */
static bool
get_location(lm_t *vm, const insn_t *in, run_t *r)
{
	lm_q_t k, o, p;
	bool found;

	if (!pop_typed(vm, in, &k) || !pop_typed(vm, in, &o) ||
	    !property_list(vm, in, r, o, INVOKE_GET_LOCATION, &p))
		return false;
	vm->state.t = p;
	if (!plist_find(vm, in, r, k, &found))
		return false;
	if (found)
		vm->state.t = lm_q_make(0, LM_DTP_LOCATIVE,
		    lm_q_pointer(vm->state.t));
	return true;
}

bool
lm_t0_op_get_location_or_nil(lm_t *vm, const insn_t *in)
{
	run_t r;

	return run_start(vm, in, 2, &r) &&
	    run_end(vm, in, &r, get_location(vm, in, &r));
}

/*
 * Step 5 of 20.4: whether the indicator list s holds i. The link being
 * tested is pushed across its CAR step; at a match it stays pushed (the
 * caller's POP1TJ pops it), otherwise it is popped back for the CDR step.
 */
static bool
getl_member(lm_t *vm, const insn_t *in, run_t *r, lm_q_t s, lm_q_t i,
    bool *found)
{
	*found = false;
	vm->state.t = s;
	r->walking = s;
	while (!is_nil(vm, vm->state.t)) {
		if (!lm_t0_push(vm, in, vm->state.t) || !lm_t0_car_step(vm, in))
			return false;
		if (same_object(vm->state.t, i)) {
			*found = true;
			return true;
		}
		if (!pop_typed(vm, in, &vm->state.t) || !cdr_step(vm, in, r))
			return false;
	}
	return true;
}

/*
 * GETL (20.4) from step 3, on the property list in t and the indicator
 * list s: the plist tail at the first indicator s holds, or NIL. The
 * current link l is pushed while s is searched.
 */
static bool
getl_walk(lm_t *vm, const insn_t *in, run_t *r, lm_q_t s)
{
	lm_q_t i, link;
	bool found;

	while (!is_nil(vm, vm->state.t)) {
		if (!lm_t0_push(vm, in, vm->state.t) || !lm_t0_car_step(vm, in))
			return false;
		i = vm->state.t;
		if (!getl_member(vm, in, r, s, i, &found))
			return false;
		if (found) /* POP1TJ: drop the indicator-list link, l is the result */
			return lm_t0_pop(vm, in, &link) &&
			    pop_typed(vm, in, &vm->state.t);
		/* Step 6: past the indicator and its value. */
		if (!pop_typed(vm, in, &vm->state.t))
			return false;
		r->walking = vm->state.t;
		if (!cdr_step(vm, in, r) || !cdr_step(vm, in, r))
			return false;
	}
	return true;
}

static bool
getl(lm_t *vm, const insn_t *in, run_t *r)
{
	lm_q_t s, o, p;

	if (!pop_typed(vm, in, &s) || !pop_typed(vm, in, &o) ||
	    !property_list(vm, in, r, o, INVOKE_GETL, &p))
		return false;
	vm->state.t = p;
	return getl_walk(vm, in, r, s);
}

/* GETL, MISC 209. */
bool
lm_t0_op_getl(lm_t *vm, const insn_t *in)
{
	run_t r;

	return run_start(vm, in, 2, &r) && run_end(vm, in, &r, getl(vm, in, &r));
}

/*
 * Steps 3 and 4 of 20.5: t := the c-th cdr of t, or NIL once the walk
 * reaches NIL. The safe CDR (CDR-SAFE) keeps its type test in M-1, the
 * register holding c, so after its first run c is the data type of the
 * link it walked from: a list repeats the walk, and a non-list's safe CDR
 * is NIL, which ends it (20.5, PQ6).
 */
static bool
nthcdr_walk(lm_t *vm, const insn_t *in, run_t *r, uint32_t c, bool safe)
{
	r->walking = vm->state.t;
	if (c == 0)
		return true;
	for (;;) {
		if (is_nil(vm, vm->state.t))
			return true;
		if (!safe) {
			if (!cdr_step(vm, in, r))
				return false;
		} else {
			c = lm_q_data_type(vm->state.t);
			if (c != LM_DTP_LIST)
				vm->state.t = nil(vm);
			else if (!cdr_step(vm, in, r))
				return false;
		}
		if (c <= 1)
			return true;
		c--;
	}
}

/*
 * Steps 1 and 2 of 20.5: the list popped into t; the count n at sp must
 * be a fixnum with BOXED-SIGN-BIT clear, else the row's trap with n at
 * sp; then n is popped and *c is its pointer.
 */
static bool
pop_count(lm_t *vm, const insn_t *in, const nth_row_t *row, uint32_t *c)
{
	lm_q_t n;

	if (!pop_typed(vm, in, &vm->state.t) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &n))
		return false;
	if (!fixnum_word(n))
		return lm_t0_trap(vm, in, row->not_fixnum, typed_pointer(n));
	if (lm_q_pointer(n) & BOXED_SIGN_BIT)
		return lm_t0_trap(vm, in, row->negative, typed_pointer(n));
	vm->state.sp--;
	*c = lm_q_pointer(n);
	return true;
}

/* NTH-SAFE's CAR-SAFE (20.5): NIL for a non-list, else the CAR step. */
static bool
safe_car_step(lm_t *vm, const insn_t *in)
{
	if (lm_q_data_type(vm->state.t) == LM_DTP_LIST)
		return lm_t0_car_step(vm, in);
	vm->state.t = nil(vm);
	return true;
}

static bool
nth_body(lm_t *vm, const insn_t *in, run_t *r, const nth_row_t *row)
{
	uint32_t c;

	if (!pop_count(vm, in, row, &c) ||
	    !nthcdr_walk(vm, in, r, c, row->safe))
		return false;
	if (!row->nth)
		return true;
	return row->safe ? safe_car_step(vm, in) : lm_t0_car_step(vm, in);
}

static bool
nth_row(lm_t *vm, const insn_t *in, const nth_row_t *row)
{
	run_t r;

	return run_start(vm, in, 2, &r) &&
	    run_end(vm, in, &r, nth_body(vm, in, &r, row));
}

/* NTHCDR, MISC 272. */
bool
lm_t0_op_nthcdr(lm_t *vm, const insn_t *in)
{
	return nth_row(vm, in, &NTHCDR);
}

/* NTH, MISC 271. */
bool
lm_t0_op_nth(lm_t *vm, const insn_t *in)
{
	return nth_row(vm, in, &NTH);
}

/* NTHCDR-SAFE, MISC 520. */
bool
lm_t0_op_nthcdr_safe(lm_t *vm, const insn_t *in)
{
	return nth_row(vm, in, &NTHCDR_SAFE);
}

/* NTH-SAFE, MISC 521. */
bool
lm_t0_op_nth_safe(lm_t *vm, const insn_t *in)
{
	return nth_row(vm, in, &NTH_SAFE);
}

/* Support-vector entry i (17.2): a TRANSPORT read, its typed pointer. */
static bool
support_entry(lm_t *vm, const insn_t *in, uint32_t i, lm_q_t *q)
{
	lm_vaddr_t va;

	if (!lm_t0_form_address(vm, in,
	    lm_q_pointer(vm->a_memory[LM_AM_A_V_SUPPORT_ENTRY_VECTOR]), i, &va) ||
	    !lm_t0_read_typed(vm, in, va, LM_KIND_TRANSPORT, vm->state.t, q,
	    NULL))
		return false;
	*q = typed_pointer(*q);
	return true;
}

/*
 * The structure path of 20.7: whether the named structure x is of type y
 * or includes it, following element 13 of each description (PQ2). x and y
 * are pushed across each GET and NTH walk and popped back.
 */
static bool
structure_typep(lm_t *vm, const insn_t *in, run_t *r, lm_q_t x, lm_q_t y)
{
	lm_q_t n, ds;

	if (!lm_t0_named_structure_name(vm, in, x, &n))
		return false;
	vm->state.t = n; /* NAMED-STRUCTURE-P's result, as at step 6's loop */
	for (;;) {
		if (same_object(n, y)) {
			vm->state.t = truth(vm, true);
			return true;
		}
		if (!lm_t0_push(vm, in, x) || !lm_t0_push(vm, in, y) ||
		    !support_entry(vm, in, SVC_DEFSTRUCT_DESCRIPTION, &ds) ||
		    !get(vm, in, r, n, ds, nil(vm)))
			return false;
		/* Unless d is NIL, t := (CAR (NTH 13 d)): NTHCDR, NTH's CAR, a CAR. */
		if (!is_nil(vm, vm->state.t)) {
			if (!nthcdr_walk(vm, in, r, DESCRIPTION_INCLUDE, false))
				return false;
			if (!lm_t0_car_step(vm, in)) /* NTH 13 d */
				return false;
			if (!lm_t0_car_step(vm, in)) /* its CAR */
				return false;
		}
		if (!pop_typed(vm, in, &y) || !pop_typed(vm, in, &x))
			return false;
		if (is_nil(vm, vm->state.t))
			return true;
		n = vm->state.t;
	}
}

/*
 * The flavor path of 20.7: whether y is among the names of the instance
 * x's flavor components, the list at word 14 of its descriptor, by MEMQ
 * (12.11) with the row's budget.
 */
static bool
flavor_typep(lm_t *vm, const insn_t *in, run_t *r, lm_q_t x, lm_q_t y)
{
	lm_q_t h, w, car;
	lm_vaddr_t va;

	if (!lm_t0_read_typed(vm, in, lm_q_pointer(x), LM_KIND_TRANSPORT_HEADER,
	    vm->state.t, &h, NULL) ||
	    !lm_t0_form_address(vm, in, lm_q_pointer(h),
	    DESCRIPTOR_DEPENDS_ON_ALL, &va) ||
	    !lm_t0_read_typed(vm, in, va, LM_KIND_TRANSPORT, vm->state.t, &w,
	    NULL))
		return false;
	vm->state.t = nil(vm);
	if (lm_q_data_type(w) != LM_DTP_LIST)
		return true;
	vm->state.t = typed_pointer(w);
	r->walking = vm->state.t;
	while (!is_nil(vm, vm->state.t)) {
		if (!car_and_cdr_step(vm, in, r, &car))
			return false;
		if (same_object(car, y)) {
			vm->state.t = truth(vm, true);
			return true;
		}
	}
	return true;
}

static bool
typep(lm_t *vm, const insn_t *in, run_t *r)
{
	lm_q_t y, x;

	if (!pop_typed(vm, in, &y) || !pop_typed(vm, in, &x))
		return false;
	switch (lm_q_data_type(x)) {
	case LM_DTP_ARRAY_POINTER:
		return structure_typep(vm, in, r, x, y);
	case LM_DTP_INSTANCE:
		return flavor_typep(vm, in, r, x, y);
	default:
		vm->state.t = nil(vm);
		return true;
	}
}

/* TYPEP-STRUCTURE-OR-FLAVOR, MISC 511. */
bool
lm_t0_op_typep_structure_or_flavor(lm_t *vm, const insn_t *in)
{
	run_t r;

	return run_start(vm, in, 2, &r) && run_end(vm, in, &r, typep(vm, in, &r));
}
