/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The PDL rows of docs/instruction-contract.md section 19.9:
 * %ASSURE-PDL-ROOM, %MAKE-EXPLICIT-STACK-LIST and its starred form,
 * %SPREAD and SHRINK-PDL-SAVE-TOP. Section numbers below are the
 * contract's.
 *
 * %ASSURE-PDL-ROOM and %SPREAD check the frame against the limit of
 * 19.2; the stack lists and SHRINK-PDL-SAVE-TOP bound their counts by the
 * frame instead (19.12 MQ4), so those counts never reach the frame's
 * function word or the frames below. A stop leaves the state as at the
 * instruction's start, pc past it (19.11), through lm_t0_rewind where the
 * row changed it; a trap leaves the state the contract defines at the
 * trap.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * The most words a frame may hold past its function word when these rows
 * check it: 370 octal, the compiler's pushes left a fudge factor (19.2).
 */
#define FRAME_LIMIT 0370u

/* The 10-bit PDL-buffer index the CADR computes the frame size in. */
#define PDL_BUFFER_MASK 01777u

/* The frame size d of 19.2: (sp - ap - 1) mod 1024. */
static uint32_t
frame_size(const lm_t *vm)
{
	return (vm->state.sp - vm->state.ap - 1u) & PDL_BUFFER_MASK;
}

static bool
count_stop(lm_t *vm, const insn_t *in, const char *what, uint32_t count)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED, what, NULL, count);
}

void
lm_t0_rewind(lm_t *vm, const insn_t *in, lm_vaddr_t sp, lm_q_t t, lm_q_t word)
{
	const lm_stop_t stop = vm->state.stop;
	lm_mem_status_t status;

	vm->state.sp = sp;
	vm->state.t = t;
	if ((status = lm_mem_write(sp, word)) != LM_MEM_OK)
		lm_t0_mem_stop(vm, in, status,
		    "restoring the word at the instruction's starting sp stopped");
	else
		vm->state.stop = stop;
}

/* Sets the CDR code of the PDL word at va, keeping the rest: a raw rewrite. */
static bool
set_cdr_code(lm_t *vm, const insn_t *in, lm_vaddr_t va, uint32_t code)
{
	lm_q_t q;
	lm_mem_status_t status;

	if (!lm_t0_pdl_read(vm, in, va, 0, &q))
		return false;
	if ((status = lm_mem_write(va, lm_q_with_cdr_code(q, code))) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a PDL CDR-code rewrite stopped");
	return true;
}

/*
 * %ASSURE-PDL-ROOM, MISC 350: pop n; trap 2604 when the frame and n's
 * pointer together pass the limit; else deliver t unchanged.
 */
bool
lm_t0_op_assure_pdl_room(lm_t *vm, const insn_t *in)
{
	lm_q_t n;

	if (!lm_t0_pop(vm, in, &n))
		return false;
	if (frame_size(vm) + lm_q_pointer(n) > FRAME_LIMIT)
		return lm_t0_trap(vm, in, "2604 STACK-FRAME-TOO-LARGE",
		    lm_q_pointer(n));
	return lm_t0_deliver(vm, in);
}

/*
 * %MAKE-EXPLICIT-STACK-LIST and its starred form (19.9): the n words below
 * the count become a list in place, CDR-NEXT then CDR-NIL; the starred
 * form then rewrites the last two CDR-NORMAL, CDR-ERROR, a dotted list.
 * The stops come before the pop, so they leave the state as at the start;
 * a rewrite the funnel stops (on a PDL word just read) leaves the words
 * before it rewritten (TODO.md).
 */
static bool
make_stack_list(lm_t *vm, const insn_t *in, bool dotted)
{
	lm_q_t n;
	uint32_t count;
	lm_vaddr_t top, first;
	int64_t room;

	if (!nil_t_known(vm, in) || !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &n))
		return false;
	count = lm_q_pointer(n);
	top = vm->state.sp - 1; /* the last element, sp after the pop */
	room = (int64_t)vm->state.sp - 1 - (int64_t)vm->state.ap;
	if (!dotted && count == 0) {
		vm->state.sp = top;
		vm->state.t = nil(vm);
		return lm_t0_deliver(vm, in);
	}
	if ((int64_t)count > room)
		return count_stop(vm, in,
		    "an explicit stack list would reach the frame's function word (instruction contract 19.12 MQ4)",
		    count);
	if (dotted && count < 2)
		return count_stop(vm, in,
		    "%MAKE-EXPLICIT-STACK-LIST* of fewer than two elements (instruction contract 19.12 MQ4)",
		    count);
	first = top - count + 1;
	for (lm_vaddr_t va = first; va < top; va++)
		if (!set_cdr_code(vm, in, va, LM_CDR_NEXT))
			return false;
	if (!set_cdr_code(vm, in, top, LM_CDR_NIL))
		return false;
	if (dotted && !(set_cdr_code(vm, in, top, LM_CDR_ERROR) &&
	    set_cdr_code(vm, in, top - 1, LM_CDR_NORMAL)))
		return false;
	vm->state.sp = top;
	vm->state.t = lm_q_make(0, LM_DTP_LIST, first);
	return lm_t0_deliver(vm, in);
}

/* %MAKE-EXPLICIT-STACK-LIST, MISC 447. */
bool
lm_t0_op_make_explicit_stack_list(lm_t *vm, const insn_t *in)
{
	return make_stack_list(vm, in, false);
}

/* %MAKE-EXPLICIT-STACK-LIST*, MISC 467. */
bool
lm_t0_op_make_explicit_stack_list_star(lm_t *vm, const insn_t *in)
{
	return make_stack_list(vm, in, true);
}

/*
 * Steps 1 to 4 of %SPREAD before the activation: push the elements of the
 * list at sp, then, to D-LAST, mark the word at sp CDR-NIL. b counts up
 * from minus the pushes the frame still allows; a push made when b is
 * already non-negative traps 2677 after its CDR step, so the loop runs at
 * most FRAME_LIMIT + 1 times.
 */
static bool
spread_elements(lm_t *vm, const insn_t *in)
{
	lm_q_t list, rest;
	int32_t b;

	if (!lm_t0_pop(vm, in, &list))
		return false;
	vm->state.t = typed_pointer(list);
	b = (int32_t)frame_size(vm) - (int32_t)FRAME_LIMIT;
	while (!is_nil(vm, vm->state.t)) {
		rest = vm->state.t; /* M-A */
		if (!lm_t0_car_step(vm, in) ||
		    !lm_t0_push(vm, in, lm_q_with_cdr_code(
		    typed_pointer(vm->state.t), LM_CDR_NEXT)))
			return false;
		vm->state.t = rest;
		if (!lm_t0_cdr_step(vm, in))
			return false;
		if (b++ >= 0)
			return lm_t0_trap(vm, in, "2677 STACK-FRAME-TOO-LARGE", 0);
	}
	return in->op.dest != DEST_LAST ||
	    set_cdr_code(vm, in, vm->state.sp, LM_CDR_NIL);
}

/*
 * %SPREAD, MISC 201 (19.9): pushes the list's elements itself and skips
 * the misc delivery. To D-LAST the last word pushed becomes CDR-NIL and
 * the open call is activated; any other destination, D-RETURN included,
 * does nothing more. A stop before the activation rewinds to the start;
 * the activation's own traps and stops are section 14's, as for a
 * delivery to D-LAST.
 */
bool
lm_t0_op_spread(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t sp = vm->state.sp;
	const lm_q_t t = vm->state.t;
	lm_q_t list;

	if (!nil_t_known(vm, in) || !lm_t0_pdl_read(vm, in, sp, 0, &list))
		return false;
	if (!spread_elements(vm, in)) {
		if (vm->state.stop.trap == NULL)
			lm_t0_rewind(vm, in, sp, t, list);
		return false;
	}
	return in->op.dest != DEST_LAST || lm_t0_call_activate(vm, in);
}

/*
 * SHRINK-PDL-SAVE-TOP, MISC 419 (19.9): pop n and the value into t, then
 * POPPDL's steps with count n; deliver t. The count is bounded by the
 * frame before anything is popped, so the flush cannot reach the frame's
 * own block; a stop in the flush (a call-state delta that does not lead
 * down) rewinds sp, ipmark and t to the start. The flush changes nothing
 * else: POPPDL's words are not written.
 */
bool
lm_t0_op_shrink_pdl_save_top(lm_t *vm, const insn_t *in)
{
	const lm_vaddr_t sp = vm->state.sp, ipmark = vm->state.ipmark;
	const lm_q_t t = vm->state.t;
	lm_q_t n, value;
	uint32_t count;

	if (!lm_t0_pdl_read(vm, in, sp, 0, &n) ||
	    !lm_t0_pdl_read(vm, in, sp, -1, &value))
		return false;
	count = lm_q_pointer(n);
	if ((int64_t)count > (int64_t)sp - 2 - (int64_t)vm->state.ap)
		return count_stop(vm, in,
		    "SHRINK-PDL-SAVE-TOP would pop the frame's function word (instruction contract 19.12 MQ4)",
		    count);
	vm->state.sp = sp - 2;
	vm->state.t = typed_pointer(value);
	if (!lm_t0_poppdl(vm, in, count)) {
		if (vm->state.stop.trap == NULL) {
			lm_t0_rewind(vm, in, sp, t, n);
			vm->state.ipmark = ipmark;
		}
		return false;
	}
	return lm_t0_deliver(vm, in);
}
