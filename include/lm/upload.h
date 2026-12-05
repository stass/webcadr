/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The upload store (docs/chaosnet-peer.md section 6.3): files the user
 * hands to the machine, served read-only under /upload/. The host adds
 * each file between slices with lm_upload_add(), which appends one entry
 * after the existing ones; an entry never changes or leaves, so an open
 * file keeps reading the entry it opened (section 6.1).
 *
 * The store copies each name and refers to the bytes the host holds,
 * which must not change and must outlive the store. Its reads never
 * answer pending and never fail within an entry. The structure is the
 * host's: the store allocates nothing.
 */

#ifndef LM_UPLOAD_H
#define LM_UPLOAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/store.h"

/* The limits of section 10: files, each within the entry size, and their total. */
#define LM_UPLOAD_FILES_MAX 256u
#define LM_UPLOAD_TOTAL_MAX (UINT64_C(64) << 20)

typedef struct lm_upload_file {
	char name[LM_STORE_NAME_MAX];
	uint32_t name_len;
	const uint8_t *bytes;
	uint32_t length;
	uint64_t mtime;
	bool qfasl;
} lm_upload_file_t;

typedef struct lm_upload {
	lm_store_t store; /* mount &store at /upload/ */
	uint64_t total;   /* the entries' bytes */
	lm_upload_file_t files[LM_UPLOAD_FILES_MAX];
} lm_upload_t;

/* Why lm_upload_add() refused a file (section 6.3). */
typedef enum lm_upload_error {
	LM_UPLOAD_OK,
	LM_UPLOAD_BAD_NAME,  /* outside the name rules, more than one component, or starting with '.' */
	LM_UPLOAD_DUPLICATE, /* equal under the peer's comparison to a name in the store */
	LM_UPLOAD_TOO_LARGE, /* over the entry size */
	LM_UPLOAD_TOO_MANY,  /* the store holds 256 files */
	LM_UPLOAD_TOTAL,     /* the store's total would pass 64 MiB */
	LM_UPLOAD_BAD_TIME   /* a modification time not below 2100 */
} lm_upload_error_t;

/* Makes upload an empty store. */
void lm_upload_open(lm_upload_t *upload);

/*
 * Adds the file name (name_len bytes, the file's own last name component)
 * holding length bytes at bytes, modified at mtime (seconds since 1970:
 * the time it is added), and computes its QFASL flag. Between slices only.
 * Anything but LM_UPLOAD_OK leaves the store unchanged.
 */
lm_upload_error_t lm_upload_add(lm_upload_t *upload, const char *name, size_t name_len,
                                const uint8_t *bytes, size_t length, uint64_t mtime);

/*
 * Why lm_upload_add() would refuse a file of length bytes named name,
 * modified at mtime, before its bytes exist, or LM_UPLOAD_OK; a host that
 * allocates a file's memory only once it passes calls this first.
 */
lm_upload_error_t lm_upload_check(const lm_upload_t *upload, const char *name, size_t name_len, size_t length,
                                  uint64_t mtime);
const char *lm_upload_strerror(lm_upload_error_t error);

#endif
