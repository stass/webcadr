/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The fetch source (docs/microcode-engine.md 3.6). This file is the only
 * one that can reach the control store, the PROM, the mode register and
 * dispatch memory. Every function here that changes what an address
 * fetches (the control store, the PROM or PROM-disable) increments the
 * generation; nothing else does.
 */

#include <stdalign.h>

#include "lm/cadr.h"

#define CS_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)
#define DMEM_MASK LM_CADR_INDEX_MASK(LM_CADR_DISPATCH_MEMORY_INDEX_BITS)
/* The bits a dispatch word keeps: R, P, N and the target, below parity. */
#define DMEM_DATA_MASK LM_CADR_INDEX_MASK(LM_CADR_DMEM_PARITY_POS)
#define MODE_MASK UINT32_C(0xff)
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)

_Static_assert(LM_CADR_F_JUMP_NEW_PC_SIZE == LM_CADR_CONTROL_STORE_INDEX_BITS,
               "a JUMP target addresses the whole control store");
_Static_assert(LM_CADR_DMEM_TARGET_SIZE == LM_CADR_CONTROL_STORE_INDEX_BITS,
               "a dispatch target addresses the whole control store");
_Static_assert(LM_CADR_F_DISPATCH_ADDRESS_SIZE == LM_CADR_DISPATCH_MEMORY_INDEX_BITS,
               "a dispatch address addresses the whole dispatch memory");
_Static_assert(LM_CADR_PROM_WORDS <= LM_CADR_CONTROL_STORE_WORDS,
               "the PROM is no larger than the control store");

struct lm_cadr_fetch {
	uint64_t generation;
	uint32_t mode;
	uint64_t control_store[LM_CADR_CONTROL_STORE_WORDS];
	uint64_t prom[LM_CADR_PROM_WORDS];
	uint32_t dispatch[LM_CADR_DISPATCH_MEMORY_WORDS];
};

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
	for (size_t i = 0; i < LM_CADR_DISPATCH_MEMORY_WORDS; i++)
		fetch->dispatch[i] = 0;
	fetch->mode = 0;
	fetch->generation++;
}

void
lm_cadr_fetch_reset(lm_cadr_fetch_t *fetch)
{
	fetch->mode = 0;
	fetch->generation++;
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

	if (fetch->mode & PROM_DISABLE)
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
	uint32_t mode = value & MODE_MASK;

	if ((mode ^ fetch->mode) & PROM_DISABLE)
		fetch->generation++;
	fetch->mode = mode;
}

uint32_t
lm_cadr_dispatch_read(const lm_cadr_fetch_t *fetch, uint32_t address)
{
	return fetch->dispatch[address & DMEM_MASK];
}

void
lm_cadr_dispatch_store(lm_cadr_fetch_t *fetch, uint32_t address, uint32_t value)
{
	fetch->dispatch[address & DMEM_MASK] = value & DMEM_DATA_MASK;
}
