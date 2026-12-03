/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_BAND_H
#define LM_TOOL_BAND_H

/*
 * `lm band IMAGE NAME [PAGES]`; `pages` is NULL when no page file is
 * written. Returns the process exit status.
 */
int lm_band_main(const char *image, const char *name, const char *pages);

#endif
