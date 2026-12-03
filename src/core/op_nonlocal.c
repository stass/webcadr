/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Nonlocal exits (docs/nonlocal-contract.md, plan S3.6): the unwind of the
 * call blocks a return finds still open in its frame (8.1). A return sets
 * the three A-CATCH- words as for a throw of the tag FIX 0 and runs the
 * unwind loop (9.3): every open block is skipped, innermost first, except
 * an unwind-protect, whose cleanup the loop resumes (9.5); when ap reaches
 * ipmark the return goes on (9.4 step 1). Section numbers below are the
 * contract's.
 *
 * Bounds (12). Every frame word is read raw through lm_t0_pdl_read, from
 * pdl_origin to sp. Each skip is POPPDL's close of an open block
 * (instruction contract 12.12), which moves ipmark strictly down and not
 * below ap, so the loop ends.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/state_layout.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * The function word of a catch block: DTP-U-ENTRY pointer 0, microcode
 * entry number 0, *CATCH-U-CODE-ENTRY-# (nonlocal contract section 1). A
 * block is a catch block when the
 * typed pointer of its function word is this word.
 */
#define CATCH_WORD lm_q_make(0, LM_DTP_U_ENTRY, 0)

/* The tag a return throws (8.1): FIX 0. */
#define RETURN_TAG lm_q_make(0, LM_DTP_FIX, 0)

/*
 * 9.3 step 2: whether the loop, throwing `catch_tag`, resumes a catch
 * block whose tag is `g`. An unwind-protect (tag T) always; nothing else
 * for a return (FIX 0) or a throw of T; a catch-all (NIL) or a catch of
 * the thrown tag otherwise. All are typed pointers.
 */
static bool
resumes(const lm_t *vm, lm_q_t g, lm_q_t catch_tag)
{
	lm_q_t t = truth(vm, true);

	if (g == t)
		return true;
	if (catch_tag == RETURN_TAG || catch_tag == t)
		return false;
	return g == nil(vm) || g == catch_tag;
}

/*
 * 9.3 step 2: whether the open block at ipmark is a catch block the loop
 * resumes. A catch block's tag, its first argument, must lie at or below
 * sp (NU11: the CADR compares the stale word above the stack).
 */
static bool
open_block_resumes(lm_t *vm, const insn_t *in, lm_q_t catch_tag,
    bool *resume)
{
	lm_vaddr_t i = vm->state.ipmark;
	lm_q_t fn, g;

	*resume = false;
	if (!lm_t0_pdl_read(vm, in, i, 0, &fn))
		return false;
	if (typed_pointer(fn) != CATCH_WORD)
		return true;
	if (i + 1 > vm->state.sp)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a catch block's tag lies above sp (nonlocal contract 12, NU11)",
		    NULL, i);
	if (!lm_t0_pdl_read(vm, in, i, 1, &g))
		return false;
	*resume = resumes(vm, typed_pointer(g), catch_tag);
	return true;
}

/*
 * 8.1: a return of t from a frame with call blocks open. The A-CATCH-
 * words take the tag FIX 0 (A 437, a temporary), the action NIL and the
 * count NIL (catch_action and catch_count, section 1), CDR code 0. The
 * loop (9.3) then skips each open block that is not an
 * unwind-protect; at ap = ipmark the return goes on (9.4 step 1).
 */
bool
lm_t0_return_open(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	bool resume;

	if (!nil_t_known(vm, in))
		return false;
	vm->a_memory[LM_AM_A_CATCH_TAG] = RETURN_TAG;
	s->catch_action = nil(vm);
	s->catch_count = nil(vm);
	while (s->ap != s->ipmark) {
		if (!open_block_resumes(vm, in, RETURN_TAG, &resume))
			return false;
		if (resume)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a return through an unwind-protect: resuming its cleanup is S3.6's (nonlocal contract 9.5)",
			    NULL, s->ipmark);
		if (!lm_t0_close_open_block(vm, in)) /* 9.3 step 3 */
			return false;
	}
	return true;
}
