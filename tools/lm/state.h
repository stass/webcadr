/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_STATE_H
#define LM_TOOL_STATE_H

#include <stdbool.h>

#include "file.h"
#include "lm/state_image.h"

/* lm state IMAGE, lm dev state --rewrite IN OUT (state.c). */
int lm_state_main(int argc, char **argv);

/* lm state-diff [--max N] A B (state_diff.c). */
int lm_state_diff_main(int argc, char **argv);

/*
 * Reads the untrusted image at path whole into *file and checks every
 * reader rule (docs/state-contract.md 4), bounding the file by its
 * prefix's facts before reading it: *view then points into file->bytes,
 * which the caller frees. Otherwise prints the problem (prefixed by who,
 * or by lm: for a failed read) and returns false with nothing to free.
 */
bool lm_state_read_view(const char *who, const char *path, lm_file_bytes_t *file, lm_state_view_t *view);

#endif
