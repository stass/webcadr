/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_TV_DUMP_H
#define LM_TOOL_TV_DUMP_H

#include <stdbool.h>
#include <stdio.h>

#include "lm/interp.h"

/*
 * Writes the TV framebuffer of vm (lm/devices.h) to out as a binary PBM
 * (P4), docs/device-contract.md 6.3: the header `P4\n768 963\n`, then 963
 * rows of 96 bytes, pixel x of a row in bit 7 - x mod 8 of its byte x / 8,
 * 1 where the framebuffer bit is 1. It reads the device's words without
 * the funnel, so it changes nothing. False when the TV memory is unknown
 * (a loaded machine with no device record) or a write fails.
 */
bool lm_tv_dump(const lm_t *vm, FILE *out);

#endif
