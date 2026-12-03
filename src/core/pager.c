/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The pager (include/lm/pager.h). Section numbers are
 * docs/pager-contract.md's; numbers in comments are octal, as there.
 *
 * Each operation starts from begin(), which takes the declared table and
 * the frame count, and returns LM_MEM_OK or a recorded stop; TRY passes a
 * stop on. Every stop is checked before the step that would write, and
 * every loop over guest data has the contract's bound.
 */

#include "lm/pager.h"

#include "interp_internal.h"

#include "lm/devices.h"
#include "lm/interp_layout.h"
#include "lm/pht.h"
#include "lm/region.h"
#include "lm/wired.h"

#define TRY(expr)                                     \
	do {                                          \
		lm_mem_status_t try_ = (expr);        \
		if (try_ != LM_MEM_OK)                \
			return try_;                  \
	} while (0)

/* Section 1: the words the pager builds and the fields it reads. */
#define DTP_FIX_WORD   01200000000u /* data type DTP-FIX, CDR code 0 */
#define SWAP_MASK      07u          /* PHT1 bits 0-2 */
#define AGE_MASK       030u         /* PHT1 bits 3-4 */
#define AGE_POS        3
#define AGE_ONE        010u
#define MODIFIED       040u         /* PHT1 bit 5 */
#define VALID          0100u        /* PHT1 bit 6 */
#define PAGE_FIELD     077777400u   /* PHT1 bits 8-23 */
#define PHT1_STATUS    0177777777u  /* %PAGE-STATUS: PHT1 bits 0-24 */
#define MAP_POS        20           /* PHT2 map status, bits 20-22 */
#define MAP_MASK       (07u << MAP_POS)
#define BITS_POS       14           /* access, status and meta: bits 14-23 */
#define BITS_SIZE_MASK 01777u
#define FRAME_MASK     037777u      /* PHT2 frame, bits 0-13 */
#define INDEX_MASK     0177777u     /* PPD PHT index, bits 0-15 */
#define GC_DATA_MASK   037777600000u /* PPD bits 16-31 */
#define NO_INDEX       0177777u
#define FREE_PPD       037777777777u
#define DUMMY_PHT1     01277777502u /* section 12.4 */
#define DUMMY_PHT2     01250000000u
#define POINTER_MASK   0177777777u  /* bits 0-24 */
#define TYPED_MASK     07777777777u /* bits 0-29, Q-TYPED-POINTER */
#define QUANTUM_MASK   037u         /* %%REGION-SWAPIN-QUANTUM, bits 0-4 */
/* The representation type in PHT2's meta bits (14-19): bits 16-17, where
 * the region bits the meta bits are copied from hold it. */
#define PHT2_REPRESENTATION_POS  (LM_PHT_META_BITS_POS + 2)
#define PHT2_REPRESENTATION_MASK 03u
_Static_assert(PHT2_REPRESENTATION_POS == LM_REGION_REPRESENTATION_TYPE_POS &&
    PHT2_REPRESENTATION_MASK ==
    (1u << LM_REGION_REPRESENTATION_TYPE_SIZE) - 1u,
    "PHT2's meta bits hold the region bits' representation type");

enum swap_status {
	SWAP_NONE, SWAP_NORMAL, SWAP_FLUSHABLE, SWAP_PREPAGED, SWAP_AGE_TRAP,
	SWAP_WIRED
};

enum map_status {
	MAP_READ_ONLY = 2, MAP_RWF = 3, MAP_READ_WRITE = 4, MAP_MAR = 6
};

/* A-memory indexes (section 2 and 11). */
#define A_INDEX(vaddr) ((vaddr) - LM_WINDOW_BASE)
#define A_MODE_FLAGS          A_INDEX(LM_MVAR_MODE_FLAGS)
#define A_METER_MICRO_ENABLES A_INDEX(LM_MVAR_METER_MICRO_ENABLES)
#define A_MAR_LOW             A_INDEX(LM_AVAR_MAR_LOW)
#define A_MAR_HIGH            A_INDEX(LM_AVAR_MAR_HIGH)
#define A_DISK_RUN_LIGHT      A_INDEX(LM_AVAR_DISK_RUN_LIGHT)
#define A_INHIBIT_READ_ONLY   A_INDEX(LM_AVAR_INHIBIT_READ_ONLY)
#define A_SCAVENGER_WS_ENABLE A_INDEX(LM_AVAR_SCAVENGER_WS_ENABLE)
#define A_DISK_SWITCHES       A_INDEX(LM_AVAR_DISK_SWITCHES)
#define A_BLOCKS_PER_TRACK    A_INDEX(LM_AVAR_DISK_BLOCKS_PER_TRACK)
#define A_BLOCKS_PER_CYLINDER A_INDEX(LM_AVAR_DISK_BLOCKS_PER_CYLINDER)
#define A_DISK_PAGE_READS          0153u
#define A_DISK_PAGE_WRITES         0154u
#define A_FRESH_PAGES              0156u
#define A_AGED_PAGES               0157u
#define A_AGE_FLUSHED_PAGES        0160u
#define A_AGING_DEPTH              0171u
#define A_FINDCORE_STEPS           0173u
#define A_FINDCORE_EMERGENCIES     0174u
#define A_DISK_PAGE_READ_OPERATIONS  0176u
#define A_DISK_PAGE_WRITE_OPERATIONS 0177u
#define A_DISK_PAGE_WRITE_WAITS    0200u
#define A_DISK_PREPAGES_USED       0202u
#define A_DISK_PREPAGES_NOT_USED   0203u
#define A_DISK_WAIT_TIME           0205u
#define A_DISK_PAGE_WRITE_APPENDS  0206u
#define A_DISK_PAGE_READ_APPENDS   0207u

#define MODE_FLAGS_TAKEN ((1u << 9) | (1u << 14) | (1u << 15)) /* U3 */
#define SWITCH_MULTI_SWAP_OUT (1u << 2)
#define SWITCH_MULTI_SWAP_IN  (1u << 3)

/* The CCW lists (section 9, `up` 982-984). */
#define CCW_OUT     0700u
#define CCW_OUT_END 0720u
#define CCW_IN      0740u
#define CCW_CHAIN   1u

/* Controller commands (device contract 2.3): read, write, with the done
 * interrupt enabled as every swap's is. */
#define DISK_DONE_INTERRUPT (1u << 11)
#define DISK_READ  (0u | DISK_DONE_INTERRUPT)
#define DISK_WRITE (011u | DISK_DONE_INTERRUPT)

/* The bounds of section 6 (H5). */
#define FINDCORE_EMERGENCIES 6u

#define PAGED_PAGES (LM_PAGED_LIMIT >> LM_PAGE_BITS)
#define PPD_WORDS (LM_AREA_ORIGIN_ADDRESS_SPACE_MAP - \
	LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA)

/* One operation's view of the tables. */
typedef struct pg {
	lm_t *vm;
	lm_mem_page_table_t t;
	uint32_t n;       /* frames */
	uint32_t page;    /* the page the operation is about, for reports */
} pg_t;

/* The paging device lm_pager_attach() declared (disk_declared false: none,
 * disk all zero), and the touch's modifiers, in effect only inside
 * lm_pager_touch(). */
static bool disk_declared;
static lm_pager_disk_t disk;
static uint32_t touch_modifiers;

static lm_mem_status_t
halt(const pg_t *g, const char *what)
{
	return lm_mem_stop_pager(LM_MEM_HALT, g->page << LM_PAGE_BITS, g->page,
	    what);
}

static lm_mem_status_t
unimplemented(const pg_t *g, const char *what)
{
	return lm_mem_stop_pager(LM_MEM_UNIMPLEMENTED, g->page << LM_PAGE_BITS,
	    g->page, what);
}

static lm_mem_status_t
broken(const pg_t *g, const char *what)
{
	return lm_mem_stop_pager(LM_MEM_BAD_TABLE, g->page << LM_PAGE_BITS,
	    g->page, what);
}

static lm_mem_status_t
begin(pg_t *g, lm_t *vm, uint32_t page)
{
	*g = (pg_t){
		.vm = vm, .t = lm_mem_page_table(),
		.n = lm_mem_store_words() >> LM_PAGE_BITS, .page = page,
	};
	if (g->t.words < LM_PHT_ENTRY_WORDS)
		return broken(g, "no page hash table is declared");
	if (g->n > PPD_WORDS)
		return broken(g, "more frames than PHYSICAL-PAGE-DATA holds");
	if (vm->state.findcore_scan > g->n || vm->state.aging_scan > g->n)
		return broken(g, "a scan pointer past the frames");
	return LM_MEM_OK;
}

/* Fields. */
static uint32_t swap_of(lm_q_t e) { return e & SWAP_MASK; }
static lm_q_t with_swap(lm_q_t e, uint32_t s) { return (e & ~SWAP_MASK) | s; }
static bool modified(lm_q_t e) { return (e & MODIFIED) != 0; }
static uint32_t map_of(lm_q_t e2) { return (e2 & MAP_MASK) >> MAP_POS; }

static lm_q_t
with_map(lm_q_t e2, uint32_t s)
{
	return (e2 & ~MAP_MASK) | (s << MAP_POS);
}

/* Whether map status s is 0, 1 or 7: a free region (H3, H7). */
static bool
map_halting(uint32_t s)
{
	return ((LM_PHT_MAP_HALTING >> s) & 1u) != 0;
}

/* Table words: the page hash table physically, the rest raw. */
static lm_mem_status_t
pht_read(const pg_t *g, uint32_t i, lm_q_t *q)
{
	return lm_mem_read_phys(g->t.first + i, q);
}

static lm_mem_status_t
pht_write(const pg_t *g, uint32_t i, lm_q_t q)
{
	return lm_mem_write_phys(g->t.first + i, q);
}

/*
 * The pager's other tables (PPD, CCW lists, region tables) are read raw
 * at their virtual addresses, which must lie in wired pages: then no
 * access of the pager's own can fault, whichever entry point runs it, so
 * the pager is never reentered. A table above the wired size stops.
 */
static lm_mem_status_t
check_wired(const pg_t *g, lm_vaddr_t va)
{
	if (va >= g->t.wired * LM_PAGE_SIZE)
		return broken(g, "a pager table lies above the wired size");
	return LM_MEM_OK;
}

static lm_mem_status_t
table_read(const pg_t *g, lm_vaddr_t va, lm_q_t *q)
{
	TRY(check_wired(g, va));
	return lm_mem_read(va, q);
}

static lm_mem_status_t
table_write(const pg_t *g, lm_vaddr_t va, lm_q_t q)
{
	TRY(check_wired(g, va));
	return lm_mem_write(va, q);
}

static lm_mem_status_t
ppd_read(const pg_t *g, uint32_t frame, lm_q_t *q)
{
	return table_read(g, LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA + frame, q);
}

static lm_mem_status_t
ppd_write(const pg_t *g, uint32_t frame, lm_q_t q)
{
	return table_write(g, LM_AREA_ORIGIN_PHYSICAL_PAGE_DATA + frame, q);
}

/* The region of v and its REGION-BITS word, both tables wired. */
static lm_mem_status_t
region_of(const pg_t *g, lm_vaddr_t v, uint32_t *r, lm_q_t *bits)
{
	TRY(check_wired(g, LM_AREA_ORIGIN_ADDRESS_SPACE_MAP +
	    LM_PAGED_LIMIT / LM_ADDRESS_SPACE_QUANTUM_SIZE / 4u - 1u));
	TRY(check_wired(g, LM_AREA_ORIGIN_REGION_BITS + LM_REGIONS - 1u));
	TRY(lm_region_number(g->vm, v, r));
	if (*r == LM_REGION_NONE)
		return halt(g, "H2: the page lies in no region");
	return lm_region_bits(g->vm, *r, bits);
}

static lm_q_t *
a_word(const pg_t *g, uint32_t index)
{
	return &g->vm->a_memory[index];
}

static void
meter(const pg_t *g, uint32_t index)
{
	*a_word(g, index) += 1u;	/* lm_q_t is 32 bits: wraps */
}

/*
 * A PHT index read from a PPD word (sections 6, 8, 12.5): H11 unless it
 * is even and below limit - 1.
 */
static lm_mem_status_t
check_index(const pg_t *g, uint32_t x)
{
	if (x % LM_PHT_ENTRY_WORDS != 0 || x >= g->t.words - 1u)
		return halt(g, "H11: a PHT index in PHYSICAL-PAGE-DATA is odd or "
		    "past the table");
	return LM_MEM_OK;
}

/* Section 10.1: the search, through lm_pht_search. */
typedef struct search_ctx {
	const pg_t *g;
	lm_mem_status_t status;
} search_ctx_t;

static lm_q_t
search_word(void *ctx, uint32_t index)
{
	search_ctx_t *s = ctx;
	lm_q_t q = 0;

	if (s->status == LM_MEM_OK)
		s->status = pht_read(s->g, index, &q);
	return q;	/* 0 after a stop: an invalid entry ends the search */
}

static lm_mem_status_t
search(const pg_t *g, uint32_t page, bool *found, uint32_t *index)
{
	search_ctx_t s = { g, LM_MEM_OK };
	const lm_pht_t t = {
		.mask = g->t.mask, .limit = g->t.words, .word = search_word,
		.ctx = &s,
	};
	uint32_t probes;
	lm_pht_end_t end = lm_pht_search(&t, page, index, &probes);

	if (s.status != LM_MEM_OK)
		return s.status;
	if (end != LM_PHT_FOUND && end != LM_PHT_ABSENT)
		return halt(g, "H9: the page hash table search has no hole");
	*found = end == LM_PHT_FOUND;
	return LM_MEM_OK;
}

/* Section 10.2: inserts page q, swap status s, map field bits, frame f. */
static lm_mem_status_t
insert(const pg_t *g, uint32_t q, uint32_t s, uint32_t bits, uint32_t f)
{
	bool found;
	uint32_t h;

	TRY(search(g, q, &found, &h));
	if (found)
		return halt(g, "H10: the page to insert is in the table");
	TRY(pht_write(g, h, DTP_FIX_WORD + VALID + s + (q << LM_PAGE_BITS)));
	TRY(pht_write(g, h + 1u, DTP_FIX_WORD +
	    ((bits & BITS_SIZE_MASK) << BITS_POS) + (f & FRAME_MASK)));
	return ppd_write(g, f, h);
}

/* The next entry index after j, cyclically (section 10.3 step 2). */
static uint32_t
next_entry(const pg_t *g, uint32_t j)
{
	j += LM_PHT_ENTRY_WORDS;
	return j < g->t.words ? j : j - g->t.words;
}

/* Section 10.3: deletes the entry at h, moving later entries back. */
static lm_mem_status_t
delete_entry(const pg_t *g, uint32_t h)
{
	const lm_pht_t t = { .mask = g->t.mask, .limit = g->t.words };
	uint32_t j = h;

	TRY(pht_write(g, h, DTP_FIX_WORD));
	for (uint32_t steps = 0;; steps++) {
		lm_q_t e, e2, w;
		uint32_t at, tgt;
		bool moves;

		if (steps == g->t.words / LM_PHT_ENTRY_WORDS)
			return halt(g, "H9: a deletion found no hole in a lap");
		j = next_entry(g, j);
		TRY(pht_read(g, j, &e));
		if (!lm_pht_entry_valid(e))
			return LM_MEM_OK;
		at = lm_pht_entry_page(e);
		tgt = at == LM_PHT_DUMMY_PAGE ? h : lm_pht_hash(&t, at);
		moves = tgt <= j ? tgt <= h && h <= j : h >= tgt || h <= j;
		if (!moves)
			continue;
		TRY(pht_read(g, j + 1u, &e2));
		if (lm_pht_entry_frame(e2) >= g->n)
			return halt(g, "H11: a frame in PHT2 is past the store");
		TRY(pht_write(g, h + 1u, e2));
		TRY(ppd_read(g, lm_pht_entry_frame(e2), &w));
		TRY(ppd_write(g, lm_pht_entry_frame(e2), (w & GC_DATA_MASK) | h));
		TRY(pht_write(g, h, e));
		h = j;
		TRY(pht_write(g, h, DTP_FIX_WORD));	/* step 1 again */
	}
}

/*
 * A swap clock read, READ-MICROSECOND-CLOCK (device contract 5.1),
 * through the clock device. check_transfer() has required deterministic
 * time, so a failure here is a runtime bug, not a guest outcome.
 */
static lm_mem_status_t
clock_read_us(const pg_t *g, uint32_t *us)
{
	return lm_clock_read_us(g->vm, us) ? LM_MEM_OK :
	    lm_mem_stop_pager(LM_MEM_BAD_ARGUMENT, g->page << LM_PAGE_BITS,
	    g->page, "a swap clock read failed after check_transfer");
}

/*
 * The disk address of partition block `block` from the geometry the
 * microcode divides by (%DISK-BLOCKS-PER-TRACK, -PER-CYLINDER), bounded
 * by the address fields (device contract 2.3).
 */
static lm_mem_status_t
disk_address(const pg_t *g, uint64_t block, uint32_t *da)
{
	uint32_t track = lm_q_pointer(*a_word(g, A_BLOCKS_PER_TRACK));
	uint32_t cylinder = lm_q_pointer(*a_word(g, A_BLOCKS_PER_CYLINDER));
	uint64_t cyl;
	uint32_t in_cyl;

	if (track == 0 || track > 0400u || cylinder < track ||
	    cylinder % track != 0 || cylinder / track > 0400u)
		return unimplemented(g, "the disk geometry words are unusable");
	cyl = block / cylinder;
	in_cyl = (uint32_t)(block % cylinder);
	if (cyl > 07777u)
		return halt(g, "H14: the block is past the disk's cylinders");
	*da = ((uint32_t)cyl << 16) | ((in_cyl / track) << 8) | (in_cyl % track);
	return LM_MEM_OK;
}

static lm_mem_status_t ager(const pg_t *g, uint32_t start);

/* Whether a, a 24-bit address, is in the X-bus window (the I/O space). */
static bool
in_xbus(uint32_t a)
{
#define ALIAS(name, lowest, limit)                         \
	if (LM_WINDOW_##name == LM_WINDOW_IO_SPACE)        \
		return a >= (lowest) && a < (limit);
	LM_WINDOW_ALIASES(ALIAS)
#undef ALIAS
	return false;
}

/*
 * Whether a transfer can run (section 9), checked before a swap-in or
 * write-back changes anything: the paging partition declared, a disk
 * attached when the transfer is the disk primitive's (a loaded machine has
 * none until its caller attaches one, lm/load.h), and deterministic time,
 * as steps 4 and 6 read the clock, which is otherwise the host's (device
 * contract 5.1), and no host clock is attached.
 */
static lm_mem_status_t
check_transfer(const pg_t *g)
{
	if (!disk_declared)
		return unimplemented(g, "the paging partition is not declared "
		    "(S3.1)");
	if (disk.transfer == lm_pager_disk_transfer && !lm_disk_attached())
		return unimplemented(g, "the paging partition is declared but no "
		    "disk is attached (lm/load.h)");
	if (g->vm->state.next_tick == 0)
		return unimplemented(g, "the swap's clock reads without "
		    "deterministic time need a host clock, and none is attached "
		    "(device contract 5.1)");
	return LM_MEM_OK;
}

/*
 * Section 9: one transfer of the CCW list at clp from partition page p0;
 * check_transfer() has passed.
 */
static lm_mem_status_t
transfer(const pg_t *g, uint32_t command, uint32_t p0, uint32_t clp)
{
	lm_t *vm = g->vm;
	uint32_t light = (*a_word(g, A_DISK_RUN_LIGHT) & 077777777u) + 2u;
	uint32_t da, t1, t2;

	TRY(disk_address(g, (uint64_t)disk.offset + p0, &da));
	if (!in_xbus(light))
		return halt(g, "H13: the CPU run light is not in the X-bus window");
	TRY(disk.transfer(vm, command, clp, da));
	TRY(lm_mem_write(light, 0));
	TRY(clock_read_us(g, &t1));
	if (vm->state.aging_scan != vm->state.findcore_scan)
		TRY(ager(g, vm->state.aging_scan));
	TRY(clock_read_us(g, &t2));
	*a_word(g, A_DISK_WAIT_TIME) += t2 - t1;
	return lm_mem_write(light, 037777777777u);	/* all ones */
}

/* U2: page-fault metering (%METER-MICRO-ENABLES bit 0). */
static lm_mem_status_t
check_metering(const pg_t *g)
{
	if ((*a_word(g, A_METER_MICRO_ENABLES) & 1u) != 0)
		return unimplemented(g, "U2: page-fault metering is on");
	return LM_MEM_OK;
}

/*
 * Section 7 step 4: the write-back of victim frame f, PHT1 e: the CCW
 * list at 700 with the following modified pages appended.
 */
static lm_mem_status_t
write_back(const pg_t *g, uint32_t f, lm_q_t e)
{
	uint32_t vp = lm_pht_entry_page(e), ccw = CCW_OUT, last;
	lm_q_t c;

	TRY(check_transfer(g));
	if (vp >= disk.pages)
		return halt(g, "H4: the page is past the paging partition");
	meter(g, A_DISK_PAGE_WRITES);
	TRY(table_write(g, ccw, f * LM_PAGE_SIZE + CCW_CHAIN));
	while ((*a_word(g, A_DISK_SWITCHES) & SWITCH_MULTI_SWAP_OUT) != 0 &&
	    ccw + 1u < CCW_OUT_END) {
		uint32_t next = (vp + (ccw + 1u - CCW_OUT)) & INDEX_MASK, x;
		lm_q_t a, a2;
		bool found;

		if (next == LM_PHT_DUMMY_PAGE)
			break;
		TRY(search(g, next, &found, &x));
		if (!found)
			break;
		TRY(pht_read(g, x, &a));
		TRY(pht_read(g, x + 1u, &a2));
		if (!modified(a) && map_halting(map_of(a2)))
			return halt(g, "H7: a page to append has map status 0, 1 "
			    "or 7");
		if (!modified(a) && map_of(a2) != MAP_READ_WRITE)
			break;
		if (lm_pht_entry_frame(a2) >= g->n)
			return halt(g, "H11: a frame in PHT2 is past the store");
		TRY(pht_write(g, x, a & ~MODIFIED));
		if (map_of(a2) == MAP_READ_WRITE)
			TRY(pht_write(g, x + 1u, with_map(a2, MAP_RWF)));
		meter(g, A_DISK_PAGE_WRITE_APPENDS);
		meter(g, A_DISK_PAGE_WRITES);
		ccw++;
		TRY(table_write(g, ccw, lm_pht_entry_frame(a2) * LM_PAGE_SIZE +
		    CCW_CHAIN));
	}
	last = ccw;
	TRY(table_read(g, last, &c));
	TRY(table_write(g, last, c - 1u));
	meter(g, A_DISK_PAGE_WRITE_OPERATIONS);
	TRY(transfer(g, DISK_WRITE, vp, CCW_OUT));
	meter(g, A_DISK_PAGE_WRITE_WAITS);
	return LM_MEM_OK;
}

/* Section 7: evicts victim frame f holding the entry at x. */
static lm_mem_status_t
evict(const pg_t *g, uint32_t f, uint32_t x)
{
	lm_q_t e, e2;
	uint32_t ms;

	TRY(pht_read(g, x, &e));
	if (!lm_pht_entry_valid(e))
		return halt(g, "H6: the victim's entry is invalid");
	TRY(check_metering(g));
	TRY(pht_read(g, x + 1u, &e2));
	ms = map_of(e2);
	if (!modified(e) && map_halting(ms))
		return halt(g, "H7: the victim has map status 0, 1 or 7");
	if (modified(e) || ms == MAP_READ_WRITE || ms == LM_PHT_MAP_PDL_BUFFER ||
	    ms == MAP_MAR)
		TRY(write_back(g, f, e));
	TRY(ppd_write(g, f, FREE_PPD));
	return delete_entry(g, x);
}

/* Section 8: the ager, from frame `start`. */
static lm_mem_status_t
ager(const pg_t *g, uint32_t start)
{
	lm_t *vm = g->vm;
	uint32_t m = start;

	vm->state.aging_scan = vm->state.findcore_scan;
	for (uint32_t reads = 0;; reads++) {
		lm_q_t w, e;
		uint32_t x;

		if (m == g->n)
			m = 0;
		TRY(ppd_read(g, m, &w));
		m++;
		if (m == vm->state.findcore_scan)
			return LM_MEM_OK;
		if (reads == g->n)	/* this is the (n + 1)th word */
			return halt(g, "H5: an ager pass cannot end");
		x = w & INDEX_MASK;
		if (x == NO_INDEX)
			continue;
		TRY(check_index(g, x));
		TRY(pht_read(g, x, &e));
		switch (swap_of(e)) {
		case SWAP_NORMAL:
			meter(g, A_AGED_PAGES);
			TRY(pht_write(g, x, (e & ~(SWAP_MASK | AGE_MASK)) |
			    SWAP_AGE_TRAP));
			break;
		case SWAP_AGE_TRAP:
			/* P3: a signed 32-bit comparison. */
			if ((int32_t)((e & AGE_MASK) >> AGE_POS) >=
			    (int32_t)*a_word(g, A_AGING_DEPTH)) {
				meter(g, A_AGE_FLUSHED_PAGES);
				TRY(pht_write(g, x, with_swap(e, SWAP_FLUSHABLE)));
			} else {
				TRY(pht_write(g, x, e + AGE_ONE));
			}
			break;
		case SWAP_NONE:
		case SWAP_FLUSHABLE:
		case SWAP_PREPAGED:
		case SWAP_WIRED:
			break;
		default:
			return halt(g, "H8: the ager found swap status 6 or 7");
		}
	}
}

/* Section 6: finds a victim frame and evicts its page. */
static lm_mem_status_t
findcore(const pg_t *g, bool scavenging, uint32_t *frame)
{
	lm_t *vm = g->vm;
	uint32_t b = vm->state.findcore_scan, emergencies = 0, examined = 0;

	for (;;) {
		lm_q_t w, e;
		uint32_t x, s;
		bool skipped;

		if (b == g->n)
			b = 0;
		TRY(ppd_read(g, b, &w));
		b++;
		if (b != vm->state.findcore_scan && ++examined == g->n + 1u)
			return halt(g, "H5: the replacement scan finds no frame");
		if (b == vm->state.findcore_scan) {
			if (++emergencies == FINDCORE_EMERGENCIES)
				return halt(g, "H5: the replacement scan finds no "
				    "frame");
			meter(g, A_FINDCORE_EMERGENCIES);
			TRY(ager(g, vm->state.findcore_scan));
			b = vm->state.findcore_scan;
			examined = 0;
			continue;
		}
		meter(g, A_FINDCORE_STEPS);
		x = w & INDEX_MASK;
		s = SWAP_NONE;
		if (x != NO_INDEX) {
			TRY(check_index(g, x));
			TRY(pht_read(g, x, &e));
			s = swap_of(e);
		}
		/* Step 7: the scavenger skips frames below its working set. */
		skipped = scavenging &&
		    lm_q_pointer(*a_word(g, A_SCAVENGER_WS_ENABLE)) > b * LM_PAGE_SIZE;
		if ((s == SWAP_FLUSHABLE || s == SWAP_PREPAGED) && !skipped) {
			if (s == SWAP_PREPAGED)
				meter(g, A_DISK_PREPAGES_NOT_USED);
			vm->state.findcore_scan = b;
			*frame = b - 1u;
			return evict(g, b - 1u, x);
		}
	}
}

/* Section 5 step 2: the map field of the region of v (H2, H3). */
static lm_mem_status_t
region_map_bits(const pg_t *g, lm_vaddr_t v, uint32_t *bits)
{
	uint32_t r;
	lm_q_t rb;

	TRY(region_of(g, v, &r, &rb));
	*bits = (rb >> BITS_POS) & BITS_SIZE_MASK;
	if (map_halting((*bits >> (MAP_POS - BITS_POS)) & 07u))
		return halt(g, "H3: the region's map status is 0, 1 or 7");
	return LM_MEM_OK;
}

/* Section 5 step 5: the MAR range check of address v. */
static uint32_t
mar_bits(const pg_t *g, lm_vaddr_t v, uint32_t bits)
{
	uint32_t low = *a_word(g, A_MAR_LOW) & 077777400u;
	uint32_t high = (*a_word(g, A_MAR_HIGH) | 0377u) & 077777777u;

	if (low <= v && v <= high)
		return (bits & ~(017u << (MAP_POS - BITS_POS))) |
		    (06u << (MAP_POS - BITS_POS));
	return bits;
}

/* Section 5 step 1: the pages a swap-in of p reads. */
static lm_mem_status_t
swap_in_size(const pg_t *g, uint32_t p, uint32_t *size)
{
	uint32_t r, q;
	lm_q_t rb;

	*size = 1;
	if ((*a_word(g, A_DISK_SWITCHES) & SWITCH_MULTI_SWAP_IN) == 0)
		return LM_MEM_OK;
	TRY(region_of(g, p << LM_PAGE_BITS, &r, &rb));
	for (q = rb & QUANTUM_MASK; q > 0; q--) {
		uint32_t next = p + *size, rn, x;
		bool found;

		if (next >= PAGED_PAGES)
			break;
		TRY(lm_region_number(g->vm, next << LM_PAGE_BITS, &rn));
		if (rn != r)
			break;
		TRY(search(g, next, &found, &x));
		if (found)
			break;
		(*size)++;	/* counted after step 3 (swap_in) */
	}
	return LM_MEM_OK;
}

/* Section 5: swaps in absent page p. */
static lm_mem_status_t
swap_in(const pg_t *g, uint32_t p, uint32_t modifiers)
{
	bool fresh = (modifiers & LM_PAGER_FRESH) != 0;
	lm_vaddr_t v = p << LM_PAGE_BITS;
	uint32_t size = 1, bits;
	lm_q_t c;

	if (!fresh)
		TRY(swap_in_size(g, p, &size));
	TRY(region_map_bits(g, v, &bits));
	if (!fresh)
		TRY(check_transfer(g));
	if (!fresh && p + size - 1u >= disk.pages)
		return halt(g, "H4: the swap-in runs past the paging partition");
	TRY(check_metering(g));
	/* Step 1's appends, counted once no step can stop before step 4. */
	*a_word(g, A_DISK_PAGE_READ_APPENDS) += size - 1u;
	for (uint32_t i = 0; i < size; i++) {
		uint32_t f;

		TRY(findcore(g, (modifiers & LM_PAGER_SCAVENGING) != 0, &f));
		TRY(table_write(g, CCW_IN + i, f * LM_PAGE_SIZE + CCW_CHAIN));
		meter(g, A_DISK_PAGE_READS);
	}
	TRY(table_read(g, CCW_IN + size - 1u, &c));
	TRY(table_write(g, CCW_IN + size - 1u, c - 1u));
	bits = mar_bits(g, v, bits);
	if (!fresh)
		TRY(transfer(g, DISK_READ, p, CCW_IN));
	for (uint32_t k = 0; k < size; k++) {
		uint32_t f;

		TRY(table_read(g, CCW_IN + k, &c));
		f = (c >> LM_PAGE_BITS) & FRAME_MASK;
		if (f >= g->n)
			return halt(g, "H11: a frame in a CCW word is past the store");
		if (fresh) {	/* step 7 (size is 1) */
			for (uint32_t i = 0; i < LM_PAGE_SIZE; i++)
				TRY(lm_mem_write_phys(f * LM_PAGE_SIZE + i, v + i));
			meter(g, A_FRESH_PAGES);
		}
		if (k == 0)
			meter(g, A_DISK_PAGE_READ_OPERATIONS);
		TRY(insert(g, p + k, k == 0 ? SWAP_NORMAL : SWAP_PREPAGED, bits, f));
	}
	return LM_MEM_OK;
}

/* Whether %INHIBIT-READ-ONLY's bits 0-29 differ from NIL's. */
static lm_mem_status_t
inhibited(const pg_t *g, bool *yes)
{
	if (!g->vm->nil_known)
		return unimplemented(g, "NIL is not known");
	*yes = ((*a_word(g, A_INHIBIT_READ_ONLY) ^ g->vm->nil) & TYPED_MASK) != 0;
	return LM_MEM_OK;
}

/* Section 4.2: a write to a page mapped read-only. */
static lm_mem_status_t
write_fault(const pg_t *g, const lm_mem_fault_t *f, bool forced, bool *written)
{
	lm_q_t e, e2;
	uint32_t x;
	bool found, inhibit = false;

	TRY(search(g, f->page, &found, &x));
	if (!found)
		return halt(g, "H16: the read-only page is not in the table");
	TRY(pht_read(g, x, &e));
	TRY(pht_read(g, x + 1u, &e2));
	if (swap_of(e) != SWAP_NORMAL && swap_of(e) != SWAP_WIRED)
		return broken(g, "a read-only fault on a page the fill did not fill");
	switch (map_of(e2)) {
	case MAP_RWF:
		TRY(pht_write(g, x, e | MODIFIED));
		return pht_write(g, x + 1u, with_map(e2, MAP_READ_WRITE));
	case MAP_READ_ONLY:
		if (!forced)
			TRY(inhibited(g, &inhibit));
		if (!forced && !inhibit)
			return lm_mem_stop_pager(LM_MEM_TRAP, f->vaddr, f->page,
			    "WRITE-IN-READ-ONLY");
		TRY(lm_mem_write_phys(f->paddr, f->word));
		TRY(pht_read(g, x, &e));
		TRY(pht_write(g, x, e | MODIFIED));
		*written = true;
		return LM_MEM_OK;
	default:
		return broken(g, "a read-only fault on a page mapped read/write");
	}
}

lm_mem_status_t
lm_pager_fault(lm_t *vm, const lm_mem_fault_t *f, uint32_t modifiers,
    bool forced, bool *written)
{
	pg_t g;
	lm_q_t e, e2;
	uint32_t x;
	bool found;

	*written = false;
	TRY(begin(&g, vm, f->page));
	if ((*a_word(&g, A_MODE_FLAGS) & MODE_FLAGS_TAKEN) != 0)
		return unimplemented(&g, "U3: %MODE-FLAGS bit 9, 14 or 15 at a "
		    "fault");
	if (f->read_only)
		return write_fault(&g, f, forced, written);
	TRY(search(&g, f->page, &found, &x));
	TRY(pht_read(&g, x, &e));
	if (!found && swap_of(e) != SWAP_NONE)
		return halt(&g, "H1: the hole has a swap status");
	if (!found)
		return swap_in(&g, f->page, modifiers);
	switch (swap_of(e)) {
	case SWAP_NORMAL:
	case SWAP_WIRED:
		TRY(pht_read(&g, x + 1u, &e2));
		if (map_of(e2) == MAP_MAR)
			return unimplemented(&g, "U1: an access to a page with map "
			    "status 6 (MAR)");
		return broken(&g, "a fault on a page the fill fills");
	case SWAP_PREPAGED:
		meter(&g, A_DISK_PREPAGES_USED);
		return pht_write(&g, x, with_swap(e, SWAP_NORMAL));
	case SWAP_FLUSHABLE:
	case SWAP_AGE_TRAP:
		return pht_write(&g, x, with_swap(e, SWAP_NORMAL));
	default:
		return halt(&g, "H1: the page's swap status is 0, 6 or 7");
	}
}

lm_mem_status_t
lm_pager_meta_bits(lm_t *vm, uint32_t page, uint32_t *flags)
{
	pg_t g = { .vm = vm, .t = lm_mem_page_table(), .page = page };
	uint32_t r;
	lm_q_t rb;

	TRY(region_of(&g, page << LM_PAGE_BITS, &r, &rb));
	*flags = 0;
	if (((rb >> LM_MAP_OLDSPACE_META_BIT) & 1u) == 0)
		*flags |= LM_XLATE_OLDSPACE;
	if (((rb >> LM_MAP_EXTRA_PDL_META_BIT) & 1u) == 0)
		*flags |= LM_XLATE_EXTRA_PDL;
	return LM_MEM_OK;
}

static lm_mem_status_t
hook_fault(void *ctx, const lm_mem_fault_t *f, bool *written)
{
	return lm_pager_fault(ctx, f, touch_modifiers, false, written);
}

static lm_mem_status_t
hook_map_bits(void *ctx, uint32_t page, uint32_t *flags)
{
	return lm_pager_meta_bits(ctx, page, flags);
}

void
lm_pager_attach(lm_t *vm, const lm_pager_disk_t *d)
{
	const lm_mem_pager_t hook = {
		.fault = hook_fault, .map_bits = hook_map_bits, .ctx = vm,
	};

	disk_declared = d != NULL && d->pages != 0;
	disk = disk_declared ? *d : (lm_pager_disk_t){ 0 };
	if (disk_declared && disk.transfer == NULL)
		disk.transfer = lm_pager_disk_transfer;
	lm_mem_set_pager(&hook);
}

void
lm_pager_detach(void)
{
	disk_declared = false;
	disk = (lm_pager_disk_t){ 0 };
	lm_mem_set_pager(NULL);
}

const lm_pager_disk_t *
lm_pager_partition(void)
{
	return disk_declared ? &disk : NULL;
}

/*
 * The allocator's touch (docs/allocator-contract.md section 13): a raw
 * read of va whose fault runs with the fresh modifier when `create`.
 */
bool
lm_pager_touch(lm_t *vm, const insn_t *in, lm_vaddr_t va, bool create)
{
	lm_q_t q;
	lm_mem_status_t status;

	touch_modifiers = create ? LM_PAGER_FRESH : 0;
	status = lm_mem_read(va, &q);
	touch_modifiers = 0;
	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "an allocator page touch stopped");
}

bool
lm_pager_fault_needs_disk(lm_t *vm, lm_vaddr_t va)
{
	pg_t g;
	uint32_t page = va >> LM_PAGE_BITS, frame, x;
	bool found;

	if (va >= LM_PAGED_LIMIT ||
	    lm_wired_frame(page, lm_mem_page_table().wired, &frame))
		return false;
	if (begin(&g, vm, page) != LM_MEM_OK ||
	    search(&g, page, &found, &x) != LM_MEM_OK)
		return true;
	return !found;	/* an absent page is read; any other fault is not */
}

lm_mem_status_t
lm_pager_findcore(lm_t *vm, bool scavenging, uint32_t *frame)
{
	pg_t g;

	TRY(begin(&g, vm, 0));
	return findcore(&g, scavenging, frame);
}

lm_mem_status_t
lm_pager_evict(lm_t *vm, uint32_t frame, bool *done)
{
	pg_t g;
	lm_q_t w;
	uint32_t x;

	*done = false;
	TRY(begin(&g, vm, 0));
	if (frame >= g.n)
		return halt(&g, "H12: a frame argument past the store");
	TRY(ppd_read(&g, frame, &w));
	x = w & INDEX_MASK;
	if (x == NO_INDEX)
		return LM_MEM_OK;
	TRY(check_index(&g, x));
	TRY(evict(&g, frame, x));
	*done = true;
	return LM_MEM_OK;
}

/* The table entry of address word a's page for sections 12.1 and 12.2. */
static lm_mem_status_t
find_page(pg_t *g, lm_t *vm, lm_q_t a, bool *found, uint32_t *x)
{
	uint32_t page = (a >> LM_PAGE_BITS) & INDEX_MASK;

	TRY(begin(g, vm, page));
	if (page == LM_PHT_DUMMY_PAGE)
		return halt(g, "H15: the operation names page 177777");
	return search(g, page, found, x);
}

lm_mem_status_t
lm_pager_page_status(lm_t *vm, lm_q_t a, bool *found, uint32_t *status)
{
	pg_t g;
	lm_q_t e, e2;
	uint32_t x;

	TRY(find_page(&g, vm, a, found, &x));
	if (!*found)
		return LM_MEM_OK;
	TRY(pht_read(&g, x, &e));
	TRY(pht_read(&g, x + 1u, &e2));
	*status = e & PHT1_STATUS;
	if (!modified(e) && map_of(e2) >= MAP_READ_WRITE)
		*status |= MODIFIED;
	return LM_MEM_OK;
}

lm_mem_status_t
lm_pager_representation(lm_t *vm, lm_vaddr_t va, uint32_t *rep)
{
	pg_t g;
	lm_q_t e2;
	uint32_t x;
	bool found;

	if (va >= LM_PAGED_LIMIT)
		return lm_mem_stop_pager(LM_MEM_BAD_ARGUMENT, va,
		    va >> LM_PAGE_BITS,
		    "the representation type of an address outside the paged space");
	TRY(find_page(&g, vm, va, &found, &x));
	if (!found)
		return broken(&g, "the page has no page hash table entry");
	TRY(pht_read(&g, x + 1u, &e2));
	*rep = (e2 >> PHT2_REPRESENTATION_POS) & PHT2_REPRESENTATION_MASK;
	return LM_MEM_OK;
}

lm_mem_status_t
lm_pager_change_status(lm_t *vm, lm_q_t a, const uint32_t *swap,
    const uint32_t *bits, bool forget, bool *found)
{
	pg_t g;
	lm_q_t e, e2;
	uint32_t x;

	TRY(find_page(&g, vm, a, found, &x));
	if (!*found)
		return LM_MEM_OK;
	if (swap != NULL || forget) {
		TRY(pht_read(&g, x, &e));
		if (forget)
			e = (e & ~(MODIFIED | PAGE_FIELD)) |
			    (LM_PHT_DUMMY_PAGE << LM_PAGE_BITS);
		if (swap != NULL)
			e = with_swap(e, *swap & SWAP_MASK);
		TRY(pht_write(&g, x, e));
	}
	if (bits != NULL) {
		TRY(pht_read(&g, x + 1u, &e2));
		TRY(pht_write(&g, x + 1u, (e2 & ~(BITS_SIZE_MASK << BITS_POS)) |
		    ((*bits & BITS_SIZE_MASK) << BITS_POS)));
	}
	return LM_MEM_OK;
}

lm_mem_status_t
lm_pager_create_frame(lm_t *vm, lm_q_t pa)
{
	pg_t g;
	uint32_t f = (pa >> LM_PAGE_BITS) & FRAME_MASK;

	TRY(begin(&g, vm, 0));
	if (f >= g.n)
		return halt(&g, "H12: a frame argument past the store");
	for (uint32_t h = 0; h + 1u < g.t.words; h += LM_PHT_ENTRY_WORDS) {
		lm_q_t e;

		TRY(pht_read(&g, h, &e));
		if (lm_pht_entry_valid(e))
			continue;
		TRY(pht_write(&g, h, DUMMY_PHT1));
		TRY(ppd_write(&g, f, h));
		return pht_write(&g, h + 1u, DUMMY_PHT2 + f);
	}
	return halt(&g, "H9: %CREATE-PHYSICAL-PAGE finds no hole");
}

lm_mem_status_t
lm_pager_page_in(lm_t *vm, lm_q_t frame, lm_q_t vpage, bool *done)
{
	pg_t g;
	uint32_t vp = vpage & INDEX_MASK, f = frame & POINTER_MASK, x, bits;
	bool found;

	*done = false;
	TRY(begin(&g, vm, vp));
	if (vp == LM_PHT_DUMMY_PAGE)
		return halt(&g, "H15: the operation names page 177777");
	TRY(search(&g, vp, &found, &x));
	if (found)
		return LM_MEM_OK;
	if (f >= g.n)
		return halt(&g, "H12: a frame argument past the store");
	TRY(region_map_bits(&g, vp << LM_PAGE_BITS, &bits));
	bits = mar_bits(&g, vp << LM_PAGE_BITS, bits);
	TRY(insert(&g, vp, SWAP_NORMAL, bits, f));
	*done = true;
	return LM_MEM_OK;
}
