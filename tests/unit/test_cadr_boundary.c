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

#include "lm/cadr.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_memory.h"
#include "lm/cadr_tv.h"
#include "lm_test.h"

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
