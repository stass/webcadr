/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The TV (docs/device-contract.md section 8), reached as the guest reaches
 * it, through the bus access at Xbus 17000000-17077777 and
 * 17377760-17377767. The vertical interrupt is observed through the
 * bus's interrupt request, the funnel JUMP condition 5 reads.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm_test.h"

#define FRAMES 4u

#define MEMORY_FIRST 017000000u
#define MEMORY_LAST 017077777u
#define MODE 017377760u
#define SYNC_DATA 017377761u
#define SYNC_ADDRESS 017377762u
#define VERTICAL_SPACING 017377763u
#define UNDECODED_FIRST 017377764u
#define UNDECODED_LAST 017377767u

#define SYNC_OPEN (UINT32_C(1) << 7)

static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_bus_t bus;
static lm_cadr_tv_t tv;

static void
setup(void)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	lm_cadr_fetch_power_on(fetch_source);
	lm_cadr_init(&machine, fetch_source);
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	bus = lm_cadr_memory_bus(&memory);
	LM_CHECK(lm_cadr_tv_init(&tv, &memory));
}

static uint32_t
reg_read(uint32_t address)
{
	uint32_t value = 0x55555555;
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_read(&machine, &memory, address, &value, &access) == LM_CADR_BUS_OK);
	return value;
}

static void
reg_write(uint32_t address, uint32_t value)
{
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_write(&machine, &memory, address, value, &access) == LM_CADR_BUS_OK);
}

static bool
interrupt_requested(void)
{
	uint32_t value = 0;
	lm_cadr_access_t access = {0};

	LM_CHECK(bus.call(bus.context, &machine, LM_CADR_REQUEST_INTERRUPT, &value, &access) ==
	         LM_CADR_BUS_OK);
	return value != 0;
}

/* Whether the record's fields and arrays are all 0. */
static bool
record_is_zero(void)
{
	bool zero = tv.state.mode == 0 && tv.state.sync_pointer == 0 && tv.state.vertical_spacing == 0;

	for (uint32_t i = 0; i < LM_CADR_TV_SYNC_RAM_WORDS; i++)
		zero = zero && tv.state.sync_ram[i] == 0;
	for (uint32_t i = 0; i < LM_CADR_TV_MEMORY_WORDS; i++)
		zero = zero && tv.state.memory[i] == 0;
	return zero;
}

LM_TEST(cadr_tv_memory_holds_32_bit_words_across_its_whole_range)
{
	setup();
	reg_write(MEMORY_FIRST, 0xdeadbeef);
	reg_write(MEMORY_LAST, 0x01234567);
	LM_CHECK(tv.state.memory[0] == 0xdeadbeef);
	LM_CHECK(tv.state.memory[LM_CADR_TV_MEMORY_WORDS - 1] == 0x01234567);
	LM_CHECK(reg_read(MEMORY_FIRST) == 0xdeadbeef);
	LM_CHECK(reg_read(MEMORY_LAST) == 0x01234567);
	LM_CHECK(tv.state.memory[1] == 0 && tv.state.memory[LM_CADR_TV_MEMORY_WORDS - 2] == 0);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_tv_memory_window_ends_at_17077777)
{
	setup();
	/* The word past the window is unclaimed Xbus I/O: 0, dropped, Xbus NXM. */
	reg_write(MEMORY_LAST + 1u, 0xffffffff);
	LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_XBUS_NXM);
	memory.busi.error_status = 0;
	LM_CHECK(reg_read(MEMORY_LAST + 1u) == 0);
	LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_XBUS_NXM);
	LM_CHECK(record_is_zero());
}

LM_TEST(cadr_tv_mode_holds_all_32_bits)
{
	setup();
	reg_write(MODE, 0xfffffff7); /* every bit but interrupt enable */
	LM_CHECK(tv.state.mode == 0xfffffff7);
	LM_CHECK(reg_read(MODE) == 0xfffffff7);
	LM_CHECK(!interrupt_requested());
}

LM_TEST(cadr_tv_sync_ram_opens_with_vertical_spacing_bit_7)
{
	setup();
	reg_write(SYNC_ADDRESS, 0177777); /* bits 11-0 only */
	LM_CHECK(tv.state.sync_pointer == 07777);
	reg_write(SYNC_DATA, 0123); /* closed: dropped */
	LM_CHECK(tv.state.sync_ram[07777] == 0);
	tv.state.sync_ram[07777] = 042;
	LM_CHECK(reg_read(SYNC_DATA) == 0);
	reg_write(VERTICAL_SPACING, 0xffffff00 | SYNC_OPEN);
	LM_CHECK(tv.state.vertical_spacing == (0xffffff00 | SYNC_OPEN));
	LM_CHECK(reg_read(SYNC_DATA) == 042);
	reg_write(SYNC_DATA, 0xfffff1a5); /* bits 7-0 only */
	LM_CHECK(tv.state.sync_ram[07777] == 0245);
	reg_write(SYNC_ADDRESS, 3);
	reg_write(SYNC_DATA, 7);
	LM_CHECK(tv.state.sync_ram[3] == 7 && reg_read(SYNC_DATA) == 7);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_tv_write_only_and_undecoded_registers_read_0_with_xbus_nxm)
{
	static const uint32_t reads[] = {SYNC_ADDRESS, VERTICAL_SPACING, UNDECODED_FIRST,
	                                 UNDECODED_FIRST + 1u, UNDECODED_FIRST + 2u, UNDECODED_LAST};

	setup();
	tv.state.sync_pointer = 5;
	tv.state.vertical_spacing = 0x12345678;
	for (size_t i = 0; i < sizeof reads / sizeof reads[0]; i++) {
		memory.busi.error_status = 0;
		LM_CHECK(reg_read(reads[i]) == 0);
		LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_XBUS_NXM);
	}
	for (uint32_t a = UNDECODED_FIRST; a <= UNDECODED_LAST; a++) {
		memory.busi.error_status = 0;
		reg_write(a, 0xffffffff);
		LM_CHECK(memory.busi.error_status == LM_CADR_ERROR_XBUS_NXM);
	}
	LM_CHECK(tv.state.mode == 0 && tv.state.sync_pointer == 5 &&
	         tv.state.vertical_spacing == 0x12345678);
}

LM_TEST(cadr_tv_tick_with_enable_sets_the_flag_and_reaches_the_request)
{
	setup();
	reg_write(MODE, LM_CADR_TV_MODE_INTERRUPT_ENABLE);
	LM_CHECK(!interrupt_requested());
	lm_cadr_tv_tick(&tv);
	LM_CHECK(tv.state.mode == (LM_CADR_TV_MODE_INTERRUPT_ENABLE | LM_CADR_TV_MODE_VERTICAL));
	LM_CHECK(memory.busi.interrupt_status & LM_CADR_INTERRUPT_XBUS);
	LM_CHECK(interrupt_requested());
	/* The handler writes the mode back with the flag clear; the latch stays. */
	reg_write(MODE, LM_CADR_TV_MODE_INTERRUPT_ENABLE);
	LM_CHECK(tv.state.mode == LM_CADR_TV_MODE_INTERRUPT_ENABLE);
	LM_CHECK(interrupt_requested());
}

LM_TEST(cadr_tv_tick_without_enable_and_a_guest_flag_raise_nothing)
{
	setup();
	reg_write(MODE, LM_CADR_TV_MODE_VERTICAL);
	LM_CHECK(!interrupt_requested());
	lm_cadr_tv_tick(&tv);
	LM_CHECK(tv.state.mode == LM_CADR_TV_MODE_VERTICAL);
	LM_CHECK(memory.busi.interrupt_status == 0);
}

LM_TEST(cadr_tv_power_on_clears_every_field_and_bus_reset_none)
{
	setup();
	tv.state.mode = 1;
	tv.state.sync_pointer = 2;
	tv.state.vertical_spacing = 3;
	tv.state.sync_ram[07777] = 4;
	tv.state.memory[077777] = 5;
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_BUS);
	LM_CHECK(tv.state.mode == 1 && tv.state.sync_pointer == 2 && tv.state.vertical_spacing == 3 &&
	         tv.state.sync_ram[07777] == 4 && tv.state.memory[077777] == 5);
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_POWER_ON);
	LM_CHECK(record_is_zero());
}

LM_TEST(cadr_tv_init_refuses_a_null_argument)
{
	setup();
	LM_CHECK(!lm_cadr_tv_init(NULL, &memory));
	LM_CHECK(!lm_cadr_tv_init(&tv, NULL));
}
