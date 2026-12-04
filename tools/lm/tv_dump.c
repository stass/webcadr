/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* The screen dump of lm boot (tv_dump.h). */

#include "tv_dump.h"

#include <stdlib.h>

bool
lm_tv_dump(FILE *out, const lm_cadr_tvds_t *tv, uint32_t height)
{
	size_t size = lm_cadr_tv_pbm_size(height);
	char *text = size != 0 ? malloc(size) : NULL;
	bool ok = text != NULL && lm_cadr_tv_pbm(tv, height, text, size) == size &&
	          fwrite(text, 1, size, out) == size;

	free(text);
	/* fclose reports a write that buffering delayed. */
	return fclose(out) == 0 && ok;
}
