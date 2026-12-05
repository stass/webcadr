/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk layer behind the disk controller (docs/device-contract.md
 * section 2): the attached image and the write overlay that holds the
 * blocks written since. One per process (one per Wasm instance), held in
 * module state; the functions are not reentrant across threads.
 */

#ifndef LM_DISK_OVERLAY_H
#define LM_DISK_OVERLAY_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/disk.h"
#include "lm/disk_layout.h"

/*
 * The disk (contract 2.4). The disk is the drive of `label`'s
 * geometry: a read-only base image, `base`, with a write overlay held in
 * caller-owned memory: `slots` has one entry per block of the label
 * (label->blocks) and `overlay` room for `capacity` blocks. A block's
 * content is its overlay copy when it has one, else the base image's.
 * write_generation counts the blocks written since the base; it starts at
 * the value given (a loaded image's DISK section). In a partial disk every
 * block is absent until lm_disk_record() records it, and a transfer that
 * touches an absent block stops FAULT naming it.
 */
typedef struct lm_disk_config {
	const lm_disk_label_t *label;  /* validated by lm_disk_read_label */
	const lm_disk_t *base;         /* NULL: no base image (all absent) */
	uint32_t *slots;               /* label->blocks entries */
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES];
	uint32_t capacity;             /* overlay blocks */
	uint64_t write_generation;
	bool partial;
} lm_disk_config_t;

/*
 * Attaches the disk. False, with nothing attached, when an argument is
 * missing or the label's geometry is not consistent (blocks per cylinder
 * = heads x blocks per track, blocks = cylinders x blocks per cylinder,
 * at most LM_DISK_MAX_BLOCKS) or does not fit the disk address fields
 * (at most 10000 cylinders, 400 heads and 400 blocks per track, octal),
 * or the base image is larger than the label, or the paging partition
 * (lm_disk_paging) does not lie inside the label's blocks
 * (docs/state-contract.md 2.2, A 314-315). The config's memory must outlive the
 * attachment.
 */
bool lm_disk_attach(const lm_disk_config_t *config);

/*
 * The paging partition (A-DISK-OFFSET and A-DISK-MAXIMUM, from a state
 * image's loader words; docs/state-contract.md 2.2): its first block and
 * its size in pages, one block each. lm_disk_set_paging declares it,
 * or none for NULL or a size of 0; lm_disk_paging returns it, or NULL
 * when none is declared. Attaching or detaching the disk leaves it.
 */
typedef struct lm_paging_partition {
	uint32_t offset;
	uint32_t pages;
} lm_paging_partition_t;

void lm_disk_set_paging(const lm_paging_partition_t *partition);
const lm_paging_partition_t *lm_disk_paging(void);

/* Detaches the disk. The paging partition stays. */
void lm_disk_detach(void);

/* Whether a disk is attached. */
bool lm_disk_attached(void);

/*
 * Records `block` with `bytes` from a state image's DISK section: present,
 * in the overlay, the write generation unchanged. False when no disk is
 * attached, the block is past the disk or already recorded, or the
 * overlay is full.
 */
bool lm_disk_record(uint32_t block, const uint8_t bytes[LM_DISK_BLOCK_BYTES]);

/*
 * A block outside a transfer, for the boot's raw disk accesses
 * (docs/microcode-notes/boot-contract.md B3, B5, B6). lm_disk_read_block()
 * gives the block as last written, or the base image's; lm_disk_write_block()
 * writes it as a write transfer does: into the overlay, the write generation
 * advanced by one. False, changing nothing, when no disk is attached, the block
 * is past the disk or absent, the base image cannot read it, or the overlay is
 * full.
 */
bool lm_disk_read_block(uint32_t block, uint8_t bytes[LM_DISK_BLOCK_BYTES]);
bool lm_disk_write_block(uint32_t block,
    const uint8_t bytes[LM_DISK_BLOCK_BYTES]);

/* The write generation; 0 when no disk is attached. */
uint64_t lm_disk_write_generation(void);

/*
 * The attached disk's blocks, the overlay blocks it holds and the most it
 * can hold; each 0 when no disk is attached. A state image's load checks
 * them before it changes anything (docs/state-contract.md 5).
 */
uint32_t lm_disk_blocks(void);
uint32_t lm_disk_overlay_used(void);
uint32_t lm_disk_overlay_capacity(void);

/*
 * Empties the overlay and starts it again as lm_disk_attach() does, with
 * write_generation and partial (every block then absent until recorded),
 * for a state image's load. False, changing nothing, when no disk is
 * attached.
 */
bool lm_disk_reset_overlay(uint64_t write_generation, bool partial);

/*
 * The overlay copy of `block`, the bytes a state image records for it, or
 * NULL when it has none (or no disk is attached).
 */
const uint8_t *lm_disk_find_overlay(uint32_t block);

#endif
