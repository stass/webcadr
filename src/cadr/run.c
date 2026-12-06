/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * T0 between steps: power-on (docs/machine-contract.md 12.5), reset and
 * the boot signal (12.2, 12.3), and the run loop with its boundaries and
 * stop record (2.3, 12.4; docs/microcode-engine.md 7.1, 9, 10).
 *
 * The stop record is the one place a terminal stop (UNIMPLEMENTED, FAULT)
 * is kept: the run loop consults it before any step, and power-on, the
 * boot signal and the load of an image clear it. A halt needs no record:
 * the halt flag and OPC slot 0 are machine state. The report types have
 * no padding, so a plain copy copies every byte.
 *
 * A boundary is decided from the next step's word and the microload
 * record alone, before the step, so the BOUNDARY stop needs no state: a
 * call that starts on a boundary does its work and executes it.
 */

#include "lm/cadr.h"
#include "lm/cadr_chaos.h"
#include "lm/cadr_iob.h"
#include "lm/cadr_tv.h"
#include "lm/peer.h"
#include "step.h"

/* A peer packet always fits the receive buffer, so the interface never refuses one (serve_peer). */
_Static_assert(LM_PEER_PACKET_WORDS <= LM_CADR_CHAOS_BUFFER_WORDS, "a peer packet fits the receive buffer");

#define UPC_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)
#define PDL_MASK LM_CADR_INDEX_MASK(LM_CADR_PDL_BUFFER_INDEX_BITS)
#define POINTER_MASK UINT32_C(077777777) /* a 24-bit pointer field */
#define HALFWORD_MASK UINT32_C(0xffff)
#define LINE_CLOCK_PERIOD UINT64_C(65536) /* line_clock counts modulo this */

/* The adapter's DISPATCH shape (engine 7.1): besides the M address. */
#define SHAPE_M_FROM_FUNCTIONAL (UINT64_C(1) << 31) /* 0: M memory */
#define SHAPE_MISC 3u
#define SHAPE_BIT_4 (UINT64_C(1) << 4)
#define SHAPE_IC_BIT_29 (UINT32_C(1) << LM_CADR_IC_BYTE_MODE_POS)

/*
 * Reset (12.2): the halt flag 0, the page-fault flag 1, no stream
 * advance due, and the fetch source's PROM-disable rule 2 (11.3).
 * Nothing else changes.
 */
static void
reset(lm_cadr_t *m)
{
	m->halted = false;
	m->page_fault = true;
	m->pending.advance_due = false;
	lm_cadr_fetch_reset(m->fetch);
}

/* The processor's part of the boot signal (12.3), in its order. */
static void
raise_boot_signal(lm_cadr_t *m)
{
	reset(m);
	m->pending.unpc = 0;
	m->pending.inhibit = true;
	m->pending.oa = 0;
	m->stopped = (lm_cadr_stop_t){.status = LM_CADR_OK};
}

bool
lm_cadr_power_on(lm_cadr_t *m, lm_cadr_fetch_t *fetch, lm_cadr_measure_t *measure,
                 const uint64_t *prom, size_t count)
{
	if (count > LM_CADR_PROM_WORDS || (count > 0 && prom == NULL))
		return false;

	/* 1. Every element 0 but next_tick; the generation only grows. */
	lm_cadr_init(m, fetch);
	lm_cadr_fetch_power_on(fetch);
	m->counts.next_tick = LM_CADR_TICK_US;
	*measure = (lm_cadr_measure_t){.h18 = 0};

	/* 3. The PROM image; the size was checked above, so this succeeds. */
	(void)lm_cadr_fetch_load_prom(fetch, prom, count);

	/* 4. The boot signal, with no keyboard word. */
	raise_boot_signal(m);
	return true;
}

bool
lm_cadr_boot_signal(lm_cadr_t *m, lm_cadr_boot_t kind, uint32_t *keyboard_word)
{
	if ((kind != LM_CADR_BOOT_COLD && kind != LM_CADR_BOOT_WARM) ||
	    m->stopped.status == LM_CADR_FAULT)
		return false;
	raise_boot_signal(m);
	*keyboard_word = kind == LM_CADR_BOOT_COLD ? LM_CADR_BOOT_WORD_COLD : LM_CADR_BOOT_WORD_WARM;
	return true;
}

/* --- Boundaries (engine 7.1) ---------------------------------------------- */

/* The next step's word as it will execute: fetched, then OA-modified (3.2). */
static uint64_t
next_word(const lm_cadr_t *m)
{
	return lm_cadr_fetch_word(m->fetch, m->upc & UPC_MASK) | (m->pending.oa & LM_CADR_WORD48_MASK);
}

/*
 * The first four conditions of a boundary: the next step, whose word is
 * `word`, is uninhibited, fetched from the control store, and a DISPATCH
 * that does not write dispatch memory; *address is then its dispatch
 * address, which the fifth compares with the record's.
 */
static bool
boundary_shape(const lm_cadr_t *m, uint64_t word, uint32_t *address)
{
	if (m->pending.inhibit || lm_cadr_fetch_from_prom(m->fetch))
		return false;

	lm_cadr_fields_t f = lm_cadr_decode(word);

	if (f.opcode != LM_CADR_CLASS_DISPATCH || f.misc == LM_CADR_MISC_WRITE_DISPATCH_RAM)
		return false;
	*address = f.dispatch_address;
	return true;
}

/*
 * The record when the next step, whose word is `word`, is a boundary;
 * else NULL. The five conditions in their order: the lookup is made only
 * when the first four hold, and *computed says whether it computed the
 * digest.
 */
static const lm_cadr_microload_t *
boundary_of(lm_cadr_t *m, uint64_t word, bool *computed)
{
	uint32_t address;

	*computed = false;
	if (!boundary_shape(m, word, &address))
		return NULL;

	const lm_cadr_microload_t *record = lm_cadr_fetch_lookup(m->fetch, computed);

	return record != NULL && address == record->boundary ? record : NULL;
}

const lm_cadr_microload_t *
lm_cadr_boundary_held(const lm_cadr_t *m)
{
	uint32_t address;

	if (!boundary_shape(m, next_word(m), &address))
		return NULL;

	const lm_cadr_microload_t *record = lm_cadr_fetch_held(m->fetch);

	return record != NULL && address == record->boundary ? record : NULL;
}

/* A PDL buffer index as a virtual address, converted as the adapter does. */
static uint32_t
pdl_virtual(lm_cadr_t *m, const lm_cadr_microload_t *record, uint32_t index)
{
	uint32_t base = *lm_cadr_a(m, record->a_pdl_virtual_address);
	uint32_t head = *lm_cadr_a(m, record->a_pdl_head);

	return (base + ((index - head) & PDL_MASK)) & POINTER_MASK;
}

lm_cadr_take_t
lm_cadr_take_record(lm_cadr_t *m, lm_cadr_record_t *r)
{
	uint64_t word = next_word(m);
	bool computed;
	const lm_cadr_microload_t *record = boundary_of(m, word, &computed);

	if (record == NULL)
		return LM_CADR_TAKE_NOT_BOUNDARY;

	lm_cadr_fields_t f = lm_cadr_decode(word);

	if ((word & SHAPE_M_FROM_FUNCTIONAL) != 0 || f.m_address != record->m_inst_buffer ||
	    f.misc != SHAPE_MISC || (word & SHAPE_BIT_4) == 0 ||
	    (m->interrupt_control & SHAPE_IC_BIT_29) != 0)
		return LM_CADR_TAKE_SHAPE;

	uint32_t pc = (m->lc - 2u) & LM_CADR_LC_MASK;
	uint32_t buffer = *lm_cadr_m(m, record->m_inst_buffer);

	*r = (lm_cadr_record_t){
	    .count = m->counts.icount + 1u,
	    .upc = m->upc & UPC_MASK,
	    .pc = pc,
	    .inst = (pc & 2u) != 0 ? buffer >> 16 : buffer & HALFWORD_MASK,
	    .sp = pdl_virtual(m, record, m->pdl_pointer),
	    .tos = *lm_cadr_pdl(m, m->pdl_pointer),
	    .fp = pdl_virtual(m, record, *lm_cadr_m(m, record->m_ap)),
	};
	return LM_CADR_TAKE_RECORD;
}

/* --- The boundary's work (engine 7.1, 9.1) -------------------------------- */

/*
 * Offers one logged event to its device: false when the device cannot
 * take it now, so the event stays at the log's head: the device is not
 * attached, the board is busy with a keyboard word, or the Chaosnet
 * interface's receive_empty is clear. The counters take every mouse event;
 * an event its device refuses, or of no known kind, is skipped and counted
 * delivered (lm_cadr_run_t).
 */
static bool
offer_event(const lm_cadr_run_t *run, const lm_cadr_event_t *e)
{
	switch (e->kind) {
	case LM_CADR_EVENT_KEY:
		return run->iob != NULL && lm_cadr_iob_offer_key(run->iob, e->word) != LM_CADR_IOB_KEY_BUSY;
	case LM_CADR_EVENT_MOUSE:
		if (run->iob == NULL)
			return false;
		(void)lm_cadr_iob_take_mouse(run->iob, e->dx, e->dy, e->switches);
		return true;
	case LM_CADR_EVENT_CHAOS:
		return run->chaos != NULL &&
		       lm_cadr_chaos_offer(run->chaos, e->words, e->nwords) != LM_CADR_CHAOS_BUSY;
	}
	return true;
}

/* Reports an input the boundary delivered, at the boundary's icount (lm_cadr_run_t). */
static void
report_delivery(const lm_cadr_t *m, const lm_cadr_run_t *run, lm_cadr_event_t e)
{
	if (run->delivered != NULL) {
		e.count = m->counts.icount;
		run->delivered(run->delivered_context, &e);
	}
}

/*
 * The logged events that are due, in order from the log's position, until
 * one's device cannot take it, which holds back every later event (device
 * contract 7.2). Each moves the position and counts in events_delivered.
 */
static void
deliver_input(lm_cadr_t *m, const lm_cadr_run_t *run)
{
	while (m->log_position < run->log_count && run->log[m->log_position].count <= m->counts.icount) {
		const lm_cadr_event_t *e = &run->log[m->log_position];

		if (!offer_event(run, e))
			return;
		report_delivery(m, run, *e);
		m->log_position++;
		m->counts.events_delivered++;
	}
}

/*
 * The peer's turn, after the logged input (docs/chaosnet-peer.md 3.1): it
 * consumes the packets the guest sent, then offers its oldest packet if
 * the interface can take one. Only a packet the interface took leaves the
 * peer's queue and counts in events_delivered, as its replay counts it;
 * the peer composes packets of 16-bit words that fit the receive buffer
 * (the assertion above), so the interface never refuses one.
 */
static void
serve_peer(lm_cadr_t *m, const lm_cadr_run_t *run)
{
	const uint32_t *words;
	uint32_t count;

	lm_peer_step(run->peer);
	if ((run->chaos->state.flags & LM_CADR_CHAOS_RECEIVE_EMPTY) == 0)
		return;
	words = lm_peer_next(run->peer, &count);
	if (words == NULL || lm_cadr_chaos_offer(run->chaos, words, count) != LM_CADR_CHAOS_TAKEN)
		return;
	report_delivery(m, run,
	                (lm_cadr_event_t){.kind = LM_CADR_EVENT_CHAOS, .words = words, .nwords = (uint16_t)count});
	(void)lm_peer_taken(run->peer);
	m->counts.events_delivered++;
}

/* The deterministic deliveries in their order, the peer's turn (lm_cadr_run), then icount. */
static void
boundary_work(lm_cadr_t *m, const lm_cadr_run_t *run)
{
	lm_cadr_counts_t *c = &m->counts;

	if (m->deterministic) {
		/*
		 * The reference counts a microsecond per macroinstruction
		 * completed: at a boundary, for the one the previous boundary
		 * dispatched, so the first boundary of a run from power-on
		 * advances nothing. After this, vtime is icount - 1 plus the
		 * clock reads (docs/reference.md, State image export).
		 */
		if (c->icount > 0)
			c->vtime++;

		/*
		 * Every period vtime has passed is one count of the line
		 * clock, but the TV ticks once (docs/reference.md,
		 * Deterministic mode). line_clock counts modulo 65536, so the
		 * periods past that need no call.
		 */
		if (c->vtime >= c->next_tick) {
			uint64_t periods = (c->vtime - c->next_tick) / LM_CADR_TICK_US + 1u;

			for (uint64_t i = 0; run->iob != NULL && i < periods % LINE_CLOCK_PERIOD; i++)
				lm_cadr_iob_tick(run->iob);
			if (run->tv != NULL)
				lm_cadr_tv_tick(run->tv);
			c->next_tick = (c->vtime / LM_CADR_TICK_US + 1u) * LM_CADR_TICK_US;
		}
		if (run->iob != NULL)
			lm_cadr_iob_timer(run->iob);
		deliver_input(m, run);
	}
	if (run->peer != NULL && run->chaos != NULL)
		serve_peer(m, run);
	c->icount++;
}

bool
lm_cadr_advance_time(lm_cadr_t *m, const lm_cadr_run_t *run, uint64_t vtime)
{
	lm_cadr_counts_t *c = &m->counts;

	if (m->deterministic)
		return false;
	if (vtime > c->vtime)
		c->vtime = vtime;
	if (c->vtime >= c->next_tick) {
		if (run->iob != NULL)
			lm_cadr_iob_tick(run->iob);
		if (run->tv != NULL)
			lm_cadr_tv_tick(run->tv);
		c->next_tick = (c->vtime / LM_CADR_TICK_US + 1u) * LM_CADR_TICK_US;
	}
	if (run->iob != NULL)
		lm_cadr_iob_timer(run->iob);
	return true;
}

/* --- The log's position (docs/chaosnet-peer.md 3.1) ----------------------- */

bool
lm_cadr_log_fits(const lm_cadr_t *m, const lm_cadr_event_t *log, size_t count)
{
	if (m->log_position > count)
		return false;
	return m->log_position == 0 || log[m->log_position - 1u].count <= m->counts.icount;
}

size_t
lm_cadr_log_continue(lm_cadr_t *m, const lm_cadr_event_t *log, size_t count)
{
	for (size_t i = 0; i < count; i++)
		if (log[i].count < m->counts.icount)
			return i;
	m->log_position = 0;
	return count;
}

/* --- The run loop (engine 9.3, 10) ---------------------------------------- */

/*
 * Deterministic time with the PROM disabled needs a record (9.1). The
 * lookup is one compare while the generation is unchanged; *computed says
 * whether it computed the digest.
 */
static bool
time_rule_holds(lm_cadr_t *m, bool *computed)
{
	*computed = false;
	return !m->deterministic || lm_cadr_fetch_from_prom(m->fetch) ||
	       lm_cadr_fetch_lookup(m->fetch, computed) != NULL;
}

lm_cadr_status_t
lm_cadr_run(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus,
            const lm_cadr_run_t *run, uint64_t budget, lm_cadr_stop_t *stop)
{
	*stop = (lm_cadr_stop_t){.status = LM_CADR_OK};

	if (m->stopped.status != LM_CADR_OK) {
		*stop = m->stopped;
		return stop->status;
	}
	if (m->halted) {
		/* From machine state alone: OPC slot 0 holds the halting word's address. */
		*stop = (lm_cadr_stop_t){
		    .status = LM_CADR_HALT, .cause = LM_CADR_CAUSE_HALT, .upc = m->opc[0]};
		return LM_CADR_HALT;
	}

	for (uint64_t spent = 0, steps = 0;; steps++) {
		uint64_t word = next_word(m);
		bool computed, rule_computed;
		const lm_cadr_microload_t *boundary = boundary_of(m, word, &computed);
		bool rule = time_rule_holds(m, &rule_computed);

		/* At most one of the two lookups computed the digest. */
		if (computed || rule_computed)
			spent += LM_CADR_DIGEST_UNITS;
		if (!rule) {
			m->stopped = (lm_cadr_stop_t){.status = LM_CADR_UNIMPLEMENTED,
			                              .cause = LM_CADR_CAUSE_NO_MICROLOAD,
			                              .upc = m->upc & UPC_MASK,
			                              .word = word};
			*stop = m->stopped;
			return stop->status;
		}

		/* The boundary before the budget, never at a call's first step (7.1). */
		if (boundary != NULL && run->stop_at_boundary && steps > 0) {
			*stop = (lm_cadr_stop_t){
			    .status = LM_CADR_BOUNDARY, .upc = m->upc & UPC_MASK, .word = word};
			return LM_CADR_BOUNDARY;
		}
		if (spent >= budget)
			break;
		if (boundary != NULL)
			boundary_work(m, run);

		/*
		 * A step costs one unit and each unit of device work it did (9.3);
		 * a T1 block, one unit for each step it retired and its device work.
		 */
		uint64_t work = lm_cadr_bus_work(bus);
		uint64_t before = m->counts.steps;
		lm_cadr_status_t status = lm_cadr_retire(m, measure, bus, budget - spent, stop);

		spent += (m->counts.steps - before) + (lm_cadr_bus_work(bus) - work);
		if (status != LM_CADR_OK)
			return status;
		if (run->one)
			break;
	}
	*stop = (lm_cadr_stop_t){.status = LM_CADR_BUDGET};
	return LM_CADR_BUDGET;
}

/* --- The record digest and the run to a boundary --------------------------- */

#define RECORD_DIGEST_PRIME UINT64_C(0x100000001b3)

static uint64_t
fold32(uint64_t h, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++) {
		h ^= (v >> (8u * i)) & 0xffu;
		h *= RECORD_DIGEST_PRIME;
	}
	return h;
}

uint64_t
lm_cadr_record_digest_fold(uint64_t digest, const lm_cadr_record_t *r)
{
	digest = fold32(digest, r->pc);
	digest = fold32(digest, r->sp);
	digest = fold32(digest, r->tos);
	return fold32(digest, r->fp);
}

lm_cadr_status_t
lm_cadr_run_to(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus,
               const lm_cadr_run_t *run, uint64_t boundary, uint64_t *left,
               lm_cadr_record_digest_t *digest, lm_cadr_stop_t *stop)
{
	lm_cadr_run_t each = *run;

	each.stop_at_boundary = true;
	for (;;) {
		uint64_t before = m->counts.steps;
		lm_cadr_status_t status = lm_cadr_run(m, measure, bus, &each, *left, stop);
		lm_cadr_record_t r;

		*left -= m->counts.steps - before;
		if (status == LM_CADR_BOUNDARY) {
			if (lm_cadr_take_record(m, &r) == LM_CADR_TAKE_RECORD) {
				digest->value = lm_cadr_record_digest_fold(digest->value, &r);
				digest->records++;
			}
			if (boundary != 0 && m->counts.icount + 1u >= boundary)
				return status;
		} else if (status != LM_CADR_BUDGET) {
			return status;
		}
		if (*left == 0) {
			*stop = (lm_cadr_stop_t){.status = LM_CADR_BUDGET};
			return LM_CADR_BUDGET;
		}
	}
}
