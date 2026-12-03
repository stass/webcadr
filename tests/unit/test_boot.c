/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_boot (docs/boot-contract.md) on a small synthetic disk built here: a
 * label, a microload and a regionwise band whose fixed areas lie where
 * layout.json places them, and a PAGE partition. Numbers octal where the
 * contract writes them so.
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
#include "lm_test.h"

#define DISK_BLOCKS 1300u
#define PACK_BLOCKS 263245u   /* Trident T-300: 815 x 19 x 17 */
#define MCR_START 10u
#define MCR_SIZE 20u
#define BAND_START 40u
#define BAND_SIZE 16u
#define PAGE_START 100u
#define PAGE_SIZE_BLOCKS 1200u
#define ML_MAIN_BLOCK 12u     /* the main-memory section's first block */
#define WIRED 172u            /* REGION-GC-POINTER's page */
#define DYNAMIC_PAGE (LM_DYNAMIC_ORIGIN / LM_PAGE_SIZE)
#define INIT_LIST_PAGE (LM_AREA_ORIGIN_INIT_LIST_AREA / LM_PAGE_SIZE)
#define ASM_PAGE (LM_AREA_ORIGIN_ADDRESS_SPACE_MAP / LM_PAGE_SIZE)
#define BAND_BLOCKS 11u       /* low 3, tables 4, ASM 1, INIT-LIST 1, dyn 2 */
#define HIGHEST_PAGE (DYNAMIC_PAGE + 4u)
#define REGIONS 256u
#define FIXED_TYPE 10u
#define NEW_TYPE 2u
#define FIX(n) (UINT32_C(01200000000) + (n))
#define NIL UINT32_C(0600000000)
#define TRUE_WORD UINT32_C(0600000005)
/* Region bits 14-23 but the representation: map status 3 at 20-22, meta
 * bits 19 and 18 set (neither oldspace nor extra PDL), as a world has. */
#define META_BITS (UINT32_C(01360) << 14)
#define STRUCTURE_BITS (LM_REGION_REPRESENTATION_TYPE_STRUCTURE << \
    LM_REGION_REPRESENTATION_TYPE_POS)

/*
 * Phase 5's world (B12-B16). The dynamic region, area and region 32,
 * holds the FEF in its first page (band block 9) and the free pointer in
 * its second (band block 10); the function cell and the stack group lie
 * in its third and fourth, past the free pointer, so PAGE's base blocks
 * hold them, as they hold AREA-REGION-LIST's page and the PDL arrays'.
 */
#define DYN LM_DYNAMIC_ORIGIN
#define CONS_AREA 32u
#define CONS_FREE 300u                    /* region 32's free pointer */
#define FEF_ADDR (DYN + 0100u)
#define FEF_PC 040u
#define FCELL (DYN + 2u * 256u + 040u)
#define SG_ADDR (DYN + 3u * 256u + 0100u)
#define RPDL_HEADER 0634003u              /* long: origin + 2 */
#define RPDL_LENGTH 2000u
#define RPDL_LIMIT 1500u
#define SPDL_HEADER 0674003u              /* short: origin + 1 */
#define SPDL_LENGTH 600u
#define SPDL_LIMIT 2000u
/* %DISK-RUN-LIGHT: a word of TV memory, at the start of the X-bus I/O space. */
#define RUN_LIGHT (UINT32_C(16515072) + 0100u)

static uint8_t disk[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];
static uint32_t slots[PACK_BLOCKS];
static uint8_t overlay[16][LM_DISK_BLOCK_BYTES];
static lm_boot_info_t info;
static lm_t vm;

#define AREA_ROW(name, origin, words) {origin, words},
static const struct { uint32_t origin, words; } areas[LM_FIXED_AREA_COUNT] = {
	LM_FIXED_AREAS(AREA_ROW)
};
#undef AREA_ROW

static int
disk_read(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	(void)ctx;
	if ((uint64_t)block + count > DISK_BLOCKS)
		return 1;
	memcpy(dst, disk[block], (size_t)count * LM_DISK_BLOCK_BYTES);
	return 0;
}

static const lm_disk_t base = { .read = disk_read, .blocks = DISK_BLOCKS };

static void
put(uint32_t block, uint32_t w, uint32_t v)
{
	uint8_t *p = disk[block] + 4u * w;

	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static uint32_t
get(const uint8_t *block, uint32_t w)
{
	const uint8_t *p = block + 4u * w;

	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

/* Label word w: word w % 256 of label block 0, 2 or 4 (disk.json). */
#define LABEL_BLOCK(b) b,
static const uint32_t label_blocks[] = { LM_DISK_LABEL_BLOCKS(LABEL_BLOCK) };
#undef LABEL_BLOCK

static void
label_word(uint32_t w, uint32_t v)
{
	put(label_blocks[w / LM_DISK_BLOCK_WORDS], w % LM_DISK_BLOCK_WORDS, v);
}

static uint32_t
chars(const char *s)
{
	return (uint32_t)(uint8_t)s[0] | (uint32_t)(uint8_t)s[1] << 8 |
	    (uint32_t)(uint8_t)s[2] << 16 | (uint32_t)(uint8_t)s[3] << 24;
}

static void
partition(uint32_t i, const char *name, uint32_t start, uint32_t size)
{
	uint32_t w = LM_DISK_PARTITION_FIRST_WORD + 3u * i;

	label_word(w + LM_DISK_PARTITION_NAME_OFFSET, chars(name));
	label_word(w + LM_DISK_PARTITION_START_OFFSET, start);
	label_word(w + LM_DISK_PARTITION_SIZE_OFFSET, size);
}

static void
build_label(void)
{
	label_word(LM_DISK_LABEL_CHECK_WORD, chars("LABL"));
	label_word(LM_DISK_LABEL_VERSION_WORD, 1);
	label_word(LM_DISK_LABEL_CYLINDERS_WORD, 815);
	label_word(LM_DISK_LABEL_HEADS_WORD, 19);
	label_word(LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD, 17);
	label_word(LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD, 323);
	label_word(LM_DISK_LABEL_CURRENT_MICROLOAD_WORD, chars("MCR1"));
	label_word(LM_DISK_LABEL_CURRENT_BAND_WORD, chars("LOD1"));
	label_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, 3);
	label_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, 3);
	partition(0, "MCR1", MCR_START, MCR_SIZE);
	partition(1, "LOD1", BAND_START, BAND_SIZE);
	partition(2, "PAGE", PAGE_START, PAGE_SIZE_BLOCKS);
}

/* The A/M image's word i: distinct, below the frame count where a scan
 * pointer reads it. */
static uint32_t
am_value(uint32_t i)
{
	switch (i) {
	case LM_AM_A_VERSION: return FIX(LM_MICROCODE_VERSION);
	case LM_AM_A_V_NIL: return NIL;
	case LM_AM_A_V_TRUE: return TRUE_WORD;
	case LM_AM_A_FINDCORE_SCAN_POINTER:
	case LM_AM_A_AGING_SCAN_POINTER:
	case LM_AM_M_METER_ENABLES: return 0;   /* the pager stops on metering (U2) */
	case LM_AM_A_DISK_RUN_LIGHT: return RUN_LIGHT;
	default: return UINT32_C(0x14000000) | i;
	}
}

#define ML_AM_DATA 20u   /* the A/M data's first word */

static void
ml(uint32_t w, uint32_t v)
{
	put(MCR_START + w / LM_DISK_BLOCK_WORDS, w % LM_DISK_BLOCK_WORDS, v);
}

static void
build_microload(void)
{
	static const uint32_t head[] = {
		1, 0, 2, 0, 0, 0, 0,       /* I-memory: 2 64-bit words */
		2, 0, 3, 0, 0, 0,          /* D-memory: 3 words */
		3, 4, ML_MAIN_BLOCK, 01400, /* main memory: 4 blocks to 1400 */
		4, 0, 1024,                /* A/M memory */
	};

	for (uint32_t w = 0; w < sizeof(head) / sizeof(head[0]); w++)
		ml(w, head[w]);
	for (uint32_t i = 0; i < 1024; i++)
		ml(ML_AM_DATA + i, am_value(i));
	for (uint32_t b = 0; b < 4; b++)
		for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
			put(MCR_START + ML_MAIN_BLOCK + b, w,
			    UINT32_C(0xd0000000) | b << 8 | w);
}

/* Band block b's distinct contents, for the pages the tables do not fix. */
static void
fill_band_block(uint32_t b)
{
	for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		put(BAND_START + b, w, UINT32_C(0xb0000000) | b << 8 | w);
}

static void
region(uint32_t r, uint32_t origin, uint32_t length, uint32_t type,
    uint32_t free_pointer)
{
	put(BAND_START + 3, r, origin);
	put(BAND_START + 4, r, length);
	put(BAND_START + 5, r, type << LM_BAND_SPACE_TYPE_POSITION | META_BITS);
	put(BAND_START + 6, r, free_pointer);
}

static void
build_band(void)
{
	uint32_t sc = BAND_START + 1;

	for (uint32_t b = 0; b < BAND_BLOCKS; b++)
		fill_band_block(b);
	for (uint32_t b = 3; b < 7; b++)
		for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
			put(BAND_START + b, w, 0);
	for (uint32_t w = 0; w < 32; w++)
		put(sc, w, 0);
	put(sc, LM_BAND_ORIGIN_POINTER_WORD, LM_AREA_ORIGIN_REGION_ORIGIN);
	put(sc, LM_BAND_VALID_SIZE_WORD, BAND_BLOCKS << 8);
	put(sc, LM_BAND_FORMAT_WORD, LM_BAND_LAYOUT_REGIONWISE);
	put(sc, LM_SYS_COM_WIRED_SIZE, FIX(WIRED * LM_PAGE_SIZE));
	put(sc, LM_BAND_DESIRED_MICROCODE_VERSION_WORD, LM_MICROCODE_VERSION);
	put(sc, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD, HIGHEST_PAGE << 8);
	for (uint32_t r = 0; r < LM_FIXED_AREA_COUNT; r++)
		region(r, areas[r].origin, areas[r].words, FIXED_TYPE, 0);
	for (uint32_t r = 0; r < 3; r++)
		region(r, areas[r].origin, areas[r].words, FIXED_TYPE, 256);
	for (uint32_t r = 4; r < 8; r++)
		region(r, areas[r].origin, areas[r].words, FIXED_TYPE, 256);
	region(10, areas[10].origin, areas[10].words, FIXED_TYPE, 256);
	region(31, areas[31].origin, areas[31].words, FIXED_TYPE, 100);
	region(32, LM_DYNAMIC_ORIGIN, 1024, NEW_TYPE, CONS_FREE);
	put(BAND_START + 5, 32, NEW_TYPE << LM_BAND_SPACE_TYPE_POSITION |
	    META_BITS | STRUCTURE_BITS);
	/* The address-space map: fixed areas by origin, quantum 18 region 32. */
	for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		put(BAND_START + 7, w, 0);
	put(BAND_START + 7, DYN / LM_ADDRESS_SPACE_QUANTUM_SIZE / 4u,
	    CONS_AREA << 8u * (DYN / LM_ADDRESS_SPACE_QUANTUM_SIZE % 4u));
	/* B12: the scratch-pad words (frame 2 is virtual 1000-1377). */
	put(BAND_START + 2, 0, lm_q_make(LM_CDR_NORMAL, LM_DTP_LOCATIVE, FCELL));
	put(BAND_START + 2, 1, NIL);
	put(BAND_START + 2, 2, NIL);
	put(BAND_START + 2, 3, lm_q_make(LM_CDR_NORMAL, LM_DTP_STACK_GROUP,
	    SG_ADDR));
	put(BAND_START + 2, 4, FIX(0));
	put(BAND_START + 2, 021, lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, CONS_AREA));
	put(BAND_START + 2, 031, lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 7));
	/* B16: the FEF's header, its PC in the low bits. */
	put(BAND_START + 9, FEF_ADDR % 256u, lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_HEADER, LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS |
	    FEF_PC));
}

/* Word va of PAGE's base block for its page. */
static void
put_page(uint32_t va, uint32_t v)
{
	put(PAGE_START + va / 256u, va % 256u, v);
}

static void
build_page_objects(void)
{
	/* B13: the function cell. */
	put_page(FCELL, lm_q_make(LM_CDR_NORMAL, LM_DTP_FEF_POINTER, FEF_ADDR));
	/* B14: the leader (word i at the stack group - 2 - i) and the two
	 * PDL arrays' headers. */
	put_page(SG_ADDR - 3u, lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_POINTER,
	    RPDL_HEADER));
	put_page(SG_ADDR - 4u, FIX(RPDL_LIMIT));
	put_page(SG_ADDR - 5u, lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_POINTER,
	    SPDL_HEADER));
	put_page(SG_ADDR - 6u, FIX(SPDL_LIMIT));
	put_page(RPDL_HEADER, lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_HEADER,
	    1u << LM_ARRAY_NUMBER_DIMENSIONS_POS | LM_ARRAY_LONG_LENGTH_FLAG));
	put_page(RPDL_HEADER + 1u, FIX(RPDL_LENGTH));
	put_page(SPDL_HEADER, lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_HEADER,
	    1u << LM_ARRAY_NUMBER_DIMENSIONS_POS | SPDL_LENGTH));
	/* B15: AREA-REGION-LIST[32] names region 32. */
	put_page(LM_AREA_ORIGIN_AREA_REGION_LIST + CONS_AREA, FIX(CONS_AREA));
}

static void
build_page(void)
{
	for (uint32_t b = 0; b < PAGE_SIZE_BLOCKS; b++)
		for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
			put(PAGE_START + b, w, UINT32_C(0xc0000000) | b << 8 |
			    (w & 0xffu));
}

static void
build_disk(void)
{
	memset(disk, 0, sizeof(disk));
	build_label();
	build_microload();
	build_band();
	build_page();
	build_page_objects();
}

static lm_boot_config_t
config(void)
{
	return (lm_boot_config_t){
		.base = &base, .slots = slots, .slot_count = PACK_BLOCKS,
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
	build_disk();
	boot_ok();
	/* B4: frames 0-2 are the band's low pages. */
	LM_CHECK(phys(0) == get(disk[BAND_START], 0));
	LM_CHECK(phys(2 * 256 + 7) == get(disk[BAND_START + 2], 7));
	/* B2: frames 3-6 are the main-memory section but word 3377. */
	LM_CHECK(phys(3 * 256) == UINT32_C(0xd0000000));
	LM_CHECK(phys(6 * 256 + 254) == (UINT32_C(0xd0000300) | 254));
	LM_CHECK(phys(03377) == UINT32_C(037777777777));
	/* B6 after B5: frames 7-10 and 171 hold the band's pages, through
	 * PAGE. */
	LM_CHECK(phys(7 * 256 + 4) == LM_AREA_ORIGIN_REGION_ORIGIN);
	LM_CHECK(phys(ASM_PAGE * 256 + 4) == get(disk[BAND_START + 7], 4));
	/* Frame 172, the first not wired, is the first page-in's (B13). */
	LM_CHECK(phys(WIRED * 256) == get(disk[PAGE_START + FCELL / 256u], 0));
}

LM_TEST(boot_writes_block_1_and_the_band_pages_into_page)
{
	uint8_t b[LM_DISK_BLOCK_BYTES];

	build_disk();
	boot_ok();
	/* B3 and B5: one write each, nothing else. */
	LM_CHECK(lm_disk_write_generation() == 1 + 8);
	LM_CHECK(lm_disk_read_block(1, b) && get(b, 0) == 0 && get(b, 255) == 0);
	LM_CHECK(lm_disk_read_block(PAGE_START + INIT_LIST_PAGE, b) &&
	    get(b, 3) == get(disk[BAND_START + 8], 3));
	LM_CHECK(lm_disk_read_block(PAGE_START + DYNAMIC_PAGE + 1, b) &&
	    get(b, 5) == get(disk[BAND_START + 10], 5));
	/* Pages past a free pointer keep the base disk's contents. */
	LM_CHECK(lm_disk_find_overlay(PAGE_START + DYNAMIC_PAGE + 2) == NULL);
	LM_CHECK(lm_disk_find_overlay(PAGE_START + 0) == NULL);
	LM_CHECK(lm_disk_find_overlay(PAGE_START + 1) == NULL);
}

LM_TEST(boot_b7_writes_the_memory_and_table_sizes)
{
	build_disk();
	boot_ok();
	LM_CHECK(phys(0400 + LM_SYS_COM_MEMORY_SIZE) == UINT32_C(01210000000));
	LM_CHECK(phys(0400 + LM_SYS_COM_PAGE_TABLE_SIZE) ==
	    UINT32_C(01200100000));
}

/* B8 against the contract's hand-computed values for 8192 frames. */
LM_TEST(boot_b8_builds_the_page_hash_table_and_physical_page_data)
{
	const uint32_t t = 05400, p = 0105400;

	build_disk();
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

	build_disk();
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
	LM_CHECK(a[LM_AM_M_METER_ENABLES] == am_value(LM_AM_M_METER_ENABLES));
	LM_CHECK(a[0216] == am_value(0216));
	LM_CHECK(a[LM_AM_A_DISK_PAGE_READ_APPENDS] ==
	    am_value(LM_AM_A_DISK_PAGE_READ_APPENDS));
	/* Words outside both sets are not held. */
	LM_CHECK(a[LM_AM_A_V_NIL] == 0);
	LM_CHECK(a[LM_AM_A_FINDCORE_SCAN_POINTER] == 0);
}

LM_TEST(boot_phase4_sets_mach_and_facts)
{
	const lm_state_t *s = &vm.state;

	build_disk();
	boot_ok();
	LM_CHECK(s->next_tick == LM_STATE_TICK_US);
	LM_CHECK(s->lcons_cache[0] == 0 &&
	    s->lcons_cache[4] == am_value(LM_AM_A_LCONS_CACHE_AREA + 4));
	LM_CHECK(s->scav[0] == am_value(LM_AM_A_SCAV_PTR) && s->scav[1] == 0);
	LM_CHECK(s->trap_ap_level == am_value(LM_AM_A_TRAP_AP_LEVEL));
	LM_CHECK(s->tv_clock_counter == am_value(LM_AM_A_TV_CLOCK_COUNTER));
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

	build_disk();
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
	build_disk();
	put(BAND_START + 2, 3, NIL);   /* A-QISTKG */
	expect_phase5_refusal("B14: A-QISTKG is not a DTP-STACK-GROUP");
	build_disk();
	put_page(RPDL_HEADER, FIX(0));
	expect_phase5_refusal("B14: a PDL array's header");
	build_disk();
	put_page(FCELL, FIX(0));
	expect_phase5_refusal("B16: A-INITIAL-FEF is not a DTP-FEF-POINTER");
}

LM_TEST(boot_refuses_pdls_that_do_not_hold_the_first_frame)
{
	build_disk();
	put_page(SG_ADDR - 4u, FIX(2));   /* the regular PDL's limit */
	expect_phase5_refusal("B16: the first frame does not fit");
	build_disk();
	put_page(SG_ADDR - 6u, FIX(LM_PAGED_LIMIT));
	put_page(SPDL_HEADER, lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_HEADER,
	    1u << LM_ARRAY_NUMBER_DIMENSIONS_POS | LM_ARRAY_LONG_LENGTH_FLAG));
	put_page(SPDL_HEADER + 1u, FIX(LM_PAGED_LIMIT));
	expect_phase5_refusal("B14: a PDL runs past the paged space");
}

static lm_q_t
virt(lm_vaddr_t va)
{
	lm_q_t q = 0xdeadbeefu;

	LM_CHECK(lm_mem_read(va, &q) == LM_MEM_OK);
	return q;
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

	build_disk();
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
	 * smaller of length and leader limit. */
	LM_CHECK(vm.pdl_origin == o && vm.pdl_limit == o + RPDL_LIMIT);
	LM_CHECK(vm.special_pdl_origin == so &&
	    vm.special_pdl_limit == so + SPDL_LENGTH);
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
	    am_value(LM_AM_A_CONS_WORK_DONE) + 8u);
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
	    am_value(LM_AM_A_DISK_PAGE_READ_COUNT) + 7u);
	LM_CHECK(a[LM_AM_A_DISK_PAGE_READ_OP_COUNT] ==
	    am_value(LM_AM_A_DISK_PAGE_READ_OP_COUNT) + 7u);
	LM_CHECK(lm_tv_memory()[RUN_LIGHT - UINT32_C(16515072) + 2u] ==
	    UINT32_C(037777777777));
	LM_CHECK(lm_tv_memory()[RUN_LIGHT - UINT32_C(16515072)] == 0);
	/* The A-memory window and the devices hold vm for the run. */
	LM_CHECK(lm_run(&vm, 0) == LM_STOP_BUDGET);
}

LM_TEST(boot_refuses_any_frame_count_but_8192)
{
	lm_boot_config_t c = config();

	build_disk();
	c.frames = 4096;
	LM_CHECK(!boot_with(c));
	LM_CHECK(vm.state.stop.reason == LM_STOP_FAULT &&
	    vm.state.stop.address == 4096);
}

LM_TEST(boot_refuses_a_label_the_reader_rejects)
{
	build_disk();
	label_word(LM_DISK_LABEL_CHECK_WORD, chars("LABX"));
	expect_refusal("B1: the disk label");
}

LM_TEST(boot_refuses_missing_partitions)
{
	build_disk();
	partition(2, "PAGX", PAGE_START, PAGE_SIZE_BLOCKS);
	expect_refusal("B1: the label has no PAGE");
	build_disk();
	label_word(LM_DISK_LABEL_CURRENT_BAND_WORD, chars("LOD9"));
	expect_refusal("B1: the label's current band");
	build_disk();
	label_word(LM_DISK_LABEL_CURRENT_MICROLOAD_WORD, chars("MCR9"));
	expect_refusal("B1: the label's current microload");
}

LM_TEST(boot_refuses_a_band_name_that_is_not_printable)
{
	build_disk();
	label_word(LM_DISK_LABEL_CURRENT_BAND_WORD, chars("LO\001" "1"));
	partition(1, "LO\001" "1", BAND_START, BAND_SIZE);
	expect_refusal("B1: the band's name is not printable");
}

LM_TEST(boot_refuses_page_overlapping_the_band)
{
	build_disk();
	partition(2, "PAGE", BAND_START + 5, PAGE_SIZE_BLOCKS);
	expect_refusal("section 2: PAGE overlaps");
}

LM_TEST(boot_refuses_microload_sections_the_prom_stops_on)
{
	build_disk();
	ml(7, 5);
	expect_refusal("B2: an unknown microload section type");
	build_disk();
	ml(1, 1u << 14);
	expect_refusal("B2: an I-memory section fails");
	build_disk();
	ml(18, 1);
	expect_refusal("B2: the A/M-memory section is not start 0");
	build_disk();
	ml(18, 1024);
	expect_refusal("B2: the A/M-memory section's start fails");
	build_disk();
	ml(14, 3);
	expect_refusal("B2: the main-memory section is not 4 blocks");
	build_disk();
	ml(13, 2);   /* the main-memory section becomes a D-memory one */
	expect_refusal("B2:");
}

LM_TEST(boot_refuses_a_microload_without_main_memory)
{
	build_disk();
	ml(0, 4);
	ml(1, 0);
	ml(2, 1024);
	for (uint32_t i = 0; i < 1024; i++)
		ml(3 + i, am_value(i));
	expect_refusal("B2: the microload has no main-memory section");
}

LM_TEST(boot_refuses_other_microcode_versions)
{
	build_disk();
	ml(ML_AM_DATA + LM_AM_A_VERSION, FIX(322));
	expect_refusal("B2: the microload's A-VERSION");
	build_disk();
	put(BAND_START + 1, LM_BAND_DESIRED_MICROCODE_VERSION_WORD, 322);
	expect_refusal("B2: the band's desired microcode version");
}

LM_TEST(boot_refuses_incremental_and_stops_at_page_image_bands)
{
	build_disk();
	put(BAND_START + 1, LM_BAND_FORMAT_WORD, LM_BAND_LAYOUT_INCREMENTAL);
	expect_refusal("B4: an incremental band");
	build_disk();
	put(BAND_START + 1, LM_BAND_FORMAT_WORD, 0);
	LM_CHECK(!boot_with(config()));
	LM_CHECK(vm.state.stop.reason == LM_STOP_UNIMPLEMENTED);
}

LM_TEST(boot_refuses_a_wired_size_other_than_region_gc_pointer)
{
	build_disk();
	put(BAND_START + 1, LM_SYS_COM_WIRED_SIZE, FIX(171 * LM_PAGE_SIZE));
	expect_refusal("B6: the wired size does not end");
	build_disk();
	put(BAND_START + 1, LM_SYS_COM_WIRED_SIZE, FIX(WIRED * LM_PAGE_SIZE + 1));
	expect_refusal("B6: the wired size is not a whole number");
}

LM_TEST(boot_refuses_fixed_areas_off_the_layout)
{
	build_disk();
	region(19, areas[19].origin + 256, areas[19].words - 256, FIXED_TYPE, 0);
	expect_refusal("B9: a fixed area's origin");
	build_disk();
	/* INIT-LIST-AREA a quantum longer, the dynamic region freed. */
	region(31, areas[31].origin, areas[31].words + 0x4000, FIXED_TYPE, 100);
	region(32, 0, 0, 0, 0);
	put(BAND_START + 1, LM_BAND_VALID_SIZE_WORD, (BAND_BLOCKS - 2) << 8);
	put(BAND_START + 1, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD,
	    ((areas[31].origin + areas[31].words + 0x4000) / 256) << 8);
	expect_refusal("B9: A-V-FIRST-UNFIXED-AREA");
}

LM_TEST(boot_refuses_a_region_ending_past_page)
{
	build_disk();
	partition(2, "PAGE", PAGE_START, DYNAMIC_PAGE + 2);
	expect_refusal("B5: a region ends at or past");
}

LM_TEST(boot_refuses_an_aging_scan_without_a_findcore_scan)
{
	build_disk();
	ml(ML_AM_DATA + LM_AM_A_AGING_SCAN_POINTER, 5);
	expect_refusal("phase 4: the aging scan");
}

LM_TEST(boot_refusal_leaves_nothing_attached)
{
	build_disk();
	ml(7, 5);
	expect_refusal("B2:");
	LM_CHECK(lm_disk_write_generation() == 0);
	LM_CHECK(lm_tv_memory() == NULL);
}
