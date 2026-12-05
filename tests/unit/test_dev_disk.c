/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk layer (src/dev/disk.c; docs/device-contract.md section 2):
 * whole-block writes into the overlay.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lm/disk_overlay.h"
#include "lm/disk.h"
#include "lm_test.h"

/* Two cylinders of two heads of four blocks, decimal. */
#define BLOCKS 16u

static lm_disk_label_t label = {
	.cylinders = 2, .heads = 2, .blocks_per_track = 4,
	.blocks_per_cylinder = 8, .blocks = BLOCKS,
};
static uint32_t slots[BLOCKS];
static uint8_t overlay[2][LM_DISK_BLOCK_BYTES];

static bool
attach(void)
{
	return lm_disk_attach(&(lm_disk_config_t){
		.label = &label, .slots = slots, .overlay = overlay,
		.capacity = 2,
	});
}

LM_TEST(dev_disk_writes_blocks_into_the_overlay_until_it_is_full)
{
	uint8_t bytes[LM_DISK_BLOCK_BYTES];
	uint8_t got[LM_DISK_BLOCK_BYTES];

	memset(bytes, 0125, sizeof bytes);
	LM_CHECK(attach());
	LM_CHECK(lm_disk_write_block(1, bytes) && lm_disk_write_block(2, bytes));
	LM_CHECK(lm_disk_read_block(2, got) && memcmp(got, bytes, sizeof got) == 0);
	LM_CHECK(lm_disk_find_overlay(1) != NULL && lm_disk_find_overlay(0) == NULL);
	LM_CHECK(!lm_disk_write_block(3, bytes) && !lm_disk_write_block(BLOCKS, bytes));
	LM_CHECK(lm_disk_write_generation() == 2);
	lm_disk_detach();
}
