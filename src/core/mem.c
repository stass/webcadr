/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Guest memory and the access funnel (include/lm/mem.h).
 *
 * Every access takes the same steps, each relying only on the ones before:
 *   1. resolve(): route the virtual address (window, gap or paged space)
 *      and, in the paged space, look up xlate and check the permission;
 *      the result is a target, a physical address or a device slot;
 *   2. load() or put() on the target: a device call, or load_word() or
 *      store_word(), which bounds-check the physical address themselves.
 * Physical accesses enter at step 2. store_word() is the only code that
 * writes `store`, and `store` is visible nowhere else.
 */

#include <stddef.h>
#include <stdint.h>

#include "lm/mem.h"

#define FRAME_OFFSET_MASK (LM_PAGE_SIZE - 1u)
#define PAGED_PAGES (LM_PAGED_LIMIT >> LM_PAGE_BITS)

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
_Static_assert(LM_WINDOW_COUNT <= LM_DEVICE_SLOTS,
    "every window has a device slot");
_Static_assert(LM_STORE_MAX_FRAMES - 1u <= LM_XLATE_FRAME_MASK &&
    LM_DEVICE_SLOTS - 1u <= LM_XLATE_FRAME_MASK,
    "an xlate entry holds every frame and slot");
_Static_assert(LM_FEF_HALFWORDS_PER_WORD == 2 && LM_FEF_HALFWORD_SIZE == 16,
    "a code fetch selects one of two 16-bit halves");

/* The physical store: its words are written only by store_word(). */
static lm_q_t store[LM_STORE_MAX_FRAMES * LM_PAGE_SIZE];
static uint32_t store_words;
static uint64_t store_count;

static lm_xlate_t xlate[LM_VIRTUAL_PAGES];

typedef struct device {
	lm_device_fn_t fn; /* NULL: the default, LM_MEM_NO_DEVICE */
	void *ctx;
} device_t;

static device_t devices[LM_DEVICE_SLOTS];

/* Set while a device handler runs: it may make physical accesses only. */
static bool in_device;

static lm_mem_report_t report;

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
	lm_paddr_t paddr;  /* the store index, otherwise */
} target_t;

/* Records a stopped access and returns its status. */
static lm_mem_status_t
stop(lm_mem_status_t status, lm_mem_access_t access, uint32_t address,
    uint32_t detail, lm_q_t word)
{
	report = (lm_mem_report_t){
		.status = status,
		.access = access,
		.address = address,
		.detail = detail,
		.word = word,
	};
	return status;
}

/* The single writer of the store. */
static lm_mem_status_t
store_word(lm_mem_access_t access, uint32_t address, lm_paddr_t pa,
    lm_q_t word)
{
	if (pa >= store_words)
		return stop(LM_MEM_BAD_PADDR, access, address, pa, word);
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

/* Routes va and, in the paged space, translates it (step 1). */
static lm_mem_status_t
resolve(lm_mem_access_t access, lm_vaddr_t va, bool write, lm_q_t word,
    target_t *t)
{
	if (in_device)
		return stop(LM_MEM_UNSUPPORTED, access, va, 0, word);
	if (va >= LM_VADDR_LIMIT)
		return stop(LM_MEM_BAD_VADDR, access, va, 0, word);
	if (va >= LM_WINDOW_BASE) {
		*t = (target_t){ .device = true, .slot = window_slot(va) };
		return LM_MEM_OK;
	}
	if (va >= LM_PAGED_LIMIT)
		return stop(LM_MEM_GAP, access, va, 0, word);

	uint32_t page = va >> LM_PAGE_BITS;
	lm_xlate_t e = xlate[page];
	uint32_t perm = (e & LM_XLATE_ACCESS_MASK) >> LM_XLATE_ACCESS_POS;
	uint32_t frame = e & LM_XLATE_FRAME_MASK;

	if (perm == LM_XLATE_NONE)
		return stop(LM_MEM_PAGE_FAULT, access, va, page, word);
	if (write && perm != LM_XLATE_READ_WRITE)
		return stop(LM_MEM_WRITE_FAULT, access, va, page, word);
	if (e & LM_XLATE_DEVICE)
		*t = (target_t){ .device = true, .slot = frame };
	else
		*t = (target_t){ .paddr = (frame << LM_PAGE_BITS) |
		    (va & FRAME_OFFSET_MASK) };
	return LM_MEM_OK;
}

static lm_mem_status_t
call_device(lm_mem_access_t access, lm_vaddr_t va, uint32_t slot,
    lm_device_op_t op, lm_q_t *word)
{
	const device_t *d = &devices[slot];
	lm_q_t given = *word;
	bool done;

	if (d->fn == NULL)
		return stop(LM_MEM_NO_DEVICE, access, va, slot, given);
	in_device = true;
	done = d->fn(d->ctx, op, va, word);
	in_device = false;
	if (!done)
		return stop(LM_MEM_DEVICE_ERROR, access, va, slot, given);
	return LM_MEM_OK;
}

/* Reads the word a resolved target names (step 2). */
static lm_mem_status_t
load(lm_mem_access_t access, lm_vaddr_t va, const target_t *t, lm_q_t *out)
{
	if (t->device) {
		lm_q_t word = 0;
		lm_mem_status_t status =
		    call_device(access, va, t->slot, LM_DEVICE_READ, &word);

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
	if (t->device)
		return call_device(access, va, t->slot, LM_DEVICE_WRITE, &word);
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
 * Whether a typed access may use q as it is. The word table defines the
 * meaning of one data type only, DTP-FIX (word.json `fixnum`); every
 * other type waits for the transport contract (mem.h, "Typed accesses").
 */
static lm_mem_status_t
check_typed(lm_mem_access_t access, lm_vaddr_t va, lm_q_t q)
{
	uint32_t type = lm_q_data_type(q);

	if (!lm_data_type_is_defined(type))
		return stop(LM_MEM_BAD_DATA_TYPE, access, va, type, q);
	if (type != LM_DTP_FIX)
		return stop(LM_MEM_NEEDS_TRANSPORT, access, va, type, q);
	return LM_MEM_OK;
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
	case LM_MEM_NO_DEVICE: return "no device handler";
	case LM_MEM_DEVICE_ERROR: return "device handler refused the access";
	case LM_MEM_CODE_BOUND: return "code fetch outside the FEF";
	case LM_MEM_BAD_DATA_TYPE: return "data type not in the word table";
	case LM_MEM_NEEDS_TRANSPORT: return "word needs transport";
	case LM_MEM_UNSUPPORTED: return "access not defined by the funnel";
	case LM_MEM_BAD_ARGUMENT: return "argument out of range";
	}
	return "unknown memory status";
}

const lm_mem_report_t *
lm_mem_report(void)
{
	return &report;
}

lm_mem_status_t
lm_mem_init(uint32_t frames)
{
	if (frames == 0 || frames > LM_STORE_MAX_FRAMES ||
	    (frames & (frames - 1u)) != 0)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, frames, 0);

	store_words = frames * LM_PAGE_SIZE;
	for (uint32_t i = 0; i < store_words; i++)
		store[i] = 0;
	for (uint32_t i = 0; i < LM_VIRTUAL_PAGES; i++)
		xlate[i] = 0;
	for (uint32_t i = 0; i < LM_DEVICE_SLOTS; i++)
		devices[i] = (device_t){ NULL, NULL };
	store_count = 0;
	in_device = false;
	report = (lm_mem_report_t){ 0 };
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
lm_xlate_set(uint32_t page, lm_xlate_t entry)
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
	if (page >= PAGED_PAGES || !ok)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, page, entry, 0);
	xlate[page] = entry;
	return LM_MEM_OK;
}

lm_mem_status_t
lm_mem_set_device(uint32_t slot, lm_device_fn_t fn, void *ctx)
{
	if (slot >= LM_DEVICE_SLOTS)
		return stop(LM_MEM_BAD_ARGUMENT, LM_MEM_SETUP, 0, slot, 0);
	devices[slot] = (device_t){ fn, fn == NULL ? NULL : ctx };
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
lm_mem_read_typed(lm_vaddr_t va, lm_q_t *out)
{
	lm_q_t q;
	lm_mem_status_t status = read_word(LM_MEM_TYPED_READ, va, &q);

	if (status != LM_MEM_OK)
		return status;
	*out = q;
	return check_typed(LM_MEM_TYPED_READ, va, q);
}

lm_mem_status_t
lm_mem_write_typed(lm_vaddr_t va, lm_q_t word)
{
	target_t t;
	lm_q_t dest;
	lm_mem_status_t status =
	    resolve(LM_MEM_TYPED_WRITE, va, true, word, &t);

	if (status != LM_MEM_OK)
		return status;
	if (t.device)
		return stop(LM_MEM_UNSUPPORTED, LM_MEM_TYPED_WRITE, va, t.slot,
		    word);
	status = load(LM_MEM_TYPED_WRITE, va, &t, &dest);
	if (status != LM_MEM_OK)
		return status;
	status = check_typed(LM_MEM_TYPED_WRITE, va, dest);
	if (status != LM_MEM_OK)
		return status;
	return put(LM_MEM_TYPED_WRITE, va, &t,
	    lm_q_with_cdr_code(word, lm_q_cdr_code(dest)));
}

lm_mem_status_t
lm_mem_fetch_code(lm_vaddr_t fef, uint32_t pc, uint32_t limit_pc,
    uint16_t *out)
{
	uint64_t va = (uint64_t)fef + pc / LM_FEF_HALFWORDS_PER_WORD;
	lm_q_t q;
	lm_mem_status_t status;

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
