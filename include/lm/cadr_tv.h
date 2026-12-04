/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The TV (docs/device-contract.md section 8; profiles/100/devices.json tv):
 * the TV memory at Xbus 17000000-17077777 and the control registers at
 * 17377760-17377767.
 *
 * Data flow. The guest reads and writes the memory and the registers
 * through the bus access, which hands both ranges to lm_cadr_tv_t's slot;
 * a map entry naming physical page 36000 reaches the memory through the
 * same bus access (tv_page_rule). The host tells the TV of each 60 Hz tick
 * (lm_cadr_tv_tick()), at which, with mode bit 3 set, the TV sets mode
 * bit 4 and raises the Xbus interrupt through the funnel of
 * lm/cadr_memory.h. The host's display reads state.memory and state.mode
 * bit 2 and changes nothing (display).
 *
 * Bounds. The memory is a fixed array exactly as long as its address
 * range, indexed by the address's offset after the range check; the sync
 * RAM is indexed by sync_pointer, which every write masks to 12 bits, the
 * RAM's length. Both are part of the structure, so the host allocates
 * them with it and every word starts initialised.
 *
 * Stops. None: every address of both ranges answers. The write-only
 * registers' reads and the undecoded addresses 17377764-17377767 answer
 * as undecoded (0 and Xbus NXM), so no stale bus word reaches the guest.
 */

#ifndef LM_CADR_TV_H
#define LM_CADR_TV_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/cadr_memory.h"

/* The TV memory and the sync RAM, in u32 (decimal 32768 and 4096). */
#define LM_CADR_TV_MEMORY_WORDS 0100000u
#define LM_CADR_TV_SYNC_RAM_WORDS 010000u

/* The mode register's bits (device contract 8.1). */
#define LM_CADR_TV_MODE_BLACK_ON_WHITE (UINT32_C(1) << 2)
#define LM_CADR_TV_MODE_INTERRUPT_ENABLE (UINT32_C(1) << 3)
#define LM_CADR_TV_MODE_VERTICAL (UINT32_C(1) << 4)

/*
 * The TVDS block of the device record (device contract 2; devices.json
 * tv devs_fields), in its order; the pad field is the record's. The guest
 * changes every field through the registers; the tick sets mode bit 4;
 * power-on clears every field; the bus reset changes nothing.
 */
typedef struct lm_cadr_tvds {
	uint32_t mode;                                      /* 32 bits */
	uint32_t sync_pointer;                              /* mask 7777 */
	uint32_t vertical_spacing;                          /* 32 bits */
	uint32_t sync_ram[LM_CADR_TV_SYNC_RAM_WORDS];       /* mask 377 each */
	uint32_t memory[LM_CADR_TV_MEMORY_WORDS];           /* word i at 17000000 + i */
} lm_cadr_tvds_t;

/* The TV: its device-record state and the memory side it raises the Xbus interrupt on. */
typedef struct lm_cadr_tv {
	lm_cadr_tvds_t state;
	lm_cadr_memory_t *memory;
} lm_cadr_tv_t;

/*
 * Powers on the TV (every field 0) and attaches it to memory's TV slot.
 * False, with nothing attached, when an argument is NULL. tv and memory
 * must outlive the attachment.
 */
bool lm_cadr_tv_init(lm_cadr_tv_t *tv, lm_cadr_memory_t *memory);

/*
 * One 60 Hz tick (vertical_interrupt): with mode bit 3 set, mode bit 4
 * sets and the Xbus interrupt is raised; with bit 3 clear nothing changes.
 */
void lm_cadr_tv_tick(lm_cadr_tv_t *tv);

#endif
