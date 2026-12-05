/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The release pack reader and the store's name rules
 * (docs/chaosnet-peer.md sections 6.1, 6.2 and 10). Packs are built here
 * by hand, then broken one field at a time. When LM_PACK names a pack
 * built by tools/build-pack, pack_release_opens checks it too.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/pack.h"
#include "lm_test.h"

#define BUF_MAX 4096

typedef struct test_file {
	const char *name;
	uint64_t mtime;
	const char *data;
} test_file_t;

typedef struct test_pack {
	uint8_t bytes[BUF_MAX];
	size_t size;
} test_pack_t;

static void
put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

static void
put64(uint8_t *p, uint64_t v)
{
	put32(p, (uint32_t)v);
	put32(p + 4, (uint32_t)(v >> 32));
}

/* The pack of n files, laid out as tools/build-pack lays it out. */
static void
build(test_pack_t *t, const test_file_t *files, uint32_t n)
{
	uint32_t names = 0, data = 0;

	for (uint32_t i = 0; i < n; i++) {
		names += (uint32_t)strlen(files[i].name);
		data += (uint32_t)strlen(files[i].data);
	}
	memset(t, 0, sizeof(*t));
	memcpy(t->bytes, "LMPK", 4);
	put32(t->bytes + 4, 1);
	put32(t->bytes + 8, n);
	put32(t->bytes + 12, names);
	put32(t->bytes + 16, data);

	uint8_t *name_area = t->bytes + 20 + 32 * n;
	uint8_t *data_area = name_area + names;
	uint32_t name_at = 0, data_at = 0;

	for (uint32_t i = 0; i < n; i++) {
		uint8_t *e = t->bytes + 20 + 32 * i;
		uint32_t nl = (uint32_t)strlen(files[i].name);
		uint32_t dl = (uint32_t)strlen(files[i].data);

		put32(e, name_at);
		put32(e + 4, nl);
		put64(e + 8, files[i].mtime);
		put32(e + 16, data_at);
		put32(e + 20, dl);
		memcpy(name_area + name_at, files[i].name, nl);
		memcpy(data_area + data_at, files[i].data, dl);
		name_at += nl;
		data_at += dl;
	}
	t->size = 20 + 32 * (size_t)n + names + data;
}

static const test_file_t three[] = {
	{ "file/access.lisp", 100, "abc" },
	{ "file/FS.lisp", 200, "" },
	{ "sys.translations", 4102444799u, "hello" },
};

static uint8_t *
entry_field(test_pack_t *t, uint32_t index, size_t offset)
{
	return t->bytes + 20 + 32 * index + offset;
}

/* Opens t into *store. */
static lm_pack_error_t
open_pack(test_pack_t *t, lm_store_t *store, uint32_t *bad)
{
	return lm_pack_open(t->bytes, t->size, store, bad);
}

/* Builds the three-file pack, applies one corruption and checks the
 * pack is refused with want, blaming entry want_bad. */
static void
check_refused(void (*corrupt)(test_pack_t *), lm_pack_error_t want,
    uint32_t want_bad)
{
	test_pack_t t;
	lm_store_t store;
	uint32_t bad;

	build(&t, three, 3);
	corrupt(&t);
	lm_pack_error_t got = open_pack(&t, &store, &bad);
	LM_CHECK(got == want);
	LM_CHECK(bad == want_bad);
	LM_CHECK(store.count == 0);
	if (got != want)
		fprintf(stderr, "    got %s, want %s\n", lm_pack_strerror(got),
		    lm_pack_strerror(want));
}

LM_TEST(pack_opens_and_serves_entries)
{
	test_pack_t t;
	lm_store_t store;
	uint32_t bad;

	build(&t, three, 3);
	LM_CHECK(open_pack(&t, &store, &bad) == LM_PACK_OK);
	LM_CHECK(bad == LM_PACK_NO_ENTRY);
	LM_CHECK(store.count == 3);

	lm_store_entry_t e = store.entry(&store, 1);
	LM_CHECK(e.name_len == 12 && memcmp(e.name, "file/FS.lisp", 12) == 0);
	LM_CHECK(e.length == 0 && e.mtime == 200);
	e = store.entry(&store, 2);
	LM_CHECK(e.length == 5 && e.mtime == 4102444799u);

	uint8_t buf[8] = { 0 };
	LM_CHECK(store.read(&store, 2, 1, 3, buf) == 3);
	LM_CHECK(memcmp(buf, "ell", 3) == 0);
	LM_CHECK(store.read(&store, 2, 3, 8, buf) == 2);
	LM_CHECK(memcmp(buf, "lo", 2) == 0);
	LM_CHECK(store.read(&store, 2, 5, 8, buf) == 0);
	LM_CHECK(store.read(&store, 2, UINT32_MAX, 8, buf) == 0);
	LM_CHECK(store.read(&store, 0, 0, UINT32_MAX, buf) == 3);
	LM_CHECK(memcmp(buf, "abc", 3) == 0);
	LM_CHECK(store.read(&store, 1, 0, 8, buf) == 0);

	/* An index past the table. */
	LM_CHECK(store.read(&store, 3, 0, 8, buf) == -1);
	LM_CHECK(store.read(&store, UINT32_MAX, 0, 8, buf) == -1);
	e = store.entry(&store, 3);
	LM_CHECK(e.name_len == 0 && e.length == 0 && e.name != NULL);
}

LM_TEST(pack_opens_empty)
{
	test_pack_t t;
	lm_store_t store;
	uint32_t bad;

	build(&t, NULL, 0);
	LM_CHECK(t.size == 20);
	LM_CHECK(open_pack(&t, &store, &bad) == LM_PACK_OK);
	LM_CHECK(store.count == 0);
	LM_CHECK(lm_store_find(&store, "a", 1) == -1);
}

LM_TEST(pack_find_matches_names_ignoring_case_only)
{
	test_pack_t t;
	lm_store_t store;
	uint32_t bad;

	build(&t, three, 3);
	LM_CHECK(open_pack(&t, &store, &bad) == LM_PACK_OK);
	LM_CHECK(lm_store_find(&store, "file/access.lisp", 16) == 0);
	LM_CHECK(lm_store_find(&store, "FILE/ACCESS.LISP", 16) == 0);
	LM_CHECK(lm_store_find(&store, "file/fs.lisp", 12) == 1);
	LM_CHECK(lm_store_find(&store, "Sys.Translations", 16) == 2);
	LM_CHECK(lm_store_find(&store, "file/access.lis", 15) == -1);
	LM_CHECK(lm_store_find(&store, "file/access.lispx", 17) == -1);
	LM_CHECK(lm_store_find(&store, "file", 4) == -1);
	LM_CHECK(lm_store_find(&store, "./file/fs.lisp", 14) == -1);
	LM_CHECK(lm_store_find(&store, "x/../file/fs.lisp", 17) == -1);
	LM_CHECK(lm_store_find(&store, "file/fs.lisp\0", 13) == -1);
	LM_CHECK(lm_store_find(&store, "", 0) == -1);
}

LM_TEST(store_find_collapses_runs_of_slashes_and_skips_leading_ones)
{
	test_pack_t t;
	lm_store_t store;
	uint32_t bad;
	char runs[400] = "file";

	build(&t, three, 3);
	LM_CHECK(open_pack(&t, &store, &bad) == LM_PACK_OK);
	LM_CHECK(lm_store_find(&store, "file//fs.lisp", 13) == 1);
	LM_CHECK(lm_store_find(&store, "/file/fs.lisp", 13) == 1);
	LM_CHECK(lm_store_find(&store, "//FILE///fs.lisp", 16) == 1);
	LM_CHECK(lm_store_find(&store, "file/fs.lisp/", 13) == -1);
	LM_CHECK(lm_store_find(&store, "file/fs.lisp//", 14) == -1);
	LM_CHECK(lm_store_find(&store, "file/./fs.lisp", 14) == -1);
	LM_CHECK(lm_store_find(&store, "/", 1) == -1);
	LM_CHECK(lm_store_find(&store, "///", 3) == -1);
	/* The length limit applies to the collapsed name. */
	memset(runs + 4, '/', 300);
	memcpy(runs + 304, "fs.lisp", 7);
	LM_CHECK(lm_store_find(&store, runs, 311) == 1);
}

LM_TEST(store_name_rules)
{
	char longest[LM_STORE_NAME_MAX + 1];

	memset(longest, 'a', sizeof(longest));
	LM_CHECK(lm_store_name_valid("a", 1));
	LM_CHECK(lm_store_name_valid("!~", 2));
	LM_CHECK(lm_store_name_valid("a/b/c/d/e/f/g/h", 15));
	LM_CHECK(lm_store_name_valid("..a/.b/c..", 10));
	LM_CHECK(lm_store_name_valid(longest, LM_STORE_NAME_MAX));
	LM_CHECK(!lm_store_name_valid(longest, LM_STORE_NAME_MAX + 1));
	LM_CHECK(!lm_store_name_valid("a/b/c/d/e/f/g/h/i", 17));
	LM_CHECK(!lm_store_name_valid("", 0));
	LM_CHECK(!lm_store_name_valid("a b", 3));
	LM_CHECK(!lm_store_name_valid("a\177", 2));
	LM_CHECK(!lm_store_name_valid("a\026", 2));
	LM_CHECK(!lm_store_name_valid("a\200", 2));
	LM_CHECK(!lm_store_name_valid("a\0b", 3));
	LM_CHECK(!lm_store_name_valid("/a", 2));
	LM_CHECK(!lm_store_name_valid("a/", 2));
	LM_CHECK(!lm_store_name_valid("a//b", 4));
	LM_CHECK(!lm_store_name_valid(".", 1));
	LM_CHECK(!lm_store_name_valid("..", 2));
	LM_CHECK(!lm_store_name_valid("a/./b", 5));
	LM_CHECK(!lm_store_name_valid("a/../b", 6));
	LM_CHECK(!lm_store_name_valid("a/..", 4));
}

LM_TEST(store_name_compare_folds_ascii_case)
{
	LM_CHECK(lm_store_name_compare("abc", 3, "ABC", 3) == 0);
	LM_CHECK(lm_store_name_compare("ab", 2, "abc", 3) < 0);
	LM_CHECK(lm_store_name_compare("abc", 3, "ab", 2) > 0);
	LM_CHECK(lm_store_name_compare("A", 1, "b", 1) < 0);
	/* '_' (0137) lies above the upper-case letters but sorts before
	 * every letter, since letters fold to 0141-0172. */
	LM_CHECK(lm_store_name_compare("Z", 1, "_", 1) > 0);
	LM_CHECK(lm_store_name_compare("{", 1, "z", 1) > 0);
}

static void corrupt_magic(test_pack_t *t) { t->bytes[3] = 'Q'; }
static void corrupt_version(test_pack_t *t) { put32(t->bytes + 4, 2); }
static void corrupt_count_big(test_pack_t *t)
{
	put32(t->bytes + 8, LM_STORE_ENTRIES_MAX + 1);
}
static void corrupt_count_more(test_pack_t *t) { put32(t->bytes + 8, 4); }
static void corrupt_names_size(test_pack_t *t)
{
	put32(t->bytes + 12, UINT32_MAX);
}
static void corrupt_data_size(test_pack_t *t)
{
	put32(t->bytes + 16, UINT32_MAX - 30);
}
static void corrupt_extra_byte(test_pack_t *t) { t->size++; }
static void corrupt_short_byte(test_pack_t *t) { t->size--; }
static void corrupt_first_name_offset(test_pack_t *t)
{
	put32(entry_field(t, 0, 0), 1);
}
static void corrupt_name_gap(test_pack_t *t)
{
	/* The second name starts one past where the first ended. */
	put32(entry_field(t, 1, 0), 17);
	put32(entry_field(t, 1, 4), 11);
}
static void corrupt_name_overlap(test_pack_t *t)
{
	put32(entry_field(t, 1, 0), 15);
}
static void corrupt_name_length_overflow(test_pack_t *t)
{
	put32(entry_field(t, 2, 4), UINT32_MAX);
}
static void corrupt_name_area_tail(test_pack_t *t)
{
	/* The last name ends one byte before the name area does. */
	put32(entry_field(t, 2, 4), 15);
}
static void corrupt_data_offset(test_pack_t *t)
{
	put32(entry_field(t, 1, 16), 2);
}
static void corrupt_data_length_overflow(test_pack_t *t)
{
	put32(entry_field(t, 2, 20), UINT32_MAX - 1);
}
static void corrupt_data_past_area(test_pack_t *t)
{
	put32(entry_field(t, 2, 20), 6);
}
static void corrupt_data_area_tail(test_pack_t *t)
{
	put32(entry_field(t, 2, 20), 4);
}
static void corrupt_entry_too_large(test_pack_t *t)
{
	put32(entry_field(t, 0, 20), LM_STORE_ENTRY_SIZE_MAX + 1);
}
static void corrupt_mtime(test_pack_t *t)
{
	put64(entry_field(t, 1, 8), LM_STORE_MTIME_LIMIT);
}
static void corrupt_mtime_high(test_pack_t *t)
{
	put64(entry_field(t, 1, 8), UINT64_MAX);
}
static void corrupt_reserved_low(test_pack_t *t)
{
	*entry_field(t, 2, 24) = 1;
}
static void corrupt_reserved_high(test_pack_t *t)
{
	*entry_field(t, 0, 31) = 0x80;
}
static void corrupt_name_byte(test_pack_t *t)
{
	/* "file/FS.lisp" becomes "file/F .lisp". */
	t->bytes[20 + 32 * 3 + 16 + 6] = ' ';
}
static void corrupt_name_dotdot(test_pack_t *t)
{
	/* "file/FS.lisp" becomes "file/../lisp". */
	memcpy(t->bytes + 20 + 32 * 3 + 16 + 5, "../l", 4);
}
static void corrupt_names_descending(test_pack_t *t)
{
	/* "sys.translations" becomes "ays.translations", which sorts before
	 * the names it follows. */
	t->bytes[20 + 32 * 3 + 28] = 'a';
}

LM_TEST(pack_refuses_each_malformed_header)
{
	uint8_t small[LM_PACK_HEADER_BYTES] = { 0 };
	lm_store_t store;
	uint32_t bad;

	LM_CHECK(lm_pack_open(small, sizeof(small) - 1, &store, &bad) ==
	    LM_PACK_TRUNCATED);
	LM_CHECK(lm_pack_open(small, 0, &store, &bad) == LM_PACK_TRUNCATED);
	LM_CHECK(store.count == 0);

	uint8_t *huge = calloc(1, (size_t)LM_PACK_SIZE_MAX + 1);
	LM_CHECK(huge != NULL);
	if (huge != NULL) {
		memcpy(huge, "LMPK", 4);
		LM_CHECK(lm_pack_open(huge, (size_t)LM_PACK_SIZE_MAX + 1,
		    &store, &bad) == LM_PACK_TOO_LARGE);
		free(huge);
	}

	check_refused(corrupt_magic, LM_PACK_BAD_MAGIC, LM_PACK_NO_ENTRY);
	check_refused(corrupt_version, LM_PACK_BAD_VERSION, LM_PACK_NO_ENTRY);
	check_refused(corrupt_count_big, LM_PACK_TOO_MANY_ENTRIES,
	    LM_PACK_NO_ENTRY);
	check_refused(corrupt_count_more, LM_PACK_BAD_SIZE, LM_PACK_NO_ENTRY);
	check_refused(corrupt_names_size, LM_PACK_BAD_SIZE, LM_PACK_NO_ENTRY);
	check_refused(corrupt_data_size, LM_PACK_BAD_SIZE, LM_PACK_NO_ENTRY);
	check_refused(corrupt_extra_byte, LM_PACK_BAD_SIZE, LM_PACK_NO_ENTRY);
	check_refused(corrupt_short_byte, LM_PACK_BAD_SIZE, LM_PACK_NO_ENTRY);
}

LM_TEST(pack_refuses_each_malformed_entry)
{
	check_refused(corrupt_first_name_offset, LM_PACK_BAD_NAME_EXTENT, 0);
	check_refused(corrupt_name_gap, LM_PACK_BAD_NAME_EXTENT, 1);
	check_refused(corrupt_name_overlap, LM_PACK_BAD_NAME_EXTENT, 1);
	check_refused(corrupt_name_length_overflow, LM_PACK_BAD_NAME_EXTENT, 2);
	check_refused(corrupt_name_area_tail, LM_PACK_BAD_NAME_EXTENT,
	    LM_PACK_NO_ENTRY);
	check_refused(corrupt_data_offset, LM_PACK_BAD_DATA_EXTENT, 1);
	check_refused(corrupt_data_length_overflow, LM_PACK_ENTRY_TOO_LARGE, 2);
	check_refused(corrupt_data_past_area, LM_PACK_BAD_DATA_EXTENT, 2);
	check_refused(corrupt_data_area_tail, LM_PACK_BAD_DATA_EXTENT,
	    LM_PACK_NO_ENTRY);
	check_refused(corrupt_entry_too_large, LM_PACK_ENTRY_TOO_LARGE, 0);
	check_refused(corrupt_mtime, LM_PACK_BAD_MTIME, 1);
	check_refused(corrupt_mtime_high, LM_PACK_BAD_MTIME, 1);
	check_refused(corrupt_reserved_low, LM_PACK_BAD_RESERVED, 2);
	check_refused(corrupt_reserved_high, LM_PACK_BAD_RESERVED, 0);
	check_refused(corrupt_name_byte, LM_PACK_BAD_NAME, 1);
	check_refused(corrupt_name_dotdot, LM_PACK_BAD_NAME, 1);
	check_refused(corrupt_names_descending, LM_PACK_NAMES_UNORDERED, 2);
}

LM_TEST(pack_refuses_equal_and_unsorted_names)
{
	static const test_file_t equal[] = {
		{ "a", 0, "" }, { "a", 0, "" },
	};
	static const test_file_t swapped[] = {
		{ "b", 0, "" }, { "a", 0, "" },
	};
	static const test_file_t case_equal[] = {
		{ "file/x", 0, "" }, { "FILE/X", 0, "" },
	};
	test_pack_t t;
	lm_store_t store;
	uint32_t bad;

	build(&t, equal, 2);
	LM_CHECK(open_pack(&t, &store, &bad) == LM_PACK_NAMES_UNORDERED);
	LM_CHECK(bad == 1);
	build(&t, swapped, 2);
	LM_CHECK(open_pack(&t, &store, &bad) == LM_PACK_NAMES_UNORDERED);
	LM_CHECK(bad == 1);
	build(&t, case_equal, 2);
	LM_CHECK(open_pack(&t, &store, &bad) == LM_PACK_NAMES_UNORDERED);
	LM_CHECK(bad == 1);
}

/* A pack at section 10's limits opens: 4,096 entries, one of them
 * LM_STORE_ENTRY_SIZE_MAX bytes long. */
LM_TEST(pack_accepts_each_limit)
{
	const uint32_t n = LM_STORE_ENTRIES_MAX;
	const uint32_t name_len = 4;
	size_t size = 20 + 32 * (size_t)n + (size_t)name_len * n +
	    LM_STORE_ENTRY_SIZE_MAX;
	uint8_t *p = calloc(1, size);

	LM_CHECK(p != NULL);
	if (p == NULL)
		return;
	memcpy(p, "LMPK", 4);
	put32(p + 4, 1);
	put32(p + 8, n);
	put32(p + 12, name_len * n);
	put32(p + 16, LM_STORE_ENTRY_SIZE_MAX);
	for (uint32_t i = 0; i < n; i++) {
		uint8_t *e = p + 20 + 32 * (size_t)i;
		char name[5];
		snprintf(name, sizeof(name), "%04x", (unsigned)i);
		put32(e, name_len * i);
		put32(e + 4, name_len);
		put64(e + 8, LM_STORE_MTIME_LIMIT - 1);
		put32(e + 16, 0);
		put32(e + 20, i == n - 1 ? LM_STORE_ENTRY_SIZE_MAX : 0);
		memcpy(p + 20 + 32 * (size_t)n + name_len * i, name, name_len);
	}

	lm_store_t store;
	uint32_t bad;
	LM_CHECK(lm_pack_open(p, size, &store, &bad) == LM_PACK_OK);
	LM_CHECK(store.count == n);
	LM_CHECK(lm_store_find(&store, "0FFF", 4) == (int32_t)(n - 1));
	LM_CHECK(store.entry(&store, n - 1).length == LM_STORE_ENTRY_SIZE_MAX);
	free(p);
}

LM_TEST(pack_strerror_names_every_error)
{
	for (int e = LM_PACK_OK; e <= LM_PACK_NAMES_UNORDERED; e++)
		LM_CHECK(lm_pack_strerror((lm_pack_error_t)e)[0] != '?');
	LM_CHECK(lm_pack_strerror((lm_pack_error_t)99)[0] == '?');
}

/* A pack tools/build-pack wrote, named by LM_PACK (make check-pack):
 * it opens, and every entry is found by its own name in either case and
 * reads to its length. */
LM_TEST(pack_release_opens)
{
	const char *path = getenv("LM_PACK");

	if (path == NULL || path[0] == '\0') {
		fprintf(stderr, "    skipped: LM_PACK is not set (make check-pack)\n");
		return;
	}

	FILE *f = fopen(path, "rb");
	LM_CHECK(f != NULL);
	if (f == NULL)
		return;

	size_t cap = (size_t)LM_PACK_SIZE_MAX + 1;
	uint8_t *bytes = malloc(cap);
	size_t size = bytes == NULL ? 0 : fread(bytes, 1, cap, f);
	fclose(f);
	LM_CHECK(bytes != NULL);

	lm_store_t store;
	uint32_t bad;
	lm_pack_error_t err = lm_pack_open(bytes, size, &store, &bad);
	LM_CHECK(err == LM_PACK_OK);
	if (err != LM_PACK_OK)
		fprintf(stderr, "    %s: %s (entry %u)\n", path,
		    lm_pack_strerror(err), bad);
	LM_CHECK(store.count > 0);

	static uint8_t data[LM_STORE_ENTRY_SIZE_MAX];
	char upper[LM_STORE_NAME_MAX];
	for (uint32_t i = 0; i < store.count; i++) {
		lm_store_entry_t e = store.entry(&store, i);
		for (uint32_t k = 0; k < e.name_len; k++)
			upper[k] = (e.name[k] >= 'a' && e.name[k] <= 'z') ?
			    (char)(e.name[k] - 'a' + 'A') : e.name[k];
		LM_CHECK(lm_store_find(&store, e.name, e.name_len) ==
		    (int32_t)i);
		LM_CHECK(lm_store_find(&store, upper, e.name_len) ==
		    (int32_t)i);
		LM_CHECK(store.read(&store, i, 0, UINT32_MAX, data) ==
		    (int32_t)e.length);
	}
	free(bytes);
}
