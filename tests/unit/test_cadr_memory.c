/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The memory side (docs/machine-contract.md section 8, 10.4-10.5),
 * reached as the step reaches it, through the callback of lm/cadr_bus.h:
 * the map and its write, source 9, the cycle, the A-memory and TV pages,
 * the bus access with its nonexistent, unclaimed, undecoded and stopping
 * addresses, the diagnostic interface, the interrupt request, the bus
 * reset, and the physical-memory routines a disk transfer uses.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/cadr_bus.h"
#include "lm/cadr_memory.h"
#include "lm_test.h"

#define FRAMES 16u
#define ACCESS (UINT32_C(1) << 23)
#define WRITE (UINT32_C(1) << 22)
#define XBUS_UNCLAIMED 017377400u /* the PROM's parity-fix word */
#define UNIBUS(address) (LM_CADR_ADDR_UNIBUS_FIRST + (address) / 2u)

static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_bus_t bus;

/* A device that records its last access and answers with result and answer. */
typedef struct recorder {
	unsigned calls;
	uint32_t address;
	lm_cadr_cycle_t kind;
	uint32_t written;
	uint32_t answer;
	lm_cadr_device_result_t result;
	uint32_t detail;
	unsigned resets;
	lm_cadr_reset_t reset_kind;
	bool xbus; /* the Xbus level the device reports */
} recorder_t;

static bool
record_xbus(const void *context)
{
	return ((const recorder_t *)context)->xbus;
}

static void
record_reset(void *context, lm_cadr_reset_t kind)
{
	recorder_t *r = context;

	r->resets++;
	r->reset_kind = kind;
}

static lm_cadr_device_result_t
record(void *context, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value, lm_cadr_access_t *access)
{
	recorder_t *r = context;

	r->calls++;
	if (r->result != LM_CADR_DEVICE_OK) {
		/* A word left behind, which the bus must not hand the guest. */
		if (kind == LM_CADR_CYCLE_READ)
			*value = r->answer;
		access->detail = r->detail;
		return r->result;
	}
	r->address = address;
	r->kind = kind;
	if (kind == LM_CADR_CYCLE_WRITE)
		r->written = *value;
	else
		*value = r->answer;
	return LM_CADR_DEVICE_OK;
}

static void
attach_everywhere(recorder_t *r)
{
	for (unsigned d = 0; d < LM_CADR_DEVICE_COUNT; d++)
		LM_CHECK(lm_cadr_memory_attach(&memory, (lm_cadr_device_t)d, record, record_reset, NULL, NULL, r));
}

static lm_cadr_t *
fresh_machine(void)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	lm_cadr_fetch_power_on(fetch_source);
	lm_cadr_init(&machine, fetch_source);
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	bus = lm_cadr_memory_bus(&memory);
	return &machine;
}

/* One request as the step makes it: *value 0 and the access zeroed. */
static lm_cadr_bus_result_t
request(lm_cadr_t *m, lm_cadr_request_t req, uint32_t *value, lm_cadr_access_t *access)
{
	*value = 0;
	*access = (lm_cadr_access_t){0};
	return bus.call(bus.context, m, req, value, access);
}

/* A cycle at vma; a read's word goes to *word. */
static lm_cadr_bus_result_t
cycle(lm_cadr_t *m, uint32_t vma, lm_cadr_request_t req, uint32_t *word)
{
	uint32_t value;
	lm_cadr_access_t access;
	lm_cadr_bus_result_t result;

	m->vma = vma;
	result = request(m, req, &value, &access);
	if (word != NULL)
		*word = value;
	return result;
}

/* Maps the page of virtual address v to level-2 entry l2 through level-1 entry l1. */
static void
map_page(lm_cadr_t *m, uint32_t v, uint32_t l1, uint32_t l2)
{
	uint32_t value;
	lm_cadr_access_t access;

	m->md = v;
	m->vma = l1 << 27 | UINT32_C(1) << 26 | UINT32_C(1) << 25 | l2;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_WRITE, &value, &access) == LM_CADR_BUS_OK);
}

static uint32_t
read_physical(lm_cadr_t *m, uint32_t physical)
{
	uint32_t value = 0x55555555;
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_read(m, &memory, physical, &value, &access) == LM_CADR_BUS_OK);
	return value;
}

static void
write_physical(lm_cadr_t *m, uint32_t physical, uint32_t value)
{
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_write(m, &memory, physical, value, &access) == LM_CADR_BUS_OK);
}

LM_TEST(cadr_memory_granted_read_clears_page_fault_and_answers_the_word)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t word = 0;

	map_page(m, 0x1234500, 3, ACCESS | 5);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 5 * 256 + 0x42, 0xdeadbeef) == LM_CADR_PHYSICAL_OK);
	m->page_fault = true;
	m->md = 7;
	LM_CHECK(cycle(m, 0xff234542, LM_CADR_REQUEST_READ, &word) == LM_CADR_BUS_OK);
	LM_CHECK(!m->page_fault && word == 0xdeadbeef);
	LM_CHECK(m->md == 7 && !m->pending.md_due);
}

LM_TEST(cadr_memory_refused_read_sets_page_fault_and_answers_zero)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t r = {.answer = 99};
	uint32_t word = 1;

	attach_everywhere(&r);
	map_page(m, 0x4000, 1, WRITE | 2); /* write without access refuses both */
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 2 * 256, 55) == LM_CADR_PHYSICAL_OK);
	LM_CHECK(cycle(m, 0x4000, LM_CADR_REQUEST_READ, &word) == LM_CADR_BUS_OK);
	LM_CHECK(m->page_fault && word == 0);
	LM_CHECK(r.calls == 0 && memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_refused_write_leaves_memory_and_md)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t word = 0;

	map_page(m, 0x4000, 1, ACCESS | 2); /* readable, not writable */
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 2 * 256 + 1, 55) == LM_CADR_PHYSICAL_OK);
	LM_CHECK(cycle(m, 0x4001, LM_CADR_REQUEST_READ, &word) == LM_CADR_BUS_OK);
	LM_CHECK(!m->page_fault && word == 55);
	m->md = 66;
	LM_CHECK(cycle(m, 0x4001, LM_CADR_REQUEST_WRITE, NULL) == LM_CADR_BUS_OK);
	LM_CHECK(m->page_fault && m->md == 66);
	LM_CHECK(lm_cadr_physical_read(&memory.physical, 2 * 256 + 1, &word) == LM_CADR_PHYSICAL_OK && word == 55);
}

LM_TEST(cadr_memory_granted_write_stores_md)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t word = 0;

	map_page(m, 0x4000, 1, ACCESS | WRITE | 2);
	m->md = 0x12345678;
	m->page_fault = true;
	LM_CHECK(cycle(m, 0x40ff, LM_CADR_REQUEST_WRITE, NULL) == LM_CADR_BUS_OK);
	LM_CHECK(!m->page_fault && m->md == 0x12345678);
	LM_CHECK(lm_cadr_physical_read(&memory.physical, 2 * 256 + 0xff, &word) == LM_CADR_PHYSICAL_OK && word == 0x12345678);
}

LM_TEST(cadr_memory_mapped_read_of_nonexistent_memory_answers_all_ones)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t word = 0;

	map_page(m, 0x800, 0, ACCESS | WRITE | FRAMES);
	LM_CHECK(cycle(m, 0x801, LM_CADR_REQUEST_READ, &word) == LM_CADR_BUS_OK);
	LM_CHECK(word == 0xffffffff && !m->page_fault && memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_map_write_takes_level_1_first_and_ignores_bit_24)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t value;
	lm_cadr_access_t access;
	lm_cadr_map_entry_t e;

	/* Both enables: level 2 is indexed by the level-1 entry just written. */
	m->md = 0xff00e300; /* level 1 index 7, block offset 3 */
	m->vma = UINT32_C(21) << 27 | UINT32_C(3) << 25 | UINT32_C(1) << 24 | 0xabcdef;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_WRITE, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(m->map_1[7] == 21);
	LM_CHECK(m->map_2[21 * 32 + 3] == 0xabcdef);
	e = lm_cadr_map_lookup(m, 0x0000e3ff);
	LM_CHECK(e.l1 == 21 && e.l2 == 0xabcdef);
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_LEVEL_2, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 0xabcdef);

	/* Level 2 alone uses the level-1 entry as it stands. */
	m->vma = UINT32_C(9) << 27 | UINT32_C(1) << 25 | 0x123;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_WRITE, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(m->map_1[7] == 21 && m->map_2[21 * 32 + 3] == 0x123);

	/* Neither enable, bit 24 alone: nothing is written. */
	m->vma = UINT32_C(9) << 27 | UINT32_C(1) << 24 | 0x456;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_WRITE, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(m->map_1[7] == 21 && m->map_2[21 * 32 + 3] == 0x123);

	/* A map write leaves the page-fault flag. */
	m->page_fault = true;
	m->vma = UINT32_C(3) << 25;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_WRITE, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(m->page_fault);
}

LM_TEST(cadr_memory_source_9_reports_the_entry_permissions_not_the_last_cycle)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t value;
	lm_cadr_access_t access;

	map_page(m, 0x00a000, 13, ACCESS | 0x3f0042);
	m->md = 0x00a0ff;
	m->page_fault = true;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_DATA, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == (UINT32_C(1) << 31 | UINT32_C(1) << 29 | UINT32_C(13) << 24 | ACCESS |
	                   0x3f0042));
	map_page(m, 0x00a000, 13, ACCESS | WRITE | 7);
	m->md = 0x00a000;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_DATA, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == (UINT32_C(1) << 29 | UINT32_C(13) << 24 | ACCESS | WRITE | 7));
	m->md = 0xffffffff; /* unmapped: both refusals; bits 31-24 of MD ignored */
	m->page_fault = true;
	LM_CHECK(request(m, LM_CADR_REQUEST_MAP_DATA, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == (UINT32_C(7) << 29) && m->page_fault);
}

LM_TEST(cadr_memory_a_memory_pages_reach_a_memory_and_not_m_memory)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t r = {0};
	uint32_t word = 0;

	attach_everywhere(&r);
	for (uint32_t i = 0; i < 4; i++)
		map_page(m, (i + 1) << 8, 0, ACCESS | WRITE | (035774u + i));
	m->md = 0xcafe;
	LM_CHECK(cycle(m, (1u << 8) | 5, LM_CADR_REQUEST_WRITE, NULL) == LM_CADR_BUS_OK);
	LM_CHECK(m->a_memory[5] == 0xcafe && m->m_memory[5] == 0);
	m->md = 0xbeef;
	LM_CHECK(cycle(m, (4u << 8) | 0xff, LM_CADR_REQUEST_WRITE, NULL) == LM_CADR_BUS_OK);
	LM_CHECK(m->a_memory[3 * 256 + 0xff] == 0xbeef);
	LM_CHECK(cycle(m, (1u << 8) | 5, LM_CADR_REQUEST_READ, &word) == LM_CADR_BUS_OK);
	LM_CHECK(word == 0xcafe);
	LM_CHECK(r.calls == 0 && memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_tv_page_reaches_tv_memory_by_vma_bits_14_0)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t tv = {.answer = 0x5a5a5a5a};
	uint32_t word = 0;

	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_TV, record, record_reset, NULL, NULL, &tv));
	map_page(m, 0x3007a00, 1, ACCESS | WRITE | 036000u);
	map_page(m, 0x3000000, 2, ACCESS | WRITE | 036000u);
	LM_CHECK(cycle(m, 0x3007abc, LM_CADR_REQUEST_READ, &word) == LM_CADR_BUS_OK);
	LM_CHECK(tv.calls == 1 && tv.address == 017000000u + 0x7abc);
	LM_CHECK(tv.kind == LM_CADR_CYCLE_READ && word == 0x5a5a5a5a);
	m->md = 0x77;
	LM_CHECK(cycle(m, 0x30000ff, LM_CADR_REQUEST_WRITE, NULL) == LM_CADR_BUS_OK);
	LM_CHECK(tv.address == 017000000u + 0xff && tv.written == 0x77);
}

LM_TEST(cadr_memory_beyond_configured_memory_reads_all_ones_without_error)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t edge = FRAMES * LM_CADR_PAGE_WORDS;

	write_physical(m, edge - 1, 3);
	LM_CHECK(read_physical(m, edge - 1) == 3);
	write_physical(m, edge, 4);
	LM_CHECK(read_physical(m, edge) == 0xffffffff);
	LM_CHECK(read_physical(m, 016777777u) == 0xffffffff);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_unclaimed_xbus_and_unibus_read_zero_and_set_their_nxm_bit)
{
	lm_cadr_t *m = fresh_machine();

	LM_CHECK(read_physical(m, XBUS_UNCLAIMED) == 0);
	LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_XBUS_NXM);
	memory.busi.error_status = 0;
	write_physical(m, 017377770u, 1); /* the second disk controller */
	LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_XBUS_NXM);

	memory.busi.error_status = 0;
	LM_CHECK(read_physical(m, UNIBUS(0770000u)) == 0);
	LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_UNIBUS_NXM);
	memory.busi.error_status = 0;
	write_physical(m, UNIBUS(0), 1);
	LM_CHECK(memory.busi.error_status == (UINT32_C(1) << 3));

	/* 137776 is unclaimed; 140000 opens the Unibus map's window. */
	memory.busi.error_status = 0;
	LM_CHECK(read_physical(m, UNIBUS(0137776u)) == 0);
	LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_UNIBUS_NXM);
}

LM_TEST(cadr_memory_an_undecoded_device_address_answers_as_unclaimed)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t iob = {.result = LM_CADR_DEVICE_UNDECODED, .answer = 7};
	recorder_t tv = {.result = LM_CADR_DEVICE_UNDECODED};

	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_IOB, record, record_reset, NULL, NULL, &iob));
	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_TV, record, record_reset, NULL, NULL, &tv));
	LM_CHECK(read_physical(m, UNIBUS(0764130u)) == 0);
	LM_CHECK(iob.calls == 1 && memory.busi.error_status == LM_CADR_ERROR_UNIBUS_NXM);
	memory.busi.error_status = 0;
	write_physical(m, 017377762u, 5);
	LM_CHECK(tv.calls == 1 && memory.busi.error_status == LM_CADR_ERROR_XBUS_NXM);
}

LM_TEST(cadr_memory_device_fault_and_detail_reach_the_step)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t disk = {.result = LM_CADR_DEVICE_FAULT, .detail = 01234};
	uint32_t value = 0;
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_DISK, record, record_reset, NULL, NULL, &disk));
	LM_CHECK(lm_cadr_memory_write(m, &memory, 017377777u, 9, &access) == LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == 017377777u && access.write && access.detail == 01234);
	disk.result = LM_CADR_DEVICE_UNIMPLEMENTED;
	disk.detail = 0777;
	LM_CHECK(lm_cadr_memory_read(m, &memory, 017377774u, &value, &access) ==
	         LM_CADR_BUS_UNIMPLEMENTED);
	LM_CHECK(access.address == 017377774u && !access.write && access.detail == 0777);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_unibus_devices_see_byte_addresses_and_16_bit_registers)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t iob = {.answer = 0xffff1234};

	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_IOB, record, record_reset, NULL, NULL, &iob));
	LM_CHECK(read_physical(m, UNIBUS(0764102u)) == 0x1234);
	LM_CHECK(iob.address == 0764102u);
	write_physical(m, UNIBUS(0764176u), 0xabcd5678);
	LM_CHECK(iob.address == 0764176u && iob.written == 0x5678);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_diagnostic_interface_answers_four_accesses)
{
	lm_cadr_t *m = fresh_machine();

	write_physical(m, UNIBUS(0766012u), 0177444u);
	LM_CHECK(lm_cadr_fetch_mode(m->fetch) == 044);
	LM_CHECK(read_physical(m, UNIBUS(0766020u)) == 0174377u);
	LM_CHECK(read_physical(m, UNIBUS(0766022u)) == 010u);
	write_physical(m, UNIBUS(0766006u), 0x10001); /* bits 15-0 are 1 */
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_interrupt_request_is_status_bit_14_or_15)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t tv = {0};
	uint32_t value;
	lm_cadr_access_t access;

	LM_CHECK(request(m, LM_CADR_REQUEST_INTERRUPT, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 0);
	memory.busi.interrupt_status = 0x3fff; /* every bit but 14 and 15 */
	LM_CHECK(request(m, LM_CADR_REQUEST_INTERRUPT, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 0);
	memory.busi.interrupt_status = 0;
	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_TV, record, record_reset, NULL,
	                               record_xbus, &tv));
	tv.xbus = true; /* bit 14, derived from the device's level */
	LM_CHECK(request(m, LM_CADR_REQUEST_INTERRUPT, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 1);
	tv.xbus = false;
	LM_CHECK(request(m, LM_CADR_REQUEST_INTERRUPT, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 0);
	memory.busi.interrupt_status = LM_CADR_INTERRUPT_UNIBUS;
	LM_CHECK(request(m, LM_CADR_REQUEST_INTERRUPT, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 1);
}

LM_TEST(cadr_memory_bus_reset_clears_error_status_and_keeps_the_rest)
{
	lm_cadr_t *m = fresh_machine();
	uint32_t value;
	lm_cadr_access_t access;
	lm_cadr_t before;

	map_page(m, 0x4000, 1, ACCESS | 2);
	lm_cadr_fetch_write_mode(m->fetch, 044);
	m->page_fault = true;
	memory.busi.error_status = LM_CADR_ERROR_XBUS_NXM | LM_CADR_ERROR_UNIBUS_NXM;
	memory.busi.interrupt_status = LM_CADR_INTERRUPT_UNIBUS | 0x44;
	memory_words[3] = 9;
	memcpy(&before, m, sizeof(before));
	LM_CHECK(request(m, LM_CADR_REQUEST_BUS_RESET, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(memory.busi.error_status == 0);
	LM_CHECK(memory.busi.interrupt_status == (LM_CADR_INTERRUPT_UNIBUS | 0x44));
	LM_CHECK(memcmp(&before, m, sizeof(before)) == 0);
	LM_CHECK(lm_cadr_fetch_mode(m->fetch) == 044 && memory_words[3] == 9);
}

/*
 * Each address-dependent stop, reached by a granted cycle: the cycle
 * changes nothing but the page-fault flag (8.12 rule 1), and the access
 * names the physical address and the direction.
 */
LM_TEST(cadr_memory_every_address_dependent_stop_leaves_state_unchanged)
{
	static const struct {
		uint32_t physical;
		bool write;
		uint32_t md;
	} stops[] = {
	    {UNIBUS(0140000u), false, 0}, /* Unibus map window */
	    {UNIBUS(0177776u), true, 0},
	    {UNIBUS(0766140u), false, 0}, /* Unibus map registers */
	    {UNIBUS(0766176u), true, 0},
	    {UNIBUS(0772520u), false, 0}, /* tape controller */
	    {UNIBUS(0772532u), true, 0},
	    {UNIBUS(0766012u), false, 0}, /* the diagnostic PC */
	    {UNIBUS(0766000u), true, 0},  /* debug IR */
	    {UNIBUS(0766006u), true, 2},  /* clock control, not 1 */
	    {UNIBUS(0766036u), false, 0},
	    {UNIBUS(0766020u), true, 0},  /* flag register 1 is read-only */
	    {017377774u, false, 0},       /* the placeholder disk */
	    {017000400u, true, 0},        /* the placeholder TV */
	    {UNIBUS(0764000u), false, 0}, /* the placeholder IOB */
	    {UNIBUS(0766100u), false, 0}, /* the debugger link */
	    {UNIBUS(0766116u), true, 0},
	};

	for (size_t i = 0; i < sizeof(stops) / sizeof(stops[0]); i++) {
		lm_cadr_t *m = fresh_machine();
		uint32_t value;
		lm_cadr_access_t access;
		lm_cadr_t before;
		uint32_t page = stops[i].physical / LM_CADR_PAGE_WORDS;
		uint32_t vma = 0x100 | (stops[i].physical & 0xff);

		map_page(m, vma, 2, ACCESS | WRITE | page);
		lm_cadr_fetch_write_mode(m->fetch, 4);
		memory_words[0] = 0x31;
		m->md = stops[i].md;
		m->vma = vma;
		m->page_fault = true;
		memory.busi.error_status = 0;
		memory.busi.interrupt_status = 0;
		memcpy(&before, m, sizeof(before));
		before.page_fault = false;

		LM_CHECK(request(m, stops[i].write ? LM_CADR_REQUEST_WRITE : LM_CADR_REQUEST_READ, &value,
		                 &access) == LM_CADR_BUS_UNIMPLEMENTED);
		LM_CHECK(memcmp(&before, m, sizeof(before)) == 0);
		LM_CHECK(lm_cadr_fetch_mode(m->fetch) == 4);
		LM_CHECK(memory.busi.error_status == 0 && memory.busi.interrupt_status == 0);
		LM_CHECK(memory_words[0] == 0x31);
		LM_CHECK(access.address == stops[i].physical && access.write == stops[i].write);
		LM_CHECK(access.detail == 0);
	}
}

LM_TEST(cadr_memory_physical_write_checks_the_configured_memory_and_never_reaches_the_bus)
{
	recorder_t r = {0};
	uint32_t word = 1;

	(void)fresh_machine();
	attach_everywhere(&r);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, FRAMES * LM_CADR_PAGE_WORDS - 1, 42) == LM_CADR_PHYSICAL_OK);
	LM_CHECK(memory_words[FRAMES * LM_CADR_PAGE_WORDS - 1] == 42);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, FRAMES * LM_CADR_PAGE_WORDS, 42) == LM_CADR_PHYSICAL_NONEXISTENT);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 017000000u, 42) == LM_CADR_PHYSICAL_NONEXISTENT);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 017377774u, 42) == LM_CADR_PHYSICAL_NONEXISTENT);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, UNIBUS(0766012u), 42) == LM_CADR_PHYSICAL_NONEXISTENT);
	LM_CHECK(lm_cadr_physical_read(&memory.physical, 017377774u, &word) == LM_CADR_PHYSICAL_NONEXISTENT && word == 1);
	/* Bits above 22 are dropped: the address is word 5. */
	LM_CHECK(lm_cadr_physical_write(&memory.physical, (UINT32_C(1) << 22) | 5, 43) == LM_CADR_PHYSICAL_OK);
	LM_CHECK(memory_words[5] == 43);
	LM_CHECK(r.calls == 0 && memory.busi.error_status == 0 && lm_cadr_fetch_mode(fetch_source) == 0);
}

/*
 * docs/state-contract.md 3.6: an absent frame holds 0 and refuses every
 * read and write, the page answer included, while its neighbours work; a
 * bus access to it stops FAULT naming the address, and resetting it
 * present makes it ordinary memory again.
 */
LM_TEST(cadr_memory_absent_frame_refuses_every_access_and_the_bus_access_faults)
{
	lm_cadr_access_t access;
	uint32_t word = 7;

	(void)fresh_machine();
	memory_words[2 * LM_CADR_PAGE_WORDS + 3] = 99;
	lm_cadr_physical_reset_frame(&memory.physical, 2, false);
	LM_CHECK(memory_words[2 * LM_CADR_PAGE_WORDS + 3] == 0);
	LM_CHECK(lm_cadr_physical_page(&memory.physical, 2 * LM_CADR_PAGE_WORDS + 0xff) == LM_CADR_PHYSICAL_ABSENT);
	LM_CHECK(lm_cadr_physical_read(&memory.physical, 2 * LM_CADR_PAGE_WORDS, &word) == LM_CADR_PHYSICAL_ABSENT &&
	         word == 7);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 2 * LM_CADR_PAGE_WORDS + 3, 5) == LM_CADR_PHYSICAL_ABSENT);
	LM_CHECK(memory_words[2 * LM_CADR_PAGE_WORDS + 3] == 0);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 3 * LM_CADR_PAGE_WORDS, 5) == LM_CADR_PHYSICAL_OK);
	LM_CHECK(lm_cadr_physical_read(&memory.physical, LM_CADR_PAGE_WORDS - 1, &word) == LM_CADR_PHYSICAL_OK);
	LM_CHECK(lm_cadr_memory_read(&machine, &memory, 2 * LM_CADR_PAGE_WORDS + 4, &word, &access) ==
	         LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == 2 * LM_CADR_PAGE_WORDS + 4 && access.write == 0);
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, 2 * LM_CADR_PAGE_WORDS + 4, 1, &access) ==
	         LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == 2 * LM_CADR_PAGE_WORDS + 4 && access.write == 1);
	lm_cadr_physical_reset_frame(&memory.physical, 2, true);
	LM_CHECK(lm_cadr_physical_write(&memory.physical, 2 * LM_CADR_PAGE_WORDS + 3, 5) == LM_CADR_PHYSICAL_OK);
	LM_CHECK(memory_words[2 * LM_CADR_PAGE_WORDS + 3] == 5);
}

LM_TEST(cadr_memory_init_and_attach_refuse_bad_arguments)
{
	static uint32_t one_frame[LM_CADR_PAGE_WORDS];
	lm_cadr_memory_t mem;
	recorder_t r = {0};

	LM_CHECK(!lm_cadr_memory_init(&mem, one_frame, LM_CADR_PAGE_WORDS, 0));
	LM_CHECK(!lm_cadr_memory_init(&mem, one_frame, LM_CADR_PAGE_WORDS, 2));
	LM_CHECK(!lm_cadr_memory_init(&mem, one_frame, LM_CADR_PAGE_WORDS, LM_CADR_FRAMES_MAX + 1));
	LM_CHECK(!lm_cadr_memory_init(&mem, NULL, LM_CADR_PAGE_WORDS, 1));
	LM_CHECK(lm_cadr_memory_init(&mem, one_frame, LM_CADR_PAGE_WORDS, 1));
	LM_CHECK(LM_CADR_FRAMES_MAX == 15360u);
	LM_CHECK(!lm_cadr_memory_attach(&mem, LM_CADR_DEVICE_COUNT, record, record_reset, NULL, NULL, &r));
	LM_CHECK(!lm_cadr_memory_attach(&mem, LM_CADR_DEVICE_DISK, NULL, record_reset, NULL, NULL, &r));
	LM_CHECK(!lm_cadr_memory_attach(&mem, LM_CADR_DEVICE_DISK, record, NULL, NULL, NULL, &r));
}

/* The bus interface model (device contract 3), attached by lm_cadr_memory_init. */

LM_TEST(cadr_busi_status_reads_bit_1_and_a_write_takes_bits_0_and_10_to_13)
{
	lm_cadr_t *m = fresh_machine();

	LM_CHECK(read_physical(m, UNIBUS(0766040u)) == 2);
	memory.busi.interrupt_status = LM_CADR_INTERRUPT_UNIBUS | 0x44;
	write_physical(m, UNIBUS(0766040u), 0177777u);
	LM_CHECK(memory.busi.interrupt_status == (LM_CADR_INTERRUPT_UNIBUS | 0x44 | 036001u));
	LM_CHECK(read_physical(m, UNIBUS(0766040u)) == (LM_CADR_INTERRUPT_UNIBUS | 0x46 | 036001u));
	write_physical(m, UNIBUS(0766040u), 0);
	LM_CHECK(memory.busi.interrupt_status == (LM_CADR_INTERRUPT_UNIBUS | 0x44));
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_busi_clear_register_write_takes_bits_2_to_9_and_15_and_reads_as_unclaimed)
{
	lm_cadr_t *m = fresh_machine();

	memory.busi.interrupt_status = LM_CADR_INTERRUPT_UNIBUS | 036001u | 01774u;
	write_physical(m, UNIBUS(0766042u), 0);
	LM_CHECK(memory.busi.interrupt_status == 036001u);
	write_physical(m, UNIBUS(0766042u), 0177777u);
	LM_CHECK(memory.busi.interrupt_status == (LM_CADR_INTERRUPT_UNIBUS | 036001u | 01774u));
	LM_CHECK(memory.busi.error_status == 0);
	LM_CHECK(read_physical(m, UNIBUS(0766042u)) == 0);
	LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_UNIBUS_NXM);
}

LM_TEST(cadr_busi_error_status_reads_its_bits_and_any_write_clears_it)
{
	lm_cadr_t *m = fresh_machine();

	memory.busi.error_status = LM_CADR_ERROR_XBUS_NXM | LM_CADR_ERROR_UNIBUS_NXM;
	LM_CHECK(read_physical(m, UNIBUS(0766044u)) == 011u);
	write_physical(m, UNIBUS(0766044u), 011u);
	LM_CHECK(memory.busi.error_status == 0);
	LM_CHECK(read_physical(m, UNIBUS(0766044u)) == 0);
}

LM_TEST(cadr_busi_undecoded_addresses_answer_zero_and_set_unibus_nxm)
{
	static const uint32_t undecoded[] = {0766046u, 0766076u, 0766120u, 0766136u};

	for (size_t i = 0; i < sizeof(undecoded) / sizeof(undecoded[0]); i++) {
		lm_cadr_t *m = fresh_machine();

		memory.busi.interrupt_status = 0x44;
		LM_CHECK(read_physical(m, UNIBUS(undecoded[i])) == 0);
		LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_UNIBUS_NXM);
		memory.busi.error_status = 0;
		write_physical(m, UNIBUS(undecoded[i]), 0177777u);
		LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_UNIBUS_NXM);
		LM_CHECK(memory.busi.interrupt_status == 0x44);
	}
}

LM_TEST(cadr_busi_debugger_link_stops_and_leaves_the_registers)
{
	lm_cadr_t *m = fresh_machine();
	lm_cadr_access_t access;
	uint32_t value = 0;

	memory.busi = (lm_cadr_busi_t){.interrupt_status = 0x44, .error_status = 1};
	for (uint32_t a = 0766100u; a <= 0766116u; a += 2) {
		LM_CHECK(lm_cadr_memory_read(m, &memory, UNIBUS(a), &value, &access) ==
		         LM_CADR_BUS_UNIMPLEMENTED);
		LM_CHECK(lm_cadr_memory_write(m, &memory, UNIBUS(a), 0177777u, &access) ==
		         LM_CADR_BUS_UNIMPLEMENTED);
		LM_CHECK(access.address == UNIBUS(a) && access.write);
	}
	LM_CHECK(memory.busi.interrupt_status == 0x44 && memory.busi.error_status == 1);
}

LM_TEST(cadr_busi_unibus_interrupt_is_accepted_only_with_bit_10)
{
	(void)fresh_machine();

	LM_CHECK(!lm_cadr_interrupt_raise_unibus(&memory, 0260u));
	LM_CHECK(memory.busi.interrupt_status == 0);
	memory.busi.interrupt_status = 02000u | 0270u | LM_CADR_INTERRUPT_UNIBUS;
	LM_CHECK(lm_cadr_interrupt_raise_unibus(&memory, 0xffff0000u | 0260u | 3u));
	LM_CHECK(memory.busi.interrupt_status == (02000u | 0260u | LM_CADR_INTERRUPT_UNIBUS));
}

LM_TEST(cadr_busi_bit_14_reads_the_or_of_the_device_levels_and_is_never_stored)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t disk = {0}, tv = {0};
	uint32_t value;
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_DISK, record, record_reset, NULL,
	                               record_xbus, &disk));
	LM_CHECK(lm_cadr_memory_attach(&memory, LM_CADR_DEVICE_TV, record, record_reset, NULL,
	                               record_xbus, &tv));
	LM_CHECK(read_physical(m, UNIBUS(0766040u)) == 02u);
	tv.xbus = true;
	LM_CHECK(read_physical(m, UNIBUS(0766040u)) == (LM_CADR_INTERRUPT_XBUS | 02u));
	LM_CHECK(request(m, LM_CADR_REQUEST_INTERRUPT, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 1);
	/* Neither register write reaches bit 14, set or clear. */
	write_physical(m, UNIBUS(0766042u), 0);
	write_physical(m, UNIBUS(0766040u), 0);
	LM_CHECK(read_physical(m, UNIBUS(0766040u)) == (LM_CADR_INTERRUPT_XBUS | 02u));
	write_physical(m, UNIBUS(0766040u), 0177777u);
	LM_CHECK(memory.busi.interrupt_status == 036001u);
	tv.xbus = false;
	disk.xbus = true;
	LM_CHECK(read_physical(m, UNIBUS(0766040u)) == (LM_CADR_INTERRUPT_XBUS | 036003u));
	disk.xbus = false;
	LM_CHECK(read_physical(m, UNIBUS(0766040u)) == 036003u);
	LM_CHECK(request(m, LM_CADR_REQUEST_INTERRUPT, &value, &access) == LM_CADR_BUS_OK);
	LM_CHECK(value == 0);
}

LM_TEST(cadr_memory_resets_reach_every_device_with_their_kind)
{
	lm_cadr_t *m = fresh_machine();
	recorder_t devices[LM_CADR_DEVICE_COUNT] = {{0}};
	uint32_t value;
	lm_cadr_access_t access;

	for (unsigned d = 0; d < LM_CADR_DEVICE_COUNT; d++)
		LM_CHECK(lm_cadr_memory_attach(&memory, (lm_cadr_device_t)d, record, record_reset,
		                               NULL, NULL, &devices[d]));
	memory.busi = (lm_cadr_busi_t){.interrupt_status = 0x44, .error_status = 011u};
	LM_CHECK(request(m, LM_CADR_REQUEST_BUS_RESET, &value, &access) == LM_CADR_BUS_OK);
	for (unsigned d = 0; d < LM_CADR_DEVICE_COUNT; d++)
		LM_CHECK(devices[d].resets == 1 && devices[d].reset_kind == LM_CADR_RESET_BUS);
	LM_CHECK(memory.busi.interrupt_status == 0x44 && memory.busi.error_status == 0);
	memory.busi.error_status = 1;
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_POWER_ON);
	LM_CHECK(devices[LM_CADR_DEVICE_DISK].resets == 2);
	LM_CHECK(devices[LM_CADR_DEVICE_DISK].reset_kind == LM_CADR_RESET_POWER_ON);
	LM_CHECK(memory.busi.interrupt_status == 0 && memory.busi.error_status == 0);
}

LM_TEST(cadr_memory_h19_histogram_counts_bus_addresses_outside_main_memory)
{
	static lm_cadr_bus_histogram_t histogram;
	lm_cadr_t *m = fresh_machine();
	lm_cadr_access_t access;
	uint32_t value;

	for (size_t i = 0; i < LM_CADR_BUS_HISTOGRAM_SLOTS; i++)
		histogram.slot[i] = (lm_cadr_bus_count_t){0};
	(void)read_physical(m, UNIBUS(0766040u)); /* no histogram set: nothing counted */
	memory.histogram = &histogram;
	(void)read_physical(m, 5);                /* main memory is not counted */
	(void)read_physical(m, 0x3fffff);         /* the top address has a slot */
	(void)read_physical(m, UNIBUS(0766040u));
	write_physical(m, UNIBUS(0766040u), 0);
	write_physical(m, UNIBUS(0766040u), 0);
	(void)lm_cadr_memory_read(m, &memory, UNIBUS(0766100u), &value, &access); /* a stop counts */
	(void)read_physical(m, XBUS_UNCLAIMED | 0xc00000u); /* reduced to 22 bits */
	LM_CHECK(histogram.slot[UNIBUS(0766040u) - LM_CADR_ADDR_XBUS_IO_FIRST].reads == 1);
	LM_CHECK(histogram.slot[UNIBUS(0766040u) - LM_CADR_ADDR_XBUS_IO_FIRST].writes == 2);
	LM_CHECK(histogram.slot[UNIBUS(0766100u) - LM_CADR_ADDR_XBUS_IO_FIRST].reads == 1);
	LM_CHECK(histogram.slot[LM_CADR_BUS_HISTOGRAM_SLOTS - 1].reads == 1);
	LM_CHECK(histogram.slot[XBUS_UNCLAIMED - LM_CADR_ADDR_XBUS_IO_FIRST].reads == 1);
	LM_CHECK(histogram.slot[0].reads == 0 && histogram.slot[0].writes == 0);
	LM_CHECK(LM_CADR_BUS_HISTOGRAM_SLOTS == 01000000u);
}
