/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The site table and its lookups (lm/site.h; docs/worlds.md 3.3). The
 * rows come from the generated X-macro, which tools/gen-sites has
 * checked: names of printable ASCII, host names of at most the label's
 * 32 characters and unique ignoring case, host addresses unique, every
 * address from 1 to 177777, each zone from -12 to 12, and a site MIT.
 */

#include "lm/site.h"

#include <stddef.h>

#include "lm/site_table.h"

/* A row; the server's name is the table's evidence, not used here. */
struct lm_site {
	const char *name;
	const char *host_name;
	uint32_t host_address;
	uint32_t server_address;
	int32_t zone;
};

#define SITE_ROW(name, host_name, host_address, server_name, server_address, zone) \
	{name, host_name, host_address, server_address, zone},

static const lm_site_t sites[] = {LM_SITES(SITE_ROW)};

#define SITE_COUNT (sizeof sites / sizeof sites[0])

_Static_assert(SITE_COUNT == LM_SITE_COUNT, "the table has LM_SITE_COUNT rows");
_Static_assert(LM_SITE_FALLBACK < LM_SITE_COUNT, "the fallback is a row of the table");

/* An ASCII letter in upper case; every other byte as it is. */
static uint8_t
upper(uint8_t c)
{
	return c >= 'a' && c <= 'z' ? (uint8_t)(c - ('a' - 'A')) : c;
}

const lm_site_t *
lm_site_find_pack_name(const uint8_t *chars, uint32_t length)
{
	for (size_t s = 0; s < SITE_COUNT; s++) {
		const char *host = sites[s].host_name;
		uint32_t i = 0;

		/* A host name has no NUL, so a pack name with one never matches past it. */
		while (i < length && host[i] != '\0' && upper(chars[i]) == upper((uint8_t)host[i]))
			i++;
		if (i == length && host[i] == '\0')
			return &sites[s];
	}
	return NULL;
}

const lm_site_t *
lm_site_find_name(const char *name)
{
	if (name == NULL)
		return NULL;
	/* strcmp by hand: the core builds freestanding, without string.h. */
	for (size_t s = 0; s < SITE_COUNT; s++) {
		const char *a = sites[s].name, *b = name;

		while (*a != '\0' && *a == *b) {
			a++;
			b++;
		}
		if (*a == *b)
			return &sites[s];
	}
	return NULL;
}

const lm_site_t *
lm_site_find_host_address(uint32_t address)
{
	for (size_t s = 0; s < SITE_COUNT; s++)
		if (sites[s].host_address == address)
			return &sites[s];
	return NULL;
}

const lm_site_t *
lm_site_fallback(void)
{
	return &sites[LM_SITE_FALLBACK];
}

const char *
lm_site_name(const lm_site_t *site)
{
	return site->name;
}

uint32_t
lm_site_host_address(const lm_site_t *site)
{
	return site->host_address;
}

uint32_t
lm_site_server_address(const lm_site_t *site)
{
	return site->server_address;
}

int32_t
lm_site_zone(const lm_site_t *site)
{
	return site->zone;
}
