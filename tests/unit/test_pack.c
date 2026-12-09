/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The release pack reader, its whole and lazy stores, and the store's name
 * rules (docs/chaosnet-peer.md sections 6.1, 6.2, 6.5 and 10). Packs are
 * built here by hand, then broken one field at a time. When LM_PACK names
 * a pack built by tools/build-pack, pack_release_opens checks it too.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/pack.h"
#include "lm/sha256.h"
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
	size_t index_size; /* the header, entries, names and digests */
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

/* Whether data, of n bytes, starts with the QFASL check words 143150 and
 * 71660, low byte first (section 5.4). */
static bool
is_qfasl(const char *data, size_t n)
{
	static const uint8_t check[4] = { 0150, 0306, 0260, 0163 };

	return n >= 4 && memcmp(data, check, 4) == 0;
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
	put32(t->bytes + 4, 3);
	put32(t->bytes + 8, n);
	put32(t->bytes + 12, names);
	put32(t->bytes + 16, data);

	uint8_t *name_area = t->bytes + 20 + 32 * n;
	uint8_t *digests = name_area + names;
	uint8_t *data_area = digests + 32 * n;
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
		put32(e + 24, is_qfasl(files[i].data, dl) ? 1u : 0u);
		memcpy(name_area + name_at, files[i].name, nl);
		memcpy(data_area + data_at, files[i].data, dl);
		lm_sha256(files[i].data, dl, digests + 32 * i);
		name_at += nl;
		data_at += dl;
	}
	t->index_size = 20 + 64 * (size_t)n + names;
	t->size = t->index_size + data;
}

static const test_file_t three[] = {
	{ "file/access.lisp", 100, "abc" },
	{ "file/FS.lisp", 200, "" },
	{ "sys.translations", 4102444799u, "hello" },
};
/* The three names' bytes, and so where the digests start. */
#define THREE_NAMES 44u

static uint8_t *
entry_field(test_pack_t *t, uint32_t index, size_t offset)
{
	return t->bytes + 20 + 32 * index + offset;
}

/* Entry index's digest in t, of n entries whose names take names bytes. */
static uint8_t *
digest_of(test_pack_t *t, uint32_t n, uint32_t names, uint32_t index)
{
	return t->bytes + 20 + 32 * n + names + 32 * index;
}

/* Entry index's data in t, at data offset at. */
static const uint8_t *
data_of(const test_pack_t *t, uint32_t at)
{
	return t->bytes + t->index_size + at;
}

static lm_pack_error_t
open_pack(test_pack_t *t, lm_pack_t *pack, uint32_t *bad)
{
	return lm_pack_open(t->bytes, t->size, pack, bad);
}

/* Opens t's index lazily, its data area received into buffer. */
static lm_pack_error_t
open_lazy(test_pack_t *t, uint8_t *buffer, lm_pack_t *pack, uint32_t *bad)
{
	return lm_pack_open_index(t->bytes, t->index_size, t->size, buffer,
	    t->size - t->index_size, pack, bad);
}

/* Builds the three-file pack, applies one corruption and checks that the
 * pack is refused with want, blaming entry want_bad; and, when the sizes
 * still agree, that its index alone is refused alike. */
static void
check_refused(void (*corrupt)(test_pack_t *), lm_pack_error_t want,
    uint32_t want_bad)
{
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;

	build(&t, three, 3);
	corrupt(&t);
	lm_pack_error_t got = open_pack(&t, &pack, &bad);
	LM_CHECK(got == want);
	LM_CHECK(bad == want_bad);
	LM_CHECK(pack.store.count == 0);
	if (got != want)
		fprintf(stderr, "    got %s, want %s\n", lm_pack_strerror(got),
		    lm_pack_strerror(want));
	if (want == LM_PACK_BAD_SIZE || t.size != t.index_size + 8)
		return;
	got = open_lazy(&t, buffer, &pack, &bad);
	LM_CHECK(got == want);
	LM_CHECK(bad == want_bad);
	LM_CHECK(pack.store.count == 0);
}

static lm_store_read_t
read_entry(lm_pack_t *pack, uint32_t index, uint32_t offset, uint32_t count,
    uint8_t *buf)
{
	return pack->store.read(&pack->store, index, offset, count, buf);
}

LM_TEST(pack_opens_and_serves_entries)
{
	test_pack_t t;
	lm_pack_t pack;
	uint32_t bad;

	build(&t, three, 3);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(bad == LM_PACK_NO_ENTRY);
	LM_CHECK(pack.store.count == 3);
	LM_CHECK(!pack.store.can_pend);

	lm_store_entry_t e = pack.store.entry(&pack.store, 1);
	LM_CHECK(e.name_len == 12 && memcmp(e.name, "file/FS.lisp", 12) == 0);
	LM_CHECK(e.length == 0 && e.mtime == 200 && !e.qfasl);
	e = pack.store.entry(&pack.store, 2);
	LM_CHECK(e.length == 5 && e.mtime == 4102444799u && !e.qfasl);

	uint8_t buf[8] = { 0 };
	LM_CHECK(pack.state[2] == LM_PACK_UNVERIFIED);
	LM_CHECK(read_entry(&pack, 2, 1, 3, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "ell", 3) == 0);
	LM_CHECK(pack.state[2] == LM_PACK_PRESENT);
	LM_CHECK(read_entry(&pack, 2, 3, 2, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "lo", 2) == 0);
	LM_CHECK(read_entry(&pack, 0, 0, 3, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "abc", 3) == 0);
	/* The index check verifies an empty entry. */
	LM_CHECK(pack.state[1] == LM_PACK_PRESENT);

	/* A read never comes back short: past the end it fails. */
	LM_CHECK(read_entry(&pack, 2, 3, 8, buf) == LM_STORE_FAILED);
	LM_CHECK(read_entry(&pack, 2, 5, 1, buf) == LM_STORE_FAILED);
	LM_CHECK(read_entry(&pack, 2, UINT32_MAX, 2, buf) == LM_STORE_FAILED);
	LM_CHECK(read_entry(&pack, 0, 1, UINT32_MAX, buf) == LM_STORE_FAILED);
	LM_CHECK(pack.state[2] == LM_PACK_PRESENT);

	/* An index past the table. */
	LM_CHECK(read_entry(&pack, 3, 0, 1, buf) == LM_STORE_FAILED);
	LM_CHECK(read_entry(&pack, UINT32_MAX, 0, 1, buf) == LM_STORE_FAILED);
	e = pack.store.entry(&pack.store, 3);
	LM_CHECK(e.name_len == 0 && e.length == 0 && e.name != NULL);
}

LM_TEST(pack_opens_empty)
{
	test_pack_t t;
	lm_pack_t pack;
	uint32_t bad;

	build(&t, NULL, 0);
	LM_CHECK(t.size == 20);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(pack.store.count == 0);
	LM_CHECK(lm_store_find(&pack.store, "a", 1) == -1);
}

/* A whole pack serves an entry only once its digest and QFASL flag match
 * its data; a mismatch fails every read of it. */
LM_TEST(pack_entry_failing_verification_fails_every_read)
{
	static const test_file_t files[] = {
		{ "a.qfasl", 0, "\150\306\260\163xy" },
		{ "b.text", 0, "hello" },
		{ "c.text", 0, "world" },
		{ "d.qfasl", 0, "\150\306\260\163zz" },
	};
	test_pack_t t;
	lm_pack_t pack;
	uint32_t bad;
	uint8_t buf[8];

	build(&t, files, 4);
	/* b's digest is wrong; c claims QFASL; d denies it. */
	digest_of(&t, 4, 26, 1)[31] ^= 1;
	put32(entry_field(&t, 2, 24), 1);
	put32(entry_field(&t, 3, 24), 0);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(pack.store.entry(&pack.store, 0).qfasl);
	LM_CHECK(pack.store.entry(&pack.store, 2).qfasl);
	LM_CHECK(!pack.store.entry(&pack.store, 3).qfasl);

	LM_CHECK(read_entry(&pack, 0, 0, 6, buf) == LM_STORE_BYTES);
	for (uint32_t i = 1; i < 4; i++) {
		LM_CHECK(read_entry(&pack, i, 0, 1, buf) == LM_STORE_FAILED);
		LM_CHECK(pack.state[i] == LM_PACK_CORRUPT);
		/* Permanent: the data is not the pack its index describes. */
		LM_CHECK(read_entry(&pack, i, 0, 1, buf) == LM_STORE_FAILED);
	}
}

/* A lazy store's entry moves absent, wanted, fetching, present. */
LM_TEST(pack_lazy_entry_moves_through_its_states)
{
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;
	uint8_t buf[8];
	lm_pack_fetch_t f;

	build(&t, three, 3);
	LM_CHECK(open_lazy(&t, buffer, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(pack.store.count == 3 && pack.store.can_pend);
	LM_CHECK(pack.state[0] == LM_PACK_ABSENT);
	LM_CHECK(pack.state[1] == LM_PACK_PRESENT);
	LM_CHECK(pack.state[2] == LM_PACK_ABSENT);
	LM_CHECK(pack.store.entry(&pack.store, 2).length == 5);
	LM_CHECK(!lm_pack_wanted(&pack, &f));

	LM_CHECK(read_entry(&pack, 2, 0, 5, buf) == LM_STORE_PENDING);
	LM_CHECK(pack.state[2] == LM_PACK_WANTED);
	LM_CHECK(read_entry(&pack, 2, 0, 5, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f));
	LM_CHECK(f.first == 2 && f.last == 2);
	LM_CHECK(f.offset == t.index_size + 3 && f.length == 5);
	LM_CHECK(pack.state[2] == LM_PACK_FETCHING);
	LM_CHECK(!lm_pack_wanted(&pack, &f));
	LM_CHECK(read_entry(&pack, 2, 0, 5, buf) == LM_STORE_PENDING);

	/* Supply refuses a wrong length, or an entry that is not fetching. */
	LM_CHECK(!lm_pack_supply(&pack, 2, data_of(&t, 3), 4));
	LM_CHECK(!lm_pack_supply(&pack, 2, data_of(&t, 3), 6));
	LM_CHECK(!lm_pack_supply(&pack, 0, data_of(&t, 0), 3));
	LM_CHECK(!lm_pack_supply(&pack, 3, data_of(&t, 0), 0));
	LM_CHECK(pack.state[0] == LM_PACK_ABSENT);
	LM_CHECK(lm_pack_supply(&pack, 2, data_of(&t, 3), 5));
	LM_CHECK(pack.state[2] == LM_PACK_PRESENT);
	LM_CHECK(read_entry(&pack, 2, 1, 4, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "ello", 4) == 0);
	LM_CHECK(!lm_pack_supply(&pack, 2, data_of(&t, 3), 5));
	/* The fetch is over: reporting it failed is refused. */
	f = (lm_pack_fetch_t){ .first = 2, .last = 2 };
	LM_CHECK(!lm_pack_fetch_failed(&pack, &f));
	LM_CHECK(pack.state[2] == LM_PACK_PRESENT);
}

/* A supplied mismatch answers failure once and returns the entry to
 * absent, so the next read fetches it again. */
LM_TEST(pack_lazy_supplied_mismatch_fails_once_then_fetches_again)
{
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;
	uint8_t buf[8];
	lm_pack_fetch_t f;

	build(&t, three, 3);
	LM_CHECK(open_lazy(&t, buffer, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(read_entry(&pack, 0, 0, 3, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f) && f.first == 0 && f.last == 0);
	LM_CHECK(lm_pack_supply(&pack, 0, (const uint8_t *)"abd", 3));
	LM_CHECK(pack.state[0] == LM_PACK_FAILED);
	LM_CHECK(read_entry(&pack, 0, 0, 3, buf) == LM_STORE_FAILED);
	LM_CHECK(pack.state[0] == LM_PACK_ABSENT);
	LM_CHECK(read_entry(&pack, 0, 0, 3, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f) && f.first == 0);
	LM_CHECK(lm_pack_supply(&pack, 0, data_of(&t, 0), 3));
	LM_CHECK(read_entry(&pack, 0, 0, 3, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "abc", 3) == 0);
}

/* A QFASL flag that does not match the supplied data is a mismatch too. */
LM_TEST(pack_lazy_supply_checks_the_qfasl_flag)
{
	static const test_file_t files[] = { { "a", 0, "\150\306\260\163" } };
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;
	uint8_t buf[4];
	lm_pack_fetch_t f;

	build(&t, files, 1);
	put32(entry_field(&t, 0, 24), 0);
	LM_CHECK(open_lazy(&t, buffer, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(read_entry(&pack, 0, 0, 4, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f));
	LM_CHECK(lm_pack_supply(&pack, 0, data_of(&t, 0), 4));
	LM_CHECK(pack.state[0] == LM_PACK_FAILED);
}

/* A reported fetch failure fails the wanted entry once and returns its
 * read-ahead to absent. Read-ahead takes absent entries of the wanted
 * entry's directory and stops at the first entry that is not one. */
LM_TEST(pack_lazy_read_ahead_and_fetch_failure)
{
	static const test_file_t files[] = {
		{ "d/a", 0, "aa" },
		{ "d/b", 0, "bbb" },
		{ "d/c", 0, "c" },
		{ "d/e/f", 0, "ff" },
		{ "d/g", 0, "g" },
		{ "x", 0, "xx" },
	};
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;
	uint8_t buf[4];
	lm_pack_fetch_t f, g;

	build(&t, files, 6);
	LM_CHECK(open_lazy(&t, buffer, &pack, &bad) == LM_PACK_OK);
	/* d/c is wanted first, then d/a. */
	LM_CHECK(read_entry(&pack, 2, 0, 1, buf) == LM_STORE_PENDING);
	LM_CHECK(read_entry(&pack, 0, 0, 2, buf) == LM_STORE_PENDING);
	/* d/c's read-ahead stops at d/e/f, in another directory. */
	LM_CHECK(lm_pack_wanted(&pack, &f));
	LM_CHECK(f.first == 2 && f.last == 2 && f.length == 1);
	/* d/a's takes d/b and stops at d/c, which is fetching. */
	LM_CHECK(lm_pack_wanted(&pack, &g));
	LM_CHECK(g.first == 0 && g.last == 1);
	LM_CHECK(g.offset == t.index_size && g.length == 5);
	LM_CHECK(pack.state[1] == LM_PACK_FETCHING);
	/* Read-ahead supplies an entry nothing read. */
	LM_CHECK(lm_pack_supply(&pack, 1, data_of(&t, 2), 3));
	LM_CHECK(read_entry(&pack, 1, 0, 3, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "bbb", 3) == 0);

	/* A range lm_pack_wanted did not return is refused. */
	lm_pack_fetch_t wrong = { .first = 0, .last = 2 };
	LM_CHECK(!lm_pack_fetch_failed(&pack, &wrong));
	wrong = (lm_pack_fetch_t){ .first = 1, .last = 1 };
	LM_CHECK(!lm_pack_fetch_failed(&pack, &wrong));
	LM_CHECK(lm_pack_fetch_failed(&pack, &g));
	LM_CHECK(pack.state[0] == LM_PACK_FAILED);
	LM_CHECK(pack.state[1] == LM_PACK_PRESENT);
	LM_CHECK(!lm_pack_fetch_failed(&pack, &g));
	LM_CHECK(read_entry(&pack, 0, 0, 2, buf) == LM_STORE_FAILED);
	LM_CHECK(pack.state[0] == LM_PACK_ABSENT);

	/* A failed fetch returns read-ahead still fetching to absent. */
	LM_CHECK(read_entry(&pack, 0, 0, 2, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_supply(&pack, 2, data_of(&t, 5), 1));
	LM_CHECK(read_entry(&pack, 4, 0, 1, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f));
	/* d/b and d/c are present: d/a goes alone. */
	LM_CHECK(f.first == 0 && f.last == 0);
	LM_CHECK(lm_pack_wanted(&pack, &g));
	LM_CHECK(g.first == 4 && g.last == 4);
	LM_CHECK(lm_pack_fetch_failed(&pack, &f));
	LM_CHECK(read_entry(&pack, 3, 0, 2, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f));
	/* d/e/f is alone in d/e/. */
	LM_CHECK(f.first == 3 && f.last == 3 && f.offset == t.index_size + 6);
}

/* A fetch's read-ahead keeps its range within 256 KiB. */
LM_TEST(pack_lazy_read_ahead_keeps_within_its_window)
{
	enum { N = 3, NAMES = 3, PIECE = 100 * 1024 };
	const uint32_t index_size = 20 + 64 * N + NAMES;
	uint8_t *file = calloc(1, (size_t)index_size + N * PIECE);
	static uint8_t buffer[N * PIECE];
	static lm_pack_t pack;
	uint32_t bad;
	uint8_t buf[1];
	lm_pack_fetch_t f;

	LM_CHECK(file != NULL);
	if (file == NULL)
		return;
	memcpy(file, "LMPK", 4);
	put32(file + 4, 3);
	put32(file + 8, N);
	put32(file + 12, NAMES);
	put32(file + 16, N * PIECE);
	for (uint32_t i = 0; i < N; i++) {
		uint8_t *e = file + 20 + 32 * i;
		uint8_t *data = file + index_size + i * PIECE;

		put32(e, i);
		put32(e + 4, 1);
		put32(e + 16, i * PIECE);
		put32(e + 20, PIECE);
		file[20 + 32 * N + i] = (uint8_t)('a' + i);
		memset(data, 'a' + (int)i, PIECE);
		lm_sha256(data, PIECE, file + 20 + 32 * N + NAMES + 32 * i);
	}
	LM_CHECK(lm_pack_open_index(file, index_size, index_size + N * PIECE,
	    buffer, sizeof(buffer), &pack, &bad) == LM_PACK_OK);
	LM_CHECK(read_entry(&pack, 0, 0, 1, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f));
	LM_CHECK(f.first == 0 && f.last == 1 && f.length == 2 * PIECE);
	LM_CHECK(pack.state[2] == LM_PACK_ABSENT);
	LM_CHECK(lm_pack_supply(&pack, 0, file + index_size, PIECE));
	LM_CHECK(lm_pack_supply(&pack, 1, file + index_size + PIECE, PIECE));
	LM_CHECK(read_entry(&pack, 1, PIECE - 1, 1, buf) == LM_STORE_BYTES);
	LM_CHECK(buf[0] == 'b');
	free(file);
}

LM_TEST(pack_open_index_checks_sizes_against_the_file)
{
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;

	build(&t, three, 3);
	size_t data = t.size - t.index_size;
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size, t.size, buffer,
	    data, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size - 1, t.size, buffer,
	    data, &pack, &bad) == LM_PACK_BAD_SIZE);
	LM_CHECK(pack.store.count == 0);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size + 1, t.size, buffer,
	    data, &pack, &bad) == LM_PACK_BAD_SIZE);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size, t.size + 1, buffer,
	    data, &pack, &bad) == LM_PACK_BAD_SIZE);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size, t.size - 1, buffer,
	    data, &pack, &bad) == LM_PACK_BAD_SIZE);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size, t.index_size - 1,
	    buffer, data, &pack, &bad) == LM_PACK_BAD_SIZE);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size, t.size, buffer,
	    data - 1, &pack, &bad) == LM_PACK_BAD_BUFFER);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size, t.size, buffer,
	    data + 1, &pack, &bad) == LM_PACK_BAD_BUFFER);
	LM_CHECK(lm_pack_open_index(t.bytes, t.index_size,
	    (size_t)LM_PACK_SIZE_MAX + 1, buffer, data, &pack, &bad) ==
	    LM_PACK_TOO_LARGE);
	LM_CHECK(lm_pack_open_index(t.bytes, 19, t.size, buffer, data, &pack,
	    &bad) == LM_PACK_TRUNCATED);
}

LM_TEST(pack_find_matches_names_ignoring_case_only)
{
	test_pack_t t;
	lm_pack_t pack;
	uint32_t bad;

	build(&t, three, 3);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(lm_store_find(&pack.store, "file/access.lisp", 16) == 0);
	LM_CHECK(lm_store_find(&pack.store, "FILE/ACCESS.LISP", 16) == 0);
	LM_CHECK(lm_store_find(&pack.store, "file/fs.lisp", 12) == 1);
	LM_CHECK(lm_store_find(&pack.store, "Sys.Translations", 16) == 2);
	LM_CHECK(lm_store_find(&pack.store, "file/access.lis", 15) == -1);
	LM_CHECK(lm_store_find(&pack.store, "file/access.lispx", 17) == -1);
	LM_CHECK(lm_store_find(&pack.store, "file", 4) == -1);
	LM_CHECK(lm_store_find(&pack.store, "./file/fs.lisp", 14) == -1);
	LM_CHECK(lm_store_find(&pack.store, "x/../file/fs.lisp", 17) == -1);
	LM_CHECK(lm_store_find(&pack.store, "file/fs.lisp\0", 13) == -1);
	LM_CHECK(lm_store_find(&pack.store, "", 0) == -1);
}

LM_TEST(store_find_collapses_runs_of_slashes_and_skips_leading_ones)
{
	test_pack_t t;
	lm_pack_t pack;
	uint32_t bad;
	char runs[400] = "file";

	build(&t, three, 3);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(lm_store_find(&pack.store, "file//fs.lisp", 13) == 1);
	LM_CHECK(lm_store_find(&pack.store, "/file/fs.lisp", 13) == 1);
	LM_CHECK(lm_store_find(&pack.store, "//FILE///fs.lisp", 16) == 1);
	LM_CHECK(lm_store_find(&pack.store, "file/fs.lisp/", 13) == -1);
	LM_CHECK(lm_store_find(&pack.store, "file/fs.lisp//", 14) == -1);
	LM_CHECK(lm_store_find(&pack.store, "file/./fs.lisp", 14) == -1);
	LM_CHECK(lm_store_find(&pack.store, "/", 1) == -1);
	LM_CHECK(lm_store_find(&pack.store, "///", 3) == -1);
	/* The length limit applies to the collapsed name. */
	memset(runs + 4, '/', 300);
	memcpy(runs + 304, "fs.lisp", 7);
	LM_CHECK(lm_store_find(&pack.store, runs, 311) == 1);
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
static void corrupt_version_1(test_pack_t *t) { put32(t->bytes + 4, 1); }
/* Version 2, whose names are relative to /tree/, is refused whole (docs/worlds.md 3.4). */
static void corrupt_version_2(test_pack_t *t) { put32(t->bytes + 4, 2); }
static void corrupt_version_4(test_pack_t *t) { put32(t->bytes + 4, 4); }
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
static void corrupt_flag_bit_1(test_pack_t *t)
{
	*entry_field(t, 2, 24) = 2;
}
static void corrupt_flag_bit_31(test_pack_t *t)
{
	*entry_field(t, 2, 27) = 0x80;
}
static void corrupt_qfasl_short(test_pack_t *t)
{
	/* "abc" is too short to hold the check words. */
	*entry_field(t, 0, 24) = 1;
}
static void corrupt_qfasl_empty(test_pack_t *t)
{
	*entry_field(t, 1, 24) = 1;
}
static void corrupt_reserved_low(test_pack_t *t)
{
	*entry_field(t, 2, 28) = 1;
}
static void corrupt_reserved_high(test_pack_t *t)
{
	*entry_field(t, 0, 31) = 0x80;
}
static void corrupt_empty_digest(test_pack_t *t)
{
	digest_of(t, 3, THREE_NAMES, 1)[0] ^= 1;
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
	lm_pack_t pack;
	uint32_t bad;

	LM_CHECK(lm_pack_open(small, sizeof(small) - 1, &pack, &bad) ==
	    LM_PACK_TRUNCATED);
	LM_CHECK(lm_pack_open(small, 0, &pack, &bad) == LM_PACK_TRUNCATED);
	LM_CHECK(pack.store.count == 0);

	uint8_t *huge = calloc(1, (size_t)LM_PACK_SIZE_MAX + 1);
	LM_CHECK(huge != NULL);
	if (huge != NULL) {
		memcpy(huge, "LMPK", 4);
		LM_CHECK(lm_pack_open(huge, (size_t)LM_PACK_SIZE_MAX + 1,
		    &pack, &bad) == LM_PACK_TOO_LARGE);
		free(huge);
	}

	check_refused(corrupt_magic, LM_PACK_BAD_MAGIC, LM_PACK_NO_ENTRY);
	check_refused(corrupt_version_1, LM_PACK_BAD_VERSION, LM_PACK_NO_ENTRY);
	check_refused(corrupt_version_2, LM_PACK_BAD_VERSION, LM_PACK_NO_ENTRY);
	check_refused(corrupt_version_4, LM_PACK_BAD_VERSION, LM_PACK_NO_ENTRY);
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
	check_refused(corrupt_flag_bit_1, LM_PACK_BAD_FLAGS, 2);
	check_refused(corrupt_flag_bit_31, LM_PACK_BAD_FLAGS, 2);
	check_refused(corrupt_qfasl_short, LM_PACK_BAD_FLAGS, 0);
	check_refused(corrupt_qfasl_empty, LM_PACK_BAD_FLAGS, 1);
	check_refused(corrupt_reserved_low, LM_PACK_BAD_RESERVED, 2);
	check_refused(corrupt_reserved_high, LM_PACK_BAD_RESERVED, 0);
	check_refused(corrupt_empty_digest, LM_PACK_BAD_EMPTY_DIGEST, 1);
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
	lm_pack_t pack;
	uint32_t bad;

	build(&t, equal, 2);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_NAMES_UNORDERED);
	LM_CHECK(bad == 1);
	build(&t, swapped, 2);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_NAMES_UNORDERED);
	LM_CHECK(bad == 1);
	build(&t, case_equal, 2);
	LM_CHECK(open_pack(&t, &pack, &bad) == LM_PACK_NAMES_UNORDERED);
	LM_CHECK(bad == 1);
}

/* A pack at section 10's limits opens: 4,096 entries, one of them
 * LM_STORE_ENTRY_SIZE_MAX bytes long, which reads back verified. */
LM_TEST(pack_accepts_each_limit)
{
	const uint32_t n = LM_STORE_ENTRIES_MAX;
	const uint32_t name_len = 4;
	const size_t index_size = 20 + 64 * (size_t)n + (size_t)name_len * n;
	size_t size = index_size + LM_STORE_ENTRY_SIZE_MAX;
	uint8_t *p = calloc(1, size);
	static lm_pack_t pack;
	uint8_t empty[32], last[32];

	LM_CHECK(p != NULL);
	if (p == NULL)
		return;
	lm_sha256(NULL, 0, empty);
	lm_sha256(p + index_size, LM_STORE_ENTRY_SIZE_MAX, last);
	memcpy(p, "LMPK", 4);
	put32(p + 4, 3);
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
		memcpy(p + 20 + 32 * (size_t)n + (size_t)name_len * n + 32 * i,
		    i == n - 1 ? last : empty, 32);
	}

	uint32_t bad;
	uint8_t byte;
	LM_CHECK(lm_pack_open(p, size, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(pack.store.count == n);
	LM_CHECK(lm_store_find(&pack.store, "0FFF", 4) == (int32_t)(n - 1));
	LM_CHECK(pack.store.entry(&pack.store, n - 1).length ==
	    LM_STORE_ENTRY_SIZE_MAX);
	LM_CHECK(read_entry(&pack, n - 1, LM_STORE_ENTRY_SIZE_MAX - 1, 1,
	    &byte) == LM_STORE_BYTES);
	free(p);
}

LM_TEST(pack_strerror_names_every_error)
{
	for (int e = LM_PACK_OK; e <= LM_PACK_BAD_BUFFER; e++)
		LM_CHECK(lm_pack_strerror((lm_pack_error_t)e)[0] != '?');
	LM_CHECK(lm_pack_strerror((lm_pack_error_t)99)[0] == '?');
}

/* A pack tools/build-pack wrote, named by LM_PACK (make check-pack):
 * it opens, and every entry is found by its own name in either case and
 * reads, verified, to its length. */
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

	static lm_pack_t pack;
	uint32_t bad;
	lm_pack_error_t err = lm_pack_open(bytes, size, &pack, &bad);
	LM_CHECK(err == LM_PACK_OK);
	if (err != LM_PACK_OK)
		fprintf(stderr, "    %s: %s (entry %u)\n", path,
		    lm_pack_strerror(err), bad);
	LM_CHECK(pack.store.count > 0);

	static uint8_t data[LM_STORE_ENTRY_SIZE_MAX];
	char upper[LM_STORE_NAME_MAX];
	uint32_t qfasl = 0;
	for (uint32_t i = 0; i < pack.store.count; i++) {
		lm_store_entry_t e = pack.store.entry(&pack.store, i);
		for (uint32_t k = 0; k < e.name_len; k++)
			upper[k] = (e.name[k] >= 'a' && e.name[k] <= 'z') ?
			    (char)(e.name[k] - 'a' + 'A') : e.name[k];
		LM_CHECK(lm_store_find(&pack.store, e.name, e.name_len) ==
		    (int32_t)i);
		LM_CHECK(lm_store_find(&pack.store, upper, e.name_len) ==
		    (int32_t)i);
		LM_CHECK(read_entry(&pack, i, 0, e.length, data) ==
		    LM_STORE_BYTES);
		qfasl += e.qfasl;
	}
	/* The release's compiled files carry the flag. */
	LM_CHECK(qfasl > 0);
	free(bytes);
}

/* The four-entry directory the ownership tests fetch from. */
static const test_file_t dir4[] = {
	{ "d/a", 0, "aa" }, { "d/b", 0, "bbb" }, { "d/c", 0, "c" }, { "d/d", 0, "dd" },
};

/* A failed fetch returns its read-ahead, still fetching, to absent: a
 * read waiting on it is pending again, not failed. */
LM_TEST(pack_lazy_failed_fetch_returns_its_read_ahead_to_absent)
{
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;
	uint8_t buf[4];
	lm_pack_fetch_t f;

	build(&t, dir4, 4);
	LM_CHECK(open_lazy(&t, buffer, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(read_entry(&pack, 0, 0, 2, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f) && f.first == 0 && f.last == 3);
	/* A reader of the read-ahead waits on the fetch. */
	LM_CHECK(read_entry(&pack, 2, 0, 1, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_fetch_failed(&pack, &f));
	LM_CHECK(pack.state[0] == LM_PACK_FAILED);
	for (uint32_t i = 1; i < 4; i++)
		LM_CHECK(pack.state[i] == LM_PACK_ABSENT);
	LM_CHECK(read_entry(&pack, 2, 0, 1, buf) == LM_STORE_PENDING);
	LM_CHECK(pack.state[2] == LM_PACK_WANTED);
}

/* An entry that left a fetch and joined another belongs to the other: a
 * late failure of the first fetch leaves it, and the other's supply and
 * failure still apply. */
LM_TEST(pack_lazy_fetch_failure_leaves_entries_of_another_fetch)
{
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;
	uint8_t buf[4];
	lm_pack_fetch_t f, g;

	build(&t, dir4, 4);
	LM_CHECK(open_lazy(&t, buffer, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(read_entry(&pack, 0, 0, 2, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f) && f.first == 0 && f.last == 3);
	/* d/b comes back wrong, fails its reader once, and is wanted again. */
	LM_CHECK(lm_pack_supply(&pack, 1, (const uint8_t *)"bbx", 3));
	LM_CHECK(read_entry(&pack, 1, 0, 3, buf) == LM_STORE_FAILED);
	LM_CHECK(read_entry(&pack, 1, 0, 3, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &g) && g.first == 1 && g.last == 1);
	/* The first fetch fails: d/b is the second fetch's now. */
	LM_CHECK(lm_pack_fetch_failed(&pack, &f));
	LM_CHECK(pack.state[1] == LM_PACK_FETCHING);
	LM_CHECK(pack.state[2] == LM_PACK_ABSENT && pack.state[3] == LM_PACK_ABSENT);
	LM_CHECK(lm_pack_supply(&pack, 1, data_of(&t, 2), 3));
	LM_CHECK(read_entry(&pack, 1, 0, 3, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "bbb", 3) == 0);
	/* A late report about a fetch that is over is refused. */
	LM_CHECK(!lm_pack_fetch_failed(&pack, &g));
	LM_CHECK(!lm_pack_fetch_failed(&pack, &f));
	/* d/c is read-ahead in a new fetch; a stale report naming it alone,
	 * though it is fetching, is not that fetch. */
	LM_CHECK(read_entry(&pack, 2, 0, 1, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f) && f.first == 2 && f.last == 3);
	g = (lm_pack_fetch_t){ .first = 3, .last = 3 };
	LM_CHECK(!lm_pack_fetch_failed(&pack, &g));
	LM_CHECK(pack.state[3] == LM_PACK_FETCHING);
}

/* The host may stage a response in the buffer itself. */
LM_TEST(pack_lazy_supply_from_the_buffer_itself)
{
	test_pack_t t;
	lm_pack_t pack;
	uint8_t buffer[BUF_MAX];
	uint32_t bad;
	uint8_t buf[4];
	lm_pack_fetch_t f;

	build(&t, dir4, 4);
	LM_CHECK(open_lazy(&t, buffer, &pack, &bad) == LM_PACK_OK);
	LM_CHECK(read_entry(&pack, 3, 0, 2, buf) == LM_STORE_PENDING);
	LM_CHECK(lm_pack_wanted(&pack, &f) && f.first == 3);
	memcpy(buffer + 6, "dd", 2);
	LM_CHECK(lm_pack_supply(&pack, 3, buffer + 6, 2));
	LM_CHECK(read_entry(&pack, 3, 0, 2, buf) == LM_STORE_BYTES);
	LM_CHECK(memcmp(buf, "dd", 2) == 0);
}

/* The pack of one file named name, opened: its result and the entry it blames. */
static lm_pack_error_t
open_one(const char *name, uint32_t *bad)
{
	const test_file_t one[] = {{name, 0, "x"}};
	test_pack_t t;
	lm_pack_t pack;

	build(&t, one, 1);
	return open_pack(&t, &pack, bad);
}

/* upload, download and user are the peer's mounts and the LOGIN home: no pack names them (6.1). */
LM_TEST(pack_refuses_a_reserved_first_component_ignoring_case)
{
	static const char *const reserved[] = {"upload/x", "Download/x", "USER/lispm.init", "user"};
	static const char *const served[] = {"uploads/x", "tree/user/x", "users", "downloadx/y", "tree/upload"};
	uint32_t bad;

	for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++) {
		LM_CHECK(open_one(reserved[i], &bad) == LM_PACK_RESERVED_NAME);
		LM_CHECK(bad == 0);
	}
	for (size_t i = 0; i < sizeof(served) / sizeof(served[0]); i++)
		LM_CHECK(open_one(served[i], &bad) == LM_PACK_OK);
	LM_CHECK(lm_store_name_reserved("UpLoAd", 6));
	LM_CHECK(!lm_store_name_reserved("up", 2));
}

/* A pack's name is the whole path, so the 8-component limit counts its first component. */
LM_TEST(pack_name_limits_count_the_whole_path)
{
	uint32_t bad;

	LM_CHECK(open_one("tree/a/b/c/d/e/f/g", &bad) == LM_PACK_OK);
	LM_CHECK(open_one("tree/a/b/c/d/e/f/g/h", &bad) == LM_PACK_BAD_NAME);
}
