/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk controller (docs/device-contract.md section 6;
 * profiles/100/strata/devices.dl disk_controller): four Xbus registers at
 * 17377774-17377777 over unit 0, the attached disk, and seven off-line
 * units.
 *
 * Data flow. The guest writes the command, the command list pointer (CLP)
 * and the disk address, then START. START runs the command to completion
 * inside the write (6.5, 6.8): a transfer reads its CCWs from physical
 * memory and moves whole pages between physical memory and the block
 * store, through lm_cadr_physical_read() and lm_cadr_physical_write(),
 * never the bus access (machine contract 8.6). At completion, with
 * command bit 11 set, the controller sets its interrupt request (status
 * bit 3). Its Xbus request is a level, command bit 11 outside the reset
 * condition, which its slot's xbus entry gives the bus interface
 * (lm/cadr_memory.h).
 *
 * Bounds. Everything the guest supplies is checked before use: the disk
 * address against the geometry before the first block and at each
 * advance, every CCW and page address against the configured memory (a
 * miss is the guest-visible nonexistent-memory error), and the CCW offset
 * is 16 bits. A transfer ends at the last block of the geometry, so one
 * START moves at most the disk's block count. The block store is the
 * host's and untrusted in its geometry: lm_cadr_disk_init() refuses one
 * whose geometry does not fit the disk-address fields or whose image does
 * not hold every block of it.
 *
 * Stops. A START of a command code the controller does not model stops
 * UNIMPLEMENTED with the command word as its detail, decided before
 * anything changes. A block the store cannot read or write stops FAULT
 * with the number of the block about to move as its detail. A CCW or
 * page in a frame a partial image left absent stops FAULT naming the
 * frame: the report's physical address and direction are the
 * controller's access to it, and its detail the block about to move.
 * Either stop comes before that block moves; what moved before it stays
 * moved.
 */

#ifndef LM_CADR_DISK_H
#define LM_CADR_DISK_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/cadr_memory.h"

/* A block is one page: 400 words, 1024 bytes, each word low byte first (block_format). */
#define LM_CADR_DISK_BLOCK_WORDS LM_CADR_PAGE_WORDS
#define LM_CADR_DISK_BLOCK_BYTES (LM_CADR_DISK_BLOCK_WORDS * 4u)

/* The largest geometry the disk-address fields hold (bits 27-16, 15-8, 7-0). */
#define LM_CADR_DISK_CYLINDERS_MAX 010000u
#define LM_CADR_DISK_HEADS_MAX 0400u
#define LM_CADR_DISK_BLOCKS_PER_TRACK_MAX 0400u

/*
 * The DSKC block of the device record (device contract 2; devices.dl
 * devs_fields), whose pad field is the record's, not the model's.
 */
typedef struct lm_cadr_dskc {
	uint32_t command;
	uint32_t clp;
	uint32_t disk_address;
	uint32_t flags; /* mask 277: the LM_CADR_DSKC_ bits */
	uint32_t memory_address;
} lm_cadr_dskc_t;

#define LM_CADR_DSKC_RESET_CONDITION (UINT32_C(1) << 0)
#define LM_CADR_DSKC_INTERRUPT_REQUEST (UINT32_C(1) << 1)
#define LM_CADR_DSKC_READ_COMPARE_DIFFERENCE (UINT32_C(1) << 2)
#define LM_CADR_DSKC_CCW_CYCLE (UINT32_C(1) << 3)
#define LM_CADR_DSKC_NONEXISTENT_MEMORY (UINT32_C(1) << 4)
#define LM_CADR_DSKC_SEEK_ERROR (UINT32_C(1) << 5)
#define LM_CADR_DSKC_FAULT (UINT32_C(1) << 6)
#define LM_CADR_DSKC_ATTENTION (UINT32_C(1) << 7)

/*
 * The host's block store for unit 0 (device contract 6.6 storage): read
 * gives the block as last written or the base image's, write stores it in
 * the write overlay. Each returns false, having changed nothing, for a
 * block it cannot read or write; the controller then stops FAULT. A read
 * that returns true has filled all 1024 bytes (the controller zeroes the
 * buffer first, so a store that does not leaks no host bytes). The
 * controller asks only for blocks below cylinders x heads x
 * blocks_per_track, and a store should check the index again. blocks is
 * the number of blocks the image really holds (not the label's claim).
 */
typedef struct lm_cadr_disk_store {
	bool (*read)(void *context, uint32_t block, uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES]);
	bool (*write)(void *context, uint32_t block, const uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES]);
	void *context;
	uint32_t cylinders;
	uint32_t heads;
	uint32_t blocks_per_track;
	uint32_t blocks; /* blocks the image holds */
} lm_cadr_disk_store_t;

/*
 * The controller: its device-record state, the memory side it moves
 * pages through and raises interrupts on, and its store. Each block a
 * transfer moves or compares adds one to the memory side's work count,
 * which the run loop charges to the step's budget (6.10).
 */
typedef struct lm_cadr_disk {
	lm_cadr_dskc_t state;
	lm_cadr_memory_t *memory;
	lm_cadr_disk_store_t store;
} lm_cadr_disk_t;

/*
 * Powers on the controller over store and attaches it to memory's disk
 * slot. False, with nothing attached, when an argument or a store entry
 * is missing, a geometry count is 0 or above its maximum, or the image
 * holds fewer blocks than the geometry. The store is copied; disk and the
 * store's context must outlive the attachment.
 */
bool lm_cadr_disk_init(lm_cadr_disk_t *disk, lm_cadr_memory_t *memory,
                       const lm_cadr_disk_store_t *store);

#endif
