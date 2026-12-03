/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_boot: a disk into a machine (lm/boot.h, docs/boot-contract.md).
 * Numbers are octal except page, frame, block and word counts, as the
 * contract writes them. Item numbers (B1-B17) are the contract's.
 */

#include "lm/boot.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/a_memory.h"
#include "lm/address_layout.h"
#include "lm/band.h"
#include "lm/devices.h"
#include "lm/disk.h"
#include "lm/disk_layout.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/pager.h"
#include "lm/pht.h"
#include "lm/state_image.h"
#include "lm/state_layout.h"
#include "lm/wired.h"
#include "lm/word.h"
#include "lm/word_table.h"
#include "../core/boot_entry.h"
#include "machine.h"

/* B2: the microload's section types and the PROM's bounds on them. */
#define SECTION_I_MEMORY    1u
#define SECTION_D_MEMORY    2u
#define SECTION_MAIN_MEMORY 3u
#define SECTION_AM_MEMORY   4u
#define SECTION_HEADER_WORDS 3u
#define I_MEMORY_WORDS (1u << 14)
#define D_MEMORY_WORDS (1u << 11)
#define AM_MEMORY_WORDS (1u << 10)

/*
 * B2: the main-memory section is the microcode symbol area, frames 3-6,
 * and the swap-in of B6 starts at the page after it.
 */
#define MICROCODE_FIRST_FRAME (LM_AREA_ORIGIN_MICRO_CODE_SYMBOL_AREA / LM_PAGE_SIZE)
#define MICROCODE_FRAMES ((LM_AREA_ORIGIN_REGION_ORIGIN - LM_AREA_ORIGIN_MICRO_CODE_SYMBOL_AREA) / LM_PAGE_SIZE)
#define SWAP_IN_FIRST_FRAME (MICROCODE_FIRST_FRAME + MICROCODE_FRAMES)

/* B3: the block the PROM's memory check writes. */
#define PROM_CHECK_BLOCK 1u

/*
 * B8 item 4: a free frame's entry. Its first word names the all-ones
 * page, valid, swap status 2 (flushable); its second has access and meta
 * bits 1200 (read-only) above the frame number.
 */
#define SWAP_FLUSHABLE 2u
#define FREE_ACCESS_META 01200u
/* B8 items 3-4: words written untyped. */
#define PPD_CLEARED 037777777777u
#define PPD_WIRED 0177777u

/* B10: M-FLAGS with the car and cdr symbol modes set. */
#define BOOT_M_FLAGS 042u
/* Section 5: the two recalibrations of the cold boot. */
#define BOOT_RECALIBRATIONS 2u
/* B17: Unibus interrupts enabled. */
#define BOOT_BUS_STATUS 06000u

_Static_assert(LM_BOOT_FRAMES <= LM_STORE_MAX_FRAMES &&
    (LM_BOOT_FRAMES & (LM_BOOT_FRAMES - 1u)) == 0,
    "the boot's store is one lm_mem_init accepts");
_Static_assert(LM_BOOT_FRAMES <= (LM_AREA_ORIGIN_ADDRESS_SPACE_MAP - LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA),
    "PHYSICAL-PAGE-DATA has a word per frame (contract section 2)");
_Static_assert(LM_AREA_ORIGIN_PAGE_TABLE_AREA < LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA &&
    LM_AREA_ORIGIN_REGION_ORIGIN < LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA,
    "B8: the table lies below the physical-page data, and so does "
    "REGION-ORIGIN, so the clearing loop writes one word");
_Static_assert(LM_AREA_ORIGIN_PAGE_TABLE_AREA % LM_PHT_ENTRY_WORDS == 0,
    "the table starts at a whole entry");
_Static_assert(LM_AM_A_V_INIT_LIST_AREA - LM_AM_A_V_RESIDENT_SYMBOL_AREA + 1 ==
    LM_FIXED_AREA_COUNT, "B9: one A-memory origin word per fixed area");
_Static_assert(LM_AREA_ORIGIN_INIT_LIST_AREA + (LM_DYNAMIC_ORIGIN - LM_AREA_ORIGIN_INIT_LIST_AREA) ==
    LM_DYNAMIC_ORIGIN, "B9: INIT-LIST-AREA is the last fixed area");
_Static_assert(MICROCODE_FIRST_FRAME == LM_BAND_LOW_PAGES,
    "the microcode area follows the band's low pages");
_Static_assert(LM_DISK_BLOCK_WORDS == LM_PAGE_SIZE, "a block holds a page");
_Static_assert(AM_MEMORY_WORDS == LM_A_MEMORY_WORDS,
    "the A/M image is the machine's A-memory");
_Static_assert(LM_DISK_PARTITION_NAME_CHARS == LM_DISK_BYTES_PER_WORD,
    "B11: a partition name is one word");

#define AREA_ORIGIN(name, origin, words) origin,
static const uint32_t area_origins[LM_FIXED_AREA_COUNT] = {
	LM_FIXED_AREAS(AREA_ORIGIN)
};
#undef AREA_ORIGIN

typedef struct boot {
	lm_t *vm;
	const lm_boot_config_t *cfg;
	lm_boot_info_t *info;
	const lm_disk_partition_t *page;    /* PAGE */
	uint32_t wired;                     /* W, pages (B6) */
	uint32_t limit;                     /* L, words (B8) */
	uint32_t mask;                      /* K (B8) */
	lm_q_t am[AM_MEMORY_WORDS];         /* the microload's A/M image (B2) */
	/* The block of the microload ml_word() holds, or UINT32_MAX. */
	uint32_t cached;
	uint8_t block[LM_DISK_BLOCK_BYTES];
	/* Why the band sink refused a page (B4, B5). */
	const char *sink_what;
	uint32_t sink_address;
	bool sink_has_mem;
} boot_t;

static bool
refuse(boot_t *b, const char *what, uint32_t address)
{
	return lm_machine_stop(b->vm, LM_STOP_FAULT, what, address, false);
}

static bool
refuse_mem(boot_t *b, const char *what)
{
	return lm_machine_stop(b->vm, LM_STOP_FAULT, what, 0, true);
}

static lm_q_t
fixnum(uint32_t n)
{
	return lm_q_make(0, LM_DTP_FIX, n);
}

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

/* Loads frame `frame` from a block's bytes. */
static lm_mem_status_t
load_block(uint32_t frame, const uint8_t bytes[LM_DISK_BLOCK_BYTES])
{
	lm_q_t words[LM_PAGE_SIZE];

	for (uint32_t w = 0; w < LM_PAGE_SIZE; w++)
		words[w] = le32(bytes + LM_DISK_BYTES_PER_WORD * w);
	return lm_mem_load_frame(frame, words);
}

static bool
write_phys(boot_t *b, lm_paddr_t pa, lm_q_t q, const char *what)
{
	return lm_mem_write_phys(pa, q) == LM_MEM_OK || refuse_mem(b, what);
}

static bool
read_phys(boot_t *b, lm_paddr_t pa, lm_q_t *q, const char *what)
{
	return lm_mem_read_phys(pa, q) == LM_MEM_OK || refuse_mem(b, what);
}

/* --- Phase 1: disk and store, by raw access ----------------------------- */

/* The first partition named as `s` says; false when none or `s` is empty. */
static bool
find_named(const lm_disk_label_t *l, lm_disk_string_t s, uint32_t *index)
{
	const uint8_t *want = lm_disk_string(l, s);

	for (uint32_t i = 0; s.length > 0 && i < l->partition_count; i++) {
		lm_disk_string_t n = l->partitions[i].name;
		const uint8_t *have = lm_disk_string(l, n);
		uint32_t c = 0;

		while (n.length == s.length && c < s.length && have[c] == want[c])
			c++;
		if (n.length == s.length && c == s.length) {
			*index = i;
			return true;
		}
	}
	return false;
}

static bool
overlaps(const lm_disk_partition_t *p, uint64_t first, uint64_t blocks)
{
	return p->start < first + blocks && first < (uint64_t)p->start + p->size;
}

/*
 * B1: the label, the current microload and band and PAGE; then the disk
 * layer over the base image, which B3 and B5 write through (section 2:
 * PAGE shares no block with the band, the microload or blocks 0-2, so no
 * write reaches a block lm_boot still reads).
 */
static bool
select_partitions(boot_t *b)
{
	lm_boot_info_t *in = b->info;
	const lm_disk_label_t *l = &in->label;
	lm_disk_error_t e;
	uint32_t i;

	if ((e = lm_disk_read_label(b->cfg->base, &in->label)) != LM_DISK_OK)
		return refuse(b, "B1: the disk label is refused", e);
	if (!find_named(l, l->current_microload, &in->microload))
		return refuse(b, "B1: the label's current microload is not a "
		    "partition", 0);
	if (!find_named(l, l->current_band, &in->band))
		return refuse(b, "B1: the label's current band is not a "
		    "partition", 0);
	for (i = 0; i < l->partition_count &&
	    !lm_disk_string_equals(l, l->partitions[i].name, "PAGE"); i++)
		;
	if (i == l->partition_count)
		return refuse(b, "B1: the label has no PAGE partition", 0);
	in->page = i;
	b->page = &l->partitions[i];
	if (overlaps(b->page, 0, LM_BAND_LOW_PAGES) ||
	    overlaps(b->page, l->partitions[in->band].start,
	    l->partitions[in->band].size) ||
	    overlaps(b->page, l->partitions[in->microload].start,
	    l->partitions[in->microload].size))
		return refuse(b, "section 2: PAGE overlaps blocks 0-2, the band "
		    "or the microload", b->page->start);
	/* The name goes into every stop report (vm->band): printable only. */
	for (uint32_t c = 0; c < LM_DISK_PARTITION_NAME_CHARS; c++) {
		uint8_t ch = c < l->partitions[in->band].name.length ?
		    lm_disk_string(l, l->partitions[in->band].name)[c] : 0;

		if (ch != 0 && (ch < 040 || ch > 0176))
			return refuse(b, "B1: the band's name is not printable ASCII",
			    ch);
		in->band_name[c] = (char)ch;
	}
	in->band_name[LM_DISK_PARTITION_NAME_CHARS] = 0;
	if (b->cfg->slot_count < l->blocks)
		return refuse(b, "B1: the disk layer has fewer slots than the "
		    "label's blocks", l->blocks);
	if (!lm_disk_attach(&(lm_disk_config_t){
	    .label = l, .base = b->cfg->base, .slots = b->cfg->slots,
	    .overlay = b->cfg->overlay, .capacity = b->cfg->capacity }))
		return refuse(b, "B1: the disk layer refuses the label's geometry "
		    "or the base image", 0);
	return true;
}

/* Word `index` of the microload partition, read from the base image. */
static bool
ml_word(boot_t *b, uint64_t index, uint32_t *word)
{
	const lm_disk_partition_t *p =
	    &b->info->label.partitions[b->info->microload];
	uint64_t block = index / LM_DISK_BLOCK_WORDS;

	if (block >= p->size)
		return refuse(b, "B2: a microload section runs past the "
		    "partition", (uint32_t)block);
	if (block != b->cached) {
		b->cached = UINT32_MAX;
		if (b->cfg->base->read(b->cfg->base->ctx, p->start +
		    (uint32_t)block, 1, b->block) != 0)
			return refuse(b, "B2: the microload cannot be read",
			    p->start + (uint32_t)block);
		b->cached = (uint32_t)block;
	}
	*word = le32(b->block + LM_DISK_BYTES_PER_WORD *
	    (index % LM_DISK_BLOCK_WORDS));
	return true;
}

/* B2: the main-memory section's blocks into frames 3-6. */
static bool
main_memory(boot_t *b, uint32_t blocks, uint32_t first, uint32_t address)
{
	const lm_disk_partition_t *p =
	    &b->info->label.partitions[b->info->microload];

	if (blocks != MICROCODE_FRAMES ||
	    address != LM_AREA_ORIGIN_MICRO_CODE_SYMBOL_AREA)
		return refuse(b, "B2: the main-memory section is not 4 blocks "
		    "to address 1400", address);
	if ((uint64_t)first + blocks > p->size)
		return refuse(b, "B2: the main-memory section's blocks run past "
		    "the partition", first);
	for (uint32_t i = 0; i < blocks; i++) {
		if (b->cfg->base->read(b->cfg->base->ctx, p->start + first + i,
		    1, b->block) != 0)
			return refuse(b, "B2: the microload cannot be read",
			    p->start + first + i);
		if (load_block(MICROCODE_FIRST_FRAME + i, b->block) != LM_MEM_OK)
			return refuse_mem(b, "B2: a main-memory page cannot be "
			    "loaded");
	}
	b->cached = UINT32_MAX;
	return true;
}

/* B2: the A/M-memory section, start 0 and count 1024, into b->am. */
static bool
am_memory(boot_t *b, uint64_t pos, uint32_t start, uint32_t count)
{
	if (start >= AM_MEMORY_WORDS)
		return refuse(b, "B2: the A/M-memory section's start fails the "
		    "PROM's check", start);
	if (start != 0 || count != AM_MEMORY_WORDS)
		return refuse(b, "B2: the A/M-memory section is not start 0, "
		    "count 1024", count);
	for (uint32_t i = 0; i < count; i++)
		if (!ml_word(b, pos + SECTION_HEADER_WORDS + i, &b->am[i]))
			return false;
	return true;
}

static bool versions(boot_t *b);

/*
 * B2: walks the microload's sections to the A/M-memory section, which
 * ends it. Each section's length comes from its header in 64-bit
 * arithmetic and is bounded by the partition before the next is read, so
 * the walk ends within the partition's words / 3 sections.
 */
static bool
microload(boot_t *b)
{
	uint64_t pos = 0, length;
	uint32_t type, a1, a2, address;
	bool main_seen = false;

	b->cached = UINT32_MAX;
	for (;;) {
		if (!ml_word(b, pos, &type) || !ml_word(b, pos + 1, &a1) ||
		    !ml_word(b, pos + 2, &a2))
			return false;
		switch (type) {
		case SECTION_I_MEMORY:
			if ((uint64_t)a1 + a2 > I_MEMORY_WORDS)
				return refuse(b, "B2: an I-memory section fails the "
				    "PROM's check", a1);
			length = SECTION_HEADER_WORDS + 2u * (uint64_t)a2;
			break;
		case SECTION_D_MEMORY:
			if ((uint64_t)a1 + a2 > D_MEMORY_WORDS)
				return refuse(b, "B2: a D-memory section fails the "
				    "PROM's check", a1);
			length = SECTION_HEADER_WORDS + (uint64_t)a2;
			break;
		case SECTION_MAIN_MEMORY:
			if (main_seen)
				return refuse(b, "B2: a second main-memory section",
				    a2);
			if (!ml_word(b, pos + SECTION_HEADER_WORDS, &address) ||
			    !main_memory(b, a1, a2, address))
				return false;
			main_seen = true;
			length = SECTION_HEADER_WORDS + 1u;
			break;
		case SECTION_AM_MEMORY:
			if (!main_seen)
				return refuse(b, "B2: the microload has no "
				    "main-memory section", 0);
			return am_memory(b, pos, a1, a2) && versions(b);
		default:
			return refuse(b, "B2: an unknown microload section type "
			    "(the PROM's bad-section stop)", type);
		}
		pos += length;
	}
}

/* B2: the microload and the band name the profile's microcode version. */
static bool
versions(boot_t *b)
{
	lm_band_header_t h;
	lm_disk_error_t e;

	if (lm_q_data_type(b->am[LM_AM_A_VERSION]) != LM_DTP_FIX ||
	    lm_q_pointer(b->am[LM_AM_A_VERSION]) != LM_MICROCODE_VERSION)
		return refuse(b, "B2: the microload's A-VERSION is not the "
		    "profile's microcode version", b->am[LM_AM_A_VERSION]);
	if ((e = lm_band_read_header(b->cfg->base, &b->info->label,
	    b->info->band, &h)) != LM_DISK_OK)
		return refuse(b, "B2: the band's header cannot be read", e);
	if (h.microcode_version != LM_MICROCODE_VERSION)
		return refuse(b, "B2: the band's desired microcode version is "
		    "not the profile's", h.microcode_version);
	return true;
}

/* B3: the PROM's memory check leaves block 1 zero. */
static bool
prom_block(boot_t *b)
{
	static const uint8_t zero[LM_DISK_BLOCK_BYTES];

	return lm_disk_write_block(PROM_CHECK_BLOCK, zero) ||
	    refuse(b, "B3: block 1 cannot be written", PROM_CHECK_BLOCK);
}

/*
 * B4 and B5, one page from the band decoder: a low page into the frame of
 * its number, any other into PAGE block (start + page).
 */
static int
band_page(void *ctx, uint32_t page, const uint32_t *words)
{
	boot_t *b = ctx;
	uint8_t bytes[LM_DISK_BLOCK_BYTES];

	if (page < LM_BAND_LOW_PAGES) {
		if (lm_mem_load_frame(page, words) == LM_MEM_OK)
			return 0;
		b->sink_what = "B4: a band header page cannot be loaded";
		b->sink_has_mem = true;
		return 1;
	}
	if (page >= b->page->size) {
		b->sink_what = "B5: a band page lies past the PAGE partition";
		b->sink_address = page;
		return 1;
	}
	for (uint32_t w = 0; w < LM_PAGE_SIZE; w++)
		for (uint32_t i = 0; i < LM_DISK_BYTES_PER_WORD; i++)
			bytes[LM_DISK_BYTES_PER_WORD * w + i] =
			    (uint8_t)(words[w] >> (8u * i));
	if (lm_disk_write_block(b->page->start + page, bytes))
		return 0;
	b->sink_what = "B5: a PAGE block cannot be written (the overlay is "
	    "full)";
	b->sink_address = page;
	return 1;
}

/*
 * B4, B5: the band. Its whole format word selects the layout; only a
 * regionwise band has been checked against an export (contract P2).
 */
static bool
band(boot_t *b)
{
	const lm_disk_partition_t *p = &b->info->label.partitions[b->info->band];
	lm_disk_error_t e;
	uint32_t format;

	if (p->size <= LM_BAND_HEADER_BLOCK || b->cfg->base->read(
	    b->cfg->base->ctx, p->start + LM_BAND_HEADER_BLOCK, 1, b->block) != 0)
		return refuse(b, "B4: the band's header block cannot be read",
		    p->start + LM_BAND_HEADER_BLOCK);
	format = le32(b->block + LM_DISK_BYTES_PER_WORD * LM_BAND_FORMAT_WORD);
	if (format == LM_BAND_LAYOUT_INCREMENTAL)
		return refuse(b, "B4: an incremental band (contract P2)", format);
	if (format != LM_BAND_LAYOUT_REGIONWISE)
		return lm_machine_stop(b->vm, LM_STOP_UNIMPLEMENTED, "B4: a "
		    "page-image band; only a regionwise boot has been checked "
		    "(contract P2)", format, false);
	b->sink_what = NULL;
	e = lm_band_decode(b->cfg->base, &b->info->label, b->info->band,
	    (lm_band_sink_t){.page = band_page, .ctx = b}, &b->info->band_info);
	if (e == LM_DISK_EBAND_SINK && b->sink_what != NULL)
		return lm_machine_stop(b->vm, LM_STOP_FAULT, b->sink_what,
		    b->sink_address, b->sink_has_mem);
	if (e != LM_DISK_OK)
		return refuse(b, "B5: the band decoder refuses the band", e);
	return true;
}

/*
 * B6: W, then frames 7 to W - 1 from PAGE blocks 7 to W - 1, after B5.
 */
static bool
wired_swap_in(boot_t *b)
{
	uint8_t bytes[LM_DISK_BLOCK_BYTES];
	lm_q_t q;

	if (!read_phys(b, LM_WIRED_SIZE_ADDRESS, &q, "B6: the wired size "
	    "cannot be read"))
		return false;
	if (!lm_wired_pages(q, &b->wired))
		return refuse(b, "B6: the wired size is not a whole number of "
		    "pages", q);
	if (b->wired != LM_AREA_ORIGIN_REGION_GC_POINTER / LM_PAGE_SIZE ||
	    b->wired > b->cfg->frames - 1u || b->wired > b->page->size)
		return refuse(b, "B6: the wired size does not end at "
		    "REGION-GC-POINTER inside memory and PAGE", q);
	for (uint32_t f = SWAP_IN_FIRST_FRAME; f < b->wired; f++) {
		if (!lm_disk_read_block(b->page->start + f, bytes))
			return refuse(b, "B6: a PAGE block cannot be read",
			    b->page->start + f);
		if (load_block(f, bytes) != LM_MEM_OK)
			return refuse_mem(b, "B6: a wired page cannot be loaded");
	}
	return true;
}

/* B8 item 1: L and K for n frames. */
static void
table_size(uint32_t n, uint32_t *limit, uint32_t *mask)
{
	uint64_t l = ((uint64_t)n * 4u + LM_PAGE_SIZE - 1u) /
	    LM_PAGE_SIZE * LM_PAGE_SIZE;
	uint32_t bits = 0;

	if (l > LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA - LM_AREA_ORIGIN_PAGE_TABLE_AREA)
		l = LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA - LM_AREA_ORIGIN_PAGE_TABLE_AREA;
	*limit = (uint32_t)l;
	while (bits < 32u && (l >> bits) != 0)
		bits++;
	*mask = (uint32_t)(((UINT64_C(1) << bits) - 1u) & ~UINT64_C(1));
}

/* B7: %SYS-COM-MEMORY-SIZE and %SYS-COM-PAGE-TABLE-SIZE. */
static bool
memory_size_words(boot_t *b)
{
	return write_phys(b, LM_BAND_SYSTEM_COMMUNICATION_ADDRESS +
	    LM_SYS_COM_MEMORY_SIZE, fixnum(b->cfg->frames * LM_PAGE_SIZE),
	    "B7: the memory size cannot be written") &&
	    write_phys(b, LM_BAND_SYSTEM_COMMUNICATION_ADDRESS +
	    LM_SYS_COM_PAGE_TABLE_SIZE, fixnum(b->limit),
	    "B7: the page table size cannot be written");
}

/*
 * B9: the world's fixed-area origins must be layout.json's, since the
 * runtime's memory layout is built from that table; and the dynamic areas
 * begin after INIT-LIST-AREA's length, rounded up to the quantum. The
 * tables are in wired frames 7-8 (B6).
 */
static bool
area_origins_match(boot_t *b)
{
	lm_q_t q;
	uint64_t end;

	if (!read_phys(b, LM_BAND_SYSTEM_COMMUNICATION_ADDRESS +
	    LM_BAND_ORIGIN_POINTER_WORD, &q, "B9: the area origin pointer "
	    "cannot be read"))
		return false;
	if (lm_q_pointer(q) != LM_AREA_ORIGIN_REGION_ORIGIN)
		return refuse(b, "B9: REGION-ORIGIN is not where layout.json "
		    "places it", q);
	for (uint32_t i = 0; i < LM_FIXED_AREA_COUNT; i++) {
		if (!read_phys(b, LM_AREA_ORIGIN_REGION_ORIGIN + i, &q, "B9: a region "
		    "origin cannot be read"))
			return false;
		if (lm_q_pointer(q) != area_origins[i])
			return refuse(b, "B9: a fixed area's origin is not "
			    "layout.json's", i);
	}
	if (!read_phys(b, LM_AREA_ORIGIN_REGION_LENGTH + LM_FIXED_AREA_COUNT - 1u, &q,
	    "B9: INIT-LIST-AREA's length cannot be read"))
		return false;
	end = ((uint64_t)LM_AREA_ORIGIN_INIT_LIST_AREA + lm_q_pointer(q) +
	    LM_ADDRESS_SPACE_QUANTUM_SIZE - 1u) / LM_ADDRESS_SPACE_QUANTUM_SIZE *
	    LM_ADDRESS_SPACE_QUANTUM_SIZE;
	if (end != LM_DYNAMIC_ORIGIN)
		return refuse(b, "B9: A-V-FIRST-UNFIXED-AREA is not layout.json's "
		    "dynamic origin", lm_q_pointer(q));
	return true;
}

static uint32_t
page_field(uint32_t word)
{
	return (word >> LM_BAND_PAGE_FIELD_POSITION) &
	    ((UINT32_C(1) << LM_BAND_PAGE_FIELD_SIZE) - 1u);
}

/*
 * B5's other stop: the restore stops when a non-free region's end page,
 * its origin's page plus its used pages, is PAGE's size or more. The band
 * decoder bounded the region count by the tables, which B6 put at
 * layout.json's places (B9).
 */
static bool
region_ends(boot_t *b)
{
	for (uint32_t r = LM_BAND_FIRST_REGION;
	    r < b->info->band_info.regions && r < LM_PAGE_SIZE; r++) {
		lm_q_t origin, bits, free;

		if (!read_phys(b, LM_AREA_ORIGIN_REGION_ORIGIN + r, &origin, "B5: a "
		    "region table cannot be read") ||
		    !read_phys(b, LM_AREA_ORIGIN_REGION_BITS + r, &bits, "B5: a region "
		    "table cannot be read") ||
		    !read_phys(b, LM_AREA_ORIGIN_REGION_FREE_POINTER + r, &free, "B5: a "
		    "region table cannot be read"))
			return false;
		if (((bits >> LM_BAND_SPACE_TYPE_POSITION) &
		    ((1u << LM_BAND_SPACE_TYPE_SIZE) - 1u)) ==
		    LM_BAND_SPACE_TYPE_FREE)
			continue;
		if ((uint64_t)page_field(origin) + page_field(free +
		    LM_BAND_PAGE_ROUND) >= b->page->size)
			return refuse(b, "B5: a region ends at or past the PAGE "
			    "partition's end", r);
	}
	return true;
}

/* B8: the page hash table and the physical-page data. */
static bool
page_table(boot_t *b)
{
	const lm_paddr_t t = LM_AREA_ORIGIN_PAGE_TABLE_AREA;
	const lm_paddr_t p = LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA;
	const char *what = "B8: the page hash table cannot be written";
	uint32_t k = 0;

	for (uint32_t i = 0; i < b->limit; i++)
		if (!write_phys(b, t + i, fixnum(0), what))
			return false;
	/* Item 3: the loop from REGION-ORIGIN - 1 down writes one word. */
	if (!write_phys(b, LM_AREA_ORIGIN_REGION_ORIGIN - 1u, PPD_CLEARED, what))
		return false;
	for (uint32_t f = 0; f < b->cfg->frames; f++) {
		uint32_t r = f * LM_PAGE_SIZE;
		uint32_t e;
		bool wired = r < t + b->limit || (r >= p &&
		    r < p + b->cfg->frames) ||
		    (r >= LM_AREA_ORIGIN_ADDRESS_SPACE_MAP && r <
		    LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + (LM_AREA_ORIGIN_REGION_GC_POINTER - LM_AREA_ORIGIN_ADDRESS_SPACE_MAP));

		if (wired) {
			if (!write_phys(b, p + f, PPD_WIRED, what))
				return false;
			continue;
		}
		if ((uint64_t)LM_PHT_ENTRY_WORDS * 2u * ++k > b->limit)
			return refuse(b, "B8: more free frames than table entries",
			    f);
		e = b->limit - 2u * LM_PHT_ENTRY_WORDS * k;
		if (!write_phys(b, t + e, fixnum(
		    LM_PHT_DUMMY_PAGE << LM_PHT_VIRTUAL_PAGE_POS |
		    UINT32_C(1) << LM_PHT_VALID_POS |
		    SWAP_FLUSHABLE << LM_PHT_SWAP_STATUS_POS), what) ||
		    !write_phys(b, t + e + 1u, fixnum(
		    FREE_ACCESS_META << LM_PHT_META_BITS_POS | f), what) ||
		    !write_phys(b, p + f, e, what))
			return false;
	}
	/* Item 5, A-V-PHYSICAL-PAGE-DATA-END, is not held (state contract
	 * 1.2); the pager derives it. */
	return true;
}

static bool
phase1(boot_t *b)
{
	if (b->cfg->frames != LM_BOOT_FRAMES)
		return refuse(b, "section 2: the configured frames are not 8192 "
		    "(contract P1)", b->cfg->frames);
	if (b->cfg->base == NULL || b->cfg->base->read == NULL)
		return refuse(b, "section 2: no disk image", 0);
	if (!b->cfg->deterministic)
		return lm_machine_stop(b->vm, LM_STOP_UNIMPLEMENTED, "section 2: "
		    "a boot without deterministic time: the page-ins' clock "
		    "reads need a host clock, and none is attached (device "
		    "contract 5.1)", 0, false);
	if (lm_mem_init(b->cfg->frames) != LM_MEM_OK)
		return refuse_mem(b, "the store cannot be configured");
	table_size(b->cfg->frames, &b->limit, &b->mask);
	return select_partitions(b) && microload(b) && prom_block(b) &&
	    band(b) && wired_swap_in(b) && memory_size_words(b) &&
	    area_origins_match(b) && region_ends(b) && page_table(b);
}

/* --- Phase 2: declarations and devices ---------------------------------- */

static bool
phase2(boot_t *b)
{
	if (!lm_machine_declare_table(b->vm, LM_AREA_ORIGIN_PAGE_TABLE_AREA, b->limit,
	    b->mask, b->wired, LM_A_MEM_PHT_INDEX_LIMIT) ||
	    !lm_machine_attach_devices(b->vm))
		return false;
	lm_devices_power_on();
	/* B11: the paging partition, A-DISK-OFFSET and A-DISK-MAXIMUM. */
	lm_pager_attach(b->vm, &(lm_pager_disk_t){
		.offset = b->page->start, .pages = b->page->size,
		.transfer = lm_pager_disk_transfer,
	});
	b->vm->disk_known = true;
	b->vm->disk_maximum = b->page->size;
	return true;
}

/* --- Phase 3: A-memory --------------------------------------------------- */

static void
copy_ranges(lm_t *vm, const lm_q_t *am, const lm_a_range_t *ranges,
    size_t count)
{
	for (size_t r = 0; r < count; r++)
		for (uint32_t i = ranges[r].first;
		    i <= ranges[r].last && i < LM_A_MEMORY_WORDS; i++)
			vm->a_memory[i] = am[i];
}

static bool
phase3(boot_t *b)
{
	lm_q_t *a = b->vm->a_memory;
	const lm_disk_label_t *l = &b->info->label;
	lm_q_t nil = b->am[LM_AM_A_V_NIL], t = b->am[LM_AM_A_V_TRUE];
	uint32_t name = le32(lm_disk_string(l, l->partitions[b->info->band].name));

	copy_ranges(b->vm, b->am, lm_state_window_a, LM_STATE_WINDOW_A_RANGES);
	copy_ranges(b->vm, b->am, lm_state_compared_a,
	    LM_STATE_COMPARED_A_RANGES);
	/* B10. */
	a[LM_AM_M_FLAGS] = fixnum(BOOT_M_FLAGS);
	a[LM_AM_M_SB_SOURCE_ENABLE] = fixnum(0);
	a[LM_AM_A_TV_CURRENT_SHEET] = nil;
	a[LM_AM_A_LEXICAL_ENVIRONMENT] = nil;
	a[LM_AM_A_AMEM_EVCP_VECTOR] = nil;
	a[LM_AM_A_METER_GLOBAL_ENABLE] = nil;
	a[LM_AM_A_SG_PREVIOUS_STACK_GROUP] = nil;
	a[LM_AM_A_SELF] = lm_q_with_cdr_code(nil, 0);
	a[LM_AM_A_MOUSE_CURSOR_STATE] = fixnum(0);
	a[LM_AM_A_GC_SWITCHES] = fixnum(0);
	a[LM_AM_A_METER_DISK_COUNT] = fixnum(0);
	a[LM_AM_A_INHIBIT_SCHEDULING_FLAG] = t;
	a[LM_AM_A_INHIBIT_SCAVENGING_FLAG] = t;
	/* B11: the label's geometry and the band name's last three
	 * characters. */
	a[LM_AM_A_DISK_BLOCKS_PER_TRACK] = fixnum(l->blocks_per_track);
	a[LM_AM_A_DISK_BLOCKS_PER_CYLINDER] =
	    fixnum(l->blocks_per_track * l->heads);
	a[LM_AM_A_LOADED_BAND] = fixnum(name >> 8);
	/* Section 5: a meter, untyped like the others. */
	a[LM_AM_A_DISK_RECALIBRATE_COUNT] = BOOT_RECALIBRATIONS;
	return lm_machine_attach(b->vm);
}

/* --- Phase 4: MACH and facts before the accesses ------------------------- */

static bool
phase4(boot_t *b)
{
	lm_t *vm = b->vm;
	lm_state_t *s = &vm->state;

	if (b->am[LM_AM_A_FINDCORE_SCAN_POINTER] > b->cfg->frames ||
	    b->am[LM_AM_A_AGING_SCAN_POINTER] > b->cfg->frames)
		return refuse(b, "phase 4: a scan pointer lies past memory",
		    b->am[LM_AM_A_FINDCORE_SCAN_POINTER]);
	if (b->am[LM_AM_A_FINDCORE_SCAN_POINTER] == 0 &&
	    b->am[LM_AM_A_AGING_SCAN_POINTER] != 0)
		return refuse(b, "phase 4: the aging scan runs while the "
		    "findcore scan is 0, so no ager pass could end",
		    b->am[LM_AM_A_AGING_SCAN_POINTER]);
	s->findcore_scan = b->am[LM_AM_A_FINDCORE_SCAN_POINTER];
	s->aging_scan = b->am[LM_AM_A_AGING_SCAN_POINTER];
	for (uint32_t i = 0; i < LM_STATE_CONS_CACHE_WORDS; i++) {
		s->scons_cache[i] = b->am[LM_AM_A_SCONS_CACHE_AREA + i];
		s->lcons_cache[i] = b->am[LM_AM_A_LCONS_CACHE_AREA + i];
	}
	/* B10: the area words. */
	s->scons_cache[0] = 0;
	s->lcons_cache[0] = 0;
	for (uint32_t i = 0; i < LM_STATE_SCAV_WORDS; i++)
		s->scav[i] = b->am[LM_AM_A_SCAV_PTR + i];
	s->scav[LM_AM_A_SCAV_COUNT - LM_AM_A_SCAV_PTR] = 0;
	s->vtime = 0;
	s->next_tick = LM_STATE_TICK_US;	/* deterministic time (phase 1) */
	s->trap_ap_level = b->am[LM_AM_A_TRAP_AP_LEVEL];
	s->tv_clock_counter = b->am[LM_AM_A_TV_CLOCK_COUNTER];
	s->bus_status = BOOT_BUS_STATUS;
	/*
	 * Boot contract 5, Hidden: A 440 is also A-COPY-BAND-TEM, where the
	 * band restore leaves the block just past the band partition, as an
	 * untyped word; A 441 keeps the microload's 0. The label (B1) bounds
	 * the partition inside the disk, so the sum cannot wrap.
	 */
	s->catch_count = b->info->label.partitions[b->info->band].start +
	    b->info->label.partitions[b->info->band].size;
	s->catch_action = 0;
	vm->constants_origin = LM_AREA_ORIGIN_CONSTANTS_AREA;
	vm->constants_known = true;
	vm->nil = b->am[LM_AM_A_V_NIL];
	vm->nil_known = true;
	vm->true_value = b->am[LM_AM_A_V_TRUE];
	vm->true_known = true;
	vm->band = b->info->band_name;
	vm->events = b->cfg->events;
	return true;
}

_Static_assert(LM_AM_A_SCONS_CACHE_AREA + LM_STATE_CONS_CACHE_WORDS <=
    LM_A_MEMORY_WORDS && LM_AM_A_LCONS_CACHE_AREA +
    LM_STATE_CONS_CACHE_WORDS <= LM_A_MEMORY_WORDS &&
    LM_AM_A_SCAV_PTR + LM_STATE_SCAV_WORDS <= LM_A_MEMORY_WORDS &&
    LM_AM_A_SCAV_COUNT - LM_AM_A_SCAV_PTR < LM_STATE_SCAV_WORDS,
    "MACH's word groups lie in the A/M image");

/* --- Phase 5: guest accesses ------------------------------------------- */

/*
 * B12-B16, the interpreter's (lm_boot_enter); a stop detaches. A pager
 * halt there is a condition on which the microcode would ILLOP, which the
 * boot refuses with FAULT (contract section 2).
 */
static bool
phase5(boot_t *b)
{
	if (lm_boot_enter(b->vm))
		return true;
	if (b->vm->state.stop.reason == LM_STOP_HALT)
		b->vm->state.stop.reason = LM_STOP_FAULT;
	lm_machine_detach();
	return false;
}

bool
lm_boot(lm_t *vm, const lm_boot_config_t *config, lm_boot_info_t *info)
{
	/* The boot's working state (about 5 KB) lives only for this call. */
	boot_t b = {.vm = vm, .cfg = config, .info = info};

	lm_machine_detach();
	*vm = (lm_t){.state.stop = {.reason = LM_STOP_BUDGET}};
	*info = (lm_boot_info_t){0};
	return phase1(&b) && phase2(&b) && phase3(&b) && phase4(&b) &&
	    phase5(&b) && lm_machine_finish(vm);
}
