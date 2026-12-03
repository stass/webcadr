/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The page hash search (lm/pht.h) and the fixture builder's frame set
 * (tools/lm/fixture_set.h, docs/fixtures.md section 3) on a synthetic
 * memory: 128 frames, all recorded, with a page hash table of 512 words
 * (two frames) at word 02000, frame 4.
 */

#include <stdint.h>
#include <string.h>

#include "../../tools/lm/fixture_set.h"
#include "lm/pht.h"
#include "lm_test.h"

#define FRAMES 128u
#define TABLE 02000u
#define LIMIT 512u
#define MASK 0776u

typedef struct world {
	lm_state_image_t image;
	lm_state_records_t records;
	uint32_t numbers[FRAMES];
	lm_q_t words[FRAMES * LM_STATE_FRAME_WORDS];
	lm_fixture_view_t view;
} world_t;

static world_t world;

static void
world_init(void)
{
	memset(&world, 0, sizeof world);
	for (uint32_t f = 0; f < FRAMES; f++)
		world.numbers[f] = f;
	world.records.frame_numbers = world.numbers;
	world.records.words = world.words;
	world.records.frames = FRAMES;
	world.image.configured_frames = FRAMES;
	world.image.a_memory[LM_A_MEM_V_PAGE_TABLE_AREA] = TABLE;
	world.image.a_memory[LM_A_MEM_PHT_INDEX_MASK] = MASK;
	world.image.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = LIMIT;
}

static bool
world_view(void)
{
	lm_fixture_message_t why;

	return lm_fixture_view(&world.view, &world.image, &world.records, &why);
}

/* A valid entry at table word index `index` naming page in frame. */
static void
put_entry(uint32_t index, uint32_t page, uint32_t frame, bool valid)
{
	lm_q_t *e = &world.words[TABLE + index];

	e[LM_PHT_VIRTUAL_PAGE_WORD] |= page << LM_PHT_VIRTUAL_PAGE_POS;
	if (valid)
		e[LM_PHT_VALID_WORD] |= UINT32_C(1) << LM_PHT_VALID_POS;
	e[LM_PHT_FRAME_WORD] |= frame << LM_PHT_FRAME_POS;
}

/* The first page from `from` whose lookup starts at `index`. */
static uint32_t
page_hashing_to(uint32_t index, uint32_t from)
{
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};
	uint32_t page = from;

	while (lm_pht_hash(&t, page) != index)
		page++;
	return page;
}

static bool
frame_set(const lm_fixture_window_t *w, lm_fixture_set_t *out,
    lm_fixture_message_t *why)
{
	return lm_fixture_frame_set((const lm_fixture_view_t *const[2]){
	    &world.view, &world.view}, w, out, why);
}

static bool
set_is(const lm_fixture_set_t *s, const uint32_t *frames, uint32_t n)
{
	return s->count == n &&
	    memcmp(s->frames, frames, n * sizeof *frames) == 0;
}

LM_TEST(pht_hash_follows_the_profile_rule)
{
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};
	lm_pht_t short_table = {01776, 01400, NULL, NULL};

	/* Address bits 14-23 XOR bits 4-24 with bits 0-3 of that cleared. */
	LM_CHECK(lm_pht_hash(&t, 037) == 0760);         /* 037 << 4 */
	LM_CHECK(lm_pht_hash(&t, 0100) == 0);           /* (1 ^ 02000) & 0776 */
	LM_CHECK(lm_pht_hash(&t, 03777) == 0756);       /* (037 ^ 077760) & 0776 */
	/* Not below the limit: less the limit. */
	LM_CHECK(lm_pht_hash(&short_table, 077) == 01760 - 01400);
	LM_CHECK(lm_pht_next(&t, 0774) == 0776);
	LM_CHECK(lm_pht_next(&t, 0776) == 0);
	LM_CHECK(lm_pht_next(&t, 4) == 6);
}

LM_TEST(pht_search_steps_past_other_and_invalid_entries_and_wraps)
{
	uint32_t page, other, entry = 0, probes = 0;

	world_init();
	LM_CHECK(world_view());
	page = page_hashing_to(LIMIT - 2, 0);
	other = page_hashing_to(LIMIT - 2, page + 1);
	put_entry(LIMIT - 2, other, 20, true);
	put_entry(0, page, 21, false);
	put_entry(2, page, 22, true);
	LM_CHECK(lm_pht_search(&world.view.pht, page, &entry, &probes) && entry == 2 &&
	    probes == 3);
	LM_CHECK(lm_pht_search(&world.view.pht, other, &entry, &probes) &&
	    entry == LIMIT - 2);
	LM_CHECK(!lm_pht_search(&world.view.pht, page + 1000, &entry, &probes));
}

/*
 * T is frame 7; the stack runs over pages 0400 and 0401 in frames 10 and
 * 11. Page `touched` (frame 7) collides with another page at the table's
 * last entry and wraps to its first, so its probe reads both table
 * frames; an entry for frame 30, outside T and S, adds nothing.
 */
LM_TEST(frame_set_is_touched_stack_probe_paths_and_communication_area)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 4, 5, 7, 10, 11};
	lm_fixture_window_t w = {touched, 1, 0400 << LM_PAGE_BITS,
	    (0401 << LM_PAGE_BITS) + 5};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};
	uint32_t page = page_hashing_to(LIMIT - 2, 0);

	world_init();
	put_entry(LIMIT - 2, page_hashing_to(LIMIT - 2, page + 1), 30, true);
	put_entry(0, page, 7, true);
	put_entry(lm_pht_hash(&t, 0400), 0400, 10, true);
	put_entry(lm_pht_hash(&t, 0401), 0401, 11, true);
	LM_CHECK(lm_pht_hash(&t, 0400) < 256 && lm_pht_hash(&t, 0401) < 256);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, want, 6));
}

LM_TEST(frame_set_refuses_a_probe_that_misses_the_scanned_entry)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};

	world_init();
	/* An earlier valid entry for the same page hides the one in T. */
	put_entry(lm_pht_hash(&t, 0300), 0300, 30, true);
	put_entry(lm_pht_hash(&t, 0300) + 2, 0300, 7, true);
	LM_CHECK(world_view());
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "probe for page 300 does not reach") != NULL);
}

LM_TEST(frame_set_refuses_more_entries_than_frames_touched)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};

	world_init();
	put_entry(lm_pht_hash(&t, 0300), 0300, 7, true);
	put_entry(lm_pht_hash(&t, 0301), 0301, 7, true);
	LM_CHECK(world_view());
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "more entries") != NULL);
}

LM_TEST(frame_set_refuses_a_stack_page_without_a_frame)
{
	lm_fixture_window_t w = {NULL, 0, 0400 << LM_PAGE_BITS,
	    0401 << LM_PAGE_BITS};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};

	world_init();
	put_entry(lm_pht_hash(&t, 0400), 0400, 10, true);
	LM_CHECK(world_view());
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "stack page 401 has no frame") != NULL);
}

LM_TEST(frame_set_refuses_more_than_64_frames)
{
	uint32_t touched[64];
	lm_fixture_window_t w = {touched, 63, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	for (uint32_t i = 0; i < 64; i++)
		touched[i] = 32 + i;
	world_init();
	LM_CHECK(world_view());
	/* 63 touched frames and the communication area fit... */
	LM_CHECK(frame_set(&w, &set, &why) && set.count == 64);
	/* ...one more does not. */
	w.touched_count = 64;
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "65 frames") != NULL);
}

LM_TEST(fixture_view_refuses_a_table_outside_memory)
{
	lm_fixture_message_t why;

	world_init();
	world.image.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = 3;
	LM_CHECK(!lm_fixture_view(&world.view, &world.image, &world.records,
	    &why));
	world.image.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = LIMIT;
	world.image.a_memory[LM_A_MEM_PHT_INDEX_MASK] = MASK | 1u;
	LM_CHECK(!lm_fixture_view(&world.view, &world.image, &world.records,
	    &why));
	LM_CHECK(strstr(why.text, "whole entries") != NULL);
	world.image.a_memory[LM_A_MEM_PHT_INDEX_MASK] = MASK;
	world.image.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = FRAMES *
	    LM_PAGE_SIZE;
	LM_CHECK(!lm_fixture_view(&world.view, &world.image, &world.records,
	    &why));
	LM_CHECK(strstr(why.text, "runs past memory") != NULL);
}
