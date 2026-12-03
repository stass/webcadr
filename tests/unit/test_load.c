/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_load (lm/load.h, docs/lockstep.md 2) on synthetic images the writer
 * produces, on the state-image seeds (tests/fuzz/state-image-seeds, in
 * the directory LM_STATE_IMAGE_SEEDS names; `make check-unit` writes
 * them) and on a committed fixture's entry image, read from the
 * repository root.
 *
 * The synthetic machine: 16 frames; the system communication area in
 * frame 1 gives two wired pages; the page hash table fills frame 9 and
 * maps the PDL page (virtual page 0x10) to frame 3, whose frame at ap
 * holds an entry state with local block origin 2.
 */

#include <dirent.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/disk_layout.h"
#include "lm/interp_layout.h"
#include "lm/load.h"
#include "lm/pht.h"
#include "lm/state_layout.h"
#include "lm_test.h"

#define CONFIGURED 16u
#define SYS_COM_FRAME (LM_BAND_SYSTEM_COMMUNICATION_ADDRESS >> LM_PAGE_BITS)
#define PDL_FRAME 3u
#define TABLE_FRAME 9u
#define TABLE_WORDS LM_PAGE_SIZE
#define TABLE_MASK (TABLE_WORDS - LM_PHT_ENTRY_WORDS)
#define AP 0x1005u
#define PDL_PAGE (AP >> LM_PAGE_BITS)
#define WIRED_WORDS (2u * LM_PAGE_SIZE)
#define LOCAL_ORIGIN 2u

#define FIX(n) lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, (n))
#define SYMBOL(n) lm_q_make(LM_CDR_NORMAL, LM_DTP_SYMBOL, (n))
#define MAX_FRAMES 3u
#define IMAGE_CAPACITY (64u * 1024u + LM_DEVICE_RECORD_BYTES)

static lm_state_image_t content;
static uint32_t frame_numbers[MAX_FRAMES];
static lm_q_t frames[MAX_FRAMES][LM_STATE_FRAME_WORDS];
static uint8_t bytes[IMAGE_CAPACITY];
static size_t size;
static lm_state_image_t loaded;
static lm_t vm;

static bool
source_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	(void)ctx;
	if (index >= MAX_FRAMES)
		return false;
	*frame = frame_numbers[index];
	memcpy(words, frames[index], sizeof frames[index]);
	return true;
}

static const lm_state_source_t source = {.frame = source_frame};

static lm_q_t
table_word(void *ctx, uint32_t index)
{
	(void)ctx;
	return frames[2][index];
}

static void
set_partition(lm_state_partition_t *p, const char *name, uint32_t first,
    uint32_t blocks)
{
	memcpy(p->name, name, strlen(name));
	p->first = first;
	p->blocks = blocks;
}

/* The frames 1 (system communication), 3 (PDL) and 9 (table). */
static void
set_frames(void)
{
	const lm_pht_t table = {.mask = TABLE_MASK, .limit = TABLE_WORDS,
	    .word = table_word};
	uint32_t at;
	lm_q_t *entry;

	memset(frames, 0, sizeof frames);
	frame_numbers[0] = SYS_COM_FRAME;
	frame_numbers[1] = PDL_FRAME;
	frame_numbers[2] = TABLE_FRAME;
	frames[0][LM_SYS_COM_WIRED_SIZE] = FIX(WIRED_WORDS);
	for (uint32_t w = 0; w < LM_PAGE_SIZE; w++)
		frames[1][w] = FIX(w);
	frames[1][(AP + (uint32_t)(int32_t)LM_LP_ENTRY_STATE) &
	    (LM_PAGE_SIZE - 1u)] = FIX(LOCAL_ORIGIN);
	at = lm_pht_hash(&table, PDL_PAGE);
	entry = &frames[2][at];
	entry[LM_PHT_VALID_WORD] |= UINT32_C(1) << LM_PHT_VALID_POS;
	entry[LM_PHT_VIRTUAL_PAGE_WORD] |= PDL_PAGE << LM_PHT_VIRTUAL_PAGE_POS;
	entry[LM_PHT_SWAP_STATUS_WORD] |= LM_PHT_SWAP_NORMAL <<
	    LM_PHT_SWAP_STATUS_POS;
	entry[LM_PHT_FRAME_WORD] |= PDL_FRAME << LM_PHT_FRAME_POS;
	entry[LM_PHT_MAP_STATUS_WORD] |= LM_PHT_MAP_READ_WRITE <<
	    LM_PHT_MAP_STATUS_POS;
}

/* A complete, deterministic image of the synthetic machine. */
static void
set_content(void)
{
	lm_state_mach_t *m = &content.mach;
	lm_q_t *a = content.a_memory;

	memset(&content, 0, sizeof content);
	memcpy(content.ident.profile, "100", 3);
	content.ident.microcode_version = FIX(323);
	content.ident.block_bytes = LM_STATE_BLOCK_BYTES;
	content.ident.disk_blocks = 1000;
	set_partition(&content.ident.band, "LOD2", 500, 100);
	set_partition(&content.ident.microload, "MCR1", 17, 148);
	m->icount = 12345;
	m->vtime = 12400;
	m->next_tick = 16667;
	m->flags = LM_STATE_FLAG_DETERMINISTIC;
	m->fef = lm_q_make(0, LM_DTP_FEF_POINTER, 0x1234);
	m->pc = 0400;
	m->ap = AP;
	m->ipmark = AP + 1u;
	m->sp = AP + 2u;
	m->sb = 0x2000u;
	m->t = 0xdeadbeefu;
	m->trap_ap_level = 0x31u;
	m->processor_flags = LM_STATE_PROCESSOR_SB_REQUEST;
	for (uint32_t i = 0; i < LM_STATE_CONS_CACHE_WORDS; i++) {
		m->scons_cache[i] = 0x100u + i;
		m->lcons_cache[i] = 0x200u + i;
	}
	m->findcore_scan = CONFIGURED;
	m->aging_scan = 4;
	for (uint32_t i = 0; i < LM_STATE_SCAV_WORDS; i++)
		m->scav[i] = 0x300u + i;
	m->tv_clock_counter = 7;
	a[LM_A_MEM_V_PAGE_TABLE_AREA] = FIX(TABLE_FRAME << LM_PAGE_BITS);
	a[LM_A_MEM_PHT_INDEX_MASK] = FIX(TABLE_MASK);
	a[LM_A_MEM_PHT_INDEX_LIMIT] = FIX(TABLE_WORDS);
	a[LM_A_MEM_QLPDLO] = 0x1000u;
	a[LM_A_MEM_QLPDLH] = 0x10ffu;
	a[LM_A_MEM_QLBNDO] = 0x2001u;
	a[LM_A_MEM_QLBNDH] = 0x20ffu;
	a[LM_AM_A_QLBNDRH] = 0x2100u;
	a[LM_A_MEM_V_CONSTANTS_AREA] = FIX(0132000);
	a[LM_A_MEM_V_NIL] = SYMBOL(0);
	a[LM_A_MEM_V_TRUE] = SYMBOL(5);
	a[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS] = LM_PAGED_LIMIT;
	/* PDL-buffer indexes: M-AP 1020, A-LOCALP two above, wrapped. */
	a[LM_M_MEM_AP] = 1020u;
	a[LM_A_MEM_LOCALP] = (1020u + LOCAL_ORIGIN) % 1024u;
	content.configured_frames = CONFIGURED;
	content.frames_recorded = MAX_FRAMES;
	set_frames();
}

static void
write_image(void)
{
	LM_CHECK(lm_state_image_write(&content, &source, bytes, sizeof bytes,
	    &size) == LM_STATE_OK);
}

static bool
load(void)
{
	write_image();
	return lm_load(&vm, bytes, size, &loaded);
}

static bool
refused(const char *what)
{
	return vm.state.stop.reason == LM_STOP_FAULT &&
	    vm.state.stop.what != NULL &&
	    (what == NULL || strcmp(vm.state.stop.what, what) == 0);
}

LM_TEST(load_fills_the_state_from_mach)
{
	const lm_state_mach_t *m = &content.mach;
	const lm_state_t *s = &vm.state;

	set_content();
	LM_CHECK(load());
	LM_CHECK(s->icount == m->icount && s->vtime == m->vtime &&
	    s->next_tick == m->next_tick && s->timer_due == 0 &&
	    s->events_delivered == 0);
	LM_CHECK(s->fef == m->fef && s->pc == m->pc && s->ap == m->ap &&
	    s->ipmark == m->ipmark && s->sp == m->sp && s->sb == m->sb &&
	    s->t == m->t && s->trap_ap_level == m->trap_ap_level &&
	    s->sb_request);
	LM_CHECK(memcmp(s->scons_cache, m->scons_cache,
	    sizeof s->scons_cache) == 0 &&
	    memcmp(s->lcons_cache, m->lcons_cache, sizeof s->lcons_cache) == 0 &&
	    memcmp(s->scav, m->scav, sizeof s->scav) == 0);
	LM_CHECK(s->findcore_scan == CONFIGURED && s->aging_scan == 4 &&
	    s->tv_clock_counter == 7);
	LM_CHECK(s->stop.reason == LM_STOP_BUDGET && vm.band == NULL);
	LM_CHECK(loaded.mach.icount == m->icount && loaded.mach.bus_status == m->bus_status &&
	    loaded.a_memory[LM_A_MEM_V_NIL] == SYMBOL(0));
}

LM_TEST(load_sets_the_facts_from_a_memory)
{
	set_content();
	LM_CHECK(load());
	LM_CHECK(vm.pdl_origin == 0x1000u && vm.pdl_limit == 0x10ffu &&
	    vm.special_pdl_origin == 0x2001u && vm.special_pdl_limit == 0x20ffu &&
	    vm.special_pdl_end == 0x2100u);
	LM_CHECK(vm.constants_known && vm.constants_origin == 0132000u);
	LM_CHECK(vm.nil_known && vm.nil == SYMBOL(0));
	LM_CHECK(vm.true_known && vm.true_value == SYMBOL(5));
	LM_CHECK(vm.localp_known);
}

LM_TEST(load_leaves_zero_facts_and_a_disagreeing_localp_unknown)
{
	set_content();
	content.a_memory[LM_A_MEM_V_CONSTANTS_AREA] = lm_q_make(0, LM_DTP_FIX, 0);
	content.a_memory[LM_A_MEM_V_NIL] = 0;
	content.a_memory[LM_A_MEM_V_TRUE] = 0;
	content.a_memory[LM_A_MEM_LOCALP] = 0;
	LM_CHECK(load());
	LM_CHECK(!vm.constants_known && !vm.nil_known && !vm.true_known &&
	    !vm.localp_known);
	/* A frame whose page the table does not hold cannot be peeked (an
	 * empty table is an all-zero frame, which only a partial image
	 * records). */
	set_content();
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	memset(frames[2], 0, sizeof frames[2]);
	LM_CHECK(load() && !vm.localp_known);
}

LM_TEST(load_declares_the_page_table_and_the_wired_pages)
{
	lm_q_t q = 0;

	set_content();
	LM_CHECK(load());
	/* A wired page is its frame; the system communication word reads. */
	LM_CHECK(lm_mem_peek(LM_BAND_SYSTEM_COMMUNICATION_ADDRESS +
	    LM_SYS_COM_WIRED_SIZE, &q) == LM_MEM_OK && q == FIX(WIRED_WORDS));
	/* The PDL page is filled from the table. */
	LM_CHECK(lm_mem_peek(vm.state.sp, &q) == LM_MEM_OK &&
	    q == FIX(vm.state.sp & (LM_PAGE_SIZE - 1u)));
	LM_CHECK(lm_mem_read(vm.state.sp, &q) == LM_MEM_OK);
	/* Page 2 is above the wired size and not in the table: the fault is
	 * the attached pager's, which stops as this small world's wired size
	 * does not cover its tables. */
	LM_CHECK(lm_mem_read(2u << LM_PAGE_BITS, &q) == LM_MEM_BAD_TABLE);
	LM_CHECK(lm_mem_report()->access == LM_MEM_PAGER);
	LM_CHECK(lm_run(&vm, 0) == LM_STOP_BUDGET);
}

LM_TEST(load_keeps_a_partial_images_unrecorded_frames_absent)
{
	lm_q_t q = 0;

	set_content();
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	LM_CHECK(load());
	LM_CHECK(lm_mem_read_phys(5u << LM_PAGE_BITS, &q) == LM_MEM_ABSENT &&
	    lm_mem_report()->detail == 5u);
	LM_CHECK(lm_mem_peek(vm.state.sp, &q) == LM_MEM_OK);
	LM_CHECK(vm.localp_known && vm.nil_known);
}

LM_TEST(load_refuses_an_image_the_reader_rejects)
{
	set_content();
	write_image();
	bytes[size - 1u] ^= 1u;
	LM_CHECK(!lm_load(&vm, bytes, size, &loaded));
	LM_CHECK(refused(lm_state_strerror(LM_STATE_EDIGEST)) &&
	    !vm.state.stop.has_mem);
}

/*
 * A refused load leaves no A-memory window device behind: the device an
 * earlier load installed for another machine is gone, though the reader
 * refused the image before the store was reset.
 */
LM_TEST(load_refused_by_the_reader_removes_an_earlier_window_device)
{
	static lm_t other;
	lm_q_t q = 0;

	set_content();
	LM_CHECK(load());
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 040, &q) == LM_MEM_OK);
	bytes[size - 1u] ^= 1u;
	LM_CHECK(!lm_load(&other, bytes, size, &loaded));
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 040, &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(lm_mem_read(LM_MVAR_MODE_FLAGS, &q) == LM_MEM_NO_DEVICE);
}

/*
 * The loaded machine serves the A-memory window's words from the image's
 * AMEM, M-memory words in the window set included, and writes them
 * whole; a word outside the set (here M-AP and A 300) stops. A 215, a
 * window word outside the compared set (X2), is served too.
 */
LM_TEST(load_serves_the_a_memory_window_from_amem)
{
	lm_q_t q = 0;

	set_content();
	content.a_memory[040] = FIX(0777);
	content.a_memory[026] = FIX(026);
	content.a_memory[01737] = SYMBOL(1);
	content.a_memory[0300] = FIX(1);
	content.a_memory[0215] = FIX(0215);
	LM_CHECK(load());
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 040, &q) == LM_MEM_OK &&
	    q == FIX(0777));
	LM_CHECK(lm_mem_read(LM_MVAR_MODE_FLAGS, &q) == LM_MEM_OK &&
	    q == FIX(026));
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 01737, &q) == LM_MEM_OK &&
	    q == SYMBOL(1));
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 0215, &q) == LM_MEM_OK &&
	    q == FIX(0215));
	LM_CHECK(lm_mem_write(LM_WINDOW_BASE + 040, 0xfedcba98u) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 040, &q) == LM_MEM_OK &&
	    q == 0xfedcba98u);
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 0300, &q) == LM_MEM_DEVICE_ERROR &&
	    lm_mem_report()->address == LM_WINDOW_BASE + 0300);
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + LM_M_MEM_AP, &q) ==
	    LM_MEM_DEVICE_ERROR);
	/* Only the window and compared sets are copied; the rest is held
	 * elsewhere. */
	LM_CHECK(vm.a_memory[0300] == 0 && vm.a_memory[LM_A_MEM_V_NIL] == 0 &&
	    vm.nil == SYMBOL(0));
}

/*
 * The funnel pages below LM_PAGED_LIMIT, the boot's lowest direct
 * address; an image whose A-LOWEST-DIRECT-VIRTUAL-ADDRESS differs would
 * page other addresses (design.md 4.3), so it is refused.
 */
LM_TEST(load_refuses_a_moved_lowest_direct_address)
{
	set_content();
	content.a_memory[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS] =
	    LM_PAGED_LIMIT - LM_PAGE_SIZE;
	LM_CHECK(!load() && refused(NULL) && !vm.state.stop.has_mem &&
	    vm.state.stop.address == LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS);
	set_content();
	LM_CHECK(load());
}

/*
 * No transmission aborts, so the Chaosnet transmit words hold 0 and 0 or
 * 3 (docs/device-contract.md 13.2, 13.8); other values are refused.
 */
LM_TEST(load_refuses_chaosnet_transmit_words_it_does_not_implement)
{
	set_content();
	content.a_memory[0260] = 1;
	LM_CHECK(!load() && refused(NULL) && vm.state.stop.address == 0260);
	set_content();
	content.a_memory[0257] = 2;
	LM_CHECK(!load() && refused(NULL) && vm.state.stop.address == 0257);
	set_content();
	content.a_memory[0257] = 3;
	LM_CHECK(load());
}

LM_TEST(load_refuses_pdl_bounds_that_do_not_bracket_the_frame)
{
	lm_q_t q = 0;

	set_content();
	content.a_memory[LM_A_MEM_QLPDLO] = AP + 1u;
	LM_CHECK(!load() && refused(NULL));
	/* The entry check refuses after the device was installed for vm. */
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 040, &q) == LM_MEM_NO_DEVICE);
	set_content();
	content.a_memory[LM_A_MEM_QLPDLH] = AP + 1u;
	LM_CHECK(!load() && refused(NULL));
	/* A-QLPDLH is exclusive: sp must be below it. */
	set_content();
	content.a_memory[LM_A_MEM_QLPDLH] = content.mach.sp;
	LM_CHECK(!load() && refused(NULL));
	set_content();
	content.a_memory[LM_A_MEM_QLPDLO] = 0;
	content.a_memory[LM_A_MEM_QLPDLH] = 0;
	LM_CHECK(!load() && refused(NULL));
	set_content();
	content.a_memory[LM_A_MEM_QLBNDO] = content.mach.sb + 2u;
	LM_CHECK(!load() && refused(NULL));
	set_content();
	content.a_memory[LM_A_MEM_QLBNDH] = UINT32_MAX;
	LM_CHECK(!load() && refused(NULL));
	/* sb must be below A-QLBNDRH, the array's end, which it may reach
	 * above the soft A-QLBNDH after a trap. */
	set_content();
	content.a_memory[LM_AM_A_QLBNDRH] = content.mach.sb;
	LM_CHECK(!load() && refused(NULL));
	set_content();
	content.a_memory[LM_A_MEM_QLBNDO] = content.mach.sb - 0x100u;
	content.a_memory[LM_A_MEM_QLBNDH] = content.mach.sb - 1u;
	LM_CHECK(load() && vm.state.sb > vm.special_pdl_limit);
	set_content();
	content.a_memory[LM_AM_A_QLBNDRH] = LM_PAGED_LIMIT + 1u;
	LM_CHECK(!load() && refused(NULL));
}

LM_TEST(load_refuses_a_page_table_outside_memory)
{
	set_content();
	content.a_memory[LM_A_MEM_V_PAGE_TABLE_AREA] =
	    FIX(CONFIGURED * LM_PAGE_SIZE - LM_PHT_ENTRY_WORDS);
	LM_CHECK(!load() && refused(NULL) && vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_BAD_ARGUMENT);
	set_content();
	content.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = FIX(TABLE_WORDS + 1u);
	LM_CHECK(!load() && refused(NULL) && !vm.state.stop.has_mem &&
	    vm.state.stop.address == LM_A_MEM_PHT_INDEX_LIMIT);
	set_content();
	content.a_memory[LM_A_MEM_PHT_INDEX_LIMIT] = 0;
	LM_CHECK(!load() && refused(NULL));
	set_content();
	content.a_memory[LM_A_MEM_PHT_INDEX_MASK] = FIX(TABLE_MASK + 1u);
	LM_CHECK(!load() && refused(NULL) &&
	    vm.state.stop.mem.status == LM_MEM_BAD_ARGUMENT);
}

LM_TEST(load_refuses_a_wired_size_that_is_not_whole_pages_or_too_large)
{
	set_content();
	frames[0][LM_SYS_COM_WIRED_SIZE] = FIX(WIRED_WORDS + 1u);
	LM_CHECK(!load() && refused(NULL) &&
	    vm.state.stop.address == WIRED_WORDS + 1u);
	set_content();
	frames[0][LM_SYS_COM_WIRED_SIZE] = FIX(LM_PAGED_LIMIT + LM_PAGE_SIZE);
	LM_CHECK(!load() && refused(NULL) &&
	    vm.state.stop.address == LM_PAGED_LIMIT + LM_PAGE_SIZE);
}

/*
 * A partial image need not hold its whole table: a lookup that reads a
 * table word in an absent frame stops naming it. Without the wired size
 * the image is refused.
 */
LM_TEST(load_accepts_a_partial_table_and_refuses_an_absent_wired_size)
{
	lm_q_t q = 0;

	set_content();
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	frame_numbers[2] = TABLE_FRAME + 1u;
	LM_CHECK(load() && !vm.localp_known);
	LM_CHECK(lm_mem_peek(vm.state.sp, &q) == LM_MEM_ABSENT);
	LM_CHECK(lm_mem_read(vm.state.sp, &q) == LM_MEM_ABSENT &&
	    lm_mem_report()->detail == TABLE_FRAME);
	set_content();
	content.mach.flags |= LM_STATE_FLAG_PARTIAL;
	frame_numbers[0] = 2u;
	LM_CHECK(!load() && refused(NULL) &&
	    vm.state.stop.mem.status == LM_MEM_ABSENT &&
	    vm.state.stop.mem.detail == SYS_COM_FRAME);
}

/* Reads a whole file of at most IMAGE_CAPACITY bytes into `bytes`. */
static bool
read_file(const char *path)
{
	FILE *f = fopen(path, "rb");
	bool ok;

	if (f == NULL)
		return false;
	size = fread(bytes, 1, sizeof bytes, f);
	ok = ferror(f) == 0 && feof(f) != 0;
	fclose(f);
	return ok;
}

/*
 * Each seed loads; the seeds are invented (tests/fuzz/state-image-seeds)
 * but their registers are consistent with their MACH.
 */
LM_TEST(load_accepts_every_state_image_seed)
{
	const char *dir = getenv("LM_STATE_IMAGE_SEEDS");
	char path[1024];
	struct dirent *e;
	DIR *d;
	unsigned n = 0;

	/* make check-unit sets LM_STATE_IMAGE_SEEDS to the seeds it writes. */
	d = dir != NULL ? opendir(dir) : NULL;
	LM_CHECK(d != NULL);
	if (d == NULL)
		return;
	while ((e = readdir(d)) != NULL) {
		if (e->d_name[0] == '.')
			continue;
		LM_CHECK(snprintf(path, sizeof path, "%s/%s", dir, e->d_name) <
		    (int)sizeof path);
		LM_CHECK(read_file(path));
		LM_CHECK(lm_load(&vm, bytes, size, &loaded));
		LM_CHECK(vm.state.icount == loaded.mach.icount &&
		    vm.state.sp == loaded.mach.sp && vm.nil_known);
		n++;
	}
	closedir(d);
	LM_CHECK(n == 6);
}

/*
 * A committed fixture's entry image: the state equals what `lm state`
 * prints for it (octal), and the oracle's registers give every fact.
 */
LM_TEST(load_reads_a_committed_fixture_entry_image)
{
	lm_q_t q = 0;

	LM_CHECK(read_file("tests/fixtures/100/s011/body-14843/entry.lmstate"));
	LM_CHECK(lm_load(&vm, bytes, size, &loaded));
	LM_CHECK(vm.state.icount == 14842 && vm.state.vtime == 15331 &&
	    vm.state.next_tick == 16667 && vm.state.timer_due == 0);
	LM_CHECK(vm.state.fef == 04012224062u && vm.state.pc == 022 &&
	    vm.state.ap == 0634222u && vm.state.ipmark == 0634222u &&
	    vm.state.sp == 0634224u && vm.state.sb == 0674014u &&
	    vm.state.t == 0 && vm.state.trap_ap_level == 03200000000u &&
	    !vm.state.sb_request);
	LM_CHECK(vm.state.findcore_scan == 0675 && vm.state.aging_scan == 0675);
	LM_CHECK(vm.nil_known && vm.nil == SYMBOL(0) &&
	    vm.true_known && vm.true_value == SYMBOL(5) &&
	    vm.constants_known && vm.constants_origin == 0132000u);
	LM_CHECK(vm.pdl_origin <= vm.state.ap && vm.state.sp <= vm.pdl_limit);
	/* The record's two peeks (docs/lockstep.md 3) find their words. */
	LM_CHECK(lm_mem_peek(vm.state.sp, &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_peek(lm_q_pointer(vm.state.fef) + (vm.state.pc >> 1),
	    &q) == LM_MEM_OK);
}
