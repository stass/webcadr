/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The branches, opcode 14 (docs/instruction-contract.md section 11; the
 * NIL and atom tests are section 7). A branch reads t, which it never
 * changes, and for two kinds pops one word when it is not taken.
 *
 * Every stop leaves pc, sp and t as the branch found them (pc past its
 * first halfword), and the stops come in the microcode's order (11.3):
 * BR-ILL-7, then the atom dispatch's halt, then the second halfword of a
 * long branch, then the pop's bound or the target's.
 */

#include <stdbool.h>
#include <stdint.h>

#include "interp_internal.h"
#include "lm/decode.h"
#include "lm/mem.h"

/*
 * Whether t is NIL: its typed pointer equals NIL's (section 7). NIL is a
 * constant of the booted world; until the boot contract supplies it the
 * test stops.
 */
static bool
nil_test(lm_t *vm, const insn_t *in, bool *is_nil)
{
	if (!vm->nil_known)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the NIL test needs NIL, which the boot contract supplies (S3.1)",
		    NULL, 0);
	*is_nil = typed_pointer(vm->state.t) == nil(vm);
	return true;
}

/* Whether t is an atom (section 7); the dispatch's halt stops (11.1). */
static bool
atom_test(lm_t *vm, const insn_t *in, bool *is_atom)
{
	switch (atom_class(vm->state.t)) {
	case ATOM_NO:
		*is_atom = false;
		return true;
	case ATOM_YES:
		*is_atom = true;
		return true;
	case ATOM_HALTS:
		break;
	}
	return lm_t0_stop_at(vm, in, LM_STOP_HALT,
	    "the atom test halts the microcode on t's data type (ILLOP)", NULL,
	    0);
}

/*
 * The branch once its test is decided: `taken`, and whether the not-taken
 * path pops. A long branch first fetches its second halfword (11.3) and
 * decodes the whole instruction again, so that its target and the report
 * of any later stop use the displacement it carries. Taken, pc becomes
 * the target, which must lie in the function's code (11.4); not taken,
 * the pop if any (bounded by the regular PDL, section 1), and pc moves
 * past the instruction.
 */
static bool
branch(lm_t *vm, const insn_t *in, bool taken, bool pops)
{
	insn_t full = *in;
	uint16_t next;
	lm_mem_status_t status;
	lm_vaddr_t popped;
	int64_t target;

	if (in->op.len == 2) {
		if ((status = lm_mem_fetch_code(in->code->addr, in->pc + 1,
		    in->code->limit_pc, &next)) != LM_MEM_OK)
			return lm_t0_mem_stop(vm, in, status,
			    "the fetch of a long branch's second halfword stopped");
		full.op = lm_decode(in->op.raw, next);
	}
	if (!taken) {
		if (pops) {
			/* The popped word is discarded unread (11.1). */
			if (!lm_t0_pdl_address(vm, &full, vm->state.sp, 0,
			    &popped))
				return false;
			vm->state.sp--;
		}
		vm->state.pc = in->pc + full.op.len;
		return true;
	}
	target = (int64_t)in->pc + full.op.branch_target;
	if (target < (int64_t)in->code->start_pc ||
	    target >= (int64_t)in->code->limit_pc)
		return lm_t0_stop_at(vm, &full, LM_STOP_FAULT,
		    "a taken branch's target lies outside the function's code",
		    NULL, target < 0 ? 0 : (uint32_t)target);
	vm->state.pc = (uint32_t)target;
	return true;
}

/* QIBRN BR: always taken. */
bool
lm_t0_op_br(lm_t *vm, const insn_t *in)
{
	return branch(vm, in, true, false);
}

/* QIBRN BR-NIL: taken when t is NIL. */
bool
lm_t0_op_br_nil(lm_t *vm, const insn_t *in)
{
	bool is_nil;

	return nil_test(vm, in, &is_nil) && branch(vm, in, is_nil, false);
}

/* QIBRN BR-NOT-NIL: taken when t is not NIL. */
bool
lm_t0_op_br_not_nil(lm_t *vm, const insn_t *in)
{
	bool is_nil;

	return nil_test(vm, in, &is_nil) && branch(vm, in, !is_nil, false);
}

/* QIBRN BR-NIL-POP: taken when t is NIL; pops 1 when not taken. */
bool
lm_t0_op_br_nil_pop(lm_t *vm, const insn_t *in)
{
	bool is_nil;

	return nil_test(vm, in, &is_nil) && branch(vm, in, is_nil, true);
}

/* QIBRN BR-NOT-NIL-POP: taken when t is not NIL; pops 1 when not taken. */
bool
lm_t0_op_br_not_nil_pop(lm_t *vm, const insn_t *in)
{
	bool is_nil;

	return nil_test(vm, in, &is_nil) && branch(vm, in, !is_nil, true);
}

/* QIBRN BR-ATOM: taken when t is an atom. */
bool
lm_t0_op_br_atom(lm_t *vm, const insn_t *in)
{
	bool is_atom;

	return atom_test(vm, in, &is_atom) && branch(vm, in, is_atom, false);
}

/* QIBRN BR-NOT-ATOM: taken when t is not an atom. */
bool
lm_t0_op_br_not_atom(lm_t *vm, const insn_t *in)
{
	bool is_atom;

	return atom_test(vm, in, &is_atom) && branch(vm, in, !is_atom, false);
}

/*
 * QIBRN BR-ILL-7: the branch dispatch halts the CADR (ILLOP, 11.6). The
 * report names the halfword (stop.op.raw) and P (stop.pc).
 */
bool
lm_t0_op_br_ill_7(lm_t *vm, const insn_t *in)
{
	return lm_t0_stop_at(vm, in, LM_STOP_HALT,
	    "branch kind 7: the microcode's branch dispatch halts (ILLOP)", NULL,
	    0);
}
