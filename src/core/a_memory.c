/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The A-memory window's device (lm/a_memory.h).
 */

#include "lm/a_memory.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/state_layout.h"

#define A_MEMORY_EXTENT(name, lowest, limit) \
	_Static_assert(LM_WINDOW_##name != LM_WINDOW_A_MEMORY || \
	    ((lowest) == LM_WINDOW_BASE && \
	    (limit) - (lowest) == LM_A_MEMORY_WORDS), \
	    "lm_t's a_memory is the A-memory window, from LM_WINDOW_BASE");
LM_WINDOWS(A_MEMORY_EXTENT)
#undef A_MEMORY_EXTENT

_Static_assert(LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS < LM_A_MEMORY_WORDS,
    "%LOWEST-DIRECT-VIRTUAL-ADDRESS is an A-memory word");

/* Whether A-memory word `index` is in the window set. */
static bool
served(uint32_t index)
{
	for (size_t r = 0; r < LM_STATE_WINDOW_A_RANGES; r++)
		if (index >= lm_state_window_a[r].first &&
		    index <= lm_state_window_a[r].last)
			return true;
	return false;
}

bool
lm_a_memory_device(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr,
    lm_q_t *word)
{
	lm_q_t *a = ((lm_t *)ctx)->a_memory;
	uint32_t index = vaddr - LM_WINDOW_BASE;

	if (vaddr < LM_WINDOW_BASE || index >= LM_A_MEMORY_WORDS ||
	    !served(index))
		return false;
	switch (op) {
	case LM_DEVICE_READ:
		*word = a[index];
		return true;
	case LM_DEVICE_WRITE:
		if (index == LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS &&
		    *word != a[index])
			return false;
		a[index] = *word;
		return true;
	}
	return false;
}

lm_mem_status_t
lm_a_memory_attach(lm_t *vm)
{
	lm_mem_status_t status;

	status = lm_mem_set_device(LM_WINDOW_A_MEMORY, lm_a_memory_device, vm,
	    LM_DEVICE_READS_PURE);
	if (status != LM_MEM_OK)
		return status;
	return lm_mem_set_device(LM_DEVICE_M_MEMORY, lm_a_memory_device, vm,
	    LM_DEVICE_READS_PURE);
}

void
lm_a_memory_detach(void)
{
	(void)lm_mem_set_device(LM_WINDOW_A_MEMORY, NULL, NULL,
	    LM_DEVICE_READS_MAY_ACT);
	(void)lm_mem_set_device(LM_DEVICE_M_MEMORY, NULL, NULL,
	    LM_DEVICE_READS_MAY_ACT);
}
