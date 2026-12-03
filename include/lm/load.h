/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Loading a state image into a machine (docs/lockstep.md section 2).
 *
 * lm_load reads a version 2 image, complete or partial, through the
 * validating reader (lm/state_image.h) into the store of lm/mem.h, and
 * fills an lm_t from it:
 *
 *   - the store: configured_frames frames, the recorded ones loaded; in a
 *     partial image every other frame is absent (lm_state_store_sink);
 *   - the page hash table, declared to the funnel from the A-memory
 *     registers A-V-PAGE-TABLE-AREA (its store index: the table is
 *     wired), A-PHT-INDEX-MASK and A-PHT-INDEX-LIMIT (in words, a whole
 *     number of entries), and the wired size, the word
 *     %SYS-COM-WIRED-SIZE of the system communication area read through
 *     the physical funnel (in words, a whole number of pages); the pointer
 *     field of each word is taken;
 *   - vm->a_memory from AMEM's window and compared words (lm/interp.h),
 *     with the A-memory window's device installed for vm
 *     (lm/a_memory.h), and the pager for vm (lm/pager.h) with the paging
 *     partition of the pointer fields of A-DISK-OFFSET and A-DISK-MAXIMUM,
 *     none when the size is 0, so vm must stay where it is while it runs;
 *   - the device models (lm/devices.h) installed for vm by
 *     lm_devices_attach, with the image's device record (DEVS) restored
 *     by lm_devices_restore, or the no-record state without one, and no
 *     disk attached, so %DISK-OP and a page-in stop until the caller
 *     attaches the image's disk with lm_load_disk (below);
 *   - vm->state from MACH;
 *   - the facts of lm_t from A-memory (profiles/100/README.md,
 *     state_registers): the regular PDL's bounds A-QLPDLO and A-QLPDLH and
 *     the special PDL's A-QLBNDO, A-QLBNDH and A-QLBNDRH (its array's
 *     end), untyped words taken whole, each high limit the first address
 *     past its words (docs/state-contract.md section 3);
 *     the constants origin, the pointer field of A-V-CONSTANTS-AREA; NIL
 *     and T, the words A-V-NIL and A-V-TRUE. A fact whose word (for the
 *     constants origin, its pointer) is zero stays unknown, and the
 *     interpreter stops UNIMPLEMENTED where it needs it. localp_known is
 *     set when A-LOCALP equals the local block the interpreter derives
 *     from the frame at ap (docs/state-contract.md D7), compared as
 *     PDL-buffer indexes, relative to M-AP; when the frame's entry state
 *     cannot be peeked it stays unknown.
 *
 * The image is untrusted: every register is bounded before use. The
 * loaded machine must pass lm_run's entry check (lm/interp.h), so a PDL
 * whose bounds do not bracket ap, ipmark and sp (sp below A-QLPDLH), or a
 * special PDL whose bounds do not bracket sb (origin - 1 <= sb <
 * A-QLBNDRH) or whose limits are out of order or past the paged space,
 * refuses the image. So does an A-LOWEST-DIRECT-VIRTUAL-ADDRESS other than
 * LM_PAGED_LIMIT, where the funnel's paged space ends (design.md 4.3),
 * and Chaosnet transmit words the runtime does not implement
 * (lm_chaos_a_memory_valid, docs/device-contract.md 13.8).
 *
 * *image receives the image's fixed sections: its identity, MACH, the
 * A-memory words and the record headers; a comparison reads from it the
 * MACH words lm_state_t has no field for and the disk section
 * (docs/lockstep.md 5.3). vm->band is left NULL.
 *
 * Returns true when the machine is ready to run. On a refusal it returns
 * false, vm->state.stop is an LM_STOP_FAULT report and the machine must
 * not be run. `what` says what was refused; the reader's refusal is
 * lm_state_strerror() of its error. When the funnel refused, `has_mem` is
 * set and `mem` is its report. Otherwise `address` names what was
 * refused, as `what` says: the A-memory address of a register, the
 * wired size, or (from lm_run's entry check) sp or sb. The store is then
 * unspecified, but the A-memory window's device is installed for no
 * machine, so a refused vm may be freed or moved.
 */

#ifndef LM_LOAD_H
#define LM_LOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/disk.h"
#include "lm/interp.h"
#include "lm/state_image.h"

bool lm_load(lm_t *vm, const uint8_t *bytes, size_t size,
    lm_state_image_t *image);

/*
 * The disk of a loaded image (design.md 10.3 DISK, 11.5): its base image,
 * read only, and caller-owned memory for the disk layer (lm/devices.h
 * lm_disk_config_t), which must outlive the attachment. `slots` holds
 * slot_count entries and `overlay` room for `capacity` blocks: the
 * image's recorded blocks and every block the run writes. A host that
 * cannot bound the run's writes gives a block of overlay per block of
 * the disk.
 */
typedef struct lm_load_disk_config {
	const lm_disk_t *base;
	uint32_t *slots;
	uint32_t slot_count;
	uint8_t (*overlay)[LM_DISK_BLOCK_BYTES];
	uint32_t capacity;
} lm_load_disk_config_t;

typedef enum lm_load_disk_error {
	LM_LOAD_DISK_OK = 0,
	LM_LOAD_DISK_EARGUMENT,   /* loaded, config or base is NULL */
	LM_LOAD_DISK_ENOT_LOADED, /* the bytes are not the image loaded */
	LM_LOAD_DISK_EOVERLAY,    /* the image names a persistent overlay */
	LM_LOAD_DISK_ELABEL,      /* the base's label cannot be read */
	LM_LOAD_DISK_EGEOMETRY,   /* the label's blocks differ from IDNT's */
	LM_LOAD_DISK_EDIGEST,     /* the base image's SHA-256 differs */
	LM_LOAD_DISK_EBAND,       /* the band's blocks in the base differ */
	LM_LOAD_DISK_EMICROLOAD,  /* the microload's blocks in the base differ */
	LM_LOAD_DISK_EMEMORY,     /* the slots or overlay are too small */
	LM_LOAD_DISK_EATTACH,     /* lm_disk_attach refused the disk */
	LM_LOAD_DISK_EIMAGE,      /* the image cannot be read */
	LM_LOAD_DISK_ERECORD,     /* a DISK block cannot be recorded (defensive) */
} lm_load_disk_error_t;

/* A short NUL-terminated description of an error code. */
const char *lm_load_disk_strerror(lm_load_disk_error_t error);

/*
 * Attaches the disk of the image lm_load has just loaded from `bytes` into
 * *loaded, so the machine resumes paging and %DISK-OP. It reads the image
 * again, in one pass:
 *
 *   0. The bytes must hold the image lm_load filled *loaded from: the same
 *      IDNT, boundary, time, record counts and overlay identifier.
 *   1. An image whose DISK section names a persistent overlay (a nonzero
 *      identifier) is refused: that overlay is the host's (design 11.5),
 *      and the image records none of its blocks.
 *   2. The base must be the image's (IDNT): its label readable with
 *      IDNT's disk blocks, and the SHA-256 of its base->blocks blocks and
 *      of IDNT's band and microload extents in it equal to IDNT's, so a
 *      base cut short or extended differs too. Hashing reads every block
 *      of the base, and the band's and microload's once more.
 *   3. The disk layer is attached over the base with the image's write
 *      generation (lm_disk_attach, which refuses a label the paging
 *      partition lm_load declared does not lie inside); for a partial
 *      image every block is absent until recorded.
 *   4. The DISK section's blocks are recorded into the overlay
 *      (lm_disk_record), so a read sees each as the image holds it and
 *      lm_save writes them back unchanged.
 *
 * The base is never written: every write goes to the overlay. A partial
 * image's base is hashed too, as an identity check, though no block of it
 * is read afterwards. Any disk attached before is detached first; on a
 * refusal none stays attached. The disk layer is a single instance and
 * this function is not reentrant.
 */
lm_load_disk_error_t lm_load_disk(const lm_state_image_t *loaded,
    const uint8_t *bytes, size_t size, const lm_load_disk_config_t *config);

#endif
