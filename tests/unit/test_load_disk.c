/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_load_disk (lm/load.h): a machine booted from the synthetic disk of
 * boot_disk.h, saved, loaded and given its disk back over the same base.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/boot.h"
#include "lm/devices.h"
#include "lm/interp.h"
#include "lm/load.h"
#include "lm/save.h"
#include "lm/state_image.h"
#include "lm/state_layout.h"
#include "lm/word.h"
#include "boot_disk.h"
#include "lm_test.h"

#define CAPACITY 64u
#define IMAGE_BYTES (1u << 21)

static uint32_t slots[PACK_BLOCKS];
static uint8_t overlay[CAPACITY][LM_DISK_BLOCK_BYTES];
static lm_boot_info_t info;
static lm_t vm, loaded;
static lm_state_ident_t ident;
static lm_state_image_t image, read_back;
static uint8_t saved[IMAGE_BYTES], again[IMAGE_BYTES];
static size_t saved_size, again_size;
/* The booted disk's overlay, block by block, before the save. */
static uint8_t booted[DISK_BLOCKS][LM_DISK_BLOCK_BYTES];
static bool booted_has[DISK_BLOCKS];

static bool
boot(void)
{
	boot_disk_build();
	if (lm_boot(&vm, &(lm_boot_config_t){
	    .base = &boot_disk_base, .slots = slots, .slot_count = PACK_BLOCKS,
	    .overlay = overlay, .capacity = CAPACITY,
	    .frames = LM_BOOT_FRAMES, .deterministic = true }, &info))
		return true;
	fprintf(stderr, "lm_boot stopped: %s\n", vm.state.stop.what);
	return false;
}

/* Saves m with `ident` into out; the describe step's image is `image`,
 * which `edit` (may be NULL) changes before the write. */
static bool
save(const lm_t *m, uint8_t *out, size_t *size,
    void (*edit)(lm_state_image_t *))
{
	if (!lm_save_describe(m, &ident, &image))
		return false;
	if (edit != NULL)
		edit(&image);
	return lm_state_image_size(&image) <= IMAGE_BYTES &&
	    lm_save_write(&image, out, IMAGE_BYTES, size) == LM_STATE_OK;
}

/* Boots, keeps the overlay's blocks, saves into `saved` (edited by
 * `edit`) and loads it into `loaded`. */
static bool
boot_save_load(void (*edit)(lm_state_image_t *))
{
	if (!boot() || !lm_save_ident(&vm, &boot_disk_base, &info, &ident))
		return false;
	for (uint32_t b = 0; b < DISK_BLOCKS; b++) {
		const uint8_t *copy = lm_disk_find_overlay(b);

		booted_has[b] = copy != NULL;
		if (copy != NULL)
			memcpy(booted[b], copy, LM_DISK_BLOCK_BYTES);
	}
	return save(&vm, saved, &saved_size, edit) &&
	    lm_load(&loaded, saved, saved_size, &read_back);
}

static lm_load_disk_error_t
attach(const lm_disk_t *base)
{
	return lm_load_disk(&read_back, saved, saved_size,
	    &(lm_load_disk_config_t){
	    .base = base, .slots = slots, .slot_count = PACK_BLOCKS,
	    .overlay = overlay, .capacity = CAPACITY });
}

LM_TEST(load_disk_records_the_images_blocks_over_the_base)
{
	uint8_t block[LM_DISK_BLOCK_BYTES];
	uint32_t recorded = 0;

	LM_CHECK(boot_save_load(NULL));
	LM_CHECK(read_back.blocks_recorded > 0);
	LM_CHECK(!lm_disk_attached());
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_OK);
	LM_CHECK(lm_disk_attached());
	LM_CHECK(lm_disk_write_generation() == read_back.write_generation);
	for (uint32_t b = 0; b < DISK_BLOCKS; b++) {
		const uint8_t *copy = lm_disk_find_overlay(b);

		LM_CHECK((copy != NULL) == booted_has[b]);
		if (copy == NULL)
			continue;
		recorded++;
		LM_CHECK(memcmp(copy, booted[b], LM_DISK_BLOCK_BYTES) == 0);
		/* A read sees the image's block, not the base's. */
		LM_CHECK(lm_disk_read_block(b, block));
		LM_CHECK(memcmp(block, booted[b], LM_DISK_BLOCK_BYTES) == 0);
	}
	LM_CHECK(recorded == read_back.blocks_recorded);
	/* An unrecorded block reads as the base's. */
	LM_CHECK(!booted_has[DISK_BLOCKS - 1]);
	LM_CHECK(lm_disk_read_block(DISK_BLOCKS - 1, block));
	LM_CHECK(memcmp(block, boot_disk[DISK_BLOCKS - 1],
	    LM_DISK_BLOCK_BYTES) == 0);
	lm_disk_detach();
}

LM_TEST(load_disk_refuses_a_base_that_is_not_the_images)
{
	lm_disk_t short_base = boot_disk_base;

	LM_CHECK(boot_save_load(NULL));
	/* A block no partition holds: only the whole disk's digest sees it. */
	boot_disk[DISK_BLOCKS - 1][7] ^= 1u;
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_EDIGEST);
	LM_CHECK(!lm_disk_attached());
	boot_disk[DISK_BLOCKS - 1][7] ^= 1u;
	/* Cut short: PAGE runs past it, so its label is refused. */
	short_base.blocks = DISK_BLOCKS - 1;
	LM_CHECK(attach(&short_base) == LM_LOAD_DISK_ELABEL);
	LM_CHECK(!lm_disk_attached());
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_OK);
	lm_disk_detach();
}

static void
wrong_band(lm_state_image_t *im)
{
	im->ident.band.sha256[0] ^= 1u;
}

static void
wrong_microload(lm_state_image_t *im)
{
	im->ident.microload.sha256[31] ^= 1u;
}

LM_TEST(load_disk_refuses_a_band_or_microload_digest_the_base_lacks)
{
	LM_CHECK(boot_save_load(wrong_band));
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_EBAND);
	LM_CHECK(!lm_disk_attached());
	LM_CHECK(boot_save_load(wrong_microload));
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_EMICROLOAD);
	LM_CHECK(!lm_disk_attached());
}

static void
persistent_overlay(lm_state_image_t *im)
{
	im->overlay[0] = 1u;
}

LM_TEST(load_disk_refuses_an_image_naming_a_persistent_overlay)
{
	uint64_t generation;

	LM_CHECK(boot() && lm_save_ident(&vm, &boot_disk_base, &info, &ident));
	/* The host's overlay holds the boot's writes, so the image records
	 * none (design 10.3, DISK). */
	generation = lm_disk_write_generation();
	LM_CHECK(lm_disk_attach(&(lm_disk_config_t){
	    .label = &info.label, .base = &boot_disk_base, .slots = slots,
	    .overlay = overlay, .capacity = CAPACITY,
	    .write_generation = generation }));
	LM_CHECK(save(&vm, saved, &saved_size, persistent_overlay));
	LM_CHECK(lm_load(&loaded, saved, saved_size, &read_back));
	LM_CHECK(read_back.blocks_recorded == 0);
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_EOVERLAY);
	LM_CHECK(!lm_disk_attached());
}

static void
partition_past_the_disk(lm_state_image_t *im)
{
	im->a_memory[LM_AM_A_DISK_MAXIMUM] = PACK_BLOCKS;
}

LM_TEST(load_disk_refuses_a_disk_the_paging_partition_overruns)
{
	LM_CHECK(boot_save_load(partition_past_the_disk));
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_EATTACH);
	LM_CHECK(!lm_disk_attached());
}

LM_TEST(load_disk_refuses_too_little_memory_and_no_base)
{
	LM_CHECK(boot_save_load(NULL));
	LM_CHECK(lm_load_disk(&read_back, saved, saved_size,
	    &(lm_load_disk_config_t){.base = &boot_disk_base, .slots = slots,
	    .slot_count = PACK_BLOCKS, .overlay = overlay,
	    .capacity = read_back.blocks_recorded - 1u}) == LM_LOAD_DISK_EMEMORY);
	LM_CHECK(lm_load_disk(&read_back, saved, saved_size,
	    &(lm_load_disk_config_t){.base = &boot_disk_base, .slots = slots,
	    .slot_count = 1, .overlay = overlay, .capacity = CAPACITY}) ==
	    LM_LOAD_DISK_EMEMORY);
	LM_CHECK(attach(NULL) == LM_LOAD_DISK_EARGUMENT);
	LM_CHECK(!lm_disk_attached());
}

static void
other_disk_size(lm_state_image_t *im)
{
	im->ident.disk_blocks = PACK_BLOCKS - 1u;
}

LM_TEST(load_disk_refuses_a_label_of_another_size_than_idnt)
{
	LM_CHECK(boot_save_load(other_disk_size));
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_EGEOMETRY);
	LM_CHECK(!lm_disk_attached());
}

LM_TEST(load_disk_refuses_bytes_other_than_the_image_loaded)
{
	LM_CHECK(boot_save_load(NULL));
	/* Another image: its boundary differs from the one loaded. */
	read_back.mach.icount++;
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_ENOT_LOADED);
	LM_CHECK(!lm_disk_attached());
	read_back.mach.icount--;
	/* Bytes the reader refuses: END's digest no longer matches. */
	saved[saved_size - 1u] ^= 1u;
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_EIMAGE);
	LM_CHECK(!lm_disk_attached());
	saved[saved_size - 1u] ^= 1u;
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_OK);
	lm_disk_detach();
}

static void
partial(lm_state_image_t *im)
{
	im->mach.flags |= LM_STATE_FLAG_PARTIAL;
}

/* State contract, partial images: a block the image does not record is
 * absent, not the base's. */
LM_TEST(load_disk_keeps_a_partial_images_unrecorded_blocks_absent)
{
	uint8_t block[LM_DISK_BLOCK_BYTES];

	LM_CHECK(boot_save_load(partial));
	LM_CHECK(lm_state_image_partial(&read_back));
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_OK);
	for (uint32_t b = 0; b < DISK_BLOCKS; b++) {
		LM_CHECK(lm_disk_read_block(b, block) == booted_has[b]);
		if (booted_has[b])
			LM_CHECK(memcmp(block, booted[b], LM_DISK_BLOCK_BYTES) == 0);
	}
	lm_disk_detach();
}

/*
 * Boot, run, save against boot, save, load, attach, run, save: the same
 * bytes. The first instruction's fetch pages the FEF in from PAGE
 * (boot_disk.h), so the resumed machine runs the swap-in the booted one
 * does, then both stop on the same LOCAL (state contract D7).
 */
LM_TEST(load_disk_resumes_paging_as_the_booted_machine_runs)
{
	static uint8_t straight[IMAGE_BYTES];
	size_t straight_size;
	lm_run_t booted_run, resumed_run;
	const char *booted_stop;

	LM_CHECK(boot() && lm_save_ident(&vm, &boot_disk_base, &info, &ident));
	booted_run = lm_run(&vm, 1);
	booted_stop = vm.state.stop.what;
	LM_CHECK(save(&vm, straight, &straight_size, NULL));

	LM_CHECK(boot_save_load(NULL));
	/* Without the disk the swap-in stops before it changes anything. */
	LM_CHECK(lm_run(&loaded, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(lm_load(&loaded, saved, saved_size, &read_back));
	LM_CHECK(attach(&boot_disk_base) == LM_LOAD_DISK_OK);
	resumed_run = lm_run(&loaded, 1);
	LM_CHECK(resumed_run == booted_run);
	LM_CHECK(booted_stop != NULL && loaded.state.stop.what != NULL &&
	    strcmp(loaded.state.stop.what, booted_stop) == 0);
	LM_CHECK(save(&loaded, again, &again_size, NULL));
	LM_CHECK(again_size == straight_size);
	LM_CHECK(memcmp(again, straight, straight_size) == 0);
	lm_disk_detach();
}
