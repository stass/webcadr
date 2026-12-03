/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The checkpoint comparison (checkpoint.h). The checkpoint is untrusted:
 * the page hash table the exclusions consult is bounded against the
 * checkpoint's memory, and a table word the checkpoint does not record
 * makes a predicate claim nothing.
 */

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "checkpoint.h"
#include "lm/address_layout.h"
#include "lm/devices.h"
#include "lm/disk_layout.h"
#include "lm/pht.h"
#include "lm/state_layout.h"
#include "lm/wired.h"
#include "lm/word.h"

/* The exclusions, numbered as in docs/state-contract.md section 5 at the
 * git tag macro-interpreter. */
enum { X1, X2, X3, X4, X5, X6, X7, X8 };

/* A virtual page field of all ones names no page: a dummy entry. */
#define DUMMY_PAGE LM_PHT_DUMMY_PAGE

/* The reference image, as the predicates read it. */
typedef struct ref {
	const lm_state_image_t *image;
	const lm_state_records_t *records;
	/*
	 * The engine's page hash table and wired size, which lm_load declared
	 * from the entry: what X6 and X8 consult is placed by the engine, not
	 * by the checkpoint.
	 */
	uint64_t table_first;
	uint64_t table_limit;
	bool wired_known;
	uint32_t wired_pages;
	/* What the table says of each configured frame (map_frames). */
	struct frame_map *frame_maps;
} ref_t;

/* What the reference's page hash table says of one frame. */
typedef struct frame_map {
	bool free;          /* a dummy entry holds it (X6) */
	bool mapped;        /* vpage is known */
	uint32_t vpage;
} frame_map_t;

static bool
recorded_index(const lm_state_records_t *r, uint32_t frame, uint32_t *at)
{
	uint32_t lo = 0, hi = r->frames;

	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2u;

		if (r->frame_numbers[mid] < frame)
			lo = mid + 1u;
		else
			hi = mid;
	}
	*at = lo;
	return lo < r->frames && r->frame_numbers[lo] == frame;
}

/* The reference's word at paddr; false when the image does not hold it. */
static bool
ref_word(const ref_t *f, uint64_t paddr, lm_q_t *out)
{
	uint64_t frame = paddr >> LM_PAGE_BITS;
	uint32_t at;

	if (frame >= f->image->configured_frames)
		return false;
	if (recorded_index(f->records, (uint32_t)frame, &at)) {
		*out = f->records->words[(uint64_t)at * LM_STATE_FRAME_WORDS +
		    (paddr & (LM_PAGE_SIZE - 1u))];
		return true;
	}
	*out = 0;
	return !lm_state_image_partial(f->image);
}

/*
 * Whether `frame` is wired: the page of its own number is wired, so its
 * virtual page is that number.
 */
static bool
wired_frame(const ref_t *f, uint32_t frame)
{
	uint32_t same;

	return f->wired_known && lm_wired_frame(frame, f->wired_pages, &same);
}

/*
 * What the reference's page hash table says of each configured frame:
 * whether a dummy entry holds it, and the virtual page of a wired frame
 * (where a virtual address is the physical one) or of the first valid
 * entry that maps it. One scan of the table per checkpoint, so a
 * checkpoint whose differing words lie in many frames costs no more.
 * False when out of memory.
 */
static bool
map_frames(ref_t *f)
{
	uint64_t first = f->table_first, limit = f->table_limit;
	uint32_t frames = f->image->configured_frames;
	uint64_t memory = (uint64_t)frames * LM_PAGE_SIZE;

	/* The reader refuses an image of no frames. */
	f->frame_maps = calloc(frames, sizeof *f->frame_maps);
	if (f->frame_maps == NULL)
		return false;
	for (uint32_t frame = 0; frame < frames; frame++)
		if (wired_frame(f, frame))
			f->frame_maps[frame] = (frame_map_t){.mapped = true,
			    .vpage = frame};
	if (first + limit > memory)
		return true;
	for (uint64_t e = 0; e + LM_PHT_ENTRY_WORDS <= limit;
	    e += LM_PHT_ENTRY_WORDS) {
		lm_q_t w0, w1;
		uint32_t frame;
		frame_map_t *m;

		if (!ref_word(f, first + e + LM_PHT_VALID_WORD, &w0) ||
		    !ref_word(f, first + e + LM_PHT_FRAME_WORD, &w1) ||
		    !lm_pht_entry_valid(w0) ||
		    (frame = lm_pht_entry_frame(w1)) >= frames)
			continue;
		m = &f->frame_maps[frame];
		/* A wired frame is not looked up in the table. */
		if (wired_frame(f, frame))
			continue;
		if (lm_pht_entry_page(w0) == DUMMY_PAGE) {
			m->free = true;
		} else if (!m->mapped) {
			m->mapped = true;
			m->vpage = lm_pht_entry_page(w0);
		}
	}
	return true;
}

/* Whether A-memory word i is in the compared set (lm/state_layout.h). */
static bool
compared_a(uint32_t i)
{
	for (size_t k = 0; k < LM_STATE_COMPARED_A_RANGES; k++)
		if (i >= lm_state_compared_a[k].first &&
		    i <= lm_state_compared_a[k].last)
			return true;
	return false;
}

/*
 * The exclusion that claims A-memory word i, or -1: X1 (M-PGF-WRITE of
 * M-FLAGS), X2, or X5 for a word outside the compared set
 * (docs/state-contract.md 1.1 and 1.2); the lm_state_t fields among the
 * X5 words are compared as MACH fields, and the catch fields (2.1) as
 * their AMEM words. The page hash table's registers and the paging
 * partition's are never claimed.
 */
static int
claim_a(uint32_t i, lm_q_t ref, lm_q_t engine)
{
	if (i == LM_STATE_X1_WORD && (ref ^ engine) == LM_STATE_X1_MASK)
		return X1;
	/* The engine's table registers: a checkpoint that moves them differs. */
	if (i == LM_A_MEM_V_PAGE_TABLE_AREA || i == LM_A_MEM_PHT_INDEX_LIMIT ||
	    i == LM_A_MEM_PHT_INDEX_MASK)
		return -1;
	/* The catch fields, lm_state_t's (engine_a), are compared; so is the
	 * paging partition the pager holds (engine_a). */
	if (i == LM_AM_A_CATCH_COUNT || i == LM_AM_A_CATCH_ACTION ||
	    i == LM_AM_A_DISK_OFFSET || i == LM_AM_A_DISK_MAXIMUM)
		return -1;
	for (size_t k = 0; k < LM_STATE_X2_COUNT; k++)
		if (i == lm_state_x2_words[k])
			return X2;
	return compared_a(i) ? -1 : X5;
}

/*
 * The exclusion that claims memory word paddr, or -1. X8's upper bound is
 * the engine's regular-PDL limit, which lm_load took from the entry and
 * lm_load checks, not a checkpoint word no comparison checks.
 */
static int
claim_mem(const ref_t *f, uint32_t paddr, lm_vaddr_t pdl_limit)
{
	const frame_map_t *m;
	uint32_t va;

	/*
	 * The words that select what X6 and X8 exclude, the table's entries
	 * and the wired size, are never excluded: a checkpoint that changes
	 * them differs, so it cannot make the exclusions hide a frame.
	 */
	if (paddr == LM_WIRED_SIZE_ADDRESS || (paddr >= f->table_first &&
	    paddr - f->table_first < f->table_limit))
		return -1;
	if (paddr >= LM_STATE_X3_FIRST && paddr <= LM_STATE_X3_LAST)
		return X3;
	m = &f->frame_maps[paddr >> LM_PAGE_BITS];
	if (m->free)
		return X6;
	if (!m->mapped)
		return -1;
	va = m->vpage << LM_PAGE_BITS | (paddr & (LM_PAGE_SIZE - 1u));
	/* X8, the running stack group: regular-PDL words above sp. */
	if (va > f->image->mach.sp && va < pdl_limit)
		return X8;
	return -1;
}

static void
differ(lm_checkpoint_result_t *out, int claimed, lm_diff_t d)
{
	if (claimed >= 0) {
		out->absorbed[claimed]++;
		return;
	}
	if (out->shown_count < LM_CHECKPOINT_SHOWN)
		out->shown[out->shown_count++] = d;
	out->differences++;
}

static void
mach_field(lm_checkpoint_result_t *out, const char *name, uint64_t ref,
    uint64_t engine)
{
	if (ref != engine)
		differ(out, -1, (lm_diff_t){LM_DIFF_MACH, name, 0, ref, engine});
}

static void
compare_mach(const lm_t *vm, const lm_state_mach_t *entry,
    const lm_state_mach_t *m, lm_checkpoint_result_t *out)
{
	const lm_state_t *s = &vm->state;

	mach_field(out, "icount", m->icount, s->icount);
	mach_field(out, "vtime", m->vtime, s->vtime);
	mach_field(out, "next_tick", m->next_tick, s->next_tick);
	mach_field(out, "timer_due", m->timer_due, s->timer_due);
	mach_field(out, "events_delivered", m->events_delivered,
	    s->events_delivered);
	mach_field(out, "flags", m->flags, entry->flags);
	mach_field(out, "fef", m->fef, s->fef);
	mach_field(out, "pc", m->pc, s->pc);
	mach_field(out, "ap", m->ap, s->ap);
	mach_field(out, "ipmark", m->ipmark, s->ipmark);
	mach_field(out, "sp", m->sp, s->sp);
	mach_field(out, "sb", m->sb, s->sb);
	mach_field(out, "t", m->t, s->t);
	mach_field(out, "trap_ap_level", m->trap_ap_level, s->trap_ap_level);
	mach_field(out, "processor_flags", m->processor_flags,
	    s->sb_request ? LM_STATE_PROCESSOR_SB_REQUEST : 0u);
	for (uint32_t i = 0; i < LM_STATE_CONS_CACHE_WORDS; i++)
		mach_field(out, "scons_cache", m->scons_cache[i],
		    s->scons_cache[i]);
	for (uint32_t i = 0; i < LM_STATE_CONS_CACHE_WORDS; i++)
		mach_field(out, "lcons_cache", m->lcons_cache[i],
		    s->lcons_cache[i]);
	mach_field(out, "findcore_scan", m->findcore_scan, s->findcore_scan);
	mach_field(out, "aging_scan", m->aging_scan, s->aging_scan);
	for (uint32_t i = 0; i < LM_STATE_SCAV_WORDS; i++)
		mach_field(out, "scav", m->scav[i], s->scav[i]);
	mach_field(out, "tv_clock_counter", m->tv_clock_counter,
	    s->tv_clock_counter);
	mach_field(out, "bus_status", m->bus_status, s->bus_status);
}

/*
 * The engine's A-memory word i: the catch fields are lm_state_t's, the
 * paging partition's words are the pager's declaration as lm_save writes
 * them (0 and 0 when none), a compared word is the machine's (lm_t's
 * a_memory), any other the entry image's, which the engine holds
 * elsewhere (lm_state_t, lm_t's facts, the funnel's table) or not at all.
 */
static lm_q_t
engine_a(const lm_t *vm, const lm_state_image_t *entry, uint32_t i)
{
	const lm_paging_partition_t *partition = lm_disk_paging();

	if (i == LM_AM_A_CATCH_COUNT)
		return vm->state.catch_count;
	if (i == LM_AM_A_CATCH_ACTION)
		return vm->state.catch_action;
	if (i == LM_AM_A_DISK_OFFSET)
		return partition != NULL ? partition->offset : 0;
	if (i == LM_AM_A_DISK_MAXIMUM)
		return partition != NULL ? partition->pages : 0;
	return compared_a(i) ? vm->a_memory[i] : entry->a_memory[i];
}

static void
compare_a(const lm_t *vm, const lm_state_image_t *entry,
    const lm_state_image_t *ck, lm_checkpoint_result_t *out)
{
	for (uint32_t i = 0; i < LM_STATE_A_WORDS; i++) {
		lm_q_t r = ck->a_memory[i];
		lm_q_t e = engine_a(vm, entry, i);

		if (r != e)
			differ(out, claim_a(i, r, e),
			    (lm_diff_t){LM_DIFF_AMEM, NULL, i, r, e});
	}
}

_Static_assert(LM_STATE_A_WORDS == LM_A_MEMORY_WORDS,
    "the checkpoint's A-memory is the machine's size");

/*
 * The present frames of an image: all of them for a complete image, else
 * the recorded ones. The two sets are equal when their sizes are, and,
 * when both are partial, their (increasing) members.
 */
static bool
same_presence(const lm_state_image_t *a, const lm_state_records_t *ar,
    const lm_state_image_t *b, const lm_state_records_t *br)
{
	uint32_t na = lm_state_image_partial(a) ? ar->frames :
	    a->configured_frames;
	uint32_t nb = lm_state_image_partial(b) ? br->frames :
	    b->configured_frames;

	if (a->configured_frames != b->configured_frames || na != nb)
		return false;
	return !lm_state_image_partial(a) || !lm_state_image_partial(b) ||
	    memcmp(ar->frame_numbers, br->frame_numbers,
	    (size_t)na * sizeof ar->frame_numbers[0]) == 0;
}

static bool
compare_memory(const ref_t *f, lm_vaddr_t pdl_limit, lm_checkpoint_result_t *out)
{
	const lm_state_image_t *ck = f->image;
	const lm_state_records_t *r = f->records;
	bool partial = lm_state_image_partial(ck);
	uint32_t frames = partial ? r->frames : ck->configured_frames;
	uint32_t next = 0;

	for (uint32_t i = 0; i < frames; i++) {
		uint32_t frame = partial ? r->frame_numbers[i] : i;
		const lm_q_t *words = NULL;

		if (next < r->frames && r->frame_numbers[next] == frame)
			words = &r->words[(uint64_t)next++ * LM_STATE_FRAME_WORDS];
		for (uint32_t w = 0; w < LM_PAGE_SIZE; w++) {
			uint32_t pa = frame << LM_PAGE_BITS | w;
			lm_q_t ref = words != NULL ? words[w] : 0, engine;

			if (lm_mem_read_phys(pa, &engine) != LM_MEM_OK) {
				out->refused = "the engine cannot read a frame "
				    "the checkpoint holds";
				return false;
			}
			if (ref != engine)
				differ(out, claim_mem(f, pa, pdl_limit),
				    (lm_diff_t){LM_DIFF_MEM, NULL, pa, ref, engine});
		}
	}
	return true;
}

/* The engine's disk is the entry's: no transfer happens in these runs. */
static void
compare_disk(const lm_state_image_t *entry, const lm_state_records_t *er,
    const lm_state_image_t *ck, const lm_state_records_t *cr,
    lm_checkpoint_result_t *out)
{
	if (ck->write_generation != entry->write_generation)
		differ(out, -1, (lm_diff_t){LM_DIFF_DISK, "write generation", 0,
		    ck->write_generation, entry->write_generation});
	if (memcmp(ck->overlay, entry->overlay, sizeof ck->overlay) != 0)
		differ(out, -1, (lm_diff_t){LM_DIFF_DISK, "overlay", 0, 0, 0});
	if (cr->blocks != er->blocks) {
		differ(out, -1, (lm_diff_t){LM_DIFF_DISK, "blocks recorded", 0,
		    cr->blocks, er->blocks});
		return;
	}
	for (uint32_t i = 0; i < cr->blocks; i++) {
		const uint8_t *rb = &cr->bytes[(uint64_t)i * LM_STATE_BLOCK_BYTES];
		const uint8_t *eb = &er->bytes[(uint64_t)i * LM_STATE_BLOCK_BYTES];

		if (cr->block_numbers[i] != er->block_numbers[i])
			differ(out, -1, (lm_diff_t){LM_DIFF_DISK, "block number",
			    i, cr->block_numbers[i], er->block_numbers[i]});
		else if (memcmp(rb, eb, LM_STATE_BLOCK_BYTES) != 0)
			differ(out, -1, (lm_diff_t){LM_DIFF_DISK, "block",
			    cr->block_numbers[i], 0, 0});
	}
}

static void
devs_field(lm_checkpoint_result_t *out, const char *name, uint32_t index,
    uint64_t ref, uint64_t engine)
{
	if (ref != engine)
		differ(out, -1, (lm_diff_t){LM_DIFF_DEVS, name, index, ref, engine});
}

/*
 * The checkpoint's device record against the engine's device state, field
 * by field (state contract 2.3); false, refusing, when a part of the
 * engine's is unknown. The record is static: it holds the TV memory.
 */
static bool
compare_devs(const lm_device_record_t *r, lm_checkpoint_result_t *out)
{
	static lm_device_record_t e;

	if (!lm_devices_save(&e)) {
		out->refused = "it holds a device record and a part of the "
		    "engine's device state is unknown";
		return false;
	}
	devs_field(out, "tv_control", 0, r->tv_control, e.tv_control);
	devs_field(out, "iob_csr", 0, r->iob_csr, e.iob_csr);
	devs_field(out, "mouse", 0, r->mouse[0], e.mouse[0]);
	devs_field(out, "mouse", 1, r->mouse[1], e.mouse[1]);
	devs_field(out, "chaos_address", 0, r->chaos_address, e.chaos_address);
	devs_field(out, "chaos_enables", 0, r->chaos_enables, e.chaos_enables);
	devs_field(out, "rx_len", 0, r->rx_len, e.rx_len);
	devs_field(out, "rx_next", 0, r->rx_next, e.rx_next);
	devs_field(out, "tx_len", 0, r->tx_len, e.tx_len);
	devs_field(out, "clock_latch", 0, r->clock_latch, e.clock_latch);
	for (uint32_t i = 0; i < LM_DEVICE_RECORD_BUFFER_SLOTS; i++) {
		devs_field(out, "rx_words", i, r->rx_words[i], e.rx_words[i]);
		devs_field(out, "tx_words", i, r->tx_words[i], e.tx_words[i]);
	}
	for (uint32_t i = 0; i < LM_TV_MEMORY_WORDS; i++)
		devs_field(out, "tv", i, r->tv[i], e.tv[i]);
	return true;
}

void
lm_checkpoint_compare(const lm_t *vm, const lm_state_image_t *entry,
    const lm_state_records_t *entry_records, const lm_state_image_t *ck,
    const lm_state_records_t *ck_records, lm_checkpoint_result_t *out)
{
	const lm_q_t *a = entry->a_memory;
	const ref_t e = {.image = entry, .records = entry_records};
	ref_t f = {.image = ck, .records = ck_records,
	    .table_first = lm_q_pointer(a[LM_A_MEM_V_PAGE_TABLE_AREA]),
	    .table_limit = lm_q_pointer(a[LM_A_MEM_PHT_INDEX_LIMIT])};
	lm_q_t wired;
	bool ok;

	f.wired_known = ref_word(&e, LM_WIRED_SIZE_ADDRESS, &wired) &&
	    lm_wired_pages(wired, &f.wired_pages);

	out->refused = NULL;
	out->differences = 0;
	out->shown_count = 0;
	if (!same_presence(entry, entry_records, ck, ck_records)) {
		out->refused = "its present frames differ from the engine's";
		return;
	}
	compare_mach(vm, &entry->mach, &ck->mach, out);
	compare_a(vm, entry, ck, out);
	/* A checkpoint without DEVS does not compare device state (2.3). */
	if (ck->has_devices && !compare_devs(&ck->devices, out))
		return;
	if (!map_frames(&f)) {
		out->refused = "out of memory";
		return;
	}
	ok = compare_memory(&f, vm->pdl_limit, out);
	free(f.frame_maps);
	if (!ok)
		return;
	compare_disk(entry, entry_records, ck, ck_records, out);
}

void
lm_checkpoint_print_diff(FILE *out, const lm_diff_t *d)
{
	switch (d->where) {
	case LM_DIFF_MACH:
		fprintf(out, "  MACH %s: reference %" PRIo64 ", engine %" PRIo64
		    "\n", d->name, d->ref, d->engine);
		break;
	case LM_DIFF_AMEM:
		fprintf(out, "  A-memory %" PRIo32 ": reference %011" PRIo64
		    ", engine %011" PRIo64 "\n", d->address, d->ref, d->engine);
		break;
	case LM_DIFF_MEM:
		fprintf(out, "  memory %08" PRIo32 ": reference %011" PRIo64
		    ", engine %011" PRIo64 "\n", d->address, d->ref, d->engine);
		break;
	case LM_DIFF_DISK:
		fprintf(out, "  disk %s %" PRIo32 ": reference %" PRIo64
		    ", engine %" PRIo64 "\n", d->name, d->address, d->ref,
		    d->engine);
		break;
	case LM_DIFF_DEVS:
		fprintf(out, "  DEVS %s %" PRIo32 ": reference %" PRIo64
		    ", engine %" PRIo64 "\n", d->name, d->address, d->ref,
		    d->engine);
		break;
	}
}

void
lm_checkpoint_print_absorbed(FILE *out, const lm_checkpoint_result_t *r)
{
	fputs("absorbed:", out);
	for (unsigned i = 0; i < LM_EXCLUSIONS; i++)
		fprintf(out, " X%u %" PRIu64, i + 1u, r->absorbed[i]);
	fputc('\n', out);
}
