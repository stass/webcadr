/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The allocator (docs/allocator-contract.md; section numbers are its):
 * area specs (2), lm_alloc with the cons caches, the region walk and
 * CONSF (3), new regions (4), the extra PDL's overflow purge (6), the
 * extra-PDL write barrier and its copy (7), giving words back (8) and the
 * allocating and pointer-making misc rows (9).
 *
 * Every table word is read and written raw through the funnel. Region and
 * area numbers read from guest tables are bounded to the tables' 400
 * entries and every walk to 400 regions, so a malformed table stops with
 * a report instead of indexing past a table or looping.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/pager.h"
#include "lm/region.h"
#include "lm/objects_table.h"
#include "lm/word.h"

#include "interp_internal.h"

/* A-memory registers (section 1; docs/state-contract.md 1). */
enum {
	A_CNSADF = 042,             /* DEFAULT-CONS-AREA */
	A_INHIBIT_SCAVENGING = 064,
	A_REGION_CONS_ALARM = 071,
	A_PAGE_CONS_ALARM = 072,
	A_BACKGROUND_CONS_AREA = 0133,
	A_CONS_WORK_DONE = 0166,
	A_SCAV_WORK_DONE = 0167
};

/* The cons caches' five words (A 273-277, 300-304) and the scavenger's. */
enum { CACHE_AREA, CACHE_REGION, CACHE_FREE, CACHE_LIMIT, CACHE_ORIGIN };
enum { SCAV_COUNT = 1, SCAV_REGION = 3 };

#define PTR             LM_Q_POINTER_MASK
#define END_MARK        LM_Q_BOXED_SIGN_BIT_MASK /* bit 24: a list's end */
#define MAX_REGION      LM_SIZE_OF_AREA_ARRAYS   /* 377 */
#define WALK_LIMIT      (LM_SIZE_OF_AREA_ARRAYS + 1u)
#define QUANTUM         LM_ADDRESS_SPACE_QUANTUM_SIZE
#define NO_MAXIMUM      037777777u
#define SYS_COM(i)      (LM_AREA_ORIGIN_SYSTEM_COMMUNICATION_AREA + (i))
#define EXTRA_PDL_AREA  lm_q_make(0, LM_DTP_FIX, LM_AREA_EXTRA_PDL_AREA)
/* Nested rational or complex copies one write test makes: a resource
 * limit of the runtime (a number nests its parts one level deep). */
#define COPY_DEPTH_LIMIT 16u

/*
 * One allocation: the row's instruction, what it asks for, and whether it
 * is the extra-PDL copy's (transport: no cache, no work count, only
 * STATIC, EXTRA-PDL and COPY regions, and a trap is a stop, section 7).
 */
typedef struct alloc {
	lm_t *vm;
	const insn_t *in;
	alloc_rep_t rep;
	uint32_t n;
	bool transport;
	alloc_roots_t *roots;
} alloc_t;

/*
 * Where step C or the cache put the words: region r at origin o, the
 * words from a, and the region's free pointer word after them. fpw, like
 * the caches' CACHE_FREE and CACHE_LIMIT, is a whole word carrying the
 * free pointer's data type (a fixnum); o and CACHE_ORIGIN are plain
 * addresses, so the tagged word minus a plain address stays tagged.
 */
typedef struct place {
	uint32_t r;
	uint32_t o;
	lm_vaddr_t a;
	lm_q_t fpw;
} place_t;

/* The region whose length a walk read last, for the overflow (6). */
typedef struct last_read {
	bool seen;
	uint32_t r;
	uint32_t length;
} last_read_t;

static uint32_t
field(uint32_t q, uint32_t pos, uint32_t size)
{
	return (q >> pos) & ((UINT32_C(1) << size) - 1u);
}

static uint32_t
set_field(uint32_t q, uint32_t pos, uint32_t size, uint32_t v)
{
	uint32_t mask = ((UINT32_C(1) << size) - 1u) << pos;

	return (q & ~mask) | ((v << pos) & mask);
}

static lm_q_t
with_pointer(lm_q_t q, uint32_t p)
{
	return (q & ~PTR) | (p & PTR);
}

static lm_q_t
fix(uint32_t v)
{
	return lm_q_make(0, LM_DTP_FIX, v & PTR);
}

static bool
rd(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t status = lm_mem_read(va, q);

	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "an allocator read stopped");
}

static bool
wr(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t status = lm_mem_write(va, q);

	return status == LM_MEM_OK ||
	    lm_t0_mem_stop(vm, in, status, "an allocator write stopped");
}

/* A stop naming two words, such as an area and a region-list word. */
static bool
stop2(lm_t *vm, const insn_t *in, lm_run_t reason, const char *what,
    lm_q_t first, lm_q_t second)
{
	lm_t0_stop_at(vm, in, reason, what, NULL, first);
	vm->state.stop.noperands = 2;
	vm->state.stop.operands[0] = first;
	vm->state.stop.operands[1] = second;
	return false;
}

/*
 * A guest trap of the allocation; inside the extra-PDL copy the CADR
 * would take it with the stored word still in memory, which it calls
 * unsupported, so the runtime stops instead (section 7).
 */
static bool
alloc_trap(lm_t *vm, const insn_t *in, bool transport, const char *name,
    uint32_t address)
{
	if (transport)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a trap inside the extra-PDL copy's allocation (section 7)",
		    name, address);
	return lm_t0_trap(vm, in, name, address);
}

static bool
halt(lm_t *vm, const insn_t *in, const char *what, uint32_t address)
{
	return lm_t0_stop_at(vm, in, LM_STOP_HALT, what, NULL, address);
}

/* Word `index` of the fixed-area table at `origin` (section 1). */
static bool
table_read(lm_t *vm, const insn_t *in, uint32_t origin, uint32_t index,
    lm_q_t *q)
{
	return rd(vm, in, origin + index, q);
}

static bool
table_write(lm_t *vm, const insn_t *in, uint32_t origin, uint32_t index,
    lm_q_t q)
{
	return wr(vm, in, origin + index, q);
}

/* A region number from a list or the free list: at most 377 (step C). */
static bool
region_of(lm_t *vm, const insn_t *in, lm_q_t area, lm_q_t w, uint32_t *r)
{
	*r = lm_q_pointer(w);
	return *r <= MAX_REGION || stop2(vm, in, LM_STOP_FAULT,
	    "a region number above 377 in an area's region list", area, w);
}

/* The address-space map byte of quantum q (section 1). */
static bool
map_byte(lm_t *vm, const insn_t *in, uint32_t q, uint32_t *byte)
{
	lm_q_t w;

	if (!table_read(vm, in, LM_AREA_ORIGIN_ADDRESS_SPACE_MAP, q / 4u, &w))
		return false;
	*byte = field(w, 8u * (q % 4u), 8u);
	return true;
}

static bool
set_map_byte(lm_t *vm, const insn_t *in, uint32_t q, uint32_t byte)
{
	lm_q_t w;

	return table_read(vm, in, LM_AREA_ORIGIN_ADDRESS_SPACE_MAP, q / 4u,
	    &w) && table_write(vm, in, LM_AREA_ORIGIN_ADDRESS_SPACE_MAP, q / 4u,
	    set_field(w, 8u * (q % 4u), 8u, byte));
}

/*
 * Section 2: the area spec decoded to the area word, a fixnum 0-377. A
 * symbol's value cell is read typed; a non-fixnum traps ARGTYP AREA
 * (4303); a fixnum outside 0-377 stops (U4).
 */
static bool
decode_spec(const alloc_t *c, lm_q_t spec, lm_q_t *area)
{
	lm_vaddr_t va;
	lm_mem_status_t status;

	if (lm_q_data_type(spec) == LM_DTP_SYMBOL) {
		if (!lm_t0_form_address(c->vm, c->in, lm_q_pointer(spec), 1, &va))
			return false;
		if ((status = lm_mem_read_typed(va, LM_KIND_TRANSPORT, &spec,
		    NULL)) != LM_MEM_OK)
			return lm_t0_mem_stop(c->vm, c->in, status,
			    "reading an area spec symbol's value stopped");
		spec = typed_pointer(spec);
	}
	if (lm_q_data_type(spec) != LM_DTP_FIX)
		return alloc_trap(c->vm, c->in, c->transport,
		    "ARGTYP AREA M-S NIL CONS-GET-AREA", spec);
	if (spec > lm_q_make(0, LM_DTP_FIX, MAX_REGION))
		return lm_t0_stop_at(c->vm, c->in, LM_STOP_UNIMPLEMENTED,
		    "an area spec fixnum outside 0-377 (allocator contract U4)",
		    NULL, spec);
	*area = spec;
	return true;
}

/*
 * CONSF on region r (step C): *fits when n more words fit, with the place
 * they go. Reads the length, the free pointer and the origin, in order.
 */
static bool
consf(const alloc_t *c, uint32_t r, place_t *p, bool *fits,
    last_read_t *last)
{
	lm_q_t len, fpw, org;
	uint32_t fp;

	if (!table_read(c->vm, c->in, LM_AREA_ORIGIN_REGION_LENGTH, r, &len) ||
	    !table_read(c->vm, c->in, LM_AREA_ORIGIN_REGION_FREE_POINTER, r,
	    &fpw))
		return false;
	*last = (last_read_t){ .seen = true, .r = r,
	    .length = lm_q_pointer(len) };
	fp = lm_q_pointer(fpw);
	*fits = (int32_t)(fp + c->n) <= (int32_t)lm_q_pointer(len);
	if (!*fits)
		return true;
	if (!table_read(c->vm, c->in, LM_AREA_ORIGIN_REGION_ORIGIN, r, &org))
		return false;
	if ((uint64_t)lm_q_pointer(org) + fp + c->n > (uint64_t)PTR + 1u)
		return lm_t0_stop_at(c->vm, c->in, LM_STOP_FAULT,
		    "a region's words run past the pointer field", NULL, r);
	*p = (place_t){ .r = r, .o = lm_q_pointer(org),
	    .a = lm_q_pointer(org) + fp, .fpw = with_pointer(fpw, fp + c->n) };
	return true;
}

/* Whether step C considers a region of space type st (D-CONS-1). */
typedef enum { WALK_NEXT, WALK_CONSIDER, WALK_HALT } walk_t;

static walk_t
walk_decision(uint32_t st, bool transport)
{
	switch (st) {
	case LM_REGION_SPACE_OLD:
	case LM_REGION_SPACE_FIXED:
		return WALK_NEXT;
	case LM_REGION_SPACE_NEW:
	case LM_REGION_SPACE_NEW1:
	case LM_REGION_SPACE_NEW2:
	case LM_REGION_SPACE_NEW3:
	case LM_REGION_SPACE_NEW4:
	case LM_REGION_SPACE_NEW5:
	case LM_REGION_SPACE_NEW6:
		return transport ? WALK_NEXT : WALK_CONSIDER;
	case LM_REGION_SPACE_STATIC:
	case LM_REGION_SPACE_EXTRA_PDL:
		return WALK_CONSIDER;
	case LM_REGION_SPACE_COPY:
		return transport ? WALK_CONSIDER : WALK_NEXT;
	default: /* FREE and the undefined codes */
		return WALK_HALT;
	}
}

/*
 * Step C from region-list word w: the first region of the right kind
 * that fits (*found), or the end marker (*found false).
 */
static bool
walk(const alloc_t *c, lm_q_t area, lm_q_t w, place_t *p, bool *found,
    last_read_t *last)
{
	lm_q_t bits;
	uint32_t r, steps = 0;

	*found = false;
	while ((w & END_MARK) == 0) {
		if (steps++ >= WALK_LIMIT)
			return stop2(c->vm, c->in, LM_STOP_FAULT,
			    "an area's region list is longer than 400 regions",
			    area, w);
		if (!region_of(c->vm, c->in, area, w, &r) ||
		    !table_read(c->vm, c->in, LM_AREA_ORIGIN_REGION_BITS, r, &bits))
			return false;
		switch (walk_decision(field(bits, LM_REGION_SPACE_TYPE_POS,
		    LM_REGION_SPACE_TYPE_SIZE), c->transport)) {
		case WALK_HALT:
			return halt(c->vm, c->in, "a FREE or undefined space type in "
			    "an area's region list (ILLOP, D-CONS-1)", bits);
		case WALK_NEXT:
			break;
		case WALK_CONSIDER: {
			uint32_t rt = field(bits, LM_REGION_REPRESENTATION_TYPE_POS,
			    LM_REGION_REPRESENTATION_TYPE_SIZE);

			if (rt > LM_REGION_REPRESENTATION_TYPE_STRUCTURE)
				return halt(c->vm, c->in, "an undefined representation "
				    "type in an area's region list (ILLOP)", bits);
			if (rt != (uint32_t)c->rep)
				break;
			if (!consf(c, r, p, found, last))
				return false;
			if (*found)
				return true;
			break;
		}
		}
		if (!table_read(c->vm, c->in, LM_AREA_ORIGIN_REGION_LIST_THREAD, r,
		    &w))
			return false;
	}
	return true;
}

/*
 * MAKE-REGION (section 4): a region of at least s words with bits b,
 * its number in *r. Shared by RCONS and %MAKE-REGION.
 */
static bool
make_region(lm_t *vm, const insn_t *in, bool transport, uint32_t s,
    uint32_t b, uint32_t *r)
{
	const lm_pager_disk_t *partition;
	uint32_t pages, limit, k, run = 0, q, origin, byte;
	lm_q_t free_list, next;

	s = (s + (QUANTUM - 1u)) & ~(UINT32_C(0xff000000) | (QUANTUM - 1u));
	if (s == 0)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a region size that rounds to 0 (allocator contract U6)",
		    NULL, 0);
	vm->a_memory[A_REGION_CONS_ALARM] += 1u;
	vm->a_memory[A_PAGE_CONS_ALARM] += s >> 8;
	if ((partition = lm_pager_partition()) == NULL)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "a new region's limit needs A-DISK-MAXIMUM, the paging "
		    "partition the boot or the load declares", NULL, s);
	pages = lm_q_pointer(vm->a_memory[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS]) >>
	    LM_PAGE_BITS;
	if (partition->pages < pages)
		pages = partition->pages;
	limit = (pages & 0xffffu) * LM_PAGE_SIZE;
	k = s / QUANTUM;
	/* First fit; a quantum is usable only wholly below the limit, which
	 * is below 2^24, so the loop ends within 2000 (octal) quanta. */
	for (q = LM_DYNAMIC_ORIGIN / QUANTUM;; q++) {
		if ((uint64_t)(q + 1u) * QUANTUM > limit)
			return alloc_trap(vm, in, transport,
			    "VIRTUAL-MEMORY-OVERFLOW", s);
		if (!map_byte(vm, in, q, &byte))
			return false;
		run = byte == 0 ? run + 1u : 0;
		if (run == k)
			break;
	}
	origin = (q + 1u - k) * QUANTUM;
	if (!rd(vm, in, SYS_COM(LM_SYS_COM_FREE_REGION_NUM_LIST), &free_list))
		return false;
	*r = lm_q_pointer(free_list);
	if (*r == 0)
		return alloc_trap(vm, in, transport, "REGION-TABLE-OVERFLOW", 0);
	if (*r > MAX_REGION)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a free region number above 377", NULL, free_list);
	if (!table_read(vm, in, LM_AREA_ORIGIN_REGION_LIST_THREAD, *r, &next) ||
	    !wr(vm, in, SYS_COM(LM_SYS_COM_FREE_REGION_NUM_LIST), next) ||
	    !table_write(vm, in, LM_AREA_ORIGIN_REGION_ORIGIN, *r, fix(origin)) ||
	    !table_write(vm, in, LM_AREA_ORIGIN_REGION_LENGTH, *r, fix(s)) ||
	    !table_write(vm, in, LM_AREA_ORIGIN_REGION_BITS, *r, fix(b)))
		return false;
	for (uint32_t i = 0; i < k; i++) {
		if (!set_map_byte(vm, in, origin / QUANTUM + i, *r))
			return false;
	}
	return table_write(vm, in, LM_AREA_ORIGIN_REGION_FREE_POINTER, *r,
	    fix(0)) &&
	    table_write(vm, in, LM_AREA_ORIGIN_REGION_GC_POINTER, *r, fix(0));
}

/* RCONS (section 4): a new region for area word `area`, linked first. */
static bool
rcons(const alloc_t *c, lm_q_t area, uint32_t *r)
{
	lm_t *vm = c->vm;
	const insn_t *in = c->in;
	uint32_t a = lm_q_pointer(area), t = 0, s, x, b, steps = 0, ri;
	lm_q_t w, q;

	if (!table_read(vm, in, LM_AREA_ORIGIN_AREA_REGION_LIST, a, &w))
		return false;
	if ((w & END_MARK) != 0)
		return stop2(vm, in, LM_STOP_FAULT,
		    "an area with no region needs a new one", area, w);
	while ((w & END_MARK) == 0) {
		if (steps++ >= WALK_LIMIT)
			return stop2(vm, in, LM_STOP_FAULT,
			    "an area's region list is longer than 400 regions",
			    area, w);
		if (!region_of(vm, in, area, w, &ri) ||
		    !table_read(vm, in, LM_AREA_ORIGIN_REGION_LENGTH, ri, &q) ||
		    !table_read(vm, in, LM_AREA_ORIGIN_REGION_LIST_THREAD, ri, &w))
			return false;
		t = (t + q) & PTR;
	}
	if (!table_read(vm, in, LM_AREA_ORIGIN_AREA_REGION_SIZE, a, &q))
		return false;
	s = lm_q_pointer(q) > c->n ? lm_q_pointer(q) : c->n;
	if (!table_read(vm, in, LM_AREA_ORIGIN_AREA_MAXIMUM_SIZE, a, &q))
		return false;
	x = lm_q_pointer(q);
	if (x != NO_MAXIMUM && (int32_t)(x - t) < (int32_t)s) {
		if (c->transport)
			s = c->n;
		else if ((int32_t)c->n > (int32_t)(x - t))
			return lm_t0_trap(vm, in, "AREA-OVERFLOW M-S", area);
		else
			s = x - t;
	}
	if (!table_read(vm, in, LM_AREA_ORIGIN_AREA_REGION_BITS, a, &q))
		return false;
	b = q;
	if (c->transport) {
		b = set_field(b, LM_REGION_SPACE_TYPE_POS, LM_REGION_SPACE_TYPE_SIZE,
		    LM_REGION_SPACE_COPY);
		b = set_field(b, LM_REGION_SCAVENGE_ENABLE_POS,
		    LM_REGION_SCAVENGE_ENABLE_SIZE, 1);
	} else {
		switch (field(b, LM_REGION_SPACE_TYPE_POS,
		    LM_REGION_SPACE_TYPE_SIZE)) {
		case LM_REGION_SPACE_FIXED:
			return lm_t0_trap(vm, in, "RCONS-FIXED", area);
		case LM_REGION_SPACE_FREE:
		case LM_REGION_SPACE_OLD:
		case LM_REGION_SPACE_COPY:
			return halt(vm, in, "a new region for an area whose region "
			    "bits are FREE, OLD or COPY (ILLOP, D-RCONS)", b);
		default:
			if (field(b, LM_REGION_SPACE_TYPE_POS,
			    LM_REGION_SPACE_TYPE_SIZE) > LM_REGION_SPACE_COPY)
				return halt(vm, in, "a new region for an area whose "
				    "region bits have an undefined space type "
				    "(ILLOP, D-RCONS)", b);
			break;
		}
	}
	b = set_field(b, LM_REGION_OLDSPACE_META_BIT_POS,
	    LM_REGION_OLDSPACE_META_BIT_SIZE, 1);
	b = set_field(b, LM_REGION_REPRESENTATION_TYPE_POS,
	    LM_REGION_REPRESENTATION_TYPE_SIZE, (uint32_t)c->rep);
	if (!make_region(vm, in, c->transport, s, b & PTR, r) ||
	    !table_read(vm, in, LM_AREA_ORIGIN_AREA_REGION_LIST, a, &w))
		return false;
	return table_write(vm, in, LM_AREA_ORIGIN_AREA_REGION_LIST, a,
	    with_pointer(w, *r)) &&
	    table_write(vm, in, LM_AREA_ORIGIN_REGION_LIST_THREAD, *r, w);
}

static bool pdl_trap(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t w,
    bool exempt, unsigned depth);
static bool write_test(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t w,
    bool exempt, unsigned depth);

/*
 * One purged place (section 6, step 1): a pointer into the extra PDL is
 * tested as if stored into %SYS-COM-TEMPORARY, and *w becomes the word
 * the test leaves there.
 */
static bool
purge_word(lm_t *vm, const insn_t *in, lm_q_t *w)
{
	const lm_vaddr_t tmp = SYS_COM(LM_SYS_COM_TEMPORARY);
	uint32_t p = lm_q_pointer(*w);
	bool check;
	lm_mem_status_t status;

	if (p < LM_AREA_ORIGIN_EXTRA_PDL_AREA ||
	    p >= LM_AREA_ORIGIN_MICRO_CODE_ENTRY_AREA)
		return true;
	if ((status = lm_mem_write_test(tmp, *w, &check)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "the purge's test stopped");
	if (!check)
		return true;
	return pdl_trap(vm, in, tmp, *w, true, 0) && rd(vm, in, tmp, w);
}

/*
 * The purge (section 6): the named roots in register order, the A words
 * 40-145, then the regular PDL from its origin to sp, ascending.
 */
static bool
purge(const alloc_t *c)
{
	lm_t *vm = c->vm;
	lm_q_t w;

	for (unsigned i = 0; c->roots != NULL && i < ROOT_REGS; i++) {
		if (c->roots->reg[i] != NULL &&
		    !purge_word(vm, c->in, c->roots->reg[i]))
			return false;
	}
	for (unsigned a = 040; a <= 0145; a++) {
		if (!purge_word(vm, c->in, &vm->a_memory[a]))
			return false;
	}
	for (lm_vaddr_t va = vm->pdl_origin; va <= vm->state.sp &&
	    va < vm->pdl_limit; va++) {
		if (!rd(vm, c->in, va, &w) || !purge_word(vm, c->in, &w) ||
		    !wr(vm, c->in, va, w))
			return false;
	}
	return true;
}

/*
 * Step C onward for spec, ending at a place (sections 3-6). *restart is
 * set when the extra-PDL overflow sends the allocation to the default
 * area (SCONS-D).
 */
static bool
find_place(const alloc_t *c, lm_q_t spec, lm_q_t *area, place_t *p,
    bool *restart)
{
	lm_q_t w;
	last_read_t last = { 0 };
	bool found;
	uint32_t r;

	*restart = false;
	if (!decode_spec(c, spec, area) ||
	    !table_read(c->vm, c->in, LM_AREA_ORIGIN_AREA_REGION_LIST,
	    lm_q_pointer(*area), &w))
		return false;
	/* A walk that ends unplaced has three outcomes: a new region (RCONS),
	 * the extra PDL purged and reset, or the restart in the default area.
	 * Each round makes a region or resets the extra PDL; region numbers
	 * bound the first, and a reset region fits, so this is generous. */
	for (uint32_t rounds = 0; rounds <= 2u * WALK_LIMIT; rounds++) {
		if (!walk(c, *area, w, p, &found, &last))
			return false;
		if (found)
			return true;
		if (c->rep == ALLOC_LIST || *area != EXTRA_PDL_AREA) {
			if (!rcons(c, *area, &r))
				return false;
		} else if (c->transport) {
			return stop2(c->vm, c->in, LM_STOP_UNIMPLEMENTED,
			    "the extra-PDL copy's own allocation overflows the "
			    "extra PDL", *area, c->n);
		} else if (!last.seen) {
			return stop2(c->vm, c->in, LM_STOP_UNIMPLEMENTED,
			    "the extra PDL's area has no structure region "
			    "(section 6)", *area, w);
		} else if (c->n > last.length) {
			*restart = true;
			return true;
		} else {
			r = last.r;
			if (!purge(c) || !table_write(c->vm, c->in,
			    LM_AREA_ORIGIN_REGION_FREE_POINTER, r, fix(0)))
				return false;
		}
		w = fix(r);
	}
	return stop2(c->vm, c->in, LM_STOP_FAULT,
	    "an allocation made too many regions", *area, c->n);
}

/*
 * Step D: a raw touch of the first word and the same offset in each
 * following page the words occupy; a page is created when it is not the
 * first, or when the first word starts it.
 */
static bool
touch_pages(const alloc_t *c, lm_vaddr_t a)
{
	uint32_t pages = ((a + c->n - 1u) >> LM_PAGE_BITS) - (a >> LM_PAGE_BITS);

	for (uint32_t k = 0; k <= pages; k++) {
		lm_vaddr_t va = a + k * LM_PAGE_SIZE;
		bool create = k > 0 || (a & (LM_PAGE_SIZE - 1u)) == 0;

		if (!lm_pager_touch(c->vm, c->in, va, create))
			return false;
	}
	return true;
}

/* Step F or G: the work count and scavenger check, then the free pointer. */
static bool
finish(const alloc_t *c, const place_t *p)
{
	lm_t *vm = c->vm;
	uint32_t work;

	if (c->transport) {
		if (!table_write(vm, c->in, LM_AREA_ORIGIN_REGION_FREE_POINTER,
		    p->r, p->fpw))
			return false;
		if (lm_q_pointer(vm->state.lcons_cache[CACHE_REGION]) == p->r)
			vm->state.lcons_cache[CACHE_AREA] = 0;
		if (lm_q_pointer(vm->state.scons_cache[CACHE_REGION]) == p->r)
			vm->state.scons_cache[CACHE_AREA] = 0;
		return true;
	}
	work = vm->a_memory[A_CONS_WORK_DONE] + ((c->n & PTR) << 2);
	vm->a_memory[A_CONS_WORK_DONE] = work;
	if ((int32_t)work >= (int32_t)vm->a_memory[A_SCAV_WORK_DONE] &&
	    is_nil(vm, vm->a_memory[A_INHIBIT_SCAVENGING]))
		return lm_t0_stop_at(vm, c->in, LM_STOP_UNIMPLEMENTED,
		    "allocation would scavenge: the collector is not implemented "
		    "(allocator contract section 10)", NULL, work);
	return table_write(vm, c->in, LM_AREA_ORIGIN_REGION_FREE_POINTER, p->r,
	    p->fpw);
}

/* Step B: the cache of rep, when spec names its area and n words fit. */
static bool
cache_hit(const alloc_t *c, uint32_t *cache, lm_q_t spec, place_t *p)
{
	uint32_t e = cache[CACHE_FREE] + c->n;

	if (spec != cache[CACHE_AREA] ||
	    (int32_t)e > (int32_t)cache[CACHE_LIMIT])
		return false;
	*p = (place_t){ .r = lm_q_pointer(cache[CACHE_REGION]),
	    .o = cache[CACHE_ORIGIN], .a = lm_q_pointer(cache[CACHE_FREE]),
	    .fpw = e - cache[CACHE_ORIGIN] };
	return true;
}

/* One pass of sections 3-6 for spec; *restart as find_place's. */
static bool
alloc_once(const alloc_t *c, lm_q_t spec, lm_vaddr_t *a, bool *restart)
{
	uint32_t *cache = c->rep == ALLOC_LIST ? c->vm->state.lcons_cache :
	    c->vm->state.scons_cache;
	place_t p;
	lm_q_t area;
	uint32_t free;

	*restart = false;
	if (!c->transport && cache_hit(c, cache, spec, &p)) {
		if (p.r > MAX_REGION)
			return lm_t0_stop_at(c->vm, c->in, LM_STOP_FAULT,
			    "a cons cache names a region above 377", NULL, p.r);
		if (!finish(c, &p))
			return false;
		cache[CACHE_FREE] += c->n;
		*a = p.a;
		return true;
	}
	if (!find_place(c, spec, &area, &p, restart))
		return false;
	if (*restart)
		return true;
	if (!touch_pages(c, p.a) || !finish(c, &p))
		return false;
	if (!c->transport) {
		free = p.fpw + p.o;
		cache[CACHE_AREA] = area;
		cache[CACHE_REGION] = p.r;
		cache[CACHE_ORIGIN] = p.o;
		cache[CACHE_FREE] = free;
		cache[CACHE_LIMIT] = ((free - 1u) | (LM_PAGE_SIZE - 1u)) + 1u;
	}
	*a = p.a;
	return true;
}

bool
lm_t0_alloc(lm_t *vm, const insn_t *in, alloc_rep_t rep, lm_q_t spec,
    uint32_t n, bool transport, alloc_roots_t *roots, lm_vaddr_t *a)
{
	const alloc_t c = { .vm = vm, .in = in, .rep = rep, .n = n,
	    .transport = transport, .roots = roots };
	bool restart;

	if ((int32_t)n <= 0)
		return alloc_trap(vm, in, transport, "CONS-ZERO-SIZE M-B", n);
	if (!nil_t_known(vm, in))
		return false;
	spec = typed_pointer(spec);
	if (is_nil(vm, spec))
		spec = typed_pointer(vm->a_memory[A_CNSADF]);
	if (!alloc_once(&c, spec, a, &restart))
		return false;
	if (!restart)
		return true;
	/* SCONS-D: the extra PDL is too small for n; the default area. */
	if (!alloc_once(&c, typed_pointer(vm->a_memory[A_CNSADF]), a, &restart))
		return false;
	return !restart || lm_t0_stop_at(vm, in, LM_STOP_FAULT,
	    "an extra-PDL overflow in the default area", NULL, n);
}

/*
 * The copy (section 7): the number w points to, whose header is h, into
 * A-BACKGROUND-CONS-AREA, leaving header-forwards; *nw is w moved there.
 */
static bool
copy_number(lm_t *vm, const insn_t *in, lm_q_t w, lm_q_t h, lm_q_t *nw)
{
	lm_vaddr_t s = lm_q_pointer(w), n;
	uint32_t size;
	lm_q_t old;

	if (lm_q_data_type(w) != LM_DTP_EXTENDED_NUMBER ||
	    lm_q_data_type(h) != LM_DTP_HEADER)
		goto unsupported;
	switch (field(h, LM_HEADER_TYPE_FIELD_POS, LM_HEADER_TYPE_FIELD_SIZE)) {
	case LM_HEADER_TYPE_FLONUM:
		size = 2;
		break;
	case LM_HEADER_TYPE_RATIONAL:
	case LM_HEADER_TYPE_COMPLEX:
		size = 3;
		break;
	case LM_HEADER_TYPE_BIGNUM:
		size = field(h, LM_OBJ_BIGNUM_LENGTH_POS,
		    LM_OBJ_BIGNUM_LENGTH_SIZE) + LM_OBJ_BIGNUM_PLUS;
		break;
	default:
		goto unsupported;
	}
	if ((uint64_t)s + size > (uint64_t)PTR + 1u)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "an extra-PDL number runs past the pointer field", NULL, w);
	if (!lm_t0_alloc(vm, in, ALLOC_STRUCTURE,
	    vm->a_memory[A_BACKGROUND_CONS_AREA], size, true, NULL, &n))
		return false;
	for (uint32_t i = 0; i < size; i++) {
		if (!rd(vm, in, s + i, &old) ||
		    !wr(vm, in, s + i, lm_q_make(LM_CDR_ERROR,
		    LM_DTP_HEADER_FORWARD, n + i)) || !wr(vm, in, n + i, old))
			return false;
	}
	*nw = with_pointer(w, n);
	return true;
unsupported:
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "a pointer into the extra PDL that is not a number at its header "
	    "(allocator contract U2)", NULL, w);
}

/*
 * Rule 6: the write test on a rational's or complex's words 1 and 2, the
 * new word and the pending (address, count) kept on the regular PDL as
 * the microcode keeps them, and popped back into *nw.
 */
static bool
test_boxed_words(lm_t *vm, const insn_t *in, lm_q_t *nw, unsigned depth)
{
	lm_q_t at, count, w;
	lm_vaddr_t slot;

	if (!lm_t0_push(vm, in, *nw) ||
	    !lm_t0_push(vm, in, fix(lm_q_pointer(*nw) + 1u)) ||
	    !lm_t0_push(vm, in, fix(2)))
		return false;
	for (unsigned k = 0; k < 2; k++) {
		if (!lm_t0_pdl_read(vm, in, vm->state.sp, -1, &at) ||
		    !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &count) ||
		    !rd(vm, in, lm_q_pointer(at), &w) ||
		    !write_test(vm, in, lm_q_pointer(at), w, true, depth + 1u) ||
		    !lm_t0_pdl_address(vm, in, vm->state.sp, -1, &slot) ||
		    !wr(vm, in, slot, fix(lm_q_pointer(at) + 1u)) ||
		    !lm_t0_pdl_address(vm, in, vm->state.sp, 0, &slot) ||
		    !wr(vm, in, slot, fix(lm_q_pointer(count) - 1u)))
			return false;
	}
	return lm_t0_pop(vm, in, &count) && lm_t0_pop(vm, in, &at) &&
	    lm_t0_pop(vm, in, nw);
}

/*
 * Rules 3-7 of the test for the word w just stored at va, rules 1 and 2
 * having passed (the funnel decides them): w's object is copied out of
 * the extra PDL, or its forward followed, and va rewritten.
 */
static bool
pdl_trap(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t w, bool exempt,
    unsigned depth)
{
	lm_vaddr_t v = va & PTR;
	lm_q_t h, nw;
	uint32_t type;

	if (exempt && v >= vm->pdl_origin && v <= vm->state.sp)
		return true;
	if (!rd(vm, in, lm_q_pointer(w), &h))
		return false;
	if (lm_q_data_type(h) == LM_DTP_HEADER_FORWARD) {
		nw = with_pointer(w, lm_q_pointer(h));
	} else {
		if (!copy_number(vm, in, w, h, &nw))
			return false;
		type = field(h, LM_HEADER_TYPE_FIELD_POS, LM_HEADER_TYPE_FIELD_SIZE);
		if ((type == LM_HEADER_TYPE_RATIONAL ||
		    type == LM_HEADER_TYPE_COMPLEX) &&
		    !test_boxed_words(vm, in, &nw, depth))
			return false;
	}
	return wr(vm, in, va, nw);
}

/*
 * The entries into rules 3-7, each after the funnel has decided rules 1
 * and 2 (lm_mem_write_test or a tested write):
 *
 *   barrier()                 a funnel tested write   PDL exempt   depth 0
 *   lm_t0_alloc_write_test()  a word already stored   PDL exempt   depth 0
 *   lm_t0_alloc_clean_pdl()   each regular PDL word   not exempt   depth 0
 *   purge_word()              %SYS-COM-TEMPORARY      not in PDL   depth 0
 *   test_boxed_words()        a copy's words 1 and 2  PDL exempt   depth + 1
 *
 * The write test of section 7 on w at va, rule 3 applied or not. `depth`
 * counts the rational and complex copies it is nested in; the CADR bounds
 * them by its PDL, the runtime also by COPY_DEPTH_LIMIT, so the host
 * stack stays small whatever the extra PDL holds.
 */
static bool
write_test(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t w, bool exempt,
    unsigned depth)
{
	bool check;
	lm_mem_status_t status = lm_mem_write_test(va, w, &check);

	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status, "the write test stopped");
	if (check && depth >= COPY_DEPTH_LIMIT)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "extra-PDL copies nested past the runtime's limit", NULL, w);
	return !check || pdl_trap(vm, in, va, w, exempt, depth);
}

bool
lm_t0_alloc_write_test(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t w)
{
	return write_test(vm, in, va, w, true, 0);
}

bool
lm_t0_alloc_clean_pdl(lm_t *vm, const insn_t *in, lm_vaddr_t first,
    lm_vaddr_t last)
{
	lm_q_t w;

	if (first < vm->pdl_origin || last >= vm->pdl_limit)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a PDL clean outside the regular PDL", NULL, first);
	for (lm_vaddr_t va = first; va <= last && va >= first; va++) {
		if (!rd(vm, in, va, &w))
			return false;
		/* The dump passes over a stack closure (section 12). */
		if (lm_q_data_type(w) == LM_DTP_STACK_CLOSURE)
			continue;
		if (!write_test(vm, in, va, w, false, 0))
			return false;
	}
	return true;
}

/* The barrier the funnel's tested writes call (lm/mem.h). */
typedef struct barrier_ctx {
	lm_t *vm;
	const insn_t *in;
} barrier_ctx_t;

static bool
barrier(void *ctx, lm_vaddr_t va, lm_q_t word)
{
	const barrier_ctx_t *b = ctx;

	return pdl_trap(b->vm, b->in, va, word, true, 0);
}

lm_mem_status_t
lm_t0_write_tested_status(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_q_t word)
{
	barrier_ctx_t ctx = { vm, in };
	const lm_mem_barrier_t b = { barrier, &ctx };

	return lm_mem_write_tested(va, word, &b);
}

bool
lm_t0_write_tested(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t word,
    const char *what)
{
	lm_mem_status_t status = lm_t0_write_tested_status(vm, in, va, word);

	return status == LM_MEM_OK || lm_t0_mem_stop(vm, in, status, what);
}

bool
lm_t0_write_typed(lm_t *vm, const insn_t *in, lm_vaddr_t va,
    lm_access_kind_t kind, lm_q_t word, const char *what)
{
	barrier_ctx_t ctx = { vm, in };
	const lm_mem_barrier_t b = { barrier, &ctx };
	lm_mem_status_t status = lm_mem_write_typed(va, kind, word, &b);

	return status == LM_MEM_OK || lm_t0_mem_stop(vm, in, status, what);
}

/* XRGN (section 8 step 2): the region holding a (lm/region.h). */
static bool
region_at(lm_t *vm, const insn_t *in, lm_vaddr_t a, uint32_t *r)
{
	lm_mem_status_t status;

	if (a >= LM_PAGED_LIMIT)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "UN-CONS past the address-space map", NULL, a);
	if ((status = lm_region_number(vm, a, r)) != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the address-space map read stopped");
	if (*r == LM_REGION_NONE)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "UN-CONS of words in free space", NULL, a);
	return true;
}

bool
lm_t0_alloc_uncons(lm_t *vm, const insn_t *in, lm_vaddr_t a, uint32_t k)
{
	uint32_t r, end;
	lm_q_t org, fpw, gc;

	if (k == 0)
		return true;
	if (!region_at(vm, in, a, &r))
		return false;
	if (r == lm_q_pointer(vm->state.scav[SCAV_REGION]))
		vm->state.scav[SCAV_COUNT] = 0;
	if (!table_read(vm, in, LM_AREA_ORIGIN_REGION_ORIGIN, r, &org) ||
	    !table_read(vm, in, LM_AREA_ORIGIN_REGION_FREE_POINTER, r, &fpw))
		return false;
	end = (a + k) & PTR;
	if (end != ((lm_q_pointer(org) + lm_q_pointer(fpw)) & PTR)) {
		if (k - 1u > LM_ARRAY_INDEX_LENGTH_IF_SHORT_MASK)
			return halt(vm, in, "UN-CONS of a block too long for an "
			    "ART-32B header (ILLOP)", k);
		return wr(vm, in, a, lm_q_make(0, LM_DTP_ARRAY_HEADER,
		    ((uint32_t)LM_ART_32B << LM_ARRAY_TYPE_FIELD_POS) |
		    (1u << LM_ARRAY_NUMBER_DIMENSIONS_POS) | (k - 1u)));
	}
	fpw -= k;
	if (!table_write(vm, in, LM_AREA_ORIGIN_REGION_FREE_POINTER, r, fpw))
		return false;
	if (lm_q_pointer(vm->state.scons_cache[CACHE_REGION]) == r)
		vm->state.scons_cache[CACHE_FREE] = fpw +
		    vm->state.scons_cache[CACHE_ORIGIN];
	vm->a_memory[A_CONS_WORK_DONE] -= k;
	if (!table_read(vm, in, LM_AREA_ORIGIN_REGION_GC_POINTER, r, &gc))
		return false;
	return lm_q_pointer(gc) <= end ||
	    table_write(vm, in, LM_AREA_ORIGIN_REGION_GC_POINTER, r,
	    with_pointer(gc, end));
}

/*
 * The rows (section 9). Each pops its arguments top first and delivers t
 * by instruction-contract 6.6.
 */

static const char STORE[] = "a cons store stopped";

/* The words a to a + n - 1 filled with v's typed pointer, CDR-NEXT and the
 * last CDR-NIL, raw, untested (FILL-WITH-THINGS). */
static bool
fill(lm_t *vm, const insn_t *in, lm_vaddr_t a, uint32_t n, lm_q_t v)
{
	for (uint32_t i = 0; i < n; i++) {
		if (!wr(vm, in, a + i, lm_q_with_cdr_code(typed_pointer(v),
		    i + 1u == n ? LM_CDR_NIL : LM_CDR_NEXT)))
			return false;
	}
	return true;
}

/* CONS on the two arguments on the stack, CAR below CDR, in area spec. */
static bool
cons(lm_t *vm, const insn_t *in, lm_q_t spec)
{
	lm_vaddr_t a;
	lm_q_t car, cdr;

	if (!lm_t0_alloc(vm, in, ALLOC_LIST, spec, 2, false, NULL, &a) ||
	    !lm_t0_pop(vm, in, &cdr) ||
	    !lm_t0_write_tested(vm, in, a + 1u,
	    lm_q_with_cdr_code(typed_pointer(cdr), LM_CDR_ERROR), STORE) ||
	    !lm_t0_pop(vm, in, &car) ||
	    !lm_t0_write_tested(vm, in, a,
	    lm_q_with_cdr_code(typed_pointer(car), LM_CDR_NORMAL), STORE))
		return false;
	vm->state.t = lm_q_make(0, LM_DTP_LIST, a);
	return lm_t0_deliver(vm, in);
}

/*
 * NCONS's operation on car, for a caller that holds car in no PDL word. A
 * list allocation never purges (section 6), so car needs no root, as for
 * cons(). The words are written as cons() writes them.
 */
bool
lm_t0_ncons(lm_t *vm, const insn_t *in, lm_q_t car, lm_q_t *out)
{
	lm_vaddr_t a;

	if (!nil_t_known(vm, in) ||
	    !lm_t0_alloc(vm, in, ALLOC_LIST, nil(vm), 2, false, NULL, &a) ||
	    !lm_t0_write_tested(vm, in, a + 1u,
	    lm_q_with_cdr_code(nil(vm), LM_CDR_ERROR), STORE) ||
	    !lm_t0_write_tested(vm, in, a,
	    lm_q_with_cdr_code(typed_pointer(car), LM_CDR_NORMAL), STORE))
		return false;
	*out = lm_q_make(0, LM_DTP_LIST, a);
	return true;
}

/* Exchanges the two words at the top of the stack (XCONS). */
static bool
exchange(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t top, below;
	lm_q_t x, y;

	return lm_t0_pdl_address(vm, in, vm->state.sp, 0, &top) &&
	    lm_t0_pdl_address(vm, in, vm->state.sp, -1, &below) &&
	    rd(vm, in, top, &x) && rd(vm, in, below, &y) &&
	    wr(vm, in, top, y) && wr(vm, in, below, x);
}

bool
lm_t0_op_cons(lm_t *vm, const insn_t *in)
{
	return nil_t_known(vm, in) && cons(vm, in, nil(vm));
}

bool
lm_t0_op_cons_in_area(lm_t *vm, const insn_t *in)
{
	lm_q_t spec;

	return lm_t0_pop(vm, in, &spec) && cons(vm, in, spec);
}

bool
lm_t0_op_ncons(lm_t *vm, const insn_t *in)
{
	return nil_t_known(vm, in) && lm_t0_push(vm, in, nil(vm)) &&
	    cons(vm, in, nil(vm));
}

bool
lm_t0_op_ncons_in_area(lm_t *vm, const insn_t *in)
{
	lm_q_t spec;

	return nil_t_known(vm, in) && lm_t0_pop(vm, in, &spec) &&
	    lm_t0_push(vm, in, nil(vm)) && cons(vm, in, spec);
}

bool
lm_t0_op_xcons(lm_t *vm, const insn_t *in)
{
	return nil_t_known(vm, in) && exchange(vm, in) && cons(vm, in, nil(vm));
}

bool
lm_t0_op_xcons_in_area(lm_t *vm, const insn_t *in)
{
	lm_q_t spec;

	return lm_t0_pop(vm, in, &spec) && exchange(vm, in) &&
	    cons(vm, in, spec);
}

/* %MAKE-LIST (INITIAL-VALUE AREA LENGTH). */
bool
lm_t0_op_make_list(lm_t *vm, const insn_t *in)
{
	lm_q_t length, spec, value;
	lm_vaddr_t a;
	uint32_t n;

	if (!nil_t_known(vm, in) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &length))
		return false;
	if (lm_q_data_type(length) != LM_DTP_FIX)
		return lm_t0_trap(vm, in, "ARGTYP FIXNUM PP 2 XNMKLS", length);
	if ((length & END_MARK) != 0)
		return lm_t0_trap(vm, in, "ARGTYP NONNEGATIVE-FIXNUM PP 2 XNMKLS",
		    length);
	n = lm_q_pointer(length);
	if (!lm_t0_pop(vm, in, &length) || !lm_t0_pop(vm, in, &spec))
		return false;
	if (n == 0) {
		if (!lm_t0_pop(vm, in, &value))
			return false;
		vm->state.t = nil(vm);
		return lm_t0_deliver(vm, in);
	}
	if (!lm_t0_alloc(vm, in, ALLOC_LIST, spec, n, false, NULL, &a) ||
	    !lm_t0_pop(vm, in, &value) || !fill(vm, in, a, n, value))
		return false;
	vm->state.t = lm_q_make(0, LM_DTP_LIST, a);
	return lm_t0_deliver(vm, in);
}

/* LIST, LIST*, LIST-IN-AREA, LIST*-IN-AREA as MISC instructions. */
bool
lm_t0_op_list_function(lm_t *vm, const insn_t *in)
{
	return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
	    "a LIST microcode function run as a MISC instruction has no "
	    "argument count (allocator contract section 9)", NULL, 0);
}

/*
 * XALLB: NQS checked (non-fixnum `nonfix`, nothing popped; negative, NQS
 * popped), NQS and the area popped, n structure words allocated and
 * filled with NIL, untested.
 */
static bool
xallb(lm_t *vm, const insn_t *in, const char *nonfix, lm_vaddr_t *a,
    uint32_t *n)
{
	lm_q_t nqs, spec;

	if (!nil_t_known(vm, in) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &nqs))
		return false;
	if (lm_q_data_type(nqs) != LM_DTP_FIX)
		return lm_t0_trap(vm, in, nonfix, nqs);
	if (!lm_t0_pop(vm, in, &nqs))
		return false;
	if ((nqs & END_MARK) != 0)
		return lm_t0_trap(vm, in, "ARGTYP POSITIVE-FIXNUM M-B NIL", nqs);
	*n = lm_q_pointer(nqs);
	return lm_t0_pop(vm, in, &spec) &&
	    lm_t0_alloc(vm, in, ALLOC_STRUCTURE, spec, *n, false, NULL, a) &&
	    fill(vm, in, *a, *n, nil(vm));
}

/* %ALLOCATE-AND-INITIALIZE (RETURN-DTP HEADER-DTP HEADER WORD2 AREA NQS). */
bool
lm_t0_op_allocate_and_initialize(lm_t *vm, const insn_t *in)
{
	static const char NQS[] = "ARGTYP FIXNUM-GREATER-THAN-1 PP 5";
	lm_q_t nqs, word2, header, hdtp, rdtp;
	lm_vaddr_t a;
	uint32_t n;

	if (!lm_t0_pdl_read(vm, in, vm->state.sp, 0, &nqs))
		return false;
	if (lm_q_data_type(nqs) != LM_DTP_FIX || lm_q_pointer(nqs) < 2u)
		return lm_t0_trap(vm, in, NQS, nqs);
	if (!xallb(vm, in, NQS, &a, &n) || !lm_t0_pop(vm, in, &word2) ||
	    !wr(vm, in, a + 1u, word2) || !lm_t0_pop(vm, in, &header) ||
	    !lm_t0_pop(vm, in, &hdtp) ||
	    !wr(vm, in, a, (header & ~LM_Q_ALL_BUT_POINTER_MASK) |
	    ((hdtp & 0177u) << LM_Q_DATA_TYPE_POS)) ||
	    !lm_t0_pop(vm, in, &rdtp))
		return false;
	vm->state.t = a | ((rdtp & 0177u) << LM_Q_DATA_TYPE_POS);
	return lm_t0_deliver(vm, in);
}

/* Whether an array type keeps the NIL fill (SKIP-IF-NUMERIC-ARRAY). */
typedef enum { FILL_NIL, FILL_ZERO, FILL_FIX_ZERO, FILL_UNDEFINED } fill_t;

static fill_t
array_fill(uint32_t type)
{
	switch (type) {
	case LM_ART_Q:
	case LM_ART_Q_LIST:
	case LM_ART_STACK_GROUP_HEAD:
	case LM_ART_SPECIAL_PDL:
	case LM_ART_REG_PDL:
		return FILL_NIL;
	case LM_ART_COMPLEX:
		return FILL_FIX_ZERO;
	case LM_ART_ERROR:
		return FILL_UNDEFINED;
	default:
		return type < LM_ARRAY_TYPE_COUNT ? FILL_ZERO : FILL_UNDEFINED;
	}
}

/* %ALLOCATE-AND-INITIALIZE-ARRAY (HEADER INDEX-LENGTH LEADER-LENGTH AREA
 * NQS). */
bool
lm_t0_op_allocate_and_initialize_array(lm_t *vm, const insn_t *in)
{
	lm_q_t lw, iw, header, h;
	lm_vaddr_t a, ha, va;
	uint32_t n, c, i;
	fill_t how;

	if (!xallb(vm, in, "ARGTYP POSITIVE-FIXNUM PP NIL", &a, &n) ||
	    !lm_t0_pop(vm, in, &lw) || !lm_t0_pop(vm, in, &iw) ||
	    !lm_t0_pop(vm, in, &header))
		return false;
	c = lm_q_pointer(lw);
	i = lm_q_pointer(iw);
	h = lm_q_make(0, LM_DTP_ARRAY_HEADER, lm_q_pointer(header));
	ha = a;
	if ((header & LM_ARRAY_LEADER_BIT_MASK) != 0) {
		if (!wr(vm, in, a, lm_q_make(0, LM_DTP_HEADER,
		    set_field(c + 2u, LM_HEADER_TYPE_FIELD_POS,
		    LM_HEADER_TYPE_FIELD_SIZE, LM_HEADER_TYPE_ARRAY_LEADER))) ||
		    !lm_t0_form_address(vm, in, a, c + 1u, &va) ||
		    !wr(vm, in, va, fix(c)) ||
		    !lm_t0_form_address(vm, in, a, c + 2u, &ha))
			return false;
	}
	if (!wr(vm, in, ha, h))
		return false;
	how = array_fill(field(h, LM_ARRAY_TYPE_FIELD_POS,
	    LM_ARRAY_TYPE_FIELD_SIZE));
	if (how == FILL_UNDEFINED)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "%ALLOCATE-AND-INITIALIZE-ARRAY of ART-ERROR or an undefined "
		    "array type (no error-table entry)", NULL, h);
	for (va = ha + 1u; how != FILL_NIL && va < a + n; va++) {
		if (!wr(vm, in, va, how == FILL_FIX_ZERO ? fix(0) : 0))
			return false;
	}
	if ((h & LM_ARRAY_LONG_LENGTH_FLAG_MASK) != 0 &&
	    (!lm_t0_form_address(vm, in, ha, 1, &va) || !wr(vm, in, va, fix(i))))
		return false;
	vm->state.t = lm_q_make(0, LM_DTP_ARRAY_POINTER, ha);
	return lm_t0_deliver(vm, in);
}

/* %MAKE-POINTER (DTP ADDRESS). */
bool
lm_t0_op_make_pointer(lm_t *vm, const insn_t *in)
{
	lm_q_t address, dtp;

	if (!lm_t0_pop(vm, in, &address) || !lm_t0_pop(vm, in, &dtp))
		return false;
	vm->state.t = (typed_pointer(address) & ~LM_Q_DATA_TYPE_MASK) |
	    ((dtp & 037u) << LM_Q_DATA_TYPE_POS);
	return lm_t0_deliver(vm, in);
}

/* %MAKE-POINTER-OFFSET (NEW-DTP POINTER OFFSET). */
bool
lm_t0_op_make_pointer_offset(lm_t *vm, const insn_t *in)
{
	lm_q_t offset, pointer, dtp;
	uint32_t s;

	if (!lm_t0_pop(vm, in, &offset) || !lm_t0_pop(vm, in, &pointer))
		return false;
	s = pointer + typed_pointer(offset);
	if (!lm_t0_pop(vm, in, &dtp))
		return false;
	vm->state.t = (s & ~LM_Q_DATA_TYPE_MASK) |
	    ((dtp & 037u) << LM_Q_DATA_TYPE_POS);
	return lm_t0_deliver(vm, in);
}

/* %GC-CONS-WORK (NQS): no type check (FXUNPK-P-1). */
bool
lm_t0_op_gc_cons_work(lm_t *vm, const insn_t *in)
{
	lm_q_t nqs;
	uint32_t v;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &nqs))
		return false;
	v = lm_q_pointer(nqs);
	if ((v & END_MARK) != 0)
		v |= ~PTR;
	v &= LM_Q_TYPED_POINTER_MASK;
	vm->a_memory[A_CONS_WORK_DONE] += v << 2;
	vm->state.t = nil(vm);
	return lm_t0_deliver(vm, in);
}

/* %GC-SCAV-RESET (REGION). */
bool
lm_t0_op_gc_scav_reset(lm_t *vm, const insn_t *in)
{
	lm_q_t region;
	bool hit;

	if (!nil_t_known(vm, in) || !lm_t0_pop(vm, in, &region))
		return false;
	vm->state.lcons_cache[CACHE_AREA] = 0;
	vm->state.scons_cache[CACHE_AREA] = 0;
	hit = lm_q_pointer(region) == lm_q_pointer(vm->state.scav[SCAV_REGION]);
	if (hit)
		vm->state.scav[SCAV_COUNT] = 0;
	vm->state.t = truth(vm, hit);
	return lm_t0_deliver(vm, in);
}

/* %MAKE-REGION (BITS SIZE): a region linked into no area. */
bool
lm_t0_op_make_region(lm_t *vm, const insn_t *in)
{
	lm_q_t size, bits;
	uint32_t r;

	if (!lm_t0_pop(vm, in, &size) || !lm_t0_pop(vm, in, &bits) ||
	    !make_region(vm, in, false, lm_q_pointer(size), lm_q_pointer(bits),
	    &r))
		return false;
	vm->state.t = fix(r);
	return lm_t0_deliver(vm, in);
}
