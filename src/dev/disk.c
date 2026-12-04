/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk layer (docs/device-contract.md section 2; lm/devices.h): the
 * attached image, the overlay that holds the blocks written since, and
 * whole-block reads and writes. Every block number is checked against the
 * geometry before use.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/devices.h"
#include "lm/interp_layout.h"

/*
 * A block's slot: SLOT_BASE for the base image's block, SLOT_ABSENT for a
 * block a partial disk does not hold, else 1 + its overlay index.
 */
#define SLOT_BASE   0u
#define SLOT_ABSENT UINT32_MAX

_Static_assert(LM_DISK_BLOCK_WORDS == LM_PAGE_SIZE,
    "a disk block holds one page");

static struct disk {
	bool attached;
	uint32_t heads;
	uint32_t blocks_per_track;
	uint32_t blocks_per_cylinder;
	uint32_t cylinders;
	uint32_t blocks;
	const lm_disk_t *base;
	uint32_t *slots;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES];
	uint32_t capacity;
	uint32_t used;
	uint64_t write_generation;
} disk;

static lm_paging_partition_t partition;  /* pages 0: none declared */

static void
copy_block(uint8_t *dst, const uint8_t *src)
{
	for (size_t i = 0; i < LM_DISK_BLOCK_BYTES; i++)
		dst[i] = src[i];
}

void
lm_disk_set_paging(const lm_paging_partition_t *p)
{
	partition = p != NULL ? *p : (lm_paging_partition_t){ 0 };
}

const lm_paging_partition_t *
lm_disk_paging(void)
{
	return partition.pages != 0 ? &partition : NULL;
}

/* --- The layer -------------------------------------------------------------- */

bool
lm_disk_attach(const lm_disk_config_t *c)
{
	const lm_disk_label_t *l = c->label;
	const lm_paging_partition_t *page = lm_disk_paging();

	lm_disk_detach();
	if (l == NULL || c->slots == NULL ||
	    (c->capacity > 0 && c->overlay == NULL) ||
	    l->heads == 0 || l->blocks_per_track == 0 || l->cylinders == 0 ||
	    l->cylinders > 010000u || l->heads > 0400u ||
	    l->blocks_per_track > 0400u ||
	    (uint64_t)l->heads * l->blocks_per_track != l->blocks_per_cylinder ||
	    (uint64_t)l->cylinders * l->blocks_per_cylinder != l->blocks ||
	    l->blocks > LM_DISK_MAX_BLOCKS ||
	    (c->base != NULL && c->base->blocks > l->blocks) ||
	    (page != NULL && (uint64_t)page->offset + page->pages > l->blocks))
		return false;
	disk = (struct disk){
		.attached = true, .heads = l->heads,
		.blocks_per_track = l->blocks_per_track,
		.blocks_per_cylinder = l->blocks_per_cylinder,
		.cylinders = l->cylinders, .blocks = l->blocks, .base = c->base,
		.slots = c->slots, .overlay = c->overlay, .capacity = c->capacity,
		.write_generation = c->write_generation,
	};
	for (uint32_t b = 0; b < disk.blocks; b++)
		disk.slots[b] = c->partial ? SLOT_ABSENT : SLOT_BASE;
	return true;
}

void
lm_disk_detach(void)
{
	disk = (struct disk){0};
}

bool
lm_disk_attached(void)
{
	return disk.attached;
}

uint64_t
lm_disk_write_generation(void)
{
	return disk.write_generation;
}

uint32_t
lm_disk_blocks(void)
{
	return disk.blocks;
}

uint32_t
lm_disk_overlay_used(void)
{
	return disk.used;
}

uint32_t
lm_disk_overlay_capacity(void)
{
	return disk.capacity;
}

bool
lm_disk_reset_overlay(uint64_t write_generation, bool partial)
{
	if (!disk.attached)
		return false;
	for (uint32_t b = 0; b < disk.blocks; b++)
		disk.slots[b] = partial ? SLOT_ABSENT : SLOT_BASE;
	disk.used = 0;
	disk.write_generation = write_generation;
	return true;
}

const uint8_t *
lm_disk_find_overlay(uint32_t block)
{
	if (!disk.attached || block >= disk.blocks ||
	    disk.slots[block] == SLOT_BASE || disk.slots[block] == SLOT_ABSENT)
		return NULL;
	return disk.overlay[disk.slots[block] - 1u];
}

/* The overlay copy of block, made when it has none; NULL when full. */
static uint8_t *
overlay_block(uint32_t block)
{
	uint32_t s = disk.slots[block];

	if (s != SLOT_BASE && s != SLOT_ABSENT)
		return disk.overlay[s - 1u];
	if (disk.used == disk.capacity)
		return NULL;
	disk.slots[block] = ++disk.used;
	return disk.overlay[disk.used - 1u];
}

bool
lm_disk_record(uint32_t block, const uint8_t bytes[LM_DISK_BLOCK_BYTES])
{
	uint8_t *dst;

	if (!disk.attached || block >= disk.blocks ||
	    lm_disk_find_overlay(block) != NULL ||
	    (dst = overlay_block(block)) == NULL)
		return false;
	copy_block(dst, bytes);
	return true;
}

bool
lm_disk_read_block(uint32_t block, uint8_t bytes[LM_DISK_BLOCK_BYTES])
{
	const uint8_t *copy;

	if (!disk.attached || block >= disk.blocks ||
	    disk.slots[block] == SLOT_ABSENT)
		return false;
	if ((copy = lm_disk_find_overlay(block)) != NULL) {
		copy_block(bytes, copy);
		return true;
	}
	return disk.base != NULL && block < disk.base->blocks &&
	    disk.base->read(disk.base->ctx, block, 1, bytes) == 0;
}

bool
lm_disk_write_block(uint32_t block, const uint8_t bytes[LM_DISK_BLOCK_BYTES])
{
	uint8_t *dst;

	if (!disk.attached || block >= disk.blocks ||
	    disk.slots[block] == SLOT_ABSENT ||
	    (dst = overlay_block(block)) == NULL)
		return false;
	copy_block(dst, bytes);
	disk.write_generation++;
	return true;
}
