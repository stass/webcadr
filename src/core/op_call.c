/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Calls and returns for a FEF callee (docs/instruction-contract.md section
 * 14): CALL and CALL0 open a call block (14.2); D-LAST and CALL0 activate
 * it (14.4), entering the FEF by its fast argument option (14.5) or its
 * argument descriptor list (14.6) and finishing the entry (14.7); D-RETURN
 * pops the frame and delivers t where its call state says (14.8). A callee
 * that is not a FEF goes through op_callee.c's dispatch
 * (docs/callee-contract.md 1.1), which also runs the leave (14.4 step 3).
 * %OPEN-CALL-BLOCK and %ACTIVATE-OPEN-CALL-BLOCK (21.3) open and activate
 * a block whose function and destination are data. Section numbers below
 * are the contract's.
 *
 * Bounds (14.9). Every push goes through lm_t0_push and its PDL limit, and
 * every frame word is read or written through lm_t0_pdl_address, from
 * pdl_origin to sp. The call state, exit state and %LP-FEF slot of a frame
 * are guest-writable: the return checks the frame its deltas lead to, and
 * the FEF the caller's slot holds, before using either. Every loop is
 * bounded by a count read from a bounded field (a fast option's maximum
 * argument count below 100, a local count below 200, an ADL length below
 * 400, 22 bitmap bits) or, for a chain of returns, by ap, which each pass
 * lowers. The supplied argument count, sp - ipmark, is bounded only by the
 * PDL; no loop runs over it. %OPEN-CALL-BLOCK's ADI rewrite runs over 2n
 * words it first checks lie above ap (21.3 step 4).
 *
 * What other packages define (14.11) stops LM_STOP_UNIMPLEMENTED naming
 * the package; what the microcode halts on stops LM_STOP_HALT.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/fef.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * %%METER-FUNCTION-ENTRY-EXIT-ENABLE, bit 2 of %METER-MICRO-ENABLES
 * (sys/cold/qcom.lisp 1395, as 14.4 step 4 cites it).
 */
#define METER_FUNCTION_ENTRY_EXIT (1u << 2)

/* The largest delta a call state's 8-bit delta fields hold (14.2). */
#define DELTA_MAX (LM_LP_CLS_DELTA_TO_ACTIVE_BLOCK_MASK >> \
	LM_LP_CLS_DELTA_TO_ACTIVE_BLOCK_POS)

/*
 * What an entry (14.5 or 14.6) hands to its finish (14.7): the callee, the
 * PC it starts at, the error flags (M-ERROR-SUBSTATUS) and t.
 */
typedef struct entry {
	lm_q_t   fn;
	uint32_t r;      /* arguments supplied */
	uint32_t pc;
	uint32_t errors;
	lm_q_t   t;
} entry_t;

/* The cursors of the ADL walk (14.6). */
typedef struct adl {
	const lm_fef_t *fef;
	entry_t        *entry;
	lm_vaddr_t      d;      /* the next argument or local slot */
	lm_vaddr_t      i;      /* the next ADL word; inside an entry's handler,
	                           its last word read so far */
	uint32_t        n;      /* entries left */
	uint32_t        left;   /* arguments not yet matched */
	uint32_t        sv;     /* S-V slots consumed: v is fn + 6 + sv */
	bool            has_l;  /* the local block is located ... */
	lm_vaddr_t      l;      /* ... here */
	bool            unsafe; /* a rest argument points into the frame */
} adl_t;

static lm_q_t
fix(uint32_t n)
{
	return lm_q_make(0, LM_DTP_FIX, n);
}

static bool
frame_read(lm_t *vm, const insn_t *in, int64_t index, lm_q_t *out)
{
	return lm_t0_pdl_read(vm, in, vm->state.ap, index, out);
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

static bool
frame_write(lm_t *vm, const insn_t *in, int64_t index, lm_q_t q)
{
	return pdl_write(vm, in, vm->state.ap, index, q);
}

static bool
push_nils(lm_t *vm, const insn_t *in, uint32_t count)
{
	for (uint32_t k = 0; k < count; k++)
		if (!lm_t0_push(vm, in, nil(vm)))
			return false;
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

/* Function metering (14.4 step 4, 14.8 step 8) stops, as D3 says. */
static bool
metering_off(lm_t *vm, const insn_t *in)
{
	lm_q_t enables;

	if (!variable_read(vm, in, LM_MVAR_METER_MICRO_ENABLES, &enables))
		return false;
	if (enables & METER_FUNCTION_ENTRY_EXIT)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "function metering is enabled (state contract D3)", NULL, 0);
	return true;
}

/* Word `index` of the FEF, read raw; it must lie inside the FEF. */
static bool
fef_word(lm_t *vm, const insn_t *in, const lm_fef_t *fef, uint32_t index,
    lm_q_t *out)
{
	lm_mem_status_t status;

	if (index >= fef->length)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a FEF word the entry reads lies past the FEF's length (14.6)",
		    NULL, fef->addr);
	if ((status = lm_mem_read(fef->addr + index, out)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a FEF read stopped");
	return true;
}

/* The address of S-V slot sv of the FEF, which must lie inside it. */
static bool
sv_slot(lm_t *vm, const insn_t *in, const lm_fef_t *fef, uint32_t sv,
    lm_vaddr_t *s)
{
	uint32_t index = LM_FEFHI_SPECIAL_VALUE_CELL_PNTRS + sv;

	if (index >= fef->length)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "an S-V slot past the FEF's length (14.10)", NULL, fef->addr);
	*s = fef->addr + index;
	return true;
}

/*
 * Binds a special argument or local (14.10) to the word in `slot`, through
 * S-V slot sv of the FEF; sv then counts it.
 */
static bool
bind_slot(lm_t *vm, const insn_t *in, const lm_fef_t *fef, uint32_t *sv,
    lm_vaddr_t slot)
{
	lm_vaddr_t s;
	lm_q_t v;

	if (!sv_slot(vm, in, fef, *sv, &s) ||
	    !lm_t0_pdl_read(vm, in, slot, 0, &v) ||
	    !lm_t0_bind_entry(vm, in, s, v))
		return false;
	(*sv)++;
	return true;
}

/*
 * The three words of a call block below its function word, at sp + 1 to
 * sp + 3 (14.2): the call state with `dest` and the deltas from the
 * function word's address z = sp + 4 to ipmark and ap, then FIX 0 twice.
 */
static bool
push_call_words(lm_t *vm, const insn_t *in, unsigned dest)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t z = s->sp + 4;
	uint32_t to_open = z - s->ipmark, to_active = z - s->ap;

	if (to_open > DELTA_MAX || to_active > DELTA_MAX)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a call block's delta to the open or active block does not fit its 8-bit field (14.13 CU3)",
		    NULL, z);
	return lm_t0_push(vm, in, fix((dest << LM_LP_CLS_DESTINATION_POS) |
	    (to_open << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS) |
	    (to_active << LM_LP_CLS_DELTA_TO_ACTIVE_BLOCK_POS))) &&
	    lm_t0_push(vm, in, fix(0)) && lm_t0_push(vm, in, fix(0));
}

/*
 * lm_call_open (14.2), for CALL, CALL0, %OPEN-CALL-BLOCK and the
 * multiple-value openers (nonlocal contract 4).
 */
bool
lm_t0_call_open(lm_t *vm, const insn_t *in, lm_q_t fn, unsigned dest)
{
	if (!push_call_words(vm, in, dest) || !lm_t0_push(vm, in, fn))
		return false;
	vm->state.ipmark = vm->state.sp;
	return true;
}

/*
 * lm_ucall_open (P3ZERO, callee contract 12.3): the block's words with
 * D-MICRO, and ipmark at the function word the caller pushes next.
 */
bool
lm_t0_ucall_open(lm_t *vm, const insn_t *in)
{
	if (!push_call_words(vm, in, DEST_MICRO))
		return false;
	vm->state.ipmark = vm->state.sp + 1;
	return true;
}

/*
 * The leave of an activation. 14.4 step 3 (QLLV) first makes the
 * tail-recursion test; the micro leave (MLLV, callee contract 12.3)
 * instead saves the pending continuations as the frame's micro-stack
 * block. Then both leave the caller (QLLV-NOT-TAIL-REC): its return PC,
 * counted from the word at ap, and qbbfl go to its exit state, and qbbfl
 * is cleared. When the word at ap is not a FEF, the PC's low 15 bits are
 * kept with no range check (callee contract 12.1).
 */
bool
lm_t0_call_leave(lm_t *vm, const insn_t *in, leave_t leave)
{
	lm_state_t *s = &vm->state;
	lm_q_t tail, here, exit_state;
	int64_t x;
	bool open;

	if (leave == LEAVE_MICRO) {
		if (!lm_t0_micro_save(vm, in))
			return false;
	} else {
		if (!variable_read(vm, in, LM_AVAR_TAIL_RECURSION_FLAG, &tail))
			return false;
		if (!is_nil(vm, tail))
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "TAIL-RECURSION-FLAG is not NIL: the CADR may reuse the caller's frame (14.13 CU4)",
			    NULL, 0);
	}
	if (!frame_read(vm, in, LM_LP_FEF, &here))
		return false;
	x = (int64_t)s->pc + 2 * ((int64_t)lm_q_pointer(s->fef) -
	    (int64_t)lm_q_pointer(here));
	if (lm_q_data_type(here) != LM_DTP_FEF_POINTER)
		x &= LM_LP_EXS_EXIT_PC_MASK;
	else if (x < 0 || x > (int64_t)LM_LP_EXS_EXIT_PC_MASK)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "the return PC does not fit the exit state's 15-bit field (14.4 step 3)",
		    NULL, s->pc);
	if (!frame_read(vm, in, LM_LP_EXIT_STATE, &exit_state) ||
	    !lm_t0_qbbfl(vm, in, &open))
		return false;
	exit_state &= ~(LM_LP_EXS_EXIT_PC_MASK |
	    LM_LP_EXS_BINDING_BLOCK_PUSHED_MASK);
	exit_state |= (lm_q_t)x | (open ? LM_LP_EXS_BINDING_BLOCK_PUSHED_MASK : 0);
	return frame_write(vm, in, LM_LP_EXIT_STATE, exit_state) &&
	    lm_t0_set_qbbfl(vm, in, false);
}

/* A lexpr or fexpr call (14.5, 14.6) is not specified (14.13 CQ2). */
static bool
not_lexpr_call(lm_t *vm, const insn_t *in)
{
	lm_q_t entry_state;

	if (!frame_read(vm, in, LM_LP_ENTRY_STATE, &entry_state))
		return false;
	if (entry_state & LM_LP_ENS_LCTYP_MASK)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a lexpr or fexpr call: no package specifies its entry (14.13 CQ2)",
		    NULL, 0);
	return true;
}

/* An entry state: local block origin, argument count and unsafe bit. */
static lm_q_t
entry_state(uint32_t origin, uint32_t count, bool unsafe)
{
	return fix((origin & LM_LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN_MASK) |
	    (count << LM_LP_ENS_NUM_ARGS_SUPPLIED_POS) |
	    (unsafe ? LM_LP_ENS_UNSAFE_REST_ARG_MASK : 0));
}

/*
 * The fast entry's specials (15.9, FRMBN1): bit 21 - k of the S-V bitmap
 * binds the slot at ap + 1 + k.
 */
static bool
bind_fast_specials(lm_t *vm, const insn_t *in, const lm_fef_t *fef)
{
	lm_q_t map;
	uint32_t bits, sv = 0;

	if (!fef_word(vm, in, fef, LM_FEFHI_SV_BITMAP, &map))
		return false;
	if (!(map & LM_FEFHI_SVM_ACTIVE_MASK))
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "the S-V bitmap's active bit is clear: the microcode halts (15.9)",
		    NULL, fef->addr + LM_FEFHI_SV_BITMAP);
	bits = map & LM_FEFHI_SVM_BITS_MASK;
	for (uint32_t k = 0; bits != 0; k++) {
		uint32_t bit = LM_FEFHI_SVM_HIGH_BIT_MASK >> k;

		if (!(bits & bit))
			continue;
		bits &= ~bit;
		if (!bind_slot(vm, in, fef, &sv,
		    vm->state.ap + LM_LP_FIRST_ARGUMENT + k))
			return false;
	}
	return true;
}

/* 14.5: entry by the fast argument option. */
static bool
enter_fast(lm_t *vm, const insn_t *in, const lm_fef_t *fef, entry_t *e)
{
	lm_state_t *s = &vm->state;
	lm_q_t w, misc;
	uint32_t max, min, nloc, origin;
	uint32_t count = e->r & (LM_LP_ENS_NUM_ARGS_SUPPLIED_MASK >>
	    LM_LP_ENS_NUM_ARGS_SUPPLIED_POS);
	bool unsafe = false;

	if (!fef_word(vm, in, fef, LM_FEFHI_FAST_ARG_OPT, &w) ||
	    !fef_word(vm, in, fef, LM_FEFHI_MISC, &misc))
		return false;
	max = LM_FIELD_GET(w, FEFHI_FSO_MAX_ARGS);
	min = LM_FIELD_GET(w, FEFHI_FSO_MIN_ARGS);
	nloc = LM_FIELD_GET(misc, FEFHI_MS_LOCAL_BLOCK_LENGTH);
	if (!(w & LM_ARG_DESC_ANY_REST_MASK)) {
		if (!frame_write(vm, in, LM_LP_ENTRY_STATE,
		    entry_state(max + 1, count, false)))
			return false;
		if (e->r != max) {
			e->errors |= min > e->r ? LM_M_ESUBS_TOO_FEW_ARGS_MASK : 0;
			e->errors |= max < e->r ? LM_M_ESUBS_TOO_MANY_ARGS_MASK : 0;
			if (max > e->r && !push_nils(vm, in, max - e->r))
				return false;
		}
		if (!push_nils(vm, in, nloc))
			return false;
	} else {
		if (!not_lexpr_call(vm, in))
			return false;
		e->errors |= min > e->r ? LM_M_ESUBS_TOO_FEW_ARGS_MASK : 0;
		if (e->r <= max) {
			if (!push_nils(vm, in, max - e->r + 1))
				return false;
			origin = max + 1;
		} else {
			/* The arguments past max, ended by the last one's CDR-NIL. */
			if (!lm_t0_push(vm, in, lm_q_make(0, LM_DTP_LIST,
			    s->ap + LM_LP_FIRST_ARGUMENT + max)))
				return false;
			origin = e->r + 1;
			unsafe = true;
		}
		if (!frame_write(vm, in, LM_LP_ENTRY_STATE,
		    entry_state(origin, count, unsafe)))
			return false;
		/* The rest argument is the first local, already pushed. */
		if (nloc == 0)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a fast-option FEF with a rest argument and no locals (14.13 CU7)",
			    NULL, fef->addr);
		if (!push_nils(vm, in, nloc - 1))
			return false;
	}
	if (fef->specials_bound && !bind_fast_specials(vm, in, fef))
		return false;
	e->t = 0;
	return true;
}

static bool
adl_stop(lm_t *vm, const insn_t *in, const adl_t *a, lm_run_t reason,
    const char *what)
{
	return lm_t0_stop_at(vm, in, reason, what, NULL, a->i);
}

/* An ADL word, read raw. */
static bool
adl_word(lm_t *vm, const insn_t *in, const adl_t *a, lm_q_t *q)
{
	return fef_word(vm, in, a->fef, a->i - a->fef->addr, q);
}

/*
 * A typed read the walk makes (14.6): a transport trap there stops
 * (14.13 CU8), since the walk's cursors have no state to resume from.
 */
static bool
adl_typed(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_access_kind_t kind,
    lm_q_t *q)
{
	lm_mem_status_t status = lm_mem_read_typed(va, kind, q, NULL);

	if (status == LM_MEM_TRAP)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a transport trap inside an ADL walk (14.13 CU8)", NULL, va);
	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "a typed read in an ADL walk stopped");
	return true;
}

/* Read an entry: q, past its name word. */
static bool
adl_entry(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t *q)
{
	if (!adl_word(vm, in, a, q))
		return false;
	a->n--;
	if (*q & LM_FEF_NAME_PRESENT_MASK)
		a->i++;
	return true;
}

/* Locate the local block at d, once. */
static void
adl_locate(adl_t *a)
{
	if (!a->has_l) {
		a->l = a->d;
		a->has_l = true;
	}
}

/* *binds*: a special entry binds the slot just matched or pushed. */
static bool
adl_binds(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t q, lm_vaddr_t slot)
{
	if (!(q & LM_FEF_SPECIAL_BIT_MASK))
		return true;
	return bind_slot(vm, in, a->fef, &a->sv, slot);
}

/*
 * Push x into the next slot, bind it, and step past the entry's last
 * word: the end of every entry that fills a slot in phase B.
 */
static bool
adl_fill(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t q, lm_q_t x)
{
	if (!lm_t0_push(vm, in, x) || !adl_binds(vm, in, a, q, vm->state.sp))
		return false;
	a->d++;
	a->i++;
	return true;
}

/* FEF-INI-EFF-ADR's value (14.6, table QBOFDT), from the address word. */
static bool
adl_effective(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t addr, lm_q_t *x)
{
	lm_vaddr_t va;

	switch ((addr >> 6) & 7u) {
	case 0: case 1: case 2: case 3:
		return lm_t0_form_address(vm, in, lm_q_pointer(a->entry->fn),
		    addr & 0377u, &va) && adl_typed(vm, in, va, LM_KIND_TRANSPORT, x);
	case 4:
		if (!vm->constants_known)
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a register-4 init needs the constants origin (boot contract, S3.1)",
			    NULL, 0);
		return lm_t0_form_address(vm, in, vm->constants_origin,
		    addr & 077u, &va) && adl_typed(vm, in, va, LM_KIND_TRANSPORT, x);
	case 5:
		if (!a->has_l)
			return adl_stop(vm, in, a, LM_STOP_HALT,
			    "a LOCAL init before the local block is located: the microcode halts (14.6)");
		return lm_t0_pdl_read(vm, in, a->l, addr & 077u, x);
	case 6:
		return lm_t0_pdl_read(vm, in, vm->state.ap,
		    LM_LP_FIRST_ARGUMENT + (addr & 077u), x);
	default:
		return adl_stop(vm, in, a, LM_STOP_HALT,
		    "a register-7 init: the microcode halts (14.6)");
	}
}

/*
 * QBOPT3 for a special (14.6, 15.9): push the variable's current value,
 * read by TRANSPORT-NO-TRAP through its S-V slot (a typed read of the
 * slot, whose transport follows the value cell pointer), bind the
 * variable to it, then leave NIL in the frame slot.
 */
static bool
adl_bind_current(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t q)
{
	lm_vaddr_t s;
	lm_q_t x;
	lm_mem_status_t status;

	if (!sv_slot(vm, in, a->fef, a->sv, &s) ||
	    !adl_typed(vm, in, s, LM_KIND_TRANSPORT_NO_TRAP, &x) ||
	    !adl_fill(vm, in, a, q, x))
		return false;
	if ((status = lm_mem_write(vm->state.sp, nil(vm))) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "a frame write stopped");
	return true;
}

/*
 * Initialize without an argument (14.6, table QBOPTT): an optional
 * argument not supplied, or an auxiliary variable.
 */
static bool
adl_initialize(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t q)
{
	lm_q_t x, p;

	switch (LM_FIELD_GET(q, FEF_INIT_OPTION)) {
	case LM_FEF_INI_OPT_SA:
		a->i++; /* past the alternate start, which is not taken */
		/* FALLTHROUGH */
	case LM_FEF_INI_NONE:
	case LM_FEF_INI_COMP_C:
	case LM_FEF_INI_SELF:
		if (q & LM_FEF_SPECIAL_BIT_MASK)
			return adl_bind_current(vm, in, a, q);
		x = nil(vm);
		break;
	case LM_FEF_INI_NIL:
		x = nil(vm);
		break;
	case LM_FEF_INI_PNTR:
		a->i++;
		/* The raw read checks that the init word lies in the FEF. */
		if (!adl_word(vm, in, a, &p) || !adl_typed(vm, in, a->i, LM_KIND_TRANSPORT, &x))
			return false;
		break;
	case LM_FEF_INI_C_PNTR:
		a->i++;
		if (!adl_word(vm, in, a, &p) || !adl_typed(vm, in, a->i, LM_KIND_TRANSPORT, &p) ||
		    !adl_typed(vm, in, lm_q_pointer(p), LM_KIND_TRANSPORT, &x))
			return false;
		break;
	case LM_FEF_INI_EFF_ADR:
		a->i++;
		if (!adl_word(vm, in, a, &p) || !adl_effective(vm, in, a, p, &x))
			return false;
		break;
	default:
		return adl_stop(vm, in, a, LM_STOP_UNIMPLEMENTED,
		    "an ADL init option 10-17 (fef.json adl_dispatch, unverified)");
	}
	return adl_fill(vm, in, a, q, x);
}

/* Phase B (14.6, table QBDT2): an entry with no argument left for it. */
static bool
adl_unsupplied(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t q)
{
	bool special = (q & LM_FEF_SPECIAL_BIT_MASK) != 0;

	switch (LM_FIELD_GET(q, FEF_ARG_SYNTAX)) {
	case LM_FEF_ARG_REQ:
		a->entry->errors |= LM_M_ESUBS_TOO_FEW_ARGS_MASK;
		return adl_fill(vm, in, a, q, nil(vm));
	case LM_FEF_ARG_OPT:
		if (a->has_l)
			return adl_stop(vm, in, a, LM_STOP_HALT,
			    "an optional argument after the local block: the microcode halts (14.6)");
		return adl_initialize(vm, in, a, q);
	case LM_FEF_ARG_REST:
		adl_locate(a);
		return adl_fill(vm, in, a, q, nil(vm));
	case LM_FEF_ARG_AUX:
		adl_locate(a);
		return adl_initialize(vm, in, a, q);
	case LM_FEF_ARG_FREE:
		if (special)
			a->sv++;
		a->i++;
		return true;
	case LM_FEF_ARG_INTERNAL:
	case LM_FEF_ARG_INTERNAL_AUX:
		if (special) {
			a->sv++;
			a->i++;
			return true;
		}
		adl_locate(a);
		if (!lm_t0_push(vm, in, nil(vm)))
			return false;
		a->d++;
		a->i++;
		return true;
	default:
		return adl_stop(vm, in, a, LM_STOP_HALT,
		    "ADL argument syntax 7: the microcode halts (14.6)");
	}
}

/* Phase A (14.6, table QREDT1): an entry matched to the argument at d. */
static bool
adl_match(lm_t *vm, const insn_t *in, adl_t *a, lm_q_t q)
{
	lm_q_t start;
	lm_q_t rest;

	switch (LM_FIELD_GET(q, FEF_ARG_SYNTAX)) {
	case LM_FEF_ARG_REQ:
		break;
	case LM_FEF_ARG_OPT:
		switch (LM_FIELD_GET(q, FEF_INIT_OPTION)) {
		case LM_FEF_INI_NONE:
		case LM_FEF_INI_NIL:
		case LM_FEF_INI_COMP_C:
		case LM_FEF_INI_SELF:
			break;
		case LM_FEF_INI_PNTR:
		case LM_FEF_INI_C_PNTR:
		case LM_FEF_INI_EFF_ADR:
			a->i++; /* past the init word */
			break;
		case LM_FEF_INI_OPT_SA:
			a->i++;
			if (!adl_word(vm, in, a, &start))
				return false;
			a->entry->pc = lm_q_pointer(start);
			break;
		default:
			return adl_stop(vm, in, a, LM_STOP_UNIMPLEMENTED,
			    "an ADL init option 10-17 (fef.json adl_dispatch, unverified)");
		}
		break;
	case LM_FEF_ARG_REST:
		rest = lm_q_make(0, LM_DTP_LIST, a->d);
		a->d += a->left;
		a->left = 0;
		adl_locate(a);
		if (!lm_t0_push(vm, in, rest))
			return false;
		a->unsafe = true;
		if (!adl_binds(vm, in, a, q, vm->state.sp))
			return false;
		a->i++;
		return true;
	case LM_FEF_ARG_AUX:
	case LM_FEF_ARG_FREE:
	case LM_FEF_ARG_INTERNAL:
	case LM_FEF_ARG_INTERNAL_AUX:
		a->entry->errors |= LM_M_ESUBS_TOO_MANY_ARGS_MASK;
		a->d += a->left;
		a->left = 0;
		return adl_unsupplied(vm, in, a, q);
	default:
		return adl_stop(vm, in, a, LM_STOP_HALT,
		    "ADL argument syntax 7: the microcode halts (14.6)");
	}
	if (!adl_binds(vm, in, a, q, a->d))
		return false;
	a->d++;
	a->i++;
	a->left--;
	return true;
}

/*
 * 14.6: entry by the ADL. Phase A matches entries to the supplied
 * arguments, phase B fills the rest of the frame; a rest argument or a
 * non-argument entry in phase A takes every argument left (left := 0).
 */
static bool
enter_adl(lm_t *vm, const insn_t *in, const lm_fef_t *fef, entry_t *e)
{
	lm_state_t *s = &vm->state;
	lm_q_t q;
	lm_vaddr_t v;
	/* The ADL as the decoder read and walked it (lm_fef_t adl_origin). */
	adl_t a = {.fef = fef, .entry = e, .i = fef->addr + fef->adl_origin,
	    .n = fef->adl_length, .d = s->ap + LM_LP_FIRST_ARGUMENT,
	    .left = e->r};

	if (!not_lexpr_call(vm, in))
		return false;
	while (a.left > 0) {
		if (a.n == 0) {
			e->errors |= LM_M_ESUBS_TOO_MANY_ARGS_MASK;
			a.d += a.left;
			a.left = 0;
			break;
		}
		if (!adl_entry(vm, in, &a, &q) || !adl_match(vm, in, &a, q))
			return false;
	}
	while (a.n > 0)
		if (!adl_entry(vm, in, &a, &q) || !adl_unsupplied(vm, in, &a, q))
			return false;
	adl_locate(&a);
	if (!frame_write(vm, in, LM_LP_ENTRY_STATE, fix(
	    ((a.l - s->ap) & LM_LP_ENS_MACRO_LOCAL_BLOCK_ORIGIN_MASK) |
	    (((e->r << LM_LP_ENS_NUM_ARGS_AND_UNSAFE_FLAG_POS) |
	    (a.unsafe ? LM_LP_ENS_UNSAFE_REST_ARG_MASK : 0)) &
	    LM_LP_ENS_NUM_ARGS_AND_UNSAFE_FLAG_MASK))))
		return false;
	if (!lm_t0_form_address(vm, in, lm_q_pointer(e->fn),
	    LM_FEFHI_SPECIAL_VALUE_CELL_PNTRS + a.sv, &v))
		return false;
	e->t = (e->fn & ~LM_Q_POINTER_MASK) | v;
	return true;
}

/* 14.7: finishing the entry. */
static bool
finish_entry(lm_t *vm, const insn_t *in, const entry_t *e)
{
	lm_state_t *s = &vm->state;
	lm_q_t flags;

	s->t = e->t;
	s->fef = e->fn;
	s->pc = e->pc;
	if (!variable_read(vm, in, LM_MVAR_MODE_FLAGS, &flags))
		return false;
	if (flags & LM_M_FLAGS_TRAP_ON_CALL_MASK)
		return lm_t0_trap(vm, in, "CALL-TRAP", 0);
	s->ipmark = s->ap;
	if (e->errors == 0)
		return true;
	return lm_t0_push(vm, in, fix(e->errors)) &&
	    lm_t0_trap(vm, in, "FUNCTION-ENTRY", 0);
}

/*
 * 14.4: one activation of the block at ipmark, with the given leave. A FEF
 * is entered only with no continuation pending: the micro leave has saved
 * them, and on the CADR the main loop starts with only the micro-stack's
 * base (stack-group contract 7.4), so a token left over would never run.
 */
static bool
activate_once(lm_t *vm, const insn_t *in, leave_t leave)
{
	lm_state_t *s = &vm->state;
	lm_vaddr_t frame = s->ipmark;
	entry_t e = {.r = s->sp - s->ipmark};
	lm_q_t call_state;
	lm_fef_t fef;
	callee_t callee;

	if (!lm_t0_pdl_read(vm, in, frame, LM_LP_FEF, &e.fn) ||
	    !nil_t_known(vm, in))
		return false;
	callee = lm_t0_callee_dispatch(vm, in, frame, e.r, &e.fn, leave);
	if (callee != CALLEE_FEF)
		return callee == CALLEE_DONE;
	if (vm->activation != 0)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "an activation asked for by a callee that then reached a FEF",
		    NULL, frame);
	if (vm->ntokens != 0)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a FEF entered by 14.4's leave with microcode continuations pending (stack-group contract 7.4: none is pending at the main loop); the address is the innermost token",
		    NULL, vm->tokens[vm->ntokens - 1]);
	if (!metering_off(vm, in))
		return false;
	s->ap = frame;
	if (!lm_t0_fef_open(vm, in, e.fn, &fef) ||
	    !frame_read(vm, in, LM_LP_CALL_STATE, &call_state))
		return false;
	if (fef.self_mapping && !(call_state & LM_LP_CLS_SELF_MAP_PROVIDED_MASK))
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a method FEF needs SELF-MAPPING-TABLE bound: S3.5 and S2.8 (14.4 step 4)",
		    NULL, fef.addr);
	e.pc = fef.start_pc;
	if (!(fef.fast_arg ? enter_fast(vm, in, &fef, &e) :
	    enter_adl(vm, in, &fef, &e)))
		return false;
	/* The entry state is written: LOCAL addresses are derived (D7). */
	vm->localp_known = true;
	return finish_entry(vm, in, &e);
}

/*
 * The activation loop (interp_internal.h). Inside it a request is
 * recorded in vm->activation, at most one at a time: each requester (a
 * return's D-LAST delivery, lm_t0_ucall) is the last step of the work
 * that reaches it, so the loop sees the request before another can be
 * made. Each pass consumes one, so the loop ends when an activation
 * makes no further request.
 */
bool
lm_t0_activate(lm_t *vm, const insn_t *in, leave_t leave)
{
	bool ok;

	if (vm->activating) {
		if (vm->activation != 0)
			return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
			    "a second activation asked for inside one pass of the activation loop",
			    NULL, vm->state.ipmark);
		vm->activation = leave;
		return true;
	}
	vm->activating = true;
	do {
		vm->activation = 0;
		ok = activate_once(vm, in, leave);
		leave = (leave_t)vm->activation;
	} while (ok && leave != 0);
	vm->activating = false;
	vm->activation = 0;
	return ok;
}

/* 14.4: activate the block at ipmark, with 14.4 step 3's leave. */
bool
lm_t0_call_activate(lm_t *vm, const insn_t *in)
{
	return lm_t0_activate(vm, in, LEAVE_CALL);
}

/*
 * 14.8 step 7: the frame below, by the call state's deltas, which must
 * lead to a frame below this one with its open block between it and sp.
 */
static bool
pop_frame(lm_t *vm, const insn_t *in, lm_q_t call_state)
{
	lm_state_t *s = &vm->state;
	uint32_t to_open = LM_FIELD_GET(call_state, LP_CLS_DELTA_TO_OPEN_BLOCK);
	uint32_t to_active = LM_FIELD_GET(call_state,
	    LP_CLS_DELTA_TO_ACTIVE_BLOCK);
	int64_t ipmark = (int64_t)s->ap - to_open;
	int64_t ap = (int64_t)s->ap - to_active;

	if (to_open == 0)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a return from the stack group's first frame is S3.7's (14.8 step 7)",
		    NULL, s->ap);
	if (ap < (int64_t)vm->pdl_origin + 3 || ap >= (int64_t)s->ap ||
	    ipmark < ap || ipmark > (int64_t)s->sp)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a call state's deltas do not lead to a frame below this one (14.8 step 7)",
		    NULL, s->ap);
	s->ipmark = (lm_vaddr_t)ipmark;
	s->ap = (lm_vaddr_t)ap;
	return true;
}

/*
 * 14.8 step 9: the caller's qbbfl, its saved micro-stack block (pushed in
 * front of the pending continuations, callee contract 12.3), and its FEF
 * and PC. A caller whose slot holds no FEF is returned from again at once
 * when the destination `dest` is D-RETURN, and its FEF and PC are not
 * restored (callee contract 12.2); with any other destination it stops.
 */
static bool
restore_caller(lm_t *vm, const insn_t *in, unsigned dest)
{
	lm_state_t *s = &vm->state;
	lm_q_t exit_state, caller;
	lm_fef_t fef;

	if (!frame_read(vm, in, LM_LP_EXIT_STATE, &exit_state) ||
	    !lm_t0_set_qbbfl(vm, in,
	    (exit_state & LM_LP_EXS_BINDING_BLOCK_PUSHED_MASK) != 0))
		return false;
	if ((exit_state & LM_LP_EXS_MICRO_STACK_SAVED_MASK) &&
	    !lm_t0_micro_restore(vm, in))
		return false;
	if (!frame_read(vm, in, LM_LP_FEF, &caller))
		return false;
	if (lm_q_data_type(caller) != LM_DTP_FEF_POINTER) {
		if (dest == DEST_RETURN)
			return true;
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a return other than D-RETURN to a frame whose %LP-FEF slot holds no FEF pointer: the CADR resumes at a PC counted from that word (callee contract 12.2, CE6)",
		    NULL, s->ap);
	}
	if (!lm_t0_fef_open(vm, in, caller, &fef))
		return false;
	s->fef = caller;
	s->pc = LM_FIELD_GET(exit_state, LP_EXS_EXIT_PC);
	/* A frame has returned: LOCAL addresses are derived (state contract D7). */
	vm->localp_known = true;
	return true;
}

/*
 * 14.8: return t from the current frame. A frame whose call state says
 * D-RETURN returns again from its caller; each pass lowers ap, so the
 * chain ends.
 */
bool
lm_t0_return(lm_t *vm, const insn_t *in)
{
	lm_state_t *s = &vm->state;
	lm_q_t call_state, entry;
	unsigned dest;
	bool open;

	for (;;) {
		if (s->ap != s->ipmark && !lm_t0_return_open(vm, in))
			return false;
		if (!frame_read(vm, in, LM_LP_CALL_STATE, &call_state))
			return false;
		if (call_state & LM_LP_CLS_TRAP_ON_EXIT_MASK)
			return lm_t0_trap(vm, in, "EXIT-TRAP", 0);
		if (!lm_t0_qbbfl(vm, in, &open) ||
		    (open && !lm_t0_unbind_block(vm, in)))
			return false;
		if (!frame_read(vm, in, LM_LP_ENTRY_STATE, &entry))
			return false;
		if (lm_q_data_type(s->t) == LM_DTP_STACK_CLOSURE ||
		    (entry & LM_LP_ENS_ENVIRONMENT_POINTER_POINTS_HERE_MASK))
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a stack closure returned or a frame's environment copied: S3.5 (14.8 step 5)",
			    NULL, s->ap);
		if (call_state & LM_LP_CLS_ADI_PRESENT_MASK) {
			if (!lm_t0_return_adi(vm, in)) /* below the ADI */
				return false;
		} else {
			s->sp = s->ap - 4; /* below the call block */
		}
		dest = LM_FIELD_GET(call_state, LP_CLS_DESTINATION);
		if (!pop_frame(vm, in, call_state) || !metering_off(vm, in) ||
		    !restore_caller(vm, in, dest))
			return false;
		switch (dest) {
		case DEST_IGNORE:
			return true;
		case DEST_PDL:
			return lm_t0_push(vm, in,
			    lm_q_with_cdr_code(typed_pointer(s->t), LM_CDR_NEXT));
		case DEST_RETURN:
			continue;
		case DEST_LAST:
			return lm_t0_push(vm, in,
			    lm_q_with_cdr_code(typed_pointer(s->t), LM_CDR_NIL)) &&
			    lm_t0_call_activate(vm, in);
		case DEST_MICRO:
			/*
			 * The value goes to the innermost pending continuation,
			 * which the run loop runs (lm_t0_run_tokens). With none
			 * pending the CADR would act as D-IGNORE on a corrupted
			 * call state; the runtime stops (14.8 step 10).
			 */
			if (vm->ntokens != 0)
				return true;
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a return to D-MICRO with no continuation pending (14.8 step 10)",
			    NULL, s->ap);
		case 5: case 6: case 7:
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "a call state's destination 5-7: the microcode halts (14.8 step 10)",
			    NULL, s->ap);
		default:
			return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
			    "a call state's destination past the 8-entry dispatch table (14.8 step 10)",
			    NULL, s->ap);
		}
	}
}

/* QICALL CALL (14.2): fetch the function, open a call block. */
bool
lm_t0_op_call(lm_t *vm, const insn_t *in)
{
	return lm_t0_fetch_operand(vm, in) &&
	    lm_t0_call_open(vm, in, vm->state.t, in->op.dest);
}

/* QICAL0 CALL0 (14.2, 14.4): open a call block and activate it at once. */
bool
lm_t0_op_call0(lm_t *vm, const insn_t *in)
{
	return lm_t0_fetch_operand(vm, in) &&
	    lm_t0_call_open(vm, in, vm->state.t, in->op.dest) &&
	    lm_t0_call_activate(vm, in);
}

/*
 * Sets (on) or clears the bits `mask` of the PDL word `index` words from
 * `base`, raw.
 */
static bool
pdl_set_bits(lm_t *vm, const insn_t *in, lm_vaddr_t base, int64_t index,
    uint32_t mask, bool on)
{
	lm_q_t q;

	return lm_t0_pdl_read(vm, in, base, index, &q) &&
	    pdl_write(vm, in, base, index, on ? q | mask : q & ~mask);
}

/*
 * 21.3 step 6, the n ADI pairs from s - 2n + 1 to s below the block just
 * opened at s + 1: the previous-ADI flag set in every word but the lowest,
 * cleared in that one; LCTYP in the entry state set when an info word (s,
 * s - 2, ...) is a fexpr call; ADI-PRESENT set in the call state. Step 4
 * has checked that the 2n words lie above ap. A funnel stop partway leaves
 * the words rewritten so far; each was read just before its write.
 */
static bool
mark_adi(lm_t *vm, const insn_t *in, lm_vaddr_t s, uint32_t n)
{
	const lm_vaddr_t z = s + 4; /* the block's function word */
	bool fexpr = false;

	for (uint32_t k = 0; k < 2 * n; k++) {
		const int64_t index = -(int64_t)k;
		lm_q_t q;

		if (!lm_t0_pdl_read(vm, in, s, index, &q))
			return false;
		if (k % 2 == 0 &&
		    LM_FIELD_GET(q, ADI_TYPE) == LM_ADI_FEXPR_CALL)
			fexpr = true;
		q = k == 2 * n - 1 ? q & ~LM_ADI_PREVIOUS_ADI_FLAG_MASK :
		    q | LM_ADI_PREVIOUS_ADI_FLAG_MASK;
		if (!pdl_write(vm, in, s, index, q))
			return false;
	}
	return pdl_set_bits(vm, in, z, LM_LP_ENTRY_STATE, LM_LP_ENS_LCTYP_MASK,
	    fexpr) &&
	    pdl_set_bits(vm, in, z, LM_LP_CALL_STATE,
	    LM_LP_CLS_ADI_PRESENT_MASK, true);
}

/*
 * %OPEN-CALL-BLOCK, MISC 347 (21.3): pop the destination d, the ADI pair
 * count n and the function fn; open a block for fn with destination d
 * (lm_t0_call_open), mark the ADI below it; t := fn; deliver. No operand
 * is type-checked and nothing traps. A stop restores the state at the
 * start (21.10): ipmark, sp, t and the three operand words, which the
 * block's pushes overwrite.
 */
bool
lm_t0_op_open_call_block(lm_t *vm, const insn_t *in)
{
	lm_state_t *st = &vm->state;
	const lm_vaddr_t sp = st->sp, ipmark = st->ipmark;
	const lm_q_t t = st->t;
	lm_q_t ops[3]; /* fn, n and d: the words at sp - 2 to sp */
	lm_vaddr_t s = sp - 3;
	unsigned d;
	uint32_t n;

	for (int k = 0; k < 3; k++)
		if (!lm_t0_pdl_read(vm, in, sp, k - 2, &ops[k]))
			return false;
	d = lm_q_pointer(ops[2]);
	if (d == DEST_MICRO)
		d = DEST_RETURN; /* the routine maps the old D-RETURN code */
	if (d > DEST_LAST)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%OPEN-CALL-BLOCK with a destination other than 0 to 4 (21.11 OQ1); the address is the destination",
		    NULL, lm_q_pointer(ops[2]));
	n = lm_q_pointer(ops[1]);
	if (n > 0 && 2 * (int64_t)n > (int64_t)s - st->ap)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%OPEN-CALL-BLOCK's ADI reaches the current frame at ap (21.11 OQ2); the address is the pair count",
		    NULL, n);
	st->sp = s;
	if (!lm_t0_call_open(vm, in, typed_pointer(ops[0]), d) ||
	    (n > 0 && !mark_adi(vm, in, s, n))) {
		/*
		 * Each rewind writes one operand back at the sp it is given
		 * and keeps the report; then sp is the start's again.
		 */
		st->ipmark = ipmark;
		for (int k = 0; k < 3; k++)
			lm_t0_rewind(vm, in, sp + (lm_vaddr_t)k - 2, t, ops[k]);
		st->sp = sp;
		return false;
	}
	st->t = typed_pointer(ops[0]);
	return lm_t0_deliver(vm, in);
}

/*
 * %ACTIVATE-OPEN-CALL-BLOCK, MISC 349 (21.3): the word at sp, the last
 * argument or the function word, gets CDR-NIL; the open block is
 * activated. The instruction's destination is not used.
 */
bool
lm_t0_op_activate_open_call_block(lm_t *vm, const insn_t *in)
{
	lm_q_t q;

	return lm_t0_pdl_read(vm, in, vm->state.sp, 0, &q) &&
	    pdl_write(vm, in, vm->state.sp, 0,
	    lm_q_with_cdr_code(q, LM_CDR_NIL)) &&
	    lm_t0_call_activate(vm, in);
}
