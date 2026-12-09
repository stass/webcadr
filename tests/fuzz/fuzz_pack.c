/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * libFuzzer target for the release pack reader and its stores
 * (src/peer/pack.c).
 *
 * Input: a pack. It is given to lm_pack_open whole and, with the index
 * length its header gives, to lm_pack_open_index; a refused pack must
 * leave an empty store, and both forms must agree. An accepted whole pack
 * is used the way the peer uses a store: every entry is found by its own
 * name and read through verification, whole and in two pieces. The lazy
 * store is then driven through its host calls: every entry is read,
 * every wanted fetch taken, and each fetched entry supplied with the
 * pack's own bytes, with one byte changed, or reported failed, as the
 * input's bytes choose. Beyond the sanitizers, the target traps when the
 * reader breaks its contract: an entry outside the name rules or the
 * limits, names out of order, a lookup that misses an entry's own name, a
 * read that answers bytes for an entry that failed verification or not
 * for one that passed, a lazy entry that ends in another state than the
 * whole pack's, or a fetch outside the data area.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/pack.h"

static uint8_t data[LM_STORE_ENTRY_SIZE_MAX];
static uint8_t buffer[LM_PACK_SIZE_MAX];
static uint8_t changed[LM_STORE_ENTRY_SIZE_MAX];
static lm_pack_t whole, lazy;
/* Whether the lazy entry's last supply had one byte changed. */
static bool was_changed[LM_STORE_ENTRIES_MAX];

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Checks entry i of the whole pack; true when it verified. */
static bool
check_entry(lm_pack_t *pack, uint32_t i)
{
	const lm_store_t *store = &pack->store;
	lm_store_entry_t e = store->entry(store, i);

	if (!lm_store_name_valid(e.name, e.name_len) || lm_store_name_reserved(e.name, e.name_len) ||
	    e.length > LM_STORE_ENTRY_SIZE_MAX ||
	    e.mtime >= LM_STORE_MTIME_LIMIT || (e.qfasl && e.length < 4))
		__builtin_trap();
	if (i > 0) {
		lm_store_entry_t p = store->entry(store, i - 1);
		if (lm_store_name_compare(p.name, p.name_len, e.name, e.name_len) >= 0)
			__builtin_trap();
	}
	if (lm_store_find(store, e.name, e.name_len) != (int32_t)i)
		__builtin_trap();

	/* A name one byte short is another entry's or none. */
	int32_t shorter = lm_store_find(store, e.name, e.name_len - 1);
	if (shorter == (int32_t)i || shorter < -1 || shorter >= (int32_t)store->count)
		__builtin_trap();

	uint32_t half = e.length / 2;
	lm_store_read_t first = store->read(store, i, 0, e.length, data);
	if (first == LM_STORE_PENDING || (first == LM_STORE_BYTES) != (pack->state[i] == LM_PACK_PRESENT))
		__builtin_trap();
	if (store->read(store, i, 0, half, data) != first ||
	    store->read(store, i, half, e.length - half, data + half) != first ||
	    store->read(store, i, half, e.length - half + 1, data) != LM_STORE_FAILED ||
	    store->read(store, i, e.length + 1, 0, data) != LM_STORE_FAILED)
		__builtin_trap();
	if (e.length == 0 && first != LM_STORE_BYTES)
		__builtin_trap();
	return first == LM_STORE_BYTES;
}

/* Drives the lazy store: every entry read, every fetch answered as the
 * input's bytes at choice choose, until nothing is wanted. */
static void
drive_lazy(const uint8_t *bytes, size_t size, uint64_t index_size)
{
	const lm_store_t *store = &lazy.store;
	size_t choice = 0;
	lm_pack_fetch_t f;

	memset(was_changed, 0, sizeof(was_changed));
	for (uint32_t i = 0; i < store->count; i++) {
		lm_store_entry_t e = store->entry(store, i);
		lm_store_read_t r = store->read(store, i, 0, e.length, data);

		if ((e.length == 0) != (r == LM_STORE_BYTES) || r == LM_STORE_FAILED)
			__builtin_trap();
	}
	while (lm_pack_wanted(&lazy, &f)) {
		uint8_t pick = bytes[choice++ % size];

		if (f.first > f.last || f.last >= store->count || f.offset < index_size ||
		    (uint64_t)f.offset + f.length > size || lazy.state[f.first] != LM_PACK_FETCHING)
			__builtin_trap();
		/* Failures only in the first pass over the input's bytes, so the
		 * loop ends: every entry is supplied at the latest in the second. */
		if (pick % 4 == 0 && choice <= size) {
			if (!lm_pack_fetch_failed(&lazy, &f) || lm_pack_fetch_failed(&lazy, &f) ||
			    lazy.state[f.first] != LM_PACK_FAILED)
				__builtin_trap();
			/* The failure is answered once, then the entry is fetched again. */
			if (store->read(store, f.first, 0, 0, data) != LM_STORE_FAILED ||
			    store->read(store, f.first, 0, 0, data) != LM_STORE_PENDING)
				__builtin_trap();
			continue;
		}
		for (uint32_t j = f.first, at = f.offset; j <= f.last; j++) {
			uint32_t n = store->entry(store, j).length;
			const uint8_t *src = bytes + at;

			was_changed[j] = pick % 4 == 1 && n > 0;
			if (was_changed[j]) {
				memcpy(changed, src, n);
				changed[pick % n] ^= 1;
				src = changed;
			}
			if (!lm_pack_supply(&lazy, j, src, n) || lm_pack_supply(&lazy, j, src, n))
				__builtin_trap();
			at += n;
		}
	}
	/* Every entry now matches the whole pack, or failed and reads again. */
	for (uint32_t i = 0; i < store->count; i++) {
		lm_pack_state_t s = (lm_pack_state_t)lazy.state[i];
		uint32_t n = store->entry(store, i).length;
		lm_store_read_t r = store->read(store, i, 0, n, data);

		if (s == LM_PACK_PRESENT && !was_changed[i]) {
			if (r != LM_STORE_BYTES || whole.state[i] != LM_PACK_PRESENT ||
			    whole.store.read(&whole.store, i, 0, n, changed) != LM_STORE_BYTES ||
			    memcmp(data, changed, n) != 0)
				__builtin_trap();
		} else if (s == LM_PACK_PRESENT) {
			/* The changed bytes verified, so the pack's own cannot:
			 * the change undid a corruption of the input. */
			if (r != LM_STORE_BYTES || whole.state[i] == LM_PACK_PRESENT)
				__builtin_trap();
		} else if (s != LM_PACK_FAILED && s != LM_PACK_ABSENT) {
			__builtin_trap();
		}
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size);

int
LLVMFuzzerTestOneInput(const uint8_t *bytes, size_t size)
{
	uint32_t bad, lazy_bad;
	lm_pack_error_t err = lm_pack_open(bytes, size, &whole, &bad);

	/* The index length the header gives, when it fits the input. */
	uint64_t index_size = size < LM_PACK_HEADER_BYTES ? 0 :
	    LM_PACK_HEADER_BYTES + (uint64_t)get32(bytes + 8) * 64 + get32(bytes + 12);
	if (index_size > size)
		index_size = size;
	lm_pack_error_t lazy_err = lm_pack_open_index(bytes, (size_t)index_size, size, buffer,
	    size - (size_t)index_size, &lazy, &lazy_bad);

	if (err != LM_PACK_OK) {
		if (whole.store.count != 0 || lazy.store.count != 0 || lazy_err == LM_PACK_OK)
			__builtin_trap();
		return 0;
	}
	if (lazy_err != LM_PACK_OK || bad != LM_PACK_NO_ENTRY || whole.store.count > LM_STORE_ENTRIES_MAX ||
	    lazy.store.count != whole.store.count || whole.store.can_pend || !lazy.store.can_pend)
		__builtin_trap();
	for (uint32_t i = 0; i < whole.store.count; i++)
		check_entry(&whole, i);
	if (whole.store.read(&whole.store, whole.store.count, 0, 1, data) != LM_STORE_FAILED ||
	    whole.store.entry(&whole.store, whole.store.count).name_len != 0)
		__builtin_trap();

	/* The input's last bytes, often name or data bytes, as a name. */
	size_t probe = size < 64 ? size : 64;
	int32_t found = lm_store_find(&whole.store, (const char *)bytes + size - probe, probe);
	if (found < -1 || found >= (int32_t)whole.store.count)
		__builtin_trap();

	drive_lazy(bytes, size, index_size);
	return 0;
}
