/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A page hash table for unit tests that map pages at will: one frame of
 * table, no wired pages, so a page the test has not mapped is a miss the
 * funnel cannot fill (LM_MEM_PAGE_FAULT), and a page it has mapped is
 * filled from its entry on first reference (lm/mem.h, "Resident pages").
 */

#ifndef LM_TEST_PHT_H
#define LM_TEST_PHT_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/mem.h"
#include "lm/pht.h"

#define TEST_PHT_WORDS LM_PAGE_SIZE
#define TEST_PHT_MASK (TEST_PHT_WORDS - LM_PHT_ENTRY_WORDS)

static lm_paddr_t test_pht_first;

static inline lm_q_t
test_pht_word(void *ctx, uint32_t index)
{
	lm_q_t q = 0;

	(void)ctx;
	(void)lm_mem_read_phys(test_pht_first + index, &q);
	return q;
}

/* Declares an empty table in frame `frame` and no wired pages. */
static inline bool
test_pht_declare(uint32_t frame)
{
	test_pht_first = frame << LM_PAGE_BITS;
	for (uint32_t i = 0; i < TEST_PHT_WORDS; i++) {
		if (lm_mem_write_phys(test_pht_first + i, 0) != LM_MEM_OK)
			return false;
	}
	return lm_mem_set_page_table(test_pht_first,
	    TEST_PHT_WORDS / LM_PHT_ENTRY_WORDS, TEST_PHT_MASK, 0) == LM_MEM_OK;
}

/* An entry's two words, as the funnel's fill reads them. */
static inline void
test_pht_entry(uint32_t page, uint32_t swap, uint32_t frame,
    uint32_t map_status, uint32_t flags, lm_q_t w[LM_PHT_ENTRY_WORDS])
{
	w[0] = w[1] = 0;
	w[LM_PHT_VALID_WORD] |= UINT32_C(1) << LM_PHT_VALID_POS;
	w[LM_PHT_VIRTUAL_PAGE_WORD] |= page << LM_PHT_VIRTUAL_PAGE_POS;
	w[LM_PHT_SWAP_STATUS_WORD] |= swap << LM_PHT_SWAP_STATUS_POS;
	w[LM_PHT_FRAME_WORD] |= frame << LM_PHT_FRAME_POS;
	w[LM_PHT_MAP_STATUS_WORD] |= map_status << LM_PHT_MAP_STATUS_POS;
	if ((flags & LM_XLATE_OLDSPACE) == 0)
		w[LM_PHT_META_BITS_WORD] |= UINT32_C(1) << LM_MAP_OLDSPACE_META_BIT;
	if ((flags & LM_XLATE_EXTRA_PDL) == 0)
		w[LM_PHT_META_BITS_WORD] |= UINT32_C(1) << LM_MAP_EXTRA_PDL_META_BIT;
}

/*
 * Enters `page` in frame `frame` into the declared table at the hole its
 * lookup ends at, swap status normal, read/write or read-only, with the
 * meta bits `flags` (LM_XLATE_OLDSPACE, LM_XLATE_EXTRA_PDL) asks for.
 * Returns the word index of the entry, or UINT32_MAX when the page is
 * already in the table or the table is full.
 */
static inline uint32_t
test_pht_insert(uint32_t page, uint32_t swap, uint32_t frame,
    uint32_t map_status, uint32_t flags)
{
	const lm_pht_t t = {
		.mask = TEST_PHT_MASK, .limit = TEST_PHT_WORDS,
		.word = test_pht_word,
	};
	uint32_t index, probes;
	lm_q_t w[LM_PHT_ENTRY_WORDS];

	if (lm_pht_search(&t, page, &index, &probes) != LM_PHT_ABSENT)
		return UINT32_MAX;
	test_pht_entry(page, swap, frame, map_status, flags, w);
	for (uint32_t i = 0; i < LM_PHT_ENTRY_WORDS; i++) {
		if (lm_mem_write_phys(test_pht_first + index + i, w[i]) !=
		    LM_MEM_OK)
			return UINT32_MAX;
	}
	return index;
}

/* Maps `page` to `frame` with `access` and `flags`, through the table. */
static inline bool
test_pht_map(uint32_t page, uint32_t frame, lm_xlate_access_t access,
    uint32_t flags)
{
	return test_pht_insert(page, LM_PHT_SWAP_NORMAL, frame,
	    access == LM_XLATE_READ_WRITE ? LM_PHT_MAP_READ_WRITE :
	    LM_PHT_MAP_READ_ONLY, flags) != UINT32_MAX;
}

#endif
