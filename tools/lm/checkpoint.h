/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_CHECKPOINT_H
#define LM_TOOL_CHECKPOINT_H

/*
 * The full-state comparison of a checkpoint (docs/lockstep.md 5.3 at the
 * git tag macro-interpreter): the engine's state against a reference
 * image at the same boundary, bit for bit, less the exclusions X1 to X8
 * of docs/state-contract.md section 5 at that tag.
 *
 * The engine's state is the machine (lm_t, its A-memory included, and the
 * store of lm/mem.h) and what lm_load kept beside it from the entry image
 * and no layer owns yet: the MACH flags, which lm_state_t has no field
 * for, the A-memory words outside the compared set, the page hash table's
 * place and the disk section. In order: every MACH field;
 * every A-memory word; every frame the checkpoint records, and for a complete
 * checkpoint every other frame against zero; the disk write generation,
 * overlay and recorded blocks.
 *
 * An exclusion is a predicate asked only about a location that differs,
 * deciding from the reference image alone; the first that claims the
 * location absorbs the difference and counts it. X4 and X8's stack groups
 * that are not running claim nothing until the stack-group layout is in
 * the core (plan S3.7); X7 (budget, stop) is not serialized, so it never
 * meets a difference.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/interp.h"
#include "lm/state_image.h"
#include "state_records.h"

#define LM_EXCLUSIONS 8u
#define LM_CHECKPOINT_SHOWN 16u

typedef enum lm_diff_where {
	LM_DIFF_MACH,   /* name: the field */
	LM_DIFF_AMEM,   /* address: the A-memory index */
	LM_DIFF_MEM,    /* address: the physical word address */
	LM_DIFF_DISK,   /* name: the item; address: the block, if one */
	LM_DIFF_DEVS,   /* name: the device record field; address: its index */
} lm_diff_where_t;

typedef struct lm_diff {
	lm_diff_where_t where;
	const char *name;
	uint32_t address;
	uint64_t ref;
	uint64_t engine;
} lm_diff_t;

typedef struct lm_checkpoint_result {
	const char *refused;     /* the checkpoint does not fit the engine */
	uint64_t differences;    /* differences no exclusion claims */
	uint32_t shown_count;
	lm_diff_t shown[LM_CHECKPOINT_SHOWN];   /* the first, in order */
	uint64_t absorbed[LM_EXCLUSIONS];       /* by X1 to X8 */
} lm_checkpoint_result_t;

/*
 * Compares the engine (vm, the store, and the entry image and its records
 * lm_load read) with the checkpoint `ck` and its records, adding absorbed
 * differences to *out's counts. The checkpoint must carry the entry's
 * IDNT and stand at the engine's boundary (the caller checks both). A
 * checkpoint with other configured memory or other present frames than
 * the engine's sets `refused`, and so does a checkpoint holding a device
 * record (DEVS) when a part of the engine's device state is unknown; one
 * without DEVS compares no device state (docs/state-contract.md 2.3).
 */
void lm_checkpoint_compare(const lm_t *vm, const lm_state_image_t *entry,
    const lm_state_records_t *entry_records, const lm_state_image_t *ck,
    const lm_state_records_t *ck_records, lm_checkpoint_result_t *out);

/* Prints d as one indented line: where, the reference's value, the engine's. */
void lm_checkpoint_print_diff(FILE *out, const lm_diff_t *d);

/* Prints `absorbed:` and the count of each exclusion, X1 to X8, as a line. */
void lm_checkpoint_print_absorbed(FILE *out,
    const lm_checkpoint_result_t *r);

#endif
