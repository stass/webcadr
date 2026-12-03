/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_FIXTURE_SET_H
#define LM_TOOL_FIXTURE_SET_H

/*
 * The frame set F of a fixture (docs/fixtures.md section 3), computed from
 * the window's two complete exports, its touch report and the stack range
 * of its trace records. Pure: no I/O, and every refusal is a message.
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
 * frame is zero) and its page hash table. The table is wired, so its
 * virtual address A-V-PAGE-TABLE-AREA is also its physical word address
 * (design.md 4.3). The three registers are read through their pointer
 * field; bits above it are ignored. `pht` points back at the view: a view
 * is set up in place and not copied.
 */
typedef struct lm_fixture_view {
	const lm_state_image_t *image;
	const lm_state_records_t *records;
	uint32_t table;     /* physical word address of the table */
	lm_pht_t pht;
} lm_fixture_view_t;

/*
 * Sets up *v over a complete image and its records. Refuses when the
 * table registers do not describe a table of whole entries inside both
 * configured memory and the paged space, or a mask that selects a word
 * inside an entry.
 */
bool lm_fixture_view(lm_fixture_view_t *v, const lm_state_image_t *image,
    const lm_state_records_t *records, lm_fixture_message_t *why);

/* The word at physical word address paddr, which is inside memory. */
lm_q_t lm_fixture_word(const lm_fixture_view_t *v, uint32_t paddr);

/*
 * The physical word address of the paged virtual address vaddr through
 * the view's table; false when the table names no frame of memory for
 * its page.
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
 * entry image's instruction at pc. Refuses, naming the page, entry or
 * count, when the instruction's page has no frame in the entry table, when
 * a stack page has no frame in either table, when a probe does not arrive
 * at the entry the scan found, when a lookup in either table finds neither
 * its entry nor a hole or runs past the table's limit, or when F has more
 * than LM_FIXTURE_MAX_FRAMES frames.
 */
bool lm_fixture_frame_set(const lm_fixture_view_t *const views[2],
    const lm_fixture_window_t *w, lm_fixture_set_t *out,
    lm_fixture_message_t *why);

#endif
