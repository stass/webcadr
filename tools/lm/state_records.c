/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#include <stdlib.h>
#include <string.h>

#include "state_records.h"

static bool
records_begin(void *ctx, const lm_state_image_t *image)
{
	lm_state_records_t *r = ctx;
	/* The reader bounds both counts, so the products cannot overflow. */
	size_t nf = image->frames_recorded, nb = image->blocks_recorded;

	r->frames_expected = image->frames_recorded;
	r->blocks_expected = image->blocks_recorded;
	/* +1: a count of zero still allocates. */
	r->frame_numbers = calloc(nf + 1, sizeof *r->frame_numbers);
	r->words = calloc(nf * LM_STATE_FRAME_WORDS + 1, sizeof *r->words);
	r->block_numbers = calloc(nb + 1, sizeof *r->block_numbers);
	r->bytes = calloc(nb * LM_STATE_BLOCK_BYTES + 1, 1);
	r->out_of_memory = r->frame_numbers == NULL || r->words == NULL ||
	    r->block_numbers == NULL || r->bytes == NULL;
	return !r->out_of_memory;
}

static bool
records_frame(void *ctx, uint32_t frame,
    const lm_q_t words[LM_STATE_FRAME_WORDS])
{
	lm_state_records_t *r = ctx;

	if (r->frames >= r->frames_expected)
		return false;
	r->frame_numbers[r->frames] = frame;
	memcpy(r->words + (size_t)r->frames * LM_STATE_FRAME_WORDS, words,
	    LM_STATE_FRAME_WORDS * sizeof *words);
	r->frames++;
	return true;
}

static bool
records_block(void *ctx, uint32_t block,
    const uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	lm_state_records_t *r = ctx;

	if (r->blocks >= r->blocks_expected)
		return false;
	r->block_numbers[r->blocks] = block;
	memcpy(r->bytes + (size_t)r->blocks * LM_STATE_BLOCK_BYTES, bytes,
	    LM_STATE_BLOCK_BYTES);
	r->blocks++;
	return true;
}

static bool
records_source_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	const lm_state_records_t *r = ctx;

	if (index >= r->frames)
		return false;
	*frame = r->frame_numbers[index];
	memcpy(words, r->words + (size_t)index * LM_STATE_FRAME_WORDS,
	    LM_STATE_FRAME_WORDS * sizeof *words);
	return true;
}

static bool
records_source_block(void *ctx, uint32_t index, uint32_t *block,
    uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	const lm_state_records_t *r = ctx;

	if (index >= r->blocks)
		return false;
	*block = r->block_numbers[index];
	memcpy(bytes, r->bytes + (size_t)index * LM_STATE_BLOCK_BYTES,
	    LM_STATE_BLOCK_BYTES);
	return true;
}

lm_state_sink_t
lm_state_records_sink(lm_state_records_t *r)
{
	/* The records hold exactly what was delivered, so absence survives. */
	return (lm_state_sink_t){records_begin, records_frame, records_block,
	    r, true};
}

lm_state_source_t
lm_state_records_source(lm_state_records_t *r)
{
	return (lm_state_source_t){records_source_frame,
	    records_source_block, r};
}

void
lm_state_records_free(lm_state_records_t *r)
{
	free(r->frame_numbers);
	free(r->words);
	free(r->block_numbers);
	free(r->bytes);
}
