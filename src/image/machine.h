/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The steps lm_load (a state image) and lm_boot (a disk) share to make a
 * machine ready to run (docs/boot-contract.md section 1). They differ in
 * where the values come from; these steps take the values and do the
 * rest the same way for both:
 *
 *   - lm_machine_declare_table() declares the page hash table and the
 *     wired size to the funnel;
 *   - lm_machine_attach_devices() installs the device models for vm
 *     (lm/devices.h);
 *   - lm_machine_attach() installs the A-memory window's device for vm
 *     once vm->a_memory holds its words;
 *   - lm_machine_finish() runs lm_run's entry check, last.
 *
 * Every one of them, and lm_machine_stop(), leaves a machine it refuses
 * with nothing holding it: neither the pager (lm/pager.h), the A-memory
 * window's device, the device models nor the disk (lm_machine_detach()),
 * so a refused vm may be freed or moved. Internal to src/image.
 */

#ifndef LM_IMAGE_MACHINE_H
#define LM_IMAGE_MACHINE_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"

/*
 * Removes the pager, the A-memory window's device, the device models and
 * the disk.
 */
void lm_machine_detach(void);

/*
 * Stops the machine with `reason` (LM_STOP_FAULT for a refusal,
 * LM_STOP_UNIMPLEMENTED for a case the runtime cannot build yet), `what`
 * and `address`, with the funnel's report when `has_mem`, and detaches
 * (lm_machine_detach()). Returns false, so a caller can return it.
 */
bool lm_machine_stop(lm_t *vm, lm_run_t reason, const char *what,
    uint32_t address, bool has_mem);

/*
 * Declares the page hash table of `limit` words (a whole number of
 * entries) at store index `first`, with index mask `mask`, and the wired
 * size of `wired_pages` pages. lm_mem_set_page_table bounds the table and
 * the wired size against the store and the paged space and checks that
 * the mask selects whole entries; a mask past twice the limit passes, and
 * the first lookup stops LM_MEM_BAD_TABLE (lm/pht.h). Refuses (FAULT) and
 * returns false otherwise; `limit_register` is the address a refusal of
 * the limit names.
 */
bool lm_machine_declare_table(lm_t *vm, lm_paddr_t first, uint32_t limit,
    uint32_t mask, uint32_t wired_pages, uint32_t limit_register);

/* Installs the device models for vm; refuses (FAULT) if not. */
bool lm_machine_attach_devices(lm_t *vm);

/* Installs the A-memory window's device for vm; refuses (FAULT) if not. */
bool lm_machine_attach(lm_t *vm);

/*
 * lm_run's entry check, with no instruction run: it bounds the PDLs and
 * frame pointers against the facts. Returns whether it passed; on a
 * failure vm->state.stop is lm_run's FAULT report, detached.
 */
bool lm_machine_finish(lm_t *vm);

#endif
