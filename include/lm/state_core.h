/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Loading and saving a machine's state image (docs/state-contract.md
 * section 5; design.md 10.1), over the version 3 codec (lm/state_image.h).
 *
 * The core is the machine a host assembles: the processor with its fetch
 * source and measurement structure, the memory side with the bus
 * interface's registers, the four device models, and the disk layer's
 * write overlay (lm/disk_overlay.h), with what the host declares about what it
 * attached: the base disk, its current band and microload, and the
 * overlay's identifier. The device models are the DEVS record: each
 * model's state structure holds its block's fields in their order.
 *
 * A load checks the whole image and every refusal before it changes
 * anything, so a refused load leaves the core, the overlay's slot table
 * and its blocks as they were. Then it rebuilds the machine from a freshly
 * initialised processor and the image. A save refuses a machine stopped
 * FAULT or UNIMPLEMENTED (decision O4).
 */

#ifndef LM_STATE_CORE_H
#define LM_STATE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_chaos.h"
#include "lm/cadr_disk.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm/disk.h"
#include "lm/state_image.h"

typedef struct lm_state_core {
	/* The machine, every pointer set; the disk layer is lm/disk_overlay.h's attached disk. */
	lm_cadr_t *cpu;              /* with its fetch source; deterministic is the host's */
	lm_cadr_measure_t *measure;  /* not machine state: a load clears it (decision O3) */
	lm_cadr_memory_t *memory;
	lm_cadr_disk_t *disk;
	lm_cadr_iob_t *iob;
	lm_cadr_tv_t *tv;
	lm_cadr_chaos_t *chaos;

	/*
	 * What the host declares: the attached base disk (its blocks and
	 * SHA-256), the band and microload a save names, and the PROM's digest.
	 * A load compares the base with the image's and takes the image's
	 * identity, so a save after a load names what the image named.
	 */
	lm_state_identity_t identity;
	/* The attached persistent overlay's identifier; all zero for the in-memory overlay. */
	uint8_t overlay_id[LM_STATE_OVERLAY_BYTES];

	/*
	 * Set by a load: whether the machine came from a partial image, which
	 * of IMEM and DMEM that image omitted, and the digests IDNT named for
	 * them. A save of such a machine writes a partial image of the frames
	 * physical memory holds present (lm/cadr_memory.h), omitting a section
	 * the image omitted while its contents still have that digest, so a
	 * loaded image saves back as its own bytes and a changed control store
	 * or dispatch memory is saved, never lost.
	 */
	bool partial;
	bool omit_imem;
	bool omit_dmem;
	uint8_t imem_sha256[LM_SHA256_BYTES];
	uint8_t dmem_sha256[LM_SHA256_BYTES];

	/* A save's device record, built here before the writer copies it. */
	uint8_t devs[LM_STATE_DEVS_BYTES];
} lm_state_core_t;

/*
 * Loads image[0, size) into core. limit is the host's bound of rule F2;
 * prom[0, prom_size) the PROM image the load installs; imem[0, imem_size)
 * and dmem[0, dmem_size) the control store and dispatch memory, in IMEM's
 * and DMEM's encoding, for a partial image that omits them (NULL
 * otherwise; a section the image holds ignores its argument). Returns any reader rule
 * the image breaks, else the first refusal of section 5 in this order:
 * LM_STATE_PROM_OTHER, the IMEM and DMEM refusals, LM_STATE_FRAMES_OTHER,
 * LM_STATE_DISK_OTHER (also when no disk is attached, or the attached
 * disk's blocks are not the declared base's), LM_STATE_OVERLAY_GENERATION
 * (also for an image that records its blocks while the core's overlay is
 * persistent),
 * LM_STATE_OVERLAY_CAPACITY, LM_STATE_OVERLAY_NOT_EMPTY. On any of them
 * nothing has changed. On LM_STATE_OK the machine is the image's, as of
 * its last completed step: the fetch source's generation has grown, the
 * stop record and the measurement structure are clear, the log's
 * position is the image's events_delivered (lm_cadr_t), every slot's held
 * interrupt request has been presented, a partial image's unrecorded
 * frames are absent (lm/cadr_memory.h), and with a zero overlay
 * identifier the overlay holds exactly the image's blocks. The image's
 * device record replaces every device register, the Chaosnet interface's
 * host address included.
 */
lm_state_rule_t lm_load_state(lm_state_core_t *core, const uint8_t *image, size_t size,
    uint64_t limit, const uint8_t *prom, size_t prom_size, const uint8_t *imem, size_t imem_size,
    const uint8_t *dmem, size_t dmem_size);

/*
 * The identity a host declares for the base disk image it attached
 * (lm_state_core_t identity): the label's blocks, the SHA-256 of the
 * base's blocks, the partitions the label's current band and microload
 * name with the SHA-256 of their blocks in the base, and the profile's
 * PROM digest. It reads the whole base image. False when a block cannot
 * be read or the label's current band or microload names no partition
 * it holds; *id is then unspecified.
 */
bool lm_state_identify(const lm_disk_t *base, const lm_disk_label_t *label,
    lm_state_identity_t *id);

/*
 * As lm_state_identify(), with the base image's SHA-256 declared by the
 * host instead of computed: for a host that serves the base with its
 * persistent overlay applied (design.md 10.2), whose blocks are then not
 * the base's. The partitions' digests are of their blocks as base serves
 * them; nothing but a person reads them (docs/state-contract.md 3.1).
 */
bool lm_state_identify_declared(const lm_disk_t *base, const lm_disk_label_t *label,
    const uint8_t disk_sha256[LM_SHA256_BYTES], lm_state_identity_t *id);

/* The size of the image lm_save_state() writes of core now. */
uint64_t lm_save_state_size(lm_state_core_t *core);

/*
 * Writes core's image to out[0, capacity) and sets *size. LM_STATE_STOPPED
 * for a machine stopped FAULT or UNIMPLEMENTED, LM_STATE_ESPACE when
 * capacity is below lm_save_state_size(); out is then unwritten. The stop
 * is the stop record (cpu->stopped), which the step itself sets at a
 * terminal stop (lm_step), whichever entry point ran it.
 */
lm_state_rule_t lm_save_state(lm_state_core_t *core, uint8_t *out, size_t capacity, size_t *size);

/*
 * The SHA-256 of the bytes lm_save_state() writes of core as it stands,
 * written to scratch[0, capacity) on the way and cleared after, whether or not the machine
 * is stopped: a stopped machine yields a digest and no image, so it still
 * cannot be saved or loaded (docs/design-ucode-compiler.md 11). The stop
 * record is not in the image; a caller compares it apart. LM_STATE_ESPACE,
 * with digest unwritten, as lm_save_state().
 */
lm_state_rule_t lm_state_digest(lm_state_core_t *core, uint8_t *scratch, size_t capacity,
                                uint8_t digest[LM_SHA256_BYTES]);

#endif /* LM_STATE_CORE_H */
