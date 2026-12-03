/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#ifndef LM_TOOL_STATE_H
#define LM_TOOL_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* `lm state IMAGE`. Returns the process exit status. */
int lm_state_main(const char *path);

/* `lm state --rewrite IN OUT`. Returns the process exit status. */
int lm_state_rewrite_main(const char *in_path, const char *out_path);

/* A file read whole into memory; the caller frees `bytes`. */
typedef struct lm_file_bytes {
	uint8_t *bytes;
	size_t size;
} lm_file_bytes_t;

/*
 * Reads the regular file at path, refusing one larger than `max` bytes.
 * Prints the problem and returns false on failure, leaving *out empty
 * (nothing to free).
 */
bool lm_state_read_file(const char *path, uint64_t max, lm_file_bytes_t *out);

/*
 * Writes `size` bytes to path, readable by its owner only: an image's
 * memory holds whatever was typed. The bytes go to a new temporary file
 * beside path (mkstemp creates it 0600), which replaces path only when
 * complete, so a failed write leaves path as it was. Prints the problem
 * and returns false on failure.
 */
bool lm_state_write_file(const char *path, const uint8_t *bytes, size_t size);

#endif
