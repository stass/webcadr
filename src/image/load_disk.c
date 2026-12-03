/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_load_disk: the disk of a loaded state image (lm/load.h, design.md
 * 10.3 DISK). One read of the image does it all: the reader validates the
 * whole image before it delivers anything, begin verifies the base
 * against IDNT and attaches the disk layer, and block records each block
 * the DISK section holds.
 */

#include "lm/load.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/devices.h"
#include "lm/disk.h"
#include "lm/save.h"
#include "lm/sha256.h"
#include "lm/state_image.h"

/* The read's state: the image lm_load filled, the config, and why a
 * callback refused. */
typedef struct attach {
	const lm_state_image_t *loaded;
	const lm_load_disk_config_t *config;
	lm_load_disk_error_t error;
} attach_t;

/* Static: the label and the re-read image are too large for a small
 * stack. The disk layer they feed is a single instance too. */
static lm_disk_label_t label;
static lm_state_image_t reread;

/* Byte equality; the core builds freestanding, without memcmp. */
static bool
bytes_equal(const void *a, const void *b, size_t n)
{
	const uint8_t *p = a, *q = b;

	for (size_t i = 0; i < n; i++)
		if (p[i] != q[i])
			return false;
	return true;
}

/*
 * Whether `im`, read again, is the image lm_load filled `loaded` from:
 * the same identity, boundary, time, records and overlay identifier. The
 * identity's fields are all 4-byte aligned, so it holds no padding.
 */
static bool
same_image(const lm_state_image_t *im, const lm_state_image_t *loaded)
{
	return bytes_equal(&im->ident, &loaded->ident, sizeof im->ident) &&
	    im->mach.icount == loaded->mach.icount &&
	    im->mach.vtime == loaded->mach.vtime &&
	    im->mach.flags == loaded->mach.flags &&
	    im->configured_frames == loaded->configured_frames &&
	    im->frames_recorded == loaded->frames_recorded &&
	    im->write_generation == loaded->write_generation &&
	    im->blocks_recorded == loaded->blocks_recorded &&
	    bytes_equal(im->overlay, loaded->overlay, sizeof im->overlay);
}

/* Whether the base holds `p`'s blocks as IDNT hashed them. The reader
 * has checked that the extent lies inside IDNT's disk blocks. */
static bool
partition_matches(const lm_disk_t *base, const lm_state_partition_t *p)
{
	uint8_t digest[LM_SHA256_BYTES];

	return lm_disk_sha256(base, p->first, p->blocks, digest) &&
	    bytes_equal(digest, p->sha256, LM_SHA256_BYTES);
}

/* Steps 1-3 of lm/load.h: refuse another image or a persistent overlay,
 * verify the base, attach. The cheap checks come before the hashing. */
static lm_load_disk_error_t
verify_and_attach(const attach_t *a, const lm_state_image_t *im)
{
	static const uint8_t no_overlay[LM_STATE_OVERLAY_BYTES];
	const lm_load_disk_config_t *c = a->config;
	const lm_state_ident_t *id = &im->ident;
	uint8_t digest[LM_SHA256_BYTES];

	if (!same_image(im, a->loaded))
		return LM_LOAD_DISK_ENOT_LOADED;
	if (!bytes_equal(im->overlay, no_overlay, sizeof no_overlay))
		return LM_LOAD_DISK_EOVERLAY;
	if (lm_disk_read_label(c->base, &label) != LM_DISK_OK)
		return LM_LOAD_DISK_ELABEL;
	if (label.blocks != id->disk_blocks)
		return LM_LOAD_DISK_EGEOMETRY;
	if (c->slot_count < label.blocks || c->capacity < im->blocks_recorded)
		return LM_LOAD_DISK_EMEMORY;
	if (!lm_disk_sha256(c->base, 0, c->base->blocks, digest) ||
	    !bytes_equal(digest, id->disk_sha256, LM_SHA256_BYTES))
		return LM_LOAD_DISK_EDIGEST;
	if (!partition_matches(c->base, &id->band))
		return LM_LOAD_DISK_EBAND;
	if (!partition_matches(c->base, &id->microload))
		return LM_LOAD_DISK_EMICROLOAD;
	if (!lm_disk_attach(&(lm_disk_config_t){
	    .label = &label, .base = c->base, .slots = c->slots,
	    .overlay = c->overlay, .capacity = c->capacity,
	    .write_generation = im->write_generation,
	    .partial = lm_state_image_partial(im) }))
		return LM_LOAD_DISK_EATTACH;
	return LM_LOAD_DISK_OK;
}

static bool
begin(void *ctx, const lm_state_image_t *im)
{
	attach_t *a = ctx;

	a->error = verify_and_attach(a, im);
	return a->error == LM_LOAD_DISK_OK;
}

static bool
block(void *ctx, uint32_t b, const uint8_t bytes[LM_STATE_BLOCK_BYTES])
{
	attach_t *a = ctx;

	/* Defensive: the reader delivers each block once, below IDNT's disk
	 * blocks, and the overlay has room for every one. */
	if (lm_disk_record(b, bytes))
		return true;
	a->error = LM_LOAD_DISK_ERECORD;
	return false;
}

lm_load_disk_error_t
lm_load_disk(const lm_state_image_t *loaded, const uint8_t *bytes,
    size_t size, const lm_load_disk_config_t *config)
{
	attach_t a = {.loaded = loaded, .config = config,
	    .error = LM_LOAD_DISK_EIMAGE};
	const lm_state_sink_t sink = {
		.begin = begin, .block = block, .ctx = &a,
		/* A partial image's absent blocks stay absent in the disk layer. */
		.partial = true,
	};

	lm_disk_detach();
	if (loaded == NULL || config == NULL || config->base == NULL)
		return LM_LOAD_DISK_EARGUMENT;
	if (lm_state_image_read(bytes, size, &reread, &sink) == LM_STATE_OK)
		return LM_LOAD_DISK_OK;
	lm_disk_detach();
	return a.error;
}

const char *
lm_load_disk_strerror(lm_load_disk_error_t error)
{
	switch (error) {
	case LM_LOAD_DISK_OK:
		return "ok";
	case LM_LOAD_DISK_EARGUMENT:
		return "an argument is missing";
	case LM_LOAD_DISK_ENOT_LOADED:
		return "the image is not the one loaded";
	case LM_LOAD_DISK_EOVERLAY:
		return "the image names a persistent overlay this host does not "
		    "have";
	case LM_LOAD_DISK_ELABEL:
		return "the disk's label cannot be read";
	case LM_LOAD_DISK_EGEOMETRY:
		return "the disk's label has another block count than the image's "
		    "disk";
	case LM_LOAD_DISK_EDIGEST:
		return "the disk is not the image's base: its SHA-256 differs";
	case LM_LOAD_DISK_EBAND:
		return "the image's band differs on the disk";
	case LM_LOAD_DISK_EMICROLOAD:
		return "the image's microload differs on the disk";
	case LM_LOAD_DISK_EMEMORY:
		return "the disk layer's memory is too small";
	case LM_LOAD_DISK_EATTACH:
		return "the disk layer refused the disk: the paging partition "
		    "lies outside it, or the base disk is larger than its label";
	case LM_LOAD_DISK_EIMAGE:
		return "the image cannot be read";
	case LM_LOAD_DISK_ERECORD:
		return "a block of the image's DISK section cannot be recorded";
	}
	return "unknown error";
}
