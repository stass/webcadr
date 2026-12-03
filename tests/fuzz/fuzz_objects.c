/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the object walker (lm/objects.h).
 *
 * Input, integers least significant byte first:
 *
 *   0  4  the region tables' address (lm_obj_tables_t.origin_table)
 *   4  1  the number of regions
 *   5  2  the area whose chain is followed
 *   7  1  a region number read directly with lm_obj_region
 *   8  4  an address sized in each region
 *  12  4  a word whose print name is read
 *  16  1  the print-name buffer's capacity, mod NAME_CAP + 1
 *  17  1  the visit at which the chain walk stops (0: never)
 *  18  4  a hand-built region's origin
 *  22  2  its used words, which are also its length
 *  24  1  its representation type
 *  25     memory: up to MAX_SEGMENTS segments, each a 4-byte base address,
 *         a 1-byte word count and that many 4-byte words
 *
 * A word reads from the first segment that covers its address; no other
 * address can be read, so the memory is sparse and a missing table entry
 * or object word is a read failure. A final segment cut short keeps its
 * whole words.
 *
 * The harness follows the area's chain, reads the direct region, and in
 * each of those regions and the hand-built one sizes the given address,
 * then walks the region object by object from its origin; last it reads
 * the print name. Beyond the sanitizers it traps when the walker breaks
 * its contract: an error code a function cannot return, a region numbered
 * past the count or other than the one asked for, one whose used words
 * exceed its length or the address space, a region visited twice, a
 * stopped walk not reported as stopped, an object of no words or one past
 * the region's free pointer, or a print name written past its length or
 * the buffer's capacity.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/address_layout.h"
#include "lm/objects.h"

#define HEADER_BYTES 25
#define MAX_SEGMENTS 16
#define MAX_REGIONS 256 /* the region count is one byte */
#define NAME_CAP 64
#define NAME_GUARD 8
#define NAME_FILL 0xa5
#define MAX_SIZE_CALLS 4096u /* lm_obj_size calls per input */

_Static_assert(LM_OBJ_ERROR_COUNT <= 32, "error sets fit a 32-bit mask");

#define ERROR_BIT(error) (UINT32_C(1) << (error))

/* The errors each function can return. */
static const uint32_t REGION_ERRORS =
    ERROR_BIT(LM_OBJ_OK) | ERROR_BIT(LM_OBJ_EREAD) |
    ERROR_BIT(LM_OBJ_EREGION) | ERROR_BIT(LM_OBJ_EREGION_EXTENT);
static const uint32_t CHAIN_ERRORS =
    ERROR_BIT(LM_OBJ_OK) | ERROR_BIT(LM_OBJ_EREAD) |
    ERROR_BIT(LM_OBJ_EREGION) | ERROR_BIT(LM_OBJ_EREGION_EXTENT) |
    ERROR_BIT(LM_OBJ_EAREA) | ERROR_BIT(LM_OBJ_ECHAIN_LOOP) |
    ERROR_BIT(LM_OBJ_ECHAIN_END) | ERROR_BIT(LM_OBJ_ESTOPPED);
static const uint32_t SIZE_ERRORS =
    ERROR_BIT(LM_OBJ_OK) | ERROR_BIT(LM_OBJ_EREAD) |
    ERROR_BIT(LM_OBJ_EREPRESENTATION) | ERROR_BIT(LM_OBJ_EADDRESS) |
    ERROR_BIT(LM_OBJ_EFIRST_WORD) | ERROR_BIT(LM_OBJ_EHEADER_TYPE) |
    ERROR_BIT(LM_OBJ_EARRAY_TYPE) | ERROR_BIT(LM_OBJ_EDIMENSIONS) |
    ERROR_BIT(LM_OBJ_ELEADER) | ERROR_BIT(LM_OBJ_EFORWARD) |
    ERROR_BIT(LM_OBJ_EEMPTY) | ERROR_BIT(LM_OBJ_EEXTENT);
static const uint32_t NAME_ERRORS =
    ERROR_BIT(LM_OBJ_OK) | ERROR_BIT(LM_OBJ_EREAD) |
    ERROR_BIT(LM_OBJ_ENOT_SYMBOL) | ERROR_BIT(LM_OBJ_ENAME);

typedef struct segment {
	uint32_t base;
	uint32_t words;
	const uint8_t *data;
} segment_t;

typedef struct memory {
	segment_t segments[MAX_SEGMENTS];
	uint32_t count;
} memory_t;

typedef struct walk {
	lm_word_reader_t reader;
	uint32_t regions;    /* the tables' region count */
	uint32_t addr;       /* the address sized in each region */
	uint32_t stop;       /* the visit that stops the chain walk, 0: none */
	uint32_t visits;
	uint32_t size_calls; /* lm_obj_size calls left */
	uint8_t visited[MAX_REGIONS / 8];
} walk_t;

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

/* Traps unless `error` is one of the set `errors`. */
static lm_obj_error_t
expect(lm_obj_error_t error, uint32_t errors)
{
	if ((unsigned)error >= LM_OBJ_ERROR_COUNT || (ERROR_BIT(error) & errors) == 0)
		__builtin_trap();
	return error;
}

/* Splits the bytes after the header into segments. */
static void
parse_memory(const uint8_t *data, size_t size, memory_t *m)
{
	size_t at = 0;

	m->count = 0;
	while (m->count < MAX_SEGMENTS && size - at >= 5) {
		segment_t *s = &m->segments[m->count++];
		size_t words = data[at + 4];

		at += 5;
		if (words > (size - at) / 4)
			words = (size - at) / 4;
		s->base = le32(data + at - 5);
		s->words = (uint32_t)words;
		s->data = data + at;
		at += words * 4;
	}
}

static int
fuzz_read(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	const memory_t *m = ctx;

	for (uint32_t i = 0; i < m->count; i++) {
		const segment_t *s = &m->segments[i];

		if (vaddr >= s->base && vaddr - s->base < s->words) {
			*out = le32(s->data + (size_t)(vaddr - s->base) * 4);
			return 0;
		}
	}
	return -1;
}

/* A region lm_obj_region returned: its number and extent are in range. */
static void
check_region(const walk_t *w, const lm_obj_region_t *r)
{
	if (r->number >= w->regions || r->used > r->length ||
	    (uint64_t)r->origin + r->length > LM_VADDR_LIMIT)
		__builtin_trap();
}

/* One lm_obj_size call, its result held to the contract; returns the size,
 * or 0 when the walker refused the address or the budget is spent. */
static uint32_t
size_at(walk_t *w, const lm_obj_region_t *r, uint32_t addr)
{
	uint32_t size = 0;

	if (w->size_calls == 0)
		return 0;
	w->size_calls--;
	if (expect(lm_obj_size(w->reader, r, addr, &size), SIZE_ERRORS) != LM_OBJ_OK)
		return 0;
	if (size == 0 || addr < r->origin ||
	    (uint64_t)addr + size > (uint64_t)r->origin + r->used)
		__builtin_trap();
	return size;
}

/* Sizes the given address, then walks the region from its origin. Each
 * step moves the address up by at least one word and stays below the
 * region's end, which lm_obj_size refuses past the address space. */
static void
walk_objects(walk_t *w, const lm_obj_region_t *r)
{
	uint64_t end = (uint64_t)r->origin + r->used;
	uint32_t size;

	(void)size_at(w, r, w->addr);
	for (uint64_t a = r->origin; a < end; a += size)
		if ((size = size_at(w, r, (uint32_t)a)) == 0)
			break;
}

static int
visit(void *ctx, const lm_obj_region_t *region)
{
	walk_t *w = ctx;
	uint8_t bit;

	check_region(w, region);
	bit = (uint8_t)(1u << (region->number % 8));
	if ((w->visited[region->number / 8] & bit) != 0)
		__builtin_trap();
	w->visited[region->number / 8] |= bit;
	w->visits++;
	walk_objects(w, region);
	return w->visits == w->stop;
}

/* A walk that visited a region passed the chain check first, so it ends
 * either whole or stopped, and stopped exactly when the visitor said so. */
static void
follow_area(walk_t *w, const lm_obj_tables_t *tables, uint32_t area)
{
	lm_obj_error_t error = expect(lm_obj_area_regions(tables, area, visit, w),
	    CHAIN_ERRORS);
	int stopped = w->stop != 0 && w->visits == w->stop;

	if ((error == LM_OBJ_ESTOPPED) != stopped ||
	    (w->visits > 0 && error != LM_OBJ_OK && error != LM_OBJ_ESTOPPED))
		__builtin_trap();
}

static void
print_name(lm_word_reader_t reader, lm_q_t symbol, uint32_t cap)
{
	uint8_t buf[NAME_CAP + NAME_GUARD];
	uint32_t length = 0;
	size_t written = cap;

	memset(buf, NAME_FILL, sizeof(buf));
	if (expect(lm_obj_print_name(reader, symbol, buf, cap, &length),
	    NAME_ERRORS) == LM_OBJ_OK && length < cap)
		written = length;
	for (size_t i = written; i < sizeof(buf); i++)
		if (buf[i] != NAME_FILL)
			__builtin_trap();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static memory_t m;
	lm_obj_tables_t tables;
	lm_obj_region_t region;
	walk_t w;

	if (size < HEADER_BYTES)
		return 0;
	parse_memory(data + HEADER_BYTES, size - HEADER_BYTES, &m);
	tables.reader = (lm_word_reader_t){ fuzz_read, &m };
	tables.origin_table = le32(data);
	tables.regions = data[4];
	w = (walk_t){
		.reader = tables.reader,
		.regions = tables.regions,
		.addr = le32(data + 8),
		.stop = data[17],
		.size_calls = MAX_SIZE_CALLS,
	};

	follow_area(&w, &tables, (uint32_t)data[5] | (uint32_t)data[6] << 8);
	if (expect(lm_obj_region(&tables, data[7], &region), REGION_ERRORS) ==
	    LM_OBJ_OK) {
		check_region(&w, &region);
		if (region.number != data[7])
			__builtin_trap();
		walk_objects(&w, &region);
	}
	/* A region built by hand, which lm_obj_size checks again. */
	region = (lm_obj_region_t){
		.number = 0,
		.origin = le32(data + 18),
		.length = (uint32_t)data[22] | (uint32_t)data[23] << 8,
		.used = (uint32_t)data[22] | (uint32_t)data[23] << 8,
		.representation = data[24],
	};
	walk_objects(&w, &region);
	print_name(tables.reader, le32(data + 12), data[16] % (NAME_CAP + 1));
	return 0;
}
