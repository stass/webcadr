/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_CENSUS_H
#define LM_TOOL_CENSUS_H

#include "lm/decode.h"

/* `lm census IMAGE BAND` (census.c); returns the exit status. */
int lm_census_main(const char *image, const char *band);

/*
 * The id of the operation catalog row that selects `op` (catalog_rows.h),
 * or NULL when no row or more than one does.
 */
const char *lm_catalog_row(const lm_op_t *op);

#endif
