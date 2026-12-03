/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The page-table misc instructions (docs/pager-contract.md section 12),
 * thin handlers over the pager (include/lm/pager.h). Each pops its
 * arguments, last on top, and delivers its value in t.
 */

#include "interp_internal.h"

#include "lm/pager.h"
#include "lm/pht.h"

static lm_q_t
fixnum(uint32_t n)
{
	return lm_q_make(0, LM_DTP_FIX, n & LM_Q_POINTER_MASK);
}

static bool
pager_stop(lm_t *vm, const insn_t *in, lm_mem_status_t status)
{
	return lm_t0_mem_stop(vm, in, status, "the pager stopped");
}

/* %PAGE-STATUS, MISC 431 (12.1). */
bool
lm_t0_op_page_status(lm_t *vm, const insn_t *in)
{
	lm_q_t a;
	uint32_t s;
	bool found;
	lm_mem_status_t status;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &a))
		return false;
	if ((status = lm_pager_page_status(vm, a, &found, &s)) != LM_MEM_OK)
		return pager_stop(vm, in, status);
	vm->state.t = found ? fixnum(s) : nil(vm);
	return lm_t0_deliver(vm, in);
}

/* %CHANGE-PAGE-STATUS, MISC 401 (12.2): NIL leaves a field. */
bool
lm_t0_op_change_page_status(lm_t *vm, const insn_t *in)
{
	lm_q_t a, s, m;
	uint32_t swap, bits;
	bool found;
	lm_mem_status_t status;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &m) ||
	    !lm_t0_pop(vm, in, &s) || !lm_t0_pop(vm, in, &a))
		return false;
	swap = typed_pointer(s);
	bits = typed_pointer(m);
	status = lm_pager_change_status(vm, lm_q_pointer(a),
	    is_nil(vm, s) ? NULL : &swap, is_nil(vm, m) ? NULL : &bits, false,
	    &found);
	if (status != LM_MEM_OK)
		return pager_stop(vm, in, status);
	vm->state.t = truth(vm, found);
	return lm_t0_deliver(vm, in);
}

/* %COMPUTE-PAGE-HASH, MISC 363 (12.3). */
bool
lm_t0_op_compute_page_hash(lm_t *vm, const insn_t *in)
{
	const lm_mem_page_table_t d = lm_mem_page_table();
	const lm_pht_t t = { .mask = d.mask, .limit = d.words };
	lm_q_t a;

	if (!lm_t0_pop(vm, in, &a))
		return false;
	if (d.words == 0)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "no page hash table is declared", NULL, 0);
	vm->state.t = fixnum(lm_pht_hash(&t, lm_q_pointer(a) >> LM_PAGE_BITS));
	return lm_t0_deliver(vm, in);
}

/* %CREATE-PHYSICAL-PAGE, MISC 402 (12.4). */
bool
lm_t0_op_create_physical_page(lm_t *vm, const insn_t *in)
{
	lm_q_t pa;
	lm_mem_status_t status;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &pa))
		return false;
	if ((status = lm_pager_create_frame(vm, pa)) != LM_MEM_OK)
		return pager_stop(vm, in, status);
	vm->state.t = truth(vm, true);
	return lm_t0_deliver(vm, in);
}

/* %DELETE-PHYSICAL-PAGE, MISC 403 (12.5). */
bool
lm_t0_op_delete_physical_page(lm_t *vm, const insn_t *in)
{
	lm_q_t pa;
	bool done;
	lm_mem_status_t status;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &pa))
		return false;
	status = lm_pager_evict(vm, (pa >> LM_PAGE_BITS) & 037777u, &done);
	if (status != LM_MEM_OK)
		return pager_stop(vm, in, status);
	vm->state.t = truth(vm, done);
	return lm_t0_deliver(vm, in);
}

/* %FINDCORE, MISC 444 (12.6). */
bool
lm_t0_op_findcore(lm_t *vm, const insn_t *in)
{
	uint32_t frame;
	lm_mem_status_t status;

	if ((status = lm_pager_findcore(vm, false, &frame)) != LM_MEM_OK)
		return pager_stop(vm, in, status);
	vm->state.t = fixnum(frame);
	return lm_t0_deliver(vm, in);
}

/* %PAGE-IN, MISC 445 (12.7): arguments frame, virtual page. */
bool
lm_t0_op_page_in(lm_t *vm, const insn_t *in)
{
	lm_q_t frame, vpage;
	bool done;
	lm_mem_status_t status;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &vpage) ||
	    !lm_t0_pop(vm, in, &frame))
		return false;
	if ((status = lm_pager_page_in(vm, frame, vpage, &done)) != LM_MEM_OK)
		return pager_stop(vm, in, status);
	vm->state.t = truth(vm, done);
	return lm_t0_deliver(vm, in);
}

/*
 * %PHYSICAL-ADDRESS, MISC 439 (12.8): a raw read of the address, which
 * may fault, then the frame of its page. A direct address (a window or
 * a device page) stops: its frame is the device's, not a store frame.
 */
bool
lm_t0_op_physical_address(lm_t *vm, const insn_t *in)
{
	lm_q_t a, q;
	lm_vaddr_t va;
	lm_xlate_t e;
	lm_mem_status_t status;

	if (!lm_t0_pop(vm, in, &a))
		return false;
	va = lm_q_pointer(a);
	if (va >= LM_PAGED_LIMIT)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%PHYSICAL-ADDRESS of a direct address", NULL, va);
	if ((status = lm_mem_read(va, &q)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the %PHYSICAL-ADDRESS read stopped");
	e = lm_xlate_get(va >> LM_PAGE_BITS);
	if (e & LM_XLATE_DEVICE)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%PHYSICAL-ADDRESS of a device page", NULL, va);
	vm->state.t = fixnum((e & LM_XLATE_FRAME_MASK) << LM_PAGE_BITS |
	    (va & (LM_PAGE_SIZE - 1u)));
	return lm_t0_deliver(vm, in);
}

/* %PAGE-TRACE, MISC 294 (12.9): only NIL, which leaves tracing off. */
bool
lm_t0_op_page_trace(lm_t *vm, const insn_t *in)
{
	lm_q_t a;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &a))
		return false;
	if (!is_nil(vm, a))
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "U2: %PAGE-TRACE turns page tracing on", NULL, 0);
	vm->state.t = nil(vm);
	return lm_t0_deliver(vm, in);
}
