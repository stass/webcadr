/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The pager (src/core/pager.c, docs/pager-contract.md) over a synthetic
 * world: 8192 frames, the page hash table and PHYSICAL-PAGE-DATA at
 * their System 100 areas (limit 100000, mask 177776, as in section 16),
 * every dynamic quantum in one region, and a synthetic disk that records
 * each transfer. Numbers are octal, as in the contract.
 */

#include <string.h>

#include "lm/devices.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/devices.h"
#include "lm/pager.h"
#include "lm/pht.h"
#include "lm/region.h"
#include "lm/state_image.h"
#include "lm_test.h"
#include "../../src/core/interp_internal.h"

#define FRAMES     8192u
#define PHT        LM_AREA_ORIGIN_PAGE_TABLE_AREA
#define LIMIT      0100000u
#define MASK       0177776u
#define WIRED      0254u            /* pages below 126000 */
#define PPD        LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA
#define FIX        01200000000u
#define FREE       037777777777u
#define REGION     050u
#define FIELD_RWF  01364u           /* section 16's region field */
#define FIELD_RW   01464u
#define FIELD_RO   01264u
#define NIL_WORD   0123456u
#define OFFSET     01000u           /* the paging partition's first block */
#define A(v)       ((v) - LM_WINDOW_BASE)

static lm_t vm;

/* The synthetic disk: the last transfer, and the PHT1 at `watch` then. */
static struct {
	unsigned count;
	uint32_t command, block, frames[32], nframes;
	uint32_t watch;
	lm_q_t watched;
} disk;

static lm_q_t
P(lm_paddr_t pa)
{
	lm_q_t q = 0;

	(void)lm_mem_read_phys(pa, &q);
	return q;
}

static void
setp(lm_paddr_t pa, lm_q_t q)
{
	LM_CHECK(lm_mem_write_phys(pa, q) == LM_MEM_OK);
}

static lm_mem_status_t
fake_transfer(lm_t *v, uint32_t command, uint32_t clp, uint32_t da)
{
	(void)v;
	disk.count++;
	disk.command = command;
	disk.block = ((da >> 16) & 07777u) * (17u * 19u) +
	    ((da >> 8) & 0377u) * 17u + (da & 0377u);
	disk.watched = P(PHT + disk.watch);
	disk.nframes = 0;
	for (uint32_t i = 0; i < 32u; i++) {
		lm_q_t c = P(clp + i);
		uint32_t f = (c >> 8) & 037777u;

		disk.frames[disk.nframes++] = f;
		if ((command & 017u) == 0) {
			for (uint32_t w = 0; w < LM_PAGE_SIZE; w++)
				setp(f * LM_PAGE_SIZE + w, 0x5000000u + disk.block + i);
		}
		if ((c & 1u) == 0)
			break;
	}
	return LM_MEM_OK;
}

static bool
io_device(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	(void)ctx;
	(void)vaddr;
	if (op == LM_DEVICE_READ)
		*word = 0;
	return true;
}

static void
setup(void)
{
	const lm_pager_disk_t d = {
		.offset = OFFSET, .pages = 0100000u, .transfer = fake_transfer,
	};

	memset(&vm, 0, sizeof vm);
	vm.state.next_tick = LM_STATE_TICK_US;	/* deterministic time */
	memset(&disk, 0, sizeof disk);
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_page_table(PHT, LIMIT / 2u, MASK, WIRED) ==
	    LM_MEM_OK);
	for (uint32_t f = 0; f < FRAMES; f++)
		setp(PPD + f, FREE);
	/* Every dynamic quantum in REGION. */
	for (uint32_t q = LM_DYNAMIC_ORIGIN / LM_ADDRESS_SPACE_QUANTUM_SIZE;
	    q < LM_PAGED_LIMIT / LM_ADDRESS_SPACE_QUANTUM_SIZE; q++) {
		lm_paddr_t w = LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + q / 4u;

		setp(w, P(w) | REGION << (8u * (q % 4u)));
	}
	setp(LM_AREA_ORIGIN_REGION_BITS + REGION, FIX | FIELD_RWF << 14);
	vm.a_memory[A(LM_AVAR_DISK_SWITCHES)] = 014u;
	vm.a_memory[A(LM_AVAR_DISK_RUN_LIGHT)] = 16515072u;
	vm.a_memory[A(LM_AVAR_DISK_BLOCKS_PER_TRACK)] = 17u;
	vm.a_memory[A(LM_AVAR_DISK_BLOCKS_PER_CYLINDER)] = 17u * 19u;
	vm.a_memory[A(LM_AVAR_MAR_LOW)] = FIX | 077777777u;
	vm.a_memory[A(LM_AVAR_MAR_HIGH)] = FIX | 077777776u;
	vm.a_memory[A(LM_AVAR_INHIBIT_READ_ONLY)] = NIL_WORD;
	vm.nil = NIL_WORD;
	vm.nil_known = true;
	LM_CHECK(lm_mem_set_device(LM_WINDOW_IO_SPACE, io_device, NULL,
	    LM_DEVICE_READS_PURE) == LM_MEM_OK);
	lm_pager_attach(&vm, &d);
}

static uint32_t
hash(uint32_t page)
{
	const lm_pht_t t = { .mask = MASK, .limit = LIMIT };

	return lm_pht_hash(&t, page);
}

/* Enters page p in the table where a search ends, in frame f. */
static uint32_t
put(uint32_t p, uint32_t swap, bool mod, uint32_t field, uint32_t f)
{
	uint32_t x = hash(p);

	while ((P(PHT + x) & 0100u) != 0)
		x = (x + 2u) % LIMIT;
	setp(PHT + x, FIX | p << 8 | 0100u | (mod ? 040u : 0) | swap);
	setp(PHT + x + 1u, FIX | field << 14 | f);
	setp(PPD + f, x);
	return x;
}

static void
put_dummy(uint32_t x, uint32_t f)
{
	setp(PHT + x, 01277777502u);
	setp(PHT + x + 1u, 01250000000u | f);
	setp(PPD + f, x);
}

static bool
stopped(lm_mem_status_t status, const char *row)
{
	const lm_mem_report_t *r = lm_mem_report();

	return r->status == status && r->name != NULL &&
	    strncmp(r->name, row, strlen(row)) == 0;
}

/* Section 16, "A swap-in". */
LM_TEST(pager_swap_in_matches_the_worked_example)
{
	lm_q_t q;

	setup();
	LM_CHECK(hash(012345u) == 047002u);
	put(0100000u, 1, false, FIELD_RW, 04320u);
	put_dummy(03010u, 04321u);
	vm.state.findcore_scan = vm.state.aging_scan = 04320u;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_OK);
	LM_CHECK(q == 0x5000000u + OFFSET + 012345u);
	LM_CHECK(vm.a_memory[0173] == 2u);
	LM_CHECK(vm.state.findcore_scan == 04322u);
	LM_CHECK(vm.state.aging_scan == 04322u);
	LM_CHECK(P(PHT + 03010u) == FIX);
	LM_CHECK(P(0740u) == 02150400u);
	LM_CHECK((P(PHT + hash(0100000u)) & 07u) == 4u);
	LM_CHECK(vm.a_memory[0157] == 1u);
	LM_CHECK(disk.count == 1u && disk.command == 04000u &&
	    disk.block == OFFSET + 012345u && disk.frames[0] == 04321u);
	LM_CHECK(P(PHT + 047002u) == 01205162501u);
	LM_CHECK(P(PHT + 047003u) == 01257204321u);
	LM_CHECK(P(PPD + 04321u) == 047002u);
	LM_CHECK(vm.a_memory[0153] == 1u && vm.a_memory[0176] == 1u);
	LM_CHECK(vm.a_memory[0205] == 1u && vm.state.vtime == 2u);
}

/*
 * The swap's two clock reads are the clock device's (device contract
 * 5.1): each sets the latch, so it holds the second read's value. The
 * device models replace the test's X-bus handler; the run light is TV
 * memory word 2.
 */
LM_TEST(pager_swap_clock_reads_set_the_latch)
{
	static lm_device_record_t record;
	lm_q_t q;

	setup();
	LM_CHECK(lm_devices_attach(&vm) == LM_MEM_OK);
	lm_devices_power_on();
	vm.state.vtime = 0x1234fffeu;
	put(0100000u, 1, false, FIELD_RW, 04320u);
	put_dummy(03010u, 04321u);
	vm.state.findcore_scan = vm.state.aging_scan = 04320u;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_OK);
	LM_CHECK(vm.state.vtime == 0x12350000u);
	LM_CHECK(lm_devices_save(&record) && record.clock_latch == 0x1234ffffu);
	lm_devices_detach();
}

/*
 * Without deterministic time the swap's clock is the host's (device
 * contract 5.1); none is attached, so the swap stops before it starts.
 */
LM_TEST(pager_swap_without_deterministic_time_stops)
{
	lm_q_t q = 0;

	setup();
	vm.state.next_tick = 0;
	put(0100000u, 1, false, FIELD_RW, 04320u);
	put_dummy(03010u, 04321u);
	vm.state.findcore_scan = vm.state.aging_scan = 04320u;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(lm_mem_report()->name != NULL &&
	    strstr(lm_mem_report()->name, "host clock") != NULL);
	LM_CHECK(disk.count == 0 && vm.state.vtime == 0);
	/* Nothing changed: no frame taken, no meter counted. */
	LM_CHECK(vm.state.findcore_scan == 04320u);
	LM_CHECK(P(PHT + 03010u) != FIX);
	LM_CHECK(vm.a_memory[0153] == 0 && vm.a_memory[0173] == 0);
}

/* Section 16, "Its first write". */
LM_TEST(pager_first_write_matches_the_worked_example)
{
	lm_q_t q;

	setup();
	put(012345u, 1, false, FIELD_RWF, 04321u);
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(05162403u, 7u) == LM_MEM_OK);
	LM_CHECK(P(PHT + 047002u) == 01205162541u);
	LM_CHECK(P(PHT + 047003u) == 01263204321u);
	LM_CHECK(P(04321u * LM_PAGE_SIZE + 3u) == 7u);
}

/* Section 16, "Aging it", through the replacement scan's emergencies:
 * the PHT1 the write-back sees is the flushable word. */
static void
age_until_flushed(uint32_t depth, lm_q_t flushed, uint32_t emergencies)
{
	uint32_t f;

	setup();
	vm.a_memory[0171] = depth;
	disk.watch = 047002u;
	put(012345u, 1, true, FIELD_RW, 04321u);
	vm.state.findcore_scan = vm.state.aging_scan = 04323u;
	LM_CHECK(lm_pager_findcore(&vm, false, &f) == LM_MEM_OK);
	LM_CHECK(f == 04321u);
	LM_CHECK(disk.count == 1u && disk.watched == flushed);
	LM_CHECK(disk.command == 04011u && disk.block == OFFSET + 012345u);
	LM_CHECK(vm.a_memory[0157] == 1u && vm.a_memory[0160] == 1u);
	LM_CHECK(vm.a_memory[0174] == emergencies);
	LM_CHECK(vm.a_memory[0154] == 1u && vm.a_memory[0177] == 1u &&
	    vm.a_memory[0200] == 1u);
	LM_CHECK(P(PHT + 047002u) == FIX && P(PPD + 04321u) == FREE);
}

LM_TEST(pager_ager_matches_the_worked_example)
{
	age_until_flushed(0, 01205162542u, 2u);
	age_until_flushed(1, 01205162552u, 3u);
}

/* Section 16, "%CREATE-PHYSICAL-PAGE of 7777400". */
LM_TEST(pager_create_frame_matches_the_worked_example)
{
	setup();
	LM_CHECK(lm_pager_create_frame(&vm, 07777400u) == LM_MEM_OK);
	LM_CHECK(P(PHT) == 01277777502u && P(PHT + 1u) == 01250017777u);
	LM_CHECK(P(PPD + 017777u) == 0);
	setup();
	LM_CHECK(lm_pager_create_frame(&vm, 010000000u) == LM_MEM_HALT);
	LM_CHECK(stopped(LM_MEM_HALT, "H12"));
}

LM_TEST(pager_status_faults_make_the_page_normal)
{
	lm_q_t q;
	uint32_t x;

	setup();
	x = put(012345u, 2, false, FIELD_RW, 04000u);
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_OK);
	LM_CHECK((P(PHT + x) & 07u) == 1u && vm.a_memory[0202] == 0);
	setup();
	x = put(012345u, 3, false, FIELD_RW, 04000u);
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_OK);
	LM_CHECK((P(PHT + x) & 07u) == 1u && vm.a_memory[0202] == 1u);
	LM_CHECK(disk.count == 0 && vm.state.vtime == 0);
}

LM_TEST(pager_bad_swap_status_mar_and_mode_flags_stop)
{
	lm_q_t q;

	setup();
	put(012345u, 0, false, FIELD_RW, 04000u);
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_HALT);
	LM_CHECK(stopped(LM_MEM_HALT, "H1") &&
	    lm_mem_report()->access == LM_MEM_PAGER);
	setup();
	put(012345u, 1, false, 01664u, 04000u);	/* map status 6 */
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_MEM_UNIMPLEMENTED, "U1"));
	setup();
	vm.a_memory[A(LM_MVAR_MODE_FLAGS)] = 1u << 9;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_MEM_UNIMPLEMENTED, "U3"));
}

LM_TEST(pager_read_only_write_traps_unless_inhibited)
{
	uint32_t x;
	lm_q_t q;

	setup();
	x = put(012345u, 1, false, FIELD_RO, 04000u);
	LM_CHECK(lm_mem_write(05162400u, 5u) == LM_MEM_TRAP);
	LM_CHECK(stopped(LM_MEM_TRAP, "WRITE-IN-READ-ONLY"));
	LM_CHECK(lm_mem_report()->address == 05162400u);
	LM_CHECK(P(04000u * LM_PAGE_SIZE) == 0 && (P(PHT + x) & 040u) == 0);
	vm.a_memory[A(LM_AVAR_INHIBIT_READ_ONLY)] = NIL_WORD + 1u;
	LM_CHECK(lm_mem_write(05162400u, 5u) == LM_MEM_OK);
	LM_CHECK(P(04000u * LM_PAGE_SIZE) == 5u && (P(PHT + x) & 040u) != 0);
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_OK && q == 5u);
}

LM_TEST(pager_fresh_touch_fills_the_page_without_a_read)
{
	lm_q_t q;

	setup();
	put_dummy(0, 04000u);
	vm.state.findcore_scan = vm.state.aging_scan = 04000u;
	LM_CHECK(lm_pager_touch(&vm, &(insn_t){ 0 }, 05162400u, true));
	LM_CHECK(disk.count == 0 && vm.a_memory[0156] == 1u &&
	    vm.a_memory[0176] == 1u && vm.a_memory[0153] == 1u);
	LM_CHECK(lm_mem_read(05162401u, &q) == LM_MEM_OK && q == 05162401u);
	LM_CHECK(P(PPD + 04000u) == 047002u);
}

LM_TEST(pager_swap_in_appends_pages_of_the_region)
{
	lm_q_t q;

	setup();
	setp(LM_AREA_ORIGIN_REGION_BITS + REGION, FIX | FIELD_RWF << 14 | 2u);
	put_dummy(0, 04000u);
	put_dummy(2, 04001u);
	put_dummy(4, 04002u);
	vm.state.findcore_scan = vm.state.aging_scan = 04000u;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_OK);
	LM_CHECK(disk.nframes == 3u && vm.a_memory[0207] == 2u &&
	    vm.a_memory[0153] == 3u && vm.a_memory[0176] == 1u);
	LM_CHECK(P(0740u) == 02000001u && P(0742u) == 02001000u);
	LM_CHECK((P(PHT + hash(012346u)) & 07u) == 3u);
	LM_CHECK((P(PHT + hash(012347u)) & 07u) == 3u);
}

LM_TEST(pager_write_back_appends_modified_pages)
{
	uint32_t f, next;

	setup();
	put(012345u, 2, true, FIELD_RW, 04000u);
	next = put(012346u, 1, false, FIELD_RW, 04001u);
	put(012347u, 1, false, FIELD_RWF, 04002u);	/* clean, ends it */
	vm.state.findcore_scan = 04000u;
	vm.state.aging_scan = 04000u;
	LM_CHECK(lm_pager_findcore(&vm, false, &f) == LM_MEM_OK && f == 04000u);
	LM_CHECK(disk.nframes == 2u && disk.frames[1] == 04001u);
	LM_CHECK(P(0700u) == 02000001u && P(0701u) == 02000400u);
	LM_CHECK((P(PHT + next) & 040u) == 0);
	LM_CHECK(((P(PHT + next + 1u) >> 20) & 07u) == 3u);
	LM_CHECK(vm.a_memory[0154] == 2u && vm.a_memory[0206] == 1u);
}

LM_TEST(pager_delete_moves_a_colliding_entry_back)
{
	uint32_t x0, x1, p = 0;
	bool done;

	setup();
	x0 = put(012345u, 2, false, FIELD_RO, 04000u);
	/* A page hashing to the same index lands right after. */
	while (p == 012345u || hash(p) != x0)
		p++;
	LM_CHECK(p < 0177777u);
	x1 = put(p, 1, false, FIELD_RW, 04001u);
	LM_CHECK(x1 == (x0 + 2u) % LIMIT);
	LM_CHECK((P(PHT + x1) & 0100u) != 0);
	setp(PPD + 04001u, 0123u << 16 | x1);
	LM_CHECK(lm_pager_evict(&vm, 04000u, &done) == LM_MEM_OK && done);
	LM_CHECK(P(PPD + 04001u) == (0123u << 16 | x0));
	LM_CHECK((P(PHT + x0 + 1u) & 037777u) == 04001u);
	LM_CHECK(P(PHT + x1) == FIX && P(PPD + 04000u) == FREE);
	LM_CHECK(lm_pager_evict(&vm, 04000u, &done) == LM_MEM_OK && !done);
}

LM_TEST(pager_scan_with_only_wired_frames_stops)
{
	uint32_t f;

	setup();
	put(012345u, 5, false, FIELD_RW, 04000u);
	vm.state.findcore_scan = vm.state.aging_scan = 04002u;
	LM_CHECK(lm_pager_findcore(&vm, false, &f) == LM_MEM_HALT);
	LM_CHECK(stopped(LM_MEM_HALT, "H5") && vm.a_memory[0174] == 5u);
}

LM_TEST(pager_swap_in_without_a_partition_stops_before_writing)
{
	lm_q_t q;

	setup();
	lm_pager_attach(&vm, NULL);
	setp(LM_AREA_ORIGIN_REGION_BITS + REGION, FIX | FIELD_RWF << 14 | 2u);
	put_dummy(0, 04000u);
	vm.state.findcore_scan = vm.state.aging_scan = 04000u;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(vm.state.findcore_scan == 04000u && P(PHT) == 01277777502u);
	LM_CHECK(vm.a_memory[0207] == 0);	/* appends count after step 3 */
	LM_CHECK(lm_pager_fault_needs_disk(&vm, 05162400u));
}

LM_TEST(pager_swap_in_with_a_partition_of_size_zero_stops_before_writing)
{
	lm_q_t q;

	setup();
	/* A size of 0 declares none (state contract 6.2, A 315). */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = OFFSET,
	    .transfer = fake_transfer });
	LM_CHECK(lm_pager_partition() == NULL);
	setp(LM_AREA_ORIGIN_REGION_BITS + REGION, FIX | FIELD_RWF << 14 | 2u);
	put_dummy(0, 04000u);
	vm.state.findcore_scan = vm.state.aging_scan = 04000u;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(vm.state.findcore_scan == 04000u && P(PHT) == 01277777502u);
}

LM_TEST(pager_swap_in_without_an_attached_disk_stops_before_writing)
{
	lm_q_t q;

	setup();
	/* A loaded machine: a partition over the disk primitive, no disk. */
	lm_disk_detach();
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = OFFSET,
	    .pages = 0100000u });
	setp(LM_AREA_ORIGIN_REGION_BITS + REGION, FIX | FIELD_RWF << 14 | 2u);
	put_dummy(0, 04000u);
	vm.state.findcore_scan = vm.state.aging_scan = 04000u;
	LM_CHECK(lm_mem_read(05162400u, &q) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(vm.state.findcore_scan == 04000u && P(PHT) == 01277777502u);
	LM_CHECK(vm.a_memory[0207] == 0);	/* appends count after step 3 */
}

LM_TEST(pager_partition_is_the_declaration_until_detached)
{
	const lm_pager_disk_t *p;

	setup();
	p = lm_pager_partition();
	LM_CHECK(p != NULL && p->offset == OFFSET && p->pages == 0100000u &&
	    p->transfer == fake_transfer);
	/* A NULL transfer is the disk primitive's. */
	lm_pager_attach(&vm, &(lm_pager_disk_t){ .offset = 1, .pages = 2 });
	p = lm_pager_partition();
	LM_CHECK(p != NULL && p->transfer == lm_pager_disk_transfer);
	/* Detaching forgets it, so no later machine inherits it. */
	lm_pager_detach();
	LM_CHECK(lm_pager_partition() == NULL);
}

LM_TEST(pager_meta_bits_come_from_the_region)
{
	uint32_t flags = 0;

	setup();
	LM_CHECK(lm_pager_meta_bits(&vm, 012345u, &flags) == LM_MEM_OK);
	LM_CHECK(flags == 0);	/* bits 18 and 19 of 1364 are set */
	setp(LM_AREA_ORIGIN_REGION_BITS + REGION, FIX | 01224u << 14);
	LM_CHECK(lm_pager_meta_bits(&vm, 012345u, &flags) == LM_MEM_OK);
	LM_CHECK(flags == LM_XLATE_OLDSPACE);
	LM_CHECK(lm_pager_meta_bits(&vm, LM_PAGED_LIMIT >> 8, &flags) ==
	    LM_MEM_BAD_ARGUMENT);
}

LM_TEST(pager_table_misc_operations)
{
	bool found, done;
	uint32_t s, swap = 2u, bits = 01464u, x;

	setup();
	x = put(012345u, 1, false, FIELD_RW, 04000u);
	LM_CHECK(lm_pager_page_status(&vm, 05162400u, &found, &s) == LM_MEM_OK);
	LM_CHECK(found && s == 05162541u);
	LM_CHECK(!lm_pager_fault_needs_disk(&vm, 05162400u));
	LM_CHECK(lm_pager_change_status(&vm, 05162400u, &swap, &bits, false,
	    &found) == LM_MEM_OK && found);
	LM_CHECK(P(PHT + x) == 01205162502u && P(PHT + x + 1u) == 01263204000u);
	LM_CHECK(lm_pager_page_status(&vm, 05163000u, &found, &s) == LM_MEM_OK &&
	    !found);
	LM_CHECK(lm_pager_page_status(&vm, 077777400u, &found, &s) ==
	    LM_MEM_HALT && stopped(LM_MEM_HALT, "H15"));
	LM_CHECK(lm_pager_page_in(&vm, 04001u, 012346u, &done) == LM_MEM_OK &&
	    done);
	LM_CHECK(P(PHT + hash(012346u) + 1u) == (FIX | FIELD_RWF << 14 | 04001u));
	LM_CHECK(lm_pager_page_in(&vm, 04001u, 012346u, &done) == LM_MEM_OK &&
	    !done);
	LM_CHECK(lm_pager_page_in(&vm, FRAMES, 012347u, &done) == LM_MEM_HALT);
}
