/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The store's name rules, its name order and lookup
 * (docs/chaosnet-peer.md section 6.1).
 */

#include "lm/store.h"

/* A component that the name rules forbid: empty, "." or "..". */
static bool
component_forbidden(const char *start, size_t len)
{
	return len == 0 || (len == 1 && start[0] == '.') ||
	    (len == 2 && start[0] == '.' && start[1] == '.');
}

bool
lm_store_name_valid(const char *name, size_t len)
{
	if (len == 0 || len > LM_STORE_NAME_MAX)
		return false;

	size_t components = 0;
	size_t start = 0;

	for (size_t i = 0; i <= len; i++) {
		if (i < len && name[i] != '/') {
			unsigned char c = (unsigned char)name[i];
			if (c < 041 || c > 0176)
				return false;
			continue;
		}
		/* name[start, i) is a component. */
		if (component_forbidden(name + start, i - start) ||
		    ++components > LM_STORE_COMPONENTS_MAX)
			return false;
		start = i + 1;
	}
	return true;
}

static unsigned char
fold(char c)
{
	unsigned char u = (unsigned char)c;

	return u >= 'A' && u <= 'Z' ? (unsigned char)(u - 'A' + 'a') : u;
}

bool
lm_store_name_reserved(const char *name, size_t len)
{
	static const struct {
		const char *text;
		size_t len;
	} reserved[] = {{"upload", 6}, {"download", 8}, {"user", 4}};
	size_t first = 0;

	while (first < len && name[first] != '/')
		first++;
	for (size_t i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++)
		if (lm_store_name_compare(name, first, reserved[i].text, reserved[i].len) == 0)
			return true;
	return false;
}

int
lm_store_name_compare(const char *a, size_t alen, const char *b, size_t blen)
{
	size_t n = alen < blen ? alen : blen;

	for (size_t i = 0; i < n; i++) {
		unsigned char fa = fold(a[i]), fb = fold(b[i]);
		if (fa != fb)
			return fa < fb ? -1 : 1;
	}
	return alen < blen ? -1 : alen > blen ? 1 : 0;
}

/*
 * Copies name to buf without any '/' at its start and with every other
 * run of '/' collapsed to one, so a '/' at the end stays and leaves an
 * empty last component. Returns the length, or LM_STORE_NAME_MAX + 1 when
 * the result would be longer than the name rules allow.
 */
static size_t
collapse(const char *name, size_t len, char buf[LM_STORE_NAME_MAX])
{
	size_t n = 0;

	for (size_t i = 0; i < len; i++) {
		if (name[i] == '/' && (n == 0 || buf[n - 1] == '/'))
			continue;
		if (n == LM_STORE_NAME_MAX)
			return LM_STORE_NAME_MAX + 1u;
		buf[n++] = name[i];
	}
	return n;
}

size_t
lm_store_path(const char *name, size_t len, char buf[LM_STORE_NAME_MAX])
{
	size_t n = collapse(name, len, buf);

	return lm_store_name_valid(buf, n) ? n : 0;
}

int32_t
lm_store_find(const lm_store_t *store, const char *name, size_t len)
{
	char buf[LM_STORE_NAME_MAX];
	size_t n = lm_store_path(name, len, buf);

	if (n == 0)
		return -1;
	/* The table may grow between slices and has no order to rely on (section 6.1). */
	for (uint32_t i = 0; i < store->count; i++) {
		lm_store_entry_t e = store->entry(store, i);

		if (lm_store_name_compare(buf, n, e.name, e.name_len) == 0)
			return (int32_t)i;
	}
	return -1;
}

bool
lm_store_qfasl(const uint8_t *bytes, size_t length)
{
	/* 143150 and 71660 octal, each low byte first (section 5.4). */
	static const uint8_t check[4] = {0150, 0306, 0260, 0163};

	return length >= 4 && bytes[0] == check[0] && bytes[1] == check[1] && bytes[2] == check[2] &&
	       bytes[3] == check[3];
}
