/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The guest's page hash table as a lookup reads it (design.md 4.3,
 * layout.json page_hash_table): entries of LM_PHT_ENTRY_WORDS words, the
 * first at word index 0, in a table of `limit` words. A lookup of a page
 * starts at the page's hash and moves LM_PHT_PROBE_STRIDE words at a time,
 * wrapping at the limit, until it reaches a valid entry naming the page
 * or an invalid entry (the page is absent).
 * The hash and the field layout are derived (address_layout.h); the
 * fixture builder checks them against every pair of exports it cuts
 * (docs/fixtures.md section 3).
 * The table is reached through a callback, so the same search serves the
 * store and a tool reading an image. Everything here is pure and builds
 * freestanding.
 */

#ifndef LM_PHT_H
#define LM_PHT_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/word.h"

#define LM_PHT_FIELD(word, pos, size) \
	(((uint32_t)(word) >> (pos)) & ((UINT32_C(1) << (size)) - 1u))

_Static_assert(LM_PHT_VIRTUAL_PAGE_SIZE < 32 && LM_PHT_FRAME_SIZE < 32 &&
    LM_PHT_HASH_HIGH_SIZE < 32 && LM_PHT_HASH_LOW_SIZE < 32,
    "page hash table fields are narrower than a word");

/*
 * A table: `limit` words (A-PHT-INDEX-LIMIT), index mask `mask`
 * (A-PHT-INDEX-MASK), and `word`, which returns the table's word `index`
 * for any index below limit.
 */
typedef struct lm_pht {
	uint32_t mask;
	uint32_t limit;
	lm_q_t (*word)(void *ctx, uint32_t index);
	void *ctx;
} lm_pht_t;

/* The page an entry names, from its word LM_PHT_VIRTUAL_PAGE_WORD. */
static inline uint32_t
lm_pht_entry_page(lm_q_t word)
{
	return LM_PHT_FIELD(word, LM_PHT_VIRTUAL_PAGE_POS,
	    LM_PHT_VIRTUAL_PAGE_SIZE);
}

/* Whether an entry is in use, from its word LM_PHT_VALID_WORD. */
static inline bool
lm_pht_entry_valid(lm_q_t word)
{
	return LM_PHT_FIELD(word, LM_PHT_VALID_POS, 1) != 0;
}

/* The frame an entry names, from its word LM_PHT_FRAME_WORD. */
static inline uint32_t
lm_pht_entry_frame(lm_q_t word)
{
	return LM_PHT_FIELD(word, LM_PHT_FRAME_POS, LM_PHT_FRAME_SIZE);
}

/*
 * The word index where a lookup of `page` (an xlate index) starts. It is
 * below t->limit only when the registers are consistent: a mask above
 * twice the limit gives an index past the table.
 */
uint32_t lm_pht_hash(const lm_pht_t *t, uint32_t page);

/* The index a probe reads after `index` (below t->limit). */
uint32_t lm_pht_next(const lm_pht_t *t, uint32_t index);

/*
 * A virtual page field of all ones marks a dummy entry: valid, holding a
 * free frame, naming no page (layout.json page_hash_table end). A lookup
 * steps over it as it does over another page's entry; the dummy page lies
 * past the paged limit, so no caller looks it up, and the search does not
 * match it even then.
 */
#define LM_PHT_DUMMY_PAGE ((UINT32_C(1) << LM_PHT_VIRTUAL_PAGE_SIZE) - 1u)

/* Where a lookup ended. */
typedef enum lm_pht_end {
	LM_PHT_FOUND,		/* at the valid entry naming the page */
	LM_PHT_ABSENT,		/* at the first invalid entry: the page is absent */
	LM_PHT_NO_HOLE,		/* a pass over the table read neither */
	LM_PHT_PAST_LIMIT,	/* an entry it would read runs past the limit */
} lm_pht_end_t;

/*
 * Looks up `page` as the guest does (layout.json page_hash_table end):
 * reads entries from lm_pht_hash() on, stepped by lm_pht_next(), and ends
 * at the first valid entry naming the page (LM_PHT_FOUND) or at the first
 * entry whose valid bit is clear (LM_PHT_ABSENT, the hole an insert would
 * take); dummy entries name no page and are stepped over. On those two
 * results *entry is the word index of the entry it ended at and *probes
 * the entries it read, the hash's first and *entry included.
 * The guest has no pass limit, so on a table with no hole it never ends;
 * this lookup stops after t->limit / LM_PHT_PROBE_STRIDE probes with
 * LM_PHT_NO_HOLE. LM_PHT_PAST_LIMIT means the hash or a probe landed where
 * an entry would run past the limit (inconsistent registers). Callers
 * treat both as a broken table and stop with FAULT.
 */
lm_pht_end_t lm_pht_search(const lm_pht_t *t, uint32_t page, uint32_t *entry,
    uint32_t *probes);

#endif
