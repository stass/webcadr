/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_WIRED_H
#define LM_WIRED_H

/*
 * Wired memory (design.md 4.3): the paged pages below the wired size are
 * translated without the page hash table, each to the frame of its own
 * number. The wired size is the word %SYS-COM-WIRED-SIZE of the system
 * communication area, in words, read at its physical address as lm_load
 * reads it (the area lies in wired memory). These are the one statement
 * of that rule: the funnel's lookup (src/core/mem.c), lm_load
 * (src/image/load.c) and the tools that read a state image (tools/lm) all
 * use them, so every reader translates a page as the engine does. Pure:
 * no state, no I/O.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/disk_layout.h"
#include "lm/word.h"

/* The physical word address of %SYS-COM-WIRED-SIZE. */
#define LM_WIRED_SIZE_ADDRESS \
	(LM_BAND_SYSTEM_COMMUNICATION_ADDRESS + LM_SYS_COM_WIRED_SIZE)

/*
 * The wired size in pages that `word`, the content of
 * LM_WIRED_SIZE_ADDRESS, gives through its pointer field; false, as
 * lm_load refuses it, when that is not a whole number of pages or runs
 * past the paged space.
 */
static inline bool
lm_wired_pages(lm_q_t word, uint32_t *pages)
{
	uint32_t words = lm_q_pointer(word);

	if (words % LM_PAGE_SIZE != 0 || words > LM_PAGED_LIMIT)
		return false;
	*pages = words >> LM_PAGE_BITS;
	return true;
}

/*
 * Whether paged page `page` is wired under a wired size of `wired` pages;
 * if so *frame is the frame it is in, the page's own number.
 */
static inline bool
lm_wired_frame(uint32_t page, uint32_t wired, uint32_t *frame)
{
	if (page >= wired)
		return false;
	*frame = page;
	return true;
}

#endif /* LM_WIRED_H */
