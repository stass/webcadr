/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the state image reader and writer.
 *
 * Input: an image. The reader sees it twice: as given, and repaired so
 * that random bytes can reach the section decoders, which run only after
 * the digest matches: the repair writes the input's size into the header's
 * size field and the SHA-256 of all but the last 48 bytes into the last 32,
 * where END's digest lies when END is last. Whenever the reader accepts an
 * image, the records it delivers must be in order and in range, and the
 * writer must reproduce the image byte for byte from them.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "lm/state_image.h"

#define MAX_INPUT (1u << 20)

typedef struct records {
	const lm_state_image_t *image;
	uint32_t *frame_numbers;
	lm_q_t *words;
	uint32_t frames;
	uint32_t *block_numbers;
	uint8_t *bytes;
	uint32_t blocks;
} records_t;

static bool
records_begin(void *ctx, const lm_state_image_t *image)
{
	records_t *r = ctx;
	size_t nf = image->frames_recorded, nb = image->blocks_recorded;

	r->image = image;
	r->frame_numbers = calloc(nf + 1, sizeof *r->frame_numbers);
	r->words = calloc(nf * LM_STATE_FRAME_WORDS + 1, sizeof *r->words);
	r->block_numbers = calloc(nb + 1, sizeof *r->block_numbers);
	r->bytes = calloc(nb * LM_STATE_BLOCK_BYTES + 1, 1);
	return r->frame_numbers && r->words && r->block_numbers && r->bytes;
}

static bool
records_frame(void *ctx, uint32_t frame, const lm_q_t words[LM_STATE_FRAME_WORDS])
{
	records_t *r = ctx;
	bool zero = true;

	if (r->frames >= r->image->frames_recorded ||
	    frame >= r->image->configured_frames ||
	    (r->frames > 0 && frame <= r->frame_numbers[r->frames - 1]))
		abort();
	for (uint32_t w = 0; w < LM_STATE_FRAME_WORDS; w++)
		zero = zero && words[w] == 0;
	if (zero)
		abort();
	r->frame_numbers[r->frames] = frame;
	memcpy(r->words + (size_t)r->frames * LM_STATE_FRAME_WORDS, words,
	    LM_STATE_FRAME_WORDS * sizeof *words);
	r->frames++;
	return true;
}

static bool
records_block(void *ctx, uint32_t block, const uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	records_t *r = ctx;

	if (r->blocks >= r->image->blocks_recorded ||
	    block >= r->image->ident.disk_blocks ||
	    (r->blocks > 0 && block <= r->block_numbers[r->blocks - 1]))
		abort();
	r->block_numbers[r->blocks] = block;
	memcpy(r->bytes + (size_t)r->blocks * LM_STATE_BLOCK_BYTES, bytes,
	    LM_STATE_BLOCK_BYTES);
	r->blocks++;
	return true;
}

static bool
source_frame(void *ctx, uint32_t index, uint32_t *frame,
    lm_q_t words[LM_STATE_FRAME_WORDS])
{
	const records_t *r = ctx;

	if (index >= r->frames)
		return false;
	*frame = r->frame_numbers[index];
	memcpy(words, r->words + (size_t)index * LM_STATE_FRAME_WORDS,
	    LM_STATE_FRAME_WORDS * sizeof *words);
	return true;
}

static bool
source_block(void *ctx, uint32_t index, uint32_t *block,
    uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	const records_t *r = ctx;

	if (index >= r->blocks)
		return false;
	*block = r->block_numbers[index];
	memcpy(bytes, r->bytes + (size_t)index * LM_STATE_BLOCK_BYTES,
	    LM_STATE_BLOCK_BYTES);
	return true;
}

static void
check(const uint8_t *data, size_t size)
{
	lm_state_image_t image;
	records_t r = {0};
	lm_state_sink_t sink = {records_begin, records_frame, records_block, &r};
	lm_state_source_t source = {source_frame, source_block, &r};

	if (lm_state_image_read(data, size, &image, &sink) == LM_STATE_OK) {
		uint8_t *out = malloc(size);
		size_t written = 0;

		if (out == NULL ||
		    r.frames != image.frames_recorded ||
		    r.blocks != image.blocks_recorded ||
		    lm_state_image_write(&image, &source, out, size, &written) !=
		    LM_STATE_OK ||
		    written != size || memcmp(out, data, size) != 0)
			abort();
		free(out);
	}
	free(r.frame_numbers);
	free(r.words);
	free(r.block_numbers);
	free(r.bytes);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	uint8_t *fixed;

	if (size > MAX_INPUT)
		return 0;
	check(data, size);
	if (size < LM_STATE_IMAGE_HEADER_BYTES + LM_STATE_SECTION_HEADER_BYTES +
	    LM_SHA256_BYTES)
		return 0;
	if ((fixed = malloc(size)) == NULL)
		return 0;
	memcpy(fixed, data, size);
	for (unsigned i = 0; i < 8; i++)
		fixed[16 + i] = (uint8_t)((uint64_t)size >> (8u * i));
	lm_sha256(fixed, size - LM_SHA256_BYTES - LM_STATE_SECTION_HEADER_BYTES,
	    fixed + size - LM_SHA256_BYTES);
	check(fixed, size);
	free(fixed);
	return 0;
}
