/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk controller (docs/device-contract.md section 6), reached as the
 * guest reaches it, through the bus access at 17377774-17377777, over a
 * small in-memory block store: 3 cylinders, 2 heads, 4 blocks per track.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/cadr_disk.h"
#include "lm/cadr_memory.h"
#include "lm_test.h"

#define FRAMES 16u
#define CYLINDERS 3u
#define HEADS 2u
#define SECTORS 4u
#define BLOCKS (CYLINDERS * HEADS * SECTORS)

#define REG_STATUS 017377774u /* status, command */
#define REG_ADDRESS 017377775u /* memory address, CLP */
#define REG_DISK 017377776u   /* disk address */
#define REG_START 017377777u  /* ECC, START */

#define CMD_READ 0u
#define CMD_SEEK 4u
#define CMD_AT_EASE 5u
#define CMD_OFFSET_CLEAR 6u
#define CMD_READ_COMPARE 010u
#define CMD_WRITE 011u
#define CMD_RESET 016u
#define CMD_FAULT_CLEAR 0400u
#define CMD_RECALIBRATE 01000u
#define CMD_ATTENTION_ENABLE 02000u
#define CMD_DONE_ENABLE 04000u
#define CCW_MORE 1u

#define ST_NOT_ACTIVE (UINT32_C(1) << 0)
#define ST_ANY_ATTENTION (UINT32_C(1) << 1)
#define ST_ATTENTION (UINT32_C(1) << 2)
#define ST_INTERRUPT (UINT32_C(1) << 3)
#define ST_OFF_LINE (UINT32_C(1) << 9)
#define ST_SEEK_ERROR (UINT32_C(1) << 10)
#define ST_NXM (UINT32_C(1) << 20)
#define ST_CCW_CYCLE (UINT32_C(1) << 21)
#define ST_COMPARE (UINT32_C(1) << 22)

#define DISK_ADDRESS(unit, cyl, head, block) \
	((uint32_t)(unit) << 28 | (uint32_t)(cyl) << 16 | (uint32_t)(head) << 8 | (uint32_t)(block))
#define BLOCK_INDEX(cyl, head, block) (((cyl) * HEADS + (head)) * SECTORS + (block))
#define PAGE(n) ((uint32_t)(n) * LM_CADR_PAGE_WORDS)

static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_disk_t disk;

/* The store: the image, a failure switch per block, and the calls made. */
static uint8_t image[BLOCKS][LM_CADR_DISK_BLOCK_BYTES];
static bool fail_read[BLOCKS];
static bool fail_write[BLOCKS];
static unsigned reads, writes;

static bool
store_read(void *context, uint32_t block, uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	LM_CHECK(block < BLOCKS);
	if (block >= BLOCKS || fail_read[block])
		return false;
	reads++;
	memcpy(bytes, image[block], LM_CADR_DISK_BLOCK_BYTES);
	return true;
}

static bool
store_write(void *context, uint32_t block, const uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	LM_CHECK(block < BLOCKS);
	if (block >= BLOCKS || fail_write[block])
		return false;
	writes++;
	memcpy(image[block], bytes, LM_CADR_DISK_BLOCK_BYTES);
	return true;
}

static const lm_cadr_disk_store_t good_store = {
    .read = store_read,
    .write = store_write,
    .cylinders = CYLINDERS,
    .heads = HEADS,
    .blocks_per_track = SECTORS,
    .blocks = BLOCKS,
};

/* Word w of block b as the image holds it, low byte first. */
static uint32_t
image_word(uint32_t b, uint32_t w)
{
	const uint8_t *p = &image[b][w * 4];

	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void
set_image_word(uint32_t b, uint32_t w, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		image[b][w * 4 + i] = (uint8_t)(v >> (8 * i));
}

/* A fresh machine, memory and controller; block b's word w is b << 16 | w. */
static lm_cadr_t *
setup(void)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	lm_cadr_fetch_power_on(fetch_source);
	lm_cadr_init(&machine, fetch_source);
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	for (uint32_t b = 0; b < BLOCKS; b++) {
		fail_read[b] = fail_write[b] = false;
		for (uint32_t w = 0; w < LM_CADR_DISK_BLOCK_WORDS; w++)
			set_image_word(b, w, b << 16 | w);
	}
	reads = writes = 0;
	LM_CHECK(lm_cadr_disk_init(&disk, &memory, &good_store));
	return &machine;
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

/* The command, CLP and disk address, then START, as the microcode issues them. */
static void
run(uint32_t command, uint32_t clp, uint32_t disk_address)
{
	reg_write(REG_STATUS, command);
	reg_write(REG_ADDRESS, clp);
	reg_write(REG_DISK, disk_address);
	reg_write(REG_START, 0);
}

static bool
page_holds_block(uint32_t page, uint32_t block)
{
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++) {
		if (memory_words[PAGE(page) + w] != image_word(block, w))
			return false;
	}
	return true;
}

static bool
same_state(const lm_cadr_dskc_t *a, const lm_cadr_dskc_t *b)
{
	return a->command == b->command && a->clp == b->clp && a->disk_address == b->disk_address &&
	       a->flags == b->flags && a->memory_address == b->memory_address;
}

LM_TEST(cadr_disk_init_refuses_a_malformed_geometry_or_store)
{
	lm_cadr_disk_store_t s;
	lm_cadr_access_t access;
	uint32_t value;

	(void)setup();
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	s = good_store, s.cylinders = 0;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.heads = 0;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.blocks_per_track = 0;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.cylinders = 010001u;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.heads = 0401u;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.blocks_per_track = 0401u;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.blocks = BLOCKS - 1;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.read = NULL;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	s = good_store, s.write = NULL;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
	LM_CHECK(!lm_cadr_disk_init(&disk, NULL, &good_store));
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, NULL));
	/* Nothing was attached: the slot still holds the placeholder. */
	LM_CHECK(lm_cadr_memory_read(&machine, &memory, REG_STATUS, &value, &access) ==
	         LM_CADR_BUS_UNIMPLEMENTED);
	/* The largest geometry, 2^28 blocks, is accepted without overflow. */
	s = good_store, s.cylinders = 010000u, s.heads = 0400u, s.blocks_per_track = 0400u;
	s.blocks = UINT32_C(1) << 28;
	LM_CHECK(lm_cadr_disk_init(&disk, &memory, &s));
	s.blocks--;
	LM_CHECK(!lm_cadr_disk_init(&disk, &memory, &s));
}

LM_TEST(cadr_disk_power_on_registers_read_not_active_and_zero)
{
	(void)setup();
	LM_CHECK(reg_read(REG_STATUS) == ST_NOT_ACTIVE);
	LM_CHECK(reg_read(REG_ADDRESS) == 0 && reg_read(REG_DISK) == 0 && reg_read(REG_START) == 0);
	reg_write(REG_ADDRESS, 0x12345678); /* the CLP cannot be read back */
	LM_CHECK(disk.state.clp == 0x12345678 && reg_read(REG_ADDRESS) == 0);
	reg_write(REG_DISK, 0xffffffff); /* all 32 bits are stored */
	LM_CHECK(reg_read(REG_DISK) == 0xffffffff);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_disk_reset_condition_reads_zero_and_drops_writes_until_command_0)
{
	(void)setup();
	disk.state.flags = LM_CADR_DSKC_SEEK_ERROR | LM_CADR_DSKC_INTERRUPT_REQUEST |
	                   LM_CADR_DSKC_NONEXISTENT_MEMORY | LM_CADR_DSKC_CCW_CYCLE;
	disk.state.memory_address = 0x3ff;
	lm_cadr_interrupt_raise_xbus(&memory);
	reg_write(REG_STATUS, CMD_DONE_ENABLE | CMD_READ);
	reg_write(REG_ADDRESS, 0777);
	reg_write(REG_DISK, DISK_ADDRESS(0, 1, 1, 1));
	reg_write(REG_STATUS, CMD_RESET);
	LM_CHECK(disk.state.command == 0 && disk.state.clp == 0 && disk.state.disk_address == 0);
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_RESET_CONDITION | LM_CADR_DSKC_SEEK_ERROR));
	LM_CHECK(disk.state.memory_address == 0x3ff);
	LM_CHECK(memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	LM_CHECK(reg_read(REG_STATUS) == 0 && reg_read(REG_ADDRESS) == 0 && reg_read(REG_DISK) == 0);
	reg_write(REG_STATUS, CMD_AT_EASE);
	reg_write(REG_ADDRESS, 5);
	reg_write(REG_DISK, 7);
	reg_write(REG_STATUS, 0xffff); /* an unsupported code: START dropped, not a stop */
	reg_write(REG_START, 0);
	LM_CHECK(disk.state.command == 0 && disk.state.clp == 0 && disk.state.disk_address == 0);
	LM_CHECK(reads == 0 && memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	reg_write(REG_STATUS, 0);
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_SEEK_ERROR);
	LM_CHECK(memory.busi.interrupt_status == 0);
	LM_CHECK(reg_read(REG_STATUS) == (ST_NOT_ACTIVE | ST_SEEK_ERROR));
	LM_CHECK(reg_read(REG_ADDRESS) == 0x3ff);
}

LM_TEST(cadr_disk_command_write_drops_the_xbus_latch_only_without_enables)
{
	(void)setup();
	lm_cadr_interrupt_raise_xbus(&memory);
	reg_write(REG_STATUS, CMD_DONE_ENABLE | CMD_SEEK);
	LM_CHECK(memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	reg_write(REG_STATUS, CMD_ATTENTION_ENABLE | CMD_SEEK);
	LM_CHECK(memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	disk.state.flags |= LM_CADR_DSKC_INTERRUPT_REQUEST | LM_CADR_DSKC_NONEXISTENT_MEMORY;
	reg_write(REG_STATUS, CMD_SEEK);
	LM_CHECK(memory.busi.interrupt_status == 0 && disk.state.command == CMD_SEEK);
	/* A command write changes no error flag and not status bit 3. */
	LM_CHECK(disk.state.flags ==
	         (LM_CADR_DSKC_INTERRUPT_REQUEST | LM_CADR_DSKC_NONEXISTENT_MEMORY));
}

LM_TEST(cadr_disk_read_moves_a_block_into_a_page_and_interrupts_at_completion)
{
	(void)setup();
	memory_words[0777] = PAGE(3); /* the PROM's one-CCW list */
	run(CMD_DONE_ENABLE | CMD_READ, 0777, UINT32_C(1) << 31 | DISK_ADDRESS(0, 1, 1, 2));
	LM_CHECK(page_holds_block(3, BLOCK_INDEX(1, 1, 2)));
	LM_CHECK(reads == 1 && memory.work == 1);
	LM_CHECK(reg_read(REG_DISK) == DISK_ADDRESS(0, 1, 1, 2)); /* bit 31 cleared */
	LM_CHECK(reg_read(REG_ADDRESS) == PAGE(3) + 0377);
	LM_CHECK(reg_read(REG_STATUS) == (ST_NOT_ACTIVE | ST_INTERRUPT));
	LM_CHECK(memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	LM_CHECK(memory.busi.error_status == 0);
	/* Without bit 11 the command completes and raises nothing. */
	reg_write(REG_STATUS, 0); /* drops the latch; status bit 3 stays */
	reg_write(REG_STATUS, CMD_RESET);
	reg_write(REG_STATUS, 0);
	run(CMD_READ, 0777, DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(page_holds_block(3, 0));
	LM_CHECK(reg_read(REG_STATUS) == ST_NOT_ACTIVE && memory.busi.interrupt_status == 0);
}

LM_TEST(cadr_disk_transfer_advances_block_then_head_then_cylinder)
{
	(void)setup();
	memory_words[PAGE(1) + 0] = PAGE(4) | CCW_MORE;
	memory_words[PAGE(1) + 1] = 0xff000000u | PAGE(5) | 0376u | CCW_MORE; /* ignored bits */
	memory_words[PAGE(1) + 2] = PAGE(6);
	run(CMD_READ, PAGE(1), DISK_ADDRESS(0, 0, 1, 3));
	LM_CHECK(page_holds_block(4, BLOCK_INDEX(0, 1, 3)));
	LM_CHECK(page_holds_block(5, BLOCK_INDEX(1, 0, 0)));
	LM_CHECK(page_holds_block(6, BLOCK_INDEX(1, 0, 1)));
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 1, 0, 1));
	LM_CHECK(disk.state.memory_address == PAGE(6) + 0377);
	LM_CHECK(memory.work == 3 && disk.state.flags == 0);
}

LM_TEST(cadr_disk_read_can_replace_later_ccws_of_its_own_list)
{
	(void)setup();
	memory_words[PAGE(2) + 0] = PAGE(2) | CCW_MORE; /* reads block 0 over the list */
	memory_words[PAGE(2) + 1] = PAGE(7);
	set_image_word(0, 1, PAGE(5)); /* the CCW the transfer then reads */
	run(CMD_READ, PAGE(2), DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(page_holds_block(2, 0));
	LM_CHECK(page_holds_block(5, 1));
	LM_CHECK(memory_words[PAGE(7)] == 0);
}

LM_TEST(cadr_disk_write_stores_a_page_into_a_block_low_byte_first)
{
	(void)setup();
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++)
		memory_words[PAGE(7) + w] = 0xa0b0c000u | w;
	memory_words[0] = PAGE(7);
	run(CMD_DONE_ENABLE | CMD_WRITE, 0, DISK_ADDRESS(0, 2, 0, 1));
	LM_CHECK(writes == 1 && reads == 0 && memory.work == 1);
	LM_CHECK(image[BLOCK_INDEX(2, 0, 1)][0] == 0x00 && image[BLOCK_INDEX(2, 0, 1)][3] == 0xa0);
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++)
		LM_CHECK(image_word(BLOCK_INDEX(2, 0, 1), w) == (0xa0b0c000u | w));
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_INTERRUPT_REQUEST);
}

LM_TEST(cadr_disk_read_compare_sets_the_difference_flag_only_when_a_word_differs)
{
	(void)setup();
	memory_words[0] = PAGE(3);
	run(CMD_READ, 0, DISK_ADDRESS(0, 0, 0, 2));
	run(CMD_READ_COMPARE, 0, DISK_ADDRESS(0, 0, 0, 2));
	LM_CHECK(disk.state.flags == 0 && writes == 0);
	memory_words[PAGE(3) + 0377] ^= 1;
	run(CMD_READ_COMPARE, 0, DISK_ADDRESS(0, 0, 0, 2));
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_READ_COMPARE_DIFFERENCE);
	LM_CHECK(reg_read(REG_STATUS) == (ST_NOT_ACTIVE | ST_COMPARE));
	LM_CHECK(memory_words[PAGE(3) + 0377] == (image_word(2, 0377) ^ 1));
	/* The next transfer clears it. */
	run(CMD_READ, 0, DISK_ADDRESS(0, 0, 0, 2));
	LM_CHECK(disk.state.flags == 0);
}

LM_TEST(cadr_disk_ccw_fetch_outside_memory_sets_nxm_and_ccw_cycle)
{
	(void)setup();
	run(CMD_DONE_ENABLE | CMD_READ, 0x80000000u | PAGE(FRAMES), DISK_ADDRESS(0, 1, 0, 0));
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_INTERRUPT_REQUEST | LM_CADR_DSKC_NONEXISTENT_MEMORY |
	                              LM_CADR_DSKC_CCW_CYCLE));
	LM_CHECK(reg_read(REG_STATUS) == (ST_NOT_ACTIVE | ST_INTERRUPT | ST_NXM | ST_CCW_CYCLE));
	LM_CHECK(disk.state.memory_address == (0x80000000u | PAGE(FRAMES))); /* unreduced */
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 1, 0, 0));
	LM_CHECK(reads == 0 && memory.work == 0);
	LM_CHECK(memory.busi.error_status == 0 && memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	/* A failing CCW address is reported with all 32 bits of the CLP. */
	run(CMD_READ, 0xffffffffu, DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(disk.state.memory_address == 0xffffffffu);
	LM_CHECK(disk.state.flags & LM_CADR_DSKC_CCW_CYCLE);
}

LM_TEST(cadr_disk_page_outside_memory_sets_nxm_and_moves_nothing)
{
	(void)setup();
	memory_words[0] = 0x00c00000u | PAGE(FRAMES); /* reduces to page 16, outside */
	run(CMD_READ, 0, DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_NONEXISTENT_MEMORY);
	LM_CHECK(disk.state.memory_address == (0x00c00000u | PAGE(FRAMES)));
	LM_CHECK(reads == 1 && memory.work == 0); /* a read takes the block first */
	run(CMD_WRITE, 0, DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(writes == 0 && disk.state.flags == LM_CADR_DSKC_NONEXISTENT_MEMORY);
	/* A page whose reduced address is inside memory moves; the register keeps bits 23-22. */
	memory_words[0] = 0x00c00000u | PAGE(3);
	run(CMD_READ, 0, DISK_ADDRESS(0, 0, 0, 1));
	LM_CHECK(page_holds_block(3, 1) && disk.state.flags == 0);
	LM_CHECK(reg_read(REG_ADDRESS) == (0x00c00000u | PAGE(3) | 0377u));
}

LM_TEST(cadr_disk_start_outside_the_geometry_sets_seek_error_and_nothing_else)
{
	static const uint32_t bad[] = {DISK_ADDRESS(0, CYLINDERS, 0, 0), DISK_ADDRESS(0, 0, HEADS, 0),
	                               DISK_ADDRESS(0, 0, 0, SECTORS), DISK_ADDRESS(0, 07777, 0377, 0377)};

	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		(void)setup();
		disk.state.flags = LM_CADR_DSKC_READ_COMPARE_DIFFERENCE;
		disk.state.memory_address = 0x1234;
		memory_words[0] = PAGE(3);
		run(CMD_DONE_ENABLE | CMD_READ, 0, bad[i]);
		LM_CHECK(disk.state.flags == (LM_CADR_DSKC_READ_COMPARE_DIFFERENCE |
		                              LM_CADR_DSKC_SEEK_ERROR | LM_CADR_DSKC_INTERRUPT_REQUEST));
		LM_CHECK(disk.state.disk_address == bad[i] && disk.state.memory_address == 0x1234);
		LM_CHECK(reads == 0 && memory_words[PAGE(3)] == 0);
		LM_CHECK(memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	}
}

LM_TEST(cadr_disk_transfer_ends_at_the_last_block_with_seek_error)
{
	(void)setup();
	memory_words[0] = PAGE(3) | CCW_MORE;
	memory_words[1] = PAGE(4);
	run(CMD_READ, 0, DISK_ADDRESS(0, CYLINDERS - 1, HEADS - 1, SECTORS - 1));
	LM_CHECK(page_holds_block(3, BLOCKS - 1) && memory_words[PAGE(4)] == 0);
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_SEEK_ERROR && memory.work == 1);
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, CYLINDERS - 1, HEADS - 1, SECTORS - 1));
	LM_CHECK(disk.state.memory_address == PAGE(3) + 0377);
}

LM_TEST(cadr_disk_a_ccw_list_never_moves_more_than_the_disk)
{
	(void)setup();
	/* Every CCW of the list says another follows: the end of the disk ends it. */
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++)
		memory_words[PAGE(1) + w] = PAGE(2) | CCW_MORE;
	run(CMD_READ_COMPARE, PAGE(1), DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(memory.work == BLOCKS && reads == BLOCKS);
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_SEEK_ERROR | LM_CADR_DSKC_READ_COMPARE_DIFFERENCE));
}

LM_TEST(cadr_disk_seek_at_ease_and_recalibrate_change_unit_0_flags)
{
	(void)setup();
	run(CMD_DONE_ENABLE | CMD_SEEK, 0, DISK_ADDRESS(0, 2, 1, 3));
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_ATTENTION | LM_CADR_DSKC_INTERRUPT_REQUEST));
	LM_CHECK(reg_read(REG_STATUS) ==
	         (ST_NOT_ACTIVE | ST_ANY_ATTENTION | ST_ATTENTION | ST_INTERRUPT));
	LM_CHECK(memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
	run(CMD_AT_EASE, 0, DISK_ADDRESS(0, 2, 1, 3));
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_INTERRUPT_REQUEST);
	LM_CHECK(memory.busi.interrupt_status == 0);
	run(CMD_SEEK, 0, DISK_ADDRESS(0, CYLINDERS, 0, 0));
	LM_CHECK(disk.state.flags ==
	         (LM_CADR_DSKC_INTERRUPT_REQUEST | LM_CADR_DSKC_SEEK_ERROR | LM_CADR_DSKC_ATTENTION));
	LM_CHECK(reg_read(REG_DISK) == DISK_ADDRESS(0, CYLINDERS, 0, 0));
	run(CMD_AT_EASE | CMD_FAULT_CLEAR, 0, 0);
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_INTERRUPT_REQUEST | LM_CADR_DSKC_SEEK_ERROR));
	run(CMD_OFFSET_CLEAR, 0, 0);
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_INTERRUPT_REQUEST | LM_CADR_DSKC_SEEK_ERROR));
	run(CMD_AT_EASE | CMD_RECALIBRATE, 0, DISK_ADDRESS(0, 1, 1, 1));
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_INTERRUPT_REQUEST | LM_CADR_DSKC_ATTENTION));
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 1, 1, 1));
	LM_CHECK(reads == 0 && writes == 0 && memory.work == 0);
}

LM_TEST(cadr_disk_off_line_unit_ignores_start_and_reads_not_on_line)
{
	lm_cadr_dskc_t before;

	(void)setup();
	disk.state.memory_address = 0x777;
	disk.state.flags = LM_CADR_DSKC_ATTENTION | LM_CADR_DSKC_SEEK_ERROR;
	memory_words[0] = PAGE(3);
	reg_write(REG_STATUS, CMD_DONE_ENABLE | CMD_READ);
	reg_write(REG_ADDRESS, 0);
	reg_write(REG_DISK, DISK_ADDRESS(7, 0, 0, 0));
	before = disk.state;
	reg_write(REG_START, 0);
	LM_CHECK(same_state(&before, &disk.state));
	LM_CHECK(reads == 0 && memory_words[PAGE(3)] == 0 && memory.busi.interrupt_status == 0);
	LM_CHECK(reg_read(REG_STATUS) == (ST_NOT_ACTIVE | ST_OFF_LINE | ST_ANY_ATTENTION));
	LM_CHECK(reg_read(REG_ADDRESS) == 0);
	reg_write(REG_DISK, DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(reg_read(REG_ADDRESS) == 0x777);
}

LM_TEST(cadr_disk_unsupported_command_on_unit_0_stops_before_changing_anything)
{
	static const uint32_t codes[] = {1, 2, 3, 7, 012, 013, 014, 015, 016, 017};

	for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		uint32_t command = 0x7ffff000u | CMD_DONE_ENABLE | codes[i]; /* never exactly 16 */
		lm_cadr_dskc_t before;
		lm_cadr_access_t access;

		(void)setup();
		memory_words[0] = PAGE(3);
		reg_write(REG_STATUS, command);
		reg_write(REG_DISK, DISK_ADDRESS(0, 0, 0, 0));
		disk.state.flags = LM_CADR_DSKC_ATTENTION;
		memory.busi = (lm_cadr_busi_t){.interrupt_status = 0x44, .error_status = 0};
		before = disk.state;
		LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) ==
		         LM_CADR_BUS_UNIMPLEMENTED);
		LM_CHECK(access.address == REG_START && access.write && access.detail == command);
		LM_CHECK(same_state(&before, &disk.state));
		LM_CHECK(memory.busi.interrupt_status == 0x44 && memory.busi.error_status == 0);
		LM_CHECK(reads == 0 && writes == 0 && memory_words[PAGE(3)] == 0);
	}
}

LM_TEST(cadr_disk_unsupported_command_on_an_off_line_unit_does_nothing_and_does_not_stop)
{
	static const uint32_t codes[] = {1, 2, 3, 7, 012, 013, 014, 015, 016, 017};

	for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
		for (uint32_t unit = 1; unit < 8; unit++) {
			uint32_t command = 0x7ffff000u | CMD_DONE_ENABLE | codes[i]; /* never exactly 16 */
			lm_cadr_dskc_t before;
			lm_cadr_access_t access;

			(void)setup();
			memory_words[0] = PAGE(3);
			reg_write(REG_STATUS, command);
			reg_write(REG_DISK, DISK_ADDRESS(unit, 0, 0, 0));
			disk.state.flags = LM_CADR_DSKC_ATTENTION;
			memory.busi = (lm_cadr_busi_t){.interrupt_status = 0x44, .error_status = 0};
			before = disk.state;
			LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) == LM_CADR_BUS_OK);
			LM_CHECK(same_state(&before, &disk.state));
			LM_CHECK(memory.busi.interrupt_status == 0x44 && memory.busi.error_status == 0);
			LM_CHECK(reads == 0 && writes == 0 && memory_words[PAGE(3)] == 0);
		}
	}
}

LM_TEST(cadr_disk_nxm_leaves_the_disk_address_at_the_block_whose_page_or_ccw_failed)
{
	/* The second page is outside memory: the register holds the second block. */
	(void)setup();
	memory_words[0] = PAGE(3) | CCW_MORE;
	memory_words[1] = PAGE(FRAMES);
	run(CMD_READ, 0, DISK_ADDRESS(0, 0, 1, SECTORS - 1));
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_NONEXISTENT_MEMORY);
	LM_CHECK(page_holds_block(3, BLOCK_INDEX(0, 1, SECTORS - 1)));
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 1, 0, 0));
	LM_CHECK(disk.state.memory_address == PAGE(FRAMES));
	/* The second CCW lies outside memory: the register holds the block it would have named. */
	(void)setup();
	memory_words[PAGE(FRAMES) - 1] = PAGE(3) | CCW_MORE;
	run(CMD_READ, PAGE(FRAMES) - 1, DISK_ADDRESS(0, 0, 0, 1));
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_NONEXISTENT_MEMORY | LM_CADR_DSKC_CCW_CYCLE));
	LM_CHECK(page_holds_block(3, 1));
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 0, 0, 2));
	LM_CHECK(disk.state.memory_address == PAGE(FRAMES));
}

LM_TEST(cadr_disk_store_failure_faults_naming_the_block_before_it_moves)
{
	lm_cadr_access_t access;

	(void)setup();
	memory_words[0] = PAGE(3) | CCW_MORE;
	memory_words[1] = PAGE(4);
	fail_read[BLOCK_INDEX(0, 0, 2)] = true;
	reg_write(REG_STATUS, CMD_READ);
	reg_write(REG_ADDRESS, 0);
	reg_write(REG_DISK, DISK_ADDRESS(0, 0, 0, 1));
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) == LM_CADR_BUS_FAULT);
	LM_CHECK(access.detail == BLOCK_INDEX(0, 0, 2));
	LM_CHECK(page_holds_block(3, 1) && memory_words[PAGE(4)] == 0);
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 0, 0, 1)); /* not rewritten */
	LM_CHECK(disk.state.memory_address == PAGE(3) + 0377);

	(void)setup();
	memory_words[0] = PAGE(3);
	fail_write[BLOCK_INDEX(1, 0, 0)] = true;
	reg_write(REG_STATUS, CMD_WRITE);
	reg_write(REG_ADDRESS, 0);
	reg_write(REG_DISK, DISK_ADDRESS(0, 1, 0, 0));
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) == LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == REG_START && access.write && access.detail == BLOCK_INDEX(1, 0, 0));
	LM_CHECK(image_word(BLOCK_INDEX(1, 0, 0), 0) == BLOCK_INDEX(1, 0, 0) << 16);
}

/*
 * docs/state-contract.md 3.6: a transfer that reaches a partial image's
 * absent frame, by a page it reads into or writes from or by its CCW,
 * stops FAULT naming the frame's access, its address and direction, with
 * the block about to move, which does not move, as the detail.
 */
LM_TEST(cadr_disk_transfer_to_an_absent_frame_faults_before_the_block_moves)
{
	lm_cadr_access_t access;

	(void)setup();
	memory_words[0] = PAGE(3) | CCW_MORE;
	memory_words[1] = PAGE(4);
	lm_cadr_physical_reset_frame(&memory.physical, 4, false);
	reg_write(REG_STATUS, CMD_READ);
	reg_write(REG_ADDRESS, 0);
	reg_write(REG_DISK, DISK_ADDRESS(0, 0, 0, 1));
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) == LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == PAGE(4) && access.write && access.detail == BLOCK_INDEX(0, 0, 2));
	LM_CHECK(page_holds_block(3, 1) && memory_words[PAGE(4)] == 0);
	LM_CHECK((disk.state.flags & LM_CADR_DSKC_NONEXISTENT_MEMORY) == 0);

	(void)setup();
	memory_words[0] = PAGE(3);
	lm_cadr_physical_reset_frame(&memory.physical, 3, false);
	reg_write(REG_STATUS, CMD_WRITE);
	reg_write(REG_ADDRESS, 0);
	reg_write(REG_DISK, DISK_ADDRESS(0, 1, 0, 0));
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) == LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == PAGE(3) && !access.write && access.detail == BLOCK_INDEX(1, 0, 0));
	LM_CHECK(writes == 0);

	(void)setup();
	lm_cadr_physical_reset_frame(&memory.physical, 5, false);
	reg_write(REG_STATUS, CMD_READ);
	reg_write(REG_ADDRESS, PAGE(5));
	reg_write(REG_DISK, DISK_ADDRESS(0, 0, 0, 1));
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) == LM_CADR_BUS_FAULT);
	LM_CHECK(access.address == PAGE(5) && !access.write && access.detail == BLOCK_INDEX(0, 0, 1));
	LM_CHECK(reads == 0);
	LM_CHECK((disk.state.flags & LM_CADR_DSKC_NONEXISTENT_MEMORY) == 0);
}

LM_TEST(cadr_disk_bus_reset_keeps_its_state_and_power_on_clears_it)
{
	lm_cadr_dskc_t before;

	(void)setup();
	disk.state = (lm_cadr_dskc_t){.command = 04005, .clp = 7, .disk_address = 0x10203,
	                              .flags = LM_CADR_DSKC_ATTENTION, .memory_address = 0x3ff};
	before = disk.state;
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_BUS);
	LM_CHECK(same_state(&before, &disk.state));
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_POWER_ON);
	LM_CHECK(disk.state.command == 0 && disk.state.clp == 0 && disk.state.disk_address == 0);
	LM_CHECK(disk.state.flags == 0 && disk.state.memory_address == 0);
}

LM_TEST(cadr_disk_ccw_fetch_takes_the_low_22_bits_of_the_clp)
{
	(void)setup();
	/* CLP 0xffc001ff: the CCWs are read at its low 22 bits, 777, 1000 and 1001. */
	memory_words[0x1ff] = PAGE(3) | CCW_MORE;
	memory_words[0x200] = PAGE(4) | CCW_MORE;
	memory_words[0x201] = PAGE(FRAMES); /* nonexistent page after two moved */
	run(CMD_READ, 0xffc001ffu, DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(page_holds_block(3, 0) && page_holds_block(4, 1));
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_NONEXISTENT_MEMORY);
	LM_CHECK(disk.state.memory_address == PAGE(FRAMES));
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 0, 0, 2)); /* reached, not moved */
	LM_CHECK(memory.work == 2);
	/* A valid prefix and then a CCW outside memory. */
	(void)setup();
	memory_words[PAGE(FRAMES) - 1] = PAGE(5) | CCW_MORE;
	run(CMD_WRITE, PAGE(FRAMES) - 1, DISK_ADDRESS(0, 0, 1, 3));
	LM_CHECK(writes == 1 && image_word(BLOCK_INDEX(0, 1, 3), 0) == 0);
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_NONEXISTENT_MEMORY | LM_CADR_DSKC_CCW_CYCLE));
	LM_CHECK(disk.state.memory_address == PAGE(FRAMES));
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 1, 0, 0));
}

/* A store of 2 cylinders x 256 heads x 256 blocks, every block zero, with no backing. */
static bool
zero_read(void *context, uint32_t block, uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	(void)context;
	LM_CHECK(block < 2u * 0400u * 0400u);
	for (uint32_t i = 0; i < LM_CADR_DISK_BLOCK_BYTES; i++)
		bytes[i] = 0;
	reads++;
	return true;
}

LM_TEST(cadr_disk_ccw_offset_wraps_at_65536)
{
	static uint32_t big[0400u * LM_CADR_PAGE_WORDS]; /* exactly 65536 words */
	lm_cadr_disk_store_t store = {.read = zero_read,
	                              .write = store_write,
	                              .cylinders = 2,
	                              .heads = 0400u,
	                              .blocks_per_track = 0400u,
	                              .blocks = 2u * 0400u * 0400u};

	(void)setup();
	LM_CHECK(lm_cadr_memory_init(&memory, big, sizeof(big) / sizeof(big[0]), 0400u));
	LM_CHECK(lm_cadr_disk_init(&disk, &memory, &store));
	for (size_t w = 0; w < sizeof(big) / sizeof(big[0]); w++)
		big[w] = PAGE(1) | CCW_MORE;
	/* CCW 65536 is read at the CLP again, not at 65536, which is outside memory. */
	run(CMD_READ_COMPARE, 0, DISK_ADDRESS(0, 0, 0, 0));
	LM_CHECK(memory.work == 2u * 0400u * 0400u);
	LM_CHECK(disk.state.flags == (LM_CADR_DSKC_SEEK_ERROR | LM_CADR_DSKC_READ_COMPARE_DIFFERENCE));
	LM_CHECK(disk.state.disk_address == DISK_ADDRESS(0, 1, 0377, 0377));
}

LM_TEST(cadr_disk_store_and_page_checks_come_in_the_contract_order)
{
	lm_cadr_access_t access;

	/* Read-compare takes the block first: a store failure wins over a bad page. */
	(void)setup();
	memory_words[0] = PAGE(FRAMES);
	fail_read[0] = true;
	reg_write(REG_STATUS, CMD_DONE_ENABLE | CMD_READ_COMPARE);
	reg_write(REG_ADDRESS, 0);
	reg_write(REG_DISK, 0);
	LM_CHECK(lm_cadr_memory_write(&machine, &memory, REG_START, 0, &access) == LM_CADR_BUS_FAULT);
	LM_CHECK(access.detail == 0);
	/* A FAULT is no completion: no interrupt request, no latch. */
	LM_CHECK((disk.state.flags & LM_CADR_DSKC_INTERRUPT_REQUEST) == 0);
	LM_CHECK(memory.busi.interrupt_status == 0);
	/* Write checks the page first: nonexistent memory, the store never asked. */
	(void)setup();
	memory_words[0] = PAGE(FRAMES);
	fail_write[0] = true;
	run(CMD_DONE_ENABLE | CMD_WRITE, 0, 0);
	LM_CHECK(disk.state.flags ==
	         (LM_CADR_DSKC_NONEXISTENT_MEMORY | LM_CADR_DSKC_INTERRUPT_REQUEST));
	LM_CHECK(memory.busi.interrupt_status == LM_CADR_INTERRUPT_XBUS);
}

LM_TEST(cadr_disk_never_raises_an_attention_interrupt)
{
	(void)setup();
	run(CMD_ATTENTION_ENABLE | CMD_SEEK, 0, DISK_ADDRESS(0, 1, 0, 0));
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_ATTENTION);
	LM_CHECK(memory.busi.interrupt_status == 0);
	run(CMD_ATTENTION_ENABLE | CMD_AT_EASE | CMD_RECALIBRATE, 0, 0);
	LM_CHECK(disk.state.flags == LM_CADR_DSKC_ATTENTION);
	LM_CHECK(memory.busi.interrupt_status == 0);
}

/* The run loop's charge for a transfer (6.10; engine 9.3). */

#define F(field, value) ((uint64_t)(value) << LM_CADR_F_##field##_POS)

/* Writes MD, and so START through the bus below, then loops at 1. */
static const uint64_t start_then_loop[] = {
    F(OPCODE, LM_CADR_CLASS_ALU) | F(OUTPUT_BUS, LM_CADR_OBUS_OUTPUT_SELECTOR_NORMAL) |
        F(ALU_FUNCTION, LM_CADR_ALU_SETZ) | F(DEST_FUNCTIONAL, LM_CADR_DEST_MD_START_WRITE),
    F(OPCODE, LM_CADR_CLASS_JUMP) | F(JUMP_TRANSFER, LM_CADR_XFER_BRANCH) | F(JUMP_NEW_PC, 1) |
        F(JUMP_TEST_KIND, 1) | F(JUMP_TEST, LM_CADR_JCOND_JUMP_ALWAYS),
};

static lm_cadr_measure_t measure;
static unsigned bus_writes;

/* A bus that sends each write to the START register, unmapped. */
static lm_cadr_bus_result_t
write_starts(void *context, lm_cadr_t *m, lm_cadr_request_t request, uint32_t *value,
             lm_cadr_access_t *access)
{
	(void)context;
	(void)value;
	if (request != LM_CADR_REQUEST_WRITE)
		return LM_CADR_BUS_OK;
	bus_writes++;
	return lm_cadr_memory_write(m, &memory, REG_START, 0, access);
}

/*
 * Runs start_then_loop with budget over a read of three blocks set up
 * for the first step's START; returns the steps the run took.
 */
static uint64_t
steps_within(uint64_t budget, lm_cadr_status_t *status)
{
	const lm_cadr_bus_t bus = {.call = write_starts, .work = &memory.work};
	lm_cadr_stop_t stop;

	(void)setup();
	LM_CHECK(lm_cadr_power_on(&machine, fetch_source, &measure, start_then_loop, 2));
	memory_words[PAGE(1) + 0] = PAGE(4) | CCW_MORE;
	memory_words[PAGE(1) + 1] = PAGE(5) | CCW_MORE;
	memory_words[PAGE(1) + 2] = PAGE(6);
	reg_write(REG_STATUS, CMD_READ);
	reg_write(REG_ADDRESS, PAGE(1));
	reg_write(REG_DISK, DISK_ADDRESS(0, 0, 0, 0));
	bus_writes = 0;
	*status = lm_cadr_run(&machine, &measure, &bus, &(lm_cadr_run_t){.iob = NULL}, budget, &stop);
	return machine.counts.steps;
}

LM_TEST(cadr_disk_start_costs_its_step_one_unit_per_block_moved)
{
	lm_cadr_status_t status;

	/*
	 * The first step executes the power-on pipeline's empty word and the
	 * second word 0, the START, which costs 1 + 3 units: it completes past
	 * a smaller budget and no step follows it until the units are spent.
	 */
	LM_CHECK(steps_within(1, &status) == 1 && status == LM_CADR_BUDGET && bus_writes == 0);
	LM_CHECK(steps_within(2, &status) == 2 && status == LM_CADR_BUDGET);
	LM_CHECK(bus_writes == 1 && memory.work == 3 && page_holds_block(6, 2));
	LM_CHECK(steps_within(5, &status) == 2 && status == LM_CADR_BUDGET);
	/* Every step after it costs one unit. */
	LM_CHECK(steps_within(7, &status) == 4 && status == LM_CADR_BUDGET);
	LM_CHECK(bus_writes == 1 && memory.work == 3);
}
