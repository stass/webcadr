/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_CENSUS_H
#define LM_TOOL_CENSUS_H

/* `lm census IMAGE BAND` (census.c); returns the exit status. */
int lm_census_main(const char *image, const char *band);

#endif
