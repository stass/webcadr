/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The data movement, list and predicate operations of
 * docs/instruction-contract.md section 12, built on the run loop's fetch,
 * store and delivery (src/core/interp.c). Section numbers below are the
 * contract's.
 *
 * The list operations are made of three steps on t: the CAR step (12.3),
 * the CDR step (12.4) and the CAR-and-CDR step (12.5). A step that traps
 * leaves the state the contract defines at the trap and stops, the error
 * handler (S3) not existing yet. The continuation 12.2 hands the trap
 * package (the live values in M-A to M-D and VMA at the trap sites of its
 * table) is not recorded yet: those values are host locals here (TODO.md).
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * The most links MEMQ follows: one per word of the 2^24-word virtual
 * address space, so a walk that reaches it is on a circular list (12.11).
 */
#define MEMQ_MAX_LINKS (1u << 24)

/* A symbol's property-list cell, from its pointer (12.4, QCDPRP). */
#define SYMBOL_PLIST_CELL 3u

/* The data-type codes above DTP-CHARACTER are unused (word.json). */
_Static_assert(LM_DTP_CHARACTER == 28, "the unused data-type codes are 29-31");

/* NIL's typed pointer (12.2). */
static lm_q_t
nil(const lm_t *vm)
{
	return typed_pointer(vm->nil);
}

static bool
is_nil(const lm_t *vm, lm_q_t q)
{
	return typed_pointer(q) == nil(vm);
}

/* T or NIL, as typed pointers. */
static lm_q_t
truth(const lm_t *vm, bool value)
{
	return value ? typed_pointer(vm->true_value) : nil(vm);
}

/* Whether a and b are the same object: their typed pointers (12.2). */
static bool
same_object(lm_q_t a, lm_q_t b)
{
	return typed_pointer(a) == typed_pointer(b);
}

/*
 * NIL and T come from the boot contract (S3.1); an operation that may
 * produce or test either stops before it starts while they are unknown.
 */
static bool
nil_t_known(lm_t *vm, const insn_t *in)
{
	if (vm->nil_known && vm->true_known)
		return true;
	return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "NIL and T need the boot contract (A-V-NIL, A-V-TRUE; S3.1)", NULL, 0);
}

/* A raw pop whose typed pointer becomes t (12.7, 12.10). */
static bool
pop_into_t(lm_t *vm, const insn_t *in)
{
	lm_q_t q;

	if (!pop(vm, in, &q))
		return false;
	vm->state.t = typed_pointer(q);
	return true;
}

/* The argument-type trap (12.2): t is the object it could not take. */
static bool
argtyp(lm_t *vm, const insn_t *in)
{
	return trap(vm, in, "ARGTYP", 0);
}

/* A typed (TRANSPORT) read of va into t; a transport trap keeps t. */
static bool
read_into_t(lm_t *vm, const insn_t *in, lm_vaddr_t va)
{
	lm_q_t q;

	if (!read_typed(vm, in, va, LM_KIND_TRANSPORT, vm->state.t, &q,
	    NULL))
		return false;
	vm->state.t = typed_pointer(q);
	return true;
}

/*
 * The error modes (12.2): what the CAR or CDR of a symbol or a number
 * gives, by the 2-bit field of %MODE-FLAGS at pos/mask.
 */
typedef enum {
	MODE_TRAP,       /* the argument-type trap */
	MODE_NIL,        /* NIL */
	MODE_NIL_IF_NIL, /* NIL for NIL, else the trap */
	MODE_SAME,       /* the object itself */
	MODE_PLIST       /* NIL for NIL, else the property list */
} mode_result_t;

typedef struct error_mode {
	uint32_t      pos;
	uint32_t      mask;
	mode_result_t result[4]; /* by the field's value */
} error_mode_t;

static const error_mode_t CAR_OF_SYMBOL = {
	LM_M_FLAGS_CAR_SYM_MODE_POS, LM_M_FLAGS_CAR_SYM_MODE_MASK,
	{MODE_TRAP, MODE_NIL_IF_NIL, MODE_NIL, MODE_TRAP},
};
/* Mode 2 traps, whatever the field's comment says (12.3). */
static const error_mode_t CAR_OF_NUMBER = {
	LM_M_FLAGS_CAR_NUM_MODE_POS, LM_M_FLAGS_CAR_NUM_MODE_MASK,
	{MODE_TRAP, MODE_NIL, MODE_TRAP, MODE_TRAP},
};
/* Mode 2 is the symbol itself, as the microcode does (12.4, U7). */
static const error_mode_t CDR_OF_SYMBOL = {
	LM_M_FLAGS_CDR_SYM_MODE_POS, LM_M_FLAGS_CDR_SYM_MODE_MASK,
	{MODE_TRAP, MODE_NIL_IF_NIL, MODE_SAME, MODE_PLIST},
};
static const error_mode_t CDR_OF_NUMBER = {
	LM_M_FLAGS_CDR_NUM_MODE_POS, LM_M_FLAGS_CDR_NUM_MODE_MASK,
	{MODE_TRAP, MODE_NIL, MODE_TRAP, MODE_TRAP},
};

/*
 * Applies the error mode to t, read from the state each time. The
 * property list (cdr-of-symbol mode 3) is the CDR step again on a
 * locative to the symbol's property-list cell, which is t at a trap in
 * its read.
 */
static bool
by_error_mode(lm_t *vm, const insn_t *in, const error_mode_t *m)
{
	lm_q_t flags;
	lm_vaddr_t cell;
	lm_mem_status_t status = lm_mem_read(LM_MVAR_MODE_FLAGS, &flags);

	if (status != LM_MEM_OK)
		return mem_stop(vm, in, status, "the read of %MODE-FLAGS stopped");
	switch (m->result[lm_field_get(flags, m->pos, m->mask)]) {
	case MODE_NIL:
		vm->state.t = nil(vm);
		return true;
	case MODE_NIL_IF_NIL:
		return is_nil(vm, vm->state.t) || argtyp(vm, in);
	case MODE_SAME:
		return true;
	case MODE_PLIST:
		if (is_nil(vm, vm->state.t))
			return true;
		if (!form_address(vm, in, lm_q_pointer(vm->state.t),
		    SYMBOL_PLIST_CELL, &cell))
			return false;
		vm->state.t = lm_q_make(0, LM_DTP_LOCATIVE, cell);
		return read_into_t(vm, in, cell);
	case MODE_TRAP:
		break;
	}
	return argtyp(vm, in);
}

static bool
instance_stop(lm_t *vm, const insn_t *in)
{
	return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "the CAR or CDR of an instance sends it a message (S2.7; instruction contract 12.13)",
	    NULL, vm->state.t);
}

/* The CAR step (12.3): t := the car of t. */
static bool
car_step(lm_t *vm, const insn_t *in)
{
	switch (lm_q_data_type(vm->state.t)) {
	case LM_DTP_LIST:
	case LM_DTP_LOCATIVE:
		return read_into_t(vm, in, lm_q_pointer(vm->state.t));
	case LM_DTP_SYMBOL:
		return by_error_mode(vm, in, &CAR_OF_SYMBOL);
	case LM_DTP_FIX:
	case LM_DTP_EXTENDED_NUMBER:
	case LM_DTP_CHARACTER:
		return by_error_mode(vm, in, &CAR_OF_NUMBER);
	case LM_DTP_INSTANCE:
		return instance_stop(vm, in);
	default:
		return argtyp(vm, in);
	}
}

/*
 * Part 2 of the CDR step on a list (12.4): by the CDR code of w, the word
 * of t's cell, read at location loc.
 */
static bool
cdr_by_code(lm_t *vm, const insn_t *in, lm_q_t w, lm_vaddr_t loc)
{
	lm_vaddr_t next;

	switch (lm_q_cdr_code(w)) {
	case LM_CDR_NEXT:
		if (!form_address(vm, in, loc, 1, &next))
			return false;
		vm->state.t = lm_q_with_pointer(vm->state.t, next);
		return true;
	case LM_CDR_NIL:
		vm->state.t = nil(vm);
		return true;
	case LM_CDR_NORMAL:
		return form_address(vm, in, loc, 1, &next) &&
		    read_into_t(vm, in, next);
	default: /* LM_CDR_ERROR: the argument is VMA, loc with t's type */
		return trap(vm, in, "BAD-CDR-CODE",
		    lm_q_make(0, lm_q_data_type(vm->state.t), loc));
	}
}

/* The CDR step (12.4): t := the cdr of t. */
static bool
cdr_step(lm_t *vm, const insn_t *in)
{
	lm_q_t w;
	lm_vaddr_t loc;

	switch (lm_q_data_type(vm->state.t)) {
	case LM_DTP_LIST:
		return read_typed(vm, in, lm_q_pointer(vm->state.t),
		    LM_KIND_TRANSPORT_CDR, vm->state.t, &w, &loc) &&
		    cdr_by_code(vm, in, w, loc);
	case LM_DTP_LOCATIVE:
		return read_into_t(vm, in, lm_q_pointer(vm->state.t));
	case LM_DTP_SYMBOL:
		return by_error_mode(vm, in, &CDR_OF_SYMBOL);
	case LM_DTP_FIX:
	case LM_DTP_EXTENDED_NUMBER:
	case LM_DTP_CHARACTER:
		return by_error_mode(vm, in, &CDR_OF_NUMBER);
	case LM_DTP_INSTANCE:
		return instance_stop(vm, in);
	default:
		return argtyp(vm, in);
	}
}

/*
 * The CAR-and-CDR step (12.5): *car := the car of t, t := its cdr. A list
 * cell is read once: its CDR code is taken from the word read unless that
 * read followed a forward, when the whole CDR step runs. The read followed
 * none exactly when it ended where it started: a chain of forwards cannot
 * return to its first word without exceeding the funnel's forward limit.
 */
static bool
car_and_cdr_step(lm_t *vm, const insn_t *in, lm_q_t *car)
{
	lm_q_t t = vm->state.t, w;
	lm_vaddr_t loc;

	switch (lm_q_data_type(t)) {
	case LM_DTP_LIST:
		if (!read_typed(vm, in, lm_q_pointer(t), LM_KIND_TRANSPORT,
		    t, &w, &loc))
			return false;
		*car = typed_pointer(w);
		return loc == lm_q_pointer(t) ? cdr_by_code(vm, in, w, loc) :
		    cdr_step(vm, in);
	case LM_DTP_GC_FORWARD:
	case LM_DTP_EXTERNAL_VALUE_CELL_POINTER:
	case LM_DTP_ONE_Q_FORWARD:
	case LM_DTP_HEADER_FORWARD:
	case LM_DTP_BODY_FORWARD:
	case LM_DTP_SELF_REF_POINTER:
		break;
	default:
		if (lm_q_data_type(t) > LM_DTP_CHARACTER) /* unused codes */
			break;
		/* CARCDR-NOT-LIST: t saved on the stack across the CAR step. */
		if (!push(vm, in, t) || !car_step(vm, in))
			return false;
		*car = vm->state.t;
		return pop_into_t(vm, in) && cdr_step(vm, in);
	}
	return stop_at(vm, in, LM_STOP_HALT,
	    "the CAR and CDR of a forward or an unused data type: the microcode halts (ILLOP)",
	    NULL, t);
}

/* Runs CAR ('a') and CDR ('d') steps on t, in the order written. */
static bool
run_steps(lm_t *vm, const insn_t *in, const char *steps)
{
	for (const char *s = steps; *s != '\0'; s++)
		if (!(*s == 'a' ? car_step(vm, in) : cdr_step(vm, in)))
			return false;
	return true;
}

/* CAR to CDDR (12.6): fetch, the steps, deliver. */
static bool
main_cxr(lm_t *vm, const insn_t *in, const char *steps)
{
	return nil_t_known(vm, in) && fetch_operand(vm, in) &&
	    run_steps(vm, in, steps) && deliver(vm, in);
}

bool op_car(lm_t *vm, const insn_t *in) { return main_cxr(vm, in, "a"); }
bool op_cdr(lm_t *vm, const insn_t *in) { return main_cxr(vm, in, "d"); }
bool op_caar(lm_t *vm, const insn_t *in) { return main_cxr(vm, in, "aa"); }
bool op_cadr(lm_t *vm, const insn_t *in) { return main_cxr(vm, in, "da"); }
bool op_cdar(lm_t *vm, const insn_t *in) { return main_cxr(vm, in, "ad"); }
bool op_cddr(lm_t *vm, const insn_t *in) { return main_cxr(vm, in, "dd"); }

/* CADDR and CADDDR (12.7): pop the argument, the steps, deliver. */
static bool
misc_cxr(lm_t *vm, const insn_t *in, const char *steps)
{
	return nil_t_known(vm, in) && pop_into_t(vm, in) &&
	    run_steps(vm, in, steps) && deliver(vm, in);
}

bool op_caddr(lm_t *vm, const insn_t *in) { return misc_cxr(vm, in, "dda"); }
bool op_cadddr(lm_t *vm, const insn_t *in) { return misc_cxr(vm, in, "ddda"); }

/* SETE-CDR and SETE-CDDR (12.8): fetch, the steps, store to the operand. */
static bool
sete_cxr(lm_t *vm, const insn_t *in, const char *steps)
{
	return nil_t_known(vm, in) && fetch_operand(vm, in) &&
	    run_steps(vm, in, steps) && store_operand(vm, in);
}

bool op_sete_cdr(lm_t *vm, const insn_t *in) { return sete_cxr(vm, in, "d"); }
bool op_sete_cddr(lm_t *vm, const insn_t *in) { return sete_cxr(vm, in, "dd"); }

/* SET-NIL (12.9): t := NIL, stored to the operand. */
bool
op_set_nil(lm_t *vm, const insn_t *in)
{
	if (!nil_t_known(vm, in))
		return false;
	vm->state.t = nil(vm);
	return store_operand(vm, in);
}

/* SET-ZERO (12.9): t := FIX 0, stored to the operand. */
bool
op_set_zero(lm_t *vm, const insn_t *in)
{
	vm->state.t = lm_q_make(0, LM_DTP_FIX, 0);
	return store_operand(vm, in);
}

/*
 * PUSH-E (12.9): push a locative to the operand's address, t unchanged.
 * A FEF slot's address is where a TRANSPORT-WRITE read of it ends; a
 * LOCAL or ARG slot's is its PDL address, and the push marks the frame's
 * entry state (a pointer into the frame exists). Registers 4 and 7 trap.
 */
bool
op_push_e(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t va, at, entry_at;
	lm_q_t q, entry;
	lm_mem_status_t status;

	switch (run_mode(&in->op)) {
	case LM_AMODE_FEF:
		return fef_address(vm, in, &va) &&
		    read_typed(vm, in, va, LM_KIND_TRANSPORT_WRITE,
		    vm->state.t, &q, &at) &&
		    push(vm, in, lm_q_make(LM_CDR_NEXT, LM_DTP_LOCATIVE, at));
	case LM_AMODE_LOCAL:
		if (!local_address(vm, in, &va))
			return false;
		break;
	case LM_AMODE_ARG:
		if (!arg_address(vm, in, &va))
			return false;
		break;
	case LM_AMODE_QAQT:
	case LM_AMODE_SELF:
	case LM_AMODE_SELF_MAP:
	case LM_AMODE_PDL_POP:
	case LM_AMODE_UNDEFINED:
		return trap(vm, in, "ILLEGAL-INSTRUCTION", 0);
	case LM_AMODE_NONE:
	case LM_AMODE_COUNT:
	default:
		return stop_at(vm, in, LM_STOP_FAULT,
		    "PUSH-E with no address mode", NULL, 0);
	}
	if (!push(vm, in, lm_q_make(LM_CDR_NEXT, LM_DTP_LOCATIVE, va)) ||
	    !pdl_address(vm, in, vm->state.ap, LM_LP_ENTRY_STATE,
	    &entry_at))
		return false;
	if ((status = lm_mem_read(entry_at, &entry)) != LM_MEM_OK ||
	    (status = lm_mem_write(entry_at,
	    entry | LM_LP_ENS_UNSAFE_REST_ARG_MASK)) != LM_MEM_OK)
		return mem_stop(vm, in, status,
		    "the entry state's update stopped");
	return true;
}

/* PUSH-NUMBER (12.10): push FIX n/NEXT, n the low 9 bits; t := it too. */
bool
op_push_number(lm_t *vm, const insn_t *in)
{
	lm_q_t word = lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, in->op.raw & 0777u);

	if (!push(vm, in, word))
		return false;
	vm->state.t = word;
	return true;
}

/*
 * PUSH-CDR-STORE-CAR-IF-CONS (12.10): pop; for a list, push its cdr,
 * store its car to the operand and leave T; otherwise leave NIL.
 */
bool
op_push_cdr_store_car_if_cons(lm_t *vm, const insn_t *in)
{
	lm_q_t car;

	if (!nil_t_known(vm, in) || !pop_into_t(vm, in))
		return false;
	if (lm_q_data_type(vm->state.t) != LM_DTP_LIST) {
		vm->state.t = nil(vm);
		return true;
	}
	if (!car_and_cdr_step(vm, in, &car) || !push(vm, in, vm->state.t))
		return false;
	vm->state.t = car;
	if (!store_operand(vm, in))
		return false;
	vm->state.t = truth(vm, true);
	return true;
}

/* EQ, ND2 (12.11): fetch, pop, t := whether they are the same object. */
bool
op_eq(lm_t *vm, const insn_t *in)
{
	lm_q_t q;

	if (!nil_t_known(vm, in) || !fetch_operand(vm, in) ||
	    !pop(vm, in, &q))
		return false;
	vm->state.t = truth(vm, same_object(q, vm->state.t));
	return true;
}

/* EQ, MISC 411 (12.11): pop the second argument, then the first. */
bool
op_misc_eq(lm_t *vm, const insn_t *in)
{
	lm_q_t a, b;

	if (!nil_t_known(vm, in) || !pop(vm, in, &b) ||
	    !pop(vm, in, &a))
		return false;
	vm->state.t = truth(vm, same_object(a, b));
	return deliver(vm, in);
}

/* NOT and NULL, MISC 226 (12.11). */
bool
op_not(lm_t *vm, const insn_t *in)
{
	lm_q_t q;

	if (!nil_t_known(vm, in) || !pop(vm, in, &q))
		return false;
	vm->state.t = truth(vm, is_nil(vm, q));
	return deliver(vm, in);
}

/* ATOM, MISC 227 (12.11; the atom types of section 7). */
bool
op_atom(lm_t *vm, const insn_t *in)
{
	lm_q_t q;

	if (!nil_t_known(vm, in) || !pop(vm, in, &q))
		return false;
	switch (atom_class(q)) {
	case ATOM_NO:
		vm->state.t = nil(vm);
		break;
	case ATOM_YES:
		vm->state.t = truth(vm, true);
		break;
	case ATOM_HALTS:
	default:
		return stop_at(vm, in, LM_STOP_HALT,
		    "ATOM of a data type that is neither an atom nor a list: the microcode halts (ILLOP)",
		    NULL, typed_pointer(q));
	}
	return deliver(vm, in);
}

/* MEMQ's state at the instruction's start: sp, t, and its two arguments. */
typedef struct memq_start {
	lm_vaddr_t sp;
	lm_q_t     t;
	lm_q_t     x;
	lm_q_t     list;
} memq_start_t;

static bool
memq_unbounded(lm_t *vm, const insn_t *in, const memq_start_t *start)
{
	lm_mem_status_t status;

	if ((status = lm_mem_write(start->sp - 1, start->x)) != LM_MEM_OK ||
	    (status = lm_mem_write(start->sp, start->list)) != LM_MEM_OK)
		return mem_stop(vm, in, status, "restoring MEMQ's arguments stopped");
	vm->state.sp = start->sp;
	vm->state.t = start->t;
	vm->state.pc = in->pc;
	return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "MEMQ's list did not end within 2^24 links (instruction contract 12.11)",
	    NULL, typed_pointer(start->list));
}

/*
 * MEMQ, MISC 264 (12.11): the first link of LIST whose car is X, or NIL.
 * A walk of MEMQ_MAX_LINKS links does not end (a circular list): it stops
 * with the state as at the instruction's start, the two arguments written
 * back where CARCDR-NOT-LIST's push may have overwritten them.
 */
bool
op_memq(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t sp = vm->state.sp;
	const lm_q_t t = vm->state.t;
	lm_q_t list, x, car, link;

	if (!nil_t_known(vm, in) || !pop(vm, in, &list) ||
	    !pop(vm, in, &x))
		return false;
	vm->state.t = typed_pointer(list);
	for (uint32_t links = 0; !is_nil(vm, vm->state.t); links++) {
		if (links == MEMQ_MAX_LINKS)
			return memq_unbounded(vm, in, &(memq_start_t){
			    .sp = sp, .t = t, .x = x, .list = list});
		link = vm->state.t;
		if (!car_and_cdr_step(vm, in, &car))
			return false;
		if (same_object(car, x)) {
			vm->state.t = link;
			break;
		}
	}
	return deliver(vm, in);
}

/*
 * POPPDL-n, MISC 146, 148 and 153 (12.12): pop n words, n the misc number's low
 * four bits, then flush each open call block left above sp. Each new
 * ipmark must lie below the old one and not below ap; the call-state
 * words read lie at or below the sp the instruction started with.
 */
bool
op_poppdl(lm_t *vm, const insn_t *in)
{
	uint32_t n = in->op.misc & 017u;
	lm_vaddr_t sp, last;
	lm_q_t call_state;
	int64_t next;

	if (n > 0 && !pdl_address(vm, in, vm->state.sp,
	    -(int64_t)(n - 1), &last))
		return false;
	sp = vm->state.sp - n;
	while (sp < vm->state.ipmark) {
		if (vm->state.ap == vm->state.ipmark) {
			vm->state.sp = sp;
			return trap(vm, in, "ILLEGAL-INSTRUCTION", 0);
		}
		if (!pdl_read(vm, in, vm->state.ipmark, LM_LP_CALL_STATE,
		    &call_state))
			return false;
		next = (int64_t)vm->state.ipmark -
		    LM_FIELD_GET(call_state, LP_CLS_DELTA_TO_OPEN_BLOCK);
		if (next >= (int64_t)vm->state.ipmark ||
		    next < (int64_t)vm->state.ap) {
			vm->state.sp = sp;
			return stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "an open call block's delta does not lead down to the frame (12.12)",
			    NULL, vm->state.ipmark);
		}
		vm->state.ipmark = (lm_vaddr_t)next;
	}
	vm->state.sp = sp;
	return deliver(vm, in);
}

/*
 * %P-CONTENTS-OFFSET, MISC 343 (12.12): the word at offset o from where
 * a TRANSPORT-HEADER read of p ends, the sum wrapping in the 25-bit
 * pointer. t is set only at the end: a trap in either read keeps it.
 */
bool
op_p_contents_offset(lm_t *vm, const insn_t *in)
{
	lm_q_t o, p, q;
	lm_vaddr_t loc;

	if (!pop(vm, in, &o) || !pop(vm, in, &p) ||
	    !read_typed(vm, in, lm_q_pointer(p), LM_KIND_TRANSPORT_HEADER,
	    vm->state.t, &q, &loc) ||
	    !read_typed(vm, in, (loc + lm_q_pointer(o)) & LM_Q_POINTER_MASK,
	    LM_KIND_TRANSPORT, vm->state.t, &q, NULL))
		return false;
	vm->state.t = typed_pointer(q);
	return deliver(vm, in);
}

/* %P-DATA-TYPE, MISC 292 (12.12): the data type of the word at p, raw. */
bool
op_p_data_type(lm_t *vm, const insn_t *in)
{
	lm_q_t p, q;
	lm_mem_status_t status;

	if (!pop(vm, in, &p))
		return false;
	if ((status = lm_mem_read(lm_q_pointer(p), &q)) != LM_MEM_OK)
		return mem_stop(vm, in, status, "the %P-DATA-TYPE read stopped");
	vm->state.t = lm_q_make(0, LM_DTP_FIX, lm_q_data_type(q));
	return deliver(vm, in);
}
