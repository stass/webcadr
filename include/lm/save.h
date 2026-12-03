/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Saving a machine as a state image (design.md 10.3, docs/state-contract.md
 * 6.2): the inverse of lm_load (lm/load.h). lm_load of the image gives
 * back the MACH fields, the facts, the A-memory, the page hash table and
 * the store and the paging partition; not what an image does not carry
 * (lm/load.h): the disk layer and band, so a run from it stops at the
 * first page-in or %DISK-OP until the caller attaches the disk with
 * lm_load_disk (lm/load.h). The device record
 * (DEVS) is written when every part of the device state is known
 * (lm_devices_save, docs/state-contract.md 6.3). It reads the machine, the store of lm/mem.h and
 * the disk layer of lm/devices.h, and changes nothing.
 *
 * The image is complete: the store's frames that are not all zero, every
 * one present (a store with an absent frame cannot be saved), and the
 * disk layer's overlay blocks in increasing block order with its write
 * generation and a zero overlay identifier, so the recorded blocks are
 * every block written since the base image (design 10.3, DISK).
 *
 * MACH is vm->state's fields, the flags derived: deterministic time when
 * next_tick is nonzero (the reader allows next_tick 0 only without it),
 * never partial.
 *
 * AMEM is vm->a_memory, which holds the compared set and zero elsewhere
 * (lm/interp.h), with the registers lm_load reads the machine's facts from
 * written from those facts, since vm->a_memory does not hold them:
 *
 *   - A-V-PAGE-TABLE-AREA, A-PHT-INDEX-MASK and A-PHT-INDEX-LIMIT, the
 *     funnel's page hash table (lm_mem_page_table): the origin a fixnum,
 *     the mask and limit untyped;
 *   - A-QLPDLO, A-QLPDLH, A-QLBNDO, A-QLBNDH and A-QLBNDRH, the PDL
 *     bounds, untyped;
 *   - A-V-CONSTANTS-AREA, a fixnum of the constants origin, and A-V-NIL
 *     and A-V-TRUE, each zero while its fact is unknown, which lm_load
 *     reads back as unknown;
 *   - A-DISK-OFFSET and A-DISK-MAXIMUM, the paging partition the pager
 *     holds (lm_pager_partition), untyped, or 0 and 0 when none is
 *     declared, which lm_load reads back as none. The values fit the
 *     pointer field: the boot takes them from a label whose partitions
 *     lie on a disk of at most LM_DISK_MAX_BLOCKS blocks, the load from
 *     pointer fields;
 *   - A-CATCH-COUNT and A-CATCH-ACTION, the catch fields, whole words;
 *   - M-AP and A-LOCALP, PDL-buffer indexes, of which lm_load uses only
 *     the difference (docs/state-contract.md D7). M-AP is ap's offset from
 *     A-QLPDLO modulo the buffer's words. A-LOCALP is M-AP plus the local
 *     block origin of the frame at ap when localp_known and that frame's
 *     entry state can be peeked, else M-AP plus 0400, which no 8-bit
 *     origin equals, so lm_load reads it back as unknown.
 *
 * Each word carries the tag the CADR's does in both S0.7 exports, as the
 * loader-words table of docs/state-contract.md 6.2 lists them; lm_load
 * takes the pointer field of the table registers and A-V-CONSTANTS-AREA.
 * M-AP is 3 at the first instruction of a boot (docs/boot-contract.md 9),
 * which these rules reproduce; A-LOCALP is derived and not compared (X5).
 * The CADR's M-AP elsewhere is unverified, and lm_load does not see it.
 *
 * The functions build freestanding and do no I/O but the base image's
 * read function.
 */

#ifndef LM_SAVE_H
#define LM_SAVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/boot.h"
#include "lm/disk.h"
#include "lm/interp.h"
#include "lm/state_image.h"

/*
 * IDNT of a machine lm_boot booted from `base` with *info: the profile,
 * the microcode version A-VERSION from vm->a_memory, the label's block
 * count (the disk the disk layer models, so every block it can write lies
 * below it), the SHA-256 of the base image's `base->blocks` blocks, and the
 * label's current band and microload with the SHA-256 of their blocks in
 * the base image. Returns false when the base image cannot read a block
 * that names, *ident then unspecified.
 */
bool lm_save_ident(const lm_t *vm, const lm_disk_t *base,
    const lm_boot_info_t *info, lm_state_ident_t *ident);

/*
 * Fills *image, the fixed sections and record counts of vm's image, with
 * identity *ident. Returns false when a frame of the store cannot be read
 * (absent), *image then unspecified. lm_state_image_size(image) is the
 * size lm_save_write needs.
 */
bool lm_save_describe(const lm_t *vm, const lm_state_ident_t *ident,
    lm_state_image_t *image);

/*
 * Writes the image *image describes, its records read from the store and
 * the disk layer, which must not have changed since lm_save_describe; as
 * lm_state_image_write, which validates what it wrote. A store or overlay
 * that no longer matches the counts fails with LM_STATE_ESOURCE.
 */
lm_state_error_t lm_save_write(const lm_state_image_t *image, uint8_t *out,
    size_t capacity, size_t *size);

#endif
