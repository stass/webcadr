/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The region holding a virtual address, as the microcode's XRGN finds it
 * (docs/allocator-contract.md sections 2 and 8, step 2): the
 * ADDRESS-SPACE-MAP byte of the address's quantum when it is not 0; for a
 * byte of 0 below the dynamic origin (layout.json area_layout
 * `dynamic_origin`, LM_DYNAMIC_ORIGIN) the fixed area with the largest origin at or below
 * the address, whose region number is its area number; for a byte of 0
 * at or above it, none (free space).
 *
 * The tables are read raw through the funnel (lm/mem.h), so a read can
 * fault like any table word's; a stop is returned with the funnel's
 * report.
 */

#ifndef LM_REGION_H
#define LM_REGION_H

#include <stdint.h>

#include "lm/interp.h"
#include "lm/mem.h"

/* lm_region_number()'s *region for an address in no region. */
#define LM_REGION_NONE UINT32_MAX

/* The region numbers the address-space map's bytes can hold. */
#define LM_REGIONS 256u

/*
 * The region of paged address va in *region, or LM_REGION_NONE.
 * LM_MEM_BAD_ARGUMENT for an address outside the paged space; another
 * stop when the map word's read stops.
 */
lm_mem_status_t lm_region_number(lm_t *vm, lm_vaddr_t va, uint32_t *region);

/* The REGION-BITS word of `region` (below LM_REGIONS), read raw. */
lm_mem_status_t lm_region_bits(lm_t *vm, uint32_t region, lm_q_t *bits);

/*
 * %AREA-NUMBER (docs/allocator-contract.md section 1, REGION-TO-AREA):
 * the area holding paged address va in *area, or LM_REGION_NONE when no
 * region holds it. REGION-LIST-THREAD is followed from va's region to the
 * end marker, whose bits 0-23 are the area. A thread naming a region past
 * the tables, or not ending within LM_REGIONS links, is LM_MEM_BAD_TABLE.
 */
lm_mem_status_t lm_area_number(lm_t *vm, lm_vaddr_t va, uint32_t *area);

#endif
