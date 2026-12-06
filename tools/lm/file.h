/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Reading a whole input file, bounded, creating an output file, and
 * parsing a command line count and start time, for the lm commands.
 */

#ifndef LM_TOOL_FILE_H
#define LM_TOOL_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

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

/*
 * Reads up to n bytes from the start of the regular file at path into
 * bytes and sets *got; never waits on a FIFO or device. Prints the
 * problem and returns false when path is not a regular file.
 */
bool lm_read_prefix(const char *path, uint8_t *bytes, size_t n, size_t *got);

/*
 * Writes bytes[0, size) as a new file at path, as lm_create_private()
 * creates one: never over an existing file and never through a symbolic
 * link at path. The bytes go to a temporary file beside it with an
 * unpredictable name, which a hard link publishes at path once they are
 * all written, so path names the whole file or nothing. The directory's
 * file system must support hard links. False, with path left as it was,
 * on any failure.
 */
bool lm_write_private(const char *path, const uint8_t *bytes, size_t size);

/*
 * Creates the file at path for run data (records, traces, screen dumps):
 * owner-only (0600), never over an existing file and never through a
 * symbolic link. NULL when it is refused.
 */
FILE *lm_create_private(const char *path);
/* Why lm_create_private failed, from its errno: a path that exists is named so, since lm never overwrites a file. */
const char *lm_create_strerror(int error);

/*
 * A command line count: decimal digits only, no sign or space, at most
 * UINT64_MAX. False, *value unchanged, for anything else.
 */
bool lm_parse_count(const char *text, uint64_t *value);

/*
 * A start time as the reference's start_time is written (docs/reference.md,
 * Deterministic mode): exactly YYYY-MM-DD HH:MM:SS, GMT, 1900 to 2035, as
 * seconds since 1900-01-01 GMT. False, *out unspecified, for anything else.
 */
bool lm_parse_start_time(const char *text, uint64_t *out);

#endif /* LM_TOOL_FILE_H */
