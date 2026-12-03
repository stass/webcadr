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
 * writer must reproduce the image byte for byte from them. The records
 * are collected as `lm state --rewrite` collects them
 * (tools/lm/state_records.h). An accepted image is then loaded
 * (lm/load.h): a load either refuses with a FAULT report or leaves a
 * machine whose regular PDL brackets its frame pointers.
 */

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "lm/devices.h"
#include "lm/load.h"
#include "lm/state_image.h"
#include "state_records.h"

#define MAX_INPUT (1u << 20)

/*
 * The records arrived in order and in range, as many as the image
 * announced, and no frame is all zero unless the image is partial.
 */
static bool
records_valid(const lm_state_records_t *r, const lm_state_image_t *image)
{
	for (uint32_t i = 0; i < r->frames; i++) {
		const lm_q_t *words = r->words + (size_t)i * LM_STATE_FRAME_WORDS;
		bool zero = true;

		for (uint32_t w = 0; w < LM_STATE_FRAME_WORDS; w++)
			zero = zero && words[w] == 0;
		/* Only a partial image may record an all-zero frame. */
		if ((zero && !lm_state_image_partial(image)) ||
		    r->frame_numbers[i] >= image->configured_frames ||
		    (i > 0 && r->frame_numbers[i] <= r->frame_numbers[i - 1]))
			return false;
	}
	for (uint32_t i = 0; i < r->blocks; i++)
		if (r->block_numbers[i] >= image->ident.disk_blocks ||
		    (i > 0 && r->block_numbers[i] <= r->block_numbers[i - 1]))
			return false;
	return r->frames == image->frames_recorded &&
	    r->blocks == image->blocks_recorded;
}

/* Loads an image the reader accepted. */
static void
load(const uint8_t *data, size_t size)
{
	static lm_state_image_t image;
	static lm_device_record_t saved;
	static lm_t vm;

	if (lm_load(&vm, data, size, &image)) {
		/* The loaded device state is the record, every part known. */
		if (image.has_devices && (!lm_devices_save(&saved) ||
		    memcmp(&saved, &image.devices, sizeof saved) != 0))
			abort();
		if (!(vm.pdl_origin <= vm.state.ap && vm.state.sp < vm.pdl_limit))
			abort();
	} else if (vm.state.stop.reason != LM_STOP_FAULT ||
	    vm.state.stop.what == NULL) {
		abort();
	}
}

static void
check(const uint8_t *data, size_t size)
{
	lm_state_image_t image;
	lm_state_records_t r = {0};
	lm_state_sink_t sink = lm_state_records_sink(&r);
	lm_state_source_t source = lm_state_records_source(&r);
	lm_state_error_t e = lm_state_image_read(data, size, &image, &sink);

	/* The collector refuses only more records than begin announced. */
	if (e == LM_STATE_ESINK && !r.out_of_memory)
		abort();
	/* A read that fails otherwise delivers nothing, not even begin. */
	if (e != LM_STATE_OK && e != LM_STATE_ESINK && r.frame_numbers != NULL)
		abort();
	if (e == LM_STATE_OK) {
		uint8_t *out = malloc(size);
		size_t written = 0;

		if (out == NULL || !records_valid(&r, &image) ||
		    lm_state_image_write(&image, &source, out, size, &written) !=
		    LM_STATE_OK ||
		    written != size || memcmp(out, data, size) != 0)
			abort();
		free(out);
		load(data, size);
	}
	lm_state_records_free(&r);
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
