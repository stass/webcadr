/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The sites (docs/worlds.md 3.3, section 6): the three lookups, the
 * interface's power-on address from a label's pack name, and the peer's
 * configuration from the interface's address.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/cadr_chaos.h"
#include "lm/cadr_memory.h"
#include "lm/disk.h"
#include "lm/disk_layout.h"
#include "lm/peer.h"
#include "lm/site.h"
#include "lm_test.h"

#define FRAMES 4u

static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_chaos_t chaos;
static lm_disk_label_t label;

/* Whether the pack name of length bytes finds the site named want, or none when want is NULL. */
static bool
pack_name_finds(const char *name, size_t length, const char *want)
{
	const lm_site_t *site = lm_site_find_pack_name((const uint8_t *)name, (uint32_t)length);

	return want == NULL ? site == NULL : site != NULL && strcmp(lm_site_name(site), want) == 0;
}

/*
 * A label whose pack-name field holds the length bytes of name, the rest
 * NUL, with the field's trailing NULs dropped as lm_disk_read_label()
 * drops them.
 */
static const lm_disk_label_t *
label_named(const char *name, size_t length)
{
	uint32_t offset = LM_DISK_LABEL_PACK_NAME_WORD * LM_DISK_BYTES_PER_WORD;

	memset(&label, 0, sizeof label);
	memcpy(label.bytes + offset, name, length);
	while (length > 0 && name[length - 1] == '\0')
		length--;
	label.pack_name = (lm_disk_string_t){.offset = (uint16_t)offset, .length = (uint16_t)length};
	return &label;
}

/* The interface's address after power-on with lab and site. */
static uint32_t
power_on_address(const lm_disk_label_t *lab, const lm_site_t *site)
{
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	chaos.state.host_address = 0177777u;
	LM_CHECK(lm_cadr_chaos_init(&chaos, &memory, lab, site, &(lm_cadr_chaos_host_t){.transmit = NULL}));
	return chaos.state.host_address;
}

LM_TEST(site_pack_name_lookup_ignores_ascii_case_only)
{
	LM_CHECK(pack_name_finds("AMS-LISPM-1", 11, "AMS"));
	LM_CHECK(pack_name_finds("ams-lispm-1", 11, "AMS"));
	LM_CHECK(pack_name_finds("Mit-Lispm-1", 11, "MIT"));
	LM_CHECK(pack_name_finds("AMS-LISPM-2", 11, NULL));
	LM_CHECK(pack_name_finds("AMS-LISPM-1 ", 12, NULL));
	LM_CHECK(pack_name_finds("AMS-LISPM-", 10, NULL));
	LM_CHECK(pack_name_finds("AMS-LISPM-1\0", 12, NULL));
	LM_CHECK(pack_name_finds("", 0, NULL));
	LM_CHECK(lm_site_find_pack_name(NULL, 0) == NULL);
}

LM_TEST(site_name_and_host_address_lookups_find_their_site_or_none)
{
	const lm_site_t *ams = lm_site_find_host_address(04401u);
	const lm_site_t *mit = lm_site_find_name("MIT");

	LM_CHECK(ams != NULL && strcmp(lm_site_name(ams), "AMS") == 0);
	LM_CHECK(lm_site_find_name("AMS") == ams);
	LM_CHECK(mit != NULL && lm_site_find_host_address(03050u) == mit);
	LM_CHECK(lm_site_fallback() == mit);
	LM_CHECK(lm_site_host_address(mit) == 0x0628u && lm_site_server_address(mit) == 03060u);
	LM_CHECK(lm_site_zone(mit) == 5 && lm_site_zone(ams) == -1);
	/* The server's address is not a host's, and names are exact. */
	LM_CHECK(lm_site_find_host_address(04402u) == NULL);
	LM_CHECK(lm_site_find_host_address(04403u) == NULL);
	LM_CHECK(lm_site_find_host_address(0u) == NULL);
	LM_CHECK(lm_site_find_name("XYZ") == NULL);
	LM_CHECK(lm_site_find_name("ams") == NULL);
	LM_CHECK(lm_site_find_name("MITX") == NULL);
	LM_CHECK(lm_site_find_name("MI") == NULL);
	LM_CHECK(lm_site_find_name("") == NULL);
	LM_CHECK(lm_site_find_name(NULL) == NULL);
}

LM_TEST(site_power_on_takes_the_address_of_the_labels_pack_name)
{
	static const char unknown[33] = "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX";

	LM_CHECK(power_on_address(label_named("AMS-LISPM-1", 11), NULL) == 04401u);
	LM_CHECK(power_on_address(label_named("ams-lispm-1\0\0\0", 14), NULL) == 04401u);
	LM_CHECK(power_on_address(label_named("MIT-LISPM-1", 11), NULL) == 03050u);
	/* A pack name no site has gives MIT's address: 32 bytes, a space, a near miss, none. */
	LM_CHECK(power_on_address(label_named(unknown, 32), NULL) == 03050u);
	LM_CHECK(power_on_address(label_named("AMS-LISPM-1 ", 12), NULL) == 03050u);
	LM_CHECK(power_on_address(label_named("AMS-LISPM-2", 11), NULL) == 03050u);
	LM_CHECK(power_on_address(label_named("", 0), NULL) == 03050u);
}

LM_TEST(site_given_at_power_on_replaces_the_labels)
{
	LM_CHECK(power_on_address(label_named("AMS-LISPM-1", 11), lm_site_find_name("MIT")) == 03050u);
	LM_CHECK(power_on_address(label_named("MIT-LISPM-1", 11), lm_site_find_name("AMS")) == 04401u);
}

LM_TEST(site_peer_configuration_follows_the_interfaces_address)
{
	lm_peer_config_t config = {0};

	LM_CHECK(lm_peer_site_config(&config, 04401u) == lm_site_find_name("AMS"));
	LM_CHECK(config.guest_address == 04401u && config.address == 04403u && config.zone == -1);
	LM_CHECK(lm_peer_site_config(&config, 03050u) == lm_site_find_name("MIT"));
	LM_CHECK(config.guest_address == 03050u && config.address == 03060u && config.zone == 5);
}

LM_TEST(site_peer_configuration_fails_for_an_address_no_site_has)
{
	lm_peer_config_t config = {.address = 1, .guest_address = 2, .zone = 3};

	LM_CHECK(lm_peer_site_config(&config, 04402u) == NULL);
	LM_CHECK(lm_peer_site_config(&config, 03060u) == NULL);
	LM_CHECK(lm_peer_site_config(&config, 0200000u | 04401u) == NULL);
	LM_CHECK(lm_peer_site_config(NULL, 04401u) == NULL);
	LM_CHECK(config.address == 1 && config.guest_address == 2 && config.zone == 3);
}
