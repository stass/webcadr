/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The fetch source (machine contract section 11; engine 3.6). This file is
 * the only one that can reach the control store, the PROM, the mode
 * register and `due`. Every function here that changes what an address
 * fetches increments the generation (11.5); nothing else does.
 *
 * The PROM-disable value fetches use is derived, never stored: mode bit 5,
 * complemented while `due` is set (11.2, 11.3). Between steps `due` is 1
 * exactly when the next fetch uses the complement of bit 5.
 */

#include <stdalign.h>

#include "lm/cadr.h"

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
};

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
 * address past its last word reading 0 (cadr.json prom_geometry, default).
 */
uint64_t
lm_cadr_fetch_word(const lm_cadr_fetch_t *fetch, uint32_t upc)
{
	uint32_t address = upc & CS_MASK;

	if (prom_disable(fetch))
		return fetch->control_store[address];
	return address < LM_CADR_PROM_WORDS ? fetch->prom[address] : 0;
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
