/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_TV_DUMP_H
#define LM_TOOL_TV_DUMP_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "lm/cadr_tv.h"

/*
 * The screen dump of lm boot: the TV state's first height lines as the
 * reference's screenshot (lm_cadr_tv_pbm), written to out, a file
 * lm_create_private() created. out is closed in every case. False when
 * the height is refused, memory runs out or the write or close fails.
 */
bool lm_tv_dump(FILE *out, const lm_cadr_tvds_t *tv, uint32_t height);

#endif
