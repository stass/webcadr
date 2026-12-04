/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the state image reader (lm/state_image.h): every
 * input goes through lm_state_image_read() in a machine of 4 frames and a
 * disk of 8 blocks, the samples' machine, with a host limit of 1 MiB,
 * well below the maximum image. An accepted image is read into a machine
 * and written again, and must come back byte-identical. The corpus is
 * the reader-rule samples (tests/fuzz/state-image-seeds).
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/state_image.h"

#define FRAMES 4u
#define DISK_BLOCKS 8u
#define LIMIT (1u << 20)

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static lm_cadr_t cpu;
static uint32_t words[FRAMES * LM_STATE_FRAME_WORDS];
static uint8_t out[LIMIT];

static const uint8_t *
block(const void *context, uint32_t i, uint32_t *number)
{
	return lm_state_view_block(context, i, number);
}

static void
round_trip(const uint8_t *data, size_t size, const lm_state_view_t *view)
{
	static void *storage;
	lm_cadr_physical_t memory = { .words = words, .frames = lm_state_view_configured_frames(view) };
	uint8_t present[(FRAMES + 7) / 8] = { 0 };
	lm_state_identity_t identity;
	lm_state_source_t source;
	size_t written = 0;

	if (storage == NULL && (storage = malloc(lm_cadr_fetch_size())) == NULL)
		abort();
	if (memory.frames > FRAMES)
		return; /* a load refuses another configured count (state contract 5) */
	lm_cadr_init(&cpu, lm_cadr_fetch_init(storage, lm_cadr_fetch_size()));
	lm_state_view_cpu(view, &cpu);
	memset(words, 0, sizeof words);
	for (uint32_t i = 0; i < lm_state_view_frames(view); i++) {
		uint32_t number;
		const uint8_t *w = lm_state_view_frame(view, i, &number);

		for (uint32_t k = 0; k < LM_STATE_FRAME_WORDS; k++)
			memcpy(&words[number * LM_STATE_FRAME_WORDS + k], w + 4 * k, 4); /* little-endian host */
		present[number / 8] |= (uint8_t)(1u << (number % 8));
	}
	lm_state_view_identity(view, &identity);
	source = (lm_state_source_t){
		.identity = &identity, .cpu = &cpu, .memory = &memory,
		.present = lm_state_view_partial(view) ? present : NULL,
		.omit_imem = view->payload[LM_STATE_SECTION_IMEM] == NULL,
		.omit_dmem = view->payload[LM_STATE_SECTION_DMEM] == NULL,
		.blocks = { .count = lm_state_view_blocks(view), .context = view, .record = block },
		.devs = lm_state_view_devs(view),
	};
	lm_state_view_disk(view, &source.disk);
	if (lm_state_image_write(&source, out, sizeof out, &written) != LM_STATE_OK || written != size)
		abort();
	/*
	 * An omitted IMEM or DMEM is supplied at load; this machine has none,
	 * so IDNT's digests differ and only a complete image compares whole.
	 */
	if (!source.omit_imem && !source.omit_dmem && memcmp(out, data, size) != 0)
		abort();
}

static uint8_t repaired[LIMIT];

/*
 * Reads the input as given, then with its header's file size and END
 * digest made to fit it, so a mutation reaches the section rules instead
 * of stopping at F1 or D1.
 */
int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	lm_state_bounds_t bounds = { .limit = LIMIT, .frames = FRAMES, .disk_blocks = DISK_BLOCKS };
	lm_state_view_t view;

	if (lm_state_image_read(data, size, &bounds, &view) == LM_STATE_OK)
		round_trip(data, size, &view);
	if (size < LM_STATE_HEADER_SIZE + LM_STATE_SECTION_SIZE + LM_STATE_END_SIZE || size > LIMIT)
		return 0;
	memcpy(repaired, data, size);
	for (uint32_t i = 0; i < 8; i++)
		repaired[LM_STATE_HEADER_SIZE_AT + i] = (uint8_t)((uint64_t)size >> (8 * i));
	lm_sha256(repaired, size - LM_STATE_SECTION_SIZE - LM_STATE_END_SIZE, repaired + size - LM_STATE_END_SIZE);
	if (lm_state_image_read(repaired, size, &bounds, &view) == LM_STATE_OK)
		round_trip(repaired, size, &view);
	return 0;
}
