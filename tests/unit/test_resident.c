/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The resident-page fill and the peek (lm/mem.h, "Resident pages" and
 * lm_mem_peek; design.md 8.2, docs/lockstep.md 2.1), on a synthetic page
 * hash table in the last frame (test_pht.h).
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/mem.h"
#include "lm/pht.h"
#include "lm_test.h"
#include "test_pht.h"

#define FRAMES 4u
#define TABLE (FRAMES - 1u)
#define FIX(n) lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, (n))
/* A page above the wired size. */
#define PAGE 40u

static lm_vaddr_t
va_of(uint32_t page, uint32_t offset)
{
	return (page << LM_PAGE_BITS) | offset;
}

static lm_paddr_t
pa_of(uint32_t frame, uint32_t offset)
{
	return (frame << LM_PAGE_BITS) | offset;
}

static void
setup(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(TABLE));
}

/* The table's lookup, as the funnel builds it. */
static uint32_t
hash_of(uint32_t page)
{
	const lm_pht_t t = {
		.mask = TEST_PHT_MASK, .limit = TEST_PHT_WORDS,
		.word = test_pht_word,
	};

	return lm_pht_hash(&t, page);
}

/* The next page above `page` whose lookup starts where `page`'s does. */
static uint32_t
colliding(uint32_t page)
{
	uint32_t p = page + 1u;

	while (hash_of(p) != hash_of(page))
		p++;
	return p;
}

LM_TEST(resident_page_is_filled_from_its_table_entry)
{
	lm_q_t q = 0;

	setup();
	LM_CHECK(lm_mem_write_phys(pa_of(1, 5), FIX(15)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(PAGE, 5), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(test_pht_map(PAGE, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(lm_mem_read(va_of(PAGE, 5), &q) == LM_MEM_OK && q == FIX(15));
	LM_CHECK(lm_mem_write(va_of(PAGE, 6), FIX(16)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(pa_of(1, 6), &q) == LM_MEM_OK && q == FIX(16));
}

LM_TEST(resident_page_access_follows_its_map_status)
{
	lm_q_t q = 0;

	setup();
	LM_CHECK(test_pht_insert(PAGE, LM_PHT_SWAP_NORMAL, 1,
	    LM_PHT_MAP_READ_ONLY, 0) != UINT32_MAX);
	LM_CHECK(test_pht_insert(PAGE + 1u, LM_PHT_SWAP_WIRED, 1,
	    LM_PHT_MAP_READ_WRITE_FIRST, 0) != UINT32_MAX);
	LM_CHECK(test_pht_insert(PAGE + 2u, LM_PHT_SWAP_NORMAL, 2,
	    LM_PHT_MAP_PDL_BUFFER, 0) != UINT32_MAX);
	LM_CHECK(lm_mem_read(va_of(PAGE, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(PAGE, 0), 0) == LM_MEM_WRITE_FAULT);
	/* Read/write-first: the first write's update is the pager's. */
	LM_CHECK(lm_mem_read(va_of(PAGE + 1u, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(PAGE + 1u, 0), 0) == LM_MEM_WRITE_FAULT);
	LM_CHECK(lm_mem_write(va_of(PAGE + 2u, 0), FIX(1)) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == TEST_PHT_WORDS + 6u + 1u);
}

LM_TEST(resident_page_with_a_status_the_pager_updates_stays_a_fault)
{
	lm_q_t q = 0;

	setup();
	/* Swap status 0 is neither normal nor wired. */
	LM_CHECK(test_pht_insert(PAGE, 0, 1, LM_PHT_MAP_READ_WRITE, 0) !=
	    UINT32_MAX);
	LM_CHECK(lm_mem_read(va_of(PAGE, 3), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_report()->detail == PAGE);
	/* An entry naming a frame outside the store stops on that frame. */
	LM_CHECK(test_pht_map(PAGE + 2u, FRAMES, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(lm_mem_read(va_of(PAGE + 2u, 3), &q) == LM_MEM_BAD_PADDR);
	LM_CHECK(lm_mem_report()->detail == pa_of(FRAMES, 0));
}

LM_TEST(resident_page_lookup_steps_over_other_pages_and_ends_at_a_hole)
{
	uint32_t second = colliding(PAGE), third = colliding(second);
	uint32_t at;
	lm_q_t q = 0;

	setup();
	LM_CHECK(lm_mem_write_phys(pa_of(2, 0), FIX(2)) == LM_MEM_OK);
	LM_CHECK(test_pht_map(PAGE, 1, LM_XLATE_READ_WRITE, 0));
	at = test_pht_insert(second, LM_PHT_SWAP_NORMAL, 2,
	    LM_PHT_MAP_READ_WRITE, 0);
	LM_CHECK(at == hash_of(PAGE) + LM_PHT_ENTRY_WORDS ||
	    (at == 0 && hash_of(PAGE) == TEST_PHT_MASK));
	LM_CHECK(lm_mem_read(va_of(second, 0), &q) == LM_MEM_OK && q == FIX(2));
	/* The third page of the chain is absent: the lookup ends at the hole
	 * after the second. */
	LM_CHECK(lm_mem_read(va_of(third, 0), &q) == LM_MEM_PAGE_FAULT);
	/* Clearing the first entry splits the chain. The second page keeps
	 * its translation until its own entry is written; then its lookup
	 * ends at the new hole. */
	LM_CHECK(lm_mem_write_phys(test_pht_first + hash_of(PAGE) +
	    LM_PHT_VALID_WORD, 0) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(second, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(test_pht_first + at + LM_PHT_FRAME_WORD, 0) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(second, 0), &q) == LM_MEM_PAGE_FAULT);
}

/* A peek does not fill: a page it read is looked up again afterwards. */
LM_TEST(peek_leaves_the_translation_unfilled)
{
	uint32_t second = colliding(PAGE);
	lm_q_t q = 0;

	setup();
	LM_CHECK(test_pht_map(PAGE, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(second, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(lm_mem_peek(va_of(second, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(test_pht_first + hash_of(PAGE) +
	    LM_PHT_VALID_WORD, 0) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(second, 0), &q) == LM_MEM_PAGE_FAULT);
}

LM_TEST(resident_page_lookup_in_a_table_with_no_hole_is_a_broken_table)
{
	uint32_t page = PAGE;
	lm_q_t q = 0;

	setup();
	for (uint32_t i = 0; i < TEST_PHT_WORDS / LM_PHT_ENTRY_WORDS; i++)
		LM_CHECK(test_pht_map(page++, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(lm_mem_read(va_of(PAGE, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(page, 0), &q) == LM_MEM_BAD_TABLE);
	LM_CHECK(lm_mem_report()->detail == page);
	LM_CHECK(lm_mem_peek(va_of(page, 0), &q) == LM_MEM_BAD_TABLE);
}

LM_TEST(resident_page_in_an_absent_frame_stops_naming_the_frame)
{
	static const lm_q_t words[LM_PAGE_SIZE];
	lm_q_t q = 0;

	LM_CHECK(lm_mem_init_partial(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_load_frame(1, words) == LM_MEM_OK);
	LM_CHECK(lm_mem_load_frame(TABLE, words) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(TABLE));
	LM_CHECK(test_pht_map(PAGE, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(PAGE + 1u, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(lm_mem_read(va_of(PAGE, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(PAGE + 1u, 0), &q) == LM_MEM_ABSENT);
	LM_CHECK(lm_mem_report()->detail == 2);
	LM_CHECK(lm_mem_peek(va_of(PAGE + 1u, 0), &q) == LM_MEM_ABSENT);
}

LM_TEST(page_table_mask_must_select_whole_entries)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_page_table(pa_of(TABLE, 0), 8, 1, 0) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_report()->detail == 1);
}

static bool
device(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	(void)op;
	(void)vaddr;
	(*(int *)ctx)++;
	*word = FIX(7);
	return true;
}

LM_TEST(peek_reads_wired_and_resident_words_and_changes_nothing)
{
	lm_q_t q = 0, table[TEST_PHT_WORDS];
	lm_mem_report_t before;
	int calls = 0;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(pa_of(TABLE, 0), 0) == LM_MEM_OK);
	test_pht_first = pa_of(TABLE, 0);
	LM_CHECK(lm_mem_set_page_table(test_pht_first, TEST_PHT_WORDS /
	    LM_PHT_ENTRY_WORDS, TEST_PHT_MASK, 1) == LM_MEM_OK);
	LM_CHECK(test_pht_map(PAGE, 1, LM_XLATE_READ_ONLY, 0));
	LM_CHECK(lm_xlate_set(PAGE + 1u, lm_xlate_entry(0, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(0, device, &calls, LM_DEVICE_READS_MAY_ACT) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(pa_of(0, 9), FIX(9)) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(pa_of(1, 4), FIX(14)) == LM_MEM_OK);
	for (uint32_t i = 0; i < TEST_PHT_WORDS; i++)
		LM_CHECK(lm_mem_read_phys(pa_of(TABLE, i), &table[i]) ==
		    LM_MEM_OK);
	/* A stop, so that the report holds something to keep. */
	LM_CHECK(lm_mem_read(LM_PAGED_LIMIT, &q) == LM_MEM_GAP);
	before = *lm_mem_report();
	uint64_t stores = lm_mem_store_count();

	LM_CHECK(lm_mem_peek(va_of(0, 9), &q) == LM_MEM_OK && q == FIX(9));
	LM_CHECK(lm_mem_peek(va_of(PAGE, 4), &q) == LM_MEM_OK && q == FIX(14));
	q = 123;
	LM_CHECK(lm_mem_peek(va_of(PAGE + 2u, 0), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_peek(va_of(PAGE + 1u, 0), &q) == LM_MEM_UNSUPPORTED);
	LM_CHECK(lm_mem_peek(LM_WINDOW_BASE, &q) == LM_MEM_UNSUPPORTED);
	LM_CHECK(lm_mem_peek(LM_PAGED_LIMIT, &q) == LM_MEM_GAP);
	LM_CHECK(lm_mem_peek(LM_VADDR_LIMIT, &q) == LM_MEM_BAD_VADDR);
	LM_CHECK(q == 123 && calls == 0);
	const lm_mem_report_t *after = lm_mem_report();
	LM_CHECK(after->status == before.status &&
	    after->address == before.address && after->detail == before.detail);
	LM_CHECK(lm_mem_store_count() == stores);
	for (uint32_t i = 0; i < TEST_PHT_WORDS; i++)
		LM_CHECK(lm_mem_read_phys(pa_of(TABLE, i), &q) == LM_MEM_OK &&
		    q == table[i]);
	/* An ordinary read of the missing page sets the report. */
	LM_CHECK(lm_mem_read(va_of(PAGE + 2u, 0), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_report()->status == LM_MEM_PAGE_FAULT);
	/* A word changed in the frame changes what the peek returns. */
	LM_CHECK(lm_mem_write_phys(pa_of(1, 4), FIX(41)) == LM_MEM_OK);
	LM_CHECK(lm_mem_peek(va_of(PAGE, 4), &q) == LM_MEM_OK && q == FIX(41));
}

/*
 * The map reload halts (ILLOP) on an entry whose map status is 0, 1 or 7
 * (layout.json map_loads reload verify halting_map_statuses), whatever
 * the swap status that reached it; status 6 is neither loaded by the
 * fill nor a halt, and stays the pager's fault.
 */
LM_TEST(resident_page_with_a_halting_map_status_halts)
{
	static const uint32_t halting[] = {0u, 1u, 7u};
	lm_q_t q = 0;

	for (size_t i = 0; i < sizeof halting / sizeof halting[0]; i++) {
		uint32_t swap = i % 2u == 0 ? LM_PHT_SWAP_NORMAL :
		    LM_PHT_SWAP_WIRED;

		setup();
		LM_CHECK(test_pht_insert(PAGE, swap, 1, halting[i], 0) !=
		    UINT32_MAX);
		LM_CHECK(lm_mem_read(va_of(PAGE, 3), &q) == LM_MEM_HALT);
		LM_CHECK(lm_mem_report()->status == LM_MEM_HALT);
		LM_CHECK(lm_mem_report()->detail == PAGE);
		LM_CHECK(lm_mem_peek(va_of(PAGE, 3), &q) == LM_MEM_HALT);
	}
	setup();
	LM_CHECK(test_pht_insert(PAGE, LM_PHT_SWAP_NORMAL, 1, 6u, 0) !=
	    UINT32_MAX);
	LM_CHECK(lm_mem_read(va_of(PAGE, 3), &q) == LM_MEM_PAGE_FAULT);
}
