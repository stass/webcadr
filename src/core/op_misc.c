/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The misc primitives SYMBOLP, %DATA-TYPE, CAAAR to CDDDR and LENGTH
 * (docs/instruction-contract.md sections 16.3 to 16.5; section numbers
 * below are the contract's). The three-step list rows and LENGTH's walk
 * run section 12's list steps (op_list.c); MINUS, ABS, *MAX and *MIN
 * (16.6) are section 13's routines (op_arith.c), and LENGTH of an array
 * is the array group's (lm_t0_array_length). LENGTH's count stays at most
 * LIST_MAX_LINKS, below 2^25, so its 32-bit add never carries into the
 * data type.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

static const char LENGTH_ARGTYP[] = "7644 ARGTYP LIST PP T LENGTH";

/* SYMBOLP (16.3): T if the argument is a symbol, else NIL; no trap. */
bool
lm_t0_op_symbolp(lm_t *vm, const insn_t *in)
{
	lm_q_t x;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &x))
		return false;
	vm->state.t = truth(vm, lm_q_data_type(x) == LM_DTP_SYMBOL);
	return lm_t0_deliver(vm, in);
}

/* %DATA-TYPE (16.3): FIX of the argument's data type; no trap. */
bool
lm_t0_op_data_type(lm_t *vm, const insn_t *in)
{
	lm_q_t x;

	if (!lm_t0_pop(vm, in, &x))
		return false;
	vm->state.t = lm_q_make(0, LM_DTP_FIX, lm_q_data_type(x));
	return lm_t0_deliver(vm, in);
}

/*
 * CAAAR to CDDDR (16.4): the CAR ('a') and CDR ('d') steps innermost
 * first, as CADDR's (12.7).
 */
bool
lm_t0_op_caaar(lm_t *vm, const insn_t *in)
{
	return lm_t0_misc_cxr(vm, in, "aaa");
}

bool
lm_t0_op_caadr(lm_t *vm, const insn_t *in)
{
	return lm_t0_misc_cxr(vm, in, "daa");
}

bool
lm_t0_op_cadar(lm_t *vm, const insn_t *in)
{
	return lm_t0_misc_cxr(vm, in, "ada");
}

bool
lm_t0_op_cdaar(lm_t *vm, const insn_t *in)
{
	return lm_t0_misc_cxr(vm, in, "aad");
}

bool
lm_t0_op_cdadr(lm_t *vm, const insn_t *in)
{
	return lm_t0_misc_cxr(vm, in, "dad");
}

bool
lm_t0_op_cddar(lm_t *vm, const insn_t *in)
{
	return lm_t0_misc_cxr(vm, in, "add");
}

bool
lm_t0_op_cdddr(lm_t *vm, const insn_t *in)
{
	return lm_t0_misc_cxr(vm, in, "ddd");
}

/* LENGTH's state at the instruction's start: sp, t and the argument. */
typedef struct length_start {
	lm_vaddr_t sp;
	lm_q_t     t;
	lm_q_t     x;
} length_start_t;

/*
 * Steps 3 and 4 of 16.5: count the links of the list in t. The count is
 * the word pushed at sp, where a trap in a CDR step finds it; t ends as
 * the atom that ends the list.
 */
static bool
length_walk(lm_t *vm, const insn_t *in, const length_start_t *start,
    lm_q_t *count)
{
	lm_mem_status_t status;

	*count = lm_q_make(0, LM_DTP_FIX, 0);
	if (!lm_t0_push(vm, in, *count))
		return false;
	for (uint32_t links = 0;; links++) {
		if (list_dispatch_halts(vm->state.t))
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "LENGTH reached a forward or an unused data type: the microcode halts (ILLOP)",
			    NULL, vm->state.t);
		if (lm_q_data_type(vm->state.t) != LM_DTP_LIST)
			return lm_t0_pop(vm, in, count);
		if (links == LIST_MAX_LINKS)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "LENGTH's list did not end within 2^24 links (instruction contract 16.5)",
			    NULL, typed_pointer(start->x));
		if (!lm_t0_cdr_step(vm, in))
			return false;
		*count += 1;
		if ((status = lm_mem_write(vm->state.sp, *count)) != LM_MEM_OK)
			return lm_t0_mem_stop(vm, in, status,
			    "the write of LENGTH's count stopped");
	}
}

/*
 * 16.5 from step 1's pop: the length into *length, or false at a trap or
 * a stop.
 */
static bool
length_of(lm_t *vm, const insn_t *in, const length_start_t *start,
    lm_q_t *length)
{
	lm_q_t x, array;

	if (!lm_t0_pop(vm, in, &x))
		return false;
	vm->state.t = typed_pointer(x);
	if (lm_q_data_type(x) == LM_DTP_LIST || is_nil(vm, x))
		return length_walk(vm, in, start, length);
	/* Steps 5 and 6: pushed back as a whole word, CDR code 0. */
	if (!lm_t0_push(vm, in, typed_pointer(x)))
		return false;
	if (lm_q_data_type(x) != LM_DTP_ARRAY_POINTER)
		return lm_t0_trap(vm, in, LENGTH_ARGTYP, 0);
	return lm_t0_pop(vm, in, &array) &&
	    lm_t0_array_length(vm, in, array, length);
}

/*
 * After a stop that is not a guest trap: the state as at the
 * instruction's start, pc past it (16.13), the argument written back
 * where the pushes overwrote it. The stop's report is kept.
 */
static void
length_rewind(lm_t *vm, const insn_t *in, const length_start_t *start)
{
	const lm_stop_t stop = vm->state.stop;
	lm_mem_status_t status;

	vm->state.sp = start->sp;
	vm->state.t = start->t;
	if ((status = lm_mem_write(start->sp, start->x)) != LM_MEM_OK)
		lm_t0_mem_stop(vm, in, status, "restoring LENGTH's argument stopped");
	else
		vm->state.stop = stop;
}

/*
 * LENGTH, MISC 212 (16.5): the links of a list, the length of an array,
 * else the argument-type trap with the argument pushed back. A trap
 * leaves the state its step defines (16.12); every stop and halt, the
 * array part's included, leaves the state as at the instruction's start.
 */
bool
lm_t0_op_length(lm_t *vm, const insn_t *in)
{
	length_start_t start = {.sp = vm->state.sp, .t = vm->state.t};
	lm_q_t length;

	if (!nil_t_known(vm, in) ||
	    !lm_t0_pdl_read(vm, in, start.sp, 0, &start.x))
		return false;
	if (list_dispatch_halts(start.x))
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "LENGTH of a forward or an unused data type: the microcode halts (ILLOP)",
		    NULL, typed_pointer(start.x));
	if (!length_of(vm, in, &start, &length)) {
		if (vm->state.stop.trap == NULL)
			length_rewind(vm, in, &start);
		return false;
	}
	vm->state.t = typed_pointer(length);
	return lm_t0_deliver(vm, in);
}

/*
 * LENGTH of an array (16.5 step 5, the array header of 16.7) is the array
 * group's; it stops UNIMPLEMENTED.
 */
bool
lm_t0_array_length(lm_t *vm, const insn_t *in, lm_q_t word, lm_q_t *out)
{
	(void)out;
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "array LENGTH (16.5)", NULL, typed_pointer(word));
}
