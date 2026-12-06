/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The fetch source (machine contract section 11; engine 3.6). This file is
 * the only one that can reach the control store, the PROM, the mode
 * register and `due`. Every function here that changes what an address
 * fetches increments the generation (11.5); nothing else does. The
 * module also keeps the control store's digest and is the one way to a
 * microload's record (engine 3.6).
 *
 * The PROM-disable value fetches use is derived, never stored: mode bit 5,
 * complemented while `due` is set (11.2, 11.3). Between steps `due` is 1
 * exactly when the next fetch uses the complement of bit 5.
 */

#include <stdalign.h>

#include "lm/cadr.h"
#include "lm/t1_seed.h"
#include "microload_table.h"

#define CS_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)
#define MODE_MASK UINT32_C(0xff)
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)

_Static_assert(LM_CADR_F_JUMP_NEW_PC_SIZE == LM_CADR_CONTROL_STORE_INDEX_BITS,
               "a JUMP target addresses the whole control store");
_Static_assert(LM_CADR_PROM_WORDS <= LM_CADR_CONTROL_STORE_WORDS,
               "the PROM is no larger than the control store");

struct lm_cadr_fetch {
	uint64_t generation;
	uint32_t mode;
	bool prom_disable_due;
	uint64_t control_store[LM_CADR_CONTROL_STORE_WORDS];
	uint64_t prom[LM_CADR_PROM_WORDS];

	/*
	 * The control-store digest, valid while digest_generation equals the
	 * generation. Init sets it 0, which no generation after init equals:
	 * init powers the source on, which increments the generation. record
	 * is the lookup's answer for that digest, found when it is computed.
	 */
	uint64_t digest_generation;
	uint8_t digest[LM_SHA256_BYTES];
	const lm_cadr_microload_t *record;

	/*
	 * T1's module (design-ucode-compiler 3.3, 7), this host's and not the
	 * machine's: init clears it, and power-on and a state load leave it.
	 * claimed: the one claim, for claim_digest, was granted. enter: the
	 * offer, NULL until made. claim_matches: claim_digest equals digest,
	 * evaluated at the offer and whenever the digest is computed, so it is
	 * the comparison of condition 3 kept with the digest, as record is.
	 */
	bool claimed;
	uint8_t claim_digest[LM_SHA256_BYTES];
	lm_cadr_code_t *enter;
	bool claim_matches;
};

static bool
same_digest(const uint8_t *a, const uint8_t *b)
{
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

/* The record of the generated table whose key is digest, or NULL. */
static const lm_cadr_microload_t *
find_record(const uint8_t digest[LM_SHA256_BYTES])
{
	for (size_t i = 0; i < sizeof microloads / sizeof microloads[0]; i++)
		if (same_digest(microloads[i].digest, digest))
			return &microloads[i];
	return NULL;
}

/* The PROM-disable value the next fetch uses (11.2). */
static bool
prom_disable(const lm_cadr_fetch_t *fetch)
{
	return ((fetch->mode & PROM_DISABLE) != 0) != fetch->prom_disable_due;
}

size_t
lm_cadr_fetch_size(void)
{
	return sizeof(struct lm_cadr_fetch);
}

size_t
lm_cadr_fetch_align(void)
{
	return alignof(struct lm_cadr_fetch);
}

lm_cadr_fetch_t *
lm_cadr_fetch_init(void *storage, size_t size)
{
	if (storage == NULL || size < sizeof(struct lm_cadr_fetch) ||
	    (uintptr_t)storage % alignof(struct lm_cadr_fetch) != 0)
		return NULL;

	lm_cadr_fetch_t *fetch = storage;

	fetch->generation = 0;
	fetch->digest_generation = 0;
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		fetch->digest[i] = fetch->claim_digest[i] = 0;
	fetch->record = NULL;
	fetch->claimed = false;
	fetch->enter = NULL;
	fetch->claim_matches = false;
	lm_cadr_fetch_power_on(fetch);
	return fetch;
}

void
lm_cadr_fetch_power_on(lm_cadr_fetch_t *fetch)
{
	for (size_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		fetch->control_store[i] = 0;
	for (size_t i = 0; i < LM_CADR_PROM_WORDS; i++)
		fetch->prom[i] = 0;
	fetch->mode = 0;
	fetch->prom_disable_due = false;
	fetch->generation++;
}

void
lm_cadr_fetch_reset(lm_cadr_fetch_t *fetch)
{
	/* With mode 0, `due` set means the next fetch uses PROM-disable 1. */
	fetch->prom_disable_due = prom_disable(fetch);
	fetch->mode = 0;
}

uint64_t
lm_cadr_fetch_generation(const lm_cadr_fetch_t *fetch)
{
	return fetch->generation;
}

/*
 * While PROM-disable is clear the PROM stands in for every address, an
 * address past its last word reading 0 (cadr.dl prom_geometry, default).
 */
uint64_t
lm_cadr_fetch_word(const lm_cadr_fetch_t *fetch, uint32_t upc)
{
	uint32_t address = upc & CS_MASK;

	if (prom_disable(fetch))
		return fetch->control_store[address];
	return address < LM_CADR_PROM_WORDS ? fetch->prom[address] : 0;
}

uint64_t
lm_cadr_fetch_control_word(const lm_cadr_fetch_t *fetch, uint32_t address)
{
	return fetch->control_store[address & CS_MASK];
}

void
lm_cadr_fetch_store(lm_cadr_fetch_t *fetch, uint32_t address, uint64_t word)
{
	fetch->control_store[address & CS_MASK] = word & LM_CADR_WORD48_MASK;
	fetch->generation++;
}

bool
lm_cadr_fetch_load_prom(lm_cadr_fetch_t *fetch, const uint64_t *words, size_t count)
{
	if (count > LM_CADR_PROM_WORDS || (count > 0 && words == NULL))
		return false;
	for (size_t i = 0; i < LM_CADR_PROM_WORDS; i++)
		fetch->prom[i] = i < count ? words[i] & LM_CADR_WORD48_MASK : 0;
	fetch->generation++;
	return true;
}

uint32_t
lm_cadr_fetch_mode(const lm_cadr_fetch_t *fetch)
{
	return fetch->mode;
}

void
lm_cadr_fetch_write_mode(lm_cadr_fetch_t *fetch, uint32_t value)
{
	fetch->mode = value & MODE_MASK;
}

bool
lm_cadr_fetch_prom_disable_due(const lm_cadr_fetch_t *fetch)
{
	return fetch->prom_disable_due;
}

/* The source of the next fetch: the PROM unless PROM-disable is in force. */
bool
lm_cadr_fetch_from_prom(const lm_cadr_fetch_t *fetch)
{
	return !prom_disable(fetch);
}

/*
 * One assignment completes a change due from the step before and makes
 * due the change this step's write made (11.3 rule 1).
 */
void
lm_cadr_fetch_end_step(lm_cadr_fetch_t *fetch, uint32_t mode_at_start)
{
	bool was_due = fetch->prom_disable_due;

	fetch->prom_disable_due = ((fetch->mode ^ mode_at_start) & PROM_DISABLE) != 0;
	if (was_due)
		fetch->generation++;
}

void
lm_cadr_fetch_load_mode(lm_cadr_fetch_t *fetch, uint32_t mode, bool prom_disable_due)
{
	fetch->mode = mode & MODE_MASK;
	fetch->prom_disable_due = prom_disable_due;
	fetch->generation++;
}

bool
lm_cadr_fetch_digest(lm_cadr_fetch_t *fetch, uint8_t digest[LM_SHA256_BYTES])
{
	bool compute = fetch->digest_generation != fetch->generation;

	if (compute) {
		lm_sha256_t ctx;
		uint8_t bytes[8];

		lm_sha256_init(&ctx);
		for (size_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++) {
			for (size_t b = 0; b < sizeof(bytes); b++)
				bytes[b] = (uint8_t)(fetch->control_store[i] >> (8 * b));
			lm_sha256_update(&ctx, bytes, sizeof(bytes));
		}
		lm_sha256_final(&ctx, fetch->digest);
		fetch->digest_generation = fetch->generation;
		fetch->record = find_record(fetch->digest);
		fetch->claim_matches = fetch->claimed && same_digest(fetch->digest, fetch->claim_digest);
	}
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		digest[i] = fetch->digest[i];
	return compute;
}

const lm_cadr_microload_t *
lm_cadr_fetch_lookup(lm_cadr_fetch_t *fetch, bool *computed)
{
	bool fresh = false;
	const lm_cadr_microload_t *found = NULL;

	if (prom_disable(fetch)) {
		if (fetch->digest_generation != fetch->generation) {
			uint8_t digest[LM_SHA256_BYTES];

			fresh = lm_cadr_fetch_digest(fetch, digest);
		}
		found = fetch->record;
	}
	if (computed != NULL)
		*computed = fresh;
	return found;
}

const lm_cadr_microload_t *
lm_cadr_fetch_held(const lm_cadr_fetch_t *fetch)
{
	return prom_disable(fetch) && fetch->digest_generation == fetch->generation ? fetch->record : NULL;
}

bool
lm_cadr_fetch_claim(lm_cadr_fetch_t *fetch, const uint8_t digest[LM_SHA256_BYTES])
{
	if (fetch->claimed && !LM_T1_SEED(CLAIM_TWICE))
		return false;
	for (size_t i = 0; i < LM_SHA256_BYTES; i++)
		fetch->claim_digest[i] = digest[i];
	fetch->claimed = true;
	return true;
}

/* An offer made after a lookup computed the digest takes effect at once (3.3). */
bool
lm_cadr_fetch_offer(lm_cadr_fetch_t *fetch, lm_cadr_code_t *enter)
{
	if (!fetch->claimed || enter == NULL)
		return false;
	fetch->enter = enter;
	if (!LM_T1_SEED(OFFER_DEFERS_COMPARISON))
		fetch->claim_matches = same_digest(fetch->digest, fetch->claim_digest);
	return true;
}

/*
 * Conditions 2 and 4 are read from the state at each call: a mode-register
 * write changes condition 4 without moving the generation, and the funnel
 * of the operations depends on seeing it.
 */
lm_cadr_code_t *
lm_cadr_fetch_code(const lm_cadr_fetch_t *fetch)
{
	if (fetch->enter == NULL ||
	    (fetch->digest_generation != fetch->generation && !LM_T1_SEED(CODE_IGNORES_GENERATION)) ||
	    (!fetch->claim_matches && !LM_T1_SEED(CODE_IGNORES_DIGEST)) ||
	    ((fetch->mode & PROM_DISABLE) == 0 && !LM_T1_SEED(CODE_KEEPS_PROM_DISABLE)) ||
	    (fetch->prom_disable_due && !LM_T1_SEED(CODE_IGNORES_PROM_DISABLE_DUE)))
		return NULL;
	return fetch->enter;
}
