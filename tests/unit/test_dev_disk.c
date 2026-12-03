/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * %DISK-OP over the disk layer with a small synthetic disk, %BEEP, and a
 * key event delivered by the run loop (docs/device-contract.md 2, 3.2,
 * 4, 5.3). The disk has 2 cylinders, 2 heads and 3 blocks per track
 * (decimal); block b's word w holds b * 2^16 + w. Numbers octal unless
 * marked decimal.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/devices.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/pager.h"
#include "lm_test.h"
#include "test_pht.h"

#define FRAMES 16u
#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        05000u
#define SP        05010u
#define RQB_AT    0300000u          /* virtual, frame 4 */
#define LIGHT_AT  (RQB_AT + 0100)
#define CLP       (5u * 0400)       /* physical: frame 5 */
#define PAGE_A    (6u * 0400)       /* physical: frame 6 */
#define PAGE_B    (8u * 0400)       /* physical: frame 8 */
#define BLOCKS    12u

#define NIL_WORD  w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD    w(0, LM_DTP_SYMBOL, 0400005u)

enum { D_IGNORE, D_PDL };
enum { M_DISK_OP = 438, M_BEEP = 441 };

static lm_t vm;
static lm_disk_label_t label;
static uint8_t base_bytes[BLOCKS][LM_DISK_BLOCK_BYTES];
static uint32_t slots[BLOCKS];
static uint8_t overlay[4][LM_DISK_BLOCK_BYTES];

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

static lm_q_t
fix(uint32_t n)
{
	return w(0, LM_DTP_FIX, n & LM_Q_POINTER_MASK);
}

static void
poke(lm_vaddr_t va, lm_q_t q)
{
	LM_CHECK(lm_mem_write(va, q) == LM_MEM_OK);
}

static lm_q_t
peek(lm_vaddr_t va)
{
	lm_q_t q = 0;

	LM_CHECK(lm_mem_read(va, &q) == LM_MEM_OK);
	return q;
}

static lm_q_t
phys(lm_paddr_t pa)
{
	lm_q_t q = 0;

	LM_CHECK(lm_mem_read_phys(pa, &q) == LM_MEM_OK);
	return q;
}

static int
base_read(void *ctx, uint32_t block, uint32_t count, void *dst)
{
	(void)ctx;
	if (count != 1 || block >= BLOCKS)
		return 1;
	memcpy(dst, base_bytes[block], LM_DISK_BLOCK_BYTES);
	return 0;
}

static const lm_disk_t base = {.read = base_read, .blocks = BLOCKS};

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
	    (uint32_t)p[3] << 24;
}

static bool
try_attach(uint32_t capacity, bool partial)
{
	return lm_disk_attach(&(lm_disk_config_t){.label = &label,
	    .base = &base, .slots = slots, .overlay = overlay,
	    .capacity = capacity, .write_generation = 7, .partial = partial});
}

static void
attach_disk(uint32_t capacity, bool partial)
{
	label = (lm_disk_label_t){.cylinders = 2, .heads = 2,
	    .blocks_per_track = 3, .blocks_per_cylinder = 6, .blocks = BLOCKS};
	for (uint32_t b = 0; b < BLOCKS; b++)
		for (uint32_t i = 0; i < LM_DISK_BLOCK_WORDS; i++) {
			uint32_t v = b << 16 | i;

			memcpy(base_bytes[b] + 4u * i, (uint8_t[4]){(uint8_t)v,
			    (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)},
			    4);
		}
	LM_CHECK(try_attach(capacity, partial));
}

static void
setup(void)
{
	/* No paging partition: an earlier test's would bound the attach. */
	lm_pager_detach();
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	LM_CHECK(test_pht_map((AP - 1) >> 8, 3, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(AP >> 8, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(FEF_AT >> 8, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(RQB_AT >> 8, 4, LM_XLATE_READ_WRITE, 0));

	poke(FEF_AT + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, fix(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, fix(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, fix(0));
	poke(FEF_AT + LM_FEFHI_MISC, fix(0));
	poke(FEF_AT + FEF_WORDS - 1, 0xffffffffu);
	poke(AP - 1, fix(3));
	poke(AP, w(0, LM_DTP_FEF_POINTER, FEF_AT));
	vm = (lm_t){
		.state = {
			.fef = w(0, LM_DTP_FEF_POINTER, FEF_AT), .pc = CODE_PC,
			.ap = AP, .ipmark = AP, .sp = SP, .t = fix(1),
			.vtime = 100, .next_tick = 16667,
		},
		.pdl_origin = 04700, .pdl_limit = 05377,
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD,
	};
	vm.a_memory[LM_AVAR_DISK_RUN_LIGHT - LM_WINDOW_BASE] = LIGHT_AT;
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
	lm_disk_detach();
	/* A one-dimensional RQB: header at RQB_AT, data from RQB_AT + 1. */
	poke(RQB_AT, w(0, LM_DTP_ARRAY_HEADER, 1u << LM_ARRAY_NUMBER_DIMENSIONS_POS));
	poke(LIGHT_AT, 0xffffffffu);
}

static lm_run_t
run_misc(unsigned number, lm_q_t a, lm_q_t b, unsigned nargs)
{
	vm.state.sp = SP;
	vm.state.pc = CODE_PC;
	if (nargs == 2)
		poke(SP - 1, a);
	poke(SP, nargs == 2 ? b : a);
	poke(FEF_AT + CODE_PC / 2, (uint16_t)((D_IGNORE << 14) | (13u << 9) |
	    number));
	return lm_run(&vm, 1);
}

static lm_run_t
disk_op(uint32_t command, uint32_t da)
{
	poke(RQB_AT + 1, 0);
	poke(RQB_AT + 2, command);
	poke(RQB_AT + 3, CLP);
	poke(RQB_AT + 4, da);
	return run_misc(M_DISK_OP, w(0, LM_DTP_ARRAY_POINTER, RQB_AT), 0, 1);
}

LM_TEST(dev_disk_op_reads_a_block_and_completes_the_request)
{
	setup();
	attach_disk(4, false);
	LM_CHECK(lm_mem_write_phys(CLP, PAGE_A) == LM_MEM_OK);
	/* Block 4: cylinder 0, head 1, sector 1. */
	LM_CHECK(disk_op(04000, 0401) == LM_STOP_BUDGET);
	for (uint32_t i = 0; i < LM_PAGE_SIZE; i++)
		LM_CHECK(phys(PAGE_A + i) == (4u << 16 | i));
	LM_CHECK(peek(RQB_AT + 5) == 011 && peek(RQB_AT + 6) == PAGE_A + 0377 &&
	    peek(RQB_AT + 7) == 0401 && peek(RQB_AT + 8) == 0 &&
	    peek(RQB_AT + 1) == 037777700000u);
	LM_CHECK(peek(LIGHT_AT) == 0 && vm.state.t == NIL_WORD &&
	    vm.state.sp == SP - 1 && lm_disk_write_generation() == 7);
}

LM_TEST(dev_disk_op_writes_a_chain_across_a_cylinder)
{
	const uint8_t *b5, *b6;

	setup();
	attach_disk(4, false);
	LM_CHECK(lm_mem_write_phys(CLP, PAGE_A | 1u) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(CLP + 1, PAGE_B | 0x01000000u) == LM_MEM_OK);
	for (uint32_t i = 0; i < LM_PAGE_SIZE; i++) {
		LM_CHECK(lm_mem_write_phys(PAGE_A + i, 0xa0000000u | i) == LM_MEM_OK);
		LM_CHECK(lm_mem_write_phys(PAGE_B + i, 0xb0000000u | i) == LM_MEM_OK);
	}
	/* Blocks 5 (cylinder 0, head 1, sector 2) and 6 (cylinder 1). */
	LM_CHECK(disk_op(04011, 0402) == LM_STOP_BUDGET);
	LM_CHECK(lm_disk_write_generation() == 9);
	LM_CHECK((b5 = lm_disk_find_overlay(5)) != NULL &&
	    (b6 = lm_disk_find_overlay(6)) != NULL &&
	    lm_disk_find_overlay(4) == NULL);
	LM_CHECK(le32(b5) == 0xa0000000u && le32(b5 + 4 * 0377) == 0xa00000ffu &&
	    le32(b6 + 4) == 0xb0000001u);
	LM_CHECK(peek(RQB_AT + 6) == PAGE_B + 0377 &&
	    peek(RQB_AT + 7) == 0200000u);
	/* Reading block 6 back takes the written copy. */
	LM_CHECK(lm_mem_write_phys(CLP, PAGE_A) == LM_MEM_OK);
	LM_CHECK(disk_op(0, 0200000u) == LM_STOP_BUDGET &&
	    phys(PAGE_A + 2) == 0xb0000002u);
}

LM_TEST(dev_disk_op_read_compare_reports_a_difference_only)
{
	setup();
	attach_disk(4, false);
	LM_CHECK(lm_mem_write_phys(CLP, PAGE_A) == LM_MEM_OK);
	for (uint32_t i = 0; i < LM_PAGE_SIZE; i++)
		LM_CHECK(lm_mem_write_phys(PAGE_A + i, i) == LM_MEM_OK);
	LM_CHECK(disk_op(010, 0) == LM_STOP_BUDGET && peek(RQB_AT + 5) == 011);
	LM_CHECK(lm_mem_write_phys(PAGE_A + 0377, 0) == LM_MEM_OK);
	LM_CHECK(disk_op(010, 0) == LM_STOP_BUDGET &&
	    peek(RQB_AT + 5) == (011u | 1u << 22) &&
	    lm_disk_write_generation() == 7);
}

/* A refused transfer leaves the request block as it was. */
static bool
refused(lm_run_t got, lm_run_t want)
{
	return got == want && vm.state.stop.reason == want &&
	    peek(RQB_AT + 5) == 0 && peek(RQB_AT + 1) == 0 &&
	    peek(LIGHT_AT) == 0xffffffffu;
}

LM_TEST(dev_disk_op_refuses_commands_units_and_addresses_outside_the_drive)
{
	setup();
	LM_CHECK(refused(disk_op(0, 0), LM_STOP_FAULT));   /* no disk */
	attach_disk(4, false);
	LM_CHECK(lm_mem_write_phys(CLP, PAGE_A) == LM_MEM_OK);
	LM_CHECK(refused(disk_op(4, 0), LM_STOP_UNIMPLEMENTED));
	LM_CHECK(refused(disk_op(0, 1u << 28), LM_STOP_UNIMPLEMENTED));
	LM_CHECK(refused(disk_op(0, 3), LM_STOP_UNIMPLEMENTED));
	LM_CHECK(refused(disk_op(0, 2u << 8), LM_STOP_UNIMPLEMENTED));
	LM_CHECK(refused(disk_op(0, 2u << 16), LM_STOP_UNIMPLEMENTED));
	/* A CCW page or the CLP outside the store. */
	LM_CHECK(lm_mem_write_phys(CLP, FRAMES * 0400) == LM_MEM_OK);
	LM_CHECK(refused(disk_op(0, 0), LM_STOP_FAULT) &&
	    vm.state.stop.address == FRAMES * 0400);
	poke(RQB_AT + 3, FRAMES * 0400);
	LM_CHECK(refused(run_misc(M_DISK_OP, w(0, LM_DTP_ARRAY_POINTER, RQB_AT),
	    0, 1), LM_STOP_FAULT));
}

LM_TEST(dev_disk_op_stops_mid_chain_past_the_last_block)
{
	setup();
	attach_disk(4, false);
	LM_CHECK(lm_mem_write_phys(CLP, PAGE_A | 1u) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(CLP + 1, PAGE_B) == LM_MEM_OK);
	/* Block 11 (cylinder 1, head 1, sector 2), then past the drive. */
	LM_CHECK(refused(disk_op(0, 0200402u), LM_STOP_UNIMPLEMENTED) &&
	    vm.state.stop.address == BLOCKS && phys(PAGE_A) == 11u << 16);
}

LM_TEST(dev_disk_attach_refuses_a_paging_partition_outside_the_disk)
{
	setup();
	/* The declared partition must lie inside the disk (state contract
	 * 6.2, A 314-315): blocks 4 to 11 of 12 do. */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = 4, .pages = 8 });
	attach_disk(4, false);
	/* One block past the end refuses, and nothing stays attached. */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = 4, .pages = 9 });
	LM_CHECK(!try_attach(4, false));
	LM_CHECK(lm_disk_write_generation() == 0);
	/* So does a sum past 32 bits. */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = UINT32_MAX,
	    .pages = 2 });
	LM_CHECK(!try_attach(4, false));
	/* A size of 0 declares none, whatever the offset. */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = 077777777 });
	attach_disk(4, false);
	lm_pager_detach();
}

LM_TEST(dev_disk_op_faults_on_an_absent_block_or_a_full_overlay)
{
	setup();
	attach_disk(1, true);
	LM_CHECK(lm_mem_write_phys(CLP, PAGE_A | 1u) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(CLP + 1, PAGE_B) == LM_MEM_OK);
	LM_CHECK(refused(disk_op(04011, 0), LM_STOP_FAULT) &&
	    vm.state.stop.address == 0 && lm_disk_write_generation() == 7);
	LM_CHECK(lm_disk_record(0, base_bytes[3]) && lm_disk_record(1, base_bytes[3]) == false);
	attach_disk(1, false);
	LM_CHECK(refused(disk_op(04011, 0), LM_STOP_FAULT) &&
	    vm.state.stop.address == 1 && lm_disk_write_generation() == 8);
}

LM_TEST(dev_disk_op_traps_argtyp_and_halts_on_a_bad_header)
{
	setup();
	attach_disk(4, false);
	LM_CHECK(run_misc(M_DISK_OP, fix(5), 0, 1) == LM_STOP_UNIMPLEMENTED &&
	    vm.state.stop.trap != NULL && strcmp(vm.state.stop.trap, "ARGTYP") == 0);
	setup();
	attach_disk(4, false);
	poke(RQB_AT, fix(0));
	LM_CHECK(run_misc(M_DISK_OP, w(0, LM_DTP_ARRAY_POINTER, RQB_AT), 0, 1) ==
	    LM_STOP_HALT);
}

LM_TEST(dev_beep_advances_virtual_time_in_closed_form)
{
	static lm_device_record_t record;

	setup();
	LM_CHECK(run_misc(M_BEEP, fix(100), fix(10), 2) == LM_STOP_BUDGET &&
	    vm.state.vtime == 100 + 11 + 1 && vm.state.t == NIL_WORD &&
	    vm.state.sp == SP - 2);
	setup();
	LM_CHECK(run_misc(M_BEEP, fix(100), fix(0), 2) == LM_STOP_BUDGET &&
	    vm.state.vtime == 100 + 2 + 1);
	/* The latch ends at the last read's value, t0 + d, and is known. */
	setup();
	vm.state.vtime = 0xfff8u;
	vm.state.next_tick = 0x10000u + 16667u;
	LM_CHECK(run_misc(M_BEEP, fix(100), fix(10), 2) == LM_STOP_BUDGET &&
	    vm.state.vtime == 0xfff8u + 11 + 1);
	LM_CHECK(peek(0177400000u + 0764122u / 2u) == 1);
	/* Exactly: t0 + d, and t0 + 1 for d = 0 (its two reads). */
	setup();
	lm_devices_power_on();
	LM_CHECK(run_misc(M_BEEP, fix(100), fix(10), 2) == LM_STOP_BUDGET &&
	    lm_devices_save(&record) && record.clock_latch == 100 + 10);
	setup();
	lm_devices_power_on();
	LM_CHECK(run_misc(M_BEEP, fix(100), fix(0), 2) == LM_STOP_BUDGET &&
	    lm_devices_save(&record) && record.clock_latch == 100 + 1);
	/* Without deterministic time it stops before popping anything. */
	setup();
	vm.state.next_tick = 0;
	LM_CHECK(run_misc(M_BEEP, fix(100), fix(5000), 2) ==
	    LM_STOP_UNIMPLEMENTED && vm.state.vtime == 100 &&
	    vm.state.sp == SP && strstr(vm.state.stop.what, "host clock") != NULL);
}

/* --- The run loop delivers a due key event (section 4) --------------------- */

/* key_count keys, all due at boundary 1, the code 15 + the index. */
static uint64_t key_count;

static bool
key_source(void *ctx, uint64_t index, lm_event_t *ev)
{
	(void)ctx;
	*ev = (lm_event_t){.count = 1, .kind = LM_EVENT_KEY,
	    .code = 015 + (uint32_t)index};
	return index < key_count;
}

static const lm_events_t keys = {.next = key_source};

static void
keyboard_setup(void)
{
	setup();
	LM_CHECK(test_pht_map(0, 9, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(1, 10, LM_XLATE_READ_WRITE, 0));
	lm_devices_power_on();
	poke(0400 + 10, 0500);
	poke(0500 + 2, 0260);
	poke(0500 + 3, 077772045);
	poke(0500 + 4, 040);
	poke(0500 + 5, 077772040);
	poke(0500 + 6, 0200);
	poke(0500 + 7, 0400);
	poke(0500 + 8, 0200);
	poke(0500 + 9, 0200);
	poke(0177400000u + 0764112u / 2u, 4);
	vm.events = &keys;
}

LM_TEST(dev_run_loop_delivers_a_due_key_event_once)
{
	keyboard_setup();
	key_count = 1;
	LM_CHECK(run_misc(M_BEEP, fix(1), fix(0), 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.events_delivered == 1 && peek(0200) == 015 &&
	    peek(0500 + 8) == 0201);
	LM_CHECK(run_misc(M_BEEP, fix(1), fix(0), 2) == LM_STOP_BUDGET &&
	    vm.state.events_delivered == 1 && peek(0500 + 8) == 0201);
}

/*
 * One key per boundary however the run is sliced: a run resumed at a
 * boundary delivers nothing there, so of two keys due at boundary 1 the
 * second waits for boundary 2, and an instruction that stops before
 * reaching it leaves it undelivered.
 */
LM_TEST(dev_run_loop_resumed_at_a_boundary_does_not_deliver_again)
{
	keyboard_setup();
	key_count = 2;
	LM_CHECK(run_misc(M_BEEP, fix(1), fix(0), 2) == LM_STOP_BUDGET &&
	    vm.state.events_delivered == 1);
	/* MISC 500 has no handler: the run stops before boundary 2. */
	LM_CHECK(run_misc(500, fix(0), 0, 1) == LM_STOP_UNIMPLEMENTED &&
	    vm.state.events_delivered == 1 && peek(0500 + 8) == 0201);
	LM_CHECK(run_misc(M_BEEP, fix(1), fix(0), 2) == LM_STOP_BUDGET &&
	    vm.state.events_delivered == 2 && peek(0201) == 016);
}
