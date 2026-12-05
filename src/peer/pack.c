/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The release pack reader (docs/chaosnet-peer.md section 6.2; the layout
 * is in include/lm/pack.h). lm_pack_open checks every field before the
 * store is filled in, so the store's functions read only what was checked:
 * each entry's name and data inside their areas and its fields in range.
 */

#include "lm/pack.h"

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
	ENTRY_RESERVED    = 24,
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
	uint64_t reserved;
} raw_entry_t;

static raw_entry_t
raw_entry(const uint8_t *entries, uint32_t index)
{
	const uint8_t *e = entries + (size_t)index * LM_PACK_ENTRY_BYTES;

	return (raw_entry_t){
		.name_offset = get32(e + ENTRY_NAME_OFFSET),
		.name_length = get32(e + ENTRY_NAME_LENGTH),
		.mtime = get64(e + ENTRY_MTIME),
		.data_offset = get32(e + ENTRY_DATA_OFFSET),
		.data_length = get32(e + ENTRY_DATA_LENGTH),
		.reserved = get64(e + ENTRY_RESERVED),
	};
}

/* A checked pack's areas. */
typedef struct areas {
	const uint8_t *entries;
	const uint8_t *names;
	const uint8_t *data;
} areas_t;

/* The areas of the pack at bytes, from its header, given its entry count. */
static areas_t
areas(const uint8_t *bytes, uint32_t count)
{
	const uint8_t *entries = bytes + LM_PACK_HEADER_BYTES;
	const uint8_t *names = entries + (size_t)count * LM_PACK_ENTRY_BYTES;

	return (areas_t){
		.entries = entries,
		.names = names,
		.data = names + get32(bytes + HEADER_NAMES_SIZE),
	};
}

/* The store's functions. ctx is the pack's first byte, and the pack has
 * passed lm_pack_open's checks. An index past the table gives an empty
 * entry or a failed read. */
static lm_store_entry_t
pack_entry(const lm_store_t *store, uint32_t index)
{
	if (index >= store->count)
		return (lm_store_entry_t){ .name = "" };

	areas_t a = areas(store->ctx, store->count);
	raw_entry_t r = raw_entry(a.entries, index);

	return (lm_store_entry_t){
		.name = (const char *)a.names + r.name_offset,
		.name_len = r.name_length,
		.length = r.data_length,
		.mtime = r.mtime,
	};
}

static int32_t
pack_read(const lm_store_t *store, uint32_t index, uint32_t offset,
    uint32_t count, uint8_t *dst)
{
	if (index >= store->count)
		return -1;

	areas_t a = areas(store->ctx, store->count);
	raw_entry_t r = raw_entry(a.entries, index);

	if (offset >= r.data_length)
		return 0;
	uint32_t n = r.data_length - offset < count ? r.data_length - offset :
	    count;
	__builtin_memcpy(dst, a.data + r.data_offset + offset, n);
	return (int32_t)n;
}

/*
 * Checks entry index of the pack whose areas are a. *name_end and
 * *data_end are where the previous entry's name and data ended, and
 * *previous its name (unused for entry 0); all three advance past this
 * entry when it passes.
 */
static lm_pack_error_t
check_entry(areas_t a, uint32_t index, uint32_t names_size,
    uint32_t data_size, uint32_t *name_end, uint32_t *data_end,
    lm_store_entry_t *previous)
{
	raw_entry_t r = raw_entry(a.entries, index);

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
	if (r.reserved != 0)
		return LM_PACK_BAD_RESERVED;

	const char *name = (const char *)a.names + r.name_offset;
	if (!lm_store_name_valid(name, r.name_length))
		return LM_PACK_BAD_NAME;
	if (index > 0 && lm_store_name_compare(previous->name,
	    previous->name_len, name, r.name_length) >= 0)
		return LM_PACK_NAMES_UNORDERED;

	*name_end += r.name_length;
	*data_end += r.data_length;
	*previous = (lm_store_entry_t){ .name = name,
	    .name_len = r.name_length };
	return LM_PACK_OK;
}

/* Checks the whole pack and gives its entry count. */
static lm_pack_error_t
check_pack(const uint8_t *bytes, size_t size, uint32_t *count,
    uint32_t *bad_entry)
{
	if (size > LM_PACK_SIZE_MAX)
		return LM_PACK_TOO_LARGE;
	if (size < LM_PACK_HEADER_BYTES)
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
	/* At most 20 + 32 * 4096 + 2 * (2^32 - 1): no overflow in 64 bits. */
	if (LM_PACK_HEADER_BYTES + (uint64_t)n * LM_PACK_ENTRY_BYTES +
	    names_size + data_size != size)
		return LM_PACK_BAD_SIZE;

	areas_t a = areas(bytes, n);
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
	return LM_PACK_OK;
}

lm_pack_error_t
lm_pack_open(const uint8_t *bytes, size_t size, lm_store_t *store,
    uint32_t *bad_entry)
{
	uint32_t count = 0;

	*store = (lm_store_t){ .ctx = NULL };
	*bad_entry = LM_PACK_NO_ENTRY;
	lm_pack_error_t err = check_pack(bytes, size, &count, bad_entry);
	if (err != LM_PACK_OK)
		return err;
	*store = (lm_store_t){
		.ctx = bytes,
		.count = count,
		.entry = pack_entry,
		.read = pack_read,
	};
	return LM_PACK_OK;
}

const char *
lm_pack_strerror(lm_pack_error_t error)
{
	switch (error) {
	case LM_PACK_OK:               return "no error";
	case LM_PACK_TOO_LARGE:        return "pack is over 64 MiB";
	case LM_PACK_TRUNCATED:        return "pack is shorter than its header";
	case LM_PACK_BAD_MAGIC:        return "not a pack (bad magic)";
	case LM_PACK_BAD_VERSION:      return "unsupported pack version";
	case LM_PACK_TOO_MANY_ENTRIES: return "pack has over 4096 entries";
	case LM_PACK_BAD_SIZE:         return "pack areas do not add up to its size";
	case LM_PACK_BAD_NAME_EXTENT:  return "a name is not where the previous one ended";
	case LM_PACK_BAD_DATA_EXTENT:  return "an entry's data is not where the previous one ended";
	case LM_PACK_ENTRY_TOO_LARGE:  return "an entry is over 16 MiB";
	case LM_PACK_BAD_MTIME:        return "a modification time is not before 2100";
	case LM_PACK_BAD_RESERVED:     return "an entry's reserved field is not zero";
	case LM_PACK_BAD_NAME:         return "a name breaks the store's name rules";
	case LM_PACK_NAMES_UNORDERED:  return "names are not strictly ascending";
	}
	return "?unknown pack error";
}
