/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The page hash search (lm/pht.h) and the fixture builder's frame set
 * (tools/lm/fixture_set.h, docs/fixtures.md section 3) on a synthetic
 * memory: 128 frames, all recorded, with a page hash table of 512 words
 * (two frames) at word 02000, frame 4. The engine's pass runs the core over
 * committed fixtures' entry images, read from the repository root.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../tools/lm/fixture_set.h"
#include "lm/decode.h"
#include "lm/disk_layout.h"
#include "lm/fef_layout.h"
#include "lm/pht.h"
#include "lm/state_image.h"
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

static world_t world, exit_world;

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

/* A view of a copy of the world, for an exit image whose table differs. */
static bool
exit_world_view(void)
{
	lm_fixture_message_t why;

	exit_world = world;
	exit_world.records.frame_numbers = exit_world.numbers;
	exit_world.records.words = exit_world.words;
	return lm_fixture_view(&exit_world.view, &exit_world.image,
	    &exit_world.records, &why);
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

/*
 * Instruction N is halfword `pc` of a function whose pointer is the first
 * word of `page`. The tag is left zero, so the builder opens no FEF there
 * (put_fef sets it). Call before the views are made, which copy nothing.
 */
static void
run_at(uint32_t page, uint32_t pc)
{
	world.image.mach.fef = page << LM_PAGE_BITS;
	world.image.mach.pc = pc;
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

LM_TEST(pht_search_steps_past_other_pages_and_wraps)
{
	uint32_t page, other, entry = 0, probes = 0;

	world_init();
	LM_CHECK(world_view());
	page = page_hashing_to(LIMIT - 2, 0);
	other = page_hashing_to(LIMIT - 2, page + 1);
	put_entry(LIMIT - 2, other, 20, true);
	put_entry(0, page, 22, true);
	LM_CHECK(lm_pht_search(&world.view.pht, page, &entry, &probes) ==
	    LM_PHT_FOUND && entry == 0 && probes == 2);
	LM_CHECK(lm_pht_search(&world.view.pht, other, &entry, &probes) ==
	    LM_PHT_FOUND && entry == LIMIT - 2 && probes == 1);
}

LM_TEST(pht_search_ends_at_the_first_invalid_entry)
{
	uint32_t page, other, entry = 0, probes = 0;

	world_init();
	LM_CHECK(world_view());
	page = page_hashing_to(LIMIT - 2, 0);
	other = page_hashing_to(LIMIT - 2, page + 1);
	put_entry(LIMIT - 2, other, 20, true);
	/* A hole between the hash and a valid entry naming the page. */
	put_entry(0, page, 21, false);
	put_entry(2, page, 22, true);
	LM_CHECK(lm_pht_search(&world.view.pht, page, &entry, &probes) ==
	    LM_PHT_ABSENT && entry == 0 && probes == 2);
}

LM_TEST(pht_search_steps_over_dummy_entries)
{
	lm_pht_t *t = &world.view.pht;
	uint32_t page, at, entry = 0, probes = 0;

	world_init();
	LM_CHECK(world_view());
	page = page_hashing_to(0100, 0);
	at = lm_pht_hash(t, LM_PHT_DUMMY_PAGE);
	/* A dummy between the hash and the page's entry. */
	put_entry(0100, LM_PHT_DUMMY_PAGE, 30, true);
	put_entry(0102, page, 31, true);
	LM_CHECK(lm_pht_search(t, page, &entry, &probes) == LM_PHT_FOUND &&
	    entry == 0102 && probes == 2);
	/* A dummy names no page, not even the all-ones one. */
	world_init();
	LM_CHECK(world_view());
	put_entry(at, LM_PHT_DUMMY_PAGE, 32, true);
	LM_CHECK(lm_pht_search(t, LM_PHT_DUMMY_PAGE, &entry, &probes) ==
	    LM_PHT_ABSENT && entry == lm_pht_next(t, at) && probes == 2);
}

LM_TEST(pht_search_gives_up_on_a_table_with_no_hole)
{
	uint32_t page = page_hashing_to(0100, 0), entry, probes;

	world_init();
	LM_CHECK(world_view());
	for (uint32_t i = 0; i < LIMIT; i += LM_PHT_ENTRY_WORDS)
		put_entry(i, page + 1, 40, true);
	LM_CHECK(lm_pht_search(&world.view.pht, page, &entry, &probes) ==
	    LM_PHT_NO_HOLE);
}

LM_TEST(pht_search_refuses_an_entry_past_the_limit)
{
	lm_pht_t t;
	uint32_t entry, probes;

	world_init();
	LM_CHECK(world_view());
	t = world.view.pht;
	t.limit = LIMIT - 1;
	LM_CHECK(lm_pht_search(&t, page_hashing_to(LIMIT - 2, 0), &entry,
	    &probes) == LM_PHT_PAST_LIMIT);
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
	run_at(page, 0);
	put_entry(lm_pht_hash(&t, 0400), 0400, 10, true);
	put_entry(lm_pht_hash(&t, 0401), 0401, 11, true);
	LM_CHECK(lm_pht_hash(&t, 0400) < 256 && lm_pht_hash(&t, 0401) < 256);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, want, 6));
}

/*
 * Page `page` (frame 7) is in the exit table at its hash, the table's last
 * entry, and absent from the entry table, where another page holds that
 * entry and the next, the first, is the hole. The entry image's lookup of
 * the page reads both table frames, so both join F.
 */
LM_TEST(frame_set_includes_an_absent_page_probe_up_to_its_hole)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 4, 5, 7, 30};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	uint32_t page = page_hashing_to(LIMIT - 2, 0);
	uint32_t other = page_hashing_to(LIMIT - 2, page + 1);

	world_init();
	put_entry(LIMIT - 2, page, 7, true);
	LM_CHECK(exit_world_view());
	memset(&world.words[TABLE + LIMIT - 2], 0,
	    LM_PHT_ENTRY_WORDS * sizeof world.words[0]);
	put_entry(LIMIT - 2, other, 30, true);
	run_at(other, 0);
	LM_CHECK(world_view());
	LM_CHECK(lm_fixture_frame_set((const lm_fixture_view_t *const[2]){
	    &world.view, &exit_world.view}, &w, &set, &why));
	LM_CHECK(set_is(&set, want, 5));
}

/*
 * Page `page` (frame 7) is at its hash, the table's last entry, in the
 * exit table; the entry table holds another page there and `page` at the
 * first entry, in frame 31 outside T. The entry image's lookup of the
 * page reads both table frames to its entry, so both join F.
 */
LM_TEST(frame_set_includes_the_other_image_path_to_its_entry)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 4, 5, 7, 31};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	uint32_t page = page_hashing_to(LIMIT - 2, 0);

	world_init();
	put_entry(LIMIT - 2, page, 7, true);
	LM_CHECK(exit_world_view());
	memset(&world.words[TABLE + LIMIT - 2], 0,
	    LM_PHT_ENTRY_WORDS * sizeof world.words[0]);
	put_entry(LIMIT - 2, page_hashing_to(LIMIT - 2, page + 1), 30, true);
	put_entry(0, page, 31, true);
	run_at(page, 0);
	LM_CHECK(world_view());
	LM_CHECK(lm_fixture_frame_set((const lm_fixture_view_t *const[2]){
	    &world.view, &exit_world.view}, &w, &set, &why));
	LM_CHECK(set_is(&set, want, 5));
}

LM_TEST(frame_set_refuses_a_table_without_a_hole)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};

	world_init();
	put_entry(lm_pht_hash(&t, 0300), 0300, 7, true);
	run_at(0300, 0);
	LM_CHECK(exit_world_view());
	for (uint32_t i = 0; i < LIMIT; i += LM_PHT_ENTRY_WORDS)
		put_entry(i, 0301, 40, true);
	LM_CHECK(world_view());
	LM_CHECK(!lm_fixture_frame_set((const lm_fixture_view_t *const[2]){
	    &exit_world.view, &world.view}, &w, &set, &why));
	LM_CHECK(strstr(why.text, "exit image's probe for page 300 finds "
	    "neither its entry nor a hole") != NULL);
}

LM_TEST(frame_set_refuses_a_hole_before_the_scanned_entry)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};
	uint32_t code = page_hashing_to(0200, 0);

	world_init();
	LM_CHECK(lm_pht_hash(&t, 0300) + 2 < 0200);
	put_entry(lm_pht_hash(&t, 0300), 0300, 30, false);
	put_entry(lm_pht_hash(&t, 0300) + 2, 0300, 7, true);
	put_entry(0200, code, 9, true);
	run_at(code, 0);
	LM_CHECK(world_view());
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "probe for page 300 does not reach") != NULL);
}

LM_TEST(frame_set_refuses_a_probe_that_misses_the_scanned_entry)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};
	uint32_t code = page_hashing_to(0200, 0);

	world_init();
	LM_CHECK(lm_pht_hash(&t, 0300) + 2 < 0200);
	/* An earlier valid entry for the same page hides the one in T. */
	put_entry(lm_pht_hash(&t, 0300), 0300, 30, true);
	put_entry(lm_pht_hash(&t, 0300) + 2, 0300, 7, true);
	put_entry(0200, code, 9, true);
	run_at(code, 0);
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
	run_at(0300, 0);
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
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};

	/* Frame 4 holds the code page's probe path, so it is touched too. */
	touched[0] = 4;
	for (uint32_t i = 1; i < 64; i++)
		touched[i] = 32 + i;
	world_init();
	LM_CHECK(lm_pht_hash(&t, 0300) < 256);
	put_entry(lm_pht_hash(&t, 0300), 0300, 33, true);
	run_at(0300, 0);
	LM_CHECK(world_view());
	/* 63 touched frames and the communication area fit... */
	LM_CHECK(frame_set(&w, &set, &why) && set.count == 64);
	/* ...one more does not. */
	w.touched_count = 64;
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "65 frames") != NULL);
}

/* The first halfword the isa table makes two halfwords long. */
static uint16_t
long_instruction(void)
{
	uint16_t word = 0;

	while (lm_insn_length(word) != 2)
		word++;
	return word;
}

/*
 * The entry image's instruction at pc is on page `code` in frame 50,
 * which no later fetch touches. Its frame joins F, and with it the table
 * frame its lookup reads (frame 4, as for the touched page 7).
 */
LM_TEST(frame_set_includes_the_frame_of_the_instruction_at_pc)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 4, 7, 50};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	uint32_t code = page_hashing_to(2, 0);

	world_init();
	put_entry(4, page_hashing_to(4, 0), 7, true);
	put_entry(2, code, 50, true);
	run_at(code, 6);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, want, 4));
}

/*
 * pc is odd and its word is the last of page `code` (frame 50): a
 * one-halfword instruction there needs that frame alone, and a
 * two-halfword one also the frame of the next page (51), which holds its
 * second halfword.
 */
LM_TEST(frame_set_includes_both_frames_of_an_instruction_across_pages)
{
	static const uint32_t touched[] = {7};
	static const uint32_t one[] = {1, 4, 7, 50};
	static const uint32_t two[] = {1, 4, 7, 50, 51};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};
	uint32_t code = page_hashing_to(2, 0);
	lm_q_t *last = &world.words[(50u << LM_PAGE_BITS) + LM_PAGE_SIZE - 1];

	world_init();
	LM_CHECK(lm_pht_hash(&t, code + 1) > 4 &&
	    lm_pht_hash(&t, code + 1) < 256);
	put_entry(4, page_hashing_to(4, 0), 7, true);
	put_entry(2, code, 50, true);
	put_entry(lm_pht_hash(&t, code + 1), code + 1, 51, true);
	run_at(code, 2 * LM_PAGE_SIZE - 1);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, one, 4));
	*last = (lm_q_t)long_instruction() << LM_FEF_ODD_PC_POS;
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, two, 5));
}

LM_TEST(frame_set_refuses_an_instruction_page_without_a_frame)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	world_init();
	put_entry(4, page_hashing_to(4, 0), 7, true);
	run_at(0300, 0);
	LM_CHECK(world_view());
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "instruction page 300 has no frame") != NULL);
}

/*
 * A FEF of `length` words at the first word of page `code`, in frame 50,
 * with no ADL and code from pc 12; instruction N is its first. Its last
 * word, the odd half nonzero, is in frame 51, page code + 1, so length is
 * above one page and at most two.
 */
static void
put_fef(uint32_t code, uint32_t length)
{
	lm_q_t *fef = &world.words[50u << LM_PAGE_BITS];

	fef[0] = (LM_DTP_HEADER << LM_Q_DATA_TYPE_POS) |
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (12u << LM_FEF_START_PC_POS);
	fef[LM_FEF_LENGTH_WORD] = length << LM_FEF_LENGTH_POS;
	world.words[(51u << LM_PAGE_BITS) + length - 1 - LM_PAGE_SIZE] =
	    (lm_q_t)1 << LM_FEF_ODD_PC_POS;
	run_at(code, 12);
	world.image.mach.fef |= (lm_q_t)LM_DTP_FEF_POINTER << LM_Q_DATA_TYPE_POS;
}

/*
 * Opening the running FEF reads its last word, on page code + 1 in frame
 * 51, which the window does not touch. Its frame joins F with the table
 * frame of its lookup (frame 4).
 */
LM_TEST(frame_set_includes_the_frames_the_running_fef_open_reads)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 4, 7, 50, 51};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	lm_pht_t t = {MASK, LIMIT, NULL, NULL};
	uint32_t code = page_hashing_to(2, 0);

	world_init();
	LM_CHECK(lm_pht_hash(&t, code + 1) > 4 &&
	    lm_pht_hash(&t, code + 1) < 256);
	put_entry(4, page_hashing_to(4, 0), 7, true);
	put_entry(2, code, 50, true);
	put_entry(lm_pht_hash(&t, code + 1), code + 1, 51, true);
	put_fef(code, LM_PAGE_SIZE + 8);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, want, 5));
}

LM_TEST(frame_set_refuses_a_running_fef_word_without_a_frame)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;
	uint32_t code = page_hashing_to(2, 0);

	world_init();
	put_entry(4, page_hashing_to(4, 0), 7, true);
	put_entry(2, code, 50, true);
	put_fef(code, LM_PAGE_SIZE + 8);
	LM_CHECK(world_view());
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "FEF word") != NULL);
	/* With a fef register that is no FEF pointer an engine opens nothing. */
	world.image.mach.fef = lm_q_pointer(world.image.mach.fef);
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set.count == 4);
}

/*
 * The image's wired size, in pages: the word %SYS-COM-WIRED-SIZE of the
 * system communication area (frame 1) holds it in words. WIRED pages put
 * the table (frames 4 and 5) and frames 50 and 51 (decimal; WIRED is 64)
 * in wired memory.
 */
#define WIRED 0100u

static void
set_wired(uint32_t words)
{
	world.words[LM_BAND_SYSTEM_COMMUNICATION_ADDRESS +
	    LM_SYS_COM_WIRED_SIZE] = words;
}

/*
 * Instruction N is on wired page 040, which the table does not name: as
 * in the engine, the page is frame 040, read without a lookup.
 */
LM_TEST(frame_set_maps_an_instruction_on_a_wired_page_to_its_own_frame)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 4, 7, 040};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	world_init();
	set_wired(WIRED << LM_PAGE_BITS);
	put_entry(4, page_hashing_to(4, WIRED), 7, true);
	run_at(040, 6);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, want, 4));
}

/*
 * A wired page past configured memory (FRAMES, 0200) has no frame: the
 * engine stops there (LM_MEM_BAD_PADDR), so the builder refuses the
 * window.
 */
LM_TEST(frame_set_refuses_a_wired_instruction_page_past_memory)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	world_init();
	set_wired(0400u << LM_PAGE_BITS);
	put_entry(4, page_hashing_to(4, 0400), 7, true);
	run_at(0300, 0);
	LM_CHECK(world_view());
	LM_CHECK(!frame_set(&w, &set, &why));
	LM_CHECK(strstr(why.text, "instruction page 300 has no frame") != NULL);
}

/* An engine maps both images by the entry's wired size, so they agree. */
LM_TEST(frame_set_refuses_images_whose_wired_sizes_differ)
{
	static const uint32_t touched[] = {7};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	world_init();
	put_entry(4, page_hashing_to(4, WIRED), 7, true);
	run_at(040, 6);
	LM_CHECK(exit_world_view());
	set_wired(WIRED << LM_PAGE_BITS);
	LM_CHECK(world_view());
	LM_CHECK(!lm_fixture_frame_set((const lm_fixture_view_t *const[2]){
	    &world.view, &exit_world.view}, &w, &set, &why));
	LM_CHECK(strstr(why.text, "wired size of 100 pages differs") != NULL);
}

/*
 * The running FEF on wired pages 50 and 51 (decimal, below WIRED, 64)
 * opens from frames 50 and 51.
 */
LM_TEST(frame_set_maps_a_running_fef_on_wired_pages_to_their_own_frames)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 4, 7, 50, 51};
	lm_fixture_window_t w = {touched, 1, 1, 0};
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	world_init();
	set_wired(WIRED << LM_PAGE_BITS);
	put_entry(4, page_hashing_to(4, WIRED), 7, true);
	put_fef(50, LM_PAGE_SIZE + 8);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, want, 5));
}

/*
 * The frame of wired page 060, which holds the stack and instruction N,
 * joins F. A table entry that names a wired page (frame 7, at an index
 * its hash need not reach) is never looked up by an engine, so it adds
 * no probe path.
 */
LM_TEST(frame_set_reads_no_table_for_a_wired_page)
{
	static const uint32_t touched[] = {7};
	static const uint32_t want[] = {1, 7, 060};
	lm_fixture_window_t w = {touched, 1, 060u << LM_PAGE_BITS,
	    (060u << LM_PAGE_BITS) + 3};
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	world_init();
	set_wired(WIRED << LM_PAGE_BITS);
	put_entry(6, 010, 7, true);
	run_at(060, 0);
	LM_CHECK(world_view());
	LM_CHECK(frame_set(&w, &set, &why));
	LM_CHECK(set_is(&set, want, 3));
}

/* lm_load refuses a wired size that is not whole pages; so does a view. */
LM_TEST(fixture_view_refuses_a_wired_size_that_is_not_whole_pages)
{
	lm_fixture_message_t why;

	world_init();
	set_wired((WIRED << LM_PAGE_BITS) + 1);
	LM_CHECK(!lm_fixture_view(&world.view, &world.image, &world.records,
	    &why));
	LM_CHECK(strstr(why.text, "wired size 40001") != NULL);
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

/* --- The engine's pass ------------------------------------------------------ */

#define S011 "tests/fixtures/100/s011/"

/* A committed fixture's entry image, as the builder's view of an export. */
typedef struct fixture {
	uint8_t *bytes;
	lm_state_image_t image;
	lm_state_records_t records;
	lm_fixture_view_t view;
} fixture_t;

static fixture_t fixture;

static bool
read_fixture(const char *dir)
{
	char path[256];
	FILE *f;
	long n;
	lm_state_sink_t sink;
	lm_fixture_message_t why;

	free(fixture.bytes);
	lm_state_records_free(&fixture.records);
	fixture = (fixture_t){0};
	snprintf(path, sizeof path, "%s/entry.lmstate", dir);
	if ((f = fopen(path, "rb")) == NULL)
		return false;
	if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) <= 0 ||
	    fseek(f, 0, SEEK_SET) != 0 ||
	    (fixture.bytes = malloc((size_t)n)) == NULL ||
	    fread(fixture.bytes, 1, (size_t)n, f) != (size_t)n) {
		fclose(f);
		return false;
	}
	fclose(f);
	sink = lm_state_records_sink(&fixture.records);
	return lm_state_image_read(fixture.bytes, (size_t)n, &fixture.image,
	    &sink) == LM_STATE_OK && lm_fixture_view(&fixture.view,
	    &fixture.image, &fixture.records, &why);
}

/* The fixture's recorded frames but `drop` (none when it is not one). */
static void
recorded_but(uint32_t drop, lm_fixture_set_t *set)
{
	set->count = 0;
	for (uint32_t i = 0; i < fixture.records.frames; i++)
		if (fixture.records.frame_numbers[i] != drop)
			set->frames[set->count++] =
			    fixture.records.frame_numbers[i];
}

static bool
set_has(const lm_fixture_set_t *s, uint32_t frame)
{
	for (uint32_t i = 0; i < s->count; i++)
		if (s->frames[i] == frame)
			return true;
	return false;
}

/*
 * s011/body-150026696 (MOVE D-PDL FEF|12, window 150026696 to 150026752)
 * reads frame 014, which the reference never touched: without it the
 * engine stops FAULT on an absent frame. The pass gains it, keeps every
 * frame it was given, and leaves the set in increasing order.
 */
LM_TEST(engine_frames_gain_a_frame_the_engine_reads_outside_the_touch_log)
{
	lm_fixture_set_t set, given;
	lm_fixture_message_t why;

	LM_CHECK(read_fixture(S011 "body-150026696"));
	recorded_but(014, &set);
	given = set;
	LM_CHECK(!set_has(&set, 014));
	LM_CHECK(lm_fixture_engine_frames(&fixture.view, 150026752u -
	    150026696u, &set, &why));
	LM_CHECK(set_has(&set, 014));
	for (uint32_t i = 0; i < given.count; i++)
		LM_CHECK(set_has(&set, given.frames[i]));
	for (uint32_t i = 1; i < set.count; i++)
		LM_CHECK(set.frames[i - 1] < set.frames[i]);
}

/* s011/body-52816 agrees with the reference: its frames are all it reads. */
LM_TEST(engine_frames_keep_a_set_that_holds_every_frame_the_engine_reads)
{
	lm_fixture_set_t set, given;
	lm_fixture_message_t why;

	LM_CHECK(read_fixture(S011 "body-52816"));
	recorded_but(UINT32_MAX, &set);
	given = set;
	LM_CHECK(lm_fixture_engine_frames(&fixture.view, 52833u - 52816u, &set,
	    &why));
	LM_CHECK(set_is(&set, given.frames, given.count));
}

/* A set that would pass 64 frames is refused, as F is. */
LM_TEST(engine_frames_refuse_a_set_that_would_pass_64_frames)
{
	lm_fixture_set_t set;
	lm_fixture_message_t why;

	LM_CHECK(read_fixture(S011 "body-150026696"));
	recorded_but(014, &set);
	/* Pad with frames the run never reaches, above every recorded one. */
	for (uint32_t f = fixture.image.configured_frames -
	    (LM_FIXTURE_MAX_FRAMES - set.count);
	    set.count < LM_FIXTURE_MAX_FRAMES; f++) {
		LM_CHECK(f > set.frames[set.count - 1]);
		set.frames[set.count++] = f;
	}
	LM_CHECK(!lm_fixture_engine_frames(&fixture.view, 150026752u -
	    150026696u, &set, &why));
	LM_CHECK(strstr(why.text, "more than 64") != NULL);
}
