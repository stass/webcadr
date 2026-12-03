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
 *     disk attached, so %DISK-OP and a page-in stop until a caller
 *     attaches one (lm_disk_attach, which refuses a disk the partition
 *     does not lie inside, recording the image's blocks with
 *     lm_disk_record);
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

#include "lm/interp.h"
#include "lm/state_image.h"

bool lm_load(lm_t *vm, const uint8_t *bytes, size_t size,
    lm_state_image_t *image);

#endif
