/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_boot (docs/boot-contract.md) on the synthetic disk of boot_disk.h.
 * Numbers octal where the contract writes them so.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/address_layout.h"
#include "lm/boot.h"
#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/state_image.h"
#include "lm/state_layout.h"
#include "lm/word.h"
#include "lm/word_table.h"
#include "boot_disk.h"
#include "lm_test.h"

static uint32_t slots[PACK_BLOCKS];
static uint8_t overlay[16][LM_DISK_BLOCK_BYTES];
static lm_boot_info_t info;
static lm_t vm;

static lm_boot_config_t
config(void)
{
	return (lm_boot_config_t){
		.base = &boot_disk_base, .slots = slots, .slot_count = PACK_BLOCKS,
		.overlay = overlay, .capacity = 16, .frames = LM_BOOT_FRAMES,
		.deterministic = true,
	};
}

static bool
boot_with(lm_boot_config_t c)
{
	return lm_boot(&vm, &c, &info);
}

static lm_q_t
phys(lm_paddr_t pa)
{
	lm_q_t q = 0xdeadbeefu;

	LM_CHECK(lm_mem_read_phys(pa, &q) == LM_MEM_OK);
	return q;
}

/* Boots the built disk, which must boot; a stop is printed. */
static void
boot_ok(void)
{
	bool ok = boot_with(config());

	LM_CHECK(ok);
	if (!ok)
		fprintf(stderr, "lm_boot stopped: %s: %s (address %o; %s)\n",
		    lm_run_name(vm.state.stop.reason), vm.state.stop.what,
		    vm.state.stop.address, vm.state.stop.has_mem && vm.state.stop.mem.name != NULL ? vm.state.stop.mem.name : "-");
}

static void
expect_refusal(const char *item)
{
	LM_CHECK(!boot_with(config()));
	LM_CHECK(vm.state.stop.reason == LM_STOP_FAULT);
	LM_CHECK(vm.state.stop.what != NULL &&
	    strncmp(vm.state.stop.what, item, strlen(item)) == 0);
}

LM_TEST(boot_phase1_fills_frames_from_band_microload_and_page)
{
	boot_disk_build();
	boot_ok();
	/* B4: frames 0-2 are the band's low pages. */
	LM_CHECK(phys(0) == boot_disk_get(boot_disk[BAND_START], 0));
	LM_CHECK(phys(2 * 256 + 7) == boot_disk_get(boot_disk[BAND_START + 2], 7));
	/* B2: frames 3-6 are the main-memory section but word 3377. */
	LM_CHECK(phys(3 * 256) == UINT32_C(0xd0000000));
	LM_CHECK(phys(6 * 256 + 254) == (UINT32_C(0xd0000300) | 254));
	LM_CHECK(phys(03377) == UINT32_C(037777777777));
	/* B6 after B5: frames 7-10 and 171 hold the band's pages, through
	 * PAGE. */
	LM_CHECK(phys(7 * 256 + 4) == LM_AREA_ORIGIN_REGION_ORIGIN);
	LM_CHECK(phys(ASM_PAGE * 256 + 4) == boot_disk_get(boot_disk[BAND_START + 7], 4));
	/* Frame 172, the first not wired, is the first page-in's (B13). */
	LM_CHECK(phys(WIRED * 256) == boot_disk_get(boot_disk[PAGE_START + FCELL / 256u], 0));
}

LM_TEST(boot_writes_block_1_and_the_band_pages_into_page)
{
	uint8_t b[LM_DISK_BLOCK_BYTES];

	boot_disk_build();
	boot_ok();
	/* B3 and B5: one write each, nothing else. */
	LM_CHECK(lm_disk_write_generation() == 1 + 8);
	LM_CHECK(lm_disk_read_block(1, b) && boot_disk_get(b, 0) == 0 && boot_disk_get(b, 255) == 0);
	LM_CHECK(lm_disk_read_block(PAGE_START + INIT_LIST_PAGE, b) &&
	    boot_disk_get(b, 3) == boot_disk_get(boot_disk[BAND_START + 8], 3));
	LM_CHECK(lm_disk_read_block(PAGE_START + DYNAMIC_PAGE + 1, b) &&
	    boot_disk_get(b, 5) == boot_disk_get(boot_disk[BAND_START + 10], 5));
	/* Pages past a free pointer keep the base disk's contents. */
	LM_CHECK(lm_disk_find_overlay(PAGE_START + DYNAMIC_PAGE + 2) == NULL);
	LM_CHECK(lm_disk_find_overlay(PAGE_START + 0) == NULL);
	LM_CHECK(lm_disk_find_overlay(PAGE_START + 1) == NULL);
}

LM_TEST(boot_b7_writes_the_memory_and_table_sizes)
{
	boot_disk_build();
	boot_ok();
	LM_CHECK(phys(0400 + LM_SYS_COM_MEMORY_SIZE) == UINT32_C(01210000000));
	LM_CHECK(phys(0400 + LM_SYS_COM_PAGE_TABLE_SIZE) ==
	    UINT32_C(01200100000));
}

/* B8 against the contract's hand-computed values for 8192 frames. */
LM_TEST(boot_b8_builds_the_page_hash_table_and_physical_page_data)
{
	const uint32_t t = 05400, p = 0105400;

	boot_disk_build();
	boot_ok();
	/* The first free frame, 172, takes entry 77774, whose first word the
	 * first page-in invalidates (section 4); the last, 8191, entry 1260. */
	LM_CHECK(phys(t + 077774) == FIX(0));
	LM_CHECK(phys(t + 077775) == UINT32_C(01250000254));
	LM_CHECK(phys(t + 01260) == UINT32_C(01277777502));
	LM_CHECK(phys(t + 01261) == (UINT32_C(01250000000) | 8191));
	LM_CHECK(phys(p + 8191) == 01260);
	/* Wired frames: below the table's end, the physical-page data and
	 * the address-space map. */
	LM_CHECK(phys(p + 0) == 0177777);
	LM_CHECK(phys(p + 171) == 0177777);
	/* Words between entries and below the last stay fixnum 0. */
	LM_CHECK(phys(t + 0) == FIX(0));
	LM_CHECK(phys(t + 01257) == FIX(0));
	LM_CHECK(phys(t + 077776) == FIX(0));
	LM_CHECK(phys(t + 077772) == FIX(0));
}

LM_TEST(boot_phase3_writes_b10_b11_over_the_microload)
{
	lm_q_t *a = vm.a_memory;

	boot_disk_build();
	boot_ok();
	LM_CHECK(a[LM_AM_M_FLAGS] == FIX(042));
	LM_CHECK(a[LM_AM_M_SB_SOURCE_ENABLE] == FIX(0));
	LM_CHECK(a[LM_AM_A_TV_CURRENT_SHEET] == NIL);
	LM_CHECK(a[LM_AM_A_SG_PREVIOUS_STACK_GROUP] == NIL);
	LM_CHECK(a[LM_AM_A_SELF] == NIL);
	LM_CHECK(a[LM_AM_A_GC_SWITCHES] == FIX(0));
	LM_CHECK(a[LM_AM_A_INHIBIT_SCHEDULING_FLAG] == TRUE_WORD);
	LM_CHECK(a[LM_AM_A_INHIBIT_SCAVENGING_FLAG] == TRUE_WORD);
	LM_CHECK(a[LM_AM_A_DISK_BLOCKS_PER_TRACK] == FIX(17));
	LM_CHECK(a[LM_AM_A_DISK_BLOCKS_PER_CYLINDER] == FIX(323));
	LM_CHECK(a[LM_AM_A_LOADED_BAND] == FIX(0x31444fu));   /* "OD1" */
	LM_CHECK(a[LM_AM_A_DISK_RECALIBRATE_COUNT] == 2);
	/* Microload words elsewhere in the window and the compared set. */
	LM_CHECK(a[LM_AM_A_VERSION] == FIX(LM_MICROCODE_VERSION));
	LM_CHECK(a[LM_AM_M_METER_ENABLES] == boot_disk_am_value(LM_AM_M_METER_ENABLES));
	LM_CHECK(a[0216] == boot_disk_am_value(0216));
	LM_CHECK(a[LM_AM_A_DISK_PAGE_READ_APPENDS] ==
	    boot_disk_am_value(LM_AM_A_DISK_PAGE_READ_APPENDS));
	/* Words outside both sets are not held. */
	LM_CHECK(a[LM_AM_A_V_NIL] == 0);
	LM_CHECK(a[LM_AM_A_FINDCORE_SCAN_POINTER] == 0);
}

LM_TEST(boot_phase4_sets_mach_and_facts)
{
	const lm_state_t *s = &vm.state;

	boot_disk_build();
	boot_ok();
	LM_CHECK(s->next_tick == LM_STATE_TICK_US);
	LM_CHECK(s->lcons_cache[0] == 0 &&
	    s->lcons_cache[4] == boot_disk_am_value(LM_AM_A_LCONS_CACHE_AREA + 4));
	LM_CHECK(s->scav[0] == boot_disk_am_value(LM_AM_A_SCAV_PTR) && s->scav[1] == 0);
	LM_CHECK(s->trap_ap_level == boot_disk_am_value(LM_AM_A_TRAP_AP_LEVEL));
	LM_CHECK(s->tv_clock_counter == boot_disk_am_value(LM_AM_A_TV_CLOCK_COUNTER));
	LM_CHECK(s->bus_status == 06000);
	LM_CHECK(vm.constants_known && vm.constants_origin == 0132000);
	LM_CHECK(vm.nil_known && vm.nil == NIL);
	LM_CHECK(vm.true_known && vm.true_value == TRUE_WORD);
	LM_CHECK(!vm.localp_known);
	LM_CHECK(vm.band != NULL && strcmp(vm.band, "LOD1") == 0);
	LM_CHECK(info.band == 1 && info.microload == 0 && info.page == 2);
}

/*
 * Without deterministic time the page-ins' clock reads need a host clock
 * (device contract 5.1), which the runtime does not attach: the boot stops
 * before it writes anything.
 */
LM_TEST(boot_without_deterministic_time_stops_before_the_disk)
{
	lm_boot_config_t c = config();

	boot_disk_build();
	c.deterministic = false;
	LM_CHECK(!boot_with(c));
	LM_CHECK(vm.state.stop.reason == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.what != NULL &&
	    strstr(vm.state.stop.what, "host clock") != NULL);
	LM_CHECK(lm_disk_write_generation() == 0);
	LM_CHECK(lm_tv_memory() == NULL);
}

/* A phase-5 refusal names its item, as FAULT, with nothing attached. */
static void
expect_phase5_refusal(const char *item)
{
	expect_refusal(item);
	LM_CHECK(lm_disk_write_generation() == 0);
	LM_CHECK(lm_tv_memory() == NULL);
}

LM_TEST(boot_refuses_what_the_microcode_would_illop_at)
{
	boot_disk_build();
	boot_disk_put(BAND_START + 2, 3, NIL);   /* A-QISTKG */
	expect_phase5_refusal("B14: A-QISTKG is not a DTP-STACK-GROUP");
	boot_disk_build();
	boot_disk_put_page(RPDL_HEADER, FIX(0));
	expect_phase5_refusal("B14: a PDL array's header");
	boot_disk_build();
	boot_disk_put_page(FCELL, FIX(0));
	expect_phase5_refusal("B16: A-INITIAL-FEF is not a DTP-FEF-POINTER");
}

LM_TEST(boot_refuses_pdls_that_do_not_hold_the_first_frame)
{
	boot_disk_build();
	boot_disk_put_page(SG_ADDR - 4u, FIX(2));   /* the regular PDL's limit */
	expect_phase5_refusal("B16: the first frame does not fit");
	/* The limit is exclusive: the frame's last word must be below it. */
	boot_disk_build();
	boot_disk_put_page(SG_ADDR - 4u, FIX(3));
	expect_phase5_refusal("B16: the first frame does not fit");
	boot_disk_build();
	boot_disk_put_page(SG_ADDR - 6u, FIX(LM_PAGED_LIMIT));
	boot_disk_put_page(SPDL_HEADER, lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_HEADER,
	    1u << LM_ARRAY_NUMBER_DIMENSIONS_POS | LM_ARRAY_LONG_LENGTH_FLAG));
	boot_disk_put_page(SPDL_HEADER + 1u, FIX(LM_PAGED_LIMIT));
	expect_phase5_refusal("B14: a PDL runs past the paged space");
}

static lm_q_t
virt(lm_vaddr_t va)
{
	lm_q_t q = 0xdeadbeefu;

	LM_CHECK(lm_mem_read(va, &q) == LM_MEM_OK);
	return q;
}

/*
 * B14: the special PDL's soft limit is the origin plus the leader limit
 * when that is below the length; its end stays the origin plus the
 * length, which must lie in the paged space whatever the limit.
 */
LM_TEST(boot_b14_keeps_the_special_soft_limit_and_end_apart)
{
	const lm_vaddr_t so = SPDL_HEADER + 1u;

	boot_disk_build();
	boot_disk_put_page(SG_ADDR - 6u, FIX(0100));
	boot_ok();
	LM_CHECK(vm.special_pdl_limit == so + 0100u &&
	    vm.special_pdl_end == so + SPDL_LENGTH);
	boot_disk_build();
	boot_disk_put_page(SG_ADDR - 6u, FIX(0100));
	boot_disk_put_page(SPDL_HEADER, lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_HEADER,
	    1u << LM_ARRAY_NUMBER_DIMENSIONS_POS | LM_ARRAY_LONG_LENGTH_FLAG));
	boot_disk_put_page(SPDL_HEADER + 1u, FIX(LM_PAGED_LIMIT));
	expect_phase5_refusal("B14: a PDL runs past the paged space");
}

/* Phase 5 against values computed by hand from the disk built here. */
LM_TEST(boot_phase5_enters_the_initial_function)
{
	const lm_state_t *s = &vm.state;
	const lm_q_t *a = vm.a_memory;
	const lm_q_t fef = lm_q_make(LM_CDR_NORMAL, LM_DTP_FEF_POINTER, FEF_ADDR);
	const lm_q_t sg = lm_q_make(LM_CDR_NORMAL, LM_DTP_STACK_GROUP, SG_ADDR);
	const lm_vaddr_t o = RPDL_HEADER + 2u, so = SPDL_HEADER + 1u;
	const lm_vaddr_t flonum = DYN + CONS_FREE;

	boot_disk_build();
	boot_ok();
	/* B12: the scratch-pad words, typed pointers with the cdr code
	 * cleared, and words 1000-1004 whole; B13 then the function cell. */
	LM_CHECK(a[LM_AM_A_AMCENT] == FIX(7));
	LM_CHECK(a[LM_AM_A_CNSADF] == FIX(CONS_AREA));
	LM_CHECK(a[LM_AM_A_NUM_CNSADF] == FIX(CONS_AREA));
	LM_CHECK(a[LM_AM_A_BACKGROUND_CONS_AREA] == FIX(CONS_AREA));
	LM_CHECK(a[LM_AM_A_INITIAL_FEF] == fef);
	LM_CHECK(a[LM_AM_A_QTRSTKG] == NIL);
	LM_CHECK(a[LM_AM_A_QISTKG] == sg && a[LM_AM_A_QCSTKG] == sg);
	LM_CHECK(a[LM_AM_A_SG_STATE] == FIX(0));
	/* B14: the long regular PDL's origin is its header + 2, the short
	 * special PDL's its header + 1; each limit is the origin plus the
	 * smaller of length and leader limit, the special end the origin
	 * plus the length. */
	LM_CHECK(vm.pdl_origin == o && vm.pdl_limit == o + RPDL_LIMIT);
	LM_CHECK(vm.special_pdl_origin == so &&
	    vm.special_pdl_limit == so + SPDL_LENGTH &&
	    vm.special_pdl_end == so + SPDL_LENGTH);
	LM_CHECK(s->sb == so - 1u);
	/* B15: two words at region 32's free pointer, as the contract's
	 * A-FLOATING-ZERO words. */
	LM_CHECK(s->t == lm_q_make(LM_CDR_NORMAL, LM_DTP_EXTENDED_NUMBER,
	    flonum));
	LM_CHECK(virt(flonum) == UINT32_C(031610000000));
	LM_CHECK(virt(flonum + 1u) == UINT32_C(021200000000));
	LM_CHECK(lm_q_pointer(virt(LM_AREA_ORIGIN_REGION_FREE_POINTER +
	    CONS_AREA)) == CONS_FREE + 2u);
	LM_CHECK(s->scons_cache[0] == FIX(CONS_AREA));
	LM_CHECK(s->scons_cache[LM_AM_A_SCONS_CACHE_REGION -
	    LM_AM_A_SCONS_CACHE_AREA] == CONS_AREA);
	LM_CHECK(s->scons_cache[LM_AM_A_SCONS_CACHE_FREE_POINTER -
	    LM_AM_A_SCONS_CACHE_AREA] == flonum + 2u);
	LM_CHECK(a[LM_AM_A_CONS_WORK_DONE] ==
	    boot_disk_am_value(LM_AM_A_CONS_WORK_DONE) + 8u);
	/* B16: the frame's three states and the function. */
	LM_CHECK(virt(o) == FIX(0) && virt(o + 1u) == FIX(0) &&
	    virt(o + 2u) == FIX(0) && virt(o + 3u) == fef);
	LM_CHECK(s->fef == fef && s->pc == FEF_PC);
	LM_CHECK(s->ap == o + 3u && s->ipmark == o + 3u && s->sp == o + 3u);
	LM_CHECK(s->icount == 0);
	/* Section 4: seven page-ins (function cell, leader, the two PDL
	 * headers, AREA-REGION-LIST, the free pointer's page, the FEF) into
	 * frames 172-178, two clock reads each, the run lights left as the
	 * swap-in leaves them. */
	LM_CHECK(s->findcore_scan == 179 && s->aging_scan == 179);
	LM_CHECK(s->vtime == 14);
	LM_CHECK(a[LM_AM_A_DISK_PAGE_READ_COUNT] ==
	    boot_disk_am_value(LM_AM_A_DISK_PAGE_READ_COUNT) + 7u);
	LM_CHECK(a[LM_AM_A_DISK_PAGE_READ_OP_COUNT] ==
	    boot_disk_am_value(LM_AM_A_DISK_PAGE_READ_OP_COUNT) + 7u);
	LM_CHECK(lm_tv_memory()[RUN_LIGHT - UINT32_C(16515072) + 2u] ==
	    UINT32_C(037777777777));
	LM_CHECK(lm_tv_memory()[RUN_LIGHT - UINT32_C(16515072)] == 0);
	/* The A-memory window and the devices hold vm for the run. */
	LM_CHECK(lm_run(&vm, 0) == LM_STOP_BUDGET);
}

LM_TEST(boot_refuses_any_frame_count_but_8192)
{
	lm_boot_config_t c = config();

	boot_disk_build();
	c.frames = 4096;
	LM_CHECK(!boot_with(c));
	LM_CHECK(vm.state.stop.reason == LM_STOP_FAULT &&
	    vm.state.stop.address == 4096);
}

LM_TEST(boot_refuses_a_label_the_reader_rejects)
{
	boot_disk_build();
	boot_disk_label_word(LM_DISK_LABEL_CHECK_WORD, boot_disk_chars("LABX"));
	expect_refusal("B1: the disk label");
}

LM_TEST(boot_refuses_missing_partitions)
{
	boot_disk_build();
	boot_disk_partition(2, "PAGX", PAGE_START, PAGE_SIZE_BLOCKS);
	expect_refusal("B1: the label has no PAGE");
	boot_disk_build();
	boot_disk_label_word(LM_DISK_LABEL_CURRENT_BAND_WORD, boot_disk_chars("LOD9"));
	expect_refusal("B1: the label's current band");
	boot_disk_build();
	boot_disk_label_word(LM_DISK_LABEL_CURRENT_MICROLOAD_WORD, boot_disk_chars("MCR9"));
	expect_refusal("B1: the label's current microload");
}

LM_TEST(boot_refuses_a_band_name_that_is_not_printable)
{
	boot_disk_build();
	boot_disk_label_word(LM_DISK_LABEL_CURRENT_BAND_WORD, boot_disk_chars("LO\001" "1"));
	boot_disk_partition(1, "LO\001" "1", BAND_START, BAND_SIZE);
	expect_refusal("B1: the band's name is not printable");
}

LM_TEST(boot_refuses_page_overlapping_the_band)
{
	boot_disk_build();
	boot_disk_partition(2, "PAGE", BAND_START + 5, PAGE_SIZE_BLOCKS);
	expect_refusal("section 2: PAGE overlaps");
}

LM_TEST(boot_refuses_microload_sections_the_prom_stops_on)
{
	boot_disk_build();
	boot_disk_ml(7, 5);
	expect_refusal("B2: an unknown microload section type");
	boot_disk_build();
	boot_disk_ml(1, 1u << 14);
	expect_refusal("B2: an I-memory section fails");
	boot_disk_build();
	boot_disk_ml(18, 1);
	expect_refusal("B2: the A/M-memory section is not start 0");
	boot_disk_build();
	boot_disk_ml(18, 1024);
	expect_refusal("B2: the A/M-memory section's start fails");
	boot_disk_build();
	boot_disk_ml(14, 3);
	expect_refusal("B2: the main-memory section is not 4 blocks");
	boot_disk_build();
	boot_disk_ml(13, 2);   /* the main-memory section becomes a D-memory one */
	expect_refusal("B2:");
}

LM_TEST(boot_refuses_a_microload_without_main_memory)
{
	boot_disk_build();
	boot_disk_ml(0, 4);
	boot_disk_ml(1, 0);
	boot_disk_ml(2, 1024);
	for (uint32_t i = 0; i < 1024; i++)
		boot_disk_ml(3 + i, boot_disk_am_value(i));
	expect_refusal("B2: the microload has no main-memory section");
}

LM_TEST(boot_refuses_other_microcode_versions)
{
	boot_disk_build();
	boot_disk_ml(ML_AM_DATA + LM_AM_A_VERSION, FIX(322));
	expect_refusal("B2: the microload's A-VERSION");
	boot_disk_build();
	boot_disk_put(BAND_START + 1, LM_BAND_DESIRED_MICROCODE_VERSION_WORD, 322);
	expect_refusal("B2: the band's desired microcode version");
}

LM_TEST(boot_refuses_incremental_and_stops_at_page_image_bands)
{
	boot_disk_build();
	boot_disk_put(BAND_START + 1, LM_BAND_FORMAT_WORD, LM_BAND_LAYOUT_INCREMENTAL);
	expect_refusal("B4: an incremental band");
	boot_disk_build();
	boot_disk_put(BAND_START + 1, LM_BAND_FORMAT_WORD, 0);
	LM_CHECK(!boot_with(config()));
	LM_CHECK(vm.state.stop.reason == LM_STOP_UNIMPLEMENTED);
}

LM_TEST(boot_refuses_a_wired_size_other_than_region_gc_pointer)
{
	boot_disk_build();
	boot_disk_put(BAND_START + 1, LM_SYS_COM_WIRED_SIZE, FIX(171 * LM_PAGE_SIZE));
	expect_refusal("B6: the wired size does not end");
	boot_disk_build();
	boot_disk_put(BAND_START + 1, LM_SYS_COM_WIRED_SIZE, FIX(WIRED * LM_PAGE_SIZE + 1));
	expect_refusal("B6: the wired size is not a whole number");
}

LM_TEST(boot_refuses_fixed_areas_off_the_layout)
{
	boot_disk_build();
	boot_disk_region(19, boot_disk_areas[19].origin + 256, boot_disk_areas[19].words - 256, FIXED_TYPE, 0);
	expect_refusal("B9: a fixed area's origin");
	boot_disk_build();
	/* INIT-LIST-AREA a quantum longer, the dynamic region freed. */
	boot_disk_region(31, boot_disk_areas[31].origin, boot_disk_areas[31].words + 0x4000, FIXED_TYPE, 100);
	boot_disk_region(32, 0, 0, 0, 0);
	boot_disk_put(BAND_START + 1, LM_BAND_VALID_SIZE_WORD, (BAND_BLOCKS - 2) << 8);
	boot_disk_put(BAND_START + 1, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD,
	    ((boot_disk_areas[31].origin + boot_disk_areas[31].words + 0x4000) / 256) << 8);
	expect_refusal("B9: A-V-FIRST-UNFIXED-AREA");
}

LM_TEST(boot_refuses_a_region_ending_past_page)
{
	boot_disk_build();
	boot_disk_partition(2, "PAGE", PAGE_START, DYNAMIC_PAGE + 2);
	expect_refusal("B5: a region ends at or past");
}

LM_TEST(boot_refuses_an_aging_scan_without_a_findcore_scan)
{
	boot_disk_build();
	boot_disk_ml(ML_AM_DATA + LM_AM_A_AGING_SCAN_POINTER, 5);
	expect_refusal("phase 4: the aging scan");
}

LM_TEST(boot_refusal_leaves_nothing_attached)
{
	boot_disk_build();
	boot_disk_ml(7, 5);
	expect_refusal("B2:");
	LM_CHECK(lm_disk_write_generation() == 0);
	LM_CHECK(lm_tv_memory() == NULL);
}
