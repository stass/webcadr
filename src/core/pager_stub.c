/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A stand-in for the pager's touch (docs/allocator-contract.md section
 * 13) until the pager (plan.md S3.2, src/core/pager.c) provides it: a
 * resident page is touched by a raw read of va, as the CADR's CONSF reads
 * it; a page the funnel cannot fill, created or not, needs the pager's
 * fault path and stops. A touch for creation of a resident page keeps
 * its words, where the pager refills the page with DTP-TRAP words.
 */

#include <stdbool.h>

#include "lm/interp.h"
#include "lm/mem.h"

#include "interp_internal.h"

bool
lm_pager_touch(lm_t *vm, const insn_t *in, lm_vaddr_t va, bool create)
{
	lm_q_t q;
	lm_mem_status_t status = lm_mem_read(va, &q);

	(void)create;
	if (status == LM_MEM_PAGE_FAULT)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a page the allocator touches is not resident: the pager "
		    "(S3.2) is not implemented", NULL, va);
	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "an allocator page touch stopped");
}
