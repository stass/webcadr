/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The release pack: the pinned release tree as one file, served read-only
 * as a store (docs/chaosnet-peer.md section 6.2). tools/build-pack writes
 * it. All integers are unsigned little-endian; the areas are contiguous in
 * this order:
 *
 *   header   20 bytes: "LMPK", version 1, entry count n, the name area's
 *            size, the data area's size (32 bits each after the magic)
 *   entries  32 bytes each: name offset and length (32 bits each), the
 *            modification time (64 bits), data offset and length (32 bits
 *            each), 64 zero bits
 *   names    the names, ASCII, unterminated
 *   data     the files' bytes
 *
 * Each entry's name starts where the previous entry's ended, from 0, and
 * so does its data, so neither area has a gap or an overlap. The pack is
 * untrusted: lm_pack_open checks all of it before anything is used and
 * refuses it whole on any failure.
 */

#ifndef LM_PACK_H
#define LM_PACK_H

#include <stddef.h>
#include <stdint.h>

#include "lm/store.h"

#define LM_PACK_MAGIC        "LMPK"
#define LM_PACK_VERSION      1u
#define LM_PACK_HEADER_BYTES 20u
#define LM_PACK_ENTRY_BYTES  32u
/* The largest pack accepted (section 10). */
#define LM_PACK_SIZE_MAX     (UINT32_C(64) << 20)

typedef enum lm_pack_error {
	LM_PACK_OK = 0,
	LM_PACK_TOO_LARGE,         /* over LM_PACK_SIZE_MAX */
	LM_PACK_TRUNCATED,         /* shorter than the header */
	LM_PACK_BAD_MAGIC,
	LM_PACK_BAD_VERSION,
	LM_PACK_TOO_MANY_ENTRIES,  /* over LM_STORE_ENTRIES_MAX */
	LM_PACK_BAD_SIZE,          /* the areas do not add up to the size */
	LM_PACK_BAD_NAME_EXTENT,   /* a name not where the last one ended */
	LM_PACK_BAD_DATA_EXTENT,   /* data not where the last entry's ended */
	LM_PACK_ENTRY_TOO_LARGE,   /* over LM_STORE_ENTRY_SIZE_MAX */
	LM_PACK_BAD_MTIME,         /* at or past LM_STORE_MTIME_LIMIT */
	LM_PACK_BAD_RESERVED,      /* the entry's last 64 bits not zero */
	LM_PACK_BAD_NAME,          /* outside the store's name rules */
	LM_PACK_NAMES_UNORDERED,   /* not strictly ascending */
} lm_pack_error_t;

/* No single entry is at fault. */
#define LM_PACK_NO_ENTRY UINT32_MAX

/*
 * Checks the pack in bytes[0, size). When every check passes it fills
 * *store to serve the pack and returns LM_PACK_OK. The store reads the
 * bytes on every call and never writes them: they must outlive the store
 * and must not change while it lives, so a host reads the pack into its
 * own memory rather than mapping a file another process could change.
 * On a refusal *store has no entries and *bad_entry names the entry at
 * fault, or is LM_PACK_NO_ENTRY when no single entry is.
 */
lm_pack_error_t lm_pack_open(const uint8_t *bytes, size_t size,
    lm_store_t *store, uint32_t *bad_entry);

/* A short description of error, for messages. */
const char *lm_pack_strerror(lm_pack_error_t error);

#endif
