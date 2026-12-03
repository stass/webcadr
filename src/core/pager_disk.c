/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The pager's disk transfer (include/lm/pager.h, lm_pager_disk_transfer):
 * the disk primitive's lm_disk_transfer (docs/device-contract.md 2.4,
 * src/dev/disk.c). That primitive stops the run itself, naming an
 * instruction; the pager runs inside a funnel access, so it is called
 * for the instruction at the machine's PC, and its stop is passed on as
 * the pager's: its reason as the funnel status that maps back to it
 * (HALT, UNIMPLEMENTED, or FAULT through LM_MEM_BAD_TABLE) and its
 * sentence as the report's name. The swap writes no request block, so
 * the controller's read registers are dropped.
 */

#include "interp_internal.h"

#include "lm/pager.h"

lm_mem_status_t
lm_pager_disk_transfer(lm_t *vm, uint32_t command, uint32_t clp, uint32_t da)
{
	const insn_t in = { .fef = vm->state.fef, .pc = vm->state.pc };
	lm_disk_result_t r;
	lm_mem_status_t status;

	if (lm_disk_transfer(vm, &in, command, clp, da, &r))
		return LM_MEM_OK;
	switch (vm->state.stop.reason) {
	case LM_STOP_HALT:
		status = LM_MEM_HALT;
		break;
	case LM_STOP_UNIMPLEMENTED:
		status = LM_MEM_UNIMPLEMENTED;
		break;
	default:
		status = LM_MEM_BAD_TABLE;	/* reported as FAULT */
		break;
	}
	return lm_mem_stop_pager(status, clp, 0, vm->state.stop.what);
}
