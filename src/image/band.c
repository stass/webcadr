/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The band decoder (include/lm/band.h), following docs/band-format.md with
 * the numbers in lm/disk_layout.h.
 *
 * A decode runs in two passes. The plan pass reads the header block and
 * the table window, and checks the tables and every region against them
 * alone: the tables lie in the window, the fixed REGION-ORIGIN entries,
 * each live region's extent (lm_band_region_extent_valid) and its pages
 * fit the page field, no page is placed twice, and for a regionwise band
 * the walk (blocks within the partition, table pages on the blocks they
 * were read from, the header's valid size and highest page). The emit
 * pass then reads the carried blocks and hands them to the sink. Both
 * passes of a regionwise band go through one walk function, so
 * they place every page alike.
 *
 * Bounds: a table entry is read only after its table was found inside the
 * window; a block is read only below the partition's size, and the
 * partition lies on the disk (lm_band_read_header); region arithmetic is in
 * 64 bits or bounded by the 25-bit pointer field; the sink sees at most
 * one page per block of the partition.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/band.h"

#define PAGE_WORDS LM_DISK_BLOCK_WORDS
/* Page numbers are page_field wide. */
#define PAGE_LIMIT (UINT32_C(1) << LM_BAND_PAGE_FIELD_SIZE)
#define WINDOW_PAGES \
	(LM_BAND_TABLE_WINDOW_END_PAGE - LM_BAND_TABLE_WINDOW_FIRST_PAGE)
#define WINDOW_FIRST ((uint32_t)LM_BAND_TABLE_WINDOW_FIRST_PAGE * PAGE_WORDS)
#define WINDOW_END ((uint32_t)LM_BAND_TABLE_WINDOW_END_PAGE * PAGE_WORDS)
/* REGION-ORIGIN entries below this are read before the region count is
 * known; a band has at least these regions. */
#define FIXED_REGIONS (LM_BAND_FREE_POINTER_REGION + 1)

_Static_assert(UINT32_C(1) << LM_BAND_PAGE_FIELD_POSITION == PAGE_WORDS,
    "a page is a block");
_Static_assert(LM_BAND_PAGE_FIELD_POSITION + LM_BAND_PAGE_FIELD_SIZE <= 32 &&
    LM_BAND_POINTER_FIELD_SIZE < 32, "fields fit a word");
_Static_assert(WINDOW_PAGES > 0 && WINDOW_PAGES <= 16,
    "table-window pages fit a uint16_t mask");
_Static_assert(LM_BAND_TABLE_WINDOW_FIRST_PAGE >= LM_BAND_LOW_PAGES,
    "the low pages lie below the table window");
_Static_assert(LM_BAND_ORIGIN_REGION < FIXED_REGIONS &&
    LM_BAND_LENGTH_REGION < FIXED_REGIONS &&
    LM_BAND_BITS_REGION < FIXED_REGIONS &&
    LM_BAND_SYSTEM_COMMUNICATION_REGION < FIXED_REGIONS,
    "the fixed entries read lie below FIXED_REGIONS");
_Static_assert(LM_BAND_SPACE_TYPE_FREE < LM_BAND_SPACE_TYPE_COUNT,
    "the free space type is a field value");

/* The four region tables, in band->tables order. */
enum { ORIGIN_TABLE, LENGTH_TABLE, BITS_TABLE, FREE_POINTER_TABLE, TABLES };

typedef struct band {
	const lm_disk_t *disk;
	uint32_t start;         /* the partition's first block */
	uint32_t size;          /* its blocks */
	uint32_t image_pages;   /* a page image: the pages it holds */
	lm_band_info_t *info;
	lm_band_sink_t sink;

	uint32_t tables[TABLES]; /* each table's address */
	/* Window pages holding a table, and those the walk placed: bit p is
	 * page LM_BAND_TABLE_WINDOW_FIRST_PAGE + p. */
	uint16_t table_pages;
	uint16_t placed_table_pages;

	uint8_t window[WINDOW_PAGES * LM_DISK_BLOCK_BYTES];
	/* Pages placed, a bitmap: by the walk, or a page image's regions. */
	uint8_t placed[PAGE_LIMIT / 8];
	uint8_t block[LM_DISK_BLOCK_BYTES];
	uint32_t words[PAGE_WORDS];
} band_t;

/* A live region's pages, from the tables. */
typedef struct region {
	uint32_t space_type;
	uint32_t first_page;
	uint32_t pages;    /* its free pointer rounded up to pages */
	uint32_t end_page; /* its origin plus length rounded up to pages */
} region_t;

/* One page of a regionwise walk: virtual page `page` from band block
 * `block`. */
typedef lm_disk_error_t (*walk_step_t)(band_t *b, uint32_t page,
    uint32_t block);

/* Word `w` of `bytes`, least significant byte first; w is in range. */
static uint32_t
word_at(const uint8_t *bytes, uint32_t w)
{
	const uint8_t *p = bytes + (size_t)w * LM_DISK_BYTES_PER_WORD;

	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

static uint32_t
bit_field(uint32_t word, uint32_t position, uint32_t size)
{
	return (uint32_t)(((uint64_t)word >> position) &
	    ((UINT64_C(1) << size) - 1));
}

/* The disk table's band.pointer_field: how the tables' addresses are read. */
static uint32_t
pointer(uint32_t word)
{
	return bit_field(word, LM_BAND_POINTER_FIELD_POSITION,
	    LM_BAND_POINTER_FIELD_SIZE);
}

/* Reads block `block` of the band into `dst`. */
static lm_disk_error_t
read_band_block(const band_t *b, uint32_t block, uint8_t *dst)
{
	if (block >= b->size ||
	    (uint64_t)b->start + block >= b->disk->blocks)
		return LM_DISK_ETRUNCATED;
	if (b->disk->read(b->disk->ctx, b->start + block, 1, dst) != 0)
		return LM_DISK_EREAD;
	return LM_DISK_OK;
}

/* The layouts a format value can name (docs/band-format.md, Formats). */
typedef enum named_layout {
	NAMED_PAGE_IMAGE,
	NAMED_REGIONWISE,
	NAMED_INCREMENTAL,
} named_layout_t;

/* The restore's reading: the whole word against the disk table's band.layouts. */
static named_layout_t
restore_layout(uint32_t word)
{
	switch (word) {
	case LM_BAND_LAYOUT_REGIONWISE:
		return NAMED_REGIONWISE;
	case LM_BAND_LAYOUT_INCREMENTAL:
		return NAMED_INCREMENTAL;
	default:
		return NAMED_PAGE_IMAGE;
	}
}

/* DESCRIBE-PARTITION's reading: the low halfword against band.formats. */
static named_layout_t
describe_layout(uint32_t word)
{
	switch (word & 0xffffu) {
	case LM_BAND_FORMAT_COMPRESSED:
		return NAMED_REGIONWISE;
	case LM_BAND_FORMAT_INCREMENTAL:
		return NAMED_INCREMENTAL;
	default:
		return NAMED_PAGE_IMAGE;
	}
}

/*
 * The restore dispatches on the whole format word, DESCRIBE-PARTITION on
 * its low halfword. A word on which the two disagree is refused rather
 * than decoded one way.
 */
static lm_disk_error_t
layout_of(uint32_t format_word, lm_band_layout_t *layout)
{
	named_layout_t named = restore_layout(format_word);

	if (named != describe_layout(format_word))
		return LM_DISK_EBAND_FORMAT;
	if (named == NAMED_INCREMENTAL)
		return LM_DISK_EBAND_INCREMENTAL;
	*layout = named == NAMED_REGIONWISE ? LM_BAND_REGIONWISE :
	    LM_BAND_PAGE_IMAGE;
	return LM_DISK_OK;
}

/* Whether `count` words from `address` lie in the table window. */
static bool
in_window(uint32_t address, uint32_t count)
{
	return address >= WINDOW_FIRST && address <= WINDOW_END &&
	    count <= WINDOW_END - address;
}

/* Word `address` of the table window; the caller checked it is in it. */
static uint32_t
window_word(const band_t *b, uint32_t address)
{
	return word_at(b->window, address - WINDOW_FIRST);
}

/* Entry `r` of a table found in the window, r below the region count. */
static uint32_t
entry(const band_t *b, int table, uint32_t r)
{
	return window_word(b, b->tables[table] + r);
}

/*
 * Reads the table window from band blocks `first_block` on and locates the
 * four region tables in it (docs/band-format.md, regionwise step 2):
 * REGION-ORIGIN at `origin_table`, the region count from its REGION-LENGTH
 * entry, the other tables at their entries. Each table must lie in the
 * window, and the entries of REGION-ORIGIN and the system-communication
 * area must be their own addresses.
 */
static lm_disk_error_t
read_tables(band_t *b, uint32_t first_block, uint32_t origin_table)
{
	lm_band_info_t *info = b->info;
	lm_disk_error_t error;
	uint32_t length_table, n;

	for (uint32_t p = 0; p < WINDOW_PAGES; p++) {
		if ((error = read_band_block(b, first_block + p,
		    b->window + (size_t)p * LM_DISK_BLOCK_BYTES)) != LM_DISK_OK)
			return error;
	}

	info->origin_table = origin_table;
	if (!in_window(origin_table, FIXED_REGIONS))
		return LM_DISK_EBAND_TABLES;
	length_table = pointer(window_word(b,
	    origin_table + LM_BAND_LENGTH_REGION));
	if (length_table < origin_table + FIXED_REGIONS)
		return LM_DISK_EBAND_TABLES;
	n = length_table - origin_table;
	if (!in_window(origin_table, n))
		return LM_DISK_EBAND_TABLES;
	info->regions = n;

	b->tables[ORIGIN_TABLE] = origin_table;
	b->tables[LENGTH_TABLE] = length_table;
	b->tables[BITS_TABLE] = pointer(window_word(b,
	    origin_table + LM_BAND_BITS_REGION));
	b->tables[FREE_POINTER_TABLE] = pointer(window_word(b,
	    origin_table + LM_BAND_FREE_POINTER_REGION));

	info->table_first_page = UINT32_MAX;
	info->table_end_page = 0;
	for (int t = 0; t < TABLES; t++) {
		uint32_t first, last;

		if (!in_window(b->tables[t], n))
			return LM_DISK_EBAND_TABLES;
		first = b->tables[t] >> LM_BAND_PAGE_FIELD_POSITION;
		last = (b->tables[t] + n - 1) >> LM_BAND_PAGE_FIELD_POSITION;
		for (uint32_t page = first; page <= last; page++)
			b->table_pages |= (uint16_t)(1u <<
			    (page - LM_BAND_TABLE_WINDOW_FIRST_PAGE));
		if (first < info->table_first_page)
			info->table_first_page = first;
		if (last + 1 > info->table_end_page)
			info->table_end_page = last + 1;
	}

	if (pointer(entry(b, ORIGIN_TABLE, LM_BAND_ORIGIN_REGION)) !=
	    origin_table) {
		info->bad_region = LM_BAND_ORIGIN_REGION;
		return LM_DISK_EBAND_ORIGIN;
	}
	if (pointer(entry(b, ORIGIN_TABLE,
	    LM_BAND_SYSTEM_COMMUNICATION_REGION)) !=
	    LM_BAND_SYSTEM_COMMUNICATION_ADDRESS) {
		info->bad_region = LM_BAND_SYSTEM_COMMUNICATION_REGION;
		return LM_DISK_EBAND_ORIGIN;
	}
	return LM_DISK_OK;
}

static bool
is_free(const band_t *b, uint32_t r)
{
	return bit_field(entry(b, BITS_TABLE, r), LM_BAND_SPACE_TYPE_POSITION,
	    LM_BAND_SPACE_TYPE_SIZE) == LM_BAND_SPACE_TYPE_FREE;
}

/*
 * Region `r`'s pages (regionwise step 4): it uses P = page_field(free
 * pointer + page_round) pages from page_field(origin). A region whose
 * extent breaks lm_band_region_extent_valid is refused. page_field takes
 * 16 bits of each; a region whose first page or page count would lose
 * bits there, or whose pages run past the last page, is refused instead of
 * wrapped.
 */
static lm_disk_error_t
region_at(const band_t *b, uint32_t r, region_t *region)
{
	uint32_t origin = pointer(entry(b, ORIGIN_TABLE, r));
	uint32_t length = pointer(entry(b, LENGTH_TABLE, r));
	uint32_t free_pointer = pointer(entry(b, FREE_POINTER_TABLE, r));

	if (!lm_band_region_extent_valid(origin, length, free_pointer))
		return LM_DISK_EBAND_REGION;
	region->space_type = bit_field(entry(b, BITS_TABLE, r),
	    LM_BAND_SPACE_TYPE_POSITION, LM_BAND_SPACE_TYPE_SIZE);
	region->first_page = origin >> LM_BAND_PAGE_FIELD_POSITION;
	region->pages = (uint32_t)(((uint64_t)free_pointer +
	    LM_BAND_PAGE_ROUND) >> LM_BAND_PAGE_FIELD_POSITION);
	region->end_page = (uint32_t)(((uint64_t)origin + length +
	    LM_BAND_PAGE_ROUND) >> LM_BAND_PAGE_FIELD_POSITION);
	if (region->first_page >= PAGE_LIMIT || region->pages >= PAGE_LIMIT ||
	    region->pages > PAGE_LIMIT - region->first_page)
		return LM_DISK_EBAND_REGION;
	return LM_DISK_OK;
}

/* Marks `page` placed; refuses a page placed before. */
static lm_disk_error_t
claim(band_t *b, uint32_t page)
{
	uint8_t bit = (uint8_t)(1u << (page % 8));

	if (b->placed[page / 8] & bit)
		return LM_DISK_EBAND_OVERLAP;
	b->placed[page / 8] |= bit;
	return LM_DISK_OK;
}

/* A page image's live region: the image holds its used pages, and no
 * other region claimed one of them. */
static lm_disk_error_t
claim_image_pages(band_t *b, const region_t *region)
{
	if (region->first_page + region->pages > b->image_pages)
		return LM_DISK_EBAND_UNCARRIED;
	for (uint32_t i = 0; i < region->pages; i++) {
		if (claim(b, region->first_page + i) != LM_DISK_OK)
			return LM_DISK_EBAND_OVERLAP;
	}
	return LM_DISK_OK;
}

/*
 * Checks every live region and totals the summary: live regions, pages
 * per space type, the highest page. A page image must hold each live
 * region's used pages, and no two of them share a page (in a regionwise
 * band the walk refuses that as it places them). This runs from region 0,
 * not LM_BAND_FIRST_REGION:
 * regions 0-2 are the low pages, so their pages count under their space
 * type (E11 counts them among the fixed pages), and the highest page
 * covers every region.
 */
static lm_disk_error_t
plan_regions(band_t *b, lm_band_layout_t layout)
{
	lm_band_info_t *info = b->info;
	lm_disk_error_t error;

	for (uint32_t r = 0; r < info->regions; r++) {
		region_t region;

		if (is_free(b, r))
			continue;
		if (region_at(b, r, &region) != LM_DISK_OK) {
			info->bad_region = r;
			return LM_DISK_EBAND_REGION;
		}
		if (layout == LM_BAND_PAGE_IMAGE &&
		    (error = claim_image_pages(b, &region)) != LM_DISK_OK) {
			info->bad_region = r;
			return error;
		}
		info->live_regions++;
		info->pages_by_space_type[region.space_type] += region.pages;
		if (region.end_page > info->highest_virtual_page)
			info->highest_virtual_page = region.end_page;
	}
	return LM_DISK_OK;
}

/*
 * The regionwise walk (steps 1, 4 and 5): blocks 0 to LM_BAND_LOW_PAGES - 1
 * are pages 0 up, then from LM_BAND_FIRST_REGION each live region's pages
 * take the next blocks in order. A region that would reach the partition's
 * last block stops the walk. `step` sees each page; the walk's block count
 * goes to `consumed`. The regions passed plan_regions.
 */
static lm_disk_error_t
walk(band_t *b, walk_step_t step, uint32_t *consumed)
{
	lm_band_info_t *info = b->info;
	lm_disk_error_t error;
	uint32_t block;

	for (block = 0; block < LM_BAND_LOW_PAGES; block++) {
		if ((error = step(b, block, block)) != LM_DISK_OK)
			return error;
	}
	for (uint32_t r = LM_BAND_FIRST_REGION; r < info->regions; r++) {
		region_t region;

		if (is_free(b, r))
			continue;
		if ((error = region_at(b, r, &region)) != LM_DISK_OK) {
			info->bad_region = r;
			return error;
		}
		/* block is below the size: decode_regionwise checked it for
		 * the low pages, and each region keeps it so. */
		if (region.pages >= b->size - block) {
			info->bad_region = r;
			return LM_DISK_EBAND_PAST_END;
		}
		for (uint32_t i = 0; i < region.pages; i++) {
			if ((error = step(b, region.first_page + i, block + i)) ==
			    LM_DISK_OK)
				continue;
			/* A refusal of the page names its region; a failed
			 * read or sink does not. */
			if (error == LM_DISK_EBAND_OVERLAP ||
			    error == LM_DISK_EBAND_PLACEMENT)
				info->bad_region = r;
			return error;
		}
		block += region.pages;
	}
	*consumed = block;
	return LM_DISK_OK;
}

/*
 * The plan pass's walk step: no page is placed twice, and a page of the
 * region tables is placed on the block read_tables read it from.
 */
static lm_disk_error_t
place(band_t *b, uint32_t page, uint32_t block)
{
	if (claim(b, page) != LM_DISK_OK)
		return LM_DISK_EBAND_OVERLAP;
	if (page >= LM_BAND_TABLE_WINDOW_FIRST_PAGE &&
	    page < LM_BAND_TABLE_WINDOW_END_PAGE) {
		uint32_t p = page - LM_BAND_TABLE_WINDOW_FIRST_PAGE;

		if ((b->table_pages >> p & 1u) == 0)
			return LM_DISK_OK;
		if (block != LM_BAND_LOW_PAGES + p)
			return LM_DISK_EBAND_PLACEMENT;
		b->placed_table_pages |= (uint16_t)(1u << p);
	}
	return LM_DISK_OK;
}

/* The emit pass's step: hands band block `block` to the sink as `page`. */
static lm_disk_error_t
emit(band_t *b, uint32_t page, uint32_t block)
{
	lm_disk_error_t error;

	if ((error = read_band_block(b, block, b->block)) != LM_DISK_OK)
		return error;
	for (uint32_t w = 0; w < PAGE_WORDS; w++)
		b->words[w] = word_at(b->block, w);
	if (b->sink.page(b->sink.ctx, page, b->words) != 0)
		return LM_DISK_EBAND_SINK;
	return LM_DISK_OK;
}

static lm_disk_error_t
decode_page_image(band_t *b, uint32_t origin_table)
{
	lm_band_info_t *info = b->info;
	lm_disk_error_t error;

	/* Block v holds page v below the valid size and the partition. */
	b->image_pages = info->header.valid_size < b->size ?
	    info->header.valid_size : b->size;
	if (b->image_pages < LM_BAND_TABLE_WINDOW_END_PAGE)
		return LM_DISK_EBAND_WINDOW;
	if ((error = read_tables(b, LM_BAND_TABLE_WINDOW_FIRST_PAGE,
	    origin_table)) != LM_DISK_OK ||
	    (error = plan_regions(b, LM_BAND_PAGE_IMAGE)) != LM_DISK_OK)
		return error;

	for (uint32_t v = 0; v < b->image_pages; v++) {
		if ((error = emit(b, v, v)) != LM_DISK_OK)
			return error;
		info->blocks = v + 1;
	}
	return LM_DISK_OK;
}

static lm_disk_error_t
decode_regionwise(band_t *b, uint32_t origin_table)
{
	lm_band_info_t *info = b->info;
	lm_disk_error_t error;
	uint32_t blocks;

	/* Step 6: the low pages and the window lie below the last block. */
	if (b->size <= LM_BAND_LOW_PAGES + WINDOW_PAGES)
		return LM_DISK_EBAND_WINDOW;
	if ((error = read_tables(b, LM_BAND_LOW_PAGES, origin_table)) !=
	    LM_DISK_OK ||
	    (error = plan_regions(b, LM_BAND_REGIONWISE)) != LM_DISK_OK ||
	    (error = walk(b, place, &blocks)) != LM_DISK_OK)
		return error;
	info->blocks = blocks;
	if (b->placed_table_pages != b->table_pages)
		return LM_DISK_EBAND_PLACEMENT;
	if (blocks != info->header.valid_size)
		return LM_DISK_EBAND_BLOCKS;
	if (info->highest_virtual_page != info->header.highest_virtual_page)
		return LM_DISK_EBAND_HIGHEST;

	return walk(b, emit, &blocks);
}

lm_disk_error_t
lm_band_decode(const lm_disk_t *disk, const lm_disk_label_t *label,
    uint32_t index, lm_band_sink_t sink, lm_band_info_t *info)
{
	lm_disk_error_t error;
	uint32_t format_word, origin_table;

	*info = (lm_band_info_t){ .bad_region = LM_BAND_NO_REGION };
	if ((error = lm_band_read_header(disk, label, index, &info->header)) !=
	    LM_DISK_OK)
		return error;

	band_t b = { .disk = disk, .info = info, .sink = sink,
		.start = label->partitions[index].start,
		.size = label->partitions[index].size };

	if ((error = read_band_block(&b, LM_BAND_HEADER_BLOCK, b.block)) !=
	    LM_DISK_OK)
		return error;
	format_word = word_at(b.block, LM_BAND_FORMAT_WORD);
	origin_table = pointer(word_at(b.block, LM_BAND_ORIGIN_POINTER_WORD));
	if ((error = layout_of(format_word, &info->layout)) != LM_DISK_OK)
		return error;

	if (info->layout == LM_BAND_REGIONWISE)
		return decode_regionwise(&b, origin_table);
	return decode_page_image(&b, origin_table);
}
