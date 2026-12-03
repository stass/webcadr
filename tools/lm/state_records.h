/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_STATE_RECORDS_H
#define LM_TOOL_STATE_RECORDS_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/state_image.h"

/*
 * The records of a state image held in arrays: the sink of
 * lm_state_records_sink() collects them from lm_state_image_read(), and
 * the source of lm_state_records_source() hands them to
 * lm_state_image_write() in the order they came. Start from a zeroed
 * value and release it with lm_state_records_free(), whether or not the
 * read succeeded. `lm state --rewrite` and the state image fuzz target
 * both use it.
 */
typedef struct lm_state_records {
	uint32_t *frame_numbers;
	lm_q_t *words;              /* LM_STATE_FRAME_WORDS per frame */
	uint32_t frames;            /* frames received */
	uint32_t frames_expected;   /* the image's frames_recorded */
	uint32_t *block_numbers;
	uint8_t *bytes;             /* LM_STATE_BLOCK_BYTES per block */
	uint32_t blocks;            /* blocks received */
	uint32_t blocks_expected;   /* the image's blocks_recorded */
	bool out_of_memory;         /* begin could not allocate */
} lm_state_records_t;

/*
 * A sink into r. begin allocates room for the record counts of the image
 * and refuses, setting out_of_memory, when it cannot; frame and block
 * refuse a record past those counts, so a refusal with out_of_memory clear
 * means the reader delivered more than it announced.
 */
lm_state_sink_t lm_state_records_sink(lm_state_records_t *r);

/* A source over the records r received. */
lm_state_source_t lm_state_records_source(lm_state_records_t *r);

void lm_state_records_free(lm_state_records_t *r);

#endif
