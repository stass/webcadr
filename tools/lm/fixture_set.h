/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_FIXTURE_SET_H
#define LM_TOOL_FIXTURE_SET_H

/*
 * The frame set F of a fixture (docs/fixtures.md section 3), computed from
 * the window's two complete exports, its touch report and the stack range
 * of its trace records. No I/O, and every refusal is a message; the
 * engine's pass (lm_fixture_engine_frames) runs the core in its one store
 * (lm/mem.h), which it leaves configured for the last image it loaded.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/pht.h"
#include "lm/state_image.h"
#include "state_records.h"

/* The most frames a fixture holds (docs/fixtures.md sections 7 and 9). */
#define LM_FIXTURE_MAX_FRAMES 64u

/* The length of a refusal message, terminating NUL included. */
#define LM_FIXTURE_MESSAGE_BYTES 160u

typedef struct lm_fixture_message {
	char text[LM_FIXTURE_MESSAGE_BYTES];
} lm_fixture_message_t;

/*
 * A complete export as the builder reads it: its memory (an unrecorded
 * frame is zero), its wired size and its page hash table. A page below
 * the wired size is in the frame of its own number, as the engine maps it
 * (lm/wired.h); any other page is looked up in the table. The table is
 * wired, so its virtual address A-V-PAGE-TABLE-AREA is also its physical
 * word address (design.md 4.3). The three registers and the wired size
 * are read through their pointer field; bits above it are ignored. `pht`
 * points back at the view: a view is set up in place and not copied.
 */
typedef struct lm_fixture_view {
	const lm_state_image_t *image;
	const lm_state_records_t *records;
	uint32_t wired;     /* the wired size, in pages */
	uint32_t table;     /* physical word address of the table */
	lm_pht_t pht;
} lm_fixture_view_t;

/*
 * Sets up *v over a complete image and its records. Refuses what lm_load
 * refuses of them: a memory that does not hold the wired size word, a
 * wired size that is not whole pages inside the paged space, table
 * registers that do not describe a table of whole entries inside both
 * configured memory and the paged space, and a mask that selects a word
 * inside an entry.
 */
bool lm_fixture_view(lm_fixture_view_t *v, const lm_state_image_t *image,
    const lm_state_records_t *records, lm_fixture_message_t *why);

/* The word at physical word address paddr, which is inside memory. */
lm_q_t lm_fixture_word(const lm_fixture_view_t *v, uint32_t paddr);

/*
 * The physical word address of the paged virtual address vaddr: through
 * its own frame when its page is wired, else through the view's table;
 * false when that names no frame of memory.
 */
bool lm_fixture_translate(const lm_fixture_view_t *v, uint32_t vaddr,
    uint32_t *paddr);

/* What the set is computed from besides the two exports. */
typedef struct lm_fixture_window {
	const uint32_t *touched;    /* the touch report: increasing, below
	                               configured frames */
	uint32_t touched_count;
	uint32_t stack_low;         /* the lowest fp of records N to M */
	uint32_t stack_high;        /* the highest sp of records N to M */
} lm_fixture_window_t;

/* F, in increasing frame order. */
typedef struct lm_fixture_set {
	uint32_t frames[LM_FIXTURE_MAX_FRAMES];
	uint32_t count;
} lm_fixture_set_t;

/*
 * Computes F = T u S u P u L over the entry and exit views (which have the
 * same configured memory); T is the touch report with the frames of the
 * entry image's instruction at pc. Refuses when the views' wired sizes
 * differ (an engine declares the entry image's once, at load, and the
 * builder translates each image by its own), and, naming the page, entry
 * or count, when the instruction's page has no frame in the entry image,
 * when a stack page has no frame in either image, when a probe does not arrive
 * at the entry the scan found, when a lookup in either table finds neither
 * its entry nor a hole or runs past the table's limit, or when F has more
 * than LM_FIXTURE_MAX_FRAMES frames.
 */
bool lm_fixture_frame_set(const lm_fixture_view_t *const views[2],
    const lm_fixture_window_t *w, lm_fixture_set_t *out,
    lm_fixture_message_t *why);

/*
 * The partial image of a fixture: v's image with its fixed sections
 * unchanged but for the partial flag, PMEM holding exactly the frames of
 * set from v's memory, and DISK with its identifier and write generation
 * and no block records. On success *bytes is a malloc'd image of *size
 * bytes, which the caller frees; on a refusal *bytes is NULL.
 */
bool lm_fixture_partial_image(const lm_fixture_view_t *v,
    const lm_fixture_set_t *set, uint8_t **bytes, size_t *size,
    lm_fixture_message_t *why);

/*
 * E (docs/fixtures.md section 3): adds to *set every frame the engine
 * reads or writes running the window from the entry view, as `lm compare`
 * runs a fixture: the partial entry image of *set is loaded with lm_load
 * and run with lm_run for `budget` (M - N) instructions. A load or run
 * that stops on a frame *set lacks (LM_MEM_ABSENT) adds that frame, and
 * the window is loaded and run again from the start; each round adds a
 * frame, so the rounds are bounded by LM_FIXTURE_MAX_FRAMES. A run that
 * reaches the budget, or stops for any other reason (an unimplemented
 * operation, a trap), ends the pass: *set then holds what the engine read
 * up to that stop. Refuses a load refused for a reason other than an
 * absent frame, an absent frame already in *set, and a set that would
 * pass LM_FIXTURE_MAX_FRAMES frames.
 */
bool lm_fixture_engine_frames(const lm_fixture_view_t *entry,
    uint32_t budget, lm_fixture_set_t *set, lm_fixture_message_t *why);

#endif
