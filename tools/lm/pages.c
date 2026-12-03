/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A band's carried pages in memory (pages.h), for the lm commands that
 * read guest words from a band. Decoding and validation are the core's
 * (lm/band.h); this file stores what the decoder hands over.
 */

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "image.h"
#include "lm/address_layout.h"
#include "pages.h"

#define PAGE_COUNT (UINT32_C(1) << LM_BAND_PAGE_FIELD_SIZE)

_Static_assert(LM_DISK_BLOCK_WORDS == LM_PAGE_SIZE,
    "a band block is not one virtual page");

/* The sink: keeps a copy of each page. A page sent twice is refused. */
static int
store_page(void *ctx, uint32_t page, const uint32_t *words)
{
	lm_pages_t *pages = ctx;
	uint32_t *copy;

	if (page >= PAGE_COUNT || pages->page[page] != NULL)
		return -1;
	if ((copy = malloc(LM_DISK_BLOCK_WORDS * sizeof(*copy))) == NULL)
		return -1;
	memcpy(copy, words, LM_DISK_BLOCK_WORDS * sizeof(*copy));
	pages->page[page] = copy;
	return 0;
}

lm_pages_t *
lm_pages_load(const char *tool, const char *path, const char *band)
{
	static lm_disk_label_t label;
	lm_pages_t *pages = calloc(1, sizeof(*pages));
	lm_disk_error_t error;
	lm_disk_t disk;
	uint32_t index;
	int fd = -1, ok = 0;

	if (pages == NULL) {
		fprintf(stderr, "%s: out of memory\n", tool);
		return NULL;
	}
	if (lm_image_open(tool, path, &disk, &fd) != 0 ||
	    lm_image_read_label(tool, path, &disk, &label) != 0 ||
	    lm_image_find_partition(tool, path, &label, band, &index) != 0)
		goto out;
	error = lm_band_decode(&disk, &label, index,
	    (lm_band_sink_t){ .page = store_page, .ctx = pages }, &pages->info);
	if (error != LM_DISK_OK) {
		fprintf(stderr, "%s: %s: %s: %s", tool, path, band,
		    lm_disk_strerror(error));
		if (pages->info.bad_region != LM_BAND_NO_REGION)
			fprintf(stderr, " (region %" PRIu32 ")",
			    pages->info.bad_region);
		if (error == LM_DISK_EBAND_SINK)
			fputs(": a page could not be stored", stderr);
		fputc('\n', stderr);
		goto out;
	}
	ok = 1;
out:
	if (fd >= 0)
		close(fd);
	if (!ok) {
		lm_pages_free(pages);
		pages = NULL;
	}
	return pages;
}

void
lm_pages_free(lm_pages_t *pages)
{
	if (pages == NULL)
		return;
	for (uint32_t v = 0; v < PAGE_COUNT; v++)
		free(pages->page[v]);
	free(pages);
}

int
lm_pages_read(void *ctx, uint32_t vaddr, lm_q_t *out)
{
	const lm_pages_t *pages = ctx;
	uint32_t v = vaddr >> LM_PAGE_BITS;

	if (v >= PAGE_COUNT || pages->page[v] == NULL)
		return -1;
	*out = pages->page[v][vaddr & (LM_PAGE_SIZE - 1)];
	return 0;
}

lm_word_reader_t
lm_pages_reader(lm_pages_t *pages)
{
	return (lm_word_reader_t){ lm_pages_read, pages };
}
