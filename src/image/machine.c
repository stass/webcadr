/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The steps lm_load and lm_boot share (machine.h,
 * docs/boot-contract.md 1).
 */

#include "machine.h"

#include <stdbool.h>
#include <stdint.h>

#include "lm/a_memory.h"
#include "lm/address_layout.h"
#include "lm/devices.h"
#include "lm/mem.h"
#include "lm/pager.h"

void
lm_machine_detach(void)
{
	lm_pager_detach();
	lm_a_memory_detach();
	lm_devices_detach();
	lm_disk_detach();
}

bool
lm_machine_stop(lm_t *vm, lm_run_t reason, const char *what,
    uint32_t address, bool has_mem)
{
	lm_machine_detach();
	vm->state.stop = (lm_stop_t){
		.reason = reason, .what = what, .address = address,
		.has_mem = has_mem,
	};
	if (has_mem)
		vm->state.stop.mem = *lm_mem_report();
	return false;
}

bool
lm_machine_declare_table(lm_t *vm, lm_paddr_t first, uint32_t limit,
    uint32_t mask, uint32_t wired_pages, uint32_t limit_register)
{
	if (limit == 0 || limit % LM_PHT_ENTRY_WORDS != 0)
		return lm_machine_stop(vm, LM_STOP_FAULT, "A-PHT-INDEX-LIMIT is "
		    "not a whole number of page hash table entries",
		    limit_register, false);
	if (lm_mem_set_page_table(first, limit / LM_PHT_ENTRY_WORDS, mask,
	    wired_pages) != LM_MEM_OK)
		return lm_machine_stop(vm, LM_STOP_FAULT, "the page hash table "
		    "registers or the wired size do not fit the store", 0, true);
	return true;
}

bool
lm_machine_attach_devices(lm_t *vm)
{
	if (lm_devices_attach(vm) != LM_MEM_OK)
		return lm_machine_stop(vm, LM_STOP_FAULT, "the device models "
		    "cannot be installed", 0, true);
	return true;
}

bool
lm_machine_attach(lm_t *vm)
{
	if (lm_a_memory_attach(vm) != LM_MEM_OK)
		return lm_machine_stop(vm, LM_STOP_FAULT, "the A-memory window's "
		    "device cannot be installed", 0, true);
	return true;
}

bool
lm_machine_finish(lm_t *vm)
{
	if (lm_run(vm, 0) != LM_STOP_BUDGET) {
		lm_machine_detach();
		return false;
	}
	return true;
}
