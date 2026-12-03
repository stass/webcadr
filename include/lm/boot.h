/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Booting a disk into a machine (docs/boot-contract.md).
 *
 * lm_boot fills an lm_t from a disk image the host names, as lm_load
 * (lm/load.h) fills one from a state image, and through the same steps
 * (src/image/machine.h): the state at the first macroinstruction of a cold
 * boot of the label's current band with its current microload, built
 * without running the PROM or the microcode. It runs the contract's five
 * phases in order:
 *
 *   1. disk and store by raw access, B1-B9: the label, the microload,
 *      block 1, the band header, the band's expansion into PAGE, the wired
 *      swap-in, the memory-size words, the area origins, the page hash
 *      table and the physical-page data;
 *   2. the page hash table declared to the funnel, the paging partition
 *      (PAGE) to the pager (lm/pager.h) and as vm->disk_maximum, the
 *      device models installed and powered on;
 *   3. vm->a_memory: the microload's A/M image with the words of B10 and
 *      B11 written, and the A-memory window's device;
 *   4. MACH and the facts that precede the guest accesses;
 *   5. the guest accesses B12-B16, through the funnel with the pager and
 *      the allocator live.
 *
 * Then it runs lm_run's entry check. A boot needs deterministic time
 * (`deterministic`): the page-ins of phase 5 read the microsecond clock,
 * which without it is the host's (docs/device-contract.md 5.1), and the
 * runtime attaches none.
 *
 * The disk. The base image `base` is read only; lm_boot attaches the disk
 * layer (lm/devices.h lm_disk_attach) over it with the caller's overlay,
 * so its writes (block 1 and the band's pages in PAGE) land in the
 * overlay, each counted in the write generation, and stay attached for
 * the machine. `slots` holds `slot_count` entries, at least the label's
 * blocks; `overlay` room for `capacity` blocks. The label lives in *info,
 * which must outlive the machine, as must the config's memory.
 *
 * Everything on the disk is untrusted: the label is read with the checks
 * of lm_disk_read_label, the band with those of lm_band_decode, and every
 * other value lm_boot takes from it is bounded before use.
 *
 * Returns true when the machine is ready to run, the pager, devices and
 * disk attached for it. Otherwise it returns false with vm->state.stop an
 * LM_STOP_FAULT report for a refusal (section 2, including every
 * condition on which the microcode would ILLOP: `what` names the item,
 * `address` the value refused, or the lm_disk_error_t when the label
 * reader or the band decoder refused; `has_mem` and `mem` the funnel's
 * report when the funnel or the pager refused) or an
 * LM_STOP_UNIMPLEMENTED report for what the runtime cannot build. A stop
 * in phase 5 is filled as lm_run fills one, naming no instruction (fef
 * and pc 0, `row` the item). The machine must not be run, and nothing
 * holds vm (no pager, A-memory window device, device models or disk), so
 * it may be freed or moved.
 */

#ifndef LM_BOOT_H
#define LM_BOOT_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/band.h"
#include "lm/disk.h"
#include "lm/interp.h"

/* The only configured frame count a boot accepts (contract section 2). */
#define LM_BOOT_FRAMES 8192u

typedef struct lm_boot_config {
	const lm_disk_t *base;                  /* the base disk image */
	uint32_t *slots;                        /* the disk layer's slots */
	uint32_t slot_count;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES]; /* the write overlay */
	uint32_t capacity;                      /* overlay blocks */
	uint32_t frames;                        /* configured frames */
	bool deterministic;                     /* deterministic time */
	const lm_events_t *events;              /* the run's event log, or NULL */
} lm_boot_config_t;

/* What lm_boot read from the disk: the label and the partitions it took. */
typedef struct lm_boot_info {
	lm_disk_label_t label;
	uint32_t microload;     /* partition indexes in label */
	uint32_t band;
	uint32_t page;
	char band_name[LM_DISK_PARTITION_NAME_CHARS + 1]; /* vm->band */
	lm_band_info_t band_info;
} lm_boot_info_t;

bool lm_boot(lm_t *vm, const lm_boot_config_t *config, lm_boot_info_t *info);

#endif
