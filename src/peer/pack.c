/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The release pack reader and its two stores (docs/chaosnet-peer.md
 * sections 6.2 and 6.5; the layout is in include/lm/pack.h).
 *
 * check_index checks every field of the index before a store is filled
 * in, so the store's functions read only what was checked: each entry's
 * name, digest and data inside their areas and its fields in range. An
 * entry's bytes reach a reader only from the present state, which only
 * verify() grants, so no byte is served before its digest matched.
 */

#include "lm/pack.h"

#include "lm/sha256.h"

/* Byte offsets of the header's fields after the magic. */
enum {
	HEADER_VERSION    = 4,
	HEADER_COUNT      = 8,
	HEADER_NAMES_SIZE = 12,
	HEADER_DATA_SIZE  = 16,
};

/* Byte offsets of an entry's fields. */
enum {
	ENTRY_NAME_OFFSET = 0,
	ENTRY_NAME_LENGTH = 4,
	ENTRY_MTIME       = 8,
	ENTRY_DATA_OFFSET = 16,
	ENTRY_DATA_LENGTH = 20,
	ENTRY_FLAGS       = 24,
	ENTRY_RESERVED    = 28,
};

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

static uint64_t
get64(const uint8_t *p)
{
	return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32;
}

/* One entry's fields, decoded but not yet checked. */
typedef struct raw_entry {
	uint32_t name_offset;
	uint32_t name_length;
	uint64_t mtime;
	uint32_t data_offset;
	uint32_t data_length;
	uint32_t flags;
	uint32_t reserved;
} raw_entry_t;

/* Where an index's areas are; the data area is elsewhere. */
typedef struct areas {
	const uint8_t *entries;
	const uint8_t *names;
	const uint8_t *digests;
} areas_t;

/* The areas of the index at bytes, of count entries and names_size bytes
 * of names. */
static areas_t
areas(const uint8_t *index, uint32_t count, uint32_t names_size)
{
	const uint8_t *entries = index + LM_PACK_HEADER_BYTES;
	const uint8_t *names = entries + (size_t)count * LM_PACK_ENTRY_BYTES;

	return (areas_t){
		.entries = entries,
		.names = names,
		.digests = names + names_size,
	};
}

static raw_entry_t
raw_entry(areas_t a, uint32_t index)
{
	const uint8_t *e = a.entries + (size_t)index * LM_PACK_ENTRY_BYTES;

	return (raw_entry_t){
		.name_offset = get32(e + ENTRY_NAME_OFFSET),
		.name_length = get32(e + ENTRY_NAME_LENGTH),
		.mtime = get64(e + ENTRY_MTIME),
		.data_offset = get32(e + ENTRY_DATA_OFFSET),
		.data_length = get32(e + ENTRY_DATA_LENGTH),
		.flags = get32(e + ENTRY_FLAGS),
		.reserved = get32(e + ENTRY_RESERVED),
	};
}

/* The areas of a pack that passed check_index. */
static areas_t
pack_areas(const lm_pack_t *pack)
{
	return areas(pack->index, pack->store.count,
	    get32(pack->index + HEADER_NAMES_SIZE));
}

static bool
digests_equal(const uint8_t *a, const uint8_t *b)
{
	uint8_t diff = 0;

	for (uint32_t i = 0; i < LM_PACK_DIGEST_BYTES; i++)
		diff |= (uint8_t)(a[i] ^ b[i]);
	return diff == 0;
}

/* Whether data, of length bytes, is what entry r, whose digest is at
 * digest, describes: its SHA-256 and its QFASL flag (section 6.2). */
static bool
data_matches(raw_entry_t r, const uint8_t *digest, const uint8_t *data,
    uint32_t length)
{
	uint8_t got[LM_SHA256_BYTES];
	bool qfasl = lm_store_qfasl(data, length);

	lm_sha256(data, length, got);
	return digests_equal(got, digest) &&
	    qfasl == ((r.flags & LM_PACK_FLAG_QFASL) != 0);
}

/* Whether entry index's bytes in the data area are what its digest and
 * flag describe. */
static bool
verify(const lm_pack_t *pack, uint32_t index)
{
	areas_t a = pack_areas(pack);
	raw_entry_t r = raw_entry(a, index);

	return data_matches(r, a.digests + (size_t)index * LM_PACK_DIGEST_BYTES,
	    pack->data + r.data_offset, r.data_length);
}

/* Makes absent entry index wanted, at the end of the wanted list. */
static void
want(lm_pack_t *pack, uint32_t index)
{
	uint32_t at = (pack->wanted_head + pack->wanted_count) %
	    LM_STORE_ENTRIES_MAX;

	/* Each entry is on the list at most once, and only while wanted:
	 * the list never holds more than the table's entries. */
	pack->wanted[at] = (uint16_t)index;
	pack->wanted_count++;
	pack->state[index] = LM_PACK_WANTED;
}

/* The store's functions. ctx is the lm_pack_t, which has passed
 * check_index. An index past the table gives an empty entry or fails. */
static lm_store_entry_t
pack_entry(const lm_store_t *store, uint32_t index)
{
	const lm_pack_t *pack = store->ctx;

	if (index >= store->count)
		return (lm_store_entry_t){ .name = "" };

	areas_t a = pack_areas(pack);
	raw_entry_t r = raw_entry(a, index);

	return (lm_store_entry_t){
		.name = (const char *)a.names + r.name_offset,
		.name_len = r.name_length,
		.length = r.data_length,
		.mtime = r.mtime,
		.qfasl = (r.flags & LM_PACK_FLAG_QFASL) != 0,
	};
}

/*
 * A read answers by the entry's state (lm_pack_state_t). A whole pack's
 * entries are unverified, present or corrupt: the first read verifies an
 * unverified one. A lazy store's are absent, wanted, fetching, present or
 * failed (section 6.5). Only present answers with bytes.
 */
static lm_store_read_t
pack_read(const lm_store_t *store, uint32_t index, uint32_t offset,
    uint32_t count, uint8_t *dst)
{
	lm_pack_t *pack = store->ctx;

	if (index >= store->count)
		return LM_STORE_FAILED;

	raw_entry_t r = raw_entry(pack_areas(pack), index);

	if (offset > r.data_length || count > r.data_length - offset)
		return LM_STORE_FAILED;
	switch ((lm_pack_state_t)pack->state[index]) {
	case LM_PACK_UNVERIFIED:
		pack->state[index] = (uint8_t)(verify(pack, index) ?
		    LM_PACK_PRESENT : LM_PACK_CORRUPT);
		return pack_read(store, index, offset, count, dst);
	case LM_PACK_PRESENT:
		/* An empty data area may have no buffer at all. */
		if (count > 0)
			__builtin_memcpy(dst, pack->data + r.data_offset + offset,
			    count);
		return LM_STORE_BYTES;
	case LM_PACK_CORRUPT:
		return LM_STORE_FAILED;
	case LM_PACK_ABSENT:
		want(pack, index);
		return LM_STORE_PENDING;
	case LM_PACK_WANTED:
	case LM_PACK_FETCHING:
		return LM_STORE_PENDING;
	case LM_PACK_FAILED:
		pack->state[index] = LM_PACK_ABSENT;
		return LM_STORE_FAILED;
	}
	return LM_STORE_FAILED; /* no other state is ever stored */
}

/* The empty data's SHA-256, which an empty entry's digest must be. */
static void
empty_digest(uint8_t digest[LM_SHA256_BYTES])
{
	lm_sha256("", 0, digest);
}

/*
 * Checks entry index of the index whose areas are a. *name_end and
 * *data_end are where the previous entry's name and data ended, and
 * *previous its name (unused for entry 0); all three advance past this
 * entry when it passes.
 */
static lm_pack_error_t
check_entry(areas_t a, uint32_t index, uint32_t names_size,
    uint32_t data_size, uint32_t *name_end, uint32_t *data_end,
    lm_store_entry_t *previous)
{
	raw_entry_t r = raw_entry(a, index);

	if (r.name_offset != *name_end ||
	    (uint64_t)r.name_offset + r.name_length > names_size)
		return LM_PACK_BAD_NAME_EXTENT;
	if (r.data_length > LM_STORE_ENTRY_SIZE_MAX)
		return LM_PACK_ENTRY_TOO_LARGE;
	if (r.data_offset != *data_end ||
	    (uint64_t)r.data_offset + r.data_length > data_size)
		return LM_PACK_BAD_DATA_EXTENT;
	if (r.mtime >= LM_STORE_MTIME_LIMIT)
		return LM_PACK_BAD_MTIME;
	/* No other flag exists, and the check words need 4 bytes. */
	if ((r.flags & ~LM_PACK_FLAG_QFASL) != 0 ||
	    (r.flags != 0 && r.data_length < 4))
		return LM_PACK_BAD_FLAGS;
	if (r.reserved != 0)
		return LM_PACK_BAD_RESERVED;

	const char *name = (const char *)a.names + r.name_offset;
	if (!lm_store_name_valid(name, r.name_length))
		return LM_PACK_BAD_NAME;
	if (lm_store_name_reserved(name, r.name_length))
		return LM_PACK_RESERVED_NAME;
	if (index > 0 && lm_store_name_compare(previous->name,
	    previous->name_len, name, r.name_length) >= 0)
		return LM_PACK_NAMES_UNORDERED;
	if (r.data_length == 0) {
		uint8_t empty[LM_SHA256_BYTES];

		empty_digest(empty);
		if (!digests_equal(empty,
		    a.digests + (size_t)index * LM_PACK_DIGEST_BYTES))
			return LM_PACK_BAD_EMPTY_DIGEST;
	}

	*name_end += r.name_length;
	*data_end += r.data_length;
	*previous = (lm_store_entry_t){ .name = name,
	    .name_len = r.name_length };
	return LM_PACK_OK;
}

/*
 * Checks the index at the start of bytes, of which available are at hand,
 * for a pack file of file_size bytes, and gives its entry count and its
 * size. A whole pack has the file at hand; a lazy store only the index.
 */
static lm_pack_error_t
check_index(const uint8_t *bytes, size_t available, size_t file_size,
    uint32_t *count, uint32_t *index_size, uint32_t *bad_entry)
{
	if (file_size > LM_PACK_SIZE_MAX)
		return LM_PACK_TOO_LARGE;
	if (available < LM_PACK_HEADER_BYTES)
		return LM_PACK_TRUNCATED;
	if (bytes[0] != 'L' || bytes[1] != 'M' || bytes[2] != 'P' ||
	    bytes[3] != 'K')
		return LM_PACK_BAD_MAGIC;
	if (get32(bytes + HEADER_VERSION) != LM_PACK_VERSION)
		return LM_PACK_BAD_VERSION;

	uint32_t n = get32(bytes + HEADER_COUNT);
	uint32_t names_size = get32(bytes + HEADER_NAMES_SIZE);
	uint32_t data_size = get32(bytes + HEADER_DATA_SIZE);

	if (n > LM_STORE_ENTRIES_MAX)
		return LM_PACK_TOO_MANY_ENTRIES;
	/* At most 20 + 64 * 4096 + 2 * (2^32 - 1): no overflow in 64 bits. */
	uint64_t isize = LM_PACK_HEADER_BYTES +
	    (uint64_t)n * (LM_PACK_ENTRY_BYTES + LM_PACK_DIGEST_BYTES) +
	    names_size;
	if (isize + data_size != file_size || isize > available)
		return LM_PACK_BAD_SIZE;

	areas_t a = areas(bytes, n, names_size);
	uint32_t name_end = 0, data_end = 0;
	lm_store_entry_t previous = { .name = "" };
	for (uint32_t i = 0; i < n; i++) {
		lm_pack_error_t err = check_entry(a, i, names_size, data_size,
		    &name_end, &data_end, &previous);
		if (err != LM_PACK_OK) {
			*bad_entry = i;
			return err;
		}
	}
	if (name_end != names_size)
		return LM_PACK_BAD_NAME_EXTENT;
	if (data_end != data_size)
		return LM_PACK_BAD_DATA_EXTENT;
	*count = n;
	*index_size = (uint32_t)isize;
	return LM_PACK_OK;
}

/* Fills *pack for the checked index of count entries; every non-empty
 * entry starts in first, every empty one present. */
static void
fill(lm_pack_t *pack, const uint8_t *index, uint32_t count,
    uint32_t index_size, uint32_t data_size, lm_pack_state_t first)
{
	pack->store = (lm_store_t){
		.ctx = pack,
		.count = count,
		.can_pend = first == LM_PACK_ABSENT,
		.entry = pack_entry,
		.read = pack_read,
	};
	pack->index = index;
	pack->index_size = index_size;
	pack->data_size = data_size;
	pack->wanted_head = 0;
	pack->wanted_count = 0;
	for (uint32_t i = 0; i < count; i++) {
		raw_entry_t r = raw_entry(pack_areas(pack), i);

		pack->state[i] = (uint8_t)(r.data_length == 0 ?
		    LM_PACK_PRESENT : first);
		pack->owner[i] = LM_PACK_NO_FETCH;
		pack->fetch_last[i] = LM_PACK_NO_FETCH;
	}
}

lm_pack_error_t
lm_pack_open(const uint8_t *bytes, size_t size, lm_pack_t *pack,
    uint32_t *bad_entry)
{
	uint32_t count = 0, index_size = 0;

	pack->store = (lm_store_t){ .ctx = NULL };
	*bad_entry = LM_PACK_NO_ENTRY;
	lm_pack_error_t err = check_index(bytes, size, size, &count,
	    &index_size, bad_entry);
	if (err != LM_PACK_OK)
		return err;
	fill(pack, bytes, count, index_size, (uint32_t)(size - index_size),
	    LM_PACK_UNVERIFIED);
	pack->data = bytes + index_size;
	pack->buffer = NULL;
	return LM_PACK_OK;
}

lm_pack_error_t
lm_pack_open_index(const uint8_t *index, size_t index_size,
    size_t file_size, uint8_t *buffer, size_t buffer_size, lm_pack_t *pack,
    uint32_t *bad_entry)
{
	uint32_t count = 0, checked_size = 0;

	pack->store = (lm_store_t){ .ctx = NULL };
	*bad_entry = LM_PACK_NO_ENTRY;
	lm_pack_error_t err = check_index(index, index_size, file_size, &count,
	    &checked_size, bad_entry);
	if (err != LM_PACK_OK)
		return err;
	/* The index is exactly what the header describes. */
	if (checked_size != index_size)
		return LM_PACK_BAD_SIZE;
	if (buffer_size != file_size - index_size)
		return LM_PACK_BAD_BUFFER;
	fill(pack, index, count, checked_size,
	    (uint32_t)(file_size - index_size), LM_PACK_ABSENT);
	pack->data = buffer;
	pack->buffer = buffer;
	return LM_PACK_OK;
}

/* The length of name's directory: up to and including its last '/'. */
static uint32_t
directory_length(lm_store_entry_t e)
{
	uint32_t n = e.name_len;

	while (n > 0 && e.name[n - 1] != '/')
		n--;
	return n;
}

/* Whether a[0, n) and b[0, n) are equal. A loop, not memcmp: the Wasm core
 * has no C library, and memcmp has no instruction to lower to. */
static bool
same_bytes(const char *a, const char *b, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		if (a[i] != b[i])
			return false;
	}
	return true;
}

/* Whether entry j may join, as read-ahead, a fetch of length bytes so far
 * headed by e: absent, in e's directory, and keeping the range within
 * LM_PACK_READ_AHEAD_BYTES (section 6.5). */
static bool
reads_ahead(const lm_pack_t *pack, lm_store_entry_t e, uint32_t j,
    uint32_t length)
{
	if (j >= pack->store.count || pack->state[j] != LM_PACK_ABSENT ||
	    length > LM_PACK_READ_AHEAD_BYTES)
		return false;

	lm_store_entry_t f = pack_entry(&pack->store, j);
	uint32_t dir = directory_length(e);

	return directory_length(f) == dir &&
	    same_bytes(e.name, f.name, dir) &&
	    f.length <= LM_PACK_READ_AHEAD_BYTES - length;
}

/* Makes entry i fetching as part of the fetch headed by first. */
static void
start_fetching(lm_pack_t *pack, uint32_t i, uint32_t first)
{
	pack->state[i] = LM_PACK_FETCHING;
	pack->owner[i] = (uint16_t)first;
}

/* Entry i, fetching, leaves its fetch in state. */
static void
stop_fetching(lm_pack_t *pack, uint32_t i, lm_pack_state_t state)
{
	pack->state[i] = (uint8_t)state;
	pack->owner[i] = LM_PACK_NO_FETCH;
}

bool
lm_pack_wanted(lm_pack_t *pack, lm_pack_fetch_t *fetch)
{
	if (!pack->store.can_pend || pack->wanted_count == 0)
		return false;

	uint32_t first = pack->wanted[pack->wanted_head];
	lm_store_entry_t e = pack_entry(&pack->store, first);
	raw_entry_t r = raw_entry(pack_areas(pack), first);
	uint32_t last = first, length = e.length;

	pack->wanted_head = (pack->wanted_head + 1) % LM_STORE_ENTRIES_MAX;
	pack->wanted_count--;
	start_fetching(pack, first, first);
	/* The wanted entry alone may exceed the window; read-ahead may not. */
	while (reads_ahead(pack, e, last + 1, length)) {
		last++;
		length += pack_entry(&pack->store, last).length;
		start_fetching(pack, last, first);
	}
	pack->fetch_last[first] = (uint16_t)last;
	*fetch = (lm_pack_fetch_t){
		.first = first,
		.last = last,
		.offset = pack->index_size + r.data_offset,
		.length = length,
	};
	return true;
}

bool
lm_pack_supply(lm_pack_t *pack, uint32_t index, const uint8_t *bytes,
    size_t length)
{
	if (!pack->store.can_pend || index >= pack->store.count ||
	    pack->state[index] != LM_PACK_FETCHING)
		return false;

	raw_entry_t r = raw_entry(pack_areas(pack), index);

	if (length != r.data_length)
		return false;
	/* Verify the copy: it is what reads serve. memmove, since a host may
	 * stage the response in the buffer itself. */
	__builtin_memmove(pack->buffer + r.data_offset, bytes, length);
	stop_fetching(pack, index,
	    verify(pack, index) ? LM_PACK_PRESENT : LM_PACK_FAILED);
	return true;
}

bool
lm_pack_fetch_failed(lm_pack_t *pack, const lm_pack_fetch_t *fetch)
{
	uint32_t first = fetch->first;

	/* The head still fetching as its own fetch's head identifies the
	 * fetch; its recorded last entry must match. */
	if (!pack->store.can_pend || first >= pack->store.count ||
	    pack->state[first] != LM_PACK_FETCHING ||
	    pack->owner[first] != first ||
	    pack->fetch_last[first] != fetch->last)
		return false;
	stop_fetching(pack, first, LM_PACK_FAILED);
	/* Only entries still in this fetch: one supplied, failed and wanted
	 * again may be fetching in another. */
	for (uint32_t i = first + 1; i <= fetch->last; i++)
		if (pack->state[i] == LM_PACK_FETCHING && pack->owner[i] == first)
			stop_fetching(pack, i, LM_PACK_ABSENT);
	return true;
}

const char *
lm_pack_strerror(lm_pack_error_t error)
{
	switch (error) {
	case LM_PACK_OK:               return "no error";
	case LM_PACK_TOO_LARGE:        return "pack is over 64 MiB";
	case LM_PACK_TRUNCATED:        return "pack is shorter than its header";
	case LM_PACK_BAD_MAGIC:        return "not a pack (bad magic)";
	case LM_PACK_BAD_VERSION:      return "unsupported pack version (not 3)";
	case LM_PACK_TOO_MANY_ENTRIES: return "pack has over 4096 entries";
	case LM_PACK_BAD_SIZE:         return "pack areas do not add up to its size";
	case LM_PACK_BAD_NAME_EXTENT:  return "a name is not where the previous one ended";
	case LM_PACK_BAD_DATA_EXTENT:  return "an entry's data is not where the previous one ended";
	case LM_PACK_ENTRY_TOO_LARGE:  return "an entry is over 16 MiB";
	case LM_PACK_BAD_MTIME:        return "a modification time is not before 2100";
	case LM_PACK_BAD_RESERVED:     return "an entry's reserved field is not zero";
	case LM_PACK_BAD_NAME:         return "a name breaks the store's name rules";
	case LM_PACK_RESERVED_NAME:    return "a name's first component is upload, download or user";
	case LM_PACK_NAMES_UNORDERED:  return "names are not strictly ascending";
	case LM_PACK_BAD_FLAGS:        return "an entry's flags are not a QFASL flag it can carry";
	case LM_PACK_BAD_EMPTY_DIGEST: return "an empty entry's digest is not the empty data's";
	case LM_PACK_BAD_BUFFER:       return "the buffer is not the data area's size";
	}
	return "?unknown pack error";
}
