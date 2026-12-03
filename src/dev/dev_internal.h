/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * What the device models share among themselves (src/dev).
 */

#ifndef LM_DEV_INTERNAL_H
#define LM_DEV_INTERNAL_H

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

#endif
