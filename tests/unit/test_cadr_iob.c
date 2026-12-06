/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The I/O board (docs/device-contract.md section 7), reached as the guest
 * reaches it, through the bus access at Unibus 764000-764176, and as the
 * host reaches it, through lm/cadr_iob.h. Interrupts are observed through
 * the bus's interrupt request, the funnel JUMP condition 5 reads.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/cadr.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm_test.h"

#define FRAMES 4u

/* The physical word address of a Unibus byte address. */
#define UNIBUS(a) (LM_CADR_ADDR_UNIBUS_FIRST + (uint32_t)(a) / 2u)

#define KEYBOARD_LOW 0764100u
#define KEYBOARD_HIGH 0764102u
#define MOUSE_Y 0764104u
#define MOUSE_X 0764106u
#define BEEPER 0764110u
#define CSR 0764112u
#define CLOCK_LOW 0764120u
#define CLOCK_HIGH 0764122u
#define INTERVAL_TIMER 0764124u
#define GPIO 0764126u
#define INTERRUPT_STATUS 0766040u
#define INTERRUPT_CLEAR 0766042u

/* Interrupt-status bit 10: the bus interface accepts Unibus interrupts. */
#define ACCEPT_UNIBUS (UINT32_C(1) << 10)
#define VECTOR_BITS UINT32_C(01774)

static uint64_t fetch_storage[18432];
static lm_cadr_fetch_t *fetch_source;
static lm_cadr_t machine;
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_bus_t bus;
static lm_cadr_iob_t iob;

static unsigned clicks;
static uint64_t click_time;

static void
count_click(void *context, uint64_t vtime)
{
	LM_CHECK(context == &clicks);
	clicks++;
	click_time = vtime;
}

/* A fresh machine, memory and board; deterministic selects the time rule. */
static void
setup_board(bool deterministic)
{
	if (fetch_source == NULL)
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
	LM_CHECK(fetch_source != NULL);
	lm_cadr_fetch_power_on(fetch_source);
	lm_cadr_init(&machine, fetch_source);
	machine.deterministic = deterministic;
	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	bus = lm_cadr_memory_bus(&memory);
	clicks = 0;
	click_time = 0;
	LM_CHECK(lm_cadr_iob_init(&iob, &machine, &memory,
	                          &(lm_cadr_iob_host_t){.click = count_click,
	                                                .context = &clicks}));
}

static void
setup(void)
{
	setup_board(true);
}

static uint32_t
reg_read(uint32_t unibus)
{
	uint32_t value = 0x55555555;
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_read(&machine, &memory, UNIBUS(unibus), &value, &access) ==
	         LM_CADR_BUS_OK);
	return value;
}

static void
reg_write(uint32_t unibus, uint32_t value)
{
	lm_cadr_access_t access;

	LM_CHECK(lm_cadr_memory_write(&machine, &memory, UNIBUS(unibus), value, &access) ==
	         LM_CADR_BUS_OK);
}

/* The interrupt request, the funnel JUMP condition 5 reads (machine contract 10.4). */
static bool
interrupt_requested(void)
{
	uint32_t value = 0;
	lm_cadr_access_t access = {0};

	LM_CHECK(bus.call(bus.context, &machine, LM_CADR_REQUEST_INTERRUPT, &value, &access) ==
	         LM_CADR_BUS_OK);
	return value != 0;
}

/* Whether the Unibus interrupt with vector is pending in the interrupt status. */
static bool
vector_pending(uint32_t vector)
{
	uint32_t status = memory.busi.interrupt_status;

	return (status & LM_CADR_INTERRUPT_UNIBUS) && (status & VECTOR_BITS) == (vector & VECTOR_BITS);
}

static bool
records_equal(const lm_cadr_iobd_t *a, const lm_cadr_iobd_t *b)
{
	return a->csr == b->csr && a->keyboard_word == b->keyboard_word &&
	       a->mouse_y == b->mouse_y && a->mouse_x == b->mouse_x &&
	       a->microsecond_latch == b->microsecond_latch && a->line_clock == b->line_clock;
}

/* A record with every field nonzero and within its mask. */
static const lm_cadr_iobd_t busy_record = {
    .csr = 077, .keyboard_word = 012345670, .mouse_y = 054321,
    .mouse_x = 04321, .microsecond_latch = 0x89abcdef, .line_clock = 0177001,
};

LM_TEST(cadr_iob_power_on_clears_every_field_and_disarms_the_timer)
{
	setup();
	iob.state = busy_record;
	machine.counts.timer_due = 500;
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_POWER_ON);
	LM_CHECK(records_equal(&iob.state, &(lm_cadr_iobd_t){0}));
	LM_CHECK(machine.counts.timer_due == 0);
}

LM_TEST(cadr_iob_bus_reset_changes_nothing)
{
	setup();
	iob.state = busy_record;
	machine.counts.timer_due = 500;
	lm_cadr_memory_reset(&memory, LM_CADR_RESET_BUS);
	LM_CHECK(records_equal(&iob.state, &busy_record));
	LM_CHECK(machine.counts.timer_due == 500);
}

LM_TEST(cadr_iob_keyboard_registers_split_the_word_and_764100_clears_ready)
{
	setup();
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 012345670) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(iob.state.keyboard_word == 012345670);
	LM_CHECK(reg_read(CSR) == LM_CADR_IOB_CSR_KEYBOARD_READY);
	LM_CHECK(reg_read(KEYBOARD_HIGH) == 012345670u >> 16);
	LM_CHECK(iob.state.csr == LM_CADR_IOB_CSR_KEYBOARD_READY);
	LM_CHECK(reg_read(KEYBOARD_LOW) == (012345670u & 0177777u));
	LM_CHECK(iob.state.csr == 0);
	LM_CHECK(memory.busi.error_status == 0);
}

LM_TEST(cadr_iob_keyboard_word_waits_while_ready_is_set)
{
	setup();
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 1) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 2) == LM_CADR_IOB_KEY_BUSY);
	LM_CHECK(iob.state.keyboard_word == 1);
	(void)reg_read(KEYBOARD_LOW);
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 2) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(iob.state.keyboard_word == 2);
}

LM_TEST(cadr_iob_keyboard_refuses_a_word_wider_than_24_bits)
{
	setup();
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 0100000000) == LM_CADR_IOB_KEY_REFUSED);
	LM_CHECK(records_equal(&iob.state, &(lm_cadr_iobd_t){0}));
	LM_CHECK(!lm_cadr_iob_queue_key(&iob, 0100000000));
	LM_CHECK(iob.queue_count == 0);
}

LM_TEST(cadr_iob_keyboard_interrupt_reaches_the_request_with_vector_260)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	reg_write(CSR, LM_CADR_IOB_CSR_KEYBOARD_ENABLE);
	LM_CHECK(!interrupt_requested());
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 7) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_KEYBOARD));
	LM_CHECK(interrupt_requested());
}

LM_TEST(cadr_iob_interrupt_not_accepted_is_lost_and_not_presented_again)
{
	setup();
	reg_write(CSR, LM_CADR_IOB_CSR_KEYBOARD_ENABLE);
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 7) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(memory.busi.interrupt_status == 0);
	reg_write(INTERRUPT_STATUS, ACCEPT_UNIBUS);
	reg_write(INTERRUPT_CLEAR, 0);
	LM_CHECK(!interrupt_requested());
	LM_CHECK(iob.state.csr & LM_CADR_IOB_CSR_KEYBOARD_READY);
}

LM_TEST(cadr_iob_keyboard_without_enable_raises_nothing)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 7) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(!interrupt_requested());
}

LM_TEST(cadr_iob_host_queue_offers_one_word_at_a_time_in_order)
{
	setup();
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_BUSY);
	LM_CHECK(lm_cadr_iob_queue_key(&iob, 1));
	LM_CHECK(lm_cadr_iob_queue_key(&iob, 2));
	LM_CHECK(lm_cadr_iob_queue_key(&iob, 3));
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_BUSY);
	LM_CHECK(iob.state.keyboard_word == 1 && iob.queue_count == 2);
	LM_CHECK(reg_read(KEYBOARD_LOW) == 1);
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(reg_read(KEYBOARD_LOW) == 2);
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(reg_read(KEYBOARD_LOW) == 3);
	LM_CHECK(iob.queue_count == 0);
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_BUSY);
}

LM_TEST(cadr_iob_host_queue_refuses_a_word_when_full_and_wraps)
{
	setup();
	for (uint32_t i = 0; i < LM_CADR_IOB_QUEUE_WORDS; i++)
		LM_CHECK(lm_cadr_iob_queue_key(&iob, i));
	LM_CHECK(!lm_cadr_iob_queue_key(&iob, 0777));
	LM_CHECK(iob.queue_count == LM_CADR_IOB_QUEUE_WORDS);
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(lm_cadr_iob_queue_key(&iob, 0777));
	for (uint32_t i = 1; i < LM_CADR_IOB_QUEUE_WORDS; i++) {
		(void)reg_read(KEYBOARD_LOW);
		LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
		LM_CHECK(iob.state.keyboard_word == i);
	}
	(void)reg_read(KEYBOARD_LOW);
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(iob.state.keyboard_word == 0777 && iob.queue_count == 0);
}

LM_TEST(cadr_iob_boot_takes_its_word_at_once_after_the_boot_signal)
{
	setup();
	LM_CHECK(lm_cadr_iob_offer_key(&iob, 5) == LM_CADR_IOB_KEY_TAKEN);
	machine.pending.inhibit = false;
	machine.pending.unpc = 0123;
	LM_CHECK(lm_cadr_iob_boot(&iob, LM_CADR_BOOT_WARM));
	LM_CHECK(iob.state.keyboard_word == LM_CADR_BOOT_WORD_WARM);
	LM_CHECK(iob.state.csr & LM_CADR_IOB_CSR_KEYBOARD_READY);
	LM_CHECK(machine.pending.inhibit && machine.pending.unpc == 0);
}

LM_TEST(cadr_iob_boot_word_from_the_keyboard_raises_the_boot_signal)
{
	setup();
	machine.pending.unpc = 0123;
	LM_CHECK(lm_cadr_iob_offer_key(&iob, LM_CADR_BOOT_WORD_COLD) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(machine.pending.inhibit && machine.pending.unpc == 0);
	LM_CHECK(iob.state.keyboard_word == LM_CADR_BOOT_WORD_COLD);
}

LM_TEST(cadr_iob_boot_refused_on_a_faulted_machine_changes_nothing)
{
	setup();
	machine.stopped.status = LM_CADR_FAULT;
	machine.pending.unpc = 0123;
	LM_CHECK(!lm_cadr_iob_boot(&iob, LM_CADR_BOOT_COLD));
	LM_CHECK(lm_cadr_iob_offer_key(&iob, LM_CADR_BOOT_WORD_WARM) == LM_CADR_IOB_KEY_REFUSED);
	LM_CHECK(records_equal(&iob.state, &(lm_cadr_iobd_t){0}));
	LM_CHECK(machine.pending.unpc == 0123);
}

LM_TEST(cadr_iob_host_queue_delivers_a_boot_word_and_drops_a_refused_one)
{
	setup();
	LM_CHECK(lm_cadr_iob_queue_key(&iob, LM_CADR_BOOT_WORD_WARM));
	LM_CHECK(lm_cadr_iob_queue_key(&iob, LM_CADR_BOOT_WORD_COLD));
	LM_CHECK(lm_cadr_iob_queue_key(&iob, 3));
	machine.pending.unpc = 0123;
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(machine.pending.inhibit && machine.pending.unpc == 0);
	LM_CHECK(iob.state.keyboard_word == LM_CADR_BOOT_WORD_WARM);
	(void)reg_read(KEYBOARD_LOW);
	machine.stopped.status = LM_CADR_FAULT;
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_REFUSED);
	LM_CHECK(iob.queue_count == 1 && iob.state.keyboard_word == LM_CADR_BOOT_WORD_WARM);
	LM_CHECK(lm_cadr_iob_deliver_key(&iob) == LM_CADR_IOB_KEY_TAKEN);
	LM_CHECK(iob.state.keyboard_word == 3 && iob.queue_count == 0);
}

LM_TEST(cadr_iob_interval_timer_written_with_0_fires_at_the_next_check)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	machine.counts.vtime = 40;
	reg_write(INTERVAL_TIMER, 0);
	LM_CHECK(machine.counts.timer_due == 40);
	lm_cadr_iob_timer(&iob);
	LM_CHECK(machine.counts.timer_due == 0 && vector_pending(LM_CADR_IOB_VECTOR_CLOCK));
}

LM_TEST(cadr_iob_mouse_counts_wrap_at_12_bits_and_764104_clears_ready)
{
	setup_board(false);
	LM_CHECK(lm_cadr_iob_mouse(&iob, 5, -3, LM_CADR_IOB_MOUSE_HEAD));
	LM_CHECK(iob.state.mouse_x == 5 && iob.state.mouse_y == (07775u | 040000u));
	LM_CHECK(iob.state.csr == LM_CADR_IOB_CSR_MOUSE_READY);
	LM_CHECK(reg_read(MOUSE_X) == 5);
	LM_CHECK(iob.state.csr == LM_CADR_IOB_CSR_MOUSE_READY);
	LM_CHECK(reg_read(MOUSE_Y) == (07775u | 040000u));
	LM_CHECK(iob.state.csr == 0);
	/* Y: 4093 + 2047 + 2047 - 4096 = 4091 (decimal), then + 5 wraps to 0; the switches are replaced. */
	LM_CHECK(lm_cadr_iob_mouse(&iob, 2047, 2047, LM_CADR_IOB_MOUSE_TAIL));
	LM_CHECK(lm_cadr_iob_mouse(&iob, -2048, 2047, LM_CADR_IOB_MOUSE_TAIL | LM_CADR_IOB_MOUSE_MIDDLE));
	LM_CHECK(iob.state.mouse_x == 4 && iob.state.mouse_y == (07773u | 030000u));
	LM_CHECK(lm_cadr_iob_mouse(&iob, -2048, 5, 0));
	LM_CHECK(iob.state.mouse_x == 04004u && iob.state.mouse_y == 0);
}

LM_TEST(cadr_iob_mouse_event_that_changes_nothing_still_sets_ready)
{
	setup_board(false);
	LM_CHECK(lm_cadr_iob_mouse(&iob, 0, 0, 0));
	LM_CHECK(iob.state.csr == LM_CADR_IOB_CSR_MOUSE_READY);
	LM_CHECK(iob.state.mouse_x == 0 && iob.state.mouse_y == 0);
}

LM_TEST(cadr_iob_mouse_raises_264_only_with_csr_bit_1)
{
	setup_board(false);
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	reg_write(CSR, LM_CADR_IOB_CSR_REMOTE_MOUSE | LM_CADR_IOB_CSR_KEYBOARD_ENABLE |
	                   LM_CADR_IOB_CSR_CLOCK_ENABLE);
	LM_CHECK(lm_cadr_iob_mouse(&iob, 3, 0, 0));
	LM_CHECK(!interrupt_requested());
	LM_CHECK(iob.state.mouse_x == 3 && (iob.state.csr & LM_CADR_IOB_CSR_MOUSE_READY) != 0);
}

LM_TEST(cadr_iob_take_mouse_is_the_device_under_either_time)
{
	setup_board(true);
	LM_CHECK(lm_cadr_iob_take_mouse(&iob, -1, 1, LM_CADR_IOB_MOUSE_HEAD));
	LM_CHECK(iob.state.mouse_x == 07777u && iob.state.mouse_y == (1u | 040000u) &&
	         iob.state.csr == LM_CADR_IOB_CSR_MOUSE_READY);
	LM_CHECK(!lm_cadr_iob_take_mouse(&iob, 2048, 0, 0));
	LM_CHECK(!lm_cadr_iob_take_mouse(&iob, 0, -2049, 0));
	LM_CHECK(!lm_cadr_iob_take_mouse(&iob, 0, 0, 010));
	LM_CHECK(iob.state.mouse_x == 07777u && iob.state.mouse_y == (1u | 040000u));
}

/*
 * lm_cadr_iob_mouse_words gives what reads of 764104 and 764106 return,
 * for counters walked through negative values and every switch
 * combination, and leaves CSR bit 4 set where the 764104 read clears it.
 */
LM_TEST(cadr_iob_mouse_words_are_the_bus_reads_without_clearing_ready)
{
	static const int32_t moves[][2] = {{0, 0}, {-1, -1}, {2047, -2048}, {-2048, 5}, {1000, -1700}, {-3, 2047}};
	int32_t x = 0;
	int32_t y = 0;

	setup();
	for (size_t i = 0; i < sizeof moves / sizeof moves[0]; i++) {
		for (uint32_t switches = 0; switches < 8; switches++) {
			uint32_t words[2];

			LM_CHECK(lm_cadr_iob_take_mouse(&iob, moves[i][0], moves[i][1], switches));
			x += moves[i][0];
			y += moves[i][1];
			lm_cadr_iob_mouse_words(&iob, words);
			LM_CHECK(words[0] == (switches << 12 | ((uint32_t)y & 07777u)));
			LM_CHECK(words[1] == ((uint32_t)x & 07777u));
			LM_CHECK((iob.state.csr & LM_CADR_IOB_CSR_MOUSE_READY) != 0);
			LM_CHECK(reg_read(MOUSE_X) == words[1]);
			LM_CHECK((iob.state.csr & LM_CADR_IOB_CSR_MOUSE_READY) != 0);
			LM_CHECK(reg_read(MOUSE_Y) == words[0]);
			LM_CHECK((iob.state.csr & LM_CADR_IOB_CSR_MOUSE_READY) == 0);
		}
	}
}

LM_TEST(cadr_iob_mouse_interrupt_reaches_the_request_with_vector_264)
{
	setup_board(false);
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	reg_write(CSR, LM_CADR_IOB_CSR_MOUSE_ENABLE);
	LM_CHECK(lm_cadr_iob_mouse(&iob, 1, 1, 0));
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_MOUSE));
	LM_CHECK(interrupt_requested());
}

LM_TEST(cadr_iob_mouse_refuses_bad_input_and_deterministic_time)
{
	setup_board(false);
	LM_CHECK(!lm_cadr_iob_mouse(&iob, 2048, 0, 0));
	LM_CHECK(!lm_cadr_iob_mouse(&iob, -2049, 0, 0));
	LM_CHECK(!lm_cadr_iob_mouse(&iob, 0, 2048, 0));
	LM_CHECK(!lm_cadr_iob_mouse(&iob, 0, -2049, 0));
	LM_CHECK(!lm_cadr_iob_mouse(&iob, 0, 0, 010));
	LM_CHECK(records_equal(&iob.state, &(lm_cadr_iobd_t){0}));
	setup_board(true);
	LM_CHECK(!lm_cadr_iob_mouse(&iob, 1, 1, 0));
	LM_CHECK(records_equal(&iob.state, &(lm_cadr_iobd_t){0}));
}

LM_TEST(cadr_iob_csr_takes_only_its_enables_and_raises_nothing)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	iob.state.csr = LM_CADR_IOB_CSR_KEYBOARD_READY | LM_CADR_IOB_CSR_MOUSE_READY;
	reg_write(CSR, 0177777);
	LM_CHECK(iob.state.csr == 077);
	LM_CHECK(reg_read(CSR) == 077);
	LM_CHECK(!interrupt_requested());
	reg_write(CSR, 0);
	LM_CHECK(iob.state.csr == 060);
}

LM_TEST(cadr_iob_clock_latches_vtime_and_advances_it_under_deterministic_time)
{
	setup();
	machine.counts.vtime = 0x12345678;
	LM_CHECK(reg_read(CLOCK_LOW) == 0x5678);
	LM_CHECK(iob.state.microsecond_latch == 0x12345678);
	LM_CHECK(machine.counts.vtime == 0x12345679);
	LM_CHECK(reg_read(CLOCK_HIGH) == 0x1234);
	LM_CHECK(machine.counts.vtime == 0x12345679);
	LM_CHECK(reg_read(CLOCK_LOW) == 0x5679);
	machine.counts.vtime = UINT64_C(0x1ffffffff);
	LM_CHECK(reg_read(CLOCK_LOW) == 0xffff);
	LM_CHECK(iob.state.microsecond_latch == 0xffffffff);
}

LM_TEST(cadr_iob_clock_does_not_advance_vtime_under_interactive_time)
{
	setup_board(false);
	machine.counts.vtime = 1000;
	LM_CHECK(reg_read(CLOCK_LOW) == 1000);
	LM_CHECK(machine.counts.vtime == 1000);
}

LM_TEST(cadr_iob_interval_timer_fires_vector_274_on_deterministic_time)
{
	setup();
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	machine.counts.vtime = 100;
	reg_write(INTERVAL_TIMER, 10);
	LM_CHECK(machine.counts.timer_due == 260);
	machine.counts.vtime = 259;
	lm_cadr_iob_timer(&iob);
	LM_CHECK(machine.counts.timer_due == 260 && !interrupt_requested());
	machine.counts.vtime = 260;
	lm_cadr_iob_timer(&iob); /* CSR bit 3 is clear: the timer fires anyway */
	LM_CHECK(machine.counts.timer_due == 0);
	LM_CHECK(vector_pending(LM_CADR_IOB_VECTOR_CLOCK));
	LM_CHECK(interrupt_requested());
	LM_CHECK(iob.state.csr == 0);
	reg_write(INTERRUPT_CLEAR, 0);
	machine.counts.vtime = 1000;
	lm_cadr_iob_timer(&iob);
	LM_CHECK(!interrupt_requested());
}

LM_TEST(cadr_iob_interval_timer_write_replaces_an_armed_timer)
{
	setup();
	machine.counts.vtime = 50;
	reg_write(INTERVAL_TIMER, 0177777);
	LM_CHECK(machine.counts.timer_due == 50u + 16u * 0177777u);
	machine.counts.vtime = 70;
	reg_write(INTERVAL_TIMER, 1);
	LM_CHECK(machine.counts.timer_due == 86);
}

LM_TEST(cadr_iob_line_clock_counts_ticks_modulo_65536)
{
	setup();
	lm_cadr_iob_tick(&iob);
	LM_CHECK(reg_read(INTERVAL_TIMER) == 1);
	iob.state.line_clock = 0177777;
	lm_cadr_iob_tick(&iob);
	LM_CHECK(iob.state.line_clock == 0 && reg_read(INTERVAL_TIMER) == 0);
}

LM_TEST(cadr_iob_beeper_clicks_with_the_virtual_time)
{
	setup();
	machine.counts.vtime = 4242;
	LM_CHECK(reg_read(BEEPER) == 0);
	LM_CHECK(clicks == 1 && click_time == 4242);
	reg_write(BEEPER, 0177777);
	LM_CHECK(clicks == 2);
	LM_CHECK(records_equal(&iob.state, &(lm_cadr_iobd_t){0}));
}

LM_TEST(cadr_iob_read_only_writes_and_quiet_registers_set_no_error)
{
	static const uint32_t dropped[] = {KEYBOARD_LOW, KEYBOARD_HIGH, MOUSE_Y, MOUSE_X,
	                                   CLOCK_LOW,    CLOCK_HIGH,    0764160u, 0764166u};
	static const uint32_t zero_reads[] = {GPIO, 0764160u, 0764166u, 0764170u, 0764176u};

	setup();
	iob.state = busy_record;
	machine.counts.vtime = 77;
	for (size_t i = 0; i < sizeof dropped / sizeof dropped[0]; i++)
		reg_write(dropped[i], 0177777);
	for (size_t i = 0; i < sizeof zero_reads / sizeof zero_reads[0]; i++)
		LM_CHECK(reg_read(zero_reads[i]) == 0);
	LM_CHECK(records_equal(&iob.state, &busy_record));
	LM_CHECK(machine.counts.vtime == 77 && machine.counts.timer_due == 0);
	LM_CHECK(memory.busi.error_status == 0);
}

/* Every stop leaves the record, the counts and the bus interface as they were. */
static void
check_stop(uint32_t unibus, bool write)
{
	uint32_t value = 0;
	lm_cadr_access_t access;
	lm_cadr_bus_result_t result;

	iob.state = busy_record;
	machine.counts.vtime = 77;
	machine.counts.timer_due = 0;
	memory.busi = (lm_cadr_busi_t){.interrupt_status = ACCEPT_UNIBUS};
	result = write ? lm_cadr_memory_write(&machine, &memory, UNIBUS(unibus), 0177777, &access)
	               : lm_cadr_memory_read(&machine, &memory, UNIBUS(unibus), &value, &access);
	LM_CHECK(result == LM_CADR_BUS_UNIMPLEMENTED);
	LM_CHECK(access.address == UNIBUS(unibus) && access.write == write);
	LM_CHECK(records_equal(&iob.state, &busy_record));
	LM_CHECK(machine.counts.vtime == 77 && machine.counts.timer_due == 0);
	LM_CHECK(memory.busi.interrupt_status == ACCEPT_UNIBUS && memory.busi.error_status == 0);
	LM_CHECK(clicks == 0);
}

LM_TEST(cadr_iob_every_stop_leaves_the_records_untouched)
{
	setup();
	for (uint32_t a = 0764000u; a <= 0764076u; a += 2) {
		check_stop(a, false);
		check_stop(a, true);
	}
	for (uint32_t a = 0764114u; a <= 0764116u; a += 2) {
		check_stop(a, false);
		check_stop(a, true);
	}
	/* The unassigned words; the Chaosnet interface's registers have a slot of their own. */
	for (uint32_t a = 0764130u; a <= 0764136u; a += 2) {
		check_stop(a, false);
		check_stop(a, true);
	}
	check_stop(GPIO, true);
	for (uint32_t a = 0764170u; a <= 0764176u; a += 2)
		check_stop(a, true);
}

/* --- Interactive time between slices (engine 9.2) ------------------------- */

LM_TEST(cadr_advance_time_ticks_once_moves_next_tick_and_never_steps_back)
{
	lm_cadr_run_t run = {.iob = &iob};

	setup_board(false);
	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	machine.counts.next_tick = LM_CADR_TICK_US;
	machine.counts.timer_due = 40000;
	/* Three periods passed: one tick, the next tick above vtime, the timer due. */
	LM_CHECK(lm_cadr_advance_time(&machine, &run, 50000));
	LM_CHECK(machine.counts.vtime == 50000 && iob.state.line_clock == 1);
	LM_CHECK(machine.counts.next_tick == 3u * LM_CADR_TICK_US);
	LM_CHECK(machine.counts.timer_due == 0 && vector_pending(LM_CADR_IOB_VECTOR_CLOCK));
	/* An earlier host time leaves vtime and raises no tick. */
	LM_CHECK(lm_cadr_advance_time(&machine, &run, 100));
	LM_CHECK(machine.counts.vtime == 50000 && iob.state.line_clock == 1);
}

LM_TEST(cadr_advance_time_is_refused_under_deterministic_time)
{
	lm_cadr_run_t run = {.iob = &iob};

	setup_board(true);
	machine.counts.next_tick = LM_CADR_TICK_US;
	LM_CHECK(!lm_cadr_advance_time(&machine, &run, 50000));
	LM_CHECK(machine.counts.vtime == 0 && iob.state.line_clock == 0);
	LM_CHECK(machine.counts.next_tick == LM_CADR_TICK_US);
}
