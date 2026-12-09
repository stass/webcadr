/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The microload lookup, the boundary test, the BOUNDARY stop, the digest's
 * budget charge, the boundary's deliveries and the boundary record
 * (docs/microcode-engine.md 3.6, 7.1, 9.1, 9.3, 10; section 12, rows
 * "Microload record" and "Boundary stop").
 *
 * The control store holds the committed MCR1 contents, so the lookup
 * returns the generated record; its boundary DISPATCH is the word at
 * I-memory 166 (QMLP+2, docs/reference.md), dispatching through D-memory
 * 2300. A machine "at the boundary" has upc 166 and PROM-disable in force.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "lm/cadr.h"
#include "lm/cadr_chaos.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm/peer.h"
#include "lm_test.h"
#include "peer_guest.h"

#define MCR1 "tests/fixtures/100/microload/mcr1.imem"
#define FRAMES 4u
#define BOUNDARY_UPC 0166u
#define ZERO_WORD_UPC 030241u /* an MCR1 word that is 0 */
#define PROM_DISABLE (UINT32_C(1) << LM_CADR_MODE_PROMDISABLE_POS)
#define MISC_SHIFT 10u
#define DADDR_SHIFT 12u
#define VECTOR_BITS UINT32_C(01774)
#define ACCEPT_UNIBUS (UINT32_C(1) << 10)

static uint64_t fetch_storage[20000];
static lm_cadr_fetch_t *fetch_source;
static uint64_t mcr1[LM_CADR_CONTROL_STORE_WORDS];
static uint32_t memory_words[FRAMES * LM_CADR_PAGE_WORDS];
static lm_cadr_memory_t memory;
static lm_cadr_bus_t bus;
static lm_cadr_iob_t iob;
static lm_cadr_tv_t tv;
static lm_cadr_chaos_t chaos;
/* A label whose pack name no site has: the interface takes MIT's address, 3050. */
static const lm_disk_label_t unnamed;
static lm_cadr_t machine;
static lm_cadr_measure_t measure;
static lm_cadr_stop_t stop;

/* The MCR1 contents, little-endian words in address order. */
static void
read_mcr1(void)
{
	FILE *f = fopen(MCR1, "rb");
	uint8_t bytes[8];

	LM_CHECK(f != NULL);
	if (f == NULL)
		return;
	for (size_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++) {
		uint64_t w = 0;

		LM_CHECK(fread(bytes, 1, sizeof(bytes), f) == sizeof(bytes));
		for (unsigned b = 0; b < 8; b++)
			w |= (uint64_t)bytes[b] << (8u * b);
		mcr1[i] = w;
	}
	fclose(f);
}

/*
 * A powered-on machine with memory, the board and the TV, the control
 * store MCR1, PROM-disable in force and upc at the boundary DISPATCH.
 * prom, when not NULL, is the PROM image of count words.
 */
static lm_cadr_t *
at_boundary(bool deterministic, const uint64_t *prom, size_t count)
{
	lm_cadr_t *m = &machine;

	if (fetch_source == NULL) {
		fetch_source = lm_cadr_fetch_init(fetch_storage, sizeof(fetch_storage));
		read_mcr1();
	}
	LM_CHECK(fetch_source != NULL);
	LM_CHECK(lm_cadr_power_on(m, fetch_source, &measure, prom, count));
	m->deterministic = deterministic;
	for (uint32_t i = 0; i < LM_CADR_CONTROL_STORE_WORDS; i++)
		lm_cadr_fetch_store(m->fetch, i, mcr1[i]);
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, false);
	m->upc = BOUNDARY_UPC;
	m->pending = (lm_cadr_pending_t){.unpc = BOUNDARY_UPC + 1u};

	LM_CHECK(lm_cadr_memory_init(&memory, memory_words, FRAMES * LM_CADR_PAGE_WORDS, FRAMES));
	bus = lm_cadr_memory_bus(&memory);
	LM_CHECK(lm_cadr_iob_init(&iob, m, &memory, &(lm_cadr_iob_host_t){.click = NULL}));
	LM_CHECK(lm_cadr_tv_init(&tv, &memory));
	LM_CHECK(lm_cadr_chaos_init(&chaos, &memory, &unnamed, NULL, &(lm_cadr_chaos_host_t){.transmit = NULL}));
	return m;
}

static lm_cadr_status_t
run_with(lm_cadr_t *m, const lm_cadr_run_t *run, uint64_t budget)
{
	return lm_cadr_run(m, &measure, &bus, run, budget, &stop);
}

static lm_cadr_status_t
run(lm_cadr_t *m, bool stop_at_boundary, uint64_t budget)
{
	return run_with(m, &(lm_cadr_run_t){.iob = &iob, .tv = &tv, .stop_at_boundary = stop_at_boundary},
	                budget);
}

/* The next step at upc, the word there OA-modified by oa, inhibited or not. */
static void
place(lm_cadr_t *m, uint32_t upc, uint64_t oa, bool inhibit)
{
	m->upc = upc;
	m->pending.unpc = upc;
	m->pending.oa = oa;
	m->pending.inhibit = inhibit;
}

/* Whether the next step is a boundary, by the record it would take. */
static bool
is_boundary(lm_cadr_t *m)
{
	lm_cadr_record_t r;

	return lm_cadr_take_record(m, &r) != LM_CADR_TAKE_NOT_BOUNDARY;
}

/* --- The lookup (engine 3.6) --------------------------------------------- */

LM_TEST(cadr_lookup_returns_the_mcr1_record_only_while_mcr1_is_fetched)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	const lm_cadr_microload_t *r;
	bool computed = false;

	/* The digest of the committed contents is the record's key (sources.lock). */
	r = lm_cadr_fetch_lookup(m->fetch, &computed);
	LM_CHECK(r != NULL && computed);
	LM_CHECK(r != NULL && r->boundary == 02300 && r->m_inst_buffer == 031 && r->m_ap == 021 &&
	         r->a_pdl_virtual_address == 0431 && r->a_pdl_head == 0432);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, &computed) == r && !computed);

	/* One word written: no record, though the digest was kept before. */
	lm_cadr_fetch_store(m->fetch, ZERO_WORD_UPC, 1);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, &computed) == NULL && computed);
	lm_cadr_fetch_store(m->fetch, ZERO_WORD_UPC, 0);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, &computed) == r && computed);

	/* A PROM-disable change due: the next fetch uses the PROM, so nothing. */
	lm_cadr_fetch_load_mode(m->fetch, PROM_DISABLE, true);
	LM_CHECK(lm_cadr_fetch_lookup(m->fetch, &computed) == NULL && !computed);
}

/* --- The five conditions (engine 7.1) ------------------------------------ */

LM_TEST(cadr_boundary_is_the_uninhibited_control_store_dispatch_through_the_record_address)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	uint64_t dispatch = mcr1[BOUNDARY_UPC];
	uint64_t misc_mask = (uint64_t)LM_CADR_FIELD_MASK(LM_CADR_F_MISC_SIZE) << MISC_SHIFT;
	uint64_t daddr_mask = (uint64_t)LM_CADR_FIELD_MASK(LM_CADR_F_DISPATCH_ADDRESS_SIZE)
	                      << DADDR_SHIFT;

	LM_CHECK(is_boundary(m));

	/* 1. An inhibited step is not one. */
	place(m, BOUNDARY_UPC, 0, true);
	LM_CHECK(!is_boundary(m));

	/* 3. A word OA modification turns into the DISPATCH is one; the fetched word is not tested. */
	place(m, ZERO_WORD_UPC, dispatch, false);
	LM_CHECK(is_boundary(m));

	/* 4. A DISPATCH that writes dispatch memory is not one. */
	place(m, ZERO_WORD_UPC,
	      (dispatch & ~misc_mask) | ((uint64_t)LM_CADR_MISC_WRITE_DISPATCH_RAM << MISC_SHIFT), false);
	LM_CHECK(!is_boundary(m));

	/* 5. A DISPATCH through another address is not one. */
	place(m, ZERO_WORD_UPC, (dispatch & ~daddr_mask) | ((uint64_t)02301 << DADDR_SHIFT), false);
	LM_CHECK(!is_boundary(m));

	/* 2. The same word fetched from the PROM is not one. */
	static uint64_t prom[LM_CADR_PROM_WORDS];

	prom[BOUNDARY_UPC] = dispatch;
	m = at_boundary(false, prom, LM_CADR_PROM_WORDS);
	lm_cadr_fetch_load_mode(m->fetch, 0, false);
	LM_CHECK(lm_cadr_fetch_word(m->fetch, BOUNDARY_UPC) == dispatch);
	LM_CHECK(!is_boundary(m));
}

/* --- The BOUNDARY stop (engine 7.1, 10) ---------------------------------- */

LM_TEST(cadr_boundary_stop_comes_before_the_work_and_the_resuming_call_executes_it)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	lm_cadr_counts_t counts;

	/* An inhibited step at 166 that comes back to 166: the boundary is the second step. */
	place(m, BOUNDARY_UPC, 0, true);
	LM_CHECK(run(m, true, 100) == LM_CADR_BOUNDARY);
	LM_CHECK(stop.upc == BOUNDARY_UPC && stop.word == mcr1[BOUNDARY_UPC] &&
	         stop.cause == LM_CADR_CAUSE_NONE);
	LM_CHECK(m->counts.steps == 1 && m->counts.icount == 0 && m->upc == BOUNDARY_UPC);

	/* Asking again is no loop: the call starts on the boundary and executes it. */
	counts = m->counts;
	LM_CHECK(run(m, true, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.steps == counts.steps + 1 && m->counts.icount == 1);
	LM_CHECK(m->opc[0] == BOUNDARY_UPC);
}

LM_TEST(cadr_boundary_is_tested_before_the_budget)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);

	/* One unit runs the inhibited step; the boundary after it is reported, not BUDGET. */
	place(m, BOUNDARY_UPC, 0, true);
	LM_CHECK(run(m, true, 1) == LM_CADR_BOUNDARY && m->counts.steps == 1);

	/* Without the stop asked, the budget ends the run at the boundary, its work not done. */
	place(m, BOUNDARY_UPC, 0, true);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.steps == 2 && m->counts.icount == 0 && m->upc == BOUNDARY_UPC);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET && m->counts.icount == 1);
}

/* --- The budget charge (engine 9.3) -------------------------------------- */

LM_TEST(cadr_lookup_that_computes_the_digest_costs_16384_units_once)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);

	/* The inhibited step makes no lookup; the boundary's computes the digest. */
	place(m, BOUNDARY_UPC, 0, true);
	LM_CHECK(run(m, false, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.steps == 1 && m->counts.icount == 0);

	/* The digest is kept: the boundary now costs its one unit. */
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET && m->counts.steps == 2 && m->counts.icount == 1);

	/* A control-store write: the next lookup computes and is charged again. */
	lm_cadr_fetch_store(m->fetch, ZERO_WORD_UPC, 0);
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run(m, false, LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET && m->counts.steps == 2);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET && m->counts.steps == 3);
}

/* --- Deterministic time (engine 9.1) ------------------------------------- */

LM_TEST(cadr_deterministic_time_stops_on_a_control_store_with_no_record)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);

	lm_cadr_fetch_store(m->fetch, ZERO_WORD_UPC, 1);
	place(m, ZERO_WORD_UPC - 1u, 0, false);
	LM_CHECK(run(m, false, 100000) == LM_CADR_UNIMPLEMENTED);
	LM_CHECK(stop.cause == LM_CADR_CAUSE_NO_MICROLOAD && stop.upc == ZERO_WORD_UPC - 1u);
	LM_CHECK(m->counts.steps == 0);
	LM_CHECK(run(m, false, 1) == LM_CADR_UNIMPLEMENTED && m->stopped.cause == LM_CADR_CAUSE_NO_MICROLOAD);

	/* Interactive time runs it. */
	m = at_boundary(false, NULL, 0);
	lm_cadr_fetch_store(m->fetch, ZERO_WORD_UPC, 1);
	place(m, ZERO_WORD_UPC, 0, true);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET && m->counts.steps == 1);
}

LM_TEST(cadr_boundary_advances_vtime_and_raises_the_tick_when_due)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);

	/* The first boundary from power-on completes no macroinstruction: no advance. */
	tv.state.mode = UINT32_C(1) << 3;
	m->counts.vtime = LM_CADR_TICK_US - 1u;
	LM_CHECK(run(m, false, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.icount == 1 && m->counts.vtime == LM_CADR_TICK_US - 1u);
	LM_CHECK(iob.state.line_clock == 0 && m->counts.next_tick == LM_CADR_TICK_US);

	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.vtime == LM_CADR_TICK_US && iob.state.line_clock == 1);
	LM_CHECK((tv.state.mode & (UINT32_C(1) << 4)) != 0);
	LM_CHECK(m->counts.next_tick == 2u * LM_CADR_TICK_US);

	/*
	 * Clock reads took vtime past three multiples (2, 3 and 4 periods):
	 * the line clock counts each, the TV raises once.
	 */
	tv.state.mode = UINT32_C(1) << 3;
	m->counts.vtime = 4u * LM_CADR_TICK_US + 5u;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET);
	LM_CHECK(iob.state.line_clock == 4 && m->counts.next_tick == 5u * LM_CADR_TICK_US);
	LM_CHECK((tv.state.mode & (UINT32_C(1) << 4)) != 0);

	/* Interactive time makes no delivery; icount still counts. */
	m->deterministic = false;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.icount == 4 && m->counts.vtime == 4u * LM_CADR_TICK_US + 6u);
}

LM_TEST(cadr_boundary_fires_the_interval_timer_when_vtime_reaches_it)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);

	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	m->counts.icount = 1;
	m->counts.vtime = 100;
	m->counts.timer_due = 102;
	LM_CHECK(run(m, false, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.timer_due == 102);

	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run(m, false, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.timer_due == 0);
	LM_CHECK((memory.busi.interrupt_status & LM_CADR_INTERRUPT_UNIBUS) != 0 &&
	         (memory.busi.interrupt_status & VECTOR_BITS) == LM_CADR_IOB_VECTOR_CLOCK);
}

LM_TEST(cadr_boundary_delivers_logged_input_in_order_after_the_timer)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {{.count = 0, .word = 0101}, {.count = 0, .word = 0102},
	                                      {.count = 5, .word = 0103}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .log = log, .log_count = 3};

	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	iob.state.csr = LM_CADR_IOB_CSR_KEYBOARD_ENABLE;
	m->counts.icount = 1;
	m->counts.timer_due = 1;

	/* The timer and a key at one boundary: the key is raised last, so its vector stands. */
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.timer_due == 0 && iob.state.keyboard_word == 0101);
	LM_CHECK((memory.busi.interrupt_status & VECTOR_BITS) == LM_CADR_IOB_VECTOR_KEYBOARD);
	LM_CHECK(m->counts.events_delivered == 1);

	/* The board is busy: the second waits, and the third behind it. */
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET && m->counts.events_delivered == 1);

	/* Read, the board takes the second at the next boundary; the third is not due. */
	iob.state.csr &= ~LM_CADR_IOB_CSR_KEYBOARD_READY;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 2 && iob.state.keyboard_word == 0102);
}

LM_TEST(cadr_boundary_delivers_logged_mouse_events_in_log_order_with_keys)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {
	    {.count = 0, .kind = LM_CADR_EVENT_MOUSE, .dx = 3, .dy = -1, .switches = 1},
	    {.count = 0, .word = 0101},
	    {.count = 0, .word = 0102},
	    {.count = 0, .kind = LM_CADR_EVENT_MOUSE, .dx = 1, .dy = 1}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .log = log, .log_count = 4};

	memory.busi.interrupt_status = ACCEPT_UNIBUS;
	iob.state.csr = LM_CADR_IOB_CSR_MOUSE_ENABLE | LM_CADR_IOB_CSR_KEYBOARD_ENABLE;
	m->counts.icount = 1;

	/* The mouse event and the first key at one boundary; the held key keeps the last waiting. */
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 2 && iob.state.keyboard_word == 0101);
	LM_CHECK(iob.state.mouse_x == 3 && iob.state.mouse_y == (07777u | 010000u));
	LM_CHECK((iob.state.csr & LM_CADR_IOB_CSR_MOUSE_READY) != 0);
	LM_CHECK((memory.busi.interrupt_status & VECTOR_BITS) == LM_CADR_IOB_VECTOR_KEYBOARD);

	/* Read, the board takes the second key and the mouse event behind it. */
	iob.state.csr &= ~(LM_CADR_IOB_CSR_KEYBOARD_READY | LM_CADR_IOB_CSR_MOUSE_READY);
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 4 && iob.state.keyboard_word == 0102);
	LM_CHECK(iob.state.mouse_x == 4 && iob.state.mouse_y == 0);
	LM_CHECK((iob.state.csr & LM_CADR_IOB_CSR_MOUSE_READY) != 0);
}

LM_TEST(cadr_boundary_skips_a_mouse_event_out_of_range_and_an_unknown_kind)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {
	    {.count = 0, .kind = LM_CADR_EVENT_MOUSE, .dx = 2048},
	    {.count = 0, .kind = (lm_cadr_event_kind_t)7, .word = 0101},
	    {.count = 0, .kind = LM_CADR_EVENT_MOUSE, .dy = 5}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .log = log, .log_count = 3};

	m->counts.icount = 1;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 3 && iob.state.keyboard_word == 0);
	LM_CHECK(iob.state.mouse_x == 0 && iob.state.mouse_y == 5);
}

LM_TEST(cadr_boundary_resumes_the_log_at_its_position_after_a_mouse_event)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {
	    {.count = 0, .kind = LM_CADR_EVENT_MOUSE, .dx = 100, .switches = 7},
	    {.count = 0, .kind = LM_CADR_EVENT_MOUSE, .dx = -1, .dy = 2, .switches = 4}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .log = log, .log_count = 2};

	/* As an image saved after the first event loads: its counters, the event count and the position. */
	iob.state.mouse_x = 100;
	iob.state.mouse_y = 070000;
	m->counts.events_delivered = 1;
	m->log_position = 1;
	m->counts.icount = 1;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 2 && m->log_position == 2);
	LM_CHECK(iob.state.mouse_x == 99 && iob.state.mouse_y == (2u | 040000u));
}

LM_TEST(cadr_boundary_delivers_a_logged_packet_at_the_first_boundary_receive_is_empty)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const uint32_t first[] = {1, 2, 0177777}, second[] = {4};
	static const lm_cadr_event_t log[] = {
	    {.count = 0, .kind = LM_CADR_EVENT_CHAOS, .words = first, .nwords = 3},
	    {.count = 0, .word = 0101},
	    {.count = 0, .kind = LM_CADR_EVENT_CHAOS, .words = second, .nwords = 1},
	    {.count = 9, .kind = LM_CADR_EVENT_CHAOS, .words = second, .nwords = 1}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .log = log, .log_count = 4};

	/* A packet unread: the first waits, and the key behind it. */
	chaos.state.flags = 0;
	chaos.state.receive_size = 1;
	m->counts.icount = 1;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 0 && iob.state.keyboard_word == 0);
	LM_CHECK(chaos.state.receive_size == 1);

	/* Read: the first packet and the key at the next boundary; the second packet waits. */
	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 2 && iob.state.keyboard_word == 0101);
	LM_CHECK(chaos.state.receive_size == 3 && chaos.state.flags == 0);
	LM_CHECK(chaos.state.receive_buffer[0] == 1 && chaos.state.receive_buffer[2] == 0177777);
	LM_CHECK((chaos.state.csr & LM_CADR_CHAOS_CSR_RECEIVE_DONE) != 0);

	/* Read again: the second packet, though the keyboard is still busy; the last is not due. */
	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 3 && chaos.state.receive_size == 1);
	LM_CHECK(chaos.state.receive_buffer[0] == 4);
}

LM_TEST(cadr_boundary_holds_a_logged_packet_behind_a_busy_keyboard)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const uint32_t packet[] = {7};
	static const lm_cadr_event_t log[] = {
	    {.count = 0, .word = 0101},
	    {.count = 0, .word = 0102},
	    {.count = 0, .kind = LM_CADR_EVENT_CHAOS, .words = packet, .nwords = 1}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .log = log, .log_count = 3};

	m->counts.icount = 1;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 1 && iob.state.keyboard_word == 0101);
	LM_CHECK((chaos.state.flags & LM_CADR_CHAOS_RECEIVE_EMPTY) != 0 && chaos.state.receive_size == 0);

	/* Read: the second key and the packet behind it. */
	iob.state.csr &= ~LM_CADR_IOB_CSR_KEYBOARD_READY;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 3 && iob.state.keyboard_word == 0102);
	LM_CHECK(chaos.state.receive_size == 1 && chaos.state.receive_buffer[0] == 7);
}

LM_TEST(cadr_boundary_holds_a_logged_event_whose_device_is_not_attached)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const uint32_t packet[] = {7};
	static const lm_cadr_event_t log[] = {
	    {.count = 0, .kind = LM_CADR_EVENT_CHAOS, .words = packet, .nwords = 1},
	    {.count = 0, .word = 0101}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .log = log, .log_count = 2};

	m->counts.icount = 1;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 0 && iob.state.keyboard_word == 0);
}

LM_TEST(cadr_boundary_skips_a_logged_packet_the_interface_refuses)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const uint32_t wide[] = {0200000};
	static const lm_cadr_event_t log[] = {
	    {.count = 0, .kind = LM_CADR_EVENT_CHAOS, .words = wide, .nwords = 0},
	    {.count = 0, .kind = LM_CADR_EVENT_CHAOS, .words = wide, .nwords = 1}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .log = log, .log_count = 2};

	m->counts.icount = 1;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 2 && chaos.state.receive_size == 0);
	LM_CHECK((chaos.state.flags & LM_CADR_CHAOS_RECEIVE_EMPTY) != 0);
}

/* --- The record (engine 7.1) --------------------------------------------- */

LM_TEST(cadr_boundary_record_reads_the_registers_the_microload_record_names)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	lm_cadr_record_t r;

	m->counts.icount = 41;
	m->lc = 01002;              /* pc 01000, bit 1 clear: the low half */
	*lm_cadr_m(m, 031) = 0x12345678;
	*lm_cadr_a(m, 0431) = 0300000;
	*lm_cadr_a(m, 0432) = 01770;
	m->pdl_pointer = 5;         /* (5 - 01770) mod 1024 = 015 */
	*lm_cadr_pdl(m, 5) = 0xdeadbeef;
	*lm_cadr_m(m, 021) = 01773; /* (01773 - 01770) mod 1024 = 3 */

	LM_CHECK(lm_cadr_take_record(m, &r) == LM_CADR_TAKE_RECORD);
	LM_CHECK(r.count == 42 && r.upc == BOUNDARY_UPC && r.pc == 01000 && r.inst == 0x5678);
	LM_CHECK(r.sp == 0300015 && r.tos == 0xdeadbeef && r.fp == 0300003);

	m->lc = 01004; /* pc 01002: the high half */
	LM_CHECK(lm_cadr_take_record(m, &r) == LM_CADR_TAKE_RECORD && r.inst == 0x1234);

	/* Interrupt-control bit 29 set: a boundary not of the adapter's shape. */
	m->interrupt_control = UINT32_C(1) << 29;
	LM_CHECK(lm_cadr_take_record(m, &r) == LM_CADR_TAKE_SHAPE);
}

/* --- The peer's turn (docs/chaosnet-peer.md 3.1) ---------------------------- */

/* The inputs a run reported delivered, copied (lm_cadr_run_t.delivered). */
static struct {
	size_t count;
	lm_cadr_event_t events[4];
	uint32_t words[4][LM_PEER_PACKET_WORDS];
} reported;

static void
record_delivery(void *context, const lm_cadr_event_t *e)
{
	(void)context;
	LM_CHECK(reported.count < 4);
	if (reported.count >= 4)
		return;
	reported.events[reported.count] = *e;
	if (e->kind == LM_CADR_EVENT_CHAOS) {
		LM_CHECK(e->nwords <= LM_PEER_PACKET_WORDS);
		for (uint32_t i = 0; i < e->nwords && i < LM_PEER_PACKET_WORDS; i++)
			reported.words[reported.count][i] = e->words[i];
		reported.events[reported.count].words = reported.words[reported.count];
	}
	reported.count++;
}

/* A peer with a start time, holding its ANS to the guest's TIME RFC. */
static lm_peer_t *
peer_with_answer(void)
{
	static const char contact[] = "TIME";
	lm_peer_t *peer = peer_deterministic(true, 1000);
	guest_packet_t rfc = {.opcode = 01, .src_index = 1, .data = contact, .nbytes = 4};

	LM_CHECK(guest_send(peer, &rfc, 0) == LM_PEER_QUEUED);
	reported.count = 0;
	return peer;
}

/* The receive buffer holds the packet whose words the run reported. */
static bool
received(const lm_cadr_event_t *e)
{
	if (e->kind != LM_CADR_EVENT_CHAOS || e->nwords != chaos.state.receive_size)
		return false;
	for (uint32_t i = 0; i < e->nwords; i++)
		if (chaos.state.receive_buffer[i] != e->words[i])
			return false;
	return true;
}

LM_TEST(cadr_boundary_offers_the_peers_packet_after_the_logged_key)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {{.count = 0, .word = 0101}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .log = log, .log_count = 1,
	                      .peer = peer_with_answer(), .delivered = record_delivery};

	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	m->counts.icount = 7;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	/* Both inputs count; only the logged key moves the log's position. */
	LM_CHECK(m->counts.events_delivered == 2 && m->log_position == 1 && iob.state.keyboard_word == 0101);
	LM_CHECK((chaos.state.receive_buffer[0] >> 8) == 05); /* ANS */
	LM_CHECK(reported.count == 2);
	LM_CHECK(reported.events[0].kind == LM_CADR_EVENT_KEY && reported.events[0].word == 0101);
	LM_CHECK(reported.events[0].count == 7 && reported.events[1].count == 7);
	LM_CHECK(received(&reported.events[1]));

	/* Nothing more to send: the next boundary reports nothing. */
	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET);
	LM_CHECK(reported.count == 2);
}

/*
 * A session at the boundary: the first key, then the peer's ANS though the
 * second key waits on the busy board; the board read, the second key at
 * the next boundary. with holds the log and, for the run, the peer.
 */
static void
held_key_session(lm_cadr_t *m, const lm_cadr_run_t *with)
{
	iob.state.csr = LM_CADR_IOB_CSR_KEYBOARD_ENABLE;
	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	m->counts.icount = 1;
	LM_CHECK(run_with(m, with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 2 && iob.state.keyboard_word == 0101);

	iob.state.csr &= ~LM_CADR_IOB_CSR_KEYBOARD_READY;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, with, 1) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 3 && iob.state.keyboard_word == 0102);
}

LM_TEST(cadr_boundary_reports_a_held_key_at_its_own_boundary_after_the_peers_packet)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {{.count = 0, .word = 0101}, {.count = 0, .word = 0102}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .log = log, .log_count = 2,
	                      .peer = peer_with_answer(), .delivered = record_delivery};

	held_key_session(m, &with);
	LM_CHECK(m->log_position == 2 && reported.count == 3);
	LM_CHECK(reported.events[0].word == 0101 && reported.events[0].count == 1);
	LM_CHECK(reported.events[1].kind == LM_CADR_EVENT_CHAOS && reported.events[1].count == 1);
	/* The second key is reported at the boundary that takes it, as a replay delivers it. */
	LM_CHECK(reported.events[2].word == 0102 && reported.events[2].count == 2);
}

/*
 * The record of the session replays without the peer to the same state
 * (docs/chaosnet-peer.md 3.1): the counts, events_delivered included, and
 * the devices' registers the inputs reached. Only the log's position,
 * which is not machine state, differs: the replay's log holds the packet.
 */
LM_TEST(cadr_boundary_replays_the_record_of_a_held_key_and_the_peers_packet_to_the_same_state)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {{.count = 0, .word = 0101}, {.count = 0, .word = 0102}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .log = log, .log_count = 2,
	                      .peer = peer_with_answer(), .delivered = record_delivery};
	lm_cadr_counts_t counts;
	uint32_t keyboard_word, receive_size, receive_buffer[LM_PEER_PACKET_WORDS];
	lm_cadr_event_t record[4];

	held_key_session(m, &with);
	LM_CHECK(reported.count == 3 && chaos.state.receive_size <= LM_PEER_PACKET_WORDS);
	if (reported.count != 3 || chaos.state.receive_size > LM_PEER_PACKET_WORDS)
		return;
	counts = m->counts;
	keyboard_word = iob.state.keyboard_word;
	receive_size = chaos.state.receive_size;
	memcpy(receive_buffer, chaos.state.receive_buffer, receive_size * sizeof receive_buffer[0]);
	memcpy(record, reported.events, sizeof record);

	m = at_boundary(true, NULL, 0);
	held_key_session(m, &(lm_cadr_run_t){.iob = &iob, .tv = &tv, .chaos = &chaos, .log = record, .log_count = 3});
	LM_CHECK(memcmp(&m->counts, &counts, sizeof counts) == 0 && m->log_position == 3);
	LM_CHECK(iob.state.keyboard_word == keyboard_word && chaos.state.receive_size == receive_size);
	LM_CHECK(memcmp(chaos.state.receive_buffer, receive_buffer, receive_size * sizeof receive_buffer[0]) == 0);
}

/* A checkpoint resumed with a fresh peer and no log: the peer's packets count on from the image's. */
LM_TEST(cadr_boundary_counts_a_fresh_peers_packet_on_from_a_loaded_count)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .peer = peer_with_answer()};

	/* As a load leaves it: the position at the image's count. */
	m->counts.events_delivered = 5;
	m->log_position = 5;
	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	m->counts.icount = 9;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 6 && m->log_position == 5);
}

LM_TEST(cadr_boundary_holds_the_peers_packet_while_a_packet_is_unread)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .peer = peer_with_answer(),
	                      .delivered = record_delivery};

	chaos.state.flags = 0;
	chaos.state.receive_size = 1;
	m->counts.icount = 3;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(reported.count == 0 && chaos.state.receive_size == 1);

	/* Read: the ANS at the next boundary, reported at its icount. */
	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	place(m, BOUNDARY_UPC, 0, false);
	LM_CHECK(run_with(m, &with, 1) == LM_CADR_BUDGET);
	LM_CHECK(reported.count == 1 && reported.events[0].count == 4 && received(&reported.events[0]));
}

LM_TEST(cadr_boundary_serves_the_peer_in_interactive_time)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .chaos = &chaos, .peer = peer_with_answer(),
	                      .delivered = record_delivery};

	chaos.state.flags = LM_CADR_CHAOS_RECEIVE_EMPTY;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK((chaos.state.receive_buffer[0] >> 8) == 05 && reported.count == 1);
	LM_CHECK(received(&reported.events[0]));
}

LM_TEST(cadr_boundary_without_the_interface_leaves_the_peer_alone)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	lm_peer_t *peer = peer_with_answer();
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .peer = peer, .delivered = record_delivery};
	uint32_t count;

	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(reported.count == 0 && peer->inbound_count == 1);
	lm_peer_step(peer);
	LM_CHECK(lm_peer_next(peer, &count) != NULL);
}

/* --- The record digest (docs/reference.md, State and digest) ------------- */

/* FNV-1a 64 over `n` bytes, the textbook loop. */
static uint64_t
fnv_bytes(uint64_t h, const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		h = (h ^ p[i]) * UINT64_C(0x100000001b3);
	return h;
}

static void
le32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8u * i));
}

static const lm_cadr_record_t digest_records[3] = {
	{.count = 1, .upc = 7, .pc = 01234567, .inst = 0177777, .sp = 0634215, .tos = 030600000005u,
	    .fp = 0634205},
	{.count = 2, .pc = 01234571, .sp = 0634216, .tos = 0xdeadbeefu, .fp = 0634205},
	{.count = 3, .pc = 01234573, .sp = 0634215, .tos = 0, .fp = 0634177},
};

static uint64_t
digest_of(const lm_cadr_record_t *r, size_t n)
{
	uint64_t h = LM_CADR_RECORD_DIGEST_BASIS;

	for (size_t i = 0; i < n; i++)
		h = lm_cadr_record_digest_fold(h, &r[i]);
	return h;
}

LM_TEST(cadr_record_digest_is_fnv1a_over_pc_sp_tos_fp_little_endian)
{
	uint8_t bytes[48];

	for (unsigned i = 0; i < 3; i++) {
		le32(bytes + 16 * i + 0, digest_records[i].pc);
		le32(bytes + 16 * i + 4, digest_records[i].sp);
		le32(bytes + 16 * i + 8, digest_records[i].tos);
		le32(bytes + 16 * i + 12, digest_records[i].fp);
	}
	LM_CHECK(LM_CADR_RECORD_DIGEST_BASIS == UINT64_C(0xcbf29ce484222325));
	LM_CHECK(digest_of(digest_records, 3) == fnv_bytes(UINT64_C(0xcbf29ce484222325), bytes, sizeof bytes));
}

LM_TEST(cadr_record_digest_changes_with_one_field_of_one_record)
{
	uint64_t h = digest_of(digest_records, 3);

	/* One bit of each digested field of the middle record, in turn. */
	for (unsigned field = 0; field < 4; field++) {
		lm_cadr_record_t r[3] = {digest_records[0], digest_records[1], digest_records[2]};
		uint32_t *f[4] = {&r[1].pc, &r[1].sp, &r[1].tos, &r[1].fp};

		*f[field] ^= UINT32_C(1) << (5u + field);
		LM_CHECK(digest_of(r, 3) != h);
	}
	/* The order of the records counts too. */
	lm_cadr_record_t swapped[3] = {digest_records[1], digest_records[0], digest_records[2]};

	LM_CHECK(digest_of(swapped, 3) != h);
}

static lm_cadr_status_t
run_to(lm_cadr_t *m, uint64_t boundary, uint64_t *left, lm_cadr_record_digest_t *d)
{
	return lm_cadr_run_to(m, &measure, &bus, &(lm_cadr_run_t){.iob = &iob, .tv = &tv}, boundary, left, d,
	                      &stop);
}

LM_TEST(cadr_run_to_folds_the_record_of_each_boundary_it_stops_at)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	lm_cadr_record_digest_t d = LM_CADR_RECORD_DIGEST_INIT;
	lm_cadr_record_t r;
	uint64_t left = 100;

	/* An inhibited step at 166 that comes back to 166: boundary 1 is the second step. */
	place(m, BOUNDARY_UPC, 0, true);
	LM_CHECK(run_to(m, 1, &left, &d) == LM_CADR_BOUNDARY && left == 99);
	LM_CHECK(lm_cadr_take_record(m, &r) == LM_CADR_TAKE_RECORD && r.count == 1);
	LM_CHECK(d.records == 1 && d.value == lm_cadr_record_digest_fold(LM_CADR_RECORD_DIGEST_BASIS, &r));

	/* Standing there, a run of one step executes the boundary and folds nothing more. */
	left = 1;
	LM_CHECK(run_to(m, 0, &left, &d) == LM_CADR_BUDGET && left == 0 && m->counts.icount == 1);
	LM_CHECK(d.records == 1);
}

LM_TEST(cadr_run_to_folds_no_boundary_of_another_shape)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	lm_cadr_record_digest_t d = LM_CADR_RECORD_DIGEST_INIT;
	uint64_t left = 100;

	place(m, BOUNDARY_UPC, 0, true);
	m->interrupt_control = UINT32_C(1) << 29;
	LM_CHECK(run_to(m, 1, &left, &d) == LM_CADR_BOUNDARY);
	LM_CHECK(d.records == 0 && d.value == LM_CADR_RECORD_DIGEST_BASIS);
}

LM_TEST(cadr_run_to_folds_a_boundary_below_its_target_and_runs_on)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	lm_cadr_record_digest_t d = LM_CADR_RECORD_DIGEST_INIT;
	uint64_t left = 2;

	/* Boundary 5 (icount 4) after the inhibited step, below target 6: folded, then executed. */
	place(m, BOUNDARY_UPC, 0, true);
	m->counts.icount = 4;
	LM_CHECK(run_to(m, 6, &left, &d) == LM_CADR_BUDGET && left == 0);
	LM_CHECK(d.records == 1 && m->counts.steps == 2 && m->counts.icount == 5);
}

LM_TEST(cadr_run_to_folds_the_boundary_its_steps_end_at)
{
	lm_cadr_t *m = at_boundary(false, NULL, 0);
	lm_cadr_record_digest_t d = LM_CADR_RECORD_DIGEST_INIT;
	lm_cadr_record_t r;
	uint64_t left = 1;

	/* The one step ends at boundary 1, which is tested before the budget and folded. */
	place(m, BOUNDARY_UPC, 0, true);
	LM_CHECK(run_to(m, 0, &left, &d) == LM_CADR_BUDGET && left == 0 && stop.status == LM_CADR_BUDGET);
	LM_CHECK(lm_cadr_take_record(m, &r) == LM_CADR_TAKE_RECORD);
	LM_CHECK(d.records == 1 && d.value == lm_cadr_record_digest_fold(LM_CADR_RECORD_DIGEST_BASIS, &r));
	LM_CHECK(m->counts.steps == 1 && m->counts.icount == 0);
}

/* --- The log's position (docs/chaosnet-peer.md 3.1) ------------------------- */

LM_TEST(cadr_power_on_sets_the_log_position_to_0)
{
	lm_cadr_t *m = &machine;

	m->log_position = 7;
	m = at_boundary(true, NULL, 0);
	LM_CHECK(m->log_position == 0);
}

/* A position past the log, which lm_cadr_log_fits() refuses, delivers nothing and reads nothing past it. */
LM_TEST(cadr_boundary_delivers_nothing_from_a_position_past_the_log)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {{.count = 0, .word = 0101}};
	lm_cadr_run_t with = {.iob = &iob, .tv = &tv, .log = log, .log_count = 1};

	m->log_position = 2;
	LM_CHECK(run_with(m, &with, 1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->counts.events_delivered == 0 && m->log_position == 2 && iob.state.keyboard_word == 0);
}

LM_TEST(cadr_log_fits_a_position_within_the_log_whose_event_before_is_due)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t log[] = {{.count = 3, .word = 0101}, {.count = 10, .word = 0102}};
	static const struct {
		uint64_t position, icount;
		bool fits;
	} cases[] = {
	    {0, 0, true},   /* power-on */
	    {0, 50, true},  /* a position of 0 needs nothing before it */
	    {1, 3, true},   /* the event before is due at icount */
	    {1, 2, false},  /* the event before is not due yet: another run's log */
	    {2, 10, true},  /* the whole log delivered */
	    {3, 50, false}, /* past the log: a longer run's log */
	};

	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		m->log_position = cases[i].position;
		m->counts.icount = cases[i].icount;
		LM_CHECK(lm_cadr_log_fits(m, log, 2) == cases[i].fits);
		LM_CHECK(m->log_position == cases[i].position);
	}
	m->log_position = 1;
	LM_CHECK(!lm_cadr_log_fits(m, NULL, 0));
}

LM_TEST(cadr_log_continue_reads_a_script_from_its_start)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t script[] = {{.count = 20, .word = 0101}, {.count = 30, .word = 0102}};

	m->counts.events_delivered = 12;
	m->log_position = 12;
	m->counts.icount = 20;
	LM_CHECK(lm_cadr_log_continue(m, script, 2) == 2);
	LM_CHECK(m->log_position == 0 && m->counts.events_delivered == 12);

	/* Delivered at the next boundary, counting on from the image's count. */
	LM_CHECK(run_with(m, &(lm_cadr_run_t){.iob = &iob, .tv = &tv, .log = script, .log_count = 2},
	                  1 + LM_CADR_DIGEST_UNITS) == LM_CADR_BUDGET);
	LM_CHECK(m->log_position == 1 && m->counts.events_delivered == 13 && iob.state.keyboard_word == 0101);
}

LM_TEST(cadr_log_continue_refuses_a_script_with_an_event_due_before_icount)
{
	lm_cadr_t *m = at_boundary(true, NULL, 0);
	static const lm_cadr_event_t script[] = {
	    {.count = 25, .word = 0101}, {.count = 19, .word = 0102}, {.count = 30, .word = 0103}};

	m->log_position = 12;
	m->counts.icount = 20;
	LM_CHECK(lm_cadr_log_continue(m, script, 3) == 1);
	LM_CHECK(m->log_position == 12);
	LM_CHECK(lm_cadr_log_continue(m, NULL, 0) == 0 && m->log_position == 0);
}

