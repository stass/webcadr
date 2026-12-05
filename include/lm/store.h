/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A store: the read-only table of files the Chaosnet peer serves under one
 * mount (docs/chaosnet-peer.md section 6.1). The table is fixed when the
 * store is made and every name in it obeys the name rules below, so a
 * guest path reaches a file only by comparing equal to a table name;
 * nothing is ever concatenated into a host path.
 *
 * Entries are in strictly ascending order of lm_store_name_compare, which
 * compares bytes with ASCII letters folded to lower case. Strict order
 * means no two names are equal under the peer's comparison, and lets
 * lm_store_find search by bisection.
 */

#ifndef LM_STORE_H
#define LM_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Name rules (section 10): at most 255 bytes and 8 components, each byte
 * 041-176, components separated by single '/', none empty, "." or "..". */
#define LM_STORE_NAME_MAX       255u
#define LM_STORE_COMPONENTS_MAX 8u
/* Table limits (section 10). */
#define LM_STORE_ENTRIES_MAX    4096u
#define LM_STORE_ENTRY_SIZE_MAX (UINT32_C(16) << 20)
/* Modification times are below 2100-01-01 GMT, in seconds since 1970. */
#define LM_STORE_MTIME_LIMIT    UINT64_C(4102444800)

/* One entry. name is name_len bytes, not NUL-terminated, and lives as long
 * as the store. */
typedef struct lm_store_entry {
	const char *name;
	uint32_t name_len;
	uint32_t length;  /* bytes, at most LM_STORE_ENTRY_SIZE_MAX */
	uint64_t mtime;   /* seconds since 1970-01-01 GMT */
	/* Whether the first two 16-bit elements are the QFASL check words
	 * (section 5.3). The table says so; OPEN never reads the file. */
	bool qfasl;
} lm_store_entry_t;

/* What a store read answers (section 5.4). */
typedef enum lm_store_read {
	LM_STORE_BYTES,   /* exactly the bytes asked for are in dst */
	LM_STORE_FAILED,  /* no bytes, now or for this request: lose the file */
	LM_STORE_PENDING  /* not here yet; the host has been asked: ask again */
} lm_store_read_t;

typedef struct lm_store lm_store_t;

struct lm_store {
	void *ctx;        /* the implementation's own state */
	uint32_t count;   /* entries, at most LM_STORE_ENTRIES_MAX */
	/* Whether read can answer LM_STORE_PENDING at all; a deterministic
	 * peer refuses such a store (section 7). */
	bool can_pend;
	/* The entry at index; an index at or past count gives an entry with
	 * an empty name. */
	lm_store_entry_t (*entry)(const lm_store_t *store, uint32_t index);
	/* Reads count bytes of the entry from offset into dst. LM_STORE_BYTES
	 * only when all count bytes were copied; a range past the entry's end
	 * or an index at or past count answers LM_STORE_FAILED, so a read never
	 * comes back short. A read may change the store's own state (a lazy
	 * entry becomes wanted, a verified entry present), never the table. */
	lm_store_read_t (*read)(const lm_store_t *store, uint32_t index,
	    uint32_t offset, uint32_t count, uint8_t *dst);
};

/* Whether name, of len bytes, obeys the name rules. */
bool lm_store_name_valid(const char *name, size_t len);

/* Orders two names by their bytes with ASCII letters folded to lower case,
 * a shorter name before any longer one it is a prefix of: negative, zero
 * or positive as a sorts before, with or after b. */
int lm_store_name_compare(const char *a, size_t alen, const char *b,
    size_t blen);

/* The index of the entry that name, the guest's path below the mount,
 * resolves to, or -1 when there is none (section 6.1). Every lookup goes
 * through here, so the resolution is the same for every caller: any '/'
 * at the start of name, the rest of the separator after the mount, is
 * skipped; every other run of '/' counts as one; the result must obey the
 * name rules (so a '/' at the end, a "." or ".." component, a byte outside
 * 041-176, more than 8 components or more than 255 bytes is never found)
 * and then equal a table name under lm_store_name_compare. */
int32_t lm_store_find(const lm_store_t *store, const char *name, size_t len);

#endif
