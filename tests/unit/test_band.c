/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The band decoder on synthetic bands built here, laid out as
 * docs/band-format.md describes; no byte comes from a release image. The
 * label is built in memory with one partition, so the disk holds only the
 * band. Every band block is first filled with a pattern unique to it, so
 * the sink can check that each page carries the block the layout names.
 */

#include <stdint.h>
#include <string.h>

#include "lm/address_layout.h"
#include "lm/band.h"
#include "lm_test.h"

#define DISK_BLOCKS 96u
#define PART_START 5u     /* not 0, so a missing partition offset shows */
#define PART_SIZE 64u
#define PAGE_ADDRESS(page) ((uint32_t)(page) << LM_BAND_PAGE_FIELD_POSITION)
#define MAX_SEEN 128u

/* The region tables: 256 regions, one table per page from page 7. */
#define REGIONS 256u
#define ORIGIN_TABLE PAGE_ADDRESS(LM_BAND_TABLE_WINDOW_FIRST_PAGE)

/* Space types (the disk table's band.space_type.kinds). */
#define FREE 0u
#define NEW 2u
#define STATIC 9u
#define FIXED 10u
#define COPY 12u

typedef struct test_region {
	uint32_t first_page;
	uint32_t length_pages;
	uint32_t space_type;
	uint32_t free_pointer; /* words */
} test_region_t;

/*
 * A regionwise band of PART_SIZE blocks, regions 0-11 live or free as
 * listed and the rest free. It consumes 14 blocks: low pages 0-2 (blocks
 * 0-2), the four table pages 7-10 (blocks 3-6), region 8's pages 20-23
 * (blocks 7-10) and region 11's pages 50-52 (blocks 11-13).
 */
static const test_region_t regionwise_regions[] = {
	{ 0, 1, FIXED, 10 },
	{ 1, 1, FIXED, 27 },
	{ 2, 1, FIXED, 26 },
	{ 3, 4, FIXED, 0 },               /* the microcode area: no blocks */
	{ 7, 1, FIXED, 256 },             /* REGION-ORIGIN */
	{ 8, 1, FIXED, 256 },             /* REGION-LENGTH */
	{ 9, 1, FIXED, 256 },             /* REGION-BITS */
	{ 10, 1, FIXED, 256 },            /* REGION-FREE-POINTER */
	{ 20, 8, NEW, 3 * 256 + 5 },      /* 4 pages, the last partial */
	{ 30, 4, FREE, 1000 },            /* free: skipped */
	{ 40, 2, STATIC, 0 },             /* live, zero length used */
	{ 50, 3, COPY, 3 * 256 },         /* ends the band and the space */
};
#define REGIONWISE_BLOCKS 14u
#define REGIONWISE_HIGHEST 53u

typedef struct page_block {
	uint32_t page;
	uint32_t block;
} page_block_t;

static const page_block_t regionwise_walk[REGIONWISE_BLOCKS] = {
	{ 0, 0 }, { 1, 1 }, { 2, 2 }, { 7, 3 }, { 8, 4 }, { 9, 5 }, { 10, 6 },
	{ 20, 7 }, { 21, 8 }, { 22, 9 }, { 23, 10 }, { 50, 11 }, { 51, 12 },
	{ 52, 13 },
};

static uint8_t disk_bytes[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];
static uint32_t fail_block = UINT32_MAX;
static lm_disk_label_t label;

/* What the sink was handed: page numbers and the first word of each. */
static struct {
	uint32_t count;
	page_block_t seen[MAX_SEEN];
	bool log_fits;
	uint32_t refuse_at; /* refuse the page handed at this count */
} sink_log;

static int
disk_read(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	(void)ctx;
	for (uint32_t i = 0; i < count; i++) {
		if (block + i == fail_block || block + i >= DISK_BLOCKS)
			return -1;
		memcpy((uint8_t *)dst + (size_t)i * LM_DISK_BLOCK_BYTES,
		    disk_bytes[block + i], LM_DISK_BLOCK_BYTES);
	}
	return 0;
}

static uint32_t
get_word(uint32_t block, uint32_t w)
{
	const uint8_t *p = disk_bytes[PART_START + block] +
	    w * LM_DISK_BYTES_PER_WORD;

	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

/* Word `w` of band block `block`. */
static void
put_word(uint32_t block, uint32_t w, uint32_t v)
{
	uint8_t *p = disk_bytes[PART_START + block] + w * LM_DISK_BYTES_PER_WORD;

	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* Which band block a page was read from: the pattern's tag in word 255,
 * or the block whose words match for header and table blocks. */
static uint32_t
block_holding(const uint32_t *words)
{
	for (uint32_t b = 0; b < PART_SIZE; b++) {
		uint32_t w = 0;

		while (w < LM_DISK_BLOCK_WORDS && get_word(b, w) == words[w])
			w++;
		if (w == LM_DISK_BLOCK_WORDS)
			return b;
	}
	return UINT32_MAX;
}

static int
record_page(void *ctx, uint32_t page, const uint32_t *words)
{
	(void)ctx;
	if (sink_log.count == sink_log.refuse_at)
		return -1;
	if (sink_log.count < MAX_SEEN) {
		sink_log.seen[sink_log.count] = (page_block_t){ page,
			block_holding(words) };
	} else {
		sink_log.log_fits = false;
	}
	sink_log.count++;
	return 0;
}

static const lm_band_sink_t sink = { .page = record_page, .ctx = NULL };

static lm_disk_t
test_disk(void)
{
	return (lm_disk_t){ .read = disk_read, .ctx = NULL,
		.blocks = DISK_BLOCKS };
}

/* An empty disk whose label has one partition, the band. */
static void
reset(uint32_t part_size)
{
	memset(disk_bytes, 0, sizeof(disk_bytes));
	fail_block = UINT32_MAX;
	memset(&label, 0, sizeof(label));
	label.partition_count = 1;
	label.partitions[0].start = PART_START;
	label.partitions[0].size = part_size;
	label.partitions[0].overlaps = LM_DISK_NO_OVERLAP;
	memset(&sink_log, 0, sizeof(sink_log));
	sink_log.log_fits = true;
	sink_log.refuse_at = UINT32_MAX;
	/* Every word distinct across blocks. */
	for (uint32_t b = 0; b < part_size && PART_START + b < DISK_BLOCKS; b++) {
		for (uint32_t w = 0; w < LM_DISK_BLOCK_WORDS; w++)
			put_word(b, w, 0xb0000000u | b << 12 | w);
	}
}

static void
set_header(uint32_t format_word, uint32_t valid_size, uint32_t highest)
{
	uint32_t h = LM_BAND_HEADER_BLOCK;

	for (uint32_t w = 0; w < 32; w++)
		put_word(h, w, 0);
	put_word(h, LM_BAND_ORIGIN_POINTER_WORD, ORIGIN_TABLE);
	put_word(h, LM_BAND_VALID_SIZE_WORD, PAGE_ADDRESS(valid_size));
	put_word(h, LM_BAND_FORMAT_WORD, format_word);
	put_word(h, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD, PAGE_ADDRESS(highest));
}

/* Table `t` (0 origin, 1 length, 2 bits, 3 free pointer), entry `r`, in
 * a window whose first page is band block `window_block`. */
static void
set_entry(uint32_t window_block, uint32_t t, uint32_t r, uint32_t v)
{
	put_word(window_block + t, r, v);
}

static void
write_tables(uint32_t window_block, const test_region_t *regions,
    uint32_t count)
{
	for (uint32_t t = 0; t < 4; t++) {
		for (uint32_t r = 0; r < REGIONS; r++)
			set_entry(window_block, t, r, 0);
	}
	for (uint32_t r = 0; r < count; r++) {
		set_entry(window_block, 0, r, PAGE_ADDRESS(regions[r].first_page));
		set_entry(window_block, 1, r,
		    PAGE_ADDRESS(regions[r].length_pages));
		set_entry(window_block, 2, r,
		    regions[r].space_type << LM_BAND_SPACE_TYPE_POSITION);
		set_entry(window_block, 3, r, regions[r].free_pointer);
	}
}

#define REGIONWISE_WINDOW LM_BAND_LOW_PAGES

static void
regionwise_band(uint32_t part_size)
{
	reset(part_size);
	set_header(LM_BAND_LAYOUT_REGIONWISE, REGIONWISE_BLOCKS,
	    REGIONWISE_HIGHEST);
	write_tables(REGIONWISE_WINDOW, regionwise_regions,
	    sizeof(regionwise_regions) / sizeof(regionwise_regions[0]));
}

static lm_disk_error_t
decode(lm_band_info_t *info)
{
	lm_disk_t disk = test_disk();

	return lm_band_decode(&disk, &label, 0, sink, info);
}

LM_TEST(band_regionwise_walks_the_region_tables)
{
	lm_band_info_t info;

	regionwise_band(PART_SIZE);
	LM_CHECK(decode(&info) == LM_DISK_OK);
	LM_CHECK(info.layout == LM_BAND_REGIONWISE);
	LM_CHECK(info.blocks == REGIONWISE_BLOCKS);
	LM_CHECK(info.highest_virtual_page == REGIONWISE_HIGHEST);
	LM_CHECK(info.origin_table == ORIGIN_TABLE);
	LM_CHECK(info.regions == REGIONS);
	LM_CHECK(info.table_first_page == 7 && info.table_end_page == 11);
	/* Regions 0-8, 10 and 11; region 9 is free. */
	LM_CHECK(info.live_regions == 11);
	LM_CHECK(info.pages_by_space_type[FIXED] == 7);
	LM_CHECK(info.pages_by_space_type[NEW] == 4);
	LM_CHECK(info.pages_by_space_type[STATIC] == 0);
	LM_CHECK(info.pages_by_space_type[COPY] == 3);
	LM_CHECK(info.pages_by_space_type[FREE] == 0);
	LM_CHECK(info.bad_region == LM_BAND_NO_REGION);

	LM_CHECK(sink_log.log_fits);
	LM_CHECK(sink_log.count == REGIONWISE_BLOCKS);
	for (uint32_t i = 0; i < REGIONWISE_BLOCKS; i++) {
		LM_CHECK(sink_log.seen[i].page == regionwise_walk[i].page);
		LM_CHECK(sink_log.seen[i].block == regionwise_walk[i].block);
	}
}

LM_TEST(band_regionwise_may_end_one_block_before_the_partition)
{
	lm_band_info_t info;

	/* The walk may not reach the last block (step 5). */
	regionwise_band(REGIONWISE_BLOCKS + 1);
	LM_CHECK(decode(&info) == LM_DISK_OK);
	regionwise_band(REGIONWISE_BLOCKS);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_PAST_END);
	LM_CHECK(info.bad_region == 11);
	LM_CHECK(sink_log.count == 0);
}

LM_TEST(band_page_image_hands_block_v_as_page_v)
{
	static const test_region_t regions[] = {
		{ 0, 1, FIXED, 10 }, { 1, 1, FIXED, 27 }, { 2, 1, FIXED, 26 },
		{ 3, 4, FIXED, 0 }, { 7, 1, FIXED, 256 }, { 8, 1, FIXED, 256 },
		{ 9, 1, FIXED, 256 }, { 10, 1, FIXED, 256 },
		{ 12, 4, NEW, 4 * 256 }, { 16, 3, FREE, 0 },
		{ 16, 4, STATIC, 2 * 256 },
	};
	lm_band_info_t info;

	reset(40);
	/* A fixnum 0 in the format word, as in the release's LOD1. */
	set_header(0x0a000000u, 20, 0);
	write_tables(LM_BAND_TABLE_WINDOW_FIRST_PAGE, regions,
	    sizeof(regions) / sizeof(regions[0]));
	LM_CHECK(decode(&info) == LM_DISK_OK);
	LM_CHECK(info.layout == LM_BAND_PAGE_IMAGE);
	LM_CHECK(info.blocks == 20);
	LM_CHECK(info.live_regions == 10);
	LM_CHECK(info.pages_by_space_type[NEW] == 4);
	LM_CHECK(info.pages_by_space_type[STATIC] == 2);
	LM_CHECK(info.highest_virtual_page == 20);
	LM_CHECK(sink_log.count == 20);
	for (uint32_t v = 0; v < 20; v++)
		LM_CHECK(sink_log.seen[v].page == v && sink_log.seen[v].block == v);

	/* A region whose used pages pass the image's end. */
	set_header(0, 17, 0);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_UNCARRIED);
	LM_CHECK(info.bad_region == 10);
	/* A valid size past the partition is the header reader's refusal. */
	reset(20);
	set_header(0, 20, 0);
	write_tables(LM_BAND_TABLE_WINDOW_FIRST_PAGE, regions,
	    sizeof(regions) / sizeof(regions[0]));
	label.partitions[0].size = 19;
	LM_CHECK(decode(&info) == LM_DISK_EBAND_VALID_SIZE);
}

LM_TEST(band_page_image_must_hold_the_table_window)
{
	lm_band_info_t info;

	reset(40);
	set_header(0, LM_BAND_TABLE_WINDOW_END_PAGE - 1, 0);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_WINDOW);
	set_header(0, 0, 0);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_WINDOW);
	LM_CHECK(sink_log.count == 0);
}

LM_TEST(band_regionwise_needs_its_low_pages_and_window)
{
	lm_band_info_t info;

	regionwise_band(LM_BAND_LOW_PAGES + 9);
	set_header(LM_BAND_LAYOUT_REGIONWISE, LM_BAND_LOW_PAGES + 9,
	    REGIONWISE_HIGHEST);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_WINDOW);
}

LM_TEST(band_format_word_selects_the_layout)
{
	lm_band_info_t info;

	regionwise_band(PART_SIZE);
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_FORMAT_WORD,
	    LM_BAND_LAYOUT_INCREMENTAL);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_INCREMENTAL);
	/* The low halfword says regionwise, the whole word page image. */
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_FORMAT_WORD,
	    0x00010000u | LM_BAND_LAYOUT_REGIONWISE);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_FORMAT);
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_FORMAT_WORD,
	    0x0a000000u | LM_BAND_LAYOUT_INCREMENTAL);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_FORMAT);
	LM_CHECK(sink_log.count == 0);
}

LM_TEST(band_tables_must_lie_in_the_window)
{
	lm_band_info_t info;

	/* REGION-ORIGIN below the window. */
	regionwise_band(PART_SIZE);
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_ORIGIN_POINTER_WORD,
	    PAGE_ADDRESS(6));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_TABLES);
	/* Its fixed entries past the window's end. */
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_ORIGIN_POINTER_WORD,
	    PAGE_ADDRESS(LM_BAND_TABLE_WINDOW_END_PAGE) - 4);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_TABLES);
	/* A region count that runs REGION-ORIGIN past the window. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, LM_BAND_LENGTH_REGION,
	    ORIGIN_TABLE + 9 * 256 + 1);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_TABLES);
	/* Fewer regions than the fixed entries, or a negative count. */
	set_entry(REGIONWISE_WINDOW, 0, LM_BAND_LENGTH_REGION,
	    ORIGIN_TABLE + 7);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_TABLES);
	set_entry(REGIONWISE_WINDOW, 0, LM_BAND_LENGTH_REGION, 0);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_TABLES);
	/* REGION-FREE-POINTER running past the window. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, LM_BAND_FREE_POINTER_REGION,
	    PAGE_ADDRESS(LM_BAND_TABLE_WINDOW_END_PAGE) - 255);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_TABLES);
	/* REGION-BITS before it, with pointer-field tag bits above. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, LM_BAND_BITS_REGION,
	    0xfe000000u | PAGE_ADDRESS(2));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_TABLES);
	LM_CHECK(sink_log.count == 0);
}

LM_TEST(band_tag_bits_above_the_pointer_field_are_ignored)
{
	lm_band_info_t info;

	regionwise_band(PART_SIZE);
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_ORIGIN_POINTER_WORD,
	    0xfe000000u | ORIGIN_TABLE);
	set_entry(REGIONWISE_WINDOW, 3, 8, 0xfe000000u | (3 * 256 + 5));
	LM_CHECK(decode(&info) == LM_DISK_OK);
	LM_CHECK(info.blocks == REGIONWISE_BLOCKS);
}

LM_TEST(band_fixed_origin_entries_must_be_their_addresses)
{
	lm_band_info_t info;

	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, LM_BAND_ORIGIN_REGION,
	    ORIGIN_TABLE + 1);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_ORIGIN);
	LM_CHECK(info.bad_region == LM_BAND_ORIGIN_REGION);
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, LM_BAND_SYSTEM_COMMUNICATION_REGION,
	    LM_BAND_SYSTEM_COMMUNICATION_ADDRESS + 256);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_ORIGIN);
	LM_CHECK(info.bad_region == LM_BAND_SYSTEM_COMMUNICATION_REGION);
}

LM_TEST(band_region_pages_must_fit_the_page_field)
{
	lm_band_info_t info;

	/* A free pointer of 2^24 words would be 0 pages in page_field. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 3, 11, UINT32_C(1) << 24);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_REGION);
	LM_CHECK(info.bad_region == 11);
	/* An origin with bit 24 set would wrap to page 50 - 65536. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, 11, (UINT32_C(1) << 24) |
	    PAGE_ADDRESS(50));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_REGION);
	/* Pages running past the last page. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, 11, PAGE_ADDRESS(0xffff));
	set_entry(REGIONWISE_WINDOW, 3, 11, 2 * 256);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_REGION);
	/* The last page itself is fine; the walk length is then wrong. */
	set_entry(REGIONWISE_WINDOW, 3, 11, 256);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_BLOCKS);
	/* A free region is not checked: the restore skips it. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 3, 9, UINT32_C(1) << 24);
	LM_CHECK(decode(&info) == LM_DISK_OK);
	LM_CHECK(sink_log.count == REGIONWISE_BLOCKS);
}

LM_TEST(band_region_used_words_must_fit_its_length)
{
	lm_band_info_t info;

	/* Region 8 uses four pages of a one-page length. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 1, 8, PAGE_ADDRESS(1));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_REGION);
	LM_CHECK(info.bad_region == 8);
	/* Used words equal to the length are fine. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 1, 8, 3 * 256 + 5);
	LM_CHECK(decode(&info) == LM_DISK_OK);
	LM_CHECK(sink_log.count == REGIONWISE_BLOCKS);
}

LM_TEST(band_region_must_end_in_the_address_space)
{
	static const test_region_t regions[] = {
		{ 0, 1, FIXED, 10 }, { 1, 1, FIXED, 27 }, { 2, 1, FIXED, 26 },
		{ 3, 4, FIXED, 0 }, { 7, 1, FIXED, 256 }, { 8, 1, FIXED, 256 },
		{ 9, 1, FIXED, 256 }, { 10, 1, FIXED, 256 },
		{ 12, 4, NEW, 4 * 256 },
	};
	lm_band_info_t info;

	/* A page image compares no highest page, so only the extent rule
	 * refuses a length running past the last virtual address. */
	reset(40);
	set_header(0, 20, 0);
	write_tables(LM_BAND_TABLE_WINDOW_FIRST_PAGE, regions,
	    sizeof(regions) / sizeof(regions[0]));
	LM_CHECK(decode(&info) == LM_DISK_OK);
	set_entry(LM_BAND_TABLE_WINDOW_FIRST_PAGE, 1, 8,
	    LM_VADDR_LIMIT - PAGE_ADDRESS(12) + 1);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_REGION);
	LM_CHECK(info.bad_region == 8);
	set_entry(LM_BAND_TABLE_WINDOW_FIRST_PAGE, 1, 8,
	    LM_VADDR_LIMIT - PAGE_ADDRESS(12));
	LM_CHECK(decode(&info) == LM_DISK_OK);
}

LM_TEST(band_header_counts_must_match_the_walk)
{
	lm_band_info_t info;

	regionwise_band(PART_SIZE);
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_VALID_SIZE_WORD,
	    PAGE_ADDRESS(REGIONWISE_BLOCKS - 1));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_BLOCKS);
	LM_CHECK(info.blocks == REGIONWISE_BLOCKS);
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_VALID_SIZE_WORD,
	    PAGE_ADDRESS(REGIONWISE_BLOCKS + 1));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_BLOCKS);
	regionwise_band(PART_SIZE);
	put_word(LM_BAND_HEADER_BLOCK, LM_BAND_HIGHEST_VIRTUAL_ADDRESS_WORD,
	    PAGE_ADDRESS(REGIONWISE_HIGHEST - 1));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_HIGHEST);
	LM_CHECK(info.highest_virtual_page == REGIONWISE_HIGHEST);
	LM_CHECK(sink_log.count == 0);
}

LM_TEST(band_no_page_is_placed_twice)
{
	lm_band_info_t info;

	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, 11, PAGE_ADDRESS(22));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_OVERLAP);
	LM_CHECK(info.bad_region == 11);
	/* Over a low page. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 0, 11, PAGE_ADDRESS(1));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_OVERLAP);
	LM_CHECK(sink_log.count == 0);
}

LM_TEST(band_page_image_regions_place_no_page_twice)
{
	static const test_region_t regions[] = {
		{ 0, 1, FIXED, 10 }, { 1, 1, FIXED, 27 }, { 2, 1, FIXED, 26 },
		{ 3, 4, FIXED, 0 }, { 7, 1, FIXED, 256 }, { 8, 1, FIXED, 256 },
		{ 9, 1, FIXED, 256 }, { 10, 1, FIXED, 256 },
		{ 12, 4, NEW, 4 * 256 }, { 16, 2, STATIC, 2 * 256 },
	};
	lm_band_info_t info;

	reset(40);
	set_header(0, 20, 0);
	write_tables(LM_BAND_TABLE_WINDOW_FIRST_PAGE, regions,
	    sizeof(regions) / sizeof(regions[0]));
	LM_CHECK(decode(&info) == LM_DISK_OK);
	/* Region 9 moved onto region 8's last page: refused before any
	 * page reaches the sink. */
	set_entry(LM_BAND_TABLE_WINDOW_FIRST_PAGE, 0, 9, PAGE_ADDRESS(15));
	sink_log.count = 0;
	LM_CHECK(decode(&info) == LM_DISK_EBAND_OVERLAP);
	LM_CHECK(info.bad_region == 9);
	LM_CHECK(sink_log.count == 0);
	/* Over a region-table page. */
	set_entry(LM_BAND_TABLE_WINDOW_FIRST_PAGE, 0, 9, PAGE_ADDRESS(10));
	LM_CHECK(decode(&info) == LM_DISK_EBAND_OVERLAP);
	LM_CHECK(info.bad_region == 9);
}

LM_TEST(band_table_pages_must_be_placed_where_they_were_read)
{
	lm_band_info_t info;

	/* REGION-FREE-POINTER's page not placed at all. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 3, LM_BAND_FREE_POINTER_REGION, 0);
	set_header(LM_BAND_LAYOUT_REGIONWISE, REGIONWISE_BLOCKS - 1,
	    REGIONWISE_HIGHEST);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_PLACEMENT);
	LM_CHECK(info.bad_region == LM_BAND_NO_REGION);
	/* The microcode area takes a block, shifting the tables by one. */
	regionwise_band(PART_SIZE);
	set_entry(REGIONWISE_WINDOW, 3, 3, 256);
	LM_CHECK(decode(&info) == LM_DISK_EBAND_PLACEMENT);
	LM_CHECK(info.bad_region == LM_BAND_ORIGIN_REGION);
	LM_CHECK(sink_log.count == 0);
}

LM_TEST(band_disk_failures_stop_the_decode)
{
	lm_band_info_t info;
	lm_disk_t disk = test_disk();

	regionwise_band(PART_SIZE);
	fail_block = PART_START + 12;
	LM_CHECK(decode(&info) == LM_DISK_EREAD);
	/* Pages up to the failed block were handed on: blocks 0-11. */
	LM_CHECK(sink_log.count == 12);

	regionwise_band(PART_SIZE);
	disk.blocks = PART_START + REGIONWISE_BLOCKS - 1;
	LM_CHECK(lm_band_decode(&disk, &label, 0, sink, &info) ==
	    LM_DISK_ETRUNCATED);
	LM_CHECK(lm_band_decode(&disk, &label, 1, sink, &info) ==
	    LM_DISK_ENO_PARTITION);
}

LM_TEST(band_a_refusing_sink_stops_the_decode)
{
	lm_band_info_t info;

	regionwise_band(PART_SIZE);
	sink_log.refuse_at = 5;
	LM_CHECK(decode(&info) == LM_DISK_EBAND_SINK);
	LM_CHECK(sink_log.count == 5);
}
