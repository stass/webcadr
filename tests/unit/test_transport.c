/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The funnel's typed read and write over the transport table
 * (include/lm/mem.h, "Typed accesses"). The first test runs every entry
 * of the generated arrays, so it checks the funnel runs the table, not
 * what the table says; the hand-written expectations after it come from
 * profiles/100/transport.json's handler rules and I-ARG bits.
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/mem.h"
#include "lm_test.h"
#include "test_pht.h"

#define FRAMES 8u

/* Pages of the test store, each mapped to the frame of its number. */
#define PLAIN 1u     /* read-write */
#define TARGET 2u    /* read-write: where words point to */
#define OLD 4u       /* old space */
#define PDL 5u       /* extra-PDL area */
#define RO 6u        /* read-only */
#define DEVICE 7u    /* a device page, slot 0, with no handler */
#define MISS 8u      /* a miss */

static lm_vaddr_t
at(uint32_t page, uint32_t offset)
{
	return (page << LM_PAGE_BITS) | offset;
}

static lm_q_t
word(uint32_t type, lm_vaddr_t to)
{
	return lm_q_make(LM_CDR_NORMAL, type, to);
}

#define FIX(n) word(LM_DTP_FIX, (n))

static void
map(uint32_t page, lm_xlate_access_t access, uint32_t flags)
{
	uint32_t frame = (flags & LM_XLATE_DEVICE) ? 0 : page;

	if (flags & LM_XLATE_DEVICE)
		LM_CHECK(lm_xlate_set(page, lm_xlate_entry(frame, access, flags),
		    LM_XLATE_UNHASHED) == LM_MEM_OK);
	else
		LM_CHECK(test_pht_map(page, frame, access, flags));
}

static void
setup(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	map(PLAIN, LM_XLATE_READ_WRITE, 0);
	map(TARGET, LM_XLATE_READ_WRITE, 0);
	map(3, LM_XLATE_READ_WRITE, 0);
	map(OLD, LM_XLATE_READ_WRITE, LM_XLATE_OLDSPACE);
	map(PDL, LM_XLATE_READ_WRITE, LM_XLATE_EXTRA_PDL);
	map(RO, LM_XLATE_READ_ONLY, 0);
	map(DEVICE, LM_XLATE_READ_WRITE, LM_XLATE_DEVICE);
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

static bool
same(const char *a, const char *b)
{
	if (a == NULL || b == NULL)
		return a == b;
	while (*a != '\0' && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/* Whether the report is a stop on typed word q at va. */
static bool
stopped_on(lm_mem_status_t status, lm_mem_access_t access, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t q, const char *name, bool unverified)
{
	const lm_mem_report_t *r = lm_mem_report();

	return r->status == status && r->access == access && r->address == va &&
	    r->detail == lm_q_data_type(q) && r->word == q && r->kind == kind &&
	    same(r->name, name) && r->unverified == unverified;
}

/* Reads va by kind, expecting status; returns the word read (0 on a stop). */
static lm_q_t
read_by(lm_vaddr_t va, lm_access_kind_t kind, lm_mem_status_t status)
{
	lm_q_t q = 0;

	LM_CHECK(lm_mem_read_typed(va, kind, &q, NULL) == status);
	return q;
}

/* Reads va by kind, which must succeed; returns the location read. */
static lm_vaddr_t
location_of(lm_vaddr_t va, lm_access_kind_t kind)
{
	lm_q_t q = 0;
	lm_vaddr_t where = 0;

	LM_CHECK(lm_mem_read_typed(va, kind, &q, &where) == LM_MEM_OK);
	return where;
}

/*
 * Every read kind, every data type, both map bits: a word at PLAIN points
 * to OLD (map bit 19 clear) or TARGET (set), each holding FIX(99), and the
 * outcome is the generated entry's. A body forward here names a header
 * that is no header-forward, which halts on the header (the body tests
 * build real ones).
 */
LM_TEST(transport_read_runs_each_kinds_entry_for_each_type_and_map_bit)
{
	for (uint32_t k = 0; k < LM_ACCESS_KIND_COUNT; k++) {
		lm_access_kind_t kind = (lm_access_kind_t)k;

		if (lm_access_kinds[k].written)
			continue;
		for (uint32_t index = 0; index < LM_TRANSPORT_ENTRIES; index++) {
			const lm_transport_entry_t *e =
			    &lm_transport_actions[k][index];
			uint32_t type = index / 2;
			lm_vaddr_t to = at(index % 2 ? TARGET : OLD, 0);
			lm_q_t q = word(type, to);
			lm_vaddr_t va = at(PLAIN, 8);
			lm_vaddr_t stop_va = va;
			lm_q_t stop_q = q;
			lm_mem_status_t want = LM_MEM_OK;
			const char *name = e->handler;
			lm_q_t got;

			setup();
			poke(to, FIX(99));
			poke(va, q);
			switch ((lm_transport_action_t)e->action) {
			case LM_ACTION_RETURN:
			case LM_ACTION_FORWARD_EXTERNAL_VALUE_CELL:
			case LM_ACTION_FORWARD_ONE_Q:
			case LM_ACTION_FORWARD_HEADER:
				break;
			case LM_ACTION_FORWARD_BODY:
				want = LM_MEM_HALT;
				stop_va = to;
				stop_q = FIX(99);
				break;
			case LM_ACTION_TRANSPORT:
				want = LM_MEM_NEEDS_TRANSPORT;
				break;
			case LM_ACTION_TRAP:
				want = LM_MEM_TRAP;
				name = e->error;
				break;
			case LM_ACTION_ILLEGAL:
				want = LM_MEM_HALT;
				break;
			case LM_ACTION_SELF_REFERENCE:
			case LM_ACTION_EXTRA_PDL_CHECK:
			case LM_ACTION_STACK_CLOSURE_CHECK:
				want = LM_MEM_UNIMPLEMENTED;
				break;
			}
			got = read_by(va, kind, want);
			if (want != LM_MEM_OK)
				LM_CHECK(got == 0 && stopped_on(want,
				    LM_MEM_TYPED_READ, stop_va, kind, stop_q, name,
				    e->unverified));
			else if (e->action == LM_ACTION_RETURN)
				LM_CHECK(got == q);
			else
				LM_CHECK(got == FIX(99));
		}
	}
}

LM_TEST(transport_read_traps_on_unbound_unless_the_kind_returns_it)
{
	lm_q_t unbound = word(LM_DTP_NULL, at(TARGET, 0));

	setup();
	poke(at(PLAIN, 0), unbound);
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_TRAP);
	LM_CHECK(stopped_on(LM_MEM_TRAP, LM_MEM_TYPED_READ, at(PLAIN, 0),
	    LM_KIND_TRANSPORT, unbound, "TRANS-TRAP", false));
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_NO_TRAP, LM_MEM_OK) ==
	    unbound);
	/* An unused data-type code traps too, under the same rule. */
	poke(at(PLAIN, 1), word(29, 0));
	read_by(at(PLAIN, 1), LM_KIND_TRANSPORT, LM_MEM_TRAP);
	read_by(at(PLAIN, 1), LM_KIND_TRANSPORT_AC, LM_MEM_OK);
}

LM_TEST(transport_read_stops_on_old_space_pointers_unless_bit_1)
{
	lm_q_t list = word(LM_DTP_LIST, at(OLD, 3));

	setup();
	poke(at(PLAIN, 0), list);
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_NEEDS_TRANSPORT);
	LM_CHECK(stopped_on(LM_MEM_NEEDS_TRANSPORT, LM_MEM_TYPED_READ,
	    at(PLAIN, 0), LM_KIND_TRANSPORT, list, "TRANS-OLD", false));
	/* I-ARG bit 1: the cell is overwritten or only its CDR code wanted. */
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_CDR, LM_MEM_OK) ==
	    list);
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE, LM_MEM_OK) ==
	    list);
	/* The same pointer out of old space is returned. */
	poke(at(PLAIN, 0), word(LM_DTP_LIST, at(TARGET, 3)));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK);
}

LM_TEST(transport_read_reads_the_map_bit_only_when_it_decides)
{
	lm_q_t to_miss = word(LM_DTP_LIST, at(MISS, 0));
	lm_q_t to_window = word(LM_DTP_LIST, LM_WINDOW_BASE);

	setup();
	/* An immediate's pointer field is never looked up. */
	poke(at(PLAIN, 0), word(LM_DTP_FIX, at(MISS, 0)));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK);
	poke(at(PLAIN, 0), word(LM_DTP_FIX, LM_WINDOW_BASE));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK);
	/* Nor a pointer when the kind does the same for both map bits. */
	poke(at(PLAIN, 0), to_miss);
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_CDR, LM_MEM_OK);
	/* Otherwise a miss is the pager's, on the page pointed to. */
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_report()->address == at(PLAIN, 0) &&
	    lm_mem_report()->detail == MISS &&
	    lm_mem_report()->word == to_miss &&
	    lm_mem_report()->kind == LM_KIND_TRANSPORT &&
	    lm_mem_report()->name == NULL);
	/* A read kind reads map bit 19 only: extra-PDL pages are not old. */
	poke(at(PLAIN, 0), word(LM_DTP_LIST, at(PDL, 0)));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK);
	/* A window pointer is not old space (direct_addresses). */
	poke(at(PLAIN, 0), to_window);
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK) ==
	    to_window);
	/* The word just below the lowest direct address is paged: a miss. */
	poke(at(PLAIN, 0), word(LM_DTP_LIST, LM_PAGED_LIMIT - 1u));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_report()->detail == (LM_PAGED_LIMIT - 1u) >> LM_PAGE_BITS);
}

/*
 * Every stop of the lookup that reads a word's map bit names the access
 * kind that dispatched on the word, not only a page fault.
 */
LM_TEST(transport_read_names_the_kind_on_each_map_bit_lookup_stop)
{
	lm_q_t to_halt = word(LM_DTP_LIST, at(MISS, 0));
	lm_q_t to_outside = word(LM_DTP_LIST, at(MISS + 1, 0));

	setup();
	/* A halting map status (LM_PHT_MAP_HALTING bit 7). */
	LM_CHECK(test_pht_insert(MISS, LM_PHT_SWAP_NORMAL, 3, 7, 0) !=
	    UINT32_MAX);
	/* A frame outside the store. */
	LM_CHECK(test_pht_insert(MISS + 1, LM_PHT_SWAP_NORMAL, FRAMES + 1,
	    LM_PHT_MAP_READ_WRITE, 0) != UINT32_MAX);
	poke(at(PLAIN, 0), to_halt);
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_NO_TRAP, LM_MEM_HALT);
	LM_CHECK(lm_mem_report()->word == to_halt &&
	    lm_mem_report()->kind == LM_KIND_TRANSPORT_NO_TRAP &&
	    lm_mem_report()->name == NULL);
	poke(at(PLAIN, 0), to_outside);
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_NO_TRAP, LM_MEM_BAD_PADDR);
	LM_CHECK(lm_mem_report()->word == to_outside &&
	    lm_mem_report()->kind == LM_KIND_TRANSPORT_NO_TRAP &&
	    lm_mem_report()->name == NULL);
}

/* The stop a non-forwarding, non-returning table outcome gives. */
static lm_mem_status_t
stop_status(uint32_t action)
{
	switch ((lm_transport_action_t)action) {
	case LM_ACTION_TRANSPORT:
		return LM_MEM_NEEDS_TRANSPORT;
	case LM_ACTION_TRAP:
		return LM_MEM_TRAP;
	case LM_ACTION_ILLEGAL:
		return LM_MEM_HALT;
	case LM_ACTION_SELF_REFERENCE:
	case LM_ACTION_EXTRA_PDL_CHECK:
	case LM_ACTION_STACK_CLOSURE_CHECK:
		return LM_MEM_UNIMPLEMENTED;
	default:
		return LM_MEM_OK;
	}
}

/*
 * Whether a typed access by kind k to a word of `type` pointing at `to`
 * took the kind's map-bit-set outcome. No device has a handler, so a
 * forward stops where it leads, at `to` itself.
 */
static bool
took_map_bit_set(uint32_t k, uint32_t type, lm_vaddr_t to)
{
	const lm_transport_entry_t *set = &lm_transport_actions[k][type * 2 + 1];
	const lm_mem_report_t *r = lm_mem_report();
	lm_q_t q = word(type, to);
	lm_q_t got = 0;
	lm_mem_status_t status;

	setup();
	if (lm_access_kinds[k].written) {
		/* The write test runs on the word a plain store would store. */
		status = lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
		    q, NULL);
		if (set->action == LM_ACTION_RETURN)
			return status == LM_MEM_OK && peek(at(PLAIN, 0)) == q;
		return status == stop_status(set->action) &&
		    r->address == at(PLAIN, 0) && r->kind == k;
	}
	poke(at(PLAIN, 0), q);
	status = lm_mem_read_typed(at(PLAIN, 0), (lm_access_kind_t)k, &got, NULL);
	switch ((lm_transport_action_t)set->action) {
	case LM_ACTION_RETURN:
		return status == LM_MEM_OK && got == q;
	case LM_ACTION_FORWARD_EXTERNAL_VALUE_CELL:
	case LM_ACTION_FORWARD_ONE_Q:
	case LM_ACTION_FORWARD_HEADER:
	case LM_ACTION_FORWARD_BODY:
		return (status == LM_MEM_NO_DEVICE || status == LM_MEM_GAP) &&
		    r->address == to;
	default:
		return status == stop_status(set->action) &&
		    stopped_on(status, LM_MEM_TYPED_READ, at(PLAIN, 0),
		    (lm_access_kind_t)k, q,
		    set->action == LM_ACTION_TRAP ? set->error : set->handler,
		    set->unverified);
	}
}

/*
 * transport.json direct_addresses: a word pointing at an address whose
 * 24-bit form is at or above the lowest direct address (each window in
 * either form, and the 24-bit A-memory alias) takes its kind's outcome for
 * map bit set, for every kind and data type, the write test included. A
 * gap pointer at or above 2^24, whose map entry on the CADR is its
 * ordinary twin's, stops wherever the map bit would decide.
 */
LM_TEST(transport_window_pointers_take_the_map_bit_set_outcome)
{
	static const lm_vaddr_t direct[] = {
		076776000, 076777777, 077000000, 077377777, 077400000,
		077777777, 0176776000, 0176776037, 0176776040, 0177000000,
		0177400000, 0177777777,
	};
	static const lm_vaddr_t gap[] = { 0100000000, 0176775777 };

	LM_CHECK(LM_PAGED_LIMIT == 076776000 && LM_WINDOW_BASE == 0176776000);
	for (uint32_t k = 0; k < LM_ACCESS_KIND_COUNT; k++) {
		for (uint32_t type = 0; type < LM_TRANSPORT_CODES; type++) {
			const lm_transport_entry_t *clear =
			    &lm_transport_actions[k][type * 2];
			bool decides = clear->action != clear[1].action ||
			    !same(clear->error, clear[1].error);

			for (size_t i = 0; i < sizeof(direct) / sizeof(direct[0]);
			    i++)
				LM_CHECK(took_map_bit_set(k, type, direct[i]));
			if (!decides || lm_access_kinds[k].written)
				continue;
			for (size_t i = 0; i < sizeof(gap) / sizeof(gap[0]); i++) {
				lm_q_t q = word(type, gap[i]);

				setup();
				poke(at(PLAIN, 0), q);
				read_by(at(PLAIN, 0), (lm_access_kind_t)k,
				    LM_MEM_UNSUPPORTED);
				LM_CHECK(stopped_on(LM_MEM_UNSUPPORTED,
				    LM_MEM_TYPED_READ, at(PLAIN, 0),
				    (lm_access_kind_t)k, q,
				    "map bit of a gap address", false));
			}
		}
	}
}

LM_TEST(transport_read_follows_or_returns_forwards_by_i_arg_bits)
{
	lm_q_t oqf = word(LM_DTP_ONE_Q_FORWARD, at(TARGET, 0));
	lm_q_t evcp = word(LM_DTP_EXTERNAL_VALUE_CELL_POINTER, at(TARGET, 0));

	setup();
	poke(at(TARGET, 0), FIX(7));
	poke(at(PLAIN, 0), oqf);
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK) == FIX(7));
	/* Bit 3: only the CDR code is wanted, so the forward is returned. */
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_SCAV, LM_MEM_OK) ==
	    oqf);
	/* Bit 2: a one-Q-forward that would be followed halts. */
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_HEADER, LM_MEM_HALT);
	LM_CHECK(stopped_on(LM_MEM_HALT, LM_MEM_TYPED_READ, at(PLAIN, 0),
	    LM_KIND_TRANSPORT_HEADER, oqf, "TRANS-OQF", false));

	poke(at(PLAIN, 1), evcp);
	/* Bit 0 follows an external-value-cell pointer ... */
	LM_CHECK(read_by(at(PLAIN, 1), LM_KIND_TRANSPORT, LM_MEM_OK) == FIX(7));
	/* ... without it the pointer is returned, or with bit 2 halts. */
	LM_CHECK(read_by(at(PLAIN, 1), LM_KIND_TRANSPORT_AC, LM_MEM_OK) ==
	    evcp);
	read_by(at(PLAIN, 1), LM_KIND_TRANSPORT_HEADER, LM_MEM_HALT);
	/* TRANSPORT-NO-EVCP's dispatch does not follow it. */
	LM_CHECK(read_by(at(PLAIN, 1), LM_KIND_TRANSPORT_NO_EVCP, LM_MEM_OK) ==
	    evcp);

	/* A GC-forward is never read outside the collector: ILLOP. */
	poke(at(PLAIN, 2), word(LM_DTP_GC_FORWARD, at(TARGET, 0)));
	read_by(at(PLAIN, 2), LM_KIND_TRANSPORT_AC, LM_MEM_HALT);
	LM_CHECK(same(lm_mem_report()->name, "ILLOP"));
}

LM_TEST(transport_read_follows_a_chain_to_its_end)
{
	setup();
	poke(at(PLAIN, 0),
	    word(LM_DTP_EXTERNAL_VALUE_CELL_POINTER, at(PLAIN, 1)));
	poke(at(PLAIN, 1), word(LM_DTP_ONE_Q_FORWARD, at(TARGET, 4)));
	poke(at(TARGET, 4), word(LM_DTP_HEADER_FORWARD, at(3, 9)));
	poke(at(3, 9), FIX(5));
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK) == FIX(5));
	/* A forward into old space is transported before it is followed. */
	poke(at(TARGET, 4), word(LM_DTP_HEADER_FORWARD, at(OLD, 9)));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_NEEDS_TRANSPORT);
	LM_CHECK(stopped_on(LM_MEM_NEEDS_TRANSPORT, LM_MEM_TYPED_READ,
	    at(TARGET, 4), LM_KIND_TRANSPORT,
	    word(LM_DTP_HEADER_FORWARD, at(OLD, 9)), "TRANS-OLD0", false));
	/* A step on the way that faults is reported where it faulted. */
	poke(at(TARGET, 4), word(LM_DTP_HEADER_FORWARD, at(MISS, 9)));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_report()->address == at(TARGET, 4));
}

LM_TEST(transport_read_reports_the_location_after_the_last_forward)
{
	lm_q_t q = FIX(1);
	lm_vaddr_t where = 7;

	setup();
	poke(at(PLAIN, 0),
	    word(LM_DTP_EXTERNAL_VALUE_CELL_POINTER, at(PLAIN, 1)));
	poke(at(PLAIN, 1), word(LM_DTP_ONE_Q_FORWARD, at(TARGET, 4)));
	poke(at(TARGET, 4), word(LM_DTP_HEADER_FORWARD, at(3, 9)));
	poke(at(3, 9), FIX(5));
	LM_CHECK(location_of(at(PLAIN, 0), LM_KIND_TRANSPORT) == at(3, 9));
	/* TRANSPORT-CDR returns the value-cell pointer as it is. */
	LM_CHECK(location_of(at(PLAIN, 0), LM_KIND_TRANSPORT_CDR) ==
	    at(PLAIN, 0));
	LM_CHECK(location_of(at(3, 9), LM_KIND_TRANSPORT) == at(3, 9));
	/* A body forward: its header-forward's pointer plus its offset. */
	poke(at(PLAIN, 8), word(LM_DTP_HEADER_FORWARD, at(TARGET, 8)));
	poke(at(PLAIN, 10), word(LM_DTP_BODY_FORWARD, at(PLAIN, 8)));
	poke(at(TARGET, 10), FIX(3));
	LM_CHECK(location_of(at(PLAIN, 10), LM_KIND_TRANSPORT) == at(TARGET, 10));
	/* A stop leaves both outputs alone. */
	poke(at(3, 9), word(LM_DTP_GC_FORWARD, 0));
	LM_CHECK(lm_mem_read_typed(at(PLAIN, 0), LM_KIND_TRANSPORT, &q,
	    &where) == LM_MEM_HALT);
	LM_CHECK(q == FIX(1) && where == 7);
}

LM_TEST(transport_read_follows_a_body_forward_through_its_header)
{
	lm_q_t body = word(LM_DTP_BODY_FORWARD, at(PLAIN, 0));

	setup();
	/* An object moved from PLAIN 0..3 to TARGET 8..11. */
	poke(at(PLAIN, 0), word(LM_DTP_HEADER_FORWARD, at(TARGET, 8)));
	poke(at(PLAIN, 2), body);
	poke(at(TARGET, 10), FIX(3));
	LM_CHECK(read_by(at(PLAIN, 2), LM_KIND_TRANSPORT, LM_MEM_OK) == FIX(3));
	LM_CHECK(read_by(at(PLAIN, 2), LM_KIND_TRANSPORT_CDR, LM_MEM_OK) ==
	    FIX(3));
	/* A header that is no header-forward is the microcode's ILLOP. */
	poke(at(PLAIN, 0), FIX(0));
	read_by(at(PLAIN, 2), LM_KIND_TRANSPORT, LM_MEM_HALT);
	LM_CHECK(stopped_on(LM_MEM_HALT, LM_MEM_TYPED_READ, at(PLAIN, 0),
	    LM_KIND_TRANSPORT, FIX(0), "TRANS-BFWD", false));
	/* The body-forward pointing at itself names no header-forward. */
	poke(at(PLAIN, 2), word(LM_DTP_BODY_FORWARD, at(PLAIN, 2)));
	read_by(at(PLAIN, 2), LM_KIND_TRANSPORT, LM_MEM_HALT);
	LM_CHECK(stopped_on(LM_MEM_HALT, LM_MEM_TYPED_READ, at(PLAIN, 2),
	    LM_KIND_TRANSPORT, word(LM_DTP_BODY_FORWARD, at(PLAIN, 2)),
	    "TRANS-BFWD", false));
}

LM_TEST(transport_read_body_forward_takes_its_header_wherever_it_is)
{
	setup();
	/* The old header above the body-forward: the offset is negative. */
	poke(at(TARGET, 9), word(LM_DTP_HEADER_FORWARD, at(3, 20)));
	poke(at(PLAIN, 4), word(LM_DTP_BODY_FORWARD, at(TARGET, 9)));
	poke(at(3, 20) - (at(TARGET, 9) - at(PLAIN, 4)), FIX(4));
	LM_CHECK(read_by(at(PLAIN, 4), LM_KIND_TRANSPORT, LM_MEM_OK) == FIX(4));
}

LM_TEST(transport_read_body_forward_wraps_modulo_the_pointer_field)
{
	setup();
	/*
	 * Header-forward to the top of the pointer field, the word 2 past the
	 * old header: (2^25 - 1) + 2 wraps to 1.
	 */
	poke(at(PLAIN, 0), word(LM_DTP_HEADER_FORWARD, LM_VADDR_LIMIT - 1u));
	poke(at(PLAIN, 2), word(LM_DTP_BODY_FORWARD, at(PLAIN, 0)));
	map(0, LM_XLATE_READ_WRITE, 0);
	poke(1, FIX(6));
	LM_CHECK(read_by(at(PLAIN, 2), LM_KIND_TRANSPORT, LM_MEM_OK) == FIX(6));
	/*
	 * Header-forward to 1, the word 3 below the old header: 1 - 3 wraps
	 * to the top of the pointer field, the Unibus window, whose handler
	 * is absent.
	 */
	poke(at(PLAIN, 5), word(LM_DTP_HEADER_FORWARD, 1));
	poke(at(PLAIN, 2), word(LM_DTP_BODY_FORWARD, at(PLAIN, 5)));
	read_by(at(PLAIN, 2), LM_KIND_TRANSPORT, LM_MEM_NO_DEVICE);
	LM_CHECK(lm_mem_report()->address == LM_VADDR_LIMIT - 2u);
}

LM_TEST(transport_read_stops_after_max_forwards)
{
	uint32_t n = LM_MEM_MAX_FORWARDS;

	setup();
	/* n forwards, PLAIN i -> PLAIN i+1, end in a fixnum ... */
	for (uint32_t i = 0; i < n; i++)
		poke(at(PLAIN, i), word(LM_DTP_ONE_Q_FORWARD, at(PLAIN, i + 1)));
	poke(at(PLAIN, n), FIX(1));
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_OK) == FIX(1));
	/* ... one more is too many ... */
	poke(at(PLAIN, n), word(LM_DTP_ONE_Q_FORWARD, at(PLAIN, n + 1)));
	poke(at(PLAIN, n + 1), FIX(1));
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_FORWARD_LIMIT);
	LM_CHECK(stopped_on(LM_MEM_FORWARD_LIMIT, LM_MEM_TYPED_READ,
	    at(PLAIN, n), LM_KIND_TRANSPORT,
	    word(LM_DTP_ONE_Q_FORWARD, at(PLAIN, n + 1)), "TRANS-OQF", false));
	/* ... and a loop stops the same way. */
	poke(at(TARGET, 0), word(LM_DTP_ONE_Q_FORWARD, at(TARGET, 0)));
	read_by(at(TARGET, 0), LM_KIND_TRANSPORT, LM_MEM_FORWARD_LIMIT);
	poke(at(TARGET, 1), word(LM_DTP_BODY_FORWARD, at(TARGET, 0)));
	poke(at(TARGET, 0), word(LM_DTP_HEADER_FORWARD, at(TARGET, 0)));
	read_by(at(TARGET, 1), LM_KIND_TRANSPORT, LM_MEM_FORWARD_LIMIT);
}

LM_TEST(transport_read_flags_unverified_outcomes)
{
	lm_q_t srp = word(LM_DTP_SELF_REF_POINTER, at(TARGET, 0));

	setup();
	poke(at(PLAIN, 0), srp);
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT, LM_MEM_UNIMPLEMENTED);
	LM_CHECK(stopped_on(LM_MEM_UNIMPLEMENTED, LM_MEM_TYPED_READ,
	    at(PLAIN, 0), LM_KIND_TRANSPORT, srp, "TRANS-SRP", true));
	/*
	 * The actions table makes every D-TRANSPORT kind take self_reference,
	 * even without bit 0, where TRANS-SRP's rule goes to TRANS-EVCP-1
	 * (TODO.md): the funnel follows the actions table and stops.
	 */
	read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_AC, LM_MEM_UNIMPLEMENTED);
	LM_CHECK(lm_mem_report()->unverified);
	/* TRANSPORT-NO-EVCP's dispatch returns it outside old space. */
	LM_CHECK(read_by(at(PLAIN, 0), LM_KIND_TRANSPORT_NO_EVCP, LM_MEM_OK) ==
	    srp);
}

LM_TEST(transport_read_refuses_write_test_and_unknown_kinds)
{
	setup();
	poke(at(PLAIN, 0), FIX(1));
	read_by(at(PLAIN, 0), LM_KIND_GC_WRITE_TEST, LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_report()->detail == LM_KIND_GC_WRITE_TEST);
	read_by(at(PLAIN, 0), (lm_access_kind_t)LM_ACCESS_KIND_COUNT,
	    LM_MEM_BAD_ARGUMENT);
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_GC_WRITE_TEST,
	    FIX(2), NULL) == LM_MEM_BAD_ARGUMENT);
	LM_CHECK(peek(at(PLAIN, 0)) == FIX(1));
}

LM_TEST(transport_write_follows_the_destination_and_keeps_its_cdr_code)
{
	lm_q_t oqf = word(LM_DTP_ONE_Q_FORWARD, at(TARGET, 0));

	setup();
	poke(at(PLAIN, 0), lm_q_with_cdr_code(oqf, LM_CDR_NIL));
	poke(at(TARGET, 0), lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
	    lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX, 9), NULL) == LM_MEM_OK);
	LM_CHECK(peek(at(TARGET, 0)) == lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 9));
	LM_CHECK(peek(at(PLAIN, 0)) == lm_q_with_cdr_code(oqf, LM_CDR_NIL));
	/* TRANSPORT-CDR returns the forward: the store replaces it. */
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_CDR,
	    FIX(4), NULL) == LM_MEM_OK);
	LM_CHECK(peek(at(PLAIN, 0)) ==
	    lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 4));
}

/* A device handler that counts its calls and answers each with NIL. */
static bool
count_calls(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	(void)op;
	(void)vaddr;
	(*(uint32_t *)ctx)++;
	*word = 0;
	return true;
}

LM_TEST(transport_write_stops_where_the_destination_kind_stops)
{
	lm_q_t unbound = word(LM_DTP_NULL, at(TARGET, 0));
	uint64_t stores;
	uint32_t calls = 0;

	setup();
	poke(at(PLAIN, 0), unbound);
	stores = lm_mem_store_count();
	/* A plain store overwrites an unbound cell; TRANSPORT traps on it. */
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT,
	    FIX(1), NULL) == LM_MEM_TRAP);
	LM_CHECK(stopped_on(LM_MEM_TRAP, LM_MEM_TYPED_WRITE, at(PLAIN, 0),
	    LM_KIND_TRANSPORT, unbound, "TRANS-TRAP", false));
	LM_CHECK(lm_mem_store_count() == stores && peek(at(PLAIN, 0)) == unbound);
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_OK);
	LM_CHECK(peek(at(PLAIN, 0)) == FIX(1));
	/* A forward to a read-only page faults at the page it leads to. */
	poke(at(PLAIN, 1), word(LM_DTP_ONE_Q_FORWARD, at(RO, 2)));
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 1), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_WRITE_FAULT);
	LM_CHECK(lm_mem_report()->address == at(RO, 2));
	/*
	 * A forward to a device whose reads may act is not read for a write;
	 * with no handler it is LM_MEM_NO_DEVICE.
	 */
	poke(at(PLAIN, 1), word(LM_DTP_ONE_Q_FORWARD, at(DEVICE, 2)));
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 1), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_NO_DEVICE);
	LM_CHECK(lm_mem_set_device(0, count_calls, &calls,
	    LM_DEVICE_READS_MAY_ACT) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 1), LM_KIND_TRANSPORT_WRITE,
	    FIX(1), NULL) == LM_MEM_UNSUPPORTED);
	LM_CHECK(lm_mem_report()->address == at(DEVICE, 2) && calls == 0);
	LM_CHECK(lm_mem_set_device(0, NULL, NULL, LM_DEVICE_READS_MAY_ACT) ==
	    LM_MEM_OK);
}

LM_TEST(transport_write_runs_the_write_test_on_the_stored_word)
{
	lm_q_t closure = word(LM_DTP_STACK_CLOSURE, at(TARGET, 0));
	lm_q_t into_pdl = word(LM_DTP_LOCATIVE, at(PDL, 0));
	uint64_t stores;

	setup();
	poke(at(PLAIN, 0), FIX(0));
	stores = lm_mem_store_count();
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
	    closure, NULL) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(stopped_on(LM_MEM_UNIMPLEMENTED, LM_MEM_TYPED_WRITE,
	    at(PLAIN, 0), LM_KIND_GC_WRITE_TEST, closure,
	    "STACK-CLOSURE-TRAP", true));
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
	    into_pdl, NULL) == LM_MEM_UNIMPLEMENTED);
	LM_CHECK(stopped_on(LM_MEM_UNIMPLEMENTED, LM_MEM_TYPED_WRITE,
	    at(PLAIN, 0), LM_KIND_GC_WRITE_TEST, into_pdl, "EXTRA-PDL-TRAP",
	    true));
	LM_CHECK(lm_mem_store_count() == stores);
	/* The write test reads map bit 18, not the old-space bit 19. */
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
	    word(LM_DTP_LOCATIVE, at(OLD, 0)), NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
	    word(LM_DTP_LOCATIVE, at(TARGET, 0)), NULL) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 1), LM_KIND_TRANSPORT_WRITE,
	    word(LM_DTP_LOCATIVE, at(MISS, 0)), NULL) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_report()->detail == MISS);
	LM_CHECK(lm_mem_store_count() == stores + 2);
}

LM_TEST(transport_tested_raw_write_stores_the_exact_word_after_the_test)
{
	lm_q_t closure = word(LM_DTP_STACK_CLOSURE, at(TARGET, 0));
	lm_q_t into_pdl = word(LM_DTP_LOCATIVE, at(PDL, 0));
	lm_q_t flagged = lm_q_make(LM_CDR_NIL, LM_DTP_LOCATIVE, at(TARGET, 0));
	uint64_t stores;

	setup();
	poke(at(PLAIN, 0), word(LM_DTP_ONE_Q_FORWARD, at(TARGET, 1)));
	stores = lm_mem_store_count();
	LM_CHECK(lm_mem_write_tested(at(PLAIN, 0), closure, NULL) ==
	    LM_MEM_UNIMPLEMENTED);
	LM_CHECK(stopped_on(LM_MEM_UNIMPLEMENTED, LM_MEM_RAW_WRITE,
	    at(PLAIN, 0), LM_KIND_GC_WRITE_TEST, closure,
	    "STACK-CLOSURE-TRAP", true));
	LM_CHECK(lm_mem_write_tested(at(PLAIN, 0), into_pdl, NULL) ==
	    LM_MEM_UNIMPLEMENTED);
	LM_CHECK(lm_mem_write_tested(at(PLAIN, 0), word(LM_DTP_LOCATIVE,
	    at(MISS, 0)), NULL) == LM_MEM_PAGE_FAULT);
	LM_CHECK(lm_mem_store_count() == stores);
	/* A word that passes is written exactly: no forward followed, its
	 * own CDR code kept. */
	LM_CHECK(lm_mem_write_tested(at(PLAIN, 0), flagged, NULL) == LM_MEM_OK);
	LM_CHECK(peek(at(PLAIN, 0)) == flagged);
	LM_CHECK(lm_mem_write_tested(at(RO, 0), FIX(1), NULL) == LM_MEM_WRITE_FAULT);
	LM_CHECK(lm_mem_store_count() == stores + 1);
}

/* A barrier that records its call and answers `ok`. */
typedef struct seen {
	unsigned calls;
	lm_vaddr_t va;
	lm_q_t word;
	lm_q_t stored; /* the word at va when the barrier ran */
	bool ok;
} seen_t;

static bool
record_barrier(void *ctx, lm_vaddr_t va, lm_q_t w)
{
	seen_t *s = ctx;

	s->calls++;
	s->va = va;
	s->word = w;
	s->stored = peek(va);
	return s->ok;
}

LM_TEST(transport_extra_pdl_check_runs_the_barrier_after_the_store)
{
	lm_q_t into_pdl = word(LM_DTP_LOCATIVE, at(PDL, 0));
	seen_t s = { .ok = true };
	const lm_mem_barrier_t b = { record_barrier, &s };
	bool check = false;

	setup();
	poke(at(PLAIN, 0), lm_q_make(LM_CDR_NEXT, LM_DTP_FIX, 0));
	LM_CHECK(lm_mem_write_typed(at(PLAIN, 0), LM_KIND_TRANSPORT_WRITE,
	    into_pdl, &b) == LM_MEM_OK);
	LM_CHECK(s.calls == 1 && s.va == at(PLAIN, 0));
	LM_CHECK(s.word == lm_q_with_cdr_code(into_pdl, LM_CDR_NEXT) &&
	    s.stored == s.word);
	/* A destination in the extra PDL needs nothing (rule 2). */
	LM_CHECK(lm_mem_write_tested(at(PDL, 1), into_pdl, &b) == LM_MEM_OK);
	LM_CHECK(s.calls == 1 && peek(at(PDL, 1)) == into_pdl);
	LM_CHECK(lm_mem_write_test(at(PDL, 1), into_pdl, &check) == LM_MEM_OK &&
	    !check);
	LM_CHECK(lm_mem_write_test(at(PLAIN, 1), into_pdl, &check) ==
	    LM_MEM_OK && check);
	LM_CHECK(lm_mem_write_test(at(PLAIN, 1), FIX(1), &check) == LM_MEM_OK &&
	    !check);
	/* A barrier that stops: the word is stored, the write LM_MEM_BARRIER. */
	s.ok = false;
	LM_CHECK(lm_mem_write_tested(at(PLAIN, 1), into_pdl, &b) ==
	    LM_MEM_BARRIER);
	LM_CHECK(s.calls == 2 && peek(at(PLAIN, 1)) == into_pdl);
}

LM_TEST(transport_table_records_kinds_and_classes)
{
	const lm_access_kind_info_t *write = &lm_access_kinds[LM_KIND_TRANSPORT_WRITE];
	const lm_access_kind_info_t *test = &lm_access_kinds[LM_KIND_GC_WRITE_TEST];

	LM_CHECK(write->i_arg == 51 && !write->written &&
	    write->map_bit == LM_MAP_OLDSPACE_META_BIT &&
	    write->dispatch == LM_D_TRANSPORT);
	LM_CHECK(test->written && test->map_bit == LM_MAP_EXTRA_PDL_META_BIT &&
	    test->dispatch == LM_D_GC_WRITE_TEST);
	LM_CHECK(lm_data_type_classes[LM_DTP_FIX] == LM_CLASS_RETURNED);
	LM_CHECK(lm_data_type_classes[LM_DTP_LIST] == LM_CLASS_POINTER);
	LM_CHECK(lm_data_type_classes[LM_DTP_BODY_FORWARD] == LM_CLASS_OTHER);
	LM_CHECK(lm_read_barriers[LM_DTP_SELF_REF_POINTER] ==
	    1u << LM_D_TRANSPORT_NO_EVCP);
}
