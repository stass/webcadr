/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/* Reading a whole input file, bounded, for the lm commands. */

#ifndef LM_TOOL_FILE_H
#define LM_TOOL_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
bool lm_read_file(const char *path, uint64_t max, lm_file_bytes_t *out);

#endif /* LM_TOOL_FILE_H */
