/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The frame set of docs/fixtures.md section 3. Sets of frames are bitmaps
 * over configured memory, so a large touch report costs a bitmap, and the
 * frame count is checked last, as the builder's table orders it.
 */

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fixture_set.h"
#include "lm/decode.h"
#include "lm/disk_layout.h"
#include "lm/fef.h"
#include "lm/wired.h"

/* L: the system communication area's 27 words lie in its first page. */
_Static_assert(LM_BAND_SYSTEM_COMMUNICATION_ADDRESS % LM_PAGE_SIZE == 0,
    "the system communication area starts a page");
#define SYSTEM_COMMUNICATION_FRAME \
	(LM_BAND_SYSTEM_COMMUNICATION_ADDRESS >> LM_PAGE_BITS)

#define PAGED_PAGES (LM_PAGED_LIMIT >> LM_PAGE_BITS)

static void
refuse(lm_fixture_message_t *why, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));


static void
refuse(lm_fixture_message_t *why, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(why->text, sizeof why->text, fmt, ap);
	va_end(ap);
}

static lm_q_t
table_word(void *ctx, uint32_t index)
{
	const lm_fixture_view_t *v = ctx;

	return lm_fixture_word(v, v->table + index);
}

static uint32_t
memory_words(const lm_state_image_t *image)
{
	/* The reader bounds configured_frames by the store's limit, so the
	 * product fits 32 bits. */
	return image->configured_frames * LM_PAGE_SIZE;
}

bool
lm_fixture_view(lm_fixture_view_t *v, const lm_state_image_t *image,
    const lm_state_records_t *records, lm_fixture_message_t *why)
{
	const lm_q_t *a = image->a_memory;
	lm_q_t wired;
	uint64_t end;

	*v = (lm_fixture_view_t){
		.image = image,
		.records = records,
		.table = lm_q_pointer(a[LM_A_MEM_V_PAGE_TABLE_AREA]),
		.pht = {
			.mask = lm_q_pointer(a[LM_A_MEM_PHT_INDEX_MASK]),
			.limit = lm_q_pointer(a[LM_A_MEM_PHT_INDEX_LIMIT]),
			.word = table_word,
			.ctx = v,
		},
	};
	if (LM_WIRED_SIZE_ADDRESS >= memory_words(image)) {
		refuse(why, "memory of %" PRIu32 " frames does not hold the wired "
		    "size", image->configured_frames);
		return false;
	}
	wired = lm_fixture_word(v, LM_WIRED_SIZE_ADDRESS);
	if (!lm_wired_pages(wired, &v->wired)) {
		refuse(why, "the wired size %" PRIo32 " is not a whole number of "
		    "pages inside the paged space", lm_q_pointer(wired));
		return false;
	}
	end = (uint64_t)v->table + v->pht.limit;
	if (v->pht.limit < LM_PHT_ENTRY_WORDS ||
	    v->pht.limit % LM_PHT_ENTRY_WORDS != 0) {
		refuse(why, "A-PHT-INDEX-LIMIT %" PRIo32 " is not a whole "
		    "number of entries", v->pht.limit);
		return false;
	}
	/* lm_load declares no table that starts inside an entry (lm/mem.h). */
	if (v->table % LM_PHT_ENTRY_WORDS != 0) {
		refuse(why, "A-V-PAGE-TABLE-AREA %" PRIo32 " does not start at "
		    "an entry", v->table);
		return false;
	}
	/* An odd hash would start a lookup inside an entry. */
	if (v->pht.mask % LM_PHT_ENTRY_WORDS != 0) {
		refuse(why, "A-PHT-INDEX-MASK %" PRIo32 " does not select whole "
		    "entries", v->pht.mask);
		return false;
	}
	if (end > memory_words(image) || end > LM_PAGED_LIMIT) {
		refuse(why, "A-V-PAGE-TABLE-AREA %" PRIo32 " with A-PHT-INDEX-"
		    "LIMIT %" PRIo32 " runs past memory", v->table,
		    v->pht.limit);
		return false;
	}
	return true;
}

lm_q_t
lm_fixture_word(const lm_fixture_view_t *v, uint32_t paddr)
{
	const lm_state_records_t *r = v->records;
	uint32_t frame = paddr >> LM_PAGE_BITS;
	uint32_t lo = 0, hi = r->frames;

	/* The reader delivers frames in increasing order. */
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;

		if (r->frame_numbers[mid] < frame)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo < r->frames && r->frame_numbers[lo] == frame)
		return r->words[(size_t)lo * LM_STATE_FRAME_WORDS +
		    (paddr & (LM_PAGE_SIZE - 1u))];
	return 0;   /* an unrecorded frame of a complete image */
}

/*
 * The frame of a paged page, if memory has one: a wired page's own, else
 * the one the view's table names, as the engine's lookup finds it.
 */
static bool
page_frame(const lm_fixture_view_t *v, uint32_t page, uint32_t *frame)
{
	uint32_t entry, probes;

	if (page < PAGED_PAGES && lm_wired_frame(page, v->wired, frame))
		return *frame < v->image->configured_frames;
	if (page >= PAGED_PAGES ||
	    lm_pht_search(&v->pht, page, &entry, &probes) != LM_PHT_FOUND)
		return false;
	*frame = lm_pht_entry_frame(lm_fixture_word(v,
	    v->table + entry + LM_PHT_FRAME_WORD));
	return *frame < v->image->configured_frames;
}

bool
lm_fixture_translate(const lm_fixture_view_t *v, uint32_t vaddr,
    uint32_t *paddr)
{
	uint32_t frame;

	if (!page_frame(v, vaddr >> LM_PAGE_BITS, &frame))
		return false;
	*paddr = frame << LM_PAGE_BITS | (vaddr & (LM_PAGE_SIZE - 1u));
	return true;
}

static bool
has(const uint8_t *set, uint32_t frame)
{
	return (set[frame / 8] >> (frame % 8)) & 1u;
}

static void
add(uint8_t *set, uint32_t frame)
{
	set[frame / 8] |= (uint8_t)(1u << (frame % 8));
}

/* S: the frames of the stack pages, in both tables. */
static bool
add_stack(const lm_fixture_view_t *const views[2], const lm_fixture_window_t *w,
    uint8_t *set, lm_fixture_message_t *why)
{
	uint32_t first = w->stack_low >> LM_PAGE_BITS;
	uint32_t last = w->stack_high >> LM_PAGE_BITS;

	if (w->stack_low > w->stack_high)
		return true;
	/* Each page adds a frame, so a longer range cannot fit F. */
	if (last - first >= LM_FIXTURE_MAX_FRAMES) {
		refuse(why, "the stack spans %" PRIu32 " pages, more than %u "
		    "frames", last - first + 1, LM_FIXTURE_MAX_FRAMES);
		return false;
	}
	for (uint32_t page = first; page <= last; page++) {
		for (int i = 0; i < 2; i++) {
			uint32_t frame;

			if (!page_frame(views[i], page, &frame)) {
				refuse(why, "stack page %" PRIo32 " has no frame "
				    "in the %s image", page, i ? "exit" : "entry");
				return false;
			}
			add(set, frame);
		}
	}
	return true;
}

/*
 * The frames holding instruction N, which an engine reads at boundary N:
 * the entry image's halfword at pc in its function and, when that makes
 * the instruction two halfwords long, the next halfword, which may lie on
 * the next page. The reference fetched the instruction before boundary
 * N, where the touch report starts, so T holds these frames only when a
 * later fetch in the window reads the same page. A page the entry table
 * gives no frame is refused: the engine would fault on it. The second
 * halfword is included even where an engine reads it only for a long
 * branch, a conservative choice that costs at most one frame.
 */
static bool
add_halfword(const lm_fixture_view_t *v, uint32_t pc, uint8_t *set,
    uint16_t *halfword, lm_fixture_message_t *why)
{
	/* The reader bounds pc, so the sum cannot wrap (lm/state_image.h). */
	uint32_t vaddr = lm_q_pointer(v->image->mach.fef) +
	    pc / LM_FEF_HALFWORDS_PER_WORD;
	unsigned pos = (pc & 1u) != 0 ? LM_FEF_ODD_PC_POS : LM_FEF_EVEN_PC_POS;
	uint32_t paddr;

	if (!lm_fixture_translate(v, vaddr, &paddr)) {
		refuse(why, "the entry image's instruction page %" PRIo32
		    " has no frame", vaddr >> LM_PAGE_BITS);
		return false;
	}
	add(set, paddr >> LM_PAGE_BITS);
	*halfword = (uint16_t)(lm_fixture_word(v, paddr) >> pos);
	return true;
}

static bool
add_code(const lm_fixture_view_t *v, uint8_t *set, lm_fixture_message_t *why)
{
	uint32_t pc = v->image->mach.pc;
	uint16_t first, second;

	if (!add_halfword(v, pc, set, &first, why))
		return false;
	return lm_insn_length(first) == 1 ||
	    add_halfword(v, pc + 1, set, &second, why);
}

/*
 * A word reader over a view that adds the frame of each word it reads.
 * It remembers the last page it translated: the reader reads the ADL in
 * order, so a long ADL costs a hash search per page, not per word.
 */
typedef struct fef_reads {
	const lm_fixture_view_t *view;
	uint8_t *set;
	bool     failed;    /* a read found no frame ... */
	uint32_t vaddr;     /* ... for this address */
	bool     cached;    /* last_page lies in last_frame */
	uint32_t last_page;
	uint32_t last_frame;
} fef_reads_t;

static int
read_and_add(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	fef_reads_t *r = ctx;
	uint32_t page = vaddr >> LM_PAGE_BITS, paddr;

	if (!r->cached || r->last_page != page) {
		if (!lm_fixture_translate(r->view, vaddr, &paddr)) {
			r->failed = true;
			r->vaddr = vaddr;
			return 1;
		}
		r->cached = true;
		r->last_page = page;
		r->last_frame = paddr >> LM_PAGE_BITS;
		add(r->set, r->last_frame);
	}
	*out = lm_fixture_word(r->view, r->last_frame << LM_PAGE_BITS |
	    (vaddr & (LM_PAGE_SIZE - 1u)));
	return 0;
}

/*
 * The frames of the words an engine reads to open the entry image's FEF
 * at boundary N: its header words, its last word and its ADL, which the
 * reference need not read at a boundary inside the function. They are
 * found by running the engine's own reader, lm_fef_open, over the entry
 * image, so the set follows the reader. A FEF the reader rejects adds the
 * words read up to the rejection, all an engine reads before it stops
 * the same way. A word on a page the entry table gives no frame is
 * refused: the engine would fault on it.
 */
static bool
add_fef(const lm_fixture_view_t *v, uint8_t *set, lm_fixture_message_t *why)
{
	fef_reads_t reads = {.view = v, .set = set};
	lm_fef_t fef;

	/* An engine opens nothing for a fef register of another type. */
	if (lm_q_data_type(v->image->mach.fef) != LM_DTP_FEF_POINTER)
		return true;
	(void)lm_fef_open((lm_word_reader_t){read_and_add, &reads},
	    lm_q_pointer(v->image->mach.fef), &fef);
	if (reads.failed) {
		refuse(why, "the entry image's FEF word at %" PRIo32 " has no "
		    "frame", reads.vaddr);
		return false;
	}
	return true;
}

static uint32_t
count(const uint8_t *set, uint32_t frames)
{
	uint32_t n = 0;

	for (uint32_t f = 0; f < frames; f++)
		n += has(set, f) ? 1u : 0u;
	return n;
}

static const char *const image_names[2] = {"entry", "exit"};

/*
 * Adds to `set` the frames of the table words a lookup of `page` in the
 * `which` image's view v reads, from the hash's first entry to the one
 * where the lookup ends: the page's entry or, when v lacks the page, the
 * hole. When `scanned` is not NULL it is the entry the scan found for the
 * page in v, and the lookup must end there. A table in which the lookup
 * finds no hole, or runs past the limit, is refused: an engine stops
 * there with FAULT.
 */
static bool
add_lookup(const lm_fixture_view_t *v, const char *which, uint32_t page,
    const uint32_t *scanned, uint8_t *set, lm_fixture_message_t *why)
{
	uint32_t end = 0, probes = 0;
	lm_pht_end_t r = lm_pht_search(&v->pht, page, &end, &probes);

	if (r == LM_PHT_NO_HOLE) {
		refuse(why, "the %s image's probe for page %" PRIo32 " finds "
		    "neither its entry nor a hole", which, page);
		return false;
	}
	if (r == LM_PHT_PAST_LIMIT) {
		refuse(why, "the %s image's probe for page %" PRIo32 " runs "
		    "past the table's limit", which, page);
		return false;
	}
	if (scanned != NULL && (r != LM_PHT_FOUND || end != *scanned)) {
		refuse(why, "the %s image's probe for page %" PRIo32 " does "
		    "not reach its entry at %" PRIu32, which, page, *scanned);
		return false;
	}
	for (uint32_t k = lm_pht_hash(&v->pht, page); probes > 0;
	    k = lm_pht_next(&v->pht, k), probes--)
		for (uint32_t word = 0; word < LM_PHT_ENTRY_WORDS; word++)
			add(set, (v->table + k + word) >> LM_PAGE_BITS);
	return true;
}

/*
 * P from views[i]'s table: every valid entry naming a paged page in a
 * frame of T u S is found again by a probe from the page's hash. The
 * frames of the table words that probe reads join F, and so do those a
 * lookup of the page reads in the other image's table, which ends at the
 * page's entry there or, when that image lacks the page, at the hole.
 * Wired pages, and pages at or above the paged limit, are never looked
 * up; among the latter is %PHT-DUMMY-VIRTUAL-ADDRESS, under which the
 * table holds free frames. In
 * a consistent table each frame has one entry, so at most `most` entries
 * match; more are refused, which bounds the searches on an adversarial
 * table.
 */
static bool
add_probes(const lm_fixture_view_t *const views[2], int i, const uint8_t *ts,
    uint32_t most, uint8_t *set, lm_fixture_message_t *why)
{
	const lm_fixture_view_t *v = views[i];
	uint32_t matched = 0;

	for (uint32_t e = 0; e < v->pht.limit; e += LM_PHT_ENTRY_WORDS) {
		uint32_t page = lm_pht_entry_page(lm_fixture_word(v,
		    v->table + e + LM_PHT_VIRTUAL_PAGE_WORD));
		uint32_t frame = lm_pht_entry_frame(lm_fixture_word(v,
		    v->table + e + LM_PHT_FRAME_WORD));
		uint32_t own;

		if (!lm_pht_entry_valid(lm_fixture_word(v,
		    v->table + e + LM_PHT_VALID_WORD)) || page >= PAGED_PAGES ||
		    lm_wired_frame(page, v->wired, &own) ||
		    frame >= v->image->configured_frames || !has(ts, frame))
			continue;
		if (++matched > most) {
			refuse(why, "the %s image's table has more entries for "
			    "the %" PRIu32 " frames touched or on the stack than "
			    "frames", image_names[i], most);
			return false;
		}
		if (!add_lookup(v, image_names[i], page, &e, set, why) ||
		    !add_lookup(views[1 - i], image_names[1 - i], page, NULL,
		    set, why))
			return false;
	}
	return true;
}

bool
lm_fixture_frame_set(const lm_fixture_view_t *const views[2],
    const lm_fixture_window_t *w, lm_fixture_set_t *out,
    lm_fixture_message_t *why)
{
	uint32_t frames = views[0]->image->configured_frames;
	size_t bytes = frames / 8u + 1u;
	uint8_t *ts = calloc(bytes, 1), *set = calloc(bytes, 1);
	uint32_t n;
	bool ok = false;

	if (views[0]->wired != views[1]->wired) {
		refuse(why, "the entry image's wired size of %" PRIo32 " pages "
		    "differs from the exit image's %" PRIo32, views[0]->wired,
		    views[1]->wired);
		goto done;
	}
	if (ts == NULL || set == NULL) {
		refuse(why, "out of memory");
		goto done;
	}
	for (uint32_t i = 0; i < w->touched_count; i++)
		add(ts, w->touched[i]);
	if (!add_stack(views, w, ts, why) || !add_code(views[0], ts, why) ||
	    !add_fef(views[0], ts, why))
		goto done;
	/* T u S is part of F, so a larger one is refused before the scan. */
	if ((n = count(ts, frames)) > LM_FIXTURE_MAX_FRAMES) {
		refuse(why, "the frame set has %" PRIu32 " frames, more than %u",
		    n, LM_FIXTURE_MAX_FRAMES);
		goto done;
	}
	memcpy(set, ts, bytes);
	if (!add_probes(views, 0, ts, n, set, why) ||
	    !add_probes(views, 1, ts, n, set, why))
		goto done;
	if (SYSTEM_COMMUNICATION_FRAME < frames)
		add(set, SYSTEM_COMMUNICATION_FRAME);
	out->count = 0;
	for (uint32_t f = 0; f < frames; f++) {
		if (!has(set, f))
			continue;
		if (out->count < LM_FIXTURE_MAX_FRAMES)
			out->frames[out->count] = f;
		out->count++;
	}
	if (out->count > LM_FIXTURE_MAX_FRAMES) {
		refuse(why, "the frame set has %" PRIu32 " frames, more than %u",
		    out->count, LM_FIXTURE_MAX_FRAMES);
		goto done;
	}
	ok = true;
done:
	free(ts);
	free(set);
	return ok;
}
