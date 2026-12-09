/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The sites (docs/worlds.md 3.1, 3.3): what a band expects of its
 * network. A site names the machine, its host name (the label's pack
 * name) and Chaosnet address, the server the peer stands in for, and the
 * zone in whole hours west of GMT. The table is generated from
 * profiles/sites.json (lm/site_table.h).
 *
 * The type is opaque and the lookups below are the only way to a site,
 * so a site is always a row of that table: nothing outside it can supply
 * an address or a zone.
 */

#ifndef LM_SITE_H
#define LM_SITE_H

#include <stdint.h>

typedef struct lm_site lm_site_t;

/*
 * The site whose host name is the pack name chars[0..length), compared
 * with ASCII letters folded to one case and nothing else trimmed or
 * folded; NULL when none has it. chars may be NULL when length is 0.
 */
const lm_site_t *lm_site_find_pack_name(const uint8_t *chars, uint32_t length);

/* The site of that name (NUL-terminated, exact); NULL when none has it, or name is NULL. */
const lm_site_t *lm_site_find_name(const char *name);

/* The site whose host is at address; NULL when none is. */
const lm_site_t *lm_site_find_host_address(uint32_t address);

/* The site of a pack name no site has, MIT (worlds.md 3.3). */
const lm_site_t *lm_site_fallback(void);

const char *lm_site_name(const lm_site_t *site);
uint32_t lm_site_host_address(const lm_site_t *site);
uint32_t lm_site_server_address(const lm_site_t *site);
int32_t lm_site_zone(const lm_site_t *site); /* whole hours west of GMT, -12 to 12 */

#endif
