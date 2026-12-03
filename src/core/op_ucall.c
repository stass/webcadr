/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The micro-to-macro call and the microcode continuations
 * (docs/callee-contract.md 12.3; docs/stack-group-contract.md 4 step 6,
 * 5 step 8 and 7.4).
 *
 * Where the CADR keeps continuations on its micro-stack, the runtime keeps
 * vm->tokens, the pending list, outermost first. It is empty at every
 * instruction boundary: a return that restores a frame's saved block
 * pushes the block's tokens onto it (lm_t0_micro_restore), and the run
 * loop runs it to empty after each instruction (lm_t0_run_tokens). A
 * routine calling Lisp (lm_t0_ucall) adds its own tokens and asks for an
 * activation whose micro leave saves the whole list as the left frame's
 * block (lm_t0_micro_save), so nothing stays pending while the callee
 * runs; a FEF entered by any other leave with tokens pending stops
 * (op_call.c).
 *
 * Bounds. The list holds at most LM_MICRO_STACK_DEPTH tokens, the CADR's
 * micro-stack depth; adding past it stops. The save checks the special
 * PDL for that many words below its soft limit (trap PDL-OVERFLOW), so
 * its writes stay inside the array (stack-group contract 4 step 6). The
 * restore pops at most that many words, none below the special PDL's
 * origin, and accepts only fixnum words whose pointer is a token of the
 * registry (ucode.json continuation_tokens). The run loop ends: each run
 * consumes a token, and tokens are added back only by a restore, which
 * consumes special-PDL words that only a micro leave writes, and that
 * leave empties the list.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

static const uint16_t REGISTRY[] = LM_CONTINUATION_TOKENS;

static bool
registry_token(uint32_t p)
{
	for (size_t i = 0; i < sizeof(REGISTRY) / sizeof(REGISTRY[0]); i++)
		if (REGISTRY[i] == p)
			return true;
	return false;
}

/* A raw write or read of the special PDL word at va. */
static bool
special_write(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t status = lm_mem_write(va, q);

	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "a micro-stack block write stopped");
	return true;
}

static bool
special_read(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t status = lm_mem_read(va, q);

	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "a micro-stack block read stopped");
	return true;
}

/* The exit state of the frame at ap with MICRO-STACK-SAVED set or clear. */
static bool
mark_saved(lm_t *vm, const insn_t *in, bool saved)
{
	lm_vaddr_t va;
	lm_q_t q;

	if (!lm_t0_pdl_address(vm, in, vm->state.ap, LM_LP_EXIT_STATE, &va) ||
	    !special_read(vm, in, va, &q))
		return false;
	q = saved ? q | LM_LP_EXS_MICRO_STACK_SAVED_MASK :
	    q & ~(lm_q_t)LM_LP_EXS_MICRO_STACK_SAVED_MASK;
	return special_write(vm, in, va, q);
}

/*
 * MLLV's save (stack-group contract 4 step 6, callee contract 12.3): with
 * tokens pending, the room check, then each token as a fixnum word at
 * sb + 1, innermost first, the first flagged; then the bit in the exit
 * state. The list is empty afterwards.
 */
bool
lm_t0_micro_save(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;

	if (vm->ntokens == 0)
		return true;
	if ((uint64_t)s->sb + LM_MICRO_STACK_DEPTH >= vm->special_pdl_limit)
		return lm_t0_trap(vm, in, "PDL-OVERFLOW", 0);
	for (unsigned i = vm->ntokens; i > 0; i--) {
		lm_q_t q = lm_q_make(0, LM_DTP_FIX, vm->tokens[i - 1]);

		if (i == vm->ntokens)
			q |= LM_SPECPDL_BLOCK_START_FLAG_MASK;
		if (!special_write(vm, in, s->sb + 1, q))
			return false;
		s->sb++;
	}
	vm->ntokens = 0;
	return mark_saved(vm, in, true);
}

/*
 * QMMPOP (stack-group contract 5 step 8): the bit cleared, then words
 * popped from sb down until the flagged one, each checked as it is
 * popped and pushed onto the pending list, so the flagged (innermost)
 * token ends innermost.
 */
bool
lm_t0_micro_restore(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;

	if (!mark_saved(vm, in, false))
		return false;
	for (unsigned popped = 0;; popped++) {
		lm_vaddr_t sb = s->sb;
		lm_q_t q;

		if (sb < vm->special_pdl_origin)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a saved micro-stack block runs below the special PDL's origin (stack-group contract 5 step 8)",
			    NULL, sb);
		if (popped == LM_MICRO_STACK_DEPTH)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a saved micro-stack block longer than the CADR's micro-stack (stack-group contract 5 step 8)",
			    NULL, sb);
		if (!special_read(vm, in, sb, &q))
			return false;
		s->sb = sb - 1;
		if (lm_q_data_type(q) != LM_DTP_FIX)
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "a saved micro-stack word that is not a fixnum: the microcode halts (ILLOP, stack-group contract 5 step 8)",
			    NULL, sb);
		if (!registry_token(lm_q_pointer(q)))
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a saved micro-stack word that is not a continuation token of the registry (an error-table key or RESTART address is the trap package's); the address is the word's pointer",
			    NULL, lm_q_pointer(q));
		if (vm->ntokens == LM_MICRO_STACK_DEPTH)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "more microcode continuations pending than the CADR's micro-stack holds (stack-group contract 7.4)",
			    NULL, sb);
		vm->tokens[vm->ntokens++] = (uint16_t)lm_q_pointer(q);
		if (q & LM_SPECPDL_BLOCK_START_FLAG_MASK)
			return true;
	}
}

/*
 * lm_ucall (MMJCALL, callee contract 12.3): the D-RETURN form, the
 * routine's remaining tokens added innermost to the pending list, and
 * the open block's activation with the micro leave. nargs is the count
 * of words the routine pushed above the function word; a mismatch is a
 * host error.
 */
bool
lm_t0_ucall(lm_t *vm, const insn_t *in, uint32_t nargs,
    const uint16_t *tokens, unsigned ntokens)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t va;
	lm_q_t cs;
	bool d_return = false;

	if (s->sp < s->ipmark || s->sp - s->ipmark != nargs)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "lm_t0_ucall's argument count is not the words above the open block's function word",
		    NULL, nargs);
	if (ntokens > 0 && tokens[ntokens - 1] == LM_TOKEN_QMDDR)
		d_return = true, ntokens--;
	if (ntokens > LM_MICRO_STACK_DEPTH - vm->ntokens)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "more microcode continuations pending than the CADR's micro-stack holds (stack-group contract 4 step 6); the address is the routine's count",
		    NULL, ntokens);
	if (d_return) {
		if (!lm_t0_pdl_address(vm, in, s->ipmark, LM_LP_CALL_STATE, &va) ||
		    !special_read(vm, in, va, &cs))
			return false;
		if (LM_FIELD_GET(cs, LP_CLS_DESTINATION) != DEST_MICRO)
			return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
			    "lm_t0_ucall's block was not opened by lm_t0_ucall_open (its destination is not D-MICRO)",
			    NULL, s->ipmark);
		cs -= (lm_q_t)(DEST_MICRO - DEST_RETURN) <<
		    LM_LP_CLS_DESTINATION_POS;
		if (!special_write(vm, in, va, cs))
			return false;
	}
	for (unsigned i = 0; i < ntokens; i++)
		vm->tokens[vm->ntokens++] = tokens[i];
	return lm_t0_activate(vm, in, LEAVE_MICRO);
}

/*
 * Stack-group contract 7.4's loop: the innermost token runs with t, until
 * none is left. A token the run loop does not know stops; its contract
 * (ucode.json continuation_tokens) names the package that runs it.
 */
bool
lm_t0_run_tokens(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;

	while (vm->ntokens != 0) {
		const uint16_t token = vm->tokens[--vm->ntokens];
		bool ok;

		switch (token) {
		case LM_TOKEN_M_T_TO_STACK:
			ok = lm_t0_push(vm, in,
			    lm_q_with_cdr_code(typed_pointer(s->t), LM_CDR_NEXT));
			break;
		case LM_TOKEN_QMDDL:
			ok = lm_t0_push(vm, in,
			    lm_q_with_cdr_code(typed_pointer(s->t), LM_CDR_NIL)) &&
			    lm_t0_call_activate(vm, in);
			break;
		case LM_TOKEN_QMDDR:
			ok = lm_t0_return(vm, in);
			break;
		default:
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a microcode continuation token another package runs (ucode.json continuation_tokens names its contract); the address is the token",
			    NULL, token);
		}
		if (!ok)
			return false;
	}
	return true;
}
