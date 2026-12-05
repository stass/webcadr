/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * A T1 module read back, for the emitter's tests and its fuzz target
 * (docs/design-ucode-compiler.md 6.1, section 10): the framing, the
 * element segment's slots and `wasm-tools validate` (WASM_TOOLS, default
 * wasm-tools) run as a child process against WebAssembly 1.0 alone.
 * Every read is bounded by the module's length.
 */

#ifndef LM_TESTS_JIT_MODULE_H
#define LM_TESTS_JIT_MODULE_H

#include <errno.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "lm/cadr.h"
#include "lm/t1_abi.h"
#include "../../src/jit/jit.h"

extern char **environ;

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

		/* libFuzzer's timer signals interrupt waitpid; retry so the
		 * file is not unlinked while the validator still reads it. */
		if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) == 0)
			while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
				;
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
			    at > start + size || name > start + size - at || memcmp(m + at, LM_JIT_KEY_SECTION, name) != 0 ||
			    start + size - (at + name) != LM_JIT_KEY_BYTES)
				return false;
			memcpy(key, m + at + name, LM_JIT_KEY_BYTES);
		}
		at = start + size;
	}
	return at == length;
}

/* Section `id`'s payload: *at its start and *size its length; false when absent. */
static bool
find_section(const uint8_t *m, size_t length, uint8_t id, size_t *at, uint32_t *size)
{
	for (*at = 8; *at < length;) {
		uint8_t found = m[(*at)++];

		if (!read_u32(m, length, at, size) || *size > length - *at)
			return false;
		if (found == id)
			return true;
		*at += *size;
	}
	return false;
}

/* The function section's count, or 0. */
static uint32_t
function_count(const uint8_t *m, size_t length)
{
	size_t at;
	uint32_t size, count = 0;

	return find_section(m, length, 3, &at, &size) && read_u32(m, length, &at, &count) ? count : 0;
}

/*
 * The element segment's function index for each control-store address,
 * every entry within the element section, which must end after the last.
 */
static bool
read_slots(const uint8_t *m, size_t length, uint32_t slot[LM_CADR_CONTROL_STORE_WORDS])
{
	static const uint8_t prefix[] = { 1, 0, 0x41, LM_T1_SLOT_BASE, 0x0b };
	size_t at, end;
	uint32_t size, count;
	_Static_assert(LM_T1_SLOT_BASE < 0x40, "the offset is a one-byte LEB128");

	if (!find_section(m, length, 9, &at, &size) || size < sizeof prefix ||
	    memcmp(m + at, prefix, sizeof prefix) != 0)
		return false;
	end = at + size;
	at += sizeof prefix;
	if (!read_u32(m, end, &at, &count) || count != LM_CADR_CONTROL_STORE_WORDS)
		return false;
	for (uint32_t a = 0; a < LM_CADR_CONTROL_STORE_WORDS; a++)
		if (!read_u32(m, end, &at, &slot[a]))
			return false;
	return at == end;
}

/*
 * Section 10's in-process check: the framing, and 16,384 element entries
 * each naming a function the module defines.
 */
static bool
well_formed(const uint8_t *m, size_t length)
{
	static uint32_t slot[LM_CADR_CONTROL_STORE_WORDS];
	uint8_t key[LM_JIT_KEY_BYTES];
	uint32_t functions;

	if (!framing(m, length, key) || !read_slots(m, length, slot))
		return false;
	functions = function_count(m, length);
	for (uint32_t a = 0; a < LM_CADR_CONTROL_STORE_WORDS; a++)
		if (slot[a] >= functions)
			return false;
	return true;
}

#endif /* LM_TESTS_JIT_MODULE_H */
