/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Callees that are not FEFs (docs/callee-contract.md; section numbers
 * below are that contract's). Activation (op_call.c, instruction contract
 * 14.4) hands the function word to the dispatch of 1.1, which runs the
 * target of its data type until the word is a FEF and the caller has been
 * left once: a symbol stores its function cell (2), a closure, stack
 * closure or entity binds its cells (4.1, 5) and replaces the word with
 * its function. A number called traps (10). A microcode entry (3) enters
 * the frame and runs its misc row as a function (lm_t0_misc_apply), whose
 * D-RETURN delivery returns the frame, so its activation completes in the
 * dispatch (CALLEE_DONE). An interpreted function (9) finishes its frame,
 * opens a micro-to-macro block calling APPLY-LAMBDA with the function and
 * its argument list, and asks the activation loop to activate that block
 * with the micro leave (CALLEE_DONE). The targets of later parts of
 * plan S3.5 (TODO.md) stop LM_STOP_UNIMPLEMENTED naming their part and
 * section: on the first dispatch before the leave; on a redispatch after
 * what the earlier targets did (the slot rewritten, the frame finished,
 * bindings made). A data type the microcode halts on stops LM_STOP_HALT.
 *
 * A closure's list is walked by the CAR-and-CDR step on t (instruction
 * contract 12.5), so from 4.1 on t holds the rest of the list, and a trap
 * or stop there leaves it so (TODO.md: the contract does not say).
 * MAKE-STACK-CLOSURE (4.2) builds the stack closures 4.1 calls, and the
 * higher-context rows (4.3, MISC 192-194) read and write the variables
 * of the creating frames through the environment such a call binds.
 *
 * Bounds. Frame words are read and written through lm_t0_pdl_address,
 * from pdl_origin to sp; MAKE-STACK-CLOSURE checks each slot it writes
 * against the frame's local block (4.2, CE7), so its walk of the closure
 * specification ends within the block. The redispatch chain and a
 * closure's binding list are guest data the CADR walks without a bound;
 * the memory funnel's per-instruction access budget bounds them (TODO.md,
 * plan S3.5), not a count here.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/decode.h"
#include "lm/fef.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/state_layout.h"
#include "lm/word.h"

#include "interp_internal.h"

/* A MICRO-CODE-ENTRY-AREA fixnum is its misc number less this (3 step 6). */
#define U_ENTRY_MISC_BASE 0200u

/* APPLY-LAMBDA's support-vector entry (SVCAPL, 9 step 4). */
#define SVC_APPLY_LAMBDA 3u

/* %%Q-BOXED-SIGN-BIT: a closure specification entry naming a local (4.2). */
#define SPEC_LOCAL_BIT (1u << 24)
/* Bits 0-9 of a specification entry: the argument or local index. */
#define SPEC_INDEX_MASK 01777u
/* MAKE-STACK-CLOSURE's local index: the instruction's bits 0-8. */
#define STACK_CLOSURE_INDEX_MASK 0777u

static lm_q_t
fix(uint32_t n)
{
	return lm_q_make(0, LM_DTP_FIX, n);
}

/* A raw write of the PDL word `index` words from `base` (section 1). */
static bool
pdl_write(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    lm_q_t q)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!lm_t0_pdl_address(vm, in, base, index, &va))
		return false;
	if ((status = lm_mem_write(va, q)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a frame write stopped");
	return true;
}

/* A raw read of a Lisp-visible A-memory or M-memory word. */
static bool
variable_read(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *out)
{
	lm_mem_status_t status = lm_mem_read(va, out);

	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "an A-memory read stopped");
	return true;
}

/*
 * Finish (1.2): ap := s; the entry state keeps bit 16 (a lexpr call) and
 * holds r mod 100 as the argument count.
 */
static bool
finish(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r)
{
	lm_q_t entry;

	vm->state.ap = s;
	if (!lm_t0_pdl_read(vm, in, s, LM_LP_ENTRY_STATE, &entry))
		return false;
	return pdl_write(vm, in, s, LM_LP_ENTRY_STATE,
	    fix(((r << LM_LP_ENS_NUM_ARGS_SUPPLIED_POS) &
	    LM_LP_ENS_NUM_ARGS_SUPPLIED_MASK) | (entry & LM_LP_ENS_LCTYP_MASK)));
}

/*
 * The symbol (2): the word at s := its function cell, read by TRANSPORT,
 * whole; the dispatch then runs again with the same leave.
 */
static bool
function_cell(lm_t *vm, const insn_t *in, lm_vaddr_t s, lm_q_t *fn)
{
	lm_vaddr_t cell;

	return lm_t0_form_address(vm, in, lm_q_pointer(*fn), 2, &cell) &&
	    lm_t0_read_typed(vm, in, cell, LM_KIND_TRANSPORT, vm->state.t, fn,
	    NULL) &&
	    pdl_write(vm, in, s, 0, *fn);
}

/*
 * 4.1 step 4's last element, the lexical environment a: bound to
 * LEXICAL-ENVIRONMENT unless that holds it already.
 */
static bool
bind_environment(lm_t *vm, const insn_t *in, lm_q_t a)
{
	lm_q_t current;

	if (!variable_read(vm, in, LM_AVAR_LEXICAL_ENVIRONMENT, &current))
		return false;
	if (typed_pointer(current) == typed_pointer(a))
		return true;
	return lm_t0_bind_variable(vm, in, LM_AVAR_LEXICAL_ENVIRONMENT, a);
}

/*
 * Calling a closure or stack closure (4.1) whose list (function .
 * bindings) *fn points to; *fn := the function. The list is walked by the
 * CAR-and-CDR step on t, which ends holding the list's last cdr.
 */
static bool
call_closure(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r,
    lm_q_t *fn)
{
	lm_q_t g, a, b;

	vm->state.t = lm_q_make(0, LM_DTP_LIST, lm_q_pointer(*fn));
	if (!finish(vm, in, s, r) || !lm_t0_car_and_cdr_step(vm, in, &g) ||
	    !pdl_write(vm, in, s, 0, typed_pointer(g)))
		return false;
	while (!is_nil(vm, vm->state.t)) {
		if (!lm_t0_car_and_cdr_step(vm, in, &a))
			return false;
		if (is_nil(vm, vm->state.t)) {
			if (!bind_environment(vm, in, a))
				return false;
			break;
		}
		if (!lm_t0_car_and_cdr_step(vm, in, &b) ||
		    !lm_t0_bind_closure_cell(vm, in, lm_vaddr_of(a),
		    lm_q_make(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER,
		    lm_q_pointer(b))))
			return false;
	}
	*fn = g;
	return true;
}

/*
 * The entity (5): SELF bound to it and the two method-search pointers
 * saved, then called as a closure.
 */
static bool
call_entity(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r, lm_q_t *fn)
{
	return finish(vm, in, s, r) &&
	    lm_t0_bind_variable(vm, in, LM_AVAR_SELF, *fn) &&
	    lm_t0_save_variable(vm, in, LM_AVAR_METHOD_SUBROUTINE_POINTER) &&
	    lm_t0_save_variable(vm, in, LM_AVAR_METHOD_SEARCH_POINTER) &&
	    call_closure(vm, in, s, r, fn);
}

/* A number called as a function (10): the frame finished, then the trap. */
static bool
number_called(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r,
    lm_q_t fn)
{
	lm_q_t flags;

	if (!finish(vm, in, s, r) ||
	    !variable_read(vm, in, LM_MVAR_MODE_FLAGS, &flags))
		return false;
	if (flags & LM_M_FLAGS_TRAP_ON_CALL_MASK)
		return lm_t0_trap(vm, in, "CALL-TRAP", 0);
	return lm_t0_trap(vm, in, "NUMBER-CALLED-AS-FUNCTION", fn);
}

/* Word u of the area whose origin the A-memory word `origin` holds, raw. */
static bool
area_word(lm_t *vm, const insn_t *in, unsigned origin, uint32_t u,
    lm_q_t *out)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (!lm_t0_form_address(vm, in, lm_q_pointer(vm->a_memory[origin]), u,
	    &va))
		return false;
	if ((status = lm_mem_read(va, out)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "a microcode entry area read stopped");
	return true;
}

/*
 * Step 9. A misc run here can reach activation again (a D-LAST return);
 * that activation is left to the activation loop (lm_t0_activate), so
 * the host stack does not grow with nested runs. Only rows marked
 * callable run (lm_t0_misc_apply), and each returns the frame; ap still
 * at s or above afterwards means a row was marked wrongly, which stops.
 */
static bool
run_u_entry(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t u, unsigned n,
    uint32_t r, bool *returned)
{
	lm_stop_t *stop = &vm->state.stop;

	if (!lm_t0_misc_apply(vm, in, n, r, DEST_RETURN)) {
		/* Name the entry the misc ran for, keeping an inner one. */
		if (!stop->has_u_entry) {
			stop->has_u_entry = true;
			stop->u_entry = u;
		}
		return false;
	}
	if (vm->state.ap >= s) {
		lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a misc marked callable did not return its microcode entry's frame (callee contract 3 step 9); the address is the misc number",
		    NULL, n);
		stop->has_u_entry = true;
		stop->u_entry = u;
		return false;
	}
	*returned = true;
	return true;
}

/*
 * The microcode entry (3), the caller left. Either the entry is no
 * longer microcoded and *fn is the word to redispatch on (the slot
 * replaced), or the frame is entered and misc n runs with D-RETURN, so
 * its delivery is the return of step 9, and *returned is set.
 */
static bool
call_u_entry(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r,
    lm_q_t *fn, bool *returned)
{
	uint32_t u = lm_q_pointer(*fn);
	lm_q_t count = vm->a_memory[LM_AM_A_AMCENT];
	lm_q_t me, ai, slot, flags;
	uint32_t e = 0;
	unsigned n;

	/*
	 * Step 1 compares u with the word %NUMBER-OF-MICRO-ENTRIES. Comparing
	 * the whole word or its pointer agree unless the word has bits above
	 * the pointer and u is at or past its pointer: that case stops.
	 */
	if (u >= lm_q_pointer(count)) {
		if ((count & ~(lm_q_t)LM_Q_POINTER_MASK) != 0)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a microcode entry at or past %NUMBER-OF-MICRO-ENTRIES's pointer, whose word has bits above the pointer: whether 3 step 1 compares the word or its pointer is unstated; the address is the entry",
			    NULL, u);
		return lm_t0_trap(vm, in, "MICRO-CODE-ENTRY-OUT-OF-RANGE", u);
	}
	if (!area_word(vm, in, LM_AM_A_V_MICRO_CODE_ENTRY_AREA, u, &me))
		return false;
	if (lm_q_data_type(me) != LM_DTP_FIX) {
		/* Step 3 (QME2): replace the slot with me, keeping its CDR code. */
		if (!lm_t0_pdl_read(vm, in, s, 0, &slot))
			return false;
		*fn = lm_q_with_cdr_code(typed_pointer(me), lm_q_cdr_code(slot));
		return pdl_write(vm, in, s, 0, *fn);
	}
	if (!area_word(vm, in, LM_AM_A_V_MICRO_CODE_ENTRY_ARGS_INFO_AREA, u, &ai))
		return false;
	if (LM_FIELD_GET(ai, ARG_DESC_MIN_ARGS) > r)
		e |= LM_M_ESUBS_TOO_FEW_ARGS_MASK;
	if (LM_FIELD_GET(ai, ARG_DESC_MAX_ARGS) < r)
		e |= LM_M_ESUBS_TOO_MANY_ARGS_MASK;
	/* Step 5: unlike finish (1.2), bit 16 is cleared. */
	vm->state.ap = s;
	if (!pdl_write(vm, in, s, LM_LP_ENTRY_STATE,
	    fix((r << LM_LP_ENS_NUM_ARGS_SUPPLIED_POS) &
	    LM_LP_ENS_NUM_ARGS_SUPPLIED_MASK)))
		return false;
	/* Step 6: the misc number, not read from MICRO-CODE-SYMBOL-AREA. */
	n = lm_q_pointer(me) + U_ENTRY_MISC_BASE;
	if (!lm_t0_misc_row(n))
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a microcode entry naming no misc row of the base microcode (callee contract 3 step 6, CE2); the address is the misc number",
		    NULL, n);
	if (!variable_read(vm, in, LM_MVAR_MODE_FLAGS, &flags))
		return false;
	if (flags & LM_M_FLAGS_TRAP_ON_CALL_MASK)
		return lm_t0_trap(vm, in, "CALL-TRAP", 0);
	if (e != 0)
		return lm_t0_push(vm, in, fix(e)) &&
		    lm_t0_trap(vm, in, "FUNCTION-ENTRY", 0);
	return run_u_entry(vm, in, s, u, n, r, returned);
}

/* A row of 1.1 that a later part of plan S3.5 implements. */
static bool
later_part(lm_t *vm, const insn_t *in, const char *what, unsigned type)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, what, NULL, type);
}

/*
 * The activation's leave (14.4 step 3, or the micro leave of 12.3), run
 * at most once per activation (1.1): *leave is 0 once it has run.
 */
static bool
leave_once(lm_t *vm, const insn_t *in, unsigned *leave)
{
	const leave_t kind = (leave_t)*leave;

	if (*leave == 0)
		return true;
	*leave = 0;
	return lm_t0_call_leave(vm, in, kind);
}

/*
 * The interpreted function (9), the caller left. Step 2's argument list:
 * NIL for no arguments; for a lexpr call (LCTYP in the entry state) of
 * one argument, that argument, the rest list; otherwise the arguments
 * themselves from s + 1, a lexpr call's last two CDR codes first set so
 * that the spread arguments and the rest list form one list.
 */
static bool
argument_list(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r,
    lm_q_t *al)
{
	lm_q_t entry, q;
	bool lexpr;

	if (r == 0) {
		*al = nil(vm);
		return true;
	}
	if (!lm_t0_pdl_read(vm, in, s, LM_LP_ENTRY_STATE, &entry))
		return false;
	lexpr = (entry & LM_LP_ENS_LCTYP_MASK) != 0;
	if (lexpr && r == 1) {
		if (!lm_t0_pdl_read(vm, in, s, 1, &q))
			return false;
		*al = typed_pointer(q);
		return true;
	}
	if (lexpr) {
		if (!lm_t0_pdl_read(vm, in, s, r, &q) ||
		    !pdl_write(vm, in, s, r, lm_q_with_cdr_code(q, LM_CDR_ERROR)) ||
		    !lm_t0_pdl_read(vm, in, s, (int64_t)r - 1, &q) ||
		    !pdl_write(vm, in, s, (int64_t)r - 1,
		    lm_q_with_cdr_code(q, LM_CDR_NORMAL)))
			return false;
	}
	*al = lm_q_make(0, LM_DTP_LIST, s + 1);
	return true;
}

/*
 * Steps 1-6 of 9: finish the frame; open a micro-to-macro block (P3ZERO)
 * and push APPLY-LAMBDA's support-vector word, raw and whole, the
 * function and the argument list; then MMJCALR with only QMDDR, which
 * makes the block's destination D-RETURN and asks the activation loop to
 * activate it with the micro leave, which leaves this frame.
 */
static bool
call_interpreted(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r)
{
	static const uint16_t d_return[] = {LM_TOKEN_QMDDR};
	lm_q_t fn, al, apply;

	return finish(vm, in, s, r) && lm_t0_pdl_read(vm, in, s, 0, &fn) &&
	    argument_list(vm, in, s, r, &al) && lm_t0_ucall_open(vm, in) &&
	    area_word(vm, in, LM_AM_A_V_SUPPORT_ENTRY_VECTOR, SVC_APPLY_LAMBDA,
	    &apply) && lm_t0_push(vm, in, apply) &&
	    lm_t0_push(vm, in, lm_q_with_cdr_code(typed_pointer(fn),
	    LM_CDR_NEXT)) &&
	    lm_t0_push(vm, in, lm_q_with_cdr_code(al, LM_CDR_NIL)) &&
	    lm_t0_ucall(vm, in, 2, d_return, 1);
}

/*
 * The dispatch loop: true with *fn a FEF pointer and the caller left, or
 * with *done set when a microcode entry has run and returned or an
 * interpreted function has asked for its call of APPLY-LAMBDA.
 */
static bool
dispatch(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r, lm_q_t *fn,
    leave_t kind, bool *done)
{
	/*
	 * The leave still to run, 0 once it has: each row whose "Leave first"
	 * column says yes runs it through leave_once before its target, so a
	 * redispatch never leaves twice.
	 */
	unsigned leave = kind;

	for (;;) {
		unsigned type = lm_q_data_type(*fn);
		bool ok;

		switch (type) {
		case LM_DTP_FEF_POINTER:
			return leave_once(vm, in, &leave);
		case LM_DTP_SYMBOL:
			ok = function_cell(vm, in, s, fn);
			break;
		case LM_DTP_CLOSURE:
		case LM_DTP_STACK_CLOSURE:
			ok = leave_once(vm, in, &leave) &&
			    call_closure(vm, in, s, r, fn);
			break;
		case LM_DTP_ENTITY:
			ok = leave_once(vm, in, &leave) &&
			    call_entity(vm, in, s, r, fn);
			break;
		case LM_DTP_FIX:
		case LM_DTP_EXTENDED_NUMBER:
		case LM_DTP_SMALL_FLONUM:
		case LM_DTP_CHARACTER:
			return leave_once(vm, in, &leave) &&
			    number_called(vm, in, s, r, *fn);
		case LM_DTP_U_ENTRY:
			ok = leave_once(vm, in, &leave) &&
			    call_u_entry(vm, in, s, r, fn, done);
			if (ok && *done)
				return true;
			break;
		case LM_DTP_LIST:
		case LM_DTP_LOCATIVE:
			*done = true;
			return leave_once(vm, in, &leave) &&
			    call_interpreted(vm, in, s, r);
		case LM_DTP_INSTANCE:
			return later_part(vm, in,
			    "a call to an instance: S3.5 part 5 (callee contract 6); the address is its data type",
			    type);
		case LM_DTP_SELECT_METHOD:
			return later_part(vm, in,
			    "a call to a select-method: S3.5 part 6 (callee contract 7); the address is its data type",
			    type);
		case LM_DTP_ARRAY_POINTER:
			return later_part(vm, in,
			    "a call to an array: S3.5 part 7 (callee contract 8); the address is its data type",
			    type);
		case LM_DTP_STACK_GROUP:
			return later_part(vm, in,
			    "a call to a stack group: S3.7 (stack-group contract 8.3); the address is its data type",
			    type);
		default:
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "a call to a word whose data type the microcode halts on (ILLOP, 14.4 step 2); the address is its data type",
			    NULL, type);
		}
		if (!ok)
			return false;
	}
}

callee_t
lm_t0_callee_dispatch(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t r,
    lm_q_t *fn, leave_t leave)
{
	bool done = false;

	if (!dispatch(vm, in, s, r, fn, leave, &done))
		return CALLEE_STOPPED;
	return done ? CALLEE_DONE : CALLEE_FEF;
}

/* MAKE-STACK-CLOSURE's stops: a slot outside the block (CE7), or a frame
 * whose facts 4.2 needs are missing. */
static bool
stack_closure_stop(lm_t *vm, const insn_t *in, const char *what,
    lm_vaddr_t address)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, what, NULL, address);
}

/* The frame and FEF facts MAKE-STACK-CLOSURE works from (4.2). */
typedef struct stack_closure {
	lm_vaddr_t ap;
	lm_vaddr_t lp;    /* the local block */
	lm_vaddr_t k;     /* the closure's four slots, k to k + 3 */
	lm_vaddr_t d;     /* the next-to-last local: the closure vector */
	int64_t    last;  /* the last slot it may write: min(lp + nloc - 1, top) */
	lm_q_t     fw;    /* the FEF */
	uint32_t   pw;    /* the FEF's %%FEFH-PC-IN-WORDS */
} stack_closure_t;

/*
 * Step 5's walk: the specification list spec, CDR-coded fixnums, becomes
 * external-value-cell pointers to the frame's slots below d, headed by a
 * cons of the frame; *cv := a list pointer to them. Each slot written,
 * and the list head below it, lies above k + 3, so the walk ends inside
 * the block (CE7).
 */
static bool
build_vector(lm_t *vm, const insn_t *in, const stack_closure_t *sc,
    lm_q_t spec, lm_q_t *cv)
{
	int64_t o = (int64_t)sc->lp - (int64_t)sc->ap - 1;
	lm_vaddr_t c = sc->d, q = lm_q_pointer(spec), where, ev;
	lm_q_t w, first;

	for (;;) {
		int64_t i;

		if (!lm_t0_read_typed(vm, in, q, LM_KIND_TRANSPORT, vm->state.t,
		    &w, &where))
			return false;
		i = (int64_t)(w & SPEC_INDEX_MASK) + ((w & SPEC_LOCAL_BIT) ? o : 0);
		c--;
		/* c, and below it the next element or the list head, above k + 3. */
		if (c - 1 <= sc->k + 3)
			return stack_closure_stop(vm, in,
			    "MAKE-STACK-CLOSURE's closure vector meets its closure's slots (callee contract 4.2, CE7)",
			    c);
		if (!lm_t0_form_address(vm, in, sc->ap, (uint32_t)(1 + i), &ev) ||
		    !pdl_write(vm, in, c, 0, lm_q_make(LM_CDR_NEXT,
		    LM_DTP_EXTERNAL_VALUE_CELL_POINTER, ev)))
			return false;
		if (lm_q_cdr_code(w) == LM_CDR_NIL)
			break;
		if (!lm_t0_form_address(vm, in, where, 1, &q))
			return false;
	}
	*cv = lm_q_make(0, LM_DTP_LIST, c);
	return lm_t0_pdl_read(vm, in, sc->d - 1, 0, &first) &&
	    pdl_write(vm, in, sc->d - 1, 0,
	    lm_q_with_cdr_code(first, LM_CDR_NIL)) &&
	    pdl_write(vm, in, c - 1, 0, lm_q_make(0, LM_DTP_LIST, sc->ap)) &&
	    pdl_write(vm, in, sc->d, 0, *cv);
}

/*
 * Step 5: the frame's closure vector *cv, built unless the next-to-last
 * local holds it. One built before, or T, must lie above the closure's
 * slots (CE7).
 */
static bool
closure_vector(lm_t *vm, const insn_t *in, const stack_closure_t *sc,
    lm_q_t *cv)
{
	lm_vaddr_t at;
	lm_q_t q, spec;
	int64_t lowest;

	if (sc->d < sc->lp + 1 || (int64_t)sc->d > sc->last)
		return stack_closure_stop(vm, in,
		    "MAKE-STACK-CLOSURE's closure vector slot lies outside the local block (callee contract 4.2, CE7)",
		    sc->d);
	if (!lm_t0_pdl_read(vm, in, sc->d, 0, &q))
		return false;
	if (is_nil(vm, q)) {
		if (sc->pw < 2)
			return stack_closure_stop(vm, in,
			    "MAKE-STACK-CLOSURE's FEF has no word before its code for the closure specification (callee contract 4.2)",
			    lm_q_pointer(sc->fw));
		if (!lm_t0_form_address(vm, in, lm_q_pointer(sc->fw), sc->pw - 2,
		    &at) ||
		    !lm_t0_read_typed(vm, in, at, LM_KIND_TRANSPORT, vm->state.t,
		    &spec, NULL))
			return false;
		if (!is_nil(vm, spec))
			return build_vector(vm, in, sc, spec, cv);
		q = typed_pointer(vm->true_value);
		if (!pdl_write(vm, in, sc->d, 0, q))
			return false;
	}
	*cv = typed_pointer(q);
	/* The vector's lowest word: d for T, else its list head. */
	lowest = *cv == typed_pointer(vm->true_value) ? (int64_t)sc->d :
	    (int64_t)lm_q_pointer(*cv) - 1;
	if ((int64_t)sc->k + 3 >= lowest || sc->k + 3 >= sc->d)
		return stack_closure_stop(vm, in,
		    "MAKE-STACK-CLOSURE's slots meet the frame's closure vector (callee contract 4.2, CE7)",
		    sc->k);
	return true;
}

/*
 * The frame facts of 4.2, checked before step 1: the word at ap a FEF the
 * decoder accepts, and the four slots inside the local block below the
 * popped word.
 */
static bool
stack_closure_frame(lm_t *vm, const insn_t *in, stack_closure_t *sc)
{
	lm_state_t *s = &vm->state;
	lm_q_t entry;
	lm_fef_t fef;

	if (!vm->localp_known)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "MAKE-STACK-CLOSURE before the first frame is entered or returns (state contract D7)",
		    NULL, 0);
	if (!lm_t0_pdl_read(vm, in, s->ap, LM_LP_ENTRY_STATE, &entry) ||
	    !lm_t0_pdl_read(vm, in, s->ap, LM_LP_FEF, &sc->fw))
		return false;
	if (lm_q_data_type(sc->fw) != LM_DTP_FEF_POINTER)
		return stack_closure_stop(vm, in,
		    "MAKE-STACK-CLOSURE in a frame whose function word is not a FEF (callee contract 4.2)",
		    s->ap);
	if (!lm_t0_fef_open(vm, in, sc->fw, &fef))
		return false;
	sc->ap = s->ap;
	sc->lp = s->ap + LM_FIELD_GET(entry, LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN);
	sc->k = sc->lp + (in->op.raw & STACK_CLOSURE_INDEX_MASK);
	sc->d = sc->lp + fef.local_block_length - 2;
	sc->last = (int64_t)sc->lp + fef.local_block_length - 1;
	if (sc->last > (int64_t)s->sp - 1)
		sc->last = (int64_t)s->sp - 1;
	sc->pw = LM_FIELD_GET(fef.header, FEFH_PC_IN_WORDS);
	if ((int64_t)sc->k + 3 > sc->last)
		return stack_closure_stop(vm, in,
		    "MAKE-STACK-CLOSURE's slots lie outside the local block (callee contract 4.2, CE7)",
		    sc->k);
	return true;
}

/*
 * QIND4 MAKE-STACK-CLOSURE (4.2): the closure (f (cv . environment)) in
 * local slots k to k + 3, pushed as a stack closure. t is unchanged.
 */
bool
lm_t0_op_make_stack_closure(lm_t *vm, const insn_t *in)
{
	stack_closure_t sc;
	lm_q_t f, at_k, cv, env;

	if (!nil_t_known(vm, in) || !stack_closure_frame(vm, in, &sc) ||
	    !lm_t0_pop(vm, in, &f) || !lm_t0_mark_slot_located(vm, in) ||
	    !lm_t0_push(vm, in, lm_q_make(0, LM_DTP_STACK_CLOSURE, sc.k)) ||
	    !lm_t0_pdl_read(vm, in, sc.k, 0, &at_k))
		return false;
	if (!is_nil(vm, at_k))
		return true;
	return closure_vector(vm, in, &sc, &cv) &&
	    variable_read(vm, in, LM_AVAR_LEXICAL_ENVIRONMENT, &env) &&
	    pdl_write(vm, in, sc.k, 0,
	    lm_q_with_cdr_code(typed_pointer(f), LM_CDR_NEXT)) &&
	    pdl_write(vm, in, sc.k, 1, lm_q_make(LM_CDR_NIL, LM_DTP_LIST,
	    sc.k + 2)) &&
	    pdl_write(vm, in, sc.k, 2, lm_q_with_cdr_code(cv, LM_CDR_NORMAL)) &&
	    pdl_write(vm, in, sc.k, 3,
	    lm_q_with_cdr_code(typed_pointer(env), LM_CDR_ERROR));
}

/*
 * The walk of 4.3 (XLOAD-FROM-HIGHER-CONTEXT), shared by the three
 * higher-context rows: from LEXICAL-ENVIRONMENT up n environments by the
 * second word of each cons, pop e, then element i of the vector that
 * environment's car names, by TRANSPORT, into *w with its location *l.
 * e (at sp) names the variable: n in bits 12-23, i in bits 0-11, nothing
 * checked. Every word is used whatever its data type; n is at most 4095
 * and each step is one funnel read, which bounds the walk. The walk does
 * not write t, so its traps find t as the instruction before left it. The
 * live values of the continuation (M-1, M-C, VMA) are host locals here
 * (TODO.md, the continuations of the walks). Neither the walk nor
 * %STORE's list store rewinds at a stop: 4.3 gives the state as far as
 * the row got (TODO.md).
 */
#define HC_FIELD_MASK 07777u
#define HC_LEVELS_POS 12

static bool
higher_context(lm_t *vm, const insn_t *in, lm_q_t *w, lm_vaddr_t *l)
{
	lm_q_t e, env, cv;
	lm_vaddr_t a, q;
	uint32_t n;

	/* Step 1: n from e, not popped; a from LEXICAL-ENVIRONMENT. */
	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &e) ||
	    !variable_read(vm, in, LM_AVAR_LEXICAL_ENVIRONMENT, &env))
		return false;
	a = lm_q_pointer(env);
	/* Step 2: up n environments by each cons's second word. */
	for (n = (uint32_t)(e >> HC_LEVELS_POS) & HC_FIELD_MASK; n > 0; n--) {
		if (!lm_t0_form_address(vm, in, a, 1, &q) ||
		    !lm_t0_read_typed(vm, in, q, LM_KIND_TRANSPORT, vm->state.t,
		    &env, NULL))
			return false;
		a = lm_q_pointer(env);
	}
	/* Step 3: pop e. */
	if (!lm_t0_pop(vm, in, &e))
		return false;
	/* Step 4: cv, the car of the environment reached. */
	if (!lm_t0_read_typed(vm, in, a, LM_KIND_TRANSPORT, vm->state.t, &cv,
	    NULL))
		return false;
	/* Steps 5 and 6: element i of cv, and the location L of its word. */
	if (!lm_t0_form_address(vm, in, lm_q_pointer(cv),
	    (uint32_t)e & HC_FIELD_MASK, &q))
		return false;
	return lm_t0_read_typed(vm, in, q, LM_KIND_TRANSPORT, vm->state.t, w, l);
}

/* %LOAD-FROM-HIGHER-CONTEXT, MISC 192 (4.3): t := the variable's value. */
bool
lm_t0_op_load_from_higher_context(lm_t *vm, const insn_t *in)
{
	lm_q_t w;
	lm_vaddr_t l;

	if (!higher_context(vm, in, &w, &l))
		return false;
	vm->state.t = typed_pointer(w);
	return lm_t0_deliver(vm, in);
}

/* %LOCATE-IN-HIGHER-CONTEXT, MISC 193 (4.3): t := a locative to its cell. */
bool
lm_t0_op_locate_in_higher_context(lm_t *vm, const insn_t *in)
{
	lm_q_t w;
	lm_vaddr_t l;

	if (!higher_context(vm, in, &w, &l))
		return false;
	vm->state.t = lm_q_make(0, LM_DTP_LOCATIVE, l);
	return lm_t0_deliver(vm, in);
}

/*
 * %STORE-IN-HIGHER-CONTEXT, MISC 194 (4.3): pop v as a whole word, t := v,
 * then the CAR store of a locative to the cell (instruction contract 19.3
 * on DTP-LOCATIVE): the list store of 19.2, which keeps the cell's CDR
 * code and runs the write test. A stop there finds both arguments popped
 * and t = v.
 */
bool
lm_t0_op_store_in_higher_context(lm_t *vm, const insn_t *in)
{
	lm_q_t w, v;
	lm_vaddr_t l;

	if (!higher_context(vm, in, &w, &l) || !lm_t0_pop(vm, in, &v))
		return false;
	vm->state.t = v;
	return lm_t0_list_store(vm, in, l, v) && lm_t0_deliver(vm, in);
}
