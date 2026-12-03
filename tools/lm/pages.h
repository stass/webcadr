/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_PAGES_H
#define LM_TOOL_PAGES_H

#include <stdint.h>

#include "lm/band.h"
#include "lm/fef.h"

/*
 * The virtual pages a band carries, decoded into memory by the core's band
 * decoder (lm/band.h): page[v] holds virtual page v's words, or is NULL
 * when the band does not carry it. A page not carried is unreadable, not
 * zero: the loader's contents for it (design.md 10.1) are no part of the
 * band.
 */
typedef struct lm_pages {
	uint32_t *page[1u << LM_BAND_PAGE_FIELD_SIZE];
	lm_band_info_t info;
} lm_pages_t;

/*
 * Decodes band partition `band` of the disk image at `path` into a new
 * lm_pages_t. Prints the image's size on stdout; on failure prints a
 * message naming `tool` on stderr and returns NULL. The caller frees the
 * result with lm_pages_free.
 */
lm_pages_t *lm_pages_load(const char *tool, const char *path,
    const char *band);

void lm_pages_free(lm_pages_t *pages);

/*
 * Reads the word at virtual address `vaddr` (lm_word_read_t, with an
 * lm_pages_t as ctx): fails for an address past the page field or on a
 * page the band does not carry.
 */
int lm_pages_read(void *ctx, uint32_t vaddr, lm_q_t *out);

/* An lm_word_reader_t over `pages`. */
lm_word_reader_t lm_pages_reader(lm_pages_t *pages);

#endif
