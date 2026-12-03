/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

#include <stddef.h>
#include <stdint.h>

#include "lm/mem.h"
#include "lm_test.h"

#define FRAMES 4u
#define PAGED_PAGES (LM_PAGED_LIMIT >> LM_PAGE_BITS)
#define FIX(n) lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, (n))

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

/* A fresh store of FRAMES frames with `page` mapped to `frame`. */
static void
setup(uint32_t page, uint32_t frame, lm_xlate_access_t access)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(page, lm_xlate_entry(frame, access, 0)) ==
	    LM_MEM_OK);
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
	LM_CHECK(lm_mem_init(LM_STORE_MAX_FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_words() == LM_STORE_MAX_FRAMES * LM_PAGE_SIZE);
	LM_CHECK(lm_mem_write_phys(lm_mem_store_words() - 1, FIX(7)) ==
	    LM_MEM_OK);
	LM_CHECK(lm_xlate_set(0, lm_xlate_entry(LM_STORE_MAX_FRAMES - 1,
	    LM_XLATE_READ_WRITE, 0)) == LM_MEM_OK);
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
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, record, &rec) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 0);
	LM_CHECK(lm_mem_read_phys(pa_of(2, 3), &q) == LM_MEM_OK && q == 0);
	LM_CHECK(lm_mem_read(va_of(1, 3), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE, &q) == LM_MEM_NO_DEVICE);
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

LM_TEST(mem_unmapped_page_is_a_page_fault)
{
	lm_q_t q = 123;

	setup(7, 3, LM_XLATE_READ_WRITE);
	LM_CHECK(lm_mem_read(va_of(8, 1), &q) == LM_MEM_PAGE_FAULT);
	LM_CHECK(q == 123);
	LM_CHECK(report_is(LM_MEM_PAGE_FAULT, LM_MEM_RAW_READ, va_of(8, 1), 8));
	LM_CHECK(lm_mem_write(va_of(6, 255), FIX(1)) == LM_MEM_PAGE_FAULT);
	LM_CHECK(report_is(LM_MEM_PAGE_FAULT, LM_MEM_RAW_WRITE, va_of(6, 255),
	    6));
	LM_CHECK(lm_mem_report()->word == FIX(1));
	LM_CHECK(lm_mem_store_count() == 0);
	LM_CHECK(lm_xlate_set(7, 0) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(7, 0), &q) == LM_MEM_PAGE_FAULT);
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
	LM_CHECK(lm_mem_write_typed(va_of(2, 4), FIX(5)) == LM_MEM_WRITE_FAULT);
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
	    LM_XLATE_READ_WRITE, 0)) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(LM_VIRTUAL_PAGES - 1, lm_xlate_entry(0,
	    LM_XLATE_READ_WRITE, 0)) == LM_MEM_BAD_ARGUMENT);
}

LM_TEST(mem_gap_and_bit_24_aliases_stop)
{
	static const lm_vaddr_t gap[] = {
		LM_PAGED_LIMIT, (UINT32_C(1) << LM_MAPPED_BITS) - 1,
		UINT32_C(1) << LM_MAPPED_BITS,
		(UINT32_C(1) << LM_MAPPED_BITS) | LM_PAGE_SIZE, LM_WINDOW_BASE - 1,
	};
	lm_q_t q = 0;

	setup(1, 1, LM_XLATE_READ_WRITE);
	for (size_t i = 0; i < sizeof(gap) / sizeof(gap[0]); i++) {
		LM_CHECK(lm_mem_read(gap[i], &q) == LM_MEM_GAP);
		LM_CHECK(lm_mem_write(gap[i], FIX(1)) == LM_MEM_GAP);
		LM_CHECK(lm_mem_read_typed(gap[i], &q) == LM_MEM_GAP);
		LM_CHECK(lm_mem_write_typed(gap[i], FIX(1)) == LM_MEM_GAP);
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

LM_TEST(mem_windows_route_to_their_slots)
{
#define WINDOW_CASE(name, lowest, limit) \
	{ LM_WINDOW_##name, (lowest), (limit) },
	static const struct { uint32_t slot; lm_vaddr_t lowest, limit; }
	    windows[] = { LM_WINDOWS(WINDOW_CASE) };
#undef WINDOW_CASE
	recorder_t rec[LM_WINDOW_COUNT] = { { 0 } };
	lm_q_t q = 0;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	for (uint32_t w = 0; w < LM_WINDOW_COUNT; w++) {
		rec[w].reg = FIX(w);
		LM_CHECK(lm_mem_set_device(w, record, &rec[w]) == LM_MEM_OK);
	}
	for (uint32_t w = 0; w < LM_WINDOW_COUNT; w++) {
		const lm_vaddr_t ends[] = { windows[w].lowest, windows[w].limit - 1 };

		for (size_t i = 0; i < 2; i++) {
			uint32_t slot = windows[w].slot;

			LM_CHECK(lm_mem_read(ends[i], &q) == LM_MEM_OK);
			LM_CHECK(q == FIX(slot) && rec[slot].vaddr == ends[i]);
			LM_CHECK(rec[slot].op == LM_DEVICE_READ);
			LM_CHECK(lm_mem_write(ends[i], FIX(9)) == LM_MEM_OK);
			LM_CHECK(rec[slot].op == LM_DEVICE_WRITE);
			LM_CHECK(rec[slot].reg == FIX(9));
			rec[slot].reg = FIX(slot);
		}
	}
	LM_CHECK(windows[0].lowest == LM_WINDOW_BASE);
	LM_CHECK(windows[LM_WINDOW_COUNT - 1].limit == LM_VADDR_LIMIT);
	LM_CHECK(rec[0].calls == 4 && rec[LM_WINDOW_COUNT - 1].calls == 4);
	LM_CHECK(lm_mem_store_count() == 0);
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
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE + 3, &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(report_is(LM_MEM_NO_DEVICE, LM_MEM_RAW_READ, LM_WINDOW_BASE + 3,
	    LM_WINDOW_A_MEMORY));
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, record, &rec) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE, &q) == LM_MEM_DEVICE_ERROR);
	LM_CHECK(q == 5 && rec.calls == 1);
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, NULL, &rec) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(LM_WINDOW_BASE, 0) == LM_MEM_NO_DEVICE);
	LM_CHECK(rec.calls == 1);
	LM_CHECK(lm_mem_set_device(LM_DEVICE_SLOTS, record, &rec) ==
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0,
	    LM_DEVICE_SLOTS));
}

LM_TEST(mem_device_page_calls_its_slot)
{
	recorder_t rec = { .reg = FIX(77) };
	lm_q_t q = 0;
	uint32_t slot = LM_DEVICE_SLOTS - 1;

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(9, lm_xlate_entry(slot, LM_XLATE_READ_ONLY,
	    LM_XLATE_DEVICE)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(9, 4), &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(report_is(LM_MEM_NO_DEVICE, LM_MEM_RAW_READ, va_of(9, 4), slot));
	LM_CHECK(lm_mem_set_device(slot, record, &rec) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(9, 4), &q) == LM_MEM_OK && q == FIX(77));
	LM_CHECK(rec.vaddr == va_of(9, 4));
	LM_CHECK(lm_mem_read_typed(va_of(9, 4), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(9, 4), 0) == LM_MEM_WRITE_FAULT);
	LM_CHECK(rec.calls == 2);
	LM_CHECK(lm_xlate_set(9, lm_xlate_entry(slot, LM_XLATE_READ_WRITE,
	    LM_XLATE_DEVICE)) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(9, 4), FIX(1)) == LM_MEM_UNSUPPORTED);
	LM_CHECK(report_is(LM_MEM_UNSUPPORTED, LM_MEM_TYPED_WRITE, va_of(9, 4),
	    slot));
	LM_CHECK(rec.calls == 2);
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
		LM_CHECK(lm_xlate_set(3, bad[i]) == LM_MEM_BAD_ARGUMENT);
		LM_CHECK(report_is(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 3, bad[i]));
	}
	LM_CHECK(lm_mem_read(va_of(3, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(3, lm_xlate_entry(FRAMES - 1, LM_XLATE_READ_WRITE,
	    LM_XLATE_OLDSPACE | LM_XLATE_CODE)) == LM_MEM_OK);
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
	    LM_XLATE_CODE)) == LM_MEM_OK);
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

LM_TEST(mem_code_fetch_stops_outside_the_address_space)
{
	uint16_t h = 0;

	setup_fef();
	/* Within the bound, but the word lies past the mapped pages. */
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 20, 40, &h) == LM_MEM_OK);
	LM_CHECK(lm_mem_fetch_code(FEF_VA, 2 * 262, 1000, &h) ==
	    LM_MEM_PAGE_FAULT);
	LM_CHECK(report_is(LM_MEM_PAGE_FAULT, LM_MEM_CODE_FETCH, va_of(6, 0), 6));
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
	    LM_XLATE_DEVICE)) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(3, record, &rec) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 0);
	LM_CHECK(lm_mem_write(va_of(1, 0), FIX(1)) == LM_MEM_OK);
	LM_CHECK(lm_mem_store_count() == 1);
	LM_CHECK(lm_mem_write_typed(va_of(1, 0), FIX(2)) == LM_MEM_OK);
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
	LM_CHECK(lm_mem_read_typed(va_of(1, 0), &q) == LM_MEM_OK);
	LM_CHECK(lm_mem_fetch_code(va_of(1, 0), 0, 1, &h) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(va_of(5, 0), 0) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_write_phys(FRAMES * LM_PAGE_SIZE, 0) == LM_MEM_BAD_PADDR);
	LM_CHECK(lm_mem_store_count() == 4);
}

LM_TEST(mem_typed_read_passes_fixnums_only)
{
	lm_q_t q = 0;

	setup(1, 1, LM_XLATE_READ_WRITE);
	for (uint32_t type = 0; type < 32; type++) {
		lm_q_t word = lm_q_make(LM_CDR_NEXT, type, 0x1234);
		lm_mem_status_t want = type == LM_DTP_FIX ? LM_MEM_OK :
		    type < LM_DATA_TYPE_COUNT ? LM_MEM_NEEDS_TRANSPORT :
		    LM_MEM_BAD_DATA_TYPE;

		LM_CHECK(lm_mem_write(va_of(1, type), word) == LM_MEM_OK);
		q = 0;
		LM_CHECK(lm_mem_read_typed(va_of(1, type), &q) == want);
		LM_CHECK(q == word);
		if (want != LM_MEM_OK)
			LM_CHECK(report_is(want, LM_MEM_TYPED_READ, va_of(1, type),
			    type) && lm_mem_report()->word == word);
	}
}

LM_TEST(mem_typed_write_keeps_the_destination_cdr_code)
{
	lm_q_t q = 0;

	setup(1, 1, LM_XLATE_READ_WRITE);
	LM_CHECK(lm_mem_write(va_of(1, 0), lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 1)) ==
	    LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(va_of(1, 0),
	    lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 42)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(1, 0), &q) == LM_MEM_OK);
	LM_CHECK(q == lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 42));
	/* The value's own type is not checked: only the destination's. */
	LM_CHECK(lm_mem_write_typed(va_of(1, 0),
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_LIST, 7)) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(va_of(1, 0), &q) == LM_MEM_OK);
	LM_CHECK(q == lm_q_make(LM_CDR_NEXT, LM_DTP_LIST, 7));
}

LM_TEST(mem_typed_write_stops_on_destinations_needing_transport)
{
	lm_q_t q = 0;

	setup(1, 1, LM_XLATE_READ_WRITE);
	for (uint32_t type = 0; type < 32; type++) {
		lm_q_t dest = lm_q_make(LM_CDR_NORMAL, type, 0x55);
		lm_mem_status_t want = type < LM_DATA_TYPE_COUNT ?
		    LM_MEM_NEEDS_TRANSPORT : LM_MEM_BAD_DATA_TYPE;

		if (type == LM_DTP_FIX)
			continue;
		LM_CHECK(lm_mem_write(va_of(1, 2), dest) == LM_MEM_OK);
		LM_CHECK(lm_mem_write_typed(va_of(1, 2), FIX(1)) == want);
		LM_CHECK(report_is(want, LM_MEM_TYPED_WRITE, va_of(1, 2), type));
		LM_CHECK(lm_mem_report()->word == dest);
		LM_CHECK(lm_mem_read(va_of(1, 2), &q) == LM_MEM_OK && q == dest);
	}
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
	LM_CHECK(lm_xlate_set(1, LM_XLATE_INVALID) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_xlate_set(1, lm_xlate_entry(0x10003, LM_XLATE_READ_WRITE,
	    0)) == LM_MEM_BAD_ARGUMENT);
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
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, nest, &n) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE, &q) == LM_MEM_OK && q == FIX(6));
	LM_CHECK(n.virtual_status == LM_MEM_UNSUPPORTED);
	LM_CHECK(n.physical_status == LM_MEM_OK);
	/* The guard ends with the handler. */
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, NULL, NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(LM_WINDOW_BASE, &q) == LM_MEM_NO_DEVICE);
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
	    NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(LM_WINDOW_BASE + 1024, FIX(1)) ==
	    LM_MEM_DEVICE_ERROR);
	LM_CHECK(report_is(LM_MEM_DEVICE_ERROR, LM_MEM_RAW_WRITE,
	    LM_WINDOW_BASE + 1024, LM_WINDOW_IO_SPACE));
	LM_CHECK(lm_mem_report()->word == FIX(1));
}
