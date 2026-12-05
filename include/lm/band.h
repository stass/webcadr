/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The band decoder: turns a band partition into the virtual pages it
 * carries, as docs/band-format.md states, with the numbers of the `band`
 * section of profiles/100/strata/disk.dl (generated into lm/disk_layout.h). It
 * reads through lm_disk_t, does no I/O or allocation of its own and builds
 * freestanding. The band is untrusted: every table read, region and block
 * is bounded before it is used, and a refusal names the first rule broken.
 *
 * The decoder hands each carried page to a sink and nothing else: pages
 * the band does not carry (a region's pages past its free pointer, pages
 * of no region, and the microcode area, virtual pages 3-6) never reach the
 * sink. What a loader puts in them is the loader's business: design.md
 * section 10.1 leaves them holding what the PAGE partition holds, never
 * zero-filled (E6), and the boot contract defines the microcode area.
 */

#ifndef LM_BAND_H
#define LM_BAND_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/disk.h"

/*
 * The one rule both readers of the region tables accept a region's extent
 * by, the band decoder for each live region and the object walker
 * (lm_obj_region) for each region it reads: its used words (the free
 * pointer) lie within its length, and its origin plus length within the
 * virtual address space. Each argument is a table entry's pointer field.
 */
static inline bool
lm_band_region_extent_valid(uint32_t origin, uint32_t length,
    uint32_t free_pointer)
{
	return free_pointer <= length &&
	    (uint64_t)origin + length <= LM_VADDR_LIMIT;
}

/*
 * Receives virtual page `page` (below 2^LM_BAND_PAGE_FIELD_SIZE) and its
 * LM_DISK_BLOCK_WORDS words, already in host order. Each carried page
 * comes exactly once. `words` is valid only during the call. A nonzero
 * return stops the decode with LM_DISK_EBAND_SINK.
 */
typedef struct lm_band_sink {
	int (*page)(void *ctx, uint32_t page, const uint32_t *words);
	void *ctx;
} lm_band_sink_t;

typedef enum lm_band_layout {
	LM_BAND_PAGE_IMAGE,  /* block v holds virtual page v */
	LM_BAND_REGIONWISE,  /* low pages, then each region's used pages */
} lm_band_layout_t;

/* Space-type values the REGION-BITS field can hold. */
#define LM_BAND_SPACE_TYPE_COUNT (1u << LM_BAND_SPACE_TYPE_SIZE)

/* bad_region when the failure concerns no single region. */
#define LM_BAND_NO_REGION UINT32_MAX

typedef struct lm_band_info {
	lm_band_header_t header;
	lm_band_layout_t layout;

	/* The region tables: REGION-ORIGIN's address, the number of regions,
	 * and the virtual pages the four tables occupy. */
	uint32_t origin_table;
	uint32_t regions;
	uint32_t table_first_page;
	uint32_t table_end_page;    /* one past the last */

	/* Regions whose space type is not free. */
	uint32_t live_regions;
	/* For each space type, the used pages (free pointer rounded up to
	 * pages) of the live regions of that type. */
	uint32_t pages_by_space_type[LM_BAND_SPACE_TYPE_COUNT];
	/* The page after the end (origin plus length) of the highest live
	 * region. */
	uint32_t highest_virtual_page;

	/* Blocks of the partition the decode consumes: the pages it hands to
	 * the sink. */
	uint32_t blocks;

	/* After a refusal about one region, its number; else
	 * LM_BAND_NO_REGION. */
	uint32_t bad_region;
} lm_band_info_t;

/*
 * Decodes band partition `index` of `label`, a label lm_disk_read_label
 * returned for `disk`, filling `info` and handing each carried page to
 * `sink`.
 *
 * The layout comes from the whole format word (the restore's test):
 * LM_BAND_LAYOUT_REGIONWISE is regionwise, LM_BAND_LAYOUT_INCREMENTAL is
 * refused with LM_DISK_EBAND_INCREMENTAL (no incremental band has been
 * checked against data, E11), and any other value is a page image. A word
 * whose low halfword, DESCRIBE-PARTITION's test, names another layout is
 * refused with LM_DISK_EBAND_FORMAT.
 *
 * Both layouts read the region tables from the table window, virtual
 * pages LM_BAND_TABLE_WINDOW_FIRST_PAGE to LM_BAND_TABLE_WINDOW_END_PAGE
 * - 1: a regionwise band from blocks LM_BAND_LOW_PAGES on, a page image
 * from the blocks of those numbers. A page image has the same checks
 * on its tables and regions, and every live region's used pages must lie
 * within it; its header's highest virtual page is not checked (the
 * release's LOD1 leaves it 0).
 *
 * A regionwise band must also consume exactly its header's valid size,
 * place no page twice, place every region-table page on the block it was
 * read from, stay below the partition's last block, and end its regions
 * at the header's highest virtual page.
 *
 * Every check that the tables alone decide is made before the first page
 * reaches the sink, so a refused band sends no page, except that a failed
 * disk read or a refusing sink stops a decode partway: on any error the
 * caller discards the pages it was sent. On error `info` holds what was
 * decoded up to the failure.
 *
 * The decoder keeps the table window and a bitmap of placed pages on the
 * stack, about 20 KiB.
 */
lm_disk_error_t lm_band_decode(const lm_disk_t *disk,
    const lm_disk_label_t *label, uint32_t index, lm_band_sink_t sink,
    lm_band_info_t *info);

#endif
