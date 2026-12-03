/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The region lookup (include/lm/region.h). */

#include "lm/region.h"

#include "lm/address_layout.h"

lm_mem_status_t
lm_region_number(lm_t *vm, lm_vaddr_t va, uint32_t *region)
{
	uint32_t quantum = va / LM_ADDRESS_SPACE_QUANTUM_SIZE;
	uint32_t found;
	lm_q_t word;
	lm_mem_status_t status;

	(void)vm;	/* the tables are guest memory, read through the funnel */
	if (va >= LM_PAGED_LIMIT)
		return lm_mem_stop_pager(LM_MEM_BAD_ARGUMENT, va,
		    va >> LM_PAGE_BITS, "region of an address outside the paged space");
	status = lm_mem_read(LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + quantum / 4u,
	    &word);
	if (status != LM_MEM_OK)
		return status;
	found = (word >> (8u * (quantum % 4u))) & 0xffu;
	if (found == 0 && va >= LM_DYNAMIC_ORIGIN) {
		found = LM_REGION_NONE;
	} else if (found == 0) {
		/* LM_FIXED_AREAS ascends by origin from origin 0, so the last
		 * origin at or below va wins. */
#define FIXED(number, origin, words) \
		if (va >= (origin))   \
			found = (number);
		LM_FIXED_AREAS(FIXED)
#undef FIXED
	}
	*region = found;
	return LM_MEM_OK;
}

lm_mem_status_t
lm_region_bits(lm_t *vm, uint32_t region, lm_q_t *bits)
{
	(void)vm;
	if (region >= LM_REGIONS)
		return lm_mem_stop_pager(LM_MEM_BAD_ARGUMENT, 0, region,
		    "region number past the region tables");
	return lm_mem_read(LM_AREA_ORIGIN_REGION_BITS + region, bits);
}
