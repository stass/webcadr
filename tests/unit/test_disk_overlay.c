/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk layer (src/image/disk_overlay.c; docs/device-contract.md 6.6):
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

static bool
attach_label(const lm_disk_label_t *l, const lm_disk_t *base)
{
	return lm_disk_attach(&(lm_disk_config_t){
		.label = l, .base = base, .slots = slots, .overlay = overlay,
		.capacity = 2,
	});
}

LM_TEST(disk_overlay_attach_refuses_an_inconsistent_geometry_or_a_larger_base)
{
	lm_disk_label_t l = label;
	lm_disk_t base = {.blocks = BLOCKS + 1u};

	l.blocks_per_cylinder = 9;
	LM_CHECK(!attach_label(&l, NULL) && !lm_disk_attached());
	l = label;
	l.blocks = BLOCKS - 1u;
	LM_CHECK(!attach_label(&l, NULL) && !lm_disk_attached());
	l = label;
	l.heads = 0;
	LM_CHECK(!attach_label(&l, NULL) && !lm_disk_attached());
	l = (lm_disk_label_t){.cylinders = 010001u, .heads = 1,
	    .blocks_per_track = 1, .blocks_per_cylinder = 1, .blocks = 010001u};
	LM_CHECK(!attach_label(&l, NULL) && !lm_disk_attached());
	LM_CHECK(!attach_label(&label, &base) && !lm_disk_attached());
	LM_CHECK(attach_label(&label, NULL) && lm_disk_attached());
	lm_disk_detach();
}

LM_TEST(disk_overlay_writes_blocks_into_the_overlay_until_it_is_full)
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

LM_TEST(disk_overlay_marks_each_changed_block_until_the_host_takes_it)
{
	uint32_t dirty[1] = {UINT32_MAX};
	uint8_t bytes[LM_DISK_BLOCK_BYTES];

	memset(bytes, 0125, sizeof bytes);
	LM_CHECK(lm_disk_attach(&(lm_disk_config_t){
		.label = &label, .slots = slots, .overlay = overlay,
		.capacity = 2, .dirty = dirty,
	}));
	LM_CHECK(lm_disk_take_dirty(0) == BLOCKS);
	LM_CHECK(lm_disk_write_block(9, bytes) && lm_disk_write_block(1, bytes) &&
	    lm_disk_write_block(9, bytes));
	/* A refused write (the overlay is full) marks nothing. */
	LM_CHECK(!lm_disk_write_block(3, bytes));
	LM_CHECK(lm_disk_take_dirty(2) == 9);
	LM_CHECK(lm_disk_take_dirty(0) == 1);
	LM_CHECK(lm_disk_take_dirty(0) == BLOCKS && lm_disk_take_dirty(BLOCKS) == BLOCKS &&
	    lm_disk_take_dirty(UINT32_MAX) == BLOCKS);
	/* A reset marks the blocks it returns to the base; a record marks its block. */
	LM_CHECK(lm_disk_write_block(1, bytes) && lm_disk_take_dirty(0) == 1);
	LM_CHECK(lm_disk_reset_overlay(0, false));
	LM_CHECK(lm_disk_take_dirty(0) == 1 && lm_disk_take_dirty(0) == 9 &&
	    lm_disk_take_dirty(0) == BLOCKS);
	LM_CHECK(lm_disk_record(4, bytes) && lm_disk_take_dirty(0) == 4 &&
	    lm_disk_take_dirty(0) == BLOCKS);
	lm_disk_detach();
	LM_CHECK(lm_disk_take_dirty(0) == 0);
}

LM_TEST(disk_overlay_without_marks_reports_no_dirty_block)
{
	uint8_t bytes[LM_DISK_BLOCK_BYTES];

	memset(bytes, 0125, sizeof bytes);
	LM_CHECK(attach() && lm_disk_write_block(5, bytes));
	LM_CHECK(lm_disk_take_dirty(0) == BLOCKS);
	lm_disk_detach();
}
