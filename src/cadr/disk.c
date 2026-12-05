/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The disk controller (docs/device-contract.md section 6; lm/cadr_disk.h).
 * The registers decode by their offset from 17377774; START runs the
 * command to completion; a transfer walks the CCW list one page per CCW.
 */

#include "lm/cadr_disk.h"

/* Register offsets from 17377774 (devices.dl disk_controller registers). */
enum {
	REG_STATUS_COMMAND,  /* read: status (6.3); write: command (6.4) */
	REG_ADDRESS_CLP,     /* read: memory address; write: CLP */
	REG_DISK_ADDRESS,    /* read and write: disk address */
	REG_ECC_START        /* read: ECC, 0; write: START (6.5) */
};

/* Command fields (6.4): the code in bits 3-0 and the bits that have an effect. */
#define COMMAND_CODE_MASK 017u
#define COMMAND_RESET 016u
#define COMMAND_FAULT_CLEAR (UINT32_C(1) << 8)
#define COMMAND_RECALIBRATE (UINT32_C(1) << 9)
#define COMMAND_ATTENTION_ENABLE (UINT32_C(1) << 10)
#define COMMAND_DONE_ENABLE (UINT32_C(1) << 11)

/* Command codes START runs (6.5); every other code stops. */
#define CODE_READ 0u
#define CODE_SEEK 4u
#define CODE_AT_EASE 5u
#define CODE_OFFSET_CLEAR 6u
#define CODE_READ_COMPARE 010u
#define CODE_WRITE 011u

/* Disk-address fields (devices.dl disk_controller disk_address). */
#define ADDRESS_UNIT(a) (((a) >> 28) & 07u)
#define ADDRESS_CYLINDER(a) (((a) >> 16) & 07777u)
#define ADDRESS_HEAD(a) (((a) >> 8) & 0377u)
#define ADDRESS_BLOCK(a) ((a) & 0377u)

/* Status bits (6.3). */
#define STATUS_COMPARE_DIFFERENCE (UINT32_C(1) << 22)
#define STATUS_CCW_CYCLE (UINT32_C(1) << 21)
#define STATUS_NONEXISTENT_MEMORY (UINT32_C(1) << 20)
#define STATUS_SEEK_ERROR (UINT32_C(1) << 10)
#define STATUS_OFF_LINE (UINT32_C(1) << 9)
#define STATUS_FAULT (UINT32_C(1) << 6)
#define STATUS_INTERRUPT (UINT32_C(1) << 3)
#define STATUS_ATTENTION (UINT32_C(1) << 2)
#define STATUS_ANY_ATTENTION (UINT32_C(1) << 1)
#define STATUS_NOT_ACTIVE (UINT32_C(1) << 0)

/* A CCW (6.6): bits 23-8 the page's address, bit 0 another CCW follows. */
#define CCW_PAGE_MASK UINT32_C(0x00ffff00)
#define CCW_MORE 1u
#define CCW_OFFSET_MASK 0xffffu
#define PAGE_LAST_WORD (LM_CADR_PAGE_WORDS - 1u)

/* The flags a transfer clears at its start and reports its errors in. */
#define TRANSFER_FLAGS \
	(LM_CADR_DSKC_READ_COMPARE_DIFFERENCE | LM_CADR_DSKC_CCW_CYCLE | \
	 LM_CADR_DSKC_NONEXISTENT_MEMORY)
#define UNIT_0_FLAGS (LM_CADR_DSKC_SEEK_ERROR | LM_CADR_DSKC_FAULT | LM_CADR_DSKC_ATTENTION)

_Static_assert(LM_CADR_DISK_BLOCK_WORDS == LM_CADR_PAGE_WORDS, "a block holds one page");
_Static_assert((uint64_t)LM_CADR_DISK_CYLINDERS_MAX * LM_CADR_DISK_HEADS_MAX *
                       LM_CADR_DISK_BLOCKS_PER_TRACK_MAX <=
                   UINT32_MAX,
               "every block index of the largest geometry fits 32 bits");

/* Unit 0's position: a cylinder, head and block inside the geometry. */
typedef struct position {
	uint32_t cylinder;
	uint32_t head;
	uint32_t block;
} position_t;

static bool
in_reset_condition(const lm_cadr_disk_t *disk)
{
	return (disk->state.flags & LM_CADR_DSKC_RESET_CONDITION) != 0;
}

static bool
unit_0_selected(const lm_cadr_disk_t *disk)
{
	return ADDRESS_UNIT(disk->state.disk_address) == 0;
}

/* The status word (6.3; status_word): the selected unit's bits and the controller's. */
static uint32_t
status_word(const lm_cadr_disk_t *disk)
{
	uint32_t flags = disk->state.flags;
	uint32_t status = STATUS_NOT_ACTIVE;

	if (flags & LM_CADR_DSKC_READ_COMPARE_DIFFERENCE)
		status |= STATUS_COMPARE_DIFFERENCE;
	if (flags & LM_CADR_DSKC_CCW_CYCLE)
		status |= STATUS_CCW_CYCLE;
	if (flags & LM_CADR_DSKC_NONEXISTENT_MEMORY)
		status |= STATUS_NONEXISTENT_MEMORY;
	if (flags & LM_CADR_DSKC_INTERRUPT_REQUEST)
		status |= STATUS_INTERRUPT;
	if (flags & LM_CADR_DSKC_ATTENTION)
		status |= STATUS_ANY_ATTENTION;
	if (!unit_0_selected(disk))
		return status | STATUS_OFF_LINE;
	if (flags & LM_CADR_DSKC_SEEK_ERROR)
		status |= STATUS_SEEK_ERROR;
	if (flags & LM_CADR_DSKC_FAULT)
		status |= STATUS_FAULT;
	if (flags & LM_CADR_DSKC_ATTENTION)
		status |= STATUS_ATTENTION;
	return status;
}

static uint32_t
read_register(const lm_cadr_disk_t *disk, uint32_t reg)
{
	if (in_reset_condition(disk))
		return 0;
	switch (reg) {
	case REG_STATUS_COMMAND:
		return status_word(disk);
	case REG_ADDRESS_CLP:
		return unit_0_selected(disk) ? disk->state.memory_address : 0;
	case REG_DISK_ADDRESS:
		return disk->state.disk_address;
	default:
		return 0; /* ECC: the block store has no media errors */
	}
}

/* A command write (6.4; command_write, reset_condition). */
static void
write_command(lm_cadr_disk_t *disk, uint32_t value)
{
	lm_cadr_dskc_t *s = &disk->state;

	if (value == COMMAND_RESET) {
		s->command = s->clp = s->disk_address = 0;
		s->flags = (s->flags & UNIT_0_FLAGS) | LM_CADR_DSKC_RESET_CONDITION;
		return;
	}
	if (value == 0)
		s->flags &= ~LM_CADR_DSKC_RESET_CONDITION;
	else if (in_reset_condition(disk))
		return;
	s->command = value;
}

/*
 * The controller's Xbus request (device contract 4, done_interrupt): it is
 * never active between steps, so it requests while command bit 11 is set
 * outside the reset condition. A command write sets or ends it by the bit
 * 11 it leaves, the write of 16 ends it.
 */
static bool
disk_xbus(const void *context)
{
	const lm_cadr_disk_t *disk = context;

	return (disk->state.command & COMMAND_DONE_ENABLE) != 0 && !in_reset_condition(disk);
}

static position_t
address_position(uint32_t address)
{
	return (position_t){ADDRESS_CYLINDER(address), ADDRESS_HEAD(address), ADDRESS_BLOCK(address)};
}

/* Whether p lies inside the geometry. */
static bool
in_geometry(const lm_cadr_disk_store_t *store, position_t p)
{
	return p.cylinder < store->cylinders && p.head < store->heads &&
	       p.block < store->blocks_per_track;
}

/* The block index of a position inside the geometry; below the store's block count. */
static uint32_t
block_index(const lm_cadr_disk_store_t *store, position_t p)
{
	return (p.cylinder * store->heads + p.head) * store->blocks_per_track + p.block;
}

/*
 * The next block (6.6 step 5): block, then head, then cylinder, each
 * wrapping at the geometry's count. False past the last cylinder, with
 * *p unchanged.
 */
static bool
advance(const lm_cadr_disk_store_t *store, position_t *p)
{
	position_t next = *p;

	if (++next.block == store->blocks_per_track) {
		next.block = 0;
		if (++next.head == store->heads) {
			next.head = 0;
			if (++next.cylinder == store->cylinders)
				return false;
		}
	}
	*p = next;
	return true;
}

static void
unpack_block(const uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES], uint32_t words[LM_CADR_PAGE_WORDS])
{
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++) {
		const uint8_t *b = &bytes[w * 4u];

		words[w] = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 |
		           (uint32_t)b[3] << 24;
	}
}

static void
pack_block(const uint32_t words[LM_CADR_PAGE_WORDS], uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES])
{
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++) {
		for (uint32_t i = 0; i < 4u; i++)
			bytes[w * 4u + i] = (uint8_t)(words[w] >> (8u * i));
	}
}

/* What moving one page did. */
typedef enum page_result {
	PAGE_MOVED,
	PAGE_NONEXISTENT, /* the page is outside the configured memory; nothing moved */
	PAGE_ABSENT,      /* the page is in a partial image's absent frame; the machine stops FAULT */
	/* The machine stops FAULT: the store failed the block, or memory failed a present page. */
	PAGE_FAULT
} page_result_t;

/* A page that is not OK: outside the configured memory, or in an absent frame. */
static page_result_t
page_not_ok(lm_cadr_physical_result_t answer)
{
	return answer == LM_CADR_PHYSICAL_NONEXISTENT ? PAGE_NONEXISTENT : PAGE_ABSENT;
}

/*
 * Moves one page (6.6 step 4) between the page at the 22-bit, aligned
 * address page and block. Read and read-compare take the block from the
 * store before checking the page; write checks the page before storing
 * the block. Once the page is present every read and write of it
 * succeeds, so a failure there is a host failure, not the guest's
 * nonexistent memory.
 */
static page_result_t
move_page(lm_cadr_disk_t *disk, uint32_t code, uint32_t page, uint32_t block)
{
	lm_cadr_physical_t *physical = &disk->memory->physical;
	uint8_t bytes[LM_CADR_DISK_BLOCK_BYTES] = {0}; /* no host residue if a store under-fills */
	uint32_t words[LM_CADR_PAGE_WORDS];
	lm_cadr_physical_result_t answer;

	if (code == CODE_WRITE) {
		if ((answer = lm_cadr_physical_page(physical, page)) != LM_CADR_PHYSICAL_OK)
			return page_not_ok(answer);
		for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++) {
			if (lm_cadr_physical_read(physical, page + w, &words[w]) != LM_CADR_PHYSICAL_OK)
				return PAGE_FAULT;
		}
		pack_block(words, bytes);
		return disk->store.write(disk->store.context, block, bytes) ? PAGE_MOVED : PAGE_FAULT;
	}
	if (!disk->store.read(disk->store.context, block, bytes))
		return PAGE_FAULT;
	if ((answer = lm_cadr_physical_page(physical, page)) != LM_CADR_PHYSICAL_OK)
		return page_not_ok(answer);
	unpack_block(bytes, words);
	for (uint32_t w = 0; w < LM_CADR_PAGE_WORDS; w++) {
		uint32_t word;

		if (code == CODE_READ) {
			if (lm_cadr_physical_write(physical, page + w, words[w]) != LM_CADR_PHYSICAL_OK)
				return PAGE_FAULT;
		} else if (lm_cadr_physical_read(physical, page + w, &word) != LM_CADR_PHYSICAL_OK) {
			return PAGE_FAULT;
		} else if (word != words[w]) {
			disk->state.flags |= LM_CADR_DSKC_READ_COMPARE_DIFFERENCE;
		}
	}
	return PAGE_MOVED;
}

/*
 * The FAULT of a disk access to a partial image's absent frame: the
 * report names that access, at address and in the direction write, with
 * the block about to move as its detail (docs/state-contract.md 3.6).
 */
static lm_cadr_device_result_t
absent_frame(lm_cadr_access_t *access, uint32_t address, bool write, uint32_t block)
{
	access->address = address & LM_CADR_PHYSICAL_MASK;
	access->write = write;
	access->detail = block;
	return LM_CADR_DEVICE_FAULT;
}

/*
 * The transfer (6.6) of code over the CLP and the disk address. Answers
 * FAULT at once on a host failure, with the block as access->detail, or
 * on a CCW or page in an absent frame, naming that frame (absent_frame):
 * the machine is not whole and the registers are left as the failure
 * found them. The transfer's own errors are flags, and the command then
 * completes.
 */
static lm_cadr_device_result_t
transfer(lm_cadr_disk_t *disk, uint32_t code, lm_cadr_access_t *access)
{
	lm_cadr_dskc_t *s = &disk->state;
	const lm_cadr_physical_t *physical = &disk->memory->physical;
	position_t p = address_position(s->disk_address);

	if (!in_geometry(&disk->store, p)) {
		s->flags |= LM_CADR_DSKC_SEEK_ERROR;
		return LM_CADR_DEVICE_OK;
	}
	s->flags &= ~TRANSFER_FLAGS;
	/*
	 * Each pass moves one block and the last block of the geometry ends
	 * the list, so the loop ends within the disk's block count.
	 */
	for (uint32_t i = 0;; i++) {
		uint32_t ccw_address = s->clp + (i & CCW_OFFSET_MASK);
		uint32_t block = block_index(&disk->store, p);
		uint32_t ccw, page;
		lm_cadr_physical_result_t answer;
		page_result_t moved;

		answer = lm_cadr_physical_read(physical, ccw_address, &ccw);
		if (answer == LM_CADR_PHYSICAL_ABSENT)
			return absent_frame(access, ccw_address, false, block);
		if (answer == LM_CADR_PHYSICAL_NONEXISTENT) {
			s->flags |= LM_CADR_DSKC_NONEXISTENT_MEMORY | LM_CADR_DSKC_CCW_CYCLE;
			s->memory_address = ccw_address;
			break;
		}
		page = ccw & CCW_PAGE_MASK;
		moved = move_page(disk, code, page & LM_CADR_PHYSICAL_MASK, block);
		/* A read from the disk writes the page; a write or a read-compare reads it. */
		if (moved == PAGE_ABSENT)
			return absent_frame(access, page, code == CODE_READ, block);
		if (moved == PAGE_FAULT) {
			access->detail = block;
			return LM_CADR_DEVICE_FAULT;
		}
		if (moved == PAGE_NONEXISTENT) {
			s->flags |= LM_CADR_DSKC_NONEXISTENT_MEMORY;
			s->memory_address = page;
			break;
		}
		disk->memory->work++;
		s->memory_address = page + PAGE_LAST_WORD;
		if ((ccw & CCW_MORE) == 0)
			break;
		if (!advance(&disk->store, &p)) {
			s->flags |= LM_CADR_DSKC_SEEK_ERROR;
			break;
		}
	}
	/* Unit 0's position: the unit field and bit 31 are 0. */
	s->disk_address = p.cylinder << 16 | p.head << 8 | p.block;
	return LM_CADR_DEVICE_OK;
}

/* Whether START runs code (6.5); every other code stops (unsupported_commands). */
static bool
supported(uint32_t code)
{
	switch (code) {
	case CODE_READ:
	case CODE_SEEK:
	case CODE_AT_EASE:
	case CODE_OFFSET_CLEAR:
	case CODE_READ_COMPARE:
	case CODE_WRITE:
		return true;
	default:
		return false;
	}
}

/*
 * START (6.5). disk_access has already dropped a START in the reset
 * condition (test 1). A START on an off-line unit does nothing, whatever
 * its code, and does not stop (test 2, start_offline). On unit 0 a code
 * the controller does not model stops before anything changes, and every
 * other command completes (test 3, 6.7).
 */
static lm_cadr_device_result_t
start(lm_cadr_disk_t *disk, lm_cadr_access_t *access)
{
	lm_cadr_dskc_t *s = &disk->state;
	uint32_t code = s->command & COMMAND_CODE_MASK;

	if (!unit_0_selected(disk))
		return LM_CADR_DEVICE_OK;
	if (!supported(code)) {
		access->detail = s->command;
		return LM_CADR_DEVICE_UNIMPLEMENTED;
	}
	switch (code) {
	case CODE_READ:
	case CODE_READ_COMPARE:
	case CODE_WRITE:
		if (transfer(disk, code, access) == LM_CADR_DEVICE_FAULT)
			return LM_CADR_DEVICE_FAULT;
		break;
	case CODE_SEEK:
		if (!in_geometry(&disk->store, address_position(s->disk_address)))
			s->flags |= LM_CADR_DSKC_SEEK_ERROR;
		s->flags |= LM_CADR_DSKC_ATTENTION;
		break;
	case CODE_AT_EASE:
		s->flags &= ~LM_CADR_DSKC_ATTENTION;
		if (s->command & COMMAND_RECALIBRATE) {
			s->flags &= ~(LM_CADR_DSKC_FAULT | LM_CADR_DSKC_SEEK_ERROR);
			s->flags |= LM_CADR_DSKC_ATTENTION;
		}
		if (s->command & COMMAND_FAULT_CLEAR)
			s->flags &= ~LM_CADR_DSKC_FAULT;
		break;
	default: /* offset clear */
		break;
	}
	if (s->command & COMMAND_DONE_ENABLE)
		s->flags |= LM_CADR_DSKC_INTERRUPT_REQUEST;
	return LM_CADR_DEVICE_OK;
}

static lm_cadr_device_result_t
disk_access(void *context, uint32_t address, lm_cadr_cycle_t kind, uint32_t *value,
            lm_cadr_access_t *access)
{
	lm_cadr_disk_t *disk = context;
	uint32_t reg = address - LM_CADR_XBUS_DISK_CONTROLLER_FIRST;

	if (address < LM_CADR_XBUS_DISK_CONTROLLER_FIRST || address > LM_CADR_XBUS_DISK_CONTROLLER_LAST)
		return LM_CADR_DEVICE_UNDECODED;
	if (kind == LM_CADR_CYCLE_READ) {
		*value = read_register(disk, reg);
		return LM_CADR_DEVICE_OK;
	}
	if (reg == REG_STATUS_COMMAND) {
		write_command(disk, *value);
		return LM_CADR_DEVICE_OK;
	}
	if (in_reset_condition(disk))
		return LM_CADR_DEVICE_OK;
	switch (reg) {
	case REG_ADDRESS_CLP:
		disk->state.clp = *value;
		return LM_CADR_DEVICE_OK;
	case REG_DISK_ADDRESS:
		disk->state.disk_address = *value;
		return LM_CADR_DEVICE_OK;
	default:
		return start(disk, access);
	}
}

/* Power-on clears every register (power_on); the bus reset changes nothing (bus_reset). */
static void
disk_reset(void *context, lm_cadr_reset_t kind)
{
	lm_cadr_disk_t *disk = context;

	if (kind == LM_CADR_RESET_POWER_ON)
		disk->state = (lm_cadr_dskc_t){0};
}

bool
lm_cadr_disk_init(lm_cadr_disk_t *disk, lm_cadr_memory_t *memory,
                  const lm_cadr_disk_store_t *store)
{
	if (disk == NULL || memory == NULL || store == NULL || store->read == NULL ||
	    store->write == NULL || store->cylinders == 0 ||
	    store->cylinders > LM_CADR_DISK_CYLINDERS_MAX || store->heads == 0 ||
	    store->heads > LM_CADR_DISK_HEADS_MAX || store->blocks_per_track == 0 ||
	    store->blocks_per_track > LM_CADR_DISK_BLOCKS_PER_TRACK_MAX ||
	    store->blocks < (uint64_t)store->cylinders * store->heads * store->blocks_per_track)
		return false;
	*disk = (lm_cadr_disk_t){.memory = memory, .store = *store};
	disk_reset(disk, LM_CADR_RESET_POWER_ON);
	return lm_cadr_memory_attach(memory, LM_CADR_DEVICE_DISK, disk_access, disk_reset, NULL,
	                             disk_xbus, disk);
}
