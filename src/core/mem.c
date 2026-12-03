/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Guest memory and the access funnel (include/lm/mem.h).
 *
 * Every access takes the same steps, each relying only on the ones before:
 *   1. resolve(): route the virtual address (paged space, window, either
 *      form, or gap) and, in the paged space, look up xlate
 *      (resolve_paged() fills a miss on a resident page, and calls the
 *      pager on a fault when one is installed) and check the permission;
 *      the result is a target, a physical address or a device slot with
 *      the address its handler sees;
 *   2. load() or put() on the target: a device call, or load_word() or
 *      store_word(), which bound-check the physical address and stop on
 *      an absent frame themselves.
 * Physical accesses enter at step 2. Apart from configure()'s reset,
 * store_word() is the only code that writes `store`, and `store` is
 * visible nowhere else.
 *
 * xlate and the page hash table (design.md 4.3). A page is backed when
 * its xlate entry must come from the table: it is paged, at or above the
 * wired size, and its entry is neither a miss nor a device entry.
 * lm_xlate_set() sets a backed page's entry only while the caller's table
 * entry names the page, and store_word(), before changing any word
 * of a table entry, drops the entry of the backed page that table entry
 * names. Nothing records which table entry an xlate entry came from: the
 * table itself says which page to drop.
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/mem.h"
#include "lm/pht.h"
#include "lm/wired.h"

#define FRAME_OFFSET_MASK (LM_PAGE_SIZE - 1u)
#define PAGED_PAGES (LM_PAGED_LIMIT >> LM_PAGE_BITS)
#define MAPPED_MASK ((UINT32_C(1) << LM_MAPPED_BITS) - 1u)

_Static_assert(LM_POINTER_BITS == LM_Q_POINTER_SIZE,
    "the layout and word tables agree on the pointer field");
_Static_assert(LM_VADDR_LIMIT == (uint32_t)1 << LM_POINTER_BITS,
    "virtual addresses are the pointer field");
_Static_assert(LM_PAGED_LIMIT % LM_PAGE_SIZE == 0,
    "a page lies wholly in the paged space or wholly outside it");
_Static_assert(PAGED_PAGES <= LM_VIRTUAL_PAGES,
    "the paged space lies below LM_MAPPED_BITS");
_Static_assert(LM_PAGED_LIMIT <= LM_WINDOW_BASE &&
    LM_WINDOW_BASE < LM_VADDR_LIMIT, "the gap and windows are ordered");
_Static_assert(LM_DEVICE_M_MEMORY < LM_DEVICE_SLOTS,
    "every window and the M-memory have a device slot");
_Static_assert(LM_STORE_MAX_FRAMES - 1u <= LM_XLATE_FRAME_MASK &&
    LM_DEVICE_SLOTS - 1u <= LM_XLATE_FRAME_MASK,
    "an xlate entry holds every frame and slot");
_Static_assert(LM_PHT_VIRTUAL_PAGE_SIZE == LM_MAPPED_BITS - LM_PAGE_BITS &&
    LM_PHT_VIRTUAL_PAGE_POS + LM_PHT_VIRTUAL_PAGE_SIZE <= 32 &&
    LM_PHT_VIRTUAL_PAGE_WORD < LM_PHT_ENTRY_WORDS,
    "a page hash table entry names an xlate index in one of its words");
_Static_assert(LM_FEF_HALFWORDS_PER_WORD == 2 && LM_FEF_HALFWORD_SIZE == 16,
    "a code fetch selects one of two 16-bit halves");
_Static_assert(LM_TRANSPORT_DATA_TYPE_POS == LM_Q_DATA_TYPE_POS &&
    LM_TRANSPORT_DATA_TYPE_SIZE == LM_Q_DATA_TYPE_SIZE &&
    LM_TRANSPORT_CODES == 1u << LM_Q_DATA_TYPE_SIZE,
    "the transport and word tables agree on the data type");
_Static_assert(LM_PAGED_LIMIT <= (uint32_t)1 << LM_TRANSPORT_INDEX_POS,
    "a word whose map bit the funnel reads has the index's low bit clear, "
    "where replacing that bit and ORing the map bit into it agree");
_Static_assert(LM_MAP_OLDSPACE_META_BIT != LM_MAP_EXTRA_PDL_META_BIT,
    "meta_flag() tells the two map bits apart");
_Static_assert(LM_DIRECT_MAP_BIT == 1, "dispatch() gives a direct address map bit set");
_Static_assert((LM_PHT_ENTRY_WORDS & (LM_PHT_ENTRY_WORDS - 1u)) == 0,
    "a mask that is a multiple of the entry size ANDs a hash to an entry");
_Static_assert(LM_PHT_PROBE_STRIDE == LM_PHT_ENTRY_WORDS,
    "a lookup that starts at an entry visits only whole entries");
_Static_assert(LM_PHT_SWAP_STATUS_WORD < LM_PHT_ENTRY_WORDS &&
    LM_PHT_MAP_STATUS_WORD < LM_PHT_ENTRY_WORDS &&
    LM_PHT_META_BITS_WORD < LM_PHT_ENTRY_WORDS,
    "lookup() reads the status fields inside the entry it found");
_Static_assert(LM_MAP_OLDSPACE_META_BIT >= LM_PHT_META_BITS_POS &&
    LM_MAP_OLDSPACE_META_BIT < LM_PHT_META_BITS_POS + LM_PHT_META_BITS_SIZE &&
    LM_MAP_EXTRA_PDL_META_BIT >= LM_PHT_META_BITS_POS &&
    LM_MAP_EXTRA_PDL_META_BIT < LM_PHT_META_BITS_POS + LM_PHT_META_BITS_SIZE,
    "the map meta bits the typed accesses read are an entry's meta bits, "
    "at their map bit numbers (layout.json region_bits)");
_Static_assert(LM_PHT_FRAME_SIZE + LM_PAGE_BITS <= 32,
    "a frame an entry names has a 32-bit store index");

/* The physical store: past configure()'s reset, only store_word() writes it. */
static lm_q_t store[LM_STORE_MAX_FRAMES * LM_PAGE_SIZE];
static uint32_t store_words;
static uint64_t store_count;

/*
 * The running-word guard (lm/mem.h, lm_mem_guard_fetched_word): the store
 * word the last code fetch read, set by load_word(), and the guarded word,
 * which store_word() refuses to write; NO_WORD for none.
 */
#define NO_WORD UINT32_MAX
static lm_paddr_t fetched_word = NO_WORD;
static lm_paddr_t guarded_word = NO_WORD;

/*
 * Which frames are absent (lm/mem.h, "Absent frames"). Set only by
 * configure(); cleared only by lm_mem_load_frame(), which writes every
 * word of the frame, so a present frame never shows words it was not
 * given.
 */
static bool frame_absent[LM_STORE_MAX_FRAMES];

/*
 * Set by lm_xlate_set(), resolve_paged() and map_flags(); cleared by store_word() and
 * lm_mem_set_page_table().
 */
static lm_xlate_t xlate[LM_VIRTUAL_PAGES];

/*
 * The page hash table, pht_words words from store index pht_first, whose
 * lookups start at hashes ANDed with pht_mask, and the wired size: pages
 * below wired_pages have no table entry.
 */
static lm_paddr_t pht_first;
static uint32_t pht_words;
static uint32_t pht_mask;
static uint32_t wired_pages;

/* No frame: what pht_word() leaves when it met no absent frame. */
#define NO_FRAME UINT32_MAX

/* The table starts at an entry (lm_mem_set_page_table), so no entry
 * spans two frames: an entry's words are all present or all absent. */
_Static_assert(LM_PAGE_SIZE % LM_PHT_ENTRY_WORDS == 0,
    "a frame holds whole page hash table entries");
_Static_assert(LM_DEVICE_READS_MAY_ACT == 0,
    "a zeroed device slot declares reads that may act");
_Static_assert(LM_PHT_MAP_STATUS_SIZE <= 5,
    "every map status selects a bit of LM_PHT_MAP_HALTING");

typedef struct device {
	lm_device_fn_t fn; /* NULL: the default, LM_MEM_NO_DEVICE */
	void *ctx;
	lm_device_reads_t reads;
} device_t;

static device_t devices[LM_DEVICE_SLOTS];

/* Set while a device handler runs: it may make physical accesses only. */
static bool in_device;

/*
 * Whether the last stop while a device handler runs is an absent frame:
 * then the report names that frame, and call_device() passes the stop on
 * if the handler refuses.
 */
static bool device_met_absent;

static lm_mem_report_t report;

/* The installed pager (lm/mem.h, "The pager"); fault NULL: none. */
static lm_mem_pager_t pager;

/* Set while the pager runs: a nested fault stops as without a pager. */
static bool in_pager;

/* Each window's lowest address, indexed by its slot. */
#define WINDOW_BASE(name, lowest, limit) [LM_WINDOW_##name] = (lowest),
static const lm_vaddr_t window_bases[LM_WINDOW_COUNT] = {
	LM_WINDOWS(WINDOW_BASE)
};
#undef WINDOW_BASE

/* Where a resolved virtual address leads. */
typedef struct target {
	bool device;
	uint32_t slot;     /* the device slot, when device */
	lm_vaddr_t vaddr;  /* the address the device handler sees, when device */
	lm_paddr_t paddr;  /* the store index, otherwise */
	bool written;      /* the pager wrote the word: nothing to put */
} target_t;

/* Records a stopped access and returns its status. */
static lm_mem_status_t
stop(lm_mem_status_t status, lm_mem_access_t access, uint32_t address,
    uint32_t detail, lm_q_t word)
{
	device_met_absent = in_device && status == LM_MEM_ABSENT;
	report = (lm_mem_report_t){
		.status = status,
		.access = access,
		.address = address,
		.detail = detail,
		.word = word,
	};
	return status;
}

/* The stop for an access to the absent frame holding pa. */
static lm_mem_status_t
stop_absent(lm_mem_access_t access, uint32_t address, lm_paddr_t pa,
    lm_q_t word)
{
	return stop(LM_MEM_ABSENT, access, address, pa >> LM_PAGE_BITS, word);
}

/*
 * Whether entry, set for page, must come from a page hash table entry
 * naming the page (see the top of the file).
 */
static bool
backed(uint32_t page, lm_xlate_t entry)
{
	uint32_t frame;

	return !lm_wired_frame(page, wired_pages, &frame) &&
	    page < PAGED_PAGES && entry != 0 && (entry & LM_XLATE_DEVICE) == 0;
}

/*
 * The virtual page that page hash table entry `slot` (slot < the declared
 * entries) names at the call (layout.json page_hash_fields); any 16-bit value,
 * since the guest writes the table.
 */
static uint32_t
pht_page(uint32_t slot)
{
	lm_q_t q = store[pht_first + slot * LM_PHT_ENTRY_WORDS +
	    LM_PHT_VIRTUAL_PAGE_WORD];

	return lm_pht_entry_page(q);
}

/*
 * Whether lm_xlate_set() may set entry for page from pht_entry: a backed
 * page's entry comes from a declared table entry that names the page now,
 * any other from none.
 */
static bool
source_ok(uint32_t page, lm_xlate_t entry, uint32_t pht_entry)
{
	if (!backed(page, entry))
		return pht_entry == LM_XLATE_UNHASHED;
	return pht_entry < pht_words / LM_PHT_ENTRY_WORDS &&
	    !frame_absent[(pht_first + pht_entry * LM_PHT_ENTRY_WORDS) >>
	    LM_PAGE_BITS] &&
	    pht_page(pht_entry) == page;
}

/*
 * The declared table's word `index` (below pht_words), for lm_pht_search()
 * and lookup(). A word in an absent frame reads as 0, an invalid entry, so
 * a search that meets one ends there; the first such frame is kept in
 * *ctx (a uint32_t, left as it was when every word read is present) for
 * lookup() to stop on.
 */
static lm_q_t
pht_word(void *ctx, uint32_t index)
{
	lm_paddr_t pa = pht_first + index;
	uint32_t *absent = ctx;

	if (frame_absent[pa >> LM_PAGE_BITS]) {
		if (*absent == NO_FRAME)
			*absent = pa >> LM_PAGE_BITS;
		return 0;
	}
	return store[pa];
}

/* The access permission an entry's map status gives (lm/mem.h, "Resident
 * pages"); LM_XLATE_NONE for a status the fill leaves to the pager. */
static lm_xlate_access_t
map_access(uint32_t map_status)
{
	switch (map_status) {
	case LM_PHT_MAP_READ_ONLY:
	case LM_PHT_MAP_READ_WRITE_FIRST:
		return LM_XLATE_READ_ONLY;
	case LM_PHT_MAP_READ_WRITE:
	case LM_PHT_MAP_PDL_BUFFER:
		return LM_XLATE_READ_WRITE;
	default:
		return LM_XLATE_NONE;
	}
}

/*
 * The xlate entry the guest's tables give paged page `page` (lm/mem.h,
 * "Resident pages"), and in *slot the table entry it comes from
 * (LM_XLATE_UNHASHED for a wired page). Changes nothing: on a stop the
 * status is returned with the report's detail in *detail, and the caller
 * decides whether to record it.
 */
static lm_mem_status_t
lookup(uint32_t page, lm_xlate_t *entry, uint32_t *slot, uint32_t *detail)
{
	uint32_t absent = NO_FRAME;
	const lm_pht_t table = {
		.mask = pht_mask, .limit = pht_words, .word = pht_word,
		.ctx = &absent,
	};
	uint32_t frames = store_words >> LM_PAGE_BITS;
	uint32_t index, probes, frame, map_status, flags = 0;
	lm_q_t swap_word, map_word, frame_word, meta_word;
	lm_xlate_access_t access;
	lm_pht_end_t end;

	*detail = page;
	if (lm_wired_frame(page, wired_pages, &frame)) {
		if (frame >= frames) {
			*detail = frame << LM_PAGE_BITS;
			return LM_MEM_BAD_PADDR;
		}
		*entry = lm_xlate_entry(frame, LM_XLATE_READ_WRITE, 0);
		*slot = LM_XLATE_UNHASHED;
		return LM_MEM_OK;
	}
	if (pht_words == 0)
		return LM_MEM_PAGE_FAULT;
	end = lm_pht_search(&table, page, &index, &probes);
	if (absent != NO_FRAME) {	/* the search ended at a word it lacks */
		*detail = absent;
		return LM_MEM_ABSENT;
	}
	switch (end) {
	case LM_PHT_FOUND:
		break;
	case LM_PHT_ABSENT:
		return LM_MEM_PAGE_FAULT;
	case LM_PHT_NO_HOLE:
	case LM_PHT_PAST_LIMIT:
	default:
		return LM_MEM_BAD_TABLE;
	}
	swap_word = pht_word(&absent, index + LM_PHT_SWAP_STATUS_WORD);
	map_word = pht_word(&absent, index + LM_PHT_MAP_STATUS_WORD);
	frame_word = pht_word(&absent, index + LM_PHT_FRAME_WORD);
	meta_word = pht_word(&absent, index + LM_PHT_META_BITS_WORD);
	/* The search read this entry's valid word from a present frame, and
	 * an entry lies in one frame, so its other words are present too. */
	switch (LM_PHT_FIELD(swap_word, LM_PHT_SWAP_STATUS_POS,
	    LM_PHT_SWAP_STATUS_SIZE)) {
	case LM_PHT_SWAP_NORMAL:
	case LM_PHT_SWAP_WIRED:
		break;
	default:
		return LM_MEM_PAGE_FAULT; /* the pager's status update */
	}
	map_status = LM_PHT_FIELD(map_word, LM_PHT_MAP_STATUS_POS,
	    LM_PHT_MAP_STATUS_SIZE);
	if (((LM_PHT_MAP_HALTING >> map_status) & 1u) != 0)
		return LM_MEM_HALT;	/* the reload's ILLOP */
	access = map_access(map_status);
	if (access == LM_XLATE_NONE)
		return LM_MEM_PAGE_FAULT;
	frame = lm_pht_entry_frame(frame_word);
	if (frame >= frames) {
		*detail = frame << LM_PAGE_BITS;
		return LM_MEM_BAD_PADDR;
	}
	/* The map takes the entry's meta bits whole (map_loads reload). */
	if (((meta_word >> LM_MAP_OLDSPACE_META_BIT) & 1u) == 0)
		flags |= LM_XLATE_OLDSPACE;
	if (((meta_word >> LM_MAP_EXTRA_PDL_META_BIT) & 1u) == 0)
		flags |= LM_XLATE_EXTRA_PDL;
	*entry = lm_xlate_entry(frame, access, flags);
	*slot = index / LM_PHT_ENTRY_WORDS;
	return LM_MEM_OK;
}

/*
 * The single writer of the store. Before a word of the page hash table
 * changes, the backed page its entry names loses its xlate entry.
 */
static lm_mem_status_t
store_word(lm_mem_access_t access, uint32_t address, lm_paddr_t pa,
    lm_q_t word)
{
	uint32_t in_pht = pa - pht_first;

	if (pa >= store_words)
		return stop(LM_MEM_BAD_PADDR, access, address, pa, word);
	if (frame_absent[pa >> LM_PAGE_BITS])
		return stop_absent(access, address, pa, word);
	if (pa == guarded_word)
		return stop(LM_MEM_RUNNING_WORD, access, address, pa, word);
	if (in_pht < pht_words) {
		uint32_t page = pht_page(in_pht / LM_PHT_ENTRY_WORDS);

		if (backed(page, xlate[page]))
			xlate[page] = 0;
	}
	store[pa] = word;
	store_count++;
	return LM_MEM_OK;
}

static lm_mem_status_t
load_word(lm_mem_access_t access, uint32_t address, lm_paddr_t pa,
    lm_q_t *out)
{
	if (pa >= store_words)
		return stop(LM_MEM_BAD_PADDR, access, address, pa, 0);
	if (frame_absent[pa >> LM_PAGE_BITS])
		return stop_absent(access, address, pa, 0);
	if (access == LM_MEM_CODE_FETCH)
		fetched_word = pa;
	*out = store[pa];
	return LM_MEM_OK;
}

/*
 * The slot of the window holding va, which is at least LM_WINDOW_BASE.
 * LM_WINDOWS lists the windows in ascending order (the generator checks).
 */
static uint32_t
window_slot(lm_vaddr_t va)
{
	uint32_t slot = 0;

	for (uint32_t w = 1; w < LM_WINDOW_COUNT; w++) {
		if (va >= window_bases[w])
			slot = w;
	}
	return slot;
}

/*
 * Whether va, below LM_WINDOW_BASE, is a window's 24-bit form; if so,
 * *slot is the window's. The generator checks that each form is its
 * window's addresses with bit LM_MAPPED_BITS clear.
 */
static bool
window_alias(lm_vaddr_t va, uint32_t *slot)
{
#define ALIAS(name, lowest, limit)                 \
	if (va >= (lowest) && va < (limit)) {      \
		*slot = LM_WINDOW_##name;          \
		return true;                       \
	}
	LM_WINDOW_ALIASES(ALIAS)
#undef ALIAS
	return false;
}

/*
 * Routes va, at least LM_PAGED_LIMIT and below LM_VADDR_LIMIT, to a
 * device: a window, by its 25-bit address, whichever form va is; the
 * M-memory words of the A-memory window to the M-memory's slot. False for
 * the gap.
 */
static bool
route_direct(lm_vaddr_t va, target_t *t)
{
	uint32_t slot;

	if (va >= LM_WINDOW_BASE)
		slot = window_slot(va);
	else if (window_alias(va, &slot))
		va |= UINT32_C(1) << LM_MAPPED_BITS;
	else
		return false;
	if (slot == LM_WINDOW_A_MEMORY &&
	    va - window_bases[LM_WINDOW_A_MEMORY] < LM_M_MEMORY_WORDS)
		slot = LM_DEVICE_M_MEMORY;
	*t = (target_t){ .device = true, .slot = slot, .vaddr = va };
	return true;
}

/* Whether a fault goes to the pager rather than stopping the access. */
static bool
pager_takes(lm_mem_status_t status)
{
	return (status == LM_MEM_PAGE_FAULT || status == LM_MEM_WRITE_FAULT) &&
	    pager.fault != NULL && !in_pager;
}

/*
 * Translates paged va for an access (step 1): the xlate entry, filled on
 * a miss by lookup(), and the write permission. A fault the pager takes
 * calls it and translates again (lm/mem.h, "The pager").
 */
static lm_mem_status_t
resolve_paged(lm_mem_access_t access, lm_vaddr_t va, bool write, lm_q_t word,
    target_t *t)
{
	uint32_t page = va >> LM_PAGE_BITS;

	for (uint32_t calls = 0;; calls++) {
		lm_xlate_t e = xlate[page];
		uint32_t slot, frame, detail = page;
		lm_mem_status_t status = LM_MEM_OK;
		lm_mem_fault_t f;
		bool written = false;

		if (e == 0 && (status = lookup(page, &e, &slot, &detail)) ==
		    LM_MEM_OK)
			xlate[page] = e;
		frame = e & LM_XLATE_FRAME_MASK;
		if (status == LM_MEM_OK && write &&
		    ((e & LM_XLATE_ACCESS_MASK) >> LM_XLATE_ACCESS_POS) !=
		    LM_XLATE_READ_WRITE)
			status = LM_MEM_WRITE_FAULT;
		if (status == LM_MEM_OK) {
			if (e & LM_XLATE_DEVICE)
				*t = (target_t){ .device = true, .slot = frame,
				    .vaddr = va };
			else
				*t = (target_t){ .paddr = (frame << LM_PAGE_BITS) |
				    (va & FRAME_OFFSET_MASK) };
			return LM_MEM_OK;
		}
		if (!pager_takes(status))
			return stop(status, access, va, detail, word);
		if (calls == LM_MEM_PAGER_CALLS)
			return stop(LM_MEM_BAD_TABLE, access, va, page, word);
		f = (lm_mem_fault_t){
			.page = page, .vaddr = va, .write = write,
			.read_only = status == LM_MEM_WRITE_FAULT,
			.paddr = (frame << LM_PAGE_BITS) | (va & FRAME_OFFSET_MASK),
			.word = word,
		};
		in_pager = true;
		status = pager.fault(pager.ctx, &f, &written);
		in_pager = false;
		if (status != LM_MEM_OK)
			return status;	/* the pager recorded the stop */
		if (written) {
			*t = (target_t){ .written = true, .paddr = f.paddr };
			return LM_MEM_OK;
		}
	}
}

/* Routes va and, in the paged space, translates it (step 1). */
static lm_mem_status_t
resolve(lm_mem_access_t access, lm_vaddr_t va, bool write, lm_q_t word,
    target_t *t)
{
	if (in_device)
		return stop(LM_MEM_UNSUPPORTED, access, va, 0, word);
	if (va >= LM_VADDR_LIMIT)
		return stop(LM_MEM_BAD_VADDR, access, va, 0, word);
	if (va >= LM_PAGED_LIMIT) {
		if (!route_direct(va, t))
			return stop(LM_MEM_GAP, access, va, 0, word);
		return LM_MEM_OK;
	}
	return resolve_paged(access, va, write, word, t);
}

static lm_mem_status_t
call_device(lm_mem_access_t access, lm_vaddr_t va, const target_t *t,
    lm_device_op_t op, lm_q_t *word)
{
	const device_t *d = &devices[t->slot];
	lm_q_t given = *word;
	bool done;

	if (d->fn == NULL)
		return stop(LM_MEM_NO_DEVICE, access, va, t->slot, given);
	in_device = true;
	device_met_absent = false;
	done = d->fn(d->ctx, op, t->vaddr, word);
	in_device = false;
	if (!done && device_met_absent)
		return LM_MEM_ABSENT; /* the report names the frame */
	if (!done)
		return stop(LM_MEM_DEVICE_ERROR, access, va, t->slot, given);
	return LM_MEM_OK;
}

/* Reads the word a resolved target names (step 2). */
static lm_mem_status_t
load(lm_mem_access_t access, lm_vaddr_t va, const target_t *t, lm_q_t *out)
{
	if (t->device) {
		lm_q_t word = 0;
		lm_mem_status_t status =
		    call_device(access, va, t, LM_DEVICE_READ, &word);

		if (status == LM_MEM_OK)
			*out = word;
		return status;
	}
	return load_word(access, va, t->paddr, out);
}

/* Writes word where a resolved target names (step 2). */
static lm_mem_status_t
put(lm_mem_access_t access, lm_vaddr_t va, const target_t *t, lm_q_t word)
{
	if (t->written)
		return LM_MEM_OK;	/* the pager wrote it (lm/mem.h) */
	if (t->device)
		return call_device(access, va, t, LM_DEVICE_WRITE, &word);
	return store_word(access, va, t->paddr, word);
}

static lm_mem_status_t
read_word(lm_mem_access_t access, lm_vaddr_t va, lm_q_t *out)
{
	target_t t;
	lm_mem_status_t status = resolve(access, va, false, 0, &t);

	if (status != LM_MEM_OK)
		return status;
	return load(access, va, &t, out);
}

/*
 * Typed accesses (mem.h, "Typed accesses"). Each word a typed access
 * reads goes through dispatch(), which picks the access kind's table entry
 * for it, and follow() acts on the entry: it ends the access, moves it to
 * the address a forwarding word names, or stops it with stop_on().
 */

/* Records a stop on the typed word q at va, dispatched on by kind. */
static lm_mem_status_t
stop_word(lm_mem_status_t status, lm_mem_access_t access, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t q, const char *name, bool unverified)
{
	stop(status, access, va, lm_q_data_type(q), q);
	report.kind = kind;
	report.name = name;
	report.unverified = unverified;
	return status;
}

/* Whether two of the table's names, each possibly NULL, are the same. */
static bool
same_name(const char *a, const char *b)
{
	if (a == NULL || b == NULL)
		return a == b;
	while (*a != '\0' && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/*
 * The xlate flags of paged page `page` for a typed word's map bit: its
 * entry's, filled on a miss by lookup(); for a page the fill leaves to
 * the pager, the pager's map_bits, which changes no table
 * (docs/microcode-notes/pager-contract.md section 13). A stop is recorded as an
 * access's.
 */
static lm_mem_status_t
map_flags(lm_mem_access_t access, lm_vaddr_t va, uint32_t page, lm_q_t word,
    lm_xlate_t *flags)
{
	lm_xlate_t e = xlate[page];
	uint32_t slot, detail = page, bits = 0;
	lm_mem_status_t status;

	if (e == 0) {
		status = lookup(page, &e, &slot, &detail);
		if (status == LM_MEM_PAGE_FAULT && pager_takes(status)) {
			in_pager = true;
			status = pager.map_bits(pager.ctx, page, &bits);
			in_pager = false;
			if (status == LM_MEM_OK)
				*flags = bits & (LM_XLATE_OLDSPACE | LM_XLATE_EXTRA_PDL);
			return status;
		}
		if (status != LM_MEM_OK)
			return stop(status, access, va, detail, word);
		xlate[page] = e;
	}
	*flags = e & LM_XLATE_FLAGS;
	return LM_MEM_OK;
}

/* The xlate flag that clears map meta bit `bit`. */
static uint32_t
meta_flag(uint32_t bit)
{
	return bit == LM_MAP_OLDSPACE_META_BIT ? LM_XLATE_OLDSPACE :
	    LM_XLATE_EXTRA_PDL;
}

/*
 * The entry of `kind` for word q, found at (or, for the write test, to be
 * stored at) va. The map bit is read only when the entries for map bit
 * clear and set differ in outcome, so a word whose outcome the map bit
 * does not decide never faults on the page it points to.
 */
static lm_mem_status_t
dispatch(lm_mem_access_t access, lm_vaddr_t va, lm_access_kind_t kind,
    lm_q_t q, const lm_transport_entry_t **out)
{
	const lm_transport_entry_t *clear =
	    &lm_transport_actions[kind][lm_q_data_type(q) * 2];
	const lm_transport_entry_t *set = clear + 1;
	lm_vaddr_t to = lm_vaddr_of(q);
	lm_xlate_t e = 0;
	lm_mem_status_t status;

	if (clear->action == set->action && same_name(clear->error, set->error)) {
		*out = set;
		return LM_MEM_OK;
	}
	if (to >= LM_PAGED_LIMIT) {
		/* A direct address: one whose 24-bit form is at or above
		 * the lowest direct address (transport.json direct_addresses).
		 * A gap address above bit 24 shares its map entry with an
		 * ordinary page, so its map bit depends on the map's history. */
		if ((to & MAPPED_MASK) < LM_PAGED_LIMIT)
			return stop_word(LM_MEM_UNSUPPORTED, access, va, kind, q,
			    "map bit of a gap address", false);
		*out = set;
		return LM_MEM_OK;
	}
	status = map_flags(access, va, to >> LM_PAGE_BITS, q, &e);
	if (status != LM_MEM_OK) {
		report.kind = kind;	/* every stop of the map-bit lookup */
		return status;
	}
	*out = (e & meta_flag(lm_access_kinds[kind].map_bit)) ? clear : set;
	return LM_MEM_OK;
}

/* Stops the access on an entry whose outcome neither returns nor forwards. */
static lm_mem_status_t
stop_on(lm_mem_access_t access, lm_vaddr_t va, lm_access_kind_t kind,
    lm_q_t q, const lm_transport_entry_t *e)
{
	lm_mem_status_t status = LM_MEM_UNSUPPORTED;
	const char *name = e->handler;

	switch ((lm_transport_action_t)e->action) {
	case LM_ACTION_TRANSPORT:
		status = LM_MEM_NEEDS_TRANSPORT;
		break;
	case LM_ACTION_TRAP:
		status = LM_MEM_TRAP;
		name = e->error;
		break;
	case LM_ACTION_ILLEGAL:
		status = LM_MEM_HALT;
		break;
	case LM_ACTION_SELF_REFERENCE:
	case LM_ACTION_EXTRA_PDL_CHECK:
	case LM_ACTION_STACK_CLOSURE_CHECK:
		status = LM_MEM_UNIMPLEMENTED;
		break;
	case LM_ACTION_RETURN:
	case LM_ACTION_FORWARD_EXTERNAL_VALUE_CELL:
	case LM_ACTION_FORWARD_ONE_Q:
	case LM_ACTION_FORWARD_HEADER:
	case LM_ACTION_FORWARD_BODY:
		/* Not stops: follow() acts on them, and the write test has none
		 * of the forwards (tools/gen-transport-table checks). */
		name = "outcome not a stop";
		break;
	}
	return stop_word(status, access, va, kind, q, name, e->unverified);
}

/*
 * The write test on `word`, to be stored at va (lm/mem.h, "The extra-PDL
 * barrier"): LM_MEM_OK when the outcome is a plain return, or the
 * extra-PDL check and the caller has a barrier to run it (*check set); any other
 * outcome stops before the write.
 */
static lm_mem_status_t
write_test(lm_mem_access_t access, lm_vaddr_t va, lm_q_t word,
    bool barrier, bool *check)
{
	const lm_transport_entry_t *test;
	lm_mem_status_t status = dispatch(access, va, LM_KIND_GC_WRITE_TEST,
	    word, &test);

	*check = false;
	if (status != LM_MEM_OK || test->action == LM_ACTION_RETURN)
		return status;
	if (test->action == LM_ACTION_EXTRA_PDL_CHECK && barrier) {
		*check = true;
		return LM_MEM_OK;
	}
	return stop_on(access, va, LM_KIND_GC_WRITE_TEST, word, test);
}

/*
 * Whether the resolved destination va is itself extra PDL (the second
 * half of rule 2): its page's extra-PDL flag. A device has none.
 */
static bool
extra_pdl_destination(lm_vaddr_t va, const target_t *t)
{
	return !t->device && va < LM_PAGED_LIMIT &&
	    (xlate[va >> LM_PAGE_BITS] & LM_XLATE_EXTRA_PDL) != 0;
}

/*
 * Stores a tested write's word, then runs `barrier` on it unless the
 * destination is extra PDL; NULL runs nothing. The flag is read before
 * the store, which may drop the page's translation (a page table word).
 */
static lm_mem_status_t
put_tested(lm_mem_access_t access, lm_vaddr_t va, const target_t *t,
    lm_q_t word, const lm_mem_barrier_t *barrier)
{
	bool run = barrier != NULL && !t->device &&
	    !extra_pdl_destination(va, t);
	lm_mem_status_t status = put(access, va, t, word);

	if (status != LM_MEM_OK || !run || barrier->fn(barrier->ctx, va, word))
		return status;
	return stop(LM_MEM_BARRIER, access, va, 0, word);
}

/*
 * Reads the word at va for a typed access. A typed write stops at a device
 * on its way unless the device's reads are declared pure: another device's
 * read can have side effects, and the write has not yet decided to happen.
 */
static lm_mem_status_t
read_cell(lm_mem_access_t access, lm_vaddr_t va, lm_q_t *out)
{
	target_t t;
	lm_mem_status_t status = resolve(access, va, false, 0, &t);

	if (status != LM_MEM_OK)
		return status;
	if (t.device && access == LM_MEM_TYPED_WRITE &&
	    devices[t.slot].fn != NULL &&
	    devices[t.slot].reads != LM_DEVICE_READS_PURE)
		return stop(LM_MEM_UNSUPPORTED, access, va, t.slot, 0);
	return load(access, va, &t, out);
}

/*
 * Where the body-forward q at va, dispatched to entry e, leads
 * (transport.json forward_addresses, `through_header`): its pointer names
 * its object's old header, wherever that is, which must hold a
 * header-forward, and the word keeps its offset from the old header. The
 * sum is taken modulo 2^LM_POINTER_BITS, as the microcode keeps the
 * pointer field of the 32-bit result. Any other word at the header halts
 * the microcode (ILLOP): LM_MEM_HALT on the header word, named by e's
 * handler.
 */
static lm_mem_status_t
body_forward(lm_mem_access_t access, lm_vaddr_t va, lm_access_kind_t kind,
    const lm_transport_entry_t *e, lm_q_t q, lm_vaddr_t *next)
{
	lm_vaddr_t header = lm_vaddr_of(q);
	lm_q_t h;
	lm_mem_status_t status = read_cell(access, header, &h);

	if (status != LM_MEM_OK)
		return status;
	if (lm_q_data_type(h) != LM_DTP_HEADER_FORWARD)
		return stop_word(LM_MEM_HALT, access, header, kind, h,
		    e->handler, e->unverified);
	*next = (lm_vaddr_of(h) + va - header) & (LM_VADDR_LIMIT - 1u);
	return LM_MEM_OK;
}

/* The address the forwarding word q at va, dispatched to entry e, leads to. */
static lm_mem_status_t
forward_address(lm_mem_access_t access, lm_vaddr_t va, lm_access_kind_t kind,
    const lm_transport_entry_t *e, lm_q_t q, lm_vaddr_t *next)
{
	switch ((lm_forward_address_t)lm_forward_addresses[e->action]) {
	case LM_FORWARD_POINTER:
		*next = lm_vaddr_of(q);
		return LM_MEM_OK;
	case LM_FORWARD_THROUGH_HEADER:
		return body_forward(access, va, kind, e, q, next);
	case LM_FORWARD_NONE:
		break;
	}
	/* Not reached: the generator gives every forward an address rule. */
	return stop_word(LM_MEM_UNSUPPORTED, access, va, kind, q,
	    "forward without an address rule", e->unverified);
}

/*
 * Runs kind's outcomes from the word at *va: on LM_MEM_OK, *va and *q are
 * the address and word the access ends on.
 */
static lm_mem_status_t
follow(lm_mem_access_t access, lm_access_kind_t kind, lm_vaddr_t *va,
    lm_q_t *q)
{
	lm_vaddr_t at = *va;

	for (uint32_t forwards = 0;; forwards++) {
		const lm_transport_entry_t *e;
		lm_vaddr_t next = 0;
		lm_q_t word;
		lm_mem_status_t status = read_cell(access, at, &word);

		if (status == LM_MEM_OK)
			status = dispatch(access, at, kind, word, &e);
		if (status != LM_MEM_OK)
			return status;
		switch ((lm_transport_action_t)e->action) {
		case LM_ACTION_RETURN:
			*va = at;
			*q = word;
			return LM_MEM_OK;
		case LM_ACTION_FORWARD_EXTERNAL_VALUE_CELL:
		case LM_ACTION_FORWARD_ONE_Q:
		case LM_ACTION_FORWARD_HEADER:
		case LM_ACTION_FORWARD_BODY:
			status = forward_address(access, at, kind, e, word, &next);
			if (status != LM_MEM_OK)
				return status;
			break;
		case LM_ACTION_TRANSPORT:
		case LM_ACTION_TRAP:
		case LM_ACTION_ILLEGAL:
		case LM_ACTION_SELF_REFERENCE:
		case LM_ACTION_EXTRA_PDL_CHECK:
		case LM_ACTION_STACK_CLOSURE_CHECK:
			return stop_on(access, at, kind, word, e);
		}
		if (forwards == LM_MEM_MAX_FORWARDS)
			return stop_word(LM_MEM_FORWARD_LIMIT, access, at, kind,
			    word, e->handler, e->unverified);
		at = next;
	}
}

/* Whether kind is a read access kind, as a typed read or write names. */
static bool
read_kind(lm_access_kind_t kind)
{
	return (uint32_t)kind < LM_ACCESS_KIND_COUNT &&
	    !lm_access_kinds[kind].written;
}

const char *
lm_mem_strerror(lm_mem_status_t status)
{
	switch (status) {
	case LM_MEM_OK: return "ok";
	case LM_MEM_PAGE_FAULT: return "page fault: no translation";
	case LM_MEM_WRITE_FAULT: return "write fault: page is read-only";
	case LM_MEM_GAP: return "address between the paged space and the windows";
	case LM_MEM_BAD_VADDR: return "virtual address outside the pointer field";
	case LM_MEM_BAD_PADDR: return "physical address outside the store";
	case LM_MEM_ABSENT: return "frame absent from a partial store";
	case LM_MEM_NO_DEVICE: return "no device handler";
	case LM_MEM_DEVICE_ERROR: return "device handler refused the access";
	case LM_MEM_CODE_BOUND: return "code fetch outside the FEF";
	case LM_MEM_NEEDS_TRANSPORT: return "pointer to old space needs transport";
	case LM_MEM_TRAP: return "access kind traps on the word";
	case LM_MEM_HALT: return "the microcode halts on the word or entry";
	case LM_MEM_FORWARD_LIMIT: return "too many forwarding words";
	case LM_MEM_UNIMPLEMENTED: return "outcome needs state the tables lack";
	case LM_MEM_UNSUPPORTED: return "access not defined by the funnel";
	case LM_MEM_BAD_ARGUMENT: return "argument out of range";
	case LM_MEM_BAD_TABLE: return "page hash table lookup does not end";
	case LM_MEM_RUNNING_WORD: return "store into the word the running instruction came from";
	case LM_MEM_BARRIER:      return "the extra-PDL barrier stopped after the store";
	}
	return "unknown memory status";
}

const lm_mem_report_t *
lm_mem_report(void)
{
	return &report;
}

/* lm_mem_init() and lm_mem_init_partial(): every frame absent or none. */
static lm_mem_status_t
configure(uint32_t frames, bool absent)
{
	if (frames == 0 || frames > LM_STORE_MAX_FRAMES ||
	    (frames & (frames - 1u)) != 0)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, frames, 0);

	store_words = frames * LM_PAGE_SIZE;
	for (uint32_t i = 0; i < store_words; i++)
		store[i] = 0;
	for (uint32_t i = 0; i < LM_STORE_MAX_FRAMES; i++)
		frame_absent[i] = absent && i < frames;
	for (uint32_t i = 0; i < LM_VIRTUAL_PAGES; i++)
		xlate[i] = 0;
	pht_first = 0;
	pht_words = 0;
	pht_mask = 0;
	wired_pages = 0;
	for (uint32_t i = 0; i < LM_DEVICE_SLOTS; i++)
		devices[i] = (device_t){ NULL, NULL, LM_DEVICE_READS_MAY_ACT };
	store_count = 0;
	fetched_word = NO_WORD;
	guarded_word = NO_WORD;
	in_device = false;
	device_met_absent = false;
	pager = (lm_mem_pager_t){ 0 };
	in_pager = false;
	report = (lm_mem_report_t){ 0 };
	return LM_MEM_OK;
}

lm_mem_status_t
lm_mem_init(uint32_t frames)
{
	return configure(frames, false);
}

lm_mem_status_t
lm_mem_init_partial(uint32_t frames)
{
	return configure(frames, true);
}

lm_mem_status_t
lm_mem_load_frame(uint32_t frame, const lm_q_t words[LM_PAGE_SIZE])
{
	lm_paddr_t base;

	if (frame >= store_words >> LM_PAGE_BITS)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, frame, 0);
	base = frame << LM_PAGE_BITS;
	frame_absent[frame] = false;
	for (uint32_t i = 0; i < LM_PAGE_SIZE; i++) {
		lm_mem_status_t status = store_word(LM_MEM_PHYS_WRITE, base + i,
		    base + i, words[i]);

		if (status != LM_MEM_OK)
			return status;
	}
	return LM_MEM_OK;
}

uint32_t
lm_mem_store_words(void)
{
	return store_words;
}

uint64_t
lm_mem_store_count(void)
{
	return store_count;
}

lm_mem_status_t
lm_mem_set_page_table(lm_paddr_t first, uint32_t entries, uint32_t mask,
    uint32_t wired)
{
	if (wired > PAGED_PAGES)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, first, wired, 0);
	if (mask % LM_PHT_ENTRY_WORDS != 0)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, first, mask, 0);
	if (first % LM_PHT_ENTRY_WORDS != 0)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, first, first, 0);
	if (entries > store_words / LM_PHT_ENTRY_WORDS ||
	    first > store_words - entries * LM_PHT_ENTRY_WORDS)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, first, entries, 0);
	for (uint32_t page = 0; page < PAGED_PAGES; page++) {
		if ((xlate[page] & LM_XLATE_DEVICE) == 0)
			xlate[page] = 0;
	}
	pht_first = first;
	pht_words = entries * LM_PHT_ENTRY_WORDS;
	pht_mask = mask;
	wired_pages = wired;
	return LM_MEM_OK;
}

lm_mem_status_t
lm_mem_peek(lm_vaddr_t va, lm_q_t *out)
{
	target_t t;
	lm_xlate_t e;
	lm_paddr_t pa;
	uint32_t slot, detail;
	lm_mem_status_t status;

	if (va >= LM_VADDR_LIMIT)
		return LM_MEM_BAD_VADDR;
	if (va >= LM_PAGED_LIMIT)
		return route_direct(va, &t) ? LM_MEM_UNSUPPORTED : LM_MEM_GAP;
	e = xlate[va >> LM_PAGE_BITS];
	if (e == 0 && (status = lookup(va >> LM_PAGE_BITS, &e, &slot,
	    &detail)) != LM_MEM_OK)
		return status;
	if (e & LM_XLATE_DEVICE)
		return LM_MEM_UNSUPPORTED;
	pa = ((e & LM_XLATE_FRAME_MASK) << LM_PAGE_BITS) | (va & FRAME_OFFSET_MASK);
	if (pa >= store_words)
		return LM_MEM_BAD_PADDR;
	if (frame_absent[pa >> LM_PAGE_BITS])
		return LM_MEM_ABSENT;
	*out = store[pa];
	return LM_MEM_OK;
}

lm_mem_status_t
lm_xlate_set(uint32_t page, lm_xlate_t entry, uint32_t pht_entry)
{
	uint32_t perm = (entry & LM_XLATE_ACCESS_MASK) >> LM_XLATE_ACCESS_POS;
	uint32_t frame = entry & LM_XLATE_FRAME_MASK;
	uint32_t known = LM_XLATE_FRAME_MASK | LM_XLATE_ACCESS_MASK |
	    LM_XLATE_FLAGS;
	uint32_t limit = (entry & LM_XLATE_DEVICE) ? LM_DEVICE_SLOTS :
	    store_words >> LM_PAGE_BITS;
	bool ok;

	if (perm == LM_XLATE_NONE)
		ok = entry == 0;
	else
		ok = perm <= LM_XLATE_READ_WRITE && (entry & ~known) == 0 &&
		    frame < limit;
	if (!ok || page >= PAGED_PAGES || !source_ok(page, entry, pht_entry))
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, page, entry, 0);
	xlate[page] = entry;
	return LM_MEM_OK;
}

lm_mem_status_t
lm_mem_set_device(uint32_t slot, lm_device_fn_t fn, void *ctx,
    lm_device_reads_t reads)
{
	if (slot >= LM_DEVICE_SLOTS || (reads != LM_DEVICE_READS_MAY_ACT &&
	    reads != LM_DEVICE_READS_PURE))
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, slot, 0);
	devices[slot] = fn == NULL ?
	    (device_t){ NULL, NULL, LM_DEVICE_READS_MAY_ACT } :
	    (device_t){ fn, ctx, reads };
	return LM_MEM_OK;
}

lm_mem_status_t
lm_mem_read(lm_vaddr_t va, lm_q_t *out)
{
	return read_word(LM_MEM_RAW_READ, va, out);
}

lm_mem_status_t
lm_mem_write(lm_vaddr_t va, lm_q_t word)
{
	target_t t;
	lm_mem_status_t status = resolve(LM_MEM_RAW_WRITE, va, true, word, &t);

	if (status != LM_MEM_OK)
		return status;
	return put(LM_MEM_RAW_WRITE, va, &t, word);
}

lm_mem_status_t
lm_mem_write_tested(lm_vaddr_t va, lm_q_t word,
    const lm_mem_barrier_t *barrier)
{
	bool check;
	target_t t;
	lm_mem_status_t status = write_test(LM_MEM_RAW_WRITE, va, word,
	    barrier != NULL, &check);

	if (status == LM_MEM_OK)
		status = resolve(LM_MEM_RAW_WRITE, va, true, word, &t);
	if (status != LM_MEM_OK)
		return status;
	return put_tested(LM_MEM_RAW_WRITE, va, &t, word,
	    check ? barrier : NULL);
}

lm_mem_status_t
lm_mem_write_test(lm_vaddr_t va, lm_q_t word, bool *check)
{
	target_t t;
	bool needed;
	lm_mem_status_t status = write_test(LM_MEM_RAW_WRITE, va, word, true,
	    &needed);

	if (status == LM_MEM_OK && needed)
		status = resolve(LM_MEM_RAW_WRITE, va, false, word, &t);
	if (status != LM_MEM_OK)
		return status;
	*check = needed && !t.device && !extra_pdl_destination(va, &t);
	return LM_MEM_OK;
}

lm_mem_status_t
lm_mem_read_typed(lm_vaddr_t va, lm_access_kind_t kind, lm_q_t *out,
    lm_vaddr_t *where)
{
	lm_q_t q;
	lm_mem_status_t status;

	if (!read_kind(kind))
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_TYPED_READ, va,
		    (uint32_t)kind, 0);
	status = follow(LM_MEM_TYPED_READ, kind, &va, &q);
	if (status != LM_MEM_OK)
		return status;
	*out = q;
	if (where != NULL)
		*where = va;
	return status;
}

lm_mem_status_t
lm_mem_write_typed(lm_vaddr_t va, lm_access_kind_t kind, lm_q_t word,
    const lm_mem_barrier_t *barrier)
{
	bool check = false;
	target_t t;
	lm_q_t dest = 0;
	lm_mem_status_t status;

	if (!read_kind(kind))
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_TYPED_WRITE, va,
		    (uint32_t)kind, word);
	status = follow(LM_MEM_TYPED_WRITE, kind, &va, &dest);
	if (status == LM_MEM_OK)
		status = write_test(LM_MEM_TYPED_WRITE, va, word,
		    barrier != NULL, &check);
	word = lm_q_with_cdr_code(word, lm_q_cdr_code(dest));
	if (status == LM_MEM_OK)
		status = resolve(LM_MEM_TYPED_WRITE, va, true, word, &t);
	if (status != LM_MEM_OK)
		return status;
	return put_tested(LM_MEM_TYPED_WRITE, va, &t, word,
	    check ? barrier : NULL);
}

lm_mem_status_t
lm_mem_fetch_code(lm_vaddr_t fef, uint32_t pc, uint32_t limit_pc,
    uint16_t *out)
{
	uint64_t va = (uint64_t)fef + pc / LM_FEF_HALFWORDS_PER_WORD;
	lm_q_t q;
	lm_mem_status_t status;

	fetched_word = NO_WORD;
	if (pc >= limit_pc)
		return stop(LM_MEM_CODE_BOUND, LM_MEM_CODE_FETCH, fef, pc, 0);
	if (va >= LM_VADDR_LIMIT)
		return stop(LM_MEM_BAD_VADDR, LM_MEM_CODE_FETCH, fef, pc, 0);
	status = read_word(LM_MEM_CODE_FETCH, (lm_vaddr_t)va, &q);
	if (status != LM_MEM_OK)
		return status;
	*out = (uint16_t)(q >> (pc % LM_FEF_HALFWORDS_PER_WORD == 0 ? LM_FEF_EVEN_PC_POS :
	    LM_FEF_ODD_PC_POS));
	return LM_MEM_OK;
}

void
lm_mem_guard_fetched_word(bool on)
{
	guarded_word = on ? fetched_word : NO_WORD;
}

lm_mem_status_t
lm_mem_read_phys(lm_paddr_t pa, lm_q_t *out)
{
	return load_word(LM_MEM_PHYS_READ, pa, pa, out);
}

lm_mem_status_t
lm_mem_write_phys(lm_paddr_t pa, lm_q_t word)
{
	return store_word(LM_MEM_PHYS_WRITE, pa, pa, word);
}

void
lm_mem_set_pager(const lm_mem_pager_t *p)
{
	pager = p == NULL || p->fault == NULL || p->map_bits == NULL ?
	    (lm_mem_pager_t){ 0 } : *p;
}

lm_mem_status_t
lm_mem_stop_pager(lm_mem_status_t status, uint32_t address, uint32_t page,
    const char *name)
{
	stop(status, LM_MEM_PAGER, address, page, 0);
	report.name = name;
	return status;
}

lm_mem_page_table_t
lm_mem_page_table(void)
{
	return (lm_mem_page_table_t){
		.first = pht_first, .words = pht_words, .mask = pht_mask,
		.wired = wired_pages,
	};
}

lm_xlate_t
lm_xlate_get(uint32_t page)
{
	return page < PAGED_PAGES ? xlate[page] : 0;
}
