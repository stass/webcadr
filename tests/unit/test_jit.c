/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T1's emitter (docs/design-ucode-compiler.md 6, section 11's Framing and
 * Key rows): the module of a control store whose every word is declined,
 * its framing read back, the key section, determinism, the size bound,
 * and the routine that emits an operation call. A module is checked by
 * `wasm-tools validate` (WASM_TOOLS, default wasm-tools) run as a child
 * process, against WebAssembly 1.0 alone.
 */

#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "lm/cadr.h"
#include "lm/sha256.h"
#include "lm/t1_abi.h"
#include "lm_test.h"
#include "../../src/jit/jit.h"

extern char **environ;

#define CAPACITY (1u << 20)

/* A powered-on fetch source, its control store all zero. */
static lm_cadr_fetch_t *
fetch_new(void **storage)
{
	size_t align = lm_cadr_fetch_align();
	size_t size = (lm_cadr_fetch_size() + align - 1) / align * align;

	*storage = aligned_alloc(align, size);
	return *storage != NULL ? lm_cadr_fetch_init(*storage, size) : NULL;
}

/* Emits fetch's module into a new buffer; NULL unless the emitter said OK. */
static uint8_t *
emit(lm_cadr_fetch_t *fetch, size_t capacity, size_t *length)
{
	uint8_t *out = malloc(capacity > 0 ? capacity : 1);

	if (out == NULL || lm_jit_emit(fetch, out, capacity, length) != LM_JIT_OK) {
		free(out);
		return NULL;
	}
	return out;
}

/* Whether `wasm-tools validate` accepts bytes as WebAssembly 1.0. */
static bool
validates(const uint8_t *bytes, size_t length)
{
	const char *tool = getenv("WASM_TOOLS");
	const char *tmp = getenv("TMPDIR");
	char path[1024];
	int fd, status = -1;
	pid_t pid;
	bool written;

	if (snprintf(path, sizeof path, "%s/lm-jit-XXXXXX", tmp != NULL ? tmp : "/tmp") >= (int)sizeof path)
		return false;
	fd = mkstemp(path);
	if (fd < 0)
		return false;
	written = write(fd, bytes, length) == (ssize_t)length;
	close(fd);
	if (written) {
		char *argv[] = { (char *)(tool != NULL ? tool : "wasm-tools"), "validate",
		    "--features=-all,wasm1", path, NULL };

		if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) == 0)
			(void)waitpid(pid, &status, 0);
	}
	unlink(path);
	return written && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

static bool
read_u32(const uint8_t *bytes, size_t length, size_t *at, uint32_t *value)
{
	*value = 0;
	for (unsigned shift = 0; shift < 35 && *at < length; shift += 7) {
		uint8_t byte = bytes[(*at)++];

		*value |= (uint32_t)(byte & 0x7f) << shift;
		if (!(byte & 0x80))
			return true;
	}
	return false;
}

/*
 * The framing read back (6.1): the header, then sections in the order
 * custom, type, import, function, element, code, each length within the
 * module; key[] gets the custom section's payload
 * after its name, which must be lm.t1.key.
 */
static bool
framing(const uint8_t *m, size_t length, uint8_t key[LM_JIT_KEY_BYTES])
{
	static const uint8_t order[] = { 0, 1, 2, 3, 9, 10 };
	static const uint8_t header[8] = { 0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00 };
	size_t at = sizeof header;

	if (length < sizeof header || memcmp(m, header, sizeof header) != 0)
		return false;
	for (size_t i = 0; i < sizeof order; i++) {
		uint32_t size;
		size_t start;

		if (at >= length || m[at++] != order[i] || !read_u32(m, length, &at, &size) ||
		    size > length - at)
			return false;
		start = at;
		if (order[i] == 0) {
			uint32_t name;

			if (!read_u32(m, length, &at, &name) || name != strlen(LM_JIT_KEY_SECTION) ||
			    memcmp(m + at, LM_JIT_KEY_SECTION, name) != 0 ||
			    start + size - (at + name) != LM_JIT_KEY_BYTES)
				return false;
			memcpy(key, m + at + name, LM_JIT_KEY_BYTES);
		}
		at = start + size;
	}
	return at == length;
}

/* Whether needle occurs in the module. */
static bool
contains(const uint8_t *m, size_t length, const uint8_t *needle, size_t size)
{
	for (size_t i = 0; i + size <= length; i++)
		if (memcmp(m + i, needle, size) == 0)
			return true;
	return false;
}

LM_TEST(jit_compiles_no_word)
{
	static const uint64_t words[] = { 0, 1, UINT64_C(0x7fffffffffff), UINT64_C(0xffffffffffff),
	    UINT64_C(0x0000c0000000), UINT64_C(0x123456789abc) };

	for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
		LM_CHECK(!lm_jit_compiled(words[i]));
}

LM_TEST(jit_zero_control_store_emits_a_module_that_validates)
{
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0;
	uint8_t *m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;
	uint8_t key[LM_JIT_KEY_BYTES];

	LM_CHECK(m != NULL);
	if (m != NULL) {
		LM_CHECK(framing(m, length, key));
		LM_CHECK(validates(m, length));
	}
	free(m);
	free(storage);
}

LM_TEST(jit_key_section_holds_the_abi_version_then_the_control_store_digest)
{
	static const uint8_t version[LM_T1_ABI_VERSION_BYTES] = LM_T1_ABI_VERSION;
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	uint8_t digest[LM_SHA256_BYTES], key[LM_JIT_KEY_BYTES], zero_key[LM_JIT_KEY_BYTES];
	size_t length = 0;
	uint8_t *m;

	if (fetch == NULL) {
		LM_CHECK(fetch != NULL);
		return;
	}
	m = emit(fetch, CAPACITY, &length);
	LM_CHECK(m != NULL && framing(m, length, zero_key));
	free(m);

	lm_cadr_fetch_store(fetch, 01234, UINT64_C(0x123456789abc));
	(void)lm_cadr_fetch_digest(fetch, digest);
	m = emit(fetch, CAPACITY, &length);
	LM_CHECK(m != NULL && framing(m, length, key));
	LM_CHECK(memcmp(key, version, sizeof version) == 0);
	LM_CHECK(memcmp(key + sizeof version, digest, sizeof digest) == 0);
	LM_CHECK(memcmp(zero_key, version, sizeof version) == 0);
	LM_CHECK(memcmp(zero_key + sizeof version, digest, sizeof digest) != 0);
	free(m);
	free(storage);
}

LM_TEST(jit_two_emissions_of_one_control_store_are_identical)
{
	void *storage_a, *storage_b;
	lm_cadr_fetch_t *a = fetch_new(&storage_a);
	lm_cadr_fetch_t *b = fetch_new(&storage_b);
	size_t length_a = 0, length_b = 0;
	uint8_t *ma, *mb;

	if (a == NULL || b == NULL) {
		LM_CHECK(a != NULL && b != NULL);
		free(storage_a);
		free(storage_b);
		return;
	}
	for (uint32_t address = 0; address < LM_CADR_CONTROL_STORE_WORDS; address += 97) {
		lm_cadr_fetch_store(a, address, UINT64_C(0x9e3779b97f4a) * address & UINT64_C(0xffffffffffff));
		lm_cadr_fetch_store(b, address, UINT64_C(0x9e3779b97f4a) * address & UINT64_C(0xffffffffffff));
	}
	ma = emit(a, CAPACITY, &length_a);
	mb = emit(b, CAPACITY, &length_b);
	LM_CHECK(ma != NULL && mb != NULL && length_a == length_b && memcmp(ma, mb, length_a) == 0);
	free(ma);
	free(mb);
	free(storage_a);
	free(storage_b);
}

LM_TEST(jit_a_capacity_below_the_module_size_gives_too_large)
{
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0, refused = 1;
	uint8_t *m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;
	uint8_t *exact;
	static const size_t below[] = { 0, 1, 7, 8, 100, 16000 };

	LM_CHECK(m != NULL && length > LM_T1_SLOT_COUNT);
	if (m == NULL) {
		free(storage);
		return;
	}
	exact = emit(fetch, length, &refused);
	LM_CHECK(exact != NULL && refused == length && memcmp(exact, m, length) == 0);
	free(exact);
	for (size_t i = 0; i <= sizeof below / sizeof below[0]; i++) {
		size_t capacity = i < sizeof below / sizeof below[0] ? below[i] : length - 1;
		uint8_t *out = malloc(capacity + 1);

		refused = 1;
		LM_CHECK(out != NULL && lm_jit_emit(fetch, out, capacity, &refused) == LM_JIT_TOO_LARGE &&
		    refused == 0);
		free(out);
	}
	free(m);
	free(storage);
}

/* An argument and its signed LEB128, at the edges of each byte count. */
typedef struct leb {
	uint32_t value;
	uint8_t size;
	uint8_t bytes[5];
} leb_t;

static const leb_t lebs[] = {
	{ 0, 1, { 0x00 } }, { 63, 1, { 0x3f } }, { 64, 2, { 0xc0, 0x00 } },
	{ 0xffffffc0u, 1, { 0x40 } }, { 0xffffffbfu, 2, { 0xbf, 0x7f } }, { 0xffffffffu, 1, { 0x7f } },
	{ 0x7fffffffu, 5, { 0xff, 0xff, 0xff, 0xff, 0x07 } }, { 0x80000000u, 5, { 0x80, 0x80, 0x80, 0x80, 0x78 } },
	{ 8191, 2, { 0xff, 0x3f } },
};

/*
 * Operation op's call with three arguments of lebs: the working values,
 * each argument as an i32.const, the working values again and the load
 * of the vector's address, then the load of entry op.
 */
static size_t
call_prefix(uint32_t op, const leb_t *a[3], uint8_t *out)
{
	size_t n = 0;

	out[n++] = 0x20;
	out[n++] = 0x00;
	for (size_t i = 0; i < 3; i++) {
		out[n++] = 0x41;
		memcpy(out + n, a[i]->bytes, a[i]->size);
		n += a[i]->size;
	}
	out[n++] = 0x20;
	out[n++] = 0x00;
	out[n++] = 0x28;
	out[n++] = 0x02;
	out[n++] = LM_T1_WORKING_OPS_OFFSET;
	out[n++] = 0x28;
	out[n++] = 0x02;
	out[n++] = (uint8_t)(op * LM_T1_OP_ENTRY_BYTES);
	return n;
}

LM_TEST(jit_operation_call_module_validates_for_every_operation)
{
	static const uint8_t digest[LM_SHA256_BYTES] = { 1 };
	uint8_t *out = malloc(CAPACITY);
	uint8_t key[LM_JIT_KEY_BYTES];
	_Static_assert(LM_T1_WORKING_OPS_OFFSET < 0x80 && LM_T1_OPERATIONS * LM_T1_OP_ENTRY_BYTES < 0x80,
	    "the prefix's offsets are one-byte LEB128");

	for (uint32_t op = 0; out != NULL && op < LM_T1_OPERATIONS; op++) {
		const size_t count = sizeof lebs / sizeof lebs[0];
		const leb_t *a[3] = { &lebs[(3 * op) % count], &lebs[(3 * op + 1) % count], &lebs[(3 * op + 2) % count] };
		uint32_t arguments[3] = { a[0]->value, a[1]->value, a[2]->value };
		uint8_t prefix[40];
		size_t length = 0, size = call_prefix(op, a, prefix);

		LM_CHECK(lm_jit_emit_call_module(digest, op, arguments, out, CAPACITY, &length) == LM_JIT_OK);
		LM_CHECK(framing(out, length, key) && memcmp(key + LM_T1_ABI_VERSION_BYTES, digest,
		    sizeof digest) == 0);
		LM_CHECK(contains(out, length, prefix, size));
		LM_CHECK(validates(out, length));
	}
	LM_CHECK(out != NULL);
	free(out);
}

LM_TEST(jit_operation_call_module_refuses_an_operation_outside_the_table)
{
	static const uint8_t digest[LM_SHA256_BYTES] = { 0 };
	static const uint32_t arguments[3] = { 0, 0, 0 };
	uint8_t out[64];
	size_t length = 1;

	LM_CHECK(lm_jit_emit_call_module(digest, LM_T1_OPERATIONS, arguments, out, sizeof out, &length) ==
	    LM_JIT_INVALID);
	LM_CHECK(length == 0);
}

/* The validator the tests rely on accepts a module and rejects it broken. */
LM_TEST(jit_validator_accepts_a_module_and_rejects_it_truncated)
{
	void *storage;
	lm_cadr_fetch_t *fetch = fetch_new(&storage);
	size_t length = 0;
	uint8_t *m = fetch != NULL ? emit(fetch, CAPACITY, &length) : NULL;

	LM_CHECK(m != NULL && validates(m, length) && !validates(m, length - 1));
	free(m);
	free(storage);
}
