/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The device models of docs/device-contract.md: the X-bus window (the TV
 * memory and control register) and the Unibus window (keyboard IOB CSR,
 * mouse, beeper, microsecond clock), the disk layer behind %DISK-OP, and
 * the TV memory a headless dump reads.
 *
 * State. Like the memory (lm/mem.h), the devices are one per process
 * (one per Wasm instance), held in module state; the functions are not
 * reentrant across threads. lm_devices_attach() binds them to one machine,
 * whose time and sequence-break request their registers act on, so that
 * machine must stay where it is while it runs.
 *
 * Device state (contract section 8): the TV memory, the TV control
 * register's bits 0-3, the IOB CSR and whether it has been written, the
 * two mouse registers, the Chaosnet interface (13.2) and the clock latch
 * (5.1): the device record of lm/device_record.h. A machine loaded from a
 * state image without a device record (state contract 2.3) knows none of
 * them, and a use of an unknown part stops (contract 8): every TV memory
 * access; a read of the TV control register and the tick's test of its
 * bit 3, until a write of it; a read of either mouse register; a read of
 * 764122 (the latch's high half), until a clock read sets the latch; a
 * keyboard event that falls due, until a write of the IOB CSR. Its
 * Chaosnet interface is unknown until a CSR write with the reset bit
 * (13.8). lm_devices_power_on() gives the state a booted machine starts
 * from: all zero, the CSR unwritten, the Chaosnet interface reset (CSR
 * 200) with its configured address.
 */

#ifndef LM_DEVICES_H
#define LM_DEVICES_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/device_record.h"
#include "lm/disk.h"
#include "lm/interp.h"
#include "lm/mem.h"

/* The TV framebuffer (contract 6.1): geometry and words. */
#define LM_TV_WIDTH 768u          /* pixels per line, decimal */
#define LM_TV_HEIGHT 963u         /* lines, decimal */
#define LM_TV_LINE_WORDS 24u      /* words per line, decimal */
#define LM_TV_FRAME_WORDS (LM_TV_HEIGHT * LM_TV_LINE_WORDS)

/*
 * Installs the X-bus handler (reads pure) and the Unibus handler (reads
 * may act) in their window slots for vm, with the device state of a
 * loaded machine that has no device record (above). Returns the funnel's
 * status; on a failure nothing is installed.
 */
lm_mem_status_t lm_devices_attach(lm_t *vm);

/*
 * Removes both handlers, so the windows stop LM_MEM_NO_DEVICE, and resets
 * the device state as for a loaded machine bound to none.
 */
void lm_devices_detach(void);

/*
 * Sets the device state to a booted machine's (above), for the machine
 * lm_devices_attach() bound; call it after the attach.
 */
void lm_devices_power_on(void);

/*
 * Installs a device record (state contract 2.3) as the device state,
 * every part known, and returns true; call it after the attach. Returns
 * false, changing nothing, for a record lm_device_record_valid()
 * refuses. The configured Chaosnet address is kept for a later reset
 * write; the interface's address is the record's.
 */
bool lm_devices_restore(const lm_device_record_t *record);

/*
 * Fills *record from the device state and returns true; returns false,
 * filling nothing, when a part is unknown (contract 8, 13.8), so an image
 * is written without DEVS.
 */
bool lm_devices_save(lm_device_record_t *record);

/*
 * The Chaosnet interface's address, a boot parameter (contract 13.1):
 * 16 bits, not 0 (false, nothing changed, for another value); 3050 after
 * lm_devices_attach(). lm_devices_power_on() gives it to the interface,
 * and so does the first reset write of a loaded machine without a device
 * record (13.8); set it before either.
 */
bool lm_chaos_set_address(uint32_t address);

/*
 * Whether the Chaosnet interrupt request holds (13.2): (receive-done and
 * the receive enable) or (transmit-done and the transmit enable); false
 * while the interface's state is unknown (13.8).
 */
bool lm_chaos_request(const lm_t *vm);

/*
 * Whether the Chaosnet interface's hidden words in an A-memory hold
 * values the runtime implements (13.2, 13.8): A-CHAOS-TRANSMIT-ABORTED
 * (A 260) 0 and A-CHAOS-TRANSMIT-RETRY-COUNT (A 257) 0 or 3. a_memory
 * has LM_A_MEMORY_WORDS words; a loaded image fails without them.
 */
bool lm_chaos_a_memory_valid(const lm_q_t *a_memory);

/*
 * The microsecond clock read (contract 5.1), the one every reader goes
 * through: the Unibus read of 764120, %BEEP and the pager's swap. With
 * deterministic time (vm->state.next_tick nonzero) sets *us to vtime
 * modulo 2^32, sets the clock latch to it, advances vtime by one and
 * returns true. Without it no host clock is attached: records a stop
 * UNIMPLEMENTED naming the missing host clock in vm->state.stop, changes
 * nothing else and returns false. vm is the machine lm_devices_attach()
 * bound.
 */
bool lm_clock_read_us(lm_t *vm, uint32_t *us);

/*
 * Why the last refused device access was refused: a static sentence, or
 * NULL when none was refused since lm_devices_attach(). The funnel's
 * report names the window, the address and the direction.
 */
const char *lm_devices_refusal(void);

/*
 * The TV memory, LM_TV_MEMORY_WORDS words (the framebuffer its first
 * LM_TV_FRAME_WORDS), read without the funnel: NULL when its contents are
 * unknown (a loaded machine with no device record).
 */
const lm_q_t *lm_tv_memory(void);

/*
 * The disk layer (contract 2.4). The disk is the drive of `label`'s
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
