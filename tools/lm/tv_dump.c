/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The headless TV dump (tv_dump.h, docs/device-contract.md 6.1, 6.3).
 */

#include "tv_dump.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/devices.h"

/* A framebuffer byte's pixels, bit 0 leftmost, in PBM order: bit 7 leftmost. */
static uint8_t
reversed(uint8_t b)
{
	uint8_t r = 0;

	for (unsigned i = 0; i < 8; i++)
		r = (uint8_t)((unsigned)r << 1 | ((unsigned)b >> i & 1u));
	return r;
}

bool
lm_tv_dump(const lm_t *vm, FILE *out)
{
	const lm_q_t *tv = lm_tv_memory();
	uint8_t row[LM_TV_WIDTH / 8];

	(void)vm;
	if (tv == NULL)
		return false;
	if (fprintf(out, "P4\n%u %u\n", LM_TV_WIDTH, LM_TV_HEIGHT) < 0)
		return false;
	for (uint32_t y = 0; y < LM_TV_HEIGHT; y++) {
		for (uint32_t j = 0; j < sizeof row; j++) {
			lm_q_t word = tv[y * LM_TV_LINE_WORDS + j / 4u];

			row[j] = reversed((uint8_t)(word >> (8u * (j % 4u))));
		}
		if (fwrite(row, 1, sizeof row, out) != sizeof row)
			return false;
	}
	return fflush(out) == 0;
}
