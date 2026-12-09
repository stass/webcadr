/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A store: the read-only table of files the Chaosnet peer serves under one
 * mount (docs/chaosnet-peer.md section 6.1). The table is fixed when the
 * store is made and every name in it obeys the name rules below, so a
 * guest path reaches a file only by comparing equal to a table name;
 * nothing is ever concatenated into a host path.
 *
 * The table is fixed when the store is made, except that the upload store
 * (lm/upload.h) appends entries between slices. An entry, once in a table,
 * keeps its index and never changes or leaves, so an open file that holds
 * its index cannot be redirected. No two names are equal under
 * lm_store_name_compare, which compares bytes with ASCII letters folded to
 * lower case; the lookup relies on no order and compares the name with
 * each entry in turn.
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

/*
 * Whether name's first component, up to its first '/' or its end, is
 * upload, download or user, ASCII case ignored: the peer's two mounts and
 * the LOGIN home directory, which no pack may name (section 6.1).
 */
bool lm_store_name_reserved(const char *name, size_t len);

/* Orders two names by their bytes with ASCII letters folded to lower case,
 * a shorter name before any longer one it is a prefix of: negative, zero
 * or positive as a sorts before, with or after b. */
int lm_store_name_compare(const char *a, size_t alen, const char *b,
    size_t blen);

/*
 * The guest path name below a mount as the name rules see it (section
 * 6.1): any '/' at its start, the rest of the separator after the mount,
 * skipped and every other run of '/' counted as one, written to buf. Its
 * length, or 0 when the result breaks the name rules (a '/' at the end, a
 * "." or ".." component, a byte outside 041-176, more than 8 components or
 * more than 255 bytes). Every lookup and every download name goes through
 * here.
 */
size_t lm_store_path(const char *name, size_t len, char buf[LM_STORE_NAME_MAX]);

/*
 * The index of the entry that name, the guest's path below the mount,
 * resolves to, or -1 when there is none (section 6.1): lm_store_path's
 * result compared with each entry in turn under lm_store_name_compare.
 * Every lookup goes through here, so the resolution is the same for every
 * caller.
 */
int32_t lm_store_find(const lm_store_t *store, const char *name, size_t len);

/* Whether the first two 16-bit elements of bytes, length long, are the QFASL check words (section 5.3). */
bool lm_store_qfasl(const uint8_t *bytes, size_t length);

#endif
