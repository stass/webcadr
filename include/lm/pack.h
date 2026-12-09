/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The release pack: the pinned release tree as one file, served read-only
 * as a store (docs/chaosnet-peer.md section 6.2). tools/build-pack writes
 * it. All integers are unsigned little-endian; the areas are contiguous in
 * this order:
 *
 *   header   20 bytes: "LMPK", version 3, entry count n, the name area's
 *            size, the data area's size (32 bits each after the magic)
 *   entries  32 bytes each: name offset and length (32 bits each), the
 *            modification time (64 bits), data offset and length (32 bits
 *            each), flags (32 bits: bit 0 the QFASL flag, the rest zero),
 *            32 zero bits
 *   names    the names, ASCII, unterminated
 *   digests  32 bytes each, in entry order: the SHA-256 of the entry's data
 *   data     the files' bytes
 *
 * An entry's name is the guest's whole path without its leading '/'
 * (tree/file/fs.lisp), so the pack is served at the root; no name's first
 * component is upload, download or user (lm_store_name_reserved).
 * Each entry's name starts where the previous entry's ended, from 0, and
 * so does its data, so neither area has a gap or an overlap. The index is
 * everything but the data; its SHA-256 is the pack's identity.
 *
 * The pack is untrusted. Opening checks the whole index and refuses the
 * pack whole on any failure. An entry's data is then verified once, before
 * any read of it answers with bytes: its SHA-256 must equal its digest and
 * its QFASL flag must be set exactly when it is at least 4 bytes long and
 * starts with the check words. An empty entry needs no bytes, so the index
 * check verifies it: its digest is the empty data's and its flag clear.
 *
 * A pack is served from an lm_pack_t the host allocates, which holds one
 * state per entry. Its store's ctx points at the lm_pack_t itself, which
 * therefore must not move or be freed while the store is mounted. Every
 * call here and every read of the store happens on one thread; the host
 * calls lm_pack_wanted, lm_pack_supply and lm_pack_fetch_failed between
 * slices, never inside lm_peer_step (section 7).
 */

#ifndef LM_PACK_H
#define LM_PACK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/store.h"

#define LM_PACK_MAGIC        "LMPK"
#define LM_PACK_VERSION      3u
#define LM_PACK_HEADER_BYTES 20u
#define LM_PACK_ENTRY_BYTES  32u
#define LM_PACK_DIGEST_BYTES 32u
/* The only flag an entry may carry. */
#define LM_PACK_FLAG_QFASL   1u
/* The largest pack accepted, the whole file (section 10). */
#define LM_PACK_SIZE_MAX     (UINT32_C(64) << 20)
/* A lazy fetch's read-ahead keeps its range within this many bytes
 * (section 6.5; provisional, settled by P7's page session). */
#define LM_PACK_READ_AHEAD_BYTES (UINT32_C(256) << 10)

typedef enum lm_pack_error {
	LM_PACK_OK = 0,
	LM_PACK_TOO_LARGE,         /* over LM_PACK_SIZE_MAX */
	LM_PACK_TRUNCATED,         /* shorter than the header */
	LM_PACK_BAD_MAGIC,
	LM_PACK_BAD_VERSION,       /* not version 3 */
	LM_PACK_TOO_MANY_ENTRIES,  /* over LM_STORE_ENTRIES_MAX */
	LM_PACK_BAD_SIZE,          /* the areas do not add up to the size */
	LM_PACK_BAD_NAME_EXTENT,   /* a name not where the last one ended */
	LM_PACK_BAD_DATA_EXTENT,   /* data not where the last entry's ended */
	LM_PACK_ENTRY_TOO_LARGE,   /* over LM_STORE_ENTRY_SIZE_MAX */
	LM_PACK_BAD_MTIME,         /* at or past LM_STORE_MTIME_LIMIT */
	LM_PACK_BAD_RESERVED,      /* the entry's last 32 bits not zero */
	LM_PACK_BAD_NAME,          /* outside the store's name rules */
	LM_PACK_RESERVED_NAME,     /* a first component of upload, download or user */
	LM_PACK_NAMES_UNORDERED,   /* not strictly ascending */
	LM_PACK_BAD_FLAGS,         /* a flag but QFASL, or QFASL under 4 bytes */
	LM_PACK_BAD_EMPTY_DIGEST,  /* an empty entry's digest not the empty data's */
	LM_PACK_BAD_BUFFER,        /* the lazy store's buffer is not the data area's size */
} lm_pack_error_t;

/* No single entry is at fault. */
#define LM_PACK_NO_ENTRY UINT32_MAX

/* An entry's state (sections 6.2 and 6.5). */
typedef enum lm_pack_state {
	/* A whole pack (lm_pack_open): the bytes are in memory. */
	LM_PACK_UNVERIFIED, /* not read yet: the first read verifies it */
	LM_PACK_CORRUPT,    /* failed verification: every read fails */
	/* A lazy store (lm_pack_open_index). */
	LM_PACK_ABSENT,     /* a read answers pending and makes it wanted */
	LM_PACK_WANTED,     /* on the list lm_pack_wanted takes from */
	LM_PACK_FETCHING,   /* handed to the host: supplied or failed next */
	LM_PACK_FAILED,     /* a read answers failure once, and it is absent */
	/* Both: verified, so reads answer the bytes. */
	LM_PACK_PRESENT,
} lm_pack_state_t;

/* One fetch of a lazy store (section 6.5): entries first to last, whose
 * data are length bytes of the file from offset, every one fetching. */
typedef struct lm_pack_fetch {
	uint32_t first, last;
	uint32_t offset, length;
} lm_pack_fetch_t;

/* No fetch, in lm_pack_t.owner and lm_pack_t.fetch_last. */
#define LM_PACK_NO_FETCH UINT16_MAX

typedef struct lm_pack {
	/* Serves the pack; ctx is this lm_pack_t; can_pend marks a lazy store. */
	lm_store_t store;
	const uint8_t *index;  /* the checked index */
	uint32_t index_size;
	uint32_t data_size;
	const uint8_t *data;   /* the data area: the pack's or the lazy buffer */
	uint8_t *buffer;       /* lazy: data, writable; NULL for a whole pack */
	uint8_t state[LM_STORE_ENTRIES_MAX]; /* lm_pack_state_t per entry */
	/* Lazy: the wanted entries, oldest at wanted_head, a ring. */
	uint16_t wanted[LM_STORE_ENTRIES_MAX];
	uint32_t wanted_head, wanted_count;
	/* Lazy: for a fetching entry, the first entry of the fetch it belongs
	 * to; else LM_PACK_NO_FETCH. An entry that left a fetch and joined
	 * another is the other's, so a late failure of the first leaves it. */
	uint16_t owner[LM_STORE_ENTRIES_MAX];
	/* Lazy: for an entry heading a fetch (owner[i] == i), the fetch's
	 * last entry; meaningless otherwise. */
	uint16_t fetch_last[LM_STORE_ENTRIES_MAX];
} lm_pack_t;

/*
 * Checks the pack in bytes[0, size) and fills *pack to serve it, every
 * entry unverified; its store never answers pending. The store reads the
 * bytes on every call and never writes them: they must outlive the store
 * and must not change while it lives, so a host reads the pack into its
 * own memory rather than mapping a file another process could change.
 * On a refusal pack->store has no entries and *bad_entry names the entry
 * at fault, or is LM_PACK_NO_ENTRY when no single entry is.
 */
lm_pack_error_t lm_pack_open(const uint8_t *bytes, size_t size,
    lm_pack_t *pack, uint32_t *bad_entry);

/*
 * Checks a pack's index, index[0, index_size), against the whole file's
 * size, and fills *pack to serve it lazily, every non-empty entry absent;
 * its store can answer pending. buffer, of exactly the data area's size
 * (file_size - index_size), receives the bytes lm_pack_supply copies.
 * The index and the buffer must outlive the store. The host writes the
 * buffer only within a fetching entry's data, to stage the bytes it then
 * hands to lm_pack_supply; a present entry's bytes never change without
 * verification. Refusals as lm_pack_open's, and LM_PACK_BAD_BUFFER.
 */
lm_pack_error_t lm_pack_open_index(const uint8_t *index, size_t index_size,
    size_t file_size, uint8_t *buffer, size_t buffer_size, lm_pack_t *pack,
    uint32_t *bad_entry);

/*
 * Takes the oldest wanted entry of a lazy store and gives its fetch: that
 * entry, followed by each next entry in pack order while it is absent, in
 * the wanted entry's directory and keeps the range within
 * LM_PACK_READ_AHEAD_BYTES. Every entry of the fetch becomes fetching.
 * False, changing nothing, when no entry is wanted.
 */
bool lm_pack_wanted(lm_pack_t *pack, lm_pack_fetch_t *fetch);

/*
 * Copies one fetching entry's bytes into the buffer and verifies the copy:
 * the entry becomes present, or failed on a mismatch. False, changing
 * nothing, for an entry that is not fetching or a length other than the
 * entry's.
 */
bool lm_pack_supply(lm_pack_t *pack, uint32_t index, const uint8_t *bytes,
    size_t length);

/*
 * The host could not fetch *fetch, which lm_pack_wanted returned: its
 * first entry becomes failed, so the read waiting on it fails, and the
 * rest still fetching in this fetch become absent. False, changing
 * nothing, for a fetch whose first entry is not still fetching as the
 * head of exactly that fetch. The host either supplies every entry of a
 * fetch or reports it failed before supplying its first entry: an entry
 * left fetching otherwise is never fetched again.
 */
bool lm_pack_fetch_failed(lm_pack_t *pack, const lm_pack_fetch_t *fetch);

/* A short description of error, for messages. */
const char *lm_pack_strerror(lm_pack_error_t error);

#endif
