/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#include <stddef.h>
#include <stdint.h>

#include "lm/disk_layout.h"
#include "lm/mem.h"
#include "lm/wired.h"
#include "lm_test.h"

#define FRAMES 4u
#define PAGED_PAGES (LM_PAGED_LIMIT >> LM_PAGE_BITS)
#define FIX(n) lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, (n))
/* The first A-memory window word past the M-memory: the A-memory slot. */
#define A_MEMORY_VA (LM_WINDOW_BASE + LM_M_MEMORY_WORDS)

static lm_vaddr_t
va_of(uint32_t page, uint32_t offset)
{
	return (page << LM_PAGE_BITS) | offset;
}

static lm_paddr_t
pa_of(uint32_t frame, uint32_t offset)
{
	return (frame << LM_PAGE_BITS) | offset;
}

/*
 * A fresh store of `frames` frames with no page hash table and every paged
 * page wired, so any page may be set from no table entry. The funnel does
 * not check that a wired page is in the frame of its own number.
 */
static void
init_wired(uint32_t frames)
{
	LM_CHECK(lm_mem_init(frames) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_page_table(0, 0, 0, PAGED_PAGES) == LM_MEM_OK);
}

/* A fresh store of FRAMES frames with `page` mapped to `frame`. */
static void
setup(uint32_t page, uint32_t frame, lm_xlate_access_t access)
{
	init_wired(FRAMES);
	LM_CHECK(lm_xlate_set(page, lm_xlate_entry(frame, access, 0),
	    LM_XLATE_UNHASHED) == LM_MEM_OK);
}

static bool
report_is(lm_mem_status_t status, lm_mem_access_t access, uint32_t address,
    uint32_t detail)
{
	const lm_mem_report_t *r = lm_mem_report();

	return r->status == status && r->access == access &&
	    r->address == address && r->detail == detail;
}

/* A device that records its last call and holds one register. */
typedef struct recorder {
	uint32_t calls;
	lm_device_op_t op;
	lm_vaddr_t vaddr;
	lm_q_t reg;
	bool refuse;
	bool write_store; /* on a write, also store reg at physical word 0 */
} recorder_t;

static bool
record(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	recorder_t *rec = ctx;

	rec->calls++;
	rec->op = op;
	rec->vaddr = vaddr;
	if (rec->refuse)
		return false;
	if (op == LM_DEVICE_READ) {
		*word = rec->reg;
	} else {
		rec->reg = *word;
		if (rec->write_store)
			return lm_mem_write_phys(0, *word) == LM_MEM_OK;
	}
	return true;
}

LM_TEST(mem_init_accepts_powers_of_two_up_to_the_limit)
{
	LM_CHECK(lm_mem_init(1) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_words() == LM_PAGE_SIZE);
	init_wired(LM_STORE_MAX_FRAMES);
	LM_CHECK(lm_mem_store_words() == LM_STORE_MAX_FRAMES * LM_PAGE_SIZE);
	LM_CHECK(lm_mem_write_phys(lm_mem_store_words() - 1, FIX(7)) ==
	    LM_MEM_OK);
	LM_CHECK(lm_xlate_set(0, lm_xlate_entry(LM_STORE_MAX_FRAMES - 1,
	    LM_XLATE_READ_WRITE, 0), LM_XLATE_UNHASHED) == LM_MEM_OK);
	lm_q_t q = 0;
	LM_CHECK(lm_mem_read(LM_PAGE_SIZE - 1, &q) == LM_MEM_OK && q == FIX(7));
}

LM_TEST(mem_init_rejects_bad_sizes_and_keeps_the_store)
{
	static const uint32_t bad[] = {
		0, 3, 6, LM_STORE_MAX_FRAMES - 1, LM_STORE_MAX_FRAMES * 2,
		UINT32_C(0x80000000), UINT32_MAX,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		LM_CHECK(lm_mem_init(bad[i]) == LM_MEM_BAD_ARGUMENT);
		LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, bad[i]));
		LM_CHECK(lm_mem_store_words() == FRAMES * LM_PAGE_SIZE);
	}
}

LM_TEST(mem_init_clears_store_xlate_and_devices)
{
	recorder_t rec = { 0 };
	lm_q_t q = 1;

	setup(1, 2, LM_XLATE_READ_WRITE);
	LM_CHECK(lm_mem_write(va_of(1, 3), FIX(5)) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, record, &rec,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 0);
	LM_CHECK(lm_mem_read_phys(pa_of(2, 3), &q) == LM_MEM_OK && q == 0);
	LM_CHECK(lm_mem_read(va_of(1, 3), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_read(A_MEMORY_VA, &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(rec.calls == 0);
}

LM_TEST(mem_raw_access_hits_the_mapped_frame)
{
	lm_q_t q = 0;
	lm_q_t odd = lm_q_make(LM_CDR_ERROR, 31, LM_Q_POINTER_MASK);

	setup(7, 3, LM_XLATE_READ_WRITE);
	LM_CHECK(lm_mem_write(va_of(7, 0), FIX(1)) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(7, 255), odd) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(pa_of(3, 0), &q) == LM_MEM_OK && q == FIX(1));
	LM_CHECK(lm_mem_read_phys(pa_of(3, 255), &q) == LM_MEM_OK && q == odd);
	LM_CHECK(lm_mem_read(va_of(7, 255), &q) == LM_MEM_OK && q == odd);
	LM_CHECK(lm_mem_write_phys(pa_of(3, 9), FIX(9)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(7, 9), &q) == LM_MEM_OK && q == FIX(9));
}

/*
 * Pages 0-7 wired, no page hash table: a miss above the wired size is a
 * page fault, one below it is filled from the wired size.
 */
LM_TEST(mem_unmapped_page_is_a_page_fault)
{
	lm_q_t q = 123;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_page_table(0, 0, 0, 8) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(7, lm_xlate_entry(3, LM_XLATE_READ_WRITE, 0),
	    LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(8, 1), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(q == 123);
	LM_CHECK(report_is(LM_MEM_PAGE_FAULT, LM_MEM_RAW_READ, va_of(8, 1), 8));
	LM_CHECK(lm_mem_write(va_of(9, 255), FIX(1)) == LM_MEM_PAGE_FAULT);
	LM_CHECK(report_is(LM_MEM_PAGE_FAULT, LM_MEM_RAW_WRITE, va_of(9, 255),
	    9));
	LM_CHECK(lm_mem_report()->word == FIX(1));
	LM_CHECK(lm_mem_store_count() == 0);
	/* A wired page's miss reads the frame of its own number... */
	LM_CHECK(lm_mem_write_phys(pa_of(2, 5), FIX(25)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(2, 5), &q) == LM_MEM_OK && q == FIX(25));
	LM_CHECK(lm_mem_write(va_of(2, 6), FIX(26)) == LM_MEM_OK);
	/* ...and a wired page past the store stops on the frame. */
	LM_CHECK(lm_xlate_set(7, 0, LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(7, 0), &q) == LM_MEM_BAD_PADDR);
	LM_CHECK(report_is(LM_MEM_BAD_PADDR, LM_MEM_RAW_READ, va_of(7, 0),
	    pa_of(7, 0)));
}

LM_TEST(mem_read_only_page_refuses_writes)
{
	lm_q_t q = 0;

	setup(2, 1, LM_XLATE_READ_ONLY);
	LM_CHECK(lm_mem_write_phys(pa_of(1, 4), FIX(4)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(2, 4), &q) == LM_MEM_OK && q == FIX(4));
	LM_CHECK(lm_mem_write(va_of(2, 4), FIX(5)) == LM_MEM_WRITE_FAULT);
	LM_CHECK(report_is(LM_MEM_WRITE_FAULT, LM_MEM_RAW_WRITE, va_of(2, 4),
	    2));
	LM_CHECK(lm_mem_write_typed(va_of(2, 4), LM_KIND_TRANSPORT_WRITE,
	    FIX(5), NULL) == LM_MEM_WRITE_FAULT);
	LM_CHECK(lm_mem_read_phys(pa_of(1, 4), &q) == LM_MEM_OK && q == FIX(4));
	LM_CHECK(lm_mem_store_count() == 1);
}

LM_TEST(mem_paged_space_ends_at_the_paged_limit)
{
	lm_q_t q = 0;

	setup(PAGED_PAGES - 1, 0, LM_XLATE_READ_WRITE);
	LM_CHECK(lm_mem_write(LM_PAGED_LIMIT - 1, FIX(3)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(pa_of(0, 255), &q) == LM_MEM_OK && q == FIX(3));
	LM_CHECK(lm_mem_read(LM_PAGED_LIMIT, &q) == LM_MEM_GAP);
	LM_CHECK(report_is(LM_MEM_GAP, LM_MEM_RAW_READ, LM_PAGED_LIMIT, 0));
	LM_CHECK(lm_xlate_set(PAGED_PAGES, lm_xlate_entry(0,
	    LM_XLATE_READ_WRITE, 0), LM_XLATE_UNHASHED) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(LM_VIRTUAL_PAGES - 1, lm_xlate_entry(0,
	    LM_XLATE_READ_WRITE, 0), LM_XLATE_UNHASHED) == LM_MEM_BAD_ARGUMENT);
}

/*
 * E4: the gap is 76776000-76777777 (the A-memory window's 24-bit form,
 * physical memory on the CADR) and 100000000-176775777 (the bit-24 twins
 * of the paged space). Each edge stops for every access.
 */
LM_TEST(mem_gap_stops_at_every_edge)
{
	static const lm_vaddr_t gap[] = {
		076776000, 076776037, 076776040, 076777777, 0100000000,
		0100000400, 0176775777,
	};
	lm_q_t q = 0;

	LM_CHECK(LM_PAGED_LIMIT == 076776000 && LM_WINDOW_BASE == 0176776000);
	setup(1, 1, LM_XLATE_READ_WRITE);
	for (size_t i = 0; i < sizeof(gap) / sizeof(gap[0]); i++) {
		LM_CHECK(lm_mem_read(gap[i], &q) == LM_MEM_GAP);
		LM_CHECK(lm_mem_write(gap[i], FIX(1)) == LM_MEM_GAP);
		LM_CHECK(lm_mem_read_typed(gap[i], LM_KIND_TRANSPORT,
		    &q, NULL) == LM_MEM_GAP);
		LM_CHECK(lm_mem_write_typed(gap[i], LM_KIND_TRANSPORT_WRITE,
		    FIX(1), NULL) == LM_MEM_GAP);
		LM_CHECK(report_is(LM_MEM_GAP, LM_MEM_TYPED_WRITE, gap[i], 0));
	}
	LM_CHECK(lm_mem_store_count() == 0);
}

LM_TEST(mem_vaddr_of_keeps_the_whole_pointer_field)
{
	LM_CHECK(lm_vaddr_of(lm_q_make(LM_CDR_NEXT, LM_DTP_LIST, 0x123)) == 0x123);
	LM_CHECK(lm_vaddr_of(UINT32_MAX) == LM_VADDR_LIMIT - 1);
	LM_CHECK(lm_vaddr_of(lm_q_make(0, LM_DTP_LOCATIVE, LM_WINDOW_BASE)) ==
	    LM_WINDOW_BASE);
}

/* The calls made to all LM_DEVICE_SLOTS recorders. */
static uint32_t
total_calls(const recorder_t *rec)
{
	uint32_t calls = 0;

	for (uint32_t s = 0; s < LM_DEVICE_SLOTS; s++)
		calls += rec[s].calls;
	return calls;
}

/*
 * Design 4.3 and E4: every edge of each window and of its 24-bit form
 * reaches the window's handler, which sees the 25-bit address; the
 * A-memory window's first 40 (octal) words are the M-memory's slot.
 */
LM_TEST(mem_windows_and_their_24_bit_forms_route_to_their_slots)
{
	static const struct {
		lm_vaddr_t va;
		uint32_t slot;
		lm_vaddr_t seen;
	} cases[] = {
		{ 0176776000, LM_DEVICE_M_MEMORY, 0176776000 },
		{ 0176776037, LM_DEVICE_M_MEMORY, 0176776037 },
		{ 0176776040, LM_WINDOW_A_MEMORY, 0176776040 },
		{ 0176777777, LM_WINDOW_A_MEMORY, 0176777777 },
		{ 0177000000, LM_WINDOW_IO_SPACE, 0177000000 },
		{ 0177377777, LM_WINDOW_IO_SPACE, 0177377777 },
		{ 0177400000, LM_WINDOW_UNIBUS, 0177400000 },
		{ 0177777777, LM_WINDOW_UNIBUS, 0177777777 },
		{ 077000000, LM_WINDOW_IO_SPACE, 0177000000 },
		{ 077377777, LM_WINDOW_IO_SPACE, 0177377777 },
		{ 077400000, LM_WINDOW_UNIBUS, 0177400000 },
		{ 077777777, LM_WINDOW_UNIBUS, 0177777777 },
	};
	recorder_t rec[LM_DEVICE_SLOTS] = { { 0 } };
	lm_q_t q = 0;

	LM_CHECK(LM_M_MEMORY_WORDS == 040 && LM_VADDR_LIMIT == 0200000000);
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	for (uint32_t s = 0; s < LM_DEVICE_SLOTS; s++) {
		rec[s].reg = FIX(s);
		LM_CHECK(lm_mem_set_device(s, record, &rec[s],
		    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	}
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		uint32_t slot = cases[i].slot;
		uint32_t calls = total_calls(rec);

		LM_CHECK(lm_mem_read(cases[i].va, &q) == LM_MEM_OK);
		LM_CHECK(q == FIX(slot) && rec[slot].vaddr == cases[i].seen);
		LM_CHECK(rec[slot].op == LM_DEVICE_READ);
		LM_CHECK(lm_mem_write(cases[i].va, FIX(9)) == LM_MEM_OK);
		LM_CHECK(rec[slot].op == LM_DEVICE_WRITE);
		LM_CHECK(rec[slot].reg == FIX(9) && rec[slot].vaddr ==
		    cases[i].seen);
		rec[slot].reg = FIX(slot);
		/* No other slot was called. */
		LM_CHECK(total_calls(rec) == calls + 2u);
	}
	LM_CHECK(lm_mem_store_count() == 0);
}

/* A stop at a 24-bit form reports the address the access named. */
LM_TEST(mem_window_24_bit_form_reports_the_address_named)
{
	lm_q_t q = 0;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(077400002, &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(report_is(LM_MEM_NO_DEVICE, LM_MEM_RAW_READ, 077400002,
	    LM_WINDOW_UNIBUS));
	LM_CHECK(lm_mem_write(0176776005, FIX(1)) == LM_MEM_NO_DEVICE);
	LM_CHECK(report_is(LM_MEM_NO_DEVICE, LM_MEM_RAW_WRITE, 0176776005,
	    LM_DEVICE_M_MEMORY));
}

LM_TEST(mem_addresses_past_the_pointer_field_stop)
{
	static const lm_vaddr_t bad[] = { LM_VADDR_LIMIT, UINT32_MAX };
	lm_q_t q = 0;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		LM_CHECK(lm_mem_read(bad[i], &q) == LM_MEM_BAD_VADDR);
		LM_CHECK(lm_mem_write(bad[i], 0) == LM_MEM_BAD_VADDR);
		LM_CHECK(report_is(LM_MEM_BAD_VADDR, LM_MEM_RAW_WRITE, bad[i], 0));
	}
}

LM_TEST(mem_default_device_and_refusing_handler_stop)
{
	recorder_t rec = { .refuse = true };
	lm_q_t q = 5;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(A_MEMORY_VA + 3, &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(report_is(LM_MEM_NO_DEVICE, LM_MEM_RAW_READ, A_MEMORY_VA + 3,
	    LM_WINDOW_A_MEMORY));
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, record, &rec,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(A_MEMORY_VA, &q) == LM_MEM_DEVICE_ERROR);
	LM_CHECK(q == 5 && rec.calls == 1);
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, NULL, &rec,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(A_MEMORY_VA, 0) == LM_MEM_NO_DEVICE);
	LM_CHECK(rec.calls == 1);
	LM_CHECK(lm_mem_set_device(LM_DEVICE_SLOTS, record, &rec,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0,
	    LM_DEVICE_SLOTS));
	/* A reads value that is not an lm_device_reads_t installs nothing. */
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, record, &rec,
	    (lm_device_reads_t)2) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0,
	    LM_WINDOW_A_MEMORY));
	LM_CHECK(lm_mem_write(A_MEMORY_VA, 0) == LM_MEM_NO_DEVICE);
}

LM_TEST(mem_device_page_calls_its_slot)
{
	recorder_t rec = { .reg = FIX(77) };
	lm_q_t q = 0;
	uint32_t slot = LM_DEVICE_SLOTS - 1;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(9, lm_xlate_entry(slot, LM_XLATE_READ_ONLY,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(9, 4), &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(report_is(LM_MEM_NO_DEVICE, LM_MEM_RAW_READ, va_of(9, 4), slot));
	LM_CHECK(lm_mem_set_device(slot, record, &rec,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(9, 4), &q) == LM_MEM_OK && q == FIX(77));
	LM_CHECK(rec.vaddr == va_of(9, 4));
	LM_CHECK(lm_mem_read_typed(va_of(9, 4), LM_KIND_TRANSPORT,
	    &q, NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(9, 4), 0) == LM_MEM_WRITE_FAULT);
	LM_CHECK(rec.calls == 2);
	LM_CHECK(lm_xlate_set(9, lm_xlate_entry(slot, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(9, 4), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_UNSUPPORTED);
	LM_CHECK(report_is(LM_MEM_UNSUPPORTED, LM_MEM_TYPED_WRITE, va_of(9, 4),
	    slot));
	LM_CHECK(rec.calls == 2);
}

/*
 * A typed write reads through a device declared to have pure reads, then
 * writes there with the word read's CDR code; reinstalled without the
 * declaration, the same device stops it again before any call, as does a
 * forward from the pure device to it. An empty slot has no device.
 */
LM_TEST(mem_typed_write_reads_through_a_device_with_pure_reads)
{
	recorder_t rec = { .reg = lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 77) };
	uint32_t slot = 5;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(9, lm_xlate_entry(slot, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(slot, record, &rec, LM_DEVICE_READS_PURE) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(9, 4), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_OK);
	LM_CHECK(rec.calls == 2 && rec.op == LM_DEVICE_WRITE &&
	    rec.vaddr == va_of(9, 4));
	LM_CHECK(rec.reg == lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 1));
	LM_CHECK(lm_mem_set_device(slot, record, &rec,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(9, 4), LM_KIND_TRANSPORT_WRITE,
	    FIX(2), NULL) == LM_MEM_UNSUPPORTED);
	LM_CHECK(rec.calls == 2);

	recorder_t pure = { .reg = lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_ONE_Q_FORWARD, va_of(9, 4)) };

	LM_CHECK(lm_xlate_set(10, lm_xlate_entry(slot + 1, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(slot + 1, record, &pure,
	    LM_DEVICE_READS_PURE) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(10, 0), LM_KIND_TRANSPORT_WRITE,
	    FIX(3), NULL) == LM_MEM_UNSUPPORTED);
	LM_CHECK(report_is(LM_MEM_UNSUPPORTED, LM_MEM_TYPED_WRITE, va_of(9, 4),
	    slot));
	LM_CHECK(pure.calls == 1 && pure.op == LM_DEVICE_READ);
	LM_CHECK(rec.calls == 2);
	LM_CHECK(lm_mem_set_device(slot, NULL, NULL, LM_DEVICE_READS_MAY_ACT) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(9, 4), LM_KIND_TRANSPORT_WRITE,
	    FIX(4), NULL) == LM_MEM_NO_DEVICE);
}

LM_TEST(mem_xlate_set_rejects_malformed_entries)
{
	const lm_xlate_t bad[] = {
		lm_xlate_entry(FRAMES, LM_XLATE_READ_WRITE, 0),
		lm_xlate_entry(LM_DEVICE_SLOTS, LM_XLATE_READ_WRITE, LM_XLATE_DEVICE),
		lm_xlate_entry(0, LM_XLATE_READ_WRITE, 0) | 0x80000000u,
		3u << LM_XLATE_ACCESS_POS,
		lm_xlate_entry(1, LM_XLATE_NONE, 0),
		lm_xlate_entry(0, LM_XLATE_NONE, LM_XLATE_CODE),
	};
	lm_q_t q = 0;

	setup(3, 1, LM_XLATE_READ_WRITE);
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
		LM_CHECK(lm_xlate_set(3, bad[i], LM_XLATE_UNHASHED) == LM_MEM_BAD_ARGUMENT);
		LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 3, bad[i]));
	}
	LM_CHECK(lm_mem_read(va_of(3, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(3, lm_xlate_entry(FRAMES - 1, LM_XLATE_READ_WRITE,
	    LM_XLATE_OLDSPACE | LM_XLATE_CODE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(3, 1), FIX(2)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(pa_of(FRAMES - 1, 1), &q) == LM_MEM_OK &&
	    q == FIX(2));
}

LM_TEST(mem_physical_access_is_bounded_by_the_store)
{
	lm_q_t q = 9;
	lm_paddr_t last = FRAMES * LM_PAGE_SIZE - 1;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(last, FIX(1)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(last, &q) == LM_MEM_OK && q == FIX(1));
	LM_CHECK(lm_mem_read_phys(last + 1, &q) == LM_MEM_BAD_PADDR);
	LM_CHECK(report_is(LM_MEM_BAD_PADDR, LM_MEM_PHYS_READ, last + 1,
	    last + 1));
	LM_CHECK(lm_mem_write_phys(last + 1, 0) == LM_MEM_BAD_PADDR);
	LM_CHECK(lm_mem_write_phys(UINT32_MAX, 0) == LM_MEM_BAD_PADDR);
	LM_CHECK(lm_mem_read_phys(LM_STORE_MAX_FRAMES * LM_PAGE_SIZE, &q) ==
	    LM_MEM_BAD_PADDR);
	LM_CHECK(q == FIX(1) && lm_mem_store_count() == 1);
}

/* A FEF at page 4 offset 250 whose words straddle into page 5. */
#define FEF_VA va_of(4, 250)

static void
setup_fef(void)
{
	setup(4, 0, LM_XLATE_READ_ONLY);
	LM_CHECK(lm_xlate_set(5, lm_xlate_entry(1, LM_XLATE_READ_ONLY,
	    LM_XLATE_CODE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	for (uint32_t w = 0; w < 10; w++) {
		lm_paddr_t pa = w < 6 ? pa_of(0, 250 + w) : pa_of(1, w - 6);

		LM_CHECK(lm_mem_write_phys(pa, (0x1000u + 2 * w + 1) << 16 |
		    (0x1000u + 2 * w)) == LM_MEM_OK);
	}
}

LM_TEST(mem_code_fetch_selects_halves_within_the_bound)
{
	uint16_t h = 0;

	setup_fef();
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 0, 20, &h) == LM_MEM_OK && h == 0x1000);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 1, 20, &h) == LM_MEM_OK && h == 0x1001);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 12, 20, &h) == LM_MEM_OK && h == 0x100c);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 19, 20, &h) == LM_MEM_OK && h == 0x1013);
	h = 0xbeef;
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 20, 20, &h) == LM_MEM_CODE_BOUND);
	LM_CHECK(report_is(LM_MEM_CODE_BOUND, LM_MEM_CODE_FETCH, FEF_VA, 20));
	LM_CHECK(lm_mem_fetch_code(FEF_VA, UINT32_MAX, 20, &h) ==
	    LM_MEM_CODE_BOUND);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 0, 0, &h) == LM_MEM_CODE_BOUND);
	LM_CHECK(h == 0xbeef);
}

/*
 * The running-word guard refuses every store into the physical word the
 * last code fetch read, through a virtual alias or by its physical
 * address, before writing; other words, and every word once it is off or
 * after a fetch that read none, are written.
 */
LM_TEST(mem_guard_refuses_stores_into_the_fetched_word_by_any_path)
{
	uint16_t h = 0;
	lm_q_t q = 0;

	setup_fef();
	LM_CHECK(lm_xlate_set(6, lm_xlate_entry(0, LM_XLATE_READ_WRITE, 0),
	    LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 0, 20, &h) == LM_MEM_OK);
	lm_mem_guard_fetched_word(true);
	LM_CHECK(lm_mem_write(va_of(6, 250), FIX(1)) == LM_MEM_RUNNING_WORD);
	LM_CHECK(report_is(LM_MEM_RUNNING_WORD, LM_MEM_RAW_WRITE, va_of(6, 250),
	    pa_of(0, 250)));
	LM_CHECK(lm_mem_write_phys(pa_of(0, 250), FIX(1)) == LM_MEM_RUNNING_WORD);
	LM_CHECK(lm_mem_read_phys(pa_of(0, 250), &q) == LM_MEM_OK &&
	    q == (0x1001u << 16 | 0x1000u));
	LM_CHECK(lm_mem_write_phys(pa_of(0, 251), FIX(2)) == LM_MEM_OK);
	lm_mem_guard_fetched_word(false);
	LM_CHECK(lm_mem_write_phys(pa_of(0, 250), FIX(1)) == LM_MEM_OK);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 20, 20, &h) == LM_MEM_CODE_BOUND);
	lm_mem_guard_fetched_word(true);
	LM_CHECK(lm_mem_write_phys(pa_of(0, 250), FIX(3)) == LM_MEM_OK);
	lm_mem_guard_fetched_word(false);
}

LM_TEST(mem_code_fetch_stops_outside_the_address_space)
{
	uint16_t h = 0;

	setup_fef();
	/* Within the bound, but the word lies past the mapped pages. */
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 20, 40, &h) == LM_MEM_OK);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 2 * 262, 1000, &h) ==
	    LM_MEM_BAD_PADDR);
	LM_CHECK(report_is(LM_MEM_BAD_PADDR, LM_MEM_CODE_FETCH, va_of(6, 0),
	    pa_of(6, 0)));
	LM_CHECK(lm_mem_fetch_code(LM_VADDR_LIMIT - 1, 2, UINT32_MAX, &h) ==
	    LM_MEM_BAD_VADDR);
	LM_CHECK(report_is(LM_MEM_BAD_VADDR, LM_MEM_CODE_FETCH,
	    LM_VADDR_LIMIT - 1, 2));
	LM_CHECK(lm_mem_fetch_code(UINT32_MAX, UINT32_MAX - 1, UINT32_MAX, &h) ==
	    LM_MEM_BAD_VADDR);
	LM_CHECK(lm_mem_fetch_code(LM_PAGED_LIMIT - 1, 2, 4, &h) == LM_MEM_GAP);
}

LM_TEST(mem_every_write_path_ends_in_the_store_routine)
{
	recorder_t rec = { .write_store = true };
	lm_q_t q = 0;

	setup(1, 1, LM_XLATE_READ_WRITE);
	LM_CHECK(lm_xlate_set(2, lm_xlate_entry(3, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(3, record, &rec, LM_DEVICE_READS_MAY_ACT) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 0);
	LM_CHECK(lm_mem_write(va_of(1, 0), FIX(1)) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 1);
	LM_CHECK(lm_mem_write_typed(va_of(1, 0), LM_KIND_TRANSPORT_WRITE,
	    FIX(2), NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 2);
	LM_CHECK(lm_mem_write_phys(pa_of(1, 1), FIX(3)) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 3);
	/* A device's own store goes through lm_mem_write_phys too. */
	LM_CHECK(lm_mem_write(va_of(2, 0), FIX(4)) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 4);
	LM_CHECK(lm_mem_read_phys(0, &q) == LM_MEM_OK && q == FIX(4));
	/* Reads, code fetches and stopped writes store nothing. */
	uint16_t h;
	LM_CHECK(lm_mem_read(va_of(1, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_typed(va_of(1, 0), LM_KIND_TRANSPORT,
	    &q, NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_fetch_code(va_of(1, 0), 0, 1, &h) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(5, 0), 0) == LM_MEM_BAD_PADDR);
	LM_CHECK(lm_mem_write_phys(FRAMES * LM_PAGE_SIZE, 0) == LM_MEM_BAD_PADDR);
	LM_CHECK(lm_mem_store_count() == 4);
}

LM_TEST(mem_typed_write_keeps_the_destination_cdr_code)
{
	lm_q_t q = 0;

	setup(1, 1, LM_XLATE_READ_WRITE);
	LM_CHECK(lm_mem_write(va_of(1, 0), lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 1)) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(1, 0), LM_KIND_TRANSPORT_WRITE,
	    lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 42), NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(1, 0), &q) == LM_MEM_OK);
	LM_CHECK(q == lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 42));
	/* The value's own type is not checked: only the destination's. */
	LM_CHECK(lm_mem_write_typed(va_of(1, 0), LM_KIND_TRANSPORT_WRITE,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_LIST, 7), NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(1, 0), &q) == LM_MEM_OK);
	LM_CHECK(q == lm_q_make(LM_CDR_NEXT, LM_DTP_LIST, 7));
}

LM_TEST(mem_strerror_names_every_status)
{
	for (int s = LM_MEM_OK; s <= LM_MEM_BAD_ARGUMENT; s++) {
		const char *msg = lm_mem_strerror((lm_mem_status_t)s);

		LM_CHECK(msg != NULL && msg[0] != '\0');
		LM_CHECK(msg != lm_mem_strerror(
		    (lm_mem_status_t)(LM_MEM_BAD_ARGUMENT + 1)));
	}
}

LM_TEST(mem_xlate_entry_refuses_values_that_do_not_fit)
{
	LM_CHECK(lm_xlate_entry(LM_XLATE_FRAME_MASK + 1, LM_XLATE_READ_WRITE, 0) ==
	    LM_XLATE_INVALID);
	LM_CHECK(lm_xlate_entry(0x10003, LM_XLATE_READ_ONLY, 0) ==
	    LM_XLATE_INVALID);
	LM_CHECK(lm_xlate_entry(0, (lm_xlate_access_t)3, 0) == LM_XLATE_INVALID);
	LM_CHECK(lm_xlate_entry(0, LM_XLATE_READ_WRITE, 0x80000000u) ==
	    LM_XLATE_INVALID);
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(1, LM_XLATE_INVALID, LM_XLATE_UNHASHED) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(1, lm_xlate_entry(0x10003, LM_XLATE_READ_WRITE,
	    0), LM_XLATE_UNHASHED) == LM_MEM_BAD_ARGUMENT);
}

/* A device that tries a virtual and a physical access from its handler. */
typedef struct nested {
	lm_mem_status_t virtual_status;
	lm_mem_status_t physical_status;
} nested_t;

static bool
nest(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	nested_t *n = ctx;
	lm_q_t q = 0;

	(void)op;
	n->virtual_status = lm_mem_read(vaddr, &q);
	n->physical_status = lm_mem_read_phys(0, &q);
	*word = q;
	return true;
}

LM_TEST(mem_device_handler_may_only_access_physical_memory)
{
	nested_t n = { LM_MEM_OK, LM_MEM_BAD_ARGUMENT };
	lm_q_t q = 0;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(0, FIX(6)) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, nest, &n,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(A_MEMORY_VA, &q) == LM_MEM_OK && q == FIX(6));
	LM_CHECK(n.virtual_status == LM_MEM_UNSUPPORTED);
	LM_CHECK(n.physical_status == LM_MEM_OK);
	/* The guard ends with the handler. */
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, NULL, NULL,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(A_MEMORY_VA, &q) == LM_MEM_NO_DEVICE);
}

static bool
scribble_and_refuse(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr,
    lm_q_t *word)
{
	(void)ctx;
	(void)op;
	(void)vaddr;
	*word = FIX(99);
	return false;
}

LM_TEST(mem_refused_device_write_reports_the_word_given)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(LM_WINDOW_IO_SPACE, scribble_and_refuse,
	    NULL, LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(LM_WINDOW_BASE + 1024, FIX(1)) ==
	    LM_MEM_DEVICE_ERROR);
	LM_CHECK(report_is(LM_MEM_DEVICE_ERROR, LM_MEM_RAW_WRITE,
	    LM_WINDOW_BASE + 1024, LM_WINDOW_IO_SPACE));
	LM_CHECK(lm_mem_report()->word == FIX(1));
}

/*
 * The page hash table (design.md 4.3): a table of 8 entries at the start
 * of frame PHT_FRAME, with pages below WIRED wired. Wired page 1 and the
 * table's own page are set from no table entry; backed pages 10 and 11
 * from entries 2 and 5, which name them.
 */
#define PHT_FRAME 3u
#define PHT_ENTRIES 8u
#define WIRED 4u
#define RW(frame) lm_xlate_entry((frame), LM_XLATE_READ_WRITE, 0)
#define NAMES(page) FIX((page) << LM_PHT_VIRTUAL_PAGE_POS)

static lm_vaddr_t
pht_word(uint32_t entry, uint32_t word)
{
	return va_of(PHT_FRAME, entry * LM_PHT_ENTRY_WORDS + word);
}

/*
 * Stores `names` in the virtual page word of table entry `entry`; it
 * drops the backed page the entry named before, as every store does.
 */
static void
name_page(uint32_t entry, lm_q_t names)
{
	LM_CHECK(lm_mem_write_phys(pa_of(PHT_FRAME, entry * LM_PHT_ENTRY_WORDS +
	    LM_PHT_VIRTUAL_PAGE_WORD), names) == LM_MEM_OK);
}

static void
setup_pht(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_page_table(pa_of(PHT_FRAME, 0), PHT_ENTRIES, 0,
	    WIRED) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(PHT_FRAME, RW(PHT_FRAME), LM_XLATE_UNHASHED) ==
	    LM_MEM_OK);
	LM_CHECK(lm_xlate_set(1, RW(1), LM_XLATE_UNHASHED) == LM_MEM_OK);
	name_page(2, NAMES(10));
	name_page(5, NAMES(11));
	LM_CHECK(lm_xlate_set(10, RW(1), 2) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(11, RW(2), 5) == LM_MEM_OK);
}

/* Whether page's translation is readable (true) or a miss (false). */
static bool
mapped(uint32_t page)
{
	lm_q_t q = 0;
	lm_mem_status_t status = lm_mem_read(va_of(page, 7), &q);

	LM_CHECK(status == LM_MEM_OK || status == LM_MEM_PAGE_FAULT);
	return status == LM_MEM_OK;
}

LM_TEST(mem_page_table_write_drops_the_page_its_entry_named)
{
	setup_pht();
	LM_CHECK(mapped(10) && mapped(11) && mapped(1) && mapped(PHT_FRAME));
	uint64_t stores = lm_mem_store_count();
	/* A word of entry 2 that does not hold the virtual page drops the page
	 * the entry names, and only it. */
	LM_CHECK(LM_PHT_VIRTUAL_PAGE_WORD != LM_PHT_ENTRY_WORDS - 1u);
	LM_CHECK(lm_mem_write(pht_word(2, LM_PHT_ENTRY_WORDS - 1u), FIX(0)) ==
	    LM_MEM_OK);
	LM_CHECK(!mapped(10) && mapped(11) && mapped(1) && mapped(PHT_FRAME));
	LM_CHECK(report_is(LM_MEM_PAGE_FAULT, LM_MEM_RAW_READ, va_of(10, 7), 10));
	/* The write itself reached the table. */
	LM_CHECK(lm_mem_store_count() == stores + 1u);
	/* Rewriting entry 5 to name page 13 drops page 11, the page it named
	 * before; 11 can no longer be set from it, 13 can. */
	LM_CHECK(lm_mem_write(pht_word(5, LM_PHT_VIRTUAL_PAGE_WORD), NAMES(13)) ==
	    LM_MEM_OK);
	LM_CHECK(!mapped(11));
	LM_CHECK(lm_xlate_set(11, RW(2), 5) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(13, RW(2), 5) == LM_MEM_OK && mapped(13));
	/* Words just outside the table drop nothing; its last word drops the
	 * page its last entry names. */
	name_page(PHT_ENTRIES - 1u, NAMES(14));
	LM_CHECK(lm_xlate_set(14, RW(1), PHT_ENTRIES - 1u) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(pa_of(PHT_FRAME, 0) - 1u, FIX(0)) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(pa_of(PHT_FRAME,
	    PHT_ENTRIES * LM_PHT_ENTRY_WORDS), FIX(0)) == LM_MEM_OK);
	LM_CHECK(mapped(13) && mapped(14));
	LM_CHECK(lm_mem_write_phys(pa_of(PHT_FRAME,
	    PHT_ENTRIES * LM_PHT_ENTRY_WORDS - 1u), FIX(0)) == LM_MEM_OK);
	LM_CHECK(mapped(13) && !mapped(14));
}

LM_TEST(mem_page_table_every_write_path_drops)
{
	setup_pht();
	/* Physical (a disk transfer, say): entry 5 drops page 11. */
	LM_CHECK(lm_mem_write_phys(pa_of(PHT_FRAME, 5 * LM_PHT_ENTRY_WORDS),
	    FIX(0)) == LM_MEM_OK);
	LM_CHECK(mapped(10) && !mapped(11));
	/* Typed: entry 2 drops page 10. */
	LM_CHECK(lm_mem_write_typed(pht_word(2, 0), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_OK);
	LM_CHECK(!mapped(10) && mapped(1));
}

LM_TEST(mem_page_table_backed_page_needs_an_entry_naming_it)
{
	setup_pht();
	/* At or above the wired size: no entry, an entry naming another page,
	 * or one past the table is refused, and nothing changes. */
	LM_CHECK(lm_xlate_set(14, RW(1), LM_XLATE_UNHASHED) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 14, RW(1)));
	LM_CHECK(lm_xlate_set(14, RW(1), 2) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(14, RW(1), PHT_ENTRIES) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(10, RW(2), LM_XLATE_UNHASHED) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(!mapped(14) && mapped(10));
	/* A miss and a device entry come from no entry, at any page. */
	LM_CHECK(lm_xlate_set(14, 0, 2) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(14, 0, LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(15, lm_xlate_entry(0, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	/* A wired page comes from no entry, even one naming it, and a write
	 * to such an entry leaves it, as it leaves a device page. */
	name_page(6, NAMES(1));
	name_page(7, NAMES(15));
	LM_CHECK(lm_xlate_set(1, RW(1), 6) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_write(pht_word(6, 0), NAMES(1)) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(pht_word(7, 0), NAMES(15)) == LM_MEM_OK);
	LM_CHECK(mapped(1));
	lm_q_t q = 0;
	LM_CHECK(lm_mem_read(va_of(15, 0), &q) == LM_MEM_NO_DEVICE);
	/* With no table, every backed page is refused; wired ones are not. */
	LM_CHECK(lm_mem_set_page_table(0, 0, 0, WIRED) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(11, RW(2), 0) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(WIRED - 1u, RW(2), LM_XLATE_UNHASHED) ==
	    LM_MEM_OK);
	LM_CHECK(lm_xlate_set(WIRED, RW(2), LM_XLATE_UNHASHED) ==
	    LM_MEM_BAD_ARGUMENT);
}

/*
 * The wired size word gives whole pages of the paged space through its
 * pointer field.
 */
LM_TEST(wired_pages_are_the_whole_pages_of_the_wired_size_word)
{
	uint32_t pages = 7;

	LM_CHECK(LM_WIRED_SIZE_ADDRESS ==
	    LM_BAND_SYSTEM_COMMUNICATION_ADDRESS + LM_SYS_COM_WIRED_SIZE);
	LM_CHECK(lm_wired_pages(FIX(0), &pages) && pages == 0);
	LM_CHECK(lm_wired_pages(FIX(0254u << LM_PAGE_BITS), &pages) &&
	    pages == 0254u);
	LM_CHECK(lm_wired_pages(FIX(LM_PAGED_LIMIT), &pages) &&
	    pages == PAGED_PAGES);
	pages = 7;
	LM_CHECK(!lm_wired_pages(FIX(LM_PAGE_SIZE + 1u), &pages) && pages == 7);
	LM_CHECK(!lm_wired_pages(FIX(LM_PAGE_SIZE - 1u), &pages) && pages == 7);
	LM_CHECK(!lm_wired_pages(FIX(LM_PAGED_LIMIT + LM_PAGE_SIZE), &pages) &&
	    pages == 7);
	LM_CHECK(!lm_wired_pages(FIX(LM_Q_POINTER_MASK & ~(LM_PAGE_SIZE - 1u)),
	    &pages) && pages == 7);
}

/* A page below the wired size is its own frame; one at or above is not. */
LM_TEST(wired_frame_is_the_page_itself_below_the_wired_size)
{
	uint32_t frame = 99;

	LM_CHECK(lm_wired_frame(0, 1, &frame) && frame == 0);
	LM_CHECK(lm_wired_frame(0253u, 0254u, &frame) && frame == 0253u);
	frame = 99;
	LM_CHECK(!lm_wired_frame(0254u, 0254u, &frame) && frame == 99);
	LM_CHECK(!lm_wired_frame(0, 0, &frame) && frame == 99);
	LM_CHECK(!lm_wired_frame(UINT32_MAX, 0254u, &frame) && frame == 99);
}

LM_TEST(mem_page_table_first_page_past_the_wired_size_is_backed)
{
	setup_pht();
	name_page(4, NAMES(WIRED));
	LM_CHECK(lm_xlate_set(WIRED, RW(2), 4) == LM_MEM_OK && mapped(WIRED));
	LM_CHECK(lm_mem_write(pht_word(4, LM_PHT_ENTRY_WORDS - 1u), FIX(0)) ==
	    LM_MEM_OK);
	LM_CHECK(!mapped(WIRED));
	/* A fresh store has no table and nothing wired. */
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(0, RW(0), LM_XLATE_UNHASHED) ==
	    LM_MEM_BAD_ARGUMENT);
}

LM_TEST(mem_page_table_decodes_only_the_virtual_page_field)
{
	setup_pht();
	/* Bits around the field do not change the page an entry names. */
	lm_q_t field = ((UINT32_C(1) << LM_PHT_VIRTUAL_PAGE_SIZE) - 1u) <<
	    LM_PHT_VIRTUAL_PAGE_POS;

	name_page(3, NAMES(12) | ~field);
	LM_CHECK(lm_xlate_set(12, RW(1), 3) == LM_MEM_OK && mapped(12));
	/* Two entries naming page 10: making the second name it keeps the
	 * entry set from the first, and a write to either drops it. */
	name_page(4, NAMES(10));
	LM_CHECK(mapped(10));
	LM_CHECK(lm_mem_write(pht_word(4, LM_PHT_ENTRY_WORDS - 1u), FIX(0)) ==
	    LM_MEM_OK);
	LM_CHECK(!mapped(10) && mapped(11) && mapped(12));
	/* A page past the paged space (the dummy page, say) drops nothing. */
	name_page(6, NAMES(LM_VIRTUAL_PAGES - 1u));
	LM_CHECK(lm_mem_write(pht_word(6, 0), FIX(0)) == LM_MEM_OK);
	LM_CHECK(mapped(11) && mapped(12));
	LM_CHECK(lm_mem_write(pht_word(3, 0), FIX(0)) == LM_MEM_OK);
	LM_CHECK(!mapped(12));
}

LM_TEST(mem_page_table_declaration_is_checked_and_drops_old_entries)
{
	setup_pht();
	LM_CHECK(lm_xlate_set(15, lm_xlate_entry(0, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE), LM_XLATE_UNHASHED) == LM_MEM_OK);
	/* Past the store, a start past it, or a wired size past the paged
	 * space. */
	LM_CHECK(lm_mem_set_page_table(0, UINT32_MAX, 0, WIRED) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, UINT32_MAX));
	LM_CHECK(lm_mem_set_page_table(pa_of(FRAMES - 1, 0),
	    LM_PAGE_SIZE / LM_PHT_ENTRY_WORDS + 1u, 0, WIRED) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_set_page_table(pa_of(FRAMES, 1), 0, 0, WIRED) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_set_page_table(UINT32_MAX, 1, 0, WIRED) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_set_page_table(0, 0, 0, PAGED_PAGES + 1u) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0,
	    PAGED_PAGES + 1u));
	/* A refused declaration changed nothing. */
	LM_CHECK(mapped(10) && mapped(11));
	LM_CHECK(lm_mem_write(pht_word(2, 0), FIX(0)) == LM_MEM_OK);
	LM_CHECK(!mapped(10) && mapped(11));
	/* Declaring a table, even the same one, drops every entry but device
	 * entries. */
	LM_CHECK(lm_mem_set_page_table(pa_of(PHT_FRAME, 0), PHT_ENTRIES, 0,
	    WIRED) == LM_MEM_OK);
	LM_CHECK(!mapped(11));
	/* A wired page is filled again from the wired size. */
	LM_CHECK(mapped(1) && mapped(PHT_FRAME));
	lm_q_t q = 0;
	LM_CHECK(lm_mem_read(va_of(15, 0), &q) == LM_MEM_NO_DEVICE);
	/* A table filling the store to its last word, and every paged page
	 * wired, are accepted. */
	LM_CHECK(lm_mem_set_page_table(pa_of(FRAMES - 1, 0),
	    LM_PAGE_SIZE / LM_PHT_ENTRY_WORDS, 0, PAGED_PAGES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(PAGED_PAGES - 1u, RW(1), LM_XLATE_UNHASHED) ==
	    LM_MEM_OK);
}

/*
 * Absent frames (lm_mem_init_partial). PRESENT is loaded, ABSENT is not;
 * page 3 maps PRESENT and page 4 ABSENT.
 */
#define PRESENT 1u
#define ABSENT  2u

static void
setup_partial(void)
{
	static lm_q_t words[LM_PAGE_SIZE];

	for (uint32_t i = 0; i < LM_PAGE_SIZE; i++)
		words[i] = FIX(i);
	LM_CHECK(lm_mem_init_partial(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_load_frame(PRESENT, words) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_page_table(0, 0, 0, PAGED_PAGES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(3, lm_xlate_entry(PRESENT, LM_XLATE_READ_WRITE,
	    0), LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(4, lm_xlate_entry(ABSENT, LM_XLATE_READ_WRITE,
	    0), LM_XLATE_UNHASHED) == LM_MEM_OK);
}

LM_TEST(mem_complete_store_has_every_frame_present)
{
	lm_q_t q = 9;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	for (uint32_t f = 0; f < FRAMES; f++) {
		LM_CHECK(lm_mem_read_phys(pa_of(f, 7), &q) == LM_MEM_OK && q == 0);
		LM_CHECK(lm_mem_write_phys(pa_of(f, 7), FIX(f)) == LM_MEM_OK);
	}
	/* lm_mem_init() makes the frames of a partial store present again. */
	setup_partial();
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(pa_of(ABSENT, 0), &q) == LM_MEM_OK && q == 0);
}

LM_TEST(mem_partial_store_loads_frames_and_reads_them)
{
	lm_q_t q = 0;

	setup_partial();
	LM_CHECK(lm_mem_store_count() == LM_PAGE_SIZE);
	LM_CHECK(lm_mem_read_phys(pa_of(PRESENT, 5), &q) == LM_MEM_OK &&
	    q == FIX(5));
	LM_CHECK(lm_mem_read(va_of(3, 6), &q) == LM_MEM_OK && q == FIX(6));
	LM_CHECK(lm_mem_write(va_of(3, 6), FIX(60)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_typed(va_of(3, 6), LM_KIND_TRANSPORT, &q, NULL) ==
	    LM_MEM_OK && q == FIX(60));
	LM_CHECK(lm_mem_write_typed(va_of(3, 6), LM_KIND_TRANSPORT_WRITE,
	    FIX(61), NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(pa_of(PRESENT, 6), FIX(62)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(pa_of(PRESENT, 6), &q) == LM_MEM_OK &&
	    q == FIX(62));
}

LM_TEST(mem_partial_store_physical_access_to_absent_frame_stops)
{
	lm_q_t q = 9;
	uint64_t count;

	setup_partial();
	count = lm_mem_store_count();
	LM_CHECK(lm_mem_read_phys(pa_of(ABSENT, 3), &q) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_PHYS_READ, pa_of(ABSENT, 3),
	    ABSENT) && lm_mem_report()->word == 0);
	LM_CHECK(lm_mem_write_phys(pa_of(ABSENT, 3), FIX(1)) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_PHYS_WRITE, pa_of(ABSENT, 3),
	    ABSENT) && lm_mem_report()->word == FIX(1));
	/* Frame 0 was never loaded either. */
	LM_CHECK(lm_mem_read_phys(0, &q) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_PHYS_READ, 0, 0));
	LM_CHECK(q == 9 && lm_mem_store_count() == count);
}

LM_TEST(mem_partial_store_virtual_access_to_absent_frame_stops)
{
	lm_q_t q = 9;
	lm_vaddr_t where = 5;
	uint16_t hw = 9;

	setup_partial();
	LM_CHECK(lm_mem_read(va_of(4, 1), &q) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_RAW_READ, va_of(4, 1),
	    ABSENT));
	LM_CHECK(lm_mem_write(va_of(4, 1), FIX(2)) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_RAW_WRITE, va_of(4, 1),
	    ABSENT) && lm_mem_report()->word == FIX(2));
	LM_CHECK(lm_mem_read_typed(va_of(4, 1), LM_KIND_TRANSPORT, &q,
	    &where) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_TYPED_READ, va_of(4, 1),
	    ABSENT));
	LM_CHECK(lm_mem_write_typed(va_of(4, 1), LM_KIND_TRANSPORT_WRITE,
	    FIX(3), NULL) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_TYPED_WRITE, va_of(4, 1),
	    ABSENT));
	LM_CHECK(lm_mem_fetch_code(va_of(4, 0), 3, 10, &hw) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_CODE_FETCH, va_of(4, 1),
	    ABSENT));
	LM_CHECK(q == 9 && where == 5 && hw == 9);
}

LM_TEST(mem_partial_store_forward_into_absent_frame_stops_there)
{
	lm_q_t q = 9;

	setup_partial();
	LM_CHECK(lm_mem_write(va_of(3, 0), lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_ONE_Q_FORWARD, va_of(4, 8))) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_typed(va_of(3, 0), LM_KIND_TRANSPORT, &q, NULL) ==
	    LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_TYPED_READ, va_of(4, 8),
	    ABSENT) && q == 9);
	LM_CHECK(lm_mem_write_typed(va_of(3, 0), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_TYPED_WRITE, va_of(4, 8),
	    ABSENT));
}

/*
 * A handler reaches the store physically and meets the same stop, which
 * its refusal passes on, naming the frame.
 */
LM_TEST(mem_partial_store_device_handler_meets_absent_frame)
{
	recorder_t rec = { .reg = FIX(4), .write_store = true };

	setup_partial();
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, record, &rec,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(A_MEMORY_VA, FIX(4)) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_PHYS_WRITE, 0, 0));
	LM_CHECK(rec.calls == 1);
	/* A handler that refuses on its own is still a device error. */
	rec.write_store = false;
	rec.refuse = true;
	LM_CHECK(lm_mem_write(A_MEMORY_VA, FIX(4)) == LM_MEM_DEVICE_ERROR);
}

/* A handler that stops on an absent frame, then on another stop. */
static bool
absent_then_bad(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	lm_q_t q;
	const bool *succeed = ctx;

	(void)op;
	(void)vaddr;
	(void)word;
	if (lm_mem_read_phys(pa_of(ABSENT, 0), &q) != LM_MEM_ABSENT)
		return false;
	if (*succeed)
		return true;
	(void)lm_mem_read_phys(FRAMES * LM_PAGE_SIZE, &q);
	return false;
}

/* A refusal passes on an absent frame only when it is the last stop. */
LM_TEST(mem_partial_store_device_passes_on_only_its_last_stop)
{
	bool succeed = false;
	lm_q_t q = 9;

	setup_partial();
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, absent_then_bad,
	    &succeed, LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(A_MEMORY_VA, &q) == LM_MEM_DEVICE_ERROR);
	LM_CHECK(report_is(LM_MEM_DEVICE_ERROR, LM_MEM_RAW_READ, A_MEMORY_VA,
	    LM_WINDOW_A_MEMORY));
	/* A handler that meets an absent frame and recovers succeeds. */
	succeed = true;
	LM_CHECK(lm_mem_read(A_MEMORY_VA, &q) == LM_MEM_OK);
}

/* A body forward whose old header lies in an absent frame stops there. */
LM_TEST(mem_partial_store_body_forward_header_in_absent_frame_stops)
{
	lm_q_t q = 9;

	setup_partial();
	LM_CHECK(lm_mem_write(va_of(3, 2), lm_q_make(LM_CDR_NORMAL,
	    LM_DTP_BODY_FORWARD, va_of(4, 10))) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_typed(va_of(3, 2), LM_KIND_TRANSPORT, &q, NULL) ==
	    LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_TYPED_READ, va_of(4, 10),
	    ABSENT) && q == 9);
}

/*
 * A partial store's table may lie in absent frames (a fixture records only
 * the table frames its lookups read): a lookup that reads a word there
 * stops naming the frame, and no xlate entry comes from an entry there.
 */
LM_TEST(mem_partial_store_page_table_may_lie_in_absent_frames)
{
	uint32_t per_frame = LM_PAGE_SIZE / LM_PHT_ENTRY_WORDS;
	lm_q_t q = 0;

	setup_partial();
	/* A table must start at an entry, so no entry spans two frames. */
	LM_CHECK(lm_mem_set_page_table(pa_of(PRESENT, 1), per_frame, 0, 0) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_set_page_table(pa_of(ABSENT, 0), per_frame, 0, 0) ==
	    LM_MEM_OK);
	/* With mask 0 every lookup starts at the first entry, in ABSENT. */
	LM_CHECK(lm_mem_read(va_of(40, 0), &q) == LM_MEM_ABSENT);
	LM_CHECK(report_is(LM_MEM_ABSENT, LM_MEM_RAW_READ, va_of(40, 0),
	    ABSENT));
	LM_CHECK(lm_mem_peek(va_of(40, 0), &q) == LM_MEM_ABSENT);
	LM_CHECK(lm_xlate_set(40, lm_xlate_entry(PRESENT, LM_XLATE_READ_WRITE,
	    0), 0) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_read(va_of(40, 0), &q) == LM_MEM_ABSENT);
}

LM_TEST(mem_load_frame_is_checked_and_goes_through_the_store_routine)
{
	static lm_q_t words[LM_PAGE_SIZE];
	lm_q_t q = 0;

	words[2] = FIX(2);
	LM_CHECK(lm_mem_init_partial(3) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, 3));
	LM_CHECK(lm_mem_init_partial(0) == LM_MEM_BAD_ARGUMENT);
	setup_partial();
	LM_CHECK(lm_mem_load_frame(FRAMES, words) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, FRAMES));
	LM_CHECK(lm_mem_load_frame(UINT32_MAX, words) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_read_phys(pa_of(ABSENT, 2), &q) == LM_MEM_ABSENT);
	/* Loading a present frame replaces its words; in a complete store too. */
	LM_CHECK(lm_mem_load_frame(PRESENT, words) == LM_MEM_OK);
	LM_CHECK(lm_mem_read_phys(pa_of(PRESENT, 2), &q) == LM_MEM_OK &&
	    q == FIX(2));
	LM_CHECK(lm_mem_read_phys(pa_of(PRESENT, 3), &q) == LM_MEM_OK &&
	    q == 0);
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_load_frame(ABSENT, words) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == LM_PAGE_SIZE);
}
