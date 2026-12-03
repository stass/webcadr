/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The synthetic disk lm_boot boots in the unit tests (boot_disk.h). */

#include "boot_disk.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lm/interp_layout.h"
#include "lm/state_layout.h"
#include "lm/word.h"

uint8_t boot_disk[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];

#define AREA_ROW(name, origin, words) {origin, words},
const boot_disk_area_t boot_disk_areas[LM_FIXED_AREA_COUNT] = {
	LM_FIXED_AREAS(AREA_ROW)
};
#undef AREA_ROW

static int
disk_read(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	(void)ctx;
	if ((uint64_t)block + count > DISK_BLOCKS)
		return 1;
	memcpy(dst, boot_disk[block], (size_t)count * LM_DISK_BLOCK_BYTES);
	return 0;
}

const lm_disk_t boot_disk_base = {.read = disk_read, .blocks = DISK_BLOCKS};

void
boot_disk_put(uint32_t block, uint32_t w, uint32_t v)
{
	uint8_t *p = boot_disk[block] + 4u * w;

	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

uint32_t
boot_disk_get(const uint8_t *block, uint32_t w)
{
	const uint8_t *p = block + 4u * w;

	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

#define LABEL_BLOCK(b) b,
static const uint32_t label_blocks[] = { LM_DISK_LABEL_BLOCKS(LABEL_BLOCK) };
#undef LABEL_BLOCK

void
boot_disk_label_word(uint32_t w, uint32_t v)
{
	boot_disk_put(label_blocks[w / LM_DISK_BLOCK_WORDS],
	    w % LM_DISK_BLOCK_WORDS, v);
}

uint32_t
boot_disk_chars(const char *s)
{
	return (uint32_t)(uint8_t)s[0] | (uint32_t)(uint8_t)s[1] << 8 |
	    (uint32_t)(uint8_t)s[2] << 16 | (uint32_t)(uint8_t)s[3] << 24;
}

void
boot_disk_partition(uint32_t i, const char *name, uint32_t start,
    uint32_t size)
{
	uint32_t w = LM_DISK_PARTITION_FIRST_WORD + 3u * i;

	boot_disk_label_word(w + LM_DISK_PARTITION_NAME_OFFSET,
	    boot_disk_chars(name));
	boot_disk_label_word(w + LM_DISK_PARTITION_START_OFFSET, start);
	boot_disk_label_word(w + LM_DISK_PARTITION_SIZE_OFFSET, size);
}

static void
build_label(void)
{
	boot_disk_label_word(LM_DISK_LABEL_CHECK_WORD, boot_disk_chars("LABL"));
	boot_disk_label_word(LM_DISK_LABEL_VERSION_WORD, 1);
	boot_disk_label_word(LM_DISK_LABEL_CYLINDERS_WORD, 815);
	boot_disk_label_word(LM_DISK_LABEL_HEADS_WORD, 19);
	boot_disk_label_word(LM_DISK_LABEL_BLOCKS_PER_TRACK_WORD, 17);
	boot_disk_label_word(LM_DISK_LABEL_BLOCKS_PER_CYLINDER_WORD, 323);
	boot_disk_label_word(LM_DISK_LABEL_CURRENT_MICROLOAD_WORD,
	    boot_disk_chars("MCR1"));
	boot_disk_label_word(LM_DISK_LABEL_CURRENT_BAND_WORD,
	    boot_disk_chars("LOD1"));
	boot_disk_label_word(LM_DISK_LABEL_PARTITION_COUNT_WORD, 3);
	boot_disk_label_word(LM_DISK_LABEL_WORDS_PER_PARTITION_WORD, 3);
	boot_disk_partition(0, "MCR1", MCR_START, MCR_SIZE);
	boot_disk_partition(1, "LOD1", BAND_START, BAND_SIZE);
	boot_disk_partition(2, "PAGE", PAGE_START, PAGE_SIZE_BLOCKS);
}

/*
 * Distinct, below the frame count where a scan pointer reads it, and the
 * values lm_load requires where it checks one (lm/load.h), so a booted
 * machine's saved image loads.
 */
uint32_t
boot_disk_am_value(uint32_t i)
{
	switch (i) {
	case LM_AM_A_VERSION: return FIX(LM_MICROCODE_VERSION);
	case LM_AM_A_V_NIL: return NIL;
	case LM_AM_A_V_TRUE: return TRUE_WORD;
	case LM_AM_A_FINDCORE_SCAN_POINTER:
	case LM_AM_A_AGING_SCAN_POINTER:
	case LM_AM_M_METER_ENABLES: return 0;   /* the pager stops on metering (U2) */
	case LM_AM_A_DISK_RUN_LIGHT: return RUN_LIGHT;
	case LM_AM_A_LOWEST_DIRECT_VIRTUAL_ADDRESS: return LM_PAGED_LIMIT;
	case LM_AM_A_CHAOS_TRANSMIT_RETRY_COUNT:
	case LM_AM_A_CHAOS_TRANSMIT_ABORTED: return 0;
	default: return UINT32_C(0x14000000) | i;
	}
}

void
boot_disk_ml(uint32_t w, uint32_t v)
{
	boot_disk_put(MCR_START + w / LM_DISK_BLOCK_WORDS,
	    w % LM_DISK_BLOCK_WORDS, v);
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
		boot_disk_ml(w, head[w]);
	for (uint32_t i = 0; i < 1024; i++)
		boot_disk_ml(ML_AM_DATA + i, boot_disk_am_value(i));
	for (uint32_t b = 0; b < 4; b++)
		for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
			boot_disk_put(MCR_START + ML_MAIN_BLOCK + b, w,
			    UINT32_C(0xd0000000) | b << 8 | w);
}

/* Band block b's distinct contents, for the pages the tables do not fix. */
static void
fill_band_block(uint32_t b)
{
	for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		boot_disk_put(BAND_START + b, w, UINT32_C(0xb0000000) | b << 8 | w);
}


void
boot_disk_region(uint32_t r, uint32_t origin, uint32_t length, uint32_t type,
    uint32_t free_pointer)
{
	boot_disk_put(BAND_START + 3, r, origin);
	boot_disk_put(BAND_START + 4, r, length);
	boot_disk_put(BAND_START + 5, r,
	    type << LM_BAND_SPACE_TYPE_POSITION | META_BITS);
	boot_disk_put(BAND_START + 6, r, free_pointer);
}

/* A fixed area's region r, with free pointer `free`. */
static void
fixed_region(uint32_t r, uint32_t free)
{
	boot_disk_region(r, boot_disk_areas[r].origin, boot_disk_areas[r].words,
	    FIXED_TYPE, free);
}

static void
build_band(void)
{
	uint32_t sc = BAND_START + 1;

	for (uint32_t b = 0; b < BAND_BLOCKS; b++)
		fill_band_block(b);
	for (uint32_t b = 3; b < 7; b++)
		for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
			boot_disk_put(BAND_START + b, w, 0);
	for (uint32_t w = 0; w < 32; w++)
		boot_disk_put(sc, w, 0);
	boot_disk_put(sc, LM_BAND_ORIGIN_POINTER_WORD,
	    LM_AREA_ORIGIN_REGION_ORIGIN);
	boot_disk_put(sc, LM_BAND_VALID_SIZE_WORD, BAND_BLOCKS << 8);
	boot_disk_put(sc, LM_BAND_FORMAT_WORD, LM_BAND_LAYOUT_REGIONWISE);
	boot_disk_put(sc, LM_SYS_COM_WIRED_SIZE, FIX(WIRED * LM_PAGE_SIZE));
	boot_disk_put(sc, LM_BAND_DESIRED_MICROCODE_VERSION_WORD,
	    LM_MICROCODE_VERSION);
	boot_disk_put(sc, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD,
	    HIGHEST_PAGE << 8);
	for (uint32_t r = 0; r < LM_FIXED_AREA_COUNT; r++)
		fixed_region(r, 0);
	for (uint32_t r = 0; r < 3; r++)
		fixed_region(r, 256);
	for (uint32_t r = 4; r < 8; r++)
		fixed_region(r, 256);
	fixed_region(10, 256);
	fixed_region(31, 100);
	boot_disk_region(32, LM_DYNAMIC_ORIGIN, 1024, NEW_TYPE, CONS_FREE);
	boot_disk_put(BAND_START + 5, 32, NEW_TYPE << LM_BAND_SPACE_TYPE_POSITION |
	    META_BITS | STRUCTURE_BITS);
	/* The address-space map: fixed areas by origin, quantum 18 region 32. */
	for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
		boot_disk_put(BAND_START + 7, w, 0);
	boot_disk_put(BAND_START + 7, DYN / LM_ADDRESS_SPACE_QUANTUM_SIZE / 4u,
	    CONS_AREA << 8u * (DYN / LM_ADDRESS_SPACE_QUANTUM_SIZE % 4u));
	/* B12: the scratch-pad words (frame 2 is virtual 1000-1377). */
	boot_disk_put(BAND_START + 2, 0,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_LOCATIVE, FCELL));
	boot_disk_put(BAND_START + 2, 1, NIL);
	boot_disk_put(BAND_START + 2, 2, NIL);
	boot_disk_put(BAND_START + 2, 3,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_STACK_GROUP, SG_ADDR));
	boot_disk_put(BAND_START + 2, 4, FIX(0));
	boot_disk_put(BAND_START + 2, 021,
	    lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, CONS_AREA));
	boot_disk_put(BAND_START + 2, 031, lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 7));
	/* B16: the FEF's header, its PC in the low bits. */
	boot_disk_put(BAND_START + 9, FEF_ADDR % 256u, lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_HEADER, LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS |
	    FEF_PC));
}

void
boot_disk_put_page(uint32_t va, uint32_t v)
{
	boot_disk_put(PAGE_START + va / 256u, va % 256u, v);
}

static void
build_page_objects(void)
{
	/* B13: the function cell. */
	boot_disk_put_page(FCELL,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_FEF_POINTER, FEF_ADDR));
	/* B14: the leader (word i at the stack group - 2 - i) and the two
	 * PDL arrays' headers. */
	boot_disk_put_page(SG_ADDR - 3u,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_POINTER, RPDL_HEADER));
	boot_disk_put_page(SG_ADDR - 4u, FIX(RPDL_LIMIT));
	boot_disk_put_page(SG_ADDR - 5u,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_ARRAY_POINTER, SPDL_HEADER));
	boot_disk_put_page(SG_ADDR - 6u, FIX(SPDL_LIMIT));
	boot_disk_put_page(RPDL_HEADER, lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_ARRAY_HEADER,
	    1u << LM_ARRAY_NUMBER_DIMENSIONS_POS | LM_ARRAY_LONG_LENGTH_FLAG));
	boot_disk_put_page(RPDL_HEADER + 1u, FIX(RPDL_LENGTH));
	boot_disk_put_page(SPDL_HEADER, lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_ARRAY_HEADER, 1u << LM_ARRAY_NUMBER_DIMENSIONS_POS |
	    SPDL_LENGTH));
	/* B15: AREA-REGION-LIST[32] names region 32. */
	boot_disk_put_page(LM_AREA_ORIGIN_AREA_REGION_LIST + CONS_AREA,
	    FIX(CONS_AREA));
}

static void
build_page(void)
{
	for (uint32_t b = 0; b < PAGE_SIZE_BLOCKS; b++)
		for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
			boot_disk_put(PAGE_START + b, w,
			    UINT32_C(0xc0000000) | b << 8 | (w & 0xffu));
}

void
boot_disk_build(void)
{
	memset(boot_disk, 0, sizeof(boot_disk));
	build_label();
	build_microload();
	build_band();
	build_page();
	build_page_objects();
}
