/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The page hash and search of lm/pht.h. */

#include "lm/pht.h"

_Static_assert(LM_PHT_VIRTUAL_PAGE_WORD < LM_PHT_ENTRY_WORDS &&
    LM_PHT_VALID_WORD < LM_PHT_ENTRY_WORDS &&
    LM_PHT_FRAME_WORD < LM_PHT_ENTRY_WORDS,
    "the fields a lookup reads lie in one entry");
_Static_assert(LM_PHT_HASH_HIGH_POS + LM_PHT_HASH_HIGH_SIZE <= 32 &&
    LM_PHT_HASH_LOW_POS + LM_PHT_HASH_LOW_SIZE <= 32,
    "the hash's fields lie in an address word");

uint32_t
lm_pht_hash(const lm_pht_t *t, uint32_t page)
{
	uint32_t address = page << LM_PAGE_BITS;
	uint32_t high = LM_PHT_FIELD(address, LM_PHT_HASH_HIGH_POS,
	    LM_PHT_HASH_HIGH_SIZE);
	uint32_t low = LM_PHT_FIELD(address, LM_PHT_HASH_LOW_POS,
	    LM_PHT_HASH_LOW_SIZE) & ~LM_PHT_HASH_CLEAR;
	uint32_t index = (high ^ low) & t->mask;

	return index < t->limit ? index : index - t->limit;
}

uint32_t
lm_pht_next(const lm_pht_t *t, uint32_t index)
{
	/* index < limit, so the sum cannot wrap 32 bits unless limit is near
	 * 2^32, which no table inside a store can be. */
	uint32_t next = index + LM_PHT_PROBE_STRIDE;

	return next < t->limit ? next : next - t->limit;
}

lm_pht_end_t
lm_pht_search(const lm_pht_t *t, uint32_t page, uint32_t *entry,
    uint32_t *probes)
{
	uint32_t index = lm_pht_hash(t, page);
	uint32_t most = t->limit / LM_PHT_PROBE_STRIDE;

	/*
	 * The guest has no pass limit. With an even limit and hash, `most`
	 * probes read every entry once; otherwise they still end.
	 */
	for (uint32_t n = 0; n < most; n++) {
		uint32_t named;

		if (index >= t->limit || t->limit - index < LM_PHT_ENTRY_WORDS)
			return LM_PHT_PAST_LIMIT;
		*entry = index;
		*probes = n + 1;
		if (!lm_pht_entry_valid(t->word(t->ctx,
		    index + LM_PHT_VALID_WORD)))
			return LM_PHT_ABSENT;
		named = lm_pht_entry_page(t->word(t->ctx,
		    index + LM_PHT_VIRTUAL_PAGE_WORD));
		if (named == page && named != LM_PHT_DUMMY_PAGE)
			return LM_PHT_FOUND;
		index = lm_pht_next(t, index);
	}
	return LM_PHT_NO_HOLE;
}
