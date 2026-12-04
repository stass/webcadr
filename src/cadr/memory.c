/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The map and the memory cycle (docs/machine-contract.md 8.1-8.6,
 * 8.9-8.10), the interrupt request and the bus reset (10.4, 10.5), and
 * the callback that answers the step's requests (lm/cadr_bus.h). The bus
 * access a granted cycle reaches is src/cadr/bus.c.
 */

#include "lm/cadr_memory.h"

#define BIT(value, pos) (((value) >> (pos)) & 1u)
#define FIELD(value, name) \
	(((value) >> LM_CADR_##name##_POS) & LM_CADR_FIELD_MASK(LM_CADR_##name##_SIZE))

/*
 * Address bits 23-13 index level 1; bits 12-8, the page's offset in the
 * block of 32 pages a level-1 entry names, complete the level-2 index (8.2).
 */
#define L1_INDEX_POS 13
#define BLOCK_OFFSET_POS 8
#define BLOCK_OFFSET_BITS (LM_CADR_MAP_LEVEL_2_INDEX_BITS - LM_CADR_MAP_LEVEL_1_WORD_BITS)

/*
 * The pages a cycle takes to A memory and to the TV memory (8.6;
 * cadr.json bus_address_space xbus_memory_top, bus_access tv_page_rule):
 * A memory is the last four pages of Xbus memory, 35774-35777.
 */
#define A_ALIAS_LAST_PAGE (LM_CADR_ADDR_XBUS_MEMORY_TOP_LAST / LM_CADR_PAGE_WORDS)
#define A_ALIAS_FIRST_PAGE (A_ALIAS_LAST_PAGE + 1u - LM_CADR_A_MEMORY_WORDS / LM_CADR_PAGE_WORDS)
#define TV_PAGE 036000u
#define TV_OFFSET_MASK (LM_CADR_XBUS_TV_MEMORY_LAST - LM_CADR_XBUS_TV_MEMORY_FIRST)
#define PAGE_OFFSET_MASK (LM_CADR_PAGE_WORDS - 1u)

_Static_assert(L1_INDEX_POS + LM_CADR_MAP_LEVEL_1_INDEX_BITS == 24,
               "level 1 is indexed by address bits 23-13");
_Static_assert(BLOCK_OFFSET_POS + BLOCK_OFFSET_BITS == L1_INDEX_POS,
               "the block offset is address bits 12-8");
_Static_assert(A_ALIAS_FIRST_PAGE == 035774u && A_ALIAS_LAST_PAGE == 035777u,
               "A memory is reached through pages 35774-35777");
_Static_assert(TV_OFFSET_MASK == 077777u, "the TV page reaches the TV memory by VMA bits 14-0");
_Static_assert(LM_CADR_MAPWRITE_LEVEL_2_DATA_SIZE == LM_CADR_MAP_LEVEL_2_WORD_BITS &&
                   LM_CADR_MAPWRITE_LEVEL_1_DATA_SIZE == LM_CADR_MAP_LEVEL_1_WORD_BITS,
               "a map write's data fields are as wide as the map entries");

/* The level-1 entry for address. */
static uint32_t *
level_1(lm_cadr_t *m, uint32_t address)
{
	return lm_cadr_map_1(m, address >> L1_INDEX_POS);
}

/* The level-2 entry for address in the block the level-1 entry l1 names. */
static uint32_t *
level_2(lm_cadr_t *m, uint32_t l1, uint32_t address)
{
	uint32_t block_offset = (address >> BLOCK_OFFSET_POS) & LM_CADR_FIELD_MASK(BLOCK_OFFSET_BITS);

	return lm_cadr_map_2(m, (l1 << BLOCK_OFFSET_BITS) | block_offset);
}

lm_cadr_map_entry_t
lm_cadr_map_lookup(lm_cadr_t *m, uint32_t address)
{
	uint32_t l1 = *level_1(m, address) & LM_CADR_FIELD_MASK(LM_CADR_MAP_LEVEL_1_WORD_BITS);
	uint32_t l2 = *level_2(m, l1, address) & LM_CADR_FIELD_MASK(LM_CADR_MAP_LEVEL_2_WORD_BITS);

	return (lm_cadr_map_entry_t){.l1 = l1, .l2 = l2};
}

/*
 * The map write (8.9): MD gives the address, VMA the enables and the data.
 * Level 1 is written first, so with both enables set the level-2 write is
 * indexed by the level-1 entry just written.
 */
static void
map_write(lm_cadr_t *m)
{
	uint32_t vma = m->vma;

	if (FIELD(vma, MAPWRITE_LEVEL_1_ENABLE) != 0)
		*level_1(m, m->md) = FIELD(vma, MAPWRITE_LEVEL_1_DATA);
	if (FIELD(vma, MAPWRITE_LEVEL_2_ENABLE) != 0)
		*level_2(m, lm_cadr_map_lookup(m, m->md).l1, m->md) = FIELD(vma, MAPWRITE_LEVEL_2_DATA);
}

/* Source 9 (8.10): bits 31 and 30 are the entry's own refusals, not the last cycle's. */
static uint32_t
map_data(lm_cadr_t *m)
{
	lm_cadr_map_entry_t entry = lm_cadr_map_lookup(m, m->md);
	uint32_t no_write = BIT(entry.l2, LM_CADR_L2_WRITE_PERMISSION_POS) ^ 1u;
	uint32_t no_access = BIT(entry.l2, LM_CADR_L2_ACCESS_PERMISSION_POS) ^ 1u;

	return no_write << LM_CADR_MAPDATA_WRITE_FAULT_POS |
	       no_access << LM_CADR_MAPDATA_ACCESS_FAULT_POS | 1u << LM_CADR_MAPDATA_BIT_29_POS |
	       entry.l1 << LM_CADR_MAPDATA_LEVEL_1_ENTRY_POS |
	       entry.l2 << LM_CADR_MAPDATA_LEVEL_2_ENTRY_POS;
}

/* Where a granted cycle goes (8.6): the A-memory alias, the TV page, or the bus. */
static lm_cadr_bus_result_t
granted_access(lm_cadr_t *m, lm_cadr_memory_t *memory, uint32_t page, bool write,
               uint32_t *word, lm_cadr_access_t *access)
{
	uint32_t physical;

	if (page >= A_ALIAS_FIRST_PAGE && page <= A_ALIAS_LAST_PAGE) {
		uint32_t *a = lm_cadr_a(m, (page - A_ALIAS_FIRST_PAGE) * LM_CADR_PAGE_WORDS +
		                               (m->vma & PAGE_OFFSET_MASK));

		if (write)
			*a = m->md;
		else
			*word = *a;
		return LM_CADR_BUS_OK;
	}
	if (page == TV_PAGE)
		physical = LM_CADR_XBUS_TV_MEMORY_FIRST + (m->vma & TV_OFFSET_MASK);
	else
		physical = page * LM_CADR_PAGE_WORDS + (m->vma & PAGE_OFFSET_MASK);
	if (write)
		return lm_cadr_memory_write(m, memory, physical, m->md, access);
	return lm_cadr_memory_read(m, memory, physical, word, access);
}

/*
 * Starts a cycle at VMA (8.3): maps it, writes the page-fault flag, and
 * routes a granted cycle. A read's word, 0 when refused, goes to *word
 * for the step to put in flight.
 */
static lm_cadr_bus_result_t
cycle_start(lm_cadr_t *m, lm_cadr_memory_t *memory, bool write, uint32_t *word,
            lm_cadr_access_t *access)
{
	lm_cadr_map_entry_t entry = lm_cadr_map_lookup(m, m->vma);
	bool granted = BIT(entry.l2, LM_CADR_L2_ACCESS_PERMISSION_POS) != 0 &&
	               (!write || BIT(entry.l2, LM_CADR_L2_WRITE_PERMISSION_POS) != 0);

	*word = 0;
	m->page_fault = !granted;
	if (!granted)
		return LM_CADR_BUS_OK;
	return granted_access(m, memory, FIELD(entry.l2, L2_PHYSICAL_PAGE), write, word, access);
}

static lm_cadr_bus_result_t
memory_call(void *context, lm_cadr_t *m, lm_cadr_request_t request, uint32_t *value,
            lm_cadr_access_t *access)
{
	lm_cadr_memory_t *memory = context;

	switch (request) {
	case LM_CADR_REQUEST_READ:
		return cycle_start(m, memory, false, value, access);
	case LM_CADR_REQUEST_WRITE: {
		uint32_t unused;

		return cycle_start(m, memory, true, &unused, access);
	}
	case LM_CADR_REQUEST_MAP_WRITE:
		map_write(m);
		return LM_CADR_BUS_OK;
	case LM_CADR_REQUEST_MAP_DATA:
		*value = map_data(m);
		return LM_CADR_BUS_OK;
	case LM_CADR_REQUEST_MAP_LEVEL_2:
		*value = lm_cadr_map_lookup(m, m->md).l2;
		return LM_CADR_BUS_OK;
	case LM_CADR_REQUEST_INTERRUPT:
		*value = (memory->interrupt_status &
		          (LM_CADR_INTERRUPT_XBUS | LM_CADR_INTERRUPT_UNIBUS)) != 0;
		return LM_CADR_BUS_OK;
	case LM_CADR_REQUEST_BUS_RESET:
		/*
		 * 10.5: the bus interface's error status is cleared and its
		 * interrupt status kept; every other device keeps its state.
		 */
		memory->error_status = 0;
		return LM_CADR_BUS_OK;
	case LM_CADR_REQUEST_NONE:
		return LM_CADR_BUS_OK;
	}
	return LM_CADR_BUS_FAULT; /* a request this side does not know */
}

lm_cadr_bus_t
lm_cadr_memory_bus(lm_cadr_memory_t *memory)
{
	return (lm_cadr_bus_t){.call = memory_call, .context = memory};
}
