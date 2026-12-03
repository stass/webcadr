/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The boot's guest accesses (docs/boot-contract.md section 1, phase 5:
 * items B12-B16), for lm_boot (src/image/boot.c) only, not part of the
 * runtime's interface: it rewrites A 41-50 and the bottom of the regular
 * PDL. Run on a machine whose store, page table, pager, devices,
 * a_memory, nil and true lm_boot has made ready, through the funnel with
 * the pager and allocator live. Sets the A-memory window words B12-B14
 * write, the PDL facts (B14), t (B15) and fef, pc, ap, ipmark, sp and sb
 * (B14, B16). Returns true, or false with vm->state.stop filled as
 * lm_run fills it, naming no instruction (fef and pc 0); detaching is
 * the caller's.
 */

#ifndef LM_CORE_BOOT_ENTRY_H
#define LM_CORE_BOOT_ENTRY_H

#include <stdbool.h>

#include "lm/interp.h"

bool lm_boot_enter(lm_t *vm);

#endif
