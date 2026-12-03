/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The A-memory window's device (lm/a_memory.h) on a machine built by
 * hand: the window set served from lm_t's a_memory through the funnel,
 * in the A-memory and M-memory slots, and every other word refused.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/a_memory.h"
#include "lm/address_layout.h"
#include "lm/interp_layout.h"
#include "lm/state_layout.h"
#include "lm_test.h"

static lm_t vm;

/* A machine whose every A-memory word holds a word naming its index. */
static void
setup(void)
{
	LM_CHECK(lm_mem_init(1) == LM_MEM_OK);
	vm = (lm_t){0};
	for (uint32_t i = 0; i < LM_A_MEMORY_WORDS; i++)
		vm.a_memory[i] = 0xa0000000u | i;
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
}

static bool
in_window_set(uint32_t i)
{
	for (uint32_t r = 0; r < LM_STATE_WINDOW_A_RANGES; r++)
		if (i >= lm_state_window_a[r].first &&
		    i <= lm_state_window_a[r].last)
			return true;
	return false;
}

/* A refused access: a device stop naming the word and the slot. */
static bool
refused(lm_mem_status_t status, uint32_t i)
{
	const lm_mem_report_t *r = lm_mem_report();
	uint32_t slot = i < LM_M_MEMORY_WORDS ? LM_DEVICE_M_MEMORY :
	    LM_WINDOW_A_MEMORY;

	return status == LM_MEM_DEVICE_ERROR && r->address == LM_WINDOW_BASE + i &&
	    r->detail == slot;
}

LM_TEST(a_memory_reads_exactly_the_window_set)
{
	uint32_t served = 0;

	setup();
	for (uint32_t i = 0; i < LM_A_MEMORY_WORDS; i++) {
		lm_q_t q = 0;
		lm_mem_status_t st = lm_mem_read(LM_WINDOW_BASE + i, &q);

		if (in_window_set(i)) {
			LM_CHECK(st == LM_MEM_OK && q == vm.a_memory[i]);
			served++;
		} else {
			LM_CHECK(refused(st, i) && q == 0);
		}
	}
	/* M-FLAGS, M 34-35, A 40-141, A 146-217 and A 1600-1737. */
	LM_CHECK(served == 1u + 2u + 0102u + 052u + 0140u);
}

LM_TEST(a_memory_writes_store_the_exact_word_in_the_window_set_only)
{
	setup();
	for (uint32_t i = 0; i < LM_A_MEMORY_WORDS; i++) {
		lm_q_t was = vm.a_memory[i], q = 0;
		lm_mem_status_t st;

		if (i == LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS)
			continue;
		st = lm_mem_write(LM_WINDOW_BASE + i, ~was);
		if (in_window_set(i)) {
			LM_CHECK(st == LM_MEM_OK && vm.a_memory[i] == ~was);
			LM_CHECK(lm_mem_read(LM_WINDOW_BASE + i, &q) == LM_MEM_OK &&
			    q == ~was);
		} else {
			LM_CHECK(refused(st, i) && vm.a_memory[i] == was);
		}
	}
}

LM_TEST(a_memory_serves_mode_flags_through_the_m_memory_slot)
{
	lm_q_t q = 0;

	setup();
	LM_CHECK(lm_mem_write(LM_MVAR_MODE_FLAGS, 0x12345678u) == LM_MEM_OK);
	LM_CHECK(vm.a_memory[LM_MVAR_MODE_FLAGS - LM_WINDOW_BASE] ==
	    0x12345678u);
	LM_CHECK(lm_mem_read(LM_MVAR_MODE_FLAGS, &q) == LM_MEM_OK &&
	    q == 0x12345678u);
	/* With the M-memory's slot emptied, M-FLAGS has no device. */
	LM_CHECK(lm_mem_set_device(LM_DEVICE_M_MEMORY, NULL, NULL,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_read(LM_MVAR_MODE_FLAGS, &q) == LM_MEM_NO_DEVICE);
	LM_CHECK(lm_mem_read(LM_AVAR_SELF, &q) == LM_MEM_OK);
}

/* Moving the paging bound is refused; writing the same word is not. */
LM_TEST(a_memory_refuses_a_write_that_changes_the_lowest_direct_address)
{
	uint32_t i = LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS;
	lm_q_t was;

	setup();
	was = vm.a_memory[i];
	LM_CHECK(in_window_set(i));
	LM_CHECK(refused(lm_mem_write(LM_WINDOW_BASE + i, was ^ 1u), i));
	LM_CHECK(vm.a_memory[i] == was);
	LM_CHECK(lm_mem_write(LM_WINDOW_BASE + i, was) == LM_MEM_OK);
}

/* A window address past the A-memory goes to another slot, not here. */
LM_TEST(a_memory_device_refuses_an_address_outside_the_a_memory)
{
	lm_q_t q = 0;

	setup();
	LM_CHECK(!lm_a_memory_device(&vm, LM_DEVICE_READ,
	    LM_WINDOW_BASE + LM_A_MEMORY_WORDS, &q));
	LM_CHECK(!lm_a_memory_device(&vm, LM_DEVICE_READ, LM_WINDOW_BASE - 1u,
	    &q));
	LM_CHECK(q == 0);
}

/*
 * A typed write into a variable whose value cell forwards into the window
 * reads the window word through the device, whose reads have no side
 * effects, and stores there with that word's CDR code.
 */
LM_TEST(a_memory_typed_write_through_a_forwarded_value_cell_stores_there)
{
	uint32_t i = 0130;
	lm_q_t q = 0;

	setup();
	LM_CHECK(in_window_set(i));
	LM_CHECK(lm_mem_set_page_table(0, 0, 0,
	    LM_PAGED_LIMIT >> LM_PAGE_BITS) == LM_MEM_OK);
	LM_CHECK(lm_xlate_set(0, lm_xlate_entry(0, LM_XLATE_READ_WRITE, 0),
	    LM_XLATE_UNHASHED) == LM_MEM_OK);
	LM_CHECK(lm_mem_write(5, lm_q_make(LM_CDR_NEXT, LM_DTP_ONE_Q_FORWARD,
	    LM_WINDOW_BASE + i)) == LM_MEM_OK);
	vm.a_memory[i] = lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 7);
	LM_CHECK(lm_mem_write_typed(5, LM_KIND_TRANSPORT_WRITE,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, 42), NULL) == LM_MEM_OK);
	LM_CHECK(vm.a_memory[i] == lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 42));
	LM_CHECK(lm_mem_read(5, &q) == LM_MEM_OK &&
	    q == lm_q_make(LM_CDR_NEXT, LM_DTP_ONE_Q_FORWARD,
	    LM_WINDOW_BASE + i));
}
