/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Fuzzes the observation reader (src/observe/observe.c; docs/inside-view.md
 * 3.4 and 13) over arbitrary guest contents at a boundary. The machine is
 * the unit test's rig (tests/unit/test_observe.c): the committed MCR1
 * control store, read once from tests/fixtures (run from the repository
 * root), PROM-disable in force and upc at the boundary DISPATCH. It is
 * built once and copied back, control store included, for each input,
 * which traps unless the boundary record is found. The input is a parts
 * byte, a capacity (u16), an absent-frame mask (u16), the Listing part's
 * selected address (u32), then segments, each
 * a target byte (mod 7: A memory, M memory, LC, the PDL buffer, map level
 * 1, map level 2, the 16 frames of physical memory), a first word (u16,
 * mod the target's size), a count byte and that many words (u32), as far
 * as the input and the target reach; the rest keep the rig's values. Seeds from
 * tests/fuzz/observe-seeds DIR. Traps on a record longer than the buffer
 * or than its own length field says, a byte past the record not cleared,
 * or any change to the machine, its memory or its fetch source.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/cadr_memory.h"
#include "lm/observe.h"

#define MCR1 "tests/fixtures/100/microload/mcr1.imem"
#define FRAMES 16u
#define BOUNDARY_UPC 0166u
#define CAPACITY_MAX 8192u

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static uint64_t fetch_storage[20000];
static uint64_t mcr1[LM_CADR_CONTROL_STORE_WORDS];
static uint32_t words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_t machine;
static lm_cadr_measure_t measure;
static uint8_t out[CAPACITY_MAX];
static lm_cadr_t machine_before;
static uint32_t words_before[FRAMES * LM_CADR_PAGE_WORDS];
static uint64_t fetch_before[20000];
static lm_cadr_t machine_rig;
static uint64_t fetch_rig[20000];

static void
read_mcr1(void)
{
	FILE *f = fopen(MCR1, "rb");
	uint8_t bytes[8];

	if (f == NULL)
		abort();
	for (size_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++) {
		uint64_t w = 0;

		if (fread(bytes, 1, sizeof(bytes), f) != sizeof(bytes))
			abort();
		for (unsigned b = 0; b < 8; b++)
			w |= (uint64_t)bytes[b] << (8u * b);
		mcr1[i] = w;
	}
	fclose(f);
}

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Builds the rig once and keeps a copy of it and of its fetch source. */
static void
build_rig(void)
{
	lm_cadr_fetch_t *fetch = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));

	read_mcr1();
	if (fetch == NULL || !lm_cadr_power_on(&machine, fetch, &measure, NULL, 0))
		abort();
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		lm_cadr_fetch_store(fetch, i, mcr1[i]);
	lm_cadr_fetch_load_mode(fetch, UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS, false);
	machine.upc = BOUNDARY_UPC;
	machine.pending = (lm_cadr_pending_t){.unpc = BOUNDARY_UPC + 1u};
	if (lm_cadr_fetch_lookup(fetch, NULL) == NULL)
		abort();
	machine_rig = machine;
	memcpy(fetch_rig, fetch_storage, sizeof(fetch_storage));
}

/* Writes the input's segments into the machine and physical memory. */
static void
fill_segments(const uint8_t *data, size_t size)
{
	struct {
		uint32_t *words;
		uint32_t n;
	} const targets[] = {
	    {machine.a_memory, LM_CADR_A_MEMORY_WORDS},
	    {machine.m_memory, LM_CADR_M_MEMORY_WORDS},
	    {&machine.lc, 1},
	    {machine.pdl, LM_CADR_PDL_BUFFER_WORDS},
	    {machine.map_1, LM_CADR_MAP_LEVEL_1_WORDS},
	    {machine.map_2, LM_CADR_MAP_LEVEL_2_WORDS},
	    {words, FRAMES * LM_CADR_PAGE_WORDS},
	};

	while (size >= 4) {
		uint32_t t = data[0] % (uint32_t)(sizeof(targets) / sizeof(targets[0]));
		uint32_t at = ((uint32_t)data[1] | (uint32_t)data[2] << 8) % targets[t].n;
		uint32_t count = data[3];

		data += 4;
		size -= 4;
		for (; count > 0 && size >= 4 && at < targets[t].n; count--, at++, data += 4, size -= 4)
			targets[t].words[at] = get32(data);
	}
}

int
LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 9)
		return 0;
	if (machine_rig.fetch == NULL)
		build_rig();
	machine = machine_rig;
	memcpy(fetch_storage, fetch_rig, sizeof(fetch_storage));
	if (lm_cadr_fetch_lookup(machine.fetch, NULL) == NULL)
		abort();

	uint32_t parts = data[0];
	size_t capacity = ((size_t)data[1] | (size_t)data[2] << 8) % (CAPACITY_MAX + 1u);
	uint32_t absent = (uint32_t)data[3] | (uint32_t)data[4] << 8;
	uint32_t selected = (uint32_t)data[5] | (uint32_t)data[6] << 8 | (uint32_t)data[7] << 16 | (uint32_t)data[8] << 24;

	data += 9;
	size -= 9;
	memset(words, 0, sizeof(words));
	if (!lm_cadr_memory_init(&memory, words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES))
		abort();
	fill_segments(data, size);
	for (uint32_t f = 0; f < FRAMES; f++)
		if (absent >> f & 1u)
			lm_cadr_physical_reset_frame(&memory.physical, f, false);

	machine_before = machine;
	memcpy(words_before, words, sizeof(words));
	memcpy(fetch_before, fetch_storage, sizeof(fetch_storage));
	memset(out, 0xa5, sizeof(out));

	size_t n = lm_observe(&machine, &memory.physical, parts, selected, out, capacity);

	if (n > capacity || (n > 0 && n != ((size_t)out[0] | (size_t)out[1] << 8 | (size_t)out[2] << 16)))
		abort();
	/* A refusal writes nothing; a record clears the rest of the buffer. */
	for (size_t i = n; i < capacity; i++)
		if (out[i] != (n == 0 ? 0xa5 : 0))
			abort();
	if (memcmp(&machine_before, &machine, sizeof(machine)) != 0 || memcmp(words_before, words, sizeof(words)) != 0 ||
	    memcmp(fetch_before, fetch_storage, sizeof(fetch_storage)) != 0)
		abort();
	return 0;
}
