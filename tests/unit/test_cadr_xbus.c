/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The Xbus interrupt-request line, interrupt-status bit 14
 * (docs/device-contract.md section 4; devices.dl interrupts xbus_line):
 * the OR of the disk controller's level (command bit 11 outside the reset
 * condition) and the TV's (mode bits 3 and 4), derived where it is read.
 * Both devices share one bus, and the line is observed as the guest
 * observes it: the read of 766040 and the interrupt request JUMP
 * condition 5 reads.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/cadr_disk.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm_test.h"

#define FRAMES 4u
#define BLOCKS 8u

#define TV_MODE 017377760u
#define DISK_COMMAND 017377774u
#define DISK_START 017377777u
#define INTERRUPT_STATUS (LM_CADR_ADDR_UNIBUS_FIRST + 0766040u / 2u)

#define CMD_AT_EASE 5u
#define CMD_RESET 016u
#define CMD_DONE_ENABLE 04000u

#define TV_ENABLE LM_CADR_TV_MODE_INTERRUPT_ENABLE
#define TV_FLAG LM_CADR_TV_MODE_VERTICAL

static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_bus_t bus;
static lm_cadr_tv_t tv;
static lm_cadr_disk_t disk;

static bool
store_read(void *context, uint32_t block, uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	(void)block;
	memset(bytes, 0, LM_CADR_DISK_BLOCK_BYTES);
	return true;
}

static bool
store_write(void *context, uint32_t block, const uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	(void)block;
	(void)bytes;
	return true;
}

static const lm_cadr_disk_store_t store = {
    .read = store_read,
    .write = store_write,
    .cylinders = 1,
    .heads = 1,
    .blocks_per_track = BLOCKS,
    .blocks = BLOCKS,
};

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
	LM_CHECK(lm_cadr_disk_init(&disk, &memory, &store));
}

static void
reg_write(uint32_t address, uint32_t value)
{
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_write(&machine, &memory, address, value, &access) == LM_CADR_BUS_OK);
}

static uint32_t
bus_request(lm_cadr_request_t request)
{
	uint32_t value = 0;
	lm_cadr_access_t access = {0};

	LM_CHECK(bus.call(bus.context, &machine, request, &value, &access) == LM_CADR_BUS_OK);
	return value;
}

/*
 * Bit 14 as the guest sees it. The read of 766040 and the interrupt
 * request must agree (bit 15 is never set here), and the bus interface
 * never stores the bit.
 */
static bool
xbus_line(void)
{
	uint32_t status = 0;
	lm_cadr_access_t access;
	bool line;

	LM_CHECK(lm_cadr_memory_read(&machine, &memory, INTERRUPT_STATUS, &status, &access) ==
	         LM_CADR_BUS_OK);
	line = (status & LM_CADR_INTERRUPT_XBUS) != 0;
	LM_CHECK((bus_request(LM_CADR_REQUEST_INTERRUPT) != 0) == line);
	LM_CHECK((memory.busi.interrupt_status & LM_CADR_INTERRUPT_XBUS) == 0);
	return line;
}

LM_TEST(cadr_xbus_mode_write_clearing_the_flag_drops_the_line)
{
	setup();
	reg_write(TV_MODE, TV_ENABLE);
	lm_cadr_tv_tick(&tv);
	LM_CHECK(xbus_line());
	/* INTRX0 writes the mode back with the flag clear; no disk request. */
	reg_write(TV_MODE, TV_ENABLE);
	LM_CHECK(!xbus_line());
}

LM_TEST(cadr_xbus_mode_write_setting_the_enable_while_the_flag_is_set_raises_the_line_at_once)
{
	setup();
	lm_cadr_tv_tick(&tv);
	LM_CHECK(tv.state.mode == TV_FLAG);
	LM_CHECK(!xbus_line());
	reg_write(TV_MODE, TV_ENABLE | TV_FLAG);
	LM_CHECK(xbus_line());
}

LM_TEST(cadr_xbus_command_write_without_done_enable_leaves_the_tv_level)
{
	setup();
	reg_write(TV_MODE, TV_ENABLE);
	lm_cadr_tv_tick(&tv);
	reg_write(DISK_COMMAND, 0);
	LM_CHECK(xbus_line());
	reg_write(DISK_COMMAND, CMD_AT_EASE);
	LM_CHECK(xbus_line());
}

LM_TEST(cadr_xbus_command_write_with_done_enable_while_idle_raises_the_line)
{
	setup();
	LM_CHECK(!xbus_line());
	reg_write(DISK_COMMAND, CMD_DONE_ENABLE | CMD_AT_EASE);
	LM_CHECK(xbus_line());
	reg_write(DISK_COMMAND, 0);
	LM_CHECK(!xbus_line());
}

LM_TEST(cadr_xbus_controller_reset_drops_the_disk_part)
{
	setup();
	reg_write(DISK_COMMAND, CMD_DONE_ENABLE | CMD_AT_EASE);
	reg_write(DISK_START, 0);
	LM_CHECK(xbus_line());
	reg_write(DISK_COMMAND, CMD_RESET);
	LM_CHECK(!xbus_line());
	/* In the reset condition a command with bit 11 is dropped. */
	reg_write(DISK_COMMAND, CMD_DONE_ENABLE | CMD_AT_EASE);
	LM_CHECK(!xbus_line());
}

LM_TEST(cadr_xbus_bus_reset_drops_the_tv_part_and_keeps_the_disk_part)
{
	setup();
	reg_write(TV_MODE, TV_ENABLE);
	lm_cadr_tv_tick(&tv);
	LM_CHECK(xbus_line());
	(void)bus_request(LM_CADR_REQUEST_BUS_RESET);
	LM_CHECK(tv.state.mode == TV_ENABLE);
	LM_CHECK(!xbus_line());
	reg_write(DISK_COMMAND, CMD_DONE_ENABLE | CMD_AT_EASE);
	(void)bus_request(LM_CADR_REQUEST_BUS_RESET);
	LM_CHECK(xbus_line());
}
