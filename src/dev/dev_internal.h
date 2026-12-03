/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * What the device models share among themselves (src/dev).
 */

#ifndef LM_DEV_INTERNAL_H
#define LM_DEV_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "lm/device_record.h"
#include "lm/interp.h"
#include "lm/mem.h"

/*
 * The keyboard's view of the stored IOB CSR (docs/device-contract.md
 * 3.1, 8): unknown in a loaded machine without a device record, enabled
 * once a write has set bit 2, else disabled (unwritten, or bit 2 clear).
 */
typedef enum lm_dev_csr {
	LM_DEV_CSR_UNKNOWN,
	LM_DEV_CSR_DISABLED,
	LM_DEV_CSR_ENABLED
} lm_dev_csr_t;

lm_dev_csr_t lm_dev_keyboard_csr(void);

/*
 * The Chaosnet interface (chaos.c; docs/device-contract.md 13). The
 * Unibus handler passes it an access to one of its registers, `offset`
 * bytes above 764140, with a write's bits 0-15 in *word; it returns NULL,
 * or the refusal, having changed nothing. lm_dev_chaos_unknown gives the
 * state of a loaded machine without a device record (unknown) and the
 * default address; lm_dev_chaos_power_on a booted machine's, with the
 * configured address (lm_chaos_set_address). Both bind the interface to
 * vm, the machine the devices are attached to (NULL: none).
 */
const char *lm_dev_chaos_access(lm_device_op_t op, uint32_t offset,
    lm_q_t *word);
void lm_dev_chaos_unknown(const lm_t *vm);
void lm_dev_chaos_power_on(const lm_t *vm);

/*
 * The interface's part of the device record (lm/device_record.h):
 * lm_dev_chaos_restore installs a valid one (lm_device_record_valid),
 * known, for the bound machine, keeping
 * the configured address; lm_dev_chaos_save fills it and returns true, or
 * returns false, filling nothing, while the state is unknown.
 */
void lm_dev_chaos_restore(const lm_device_record_t *record);
bool lm_dev_chaos_save(lm_device_record_t *record);

#endif
