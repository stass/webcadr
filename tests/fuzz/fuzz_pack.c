/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the release pack reader (src/peer/pack.c).
 *
 * Input: a pack, given to lm_pack_open as it is. A refused pack must leave
 * an empty store. An accepted one is used the way the peer uses a store:
 * every entry is read whole and in two pieces, found by its own name, and
 * looked up by a name taken from the input's last bytes and by its
 * own name less its last byte. Beyond the
 * sanitizers, the target traps when the reader breaks its contract: an
 * entry that breaks the name rules or the limits, names out of order, a
 * read of the wrong length, or a lookup that misses an entry's own name.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/pack.h"

static uint8_t data[LM_STORE_ENTRY_SIZE_MAX];

static void
check_entry(const lm_store_t *store, uint32_t i)
{
	lm_store_entry_t e = store->entry(store, i);

	if (!lm_store_name_valid(e.name, e.name_len) ||
	    e.length > LM_STORE_ENTRY_SIZE_MAX ||
	    e.mtime >= LM_STORE_MTIME_LIMIT)
		__builtin_trap();
	if (i > 0) {
		lm_store_entry_t p = store->entry(store, i - 1);
		if (lm_store_name_compare(p.name, p.name_len, e.name,
		    e.name_len) >= 0)
			__builtin_trap();
	}
	if (lm_store_find(store, e.name, e.name_len) != (int32_t)i)
		__builtin_trap();

	/* A name one byte short is another entry's or none. */
	int32_t shorter = lm_store_find(store, e.name, e.name_len - 1);
	if (shorter == (int32_t)i || shorter < -1 ||
	    shorter >= (int32_t)store->count)
		__builtin_trap();

	int32_t whole = (int32_t)e.length, half = whole / 2;
	if (store->read(store, i, 0, UINT32_MAX, data) != whole ||
	    store->read(store, i, 0, (uint32_t)half, data) != half ||
	    store->read(store, i, (uint32_t)half, UINT32_MAX, data) !=
	    whole - half ||
	    store->read(store, i, e.length, 1, data) != 0)
		__builtin_trap();
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
	lm_store_t store;
	uint32_t bad;

	if (lm_pack_open(bytes, size, &store, &bad) != LM_PACK_OK) {
		if (store.count != 0)
			__builtin_trap();
		return 0;
	}
	if (bad != LM_PACK_NO_ENTRY || store.count > LM_STORE_ENTRIES_MAX)
		__builtin_trap();
	for (uint32_t i = 0; i < store.count; i++)
		check_entry(&store, i);

	if (store.read(&store, store.count, 0, 1, data) != -1 ||
	    store.entry(&store, store.count).name_len != 0)
		__builtin_trap();

	/* The input's last bytes, often name or data bytes, as a name. */
	size_t probe = size < 64 ? size : 64;
	int32_t found = lm_store_find(&store,
	    (const char *)bytes + size - probe, probe);
	if (found < -1 || found >= (int32_t)store.count)
		__builtin_trap();
	return 0;
}
