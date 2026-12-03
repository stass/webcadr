/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * lm_boot_enter (boot_entry.h): the boot's guest accesses, items B12-B16
 * of docs/boot-contract.md, in that order. Every word is read and written
 * through the funnel with the pager live, so the pager makes the page-ins
 * of the contract's section 4 and the allocator (alloc.c) the cons of
 * B15; nothing here names a page. A stop names no instruction: fef and pc
 * are 0 and the row is the item. A condition on which the microcode
 * would ILLOP is refused with FAULT (contract section 2). Numbers are
 * octal as the contract writes them.
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/address_layout.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/mem.h"
#include "lm/state_layout.h"
#include "lm/word.h"
#include "lm/word_table.h"

#include "boot_entry.h"
#include "interp_internal.h"

/* B12: SCRATCH-PAD-INIT-AREA's words (virtual 1000 up). */
#define SCRATCH_PAD 01000u
#define SCRATCH_PAD_WORDS 5u     /* A-INITIAL-FEF .. A-SG-STATE */
#define SCRATCH_DEFAULT_AREA 01021u
#define SCRATCH_AMCENT 01031u

/*
 * B14: the stack-group leader words (profiles/100/sg.json `leader`,
 * STACK-GROUP-HEAD-LEADER-QS); leader word i is at the stack group's
 * address - 2 - i.
 */
#define SG_REGULAR_PDL 1u
#define SG_REGULAR_PDL_LIMIT 2u
#define SG_SPECIAL_PDL 3u
#define SG_SPECIAL_PDL_LIMIT 4u
#define SG_LEADER_OFFSET 2u

/* B16: the call, exit and entry states, then the function. */
#define FRAME_WORDS 4u

_Static_assert(LM_AM_A_SG_STATE - LM_AM_A_INITIAL_FEF + 1u == SCRATCH_PAD_WORDS,
    "B12: words 1000-1004 are A 44-50");

/*
 * Each step's accesses stop with the step's sentence; `in` names the item
 * as the report's row.
 */
static bool
read_raw(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *q)
{
	lm_mem_status_t s = lm_mem_read(va, q);

	return s == LM_MEM_OK || lm_t0_mem_stop(vm, in, s, in->row);
}

static bool
read_kind(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_access_kind_t kind,
    lm_q_t *q, lm_vaddr_t *where)
{
	lm_mem_status_t s = lm_mem_read_typed(va, kind, q, where);

	return s == LM_MEM_OK || lm_t0_mem_stop(vm, in, s, in->row);
}

static bool
write_raw(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t q)
{
	lm_mem_status_t s = lm_mem_write(va, q);

	return s == LM_MEM_OK || lm_t0_mem_stop(vm, in, s, in->row);
}

/* B12. */
static bool
scratch_pad(lm_t *vm)
{
	const insn_t in = { .row = "B12: reading the scratch-pad words stopped" };
	lm_q_t *a = vm->a_memory, q;

	if (!read_raw(vm, &in, SCRATCH_AMCENT, &q))
		return false;
	a[LM_AM_A_AMCENT] = typed_pointer(q);
	if (!read_raw(vm, &in, SCRATCH_DEFAULT_AREA, &q))
		return false;
	a[LM_AM_A_CNSADF] = typed_pointer(q);
	a[LM_AM_A_NUM_CNSADF] = typed_pointer(q);
	a[LM_AM_A_BACKGROUND_CONS_AREA] = typed_pointer(q);
	for (uint32_t i = 0; i < SCRATCH_PAD_WORDS; i++) {
		if (!read_kind(vm, &in, SCRATCH_PAD + i, LM_KIND_TRANSPORT, &q,
		    NULL))
			return false;
		a[LM_AM_A_INITIAL_FEF + i] = q;
	}
	return true;
}

/* B13: the function cell word 1000 points to. */
static bool
initial_function(lm_t *vm)
{
	const insn_t in = { .row = "B13: reading the initial function stopped" };

	return read_kind(vm, &in, lm_q_pointer(vm->a_memory[LM_AM_A_INITIAL_FEF]),
	    LM_KIND_TRANSPORT, &vm->a_memory[LM_AM_A_INITIAL_FEF], NULL);
}

/*
 * B14, GAHD1: the data origin *o and length *s of the array `array`
 * points to.
 */
static bool
array_bounds(lm_t *vm, const insn_t *in, lm_q_t array, uint32_t *o,
    uint32_t *s)
{
	lm_q_t header, word;
	lm_vaddr_t h;
	uint32_t d;

	if (!read_kind(vm, in, lm_q_pointer(array), LM_KIND_TRANSPORT_HEADER,
	    &header, &h))
		return false;
	if (lm_q_data_type(header) != LM_DTP_ARRAY_HEADER)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT, "B14: a PDL array's "
		    "header is not a DTP-ARRAY-HEADER (ILLOP)", NULL, header);
	d = LM_FIELD_GET(header, ARRAY_NUMBER_DIMENSIONS);
	*o = h + d + (d == 0 ? 1u : 0u);
	if ((header & LM_ARRAY_LONG_LENGTH_FLAG_MASK) == 0) {
		*s = LM_FIELD_GET(header, ARRAY_INDEX_LENGTH_IF_SHORT);
		return true;
	}
	*o += 1u;
	if (!read_raw(vm, in, h + 1u, &word))
		return false;
	*s = lm_q_pointer(word);
	return true;
}

/*
 * B14: a PDL from its leader words: the array word read through the
 * transporter, its header decoded, then the limit word, a plain read.
 * *o is the origin, *lim the origin plus the smaller of the length and
 * the limit, and *end the origin plus the length (A-QLBNDRH for the
 * special PDL). *lim and *end are exclusive: each is the first address
 * past its words (state contract section 3). A leader below address 0
 * wraps to an address the funnel refuses.
 */
static bool
pdl_bounds(lm_t *vm, const insn_t *in, lm_vaddr_t g, uint32_t array_index,
    uint32_t limit_index, uint32_t *o, uint32_t *lim, uint64_t *end)
{
	lm_q_t array, limit;
	uint32_t s, m;

	if (!read_kind(vm, in, g - SG_LEADER_OFFSET - array_index,
	    LM_KIND_TRANSPORT, &array, NULL) ||
	    !array_bounds(vm, in, array, o, &s) ||
	    !read_raw(vm, in, g - SG_LEADER_OFFSET - limit_index, &limit))
		return false;
	m = lm_q_pointer(limit);
	*lim = *o + (s < m ? s : m);
	*end = (uint64_t)*o + s;
	return true;
}

/* B14: the initial stack group's PDLs give the PDL facts and sb. */
static bool
stack_group(lm_t *vm)
{
	const insn_t in = { .row = "B14: loading the initial stack group stopped" };
	lm_q_t sg = vm->a_memory[LM_AM_A_QISTKG];
	lm_vaddr_t g = lm_q_pointer(sg);
	uint32_t o, lim, bo, blim;
	uint64_t end, bend; /* end, the regular array's, is computed and unused */

	vm->a_memory[LM_AM_A_QCSTKG] = sg;
	if (lm_q_data_type(sg) != LM_DTP_STACK_GROUP)
		return lm_t0_stop_at(vm, &in, LM_STOP_FAULT, "B14: A-QISTKG is "
		    "not a DTP-STACK-GROUP (ILLOP)", NULL, sg);
	if (!pdl_bounds(vm, &in, g, SG_REGULAR_PDL, SG_REGULAR_PDL_LIMIT, &o,
	    &lim, &end) ||
	    !pdl_bounds(vm, &in, g, SG_SPECIAL_PDL, SG_SPECIAL_PDL_LIMIT, &bo,
	    &blim, &bend))
		return false;
	/* lm_run's entry check refuses these too (state_valid); refused here
	 * so B16 never writes past the paged space. */
	if (lim > LM_PAGED_LIMIT || bend > LM_PAGED_LIMIT)
		return lm_t0_stop_at(vm, &in, LM_STOP_FAULT, "B14: a PDL runs "
		    "past the paged space", NULL,
		    lim > LM_PAGED_LIMIT ? lim : (lm_q_t)bend);
	vm->pdl_origin = o;
	vm->pdl_limit = lim;
	vm->special_pdl_origin = bo;
	vm->special_pdl_limit = blim;
	vm->special_pdl_end = (lm_vaddr_t)bend;
	vm->state.sb = bo - 1u;
	return true;
}

/* B15: A-FLOATING-ZERO, the flonum 0.0 consed in A-NUM-CNSADF's area. */
static bool
floating_zero(lm_t *vm)
{
	const insn_t in = { .row = "B15: consing A-FLOATING-ZERO stopped" };
	lm_vaddr_t a;

	if (!lm_t0_alloc(vm, &in, ALLOC_STRUCTURE,
	    vm->a_memory[LM_AM_A_NUM_CNSADF], 2, false, NULL, &a) ||
	    !write_raw(vm, &in, a, lm_q_make(LM_CDR_NEXT, LM_DTP_HEADER,
	    LM_HEADER_TYPE_FLONUM << LM_HEADER_TYPE_FIELD_POS)) ||
	    !write_raw(vm, &in, a + 1u, lm_q_make(LM_CDR_NIL, LM_DTP_FIX, 0)))
		return false;
	vm->state.t = lm_q_make(LM_CDR_NORMAL, LM_DTP_EXTENDED_NUMBER, a);
	return true;
}

/* B16 (QLENX): the first frame, entering the initial function. */
static bool
first_frame(lm_t *vm)
{
	const insn_t in = { .row = "B16: entering the initial function stopped" };
	lm_q_t fef = vm->a_memory[LM_AM_A_INITIAL_FEF], header;
	lm_vaddr_t p = vm->pdl_origin;

	if ((uint64_t)p + FRAME_WORDS > vm->pdl_limit)
		return lm_t0_stop_at(vm, &in, LM_STOP_FAULT, "B16: the first "
		    "frame does not fit the regular PDL", NULL, vm->pdl_limit);
	for (uint32_t i = 0; i < FRAME_WORDS - 1u; i++)
		if (!write_raw(vm, &in, p + i, lm_q_make(LM_CDR_NORMAL, LM_DTP_FIX,
		    0)))
			return false;
	if (!write_raw(vm, &in, p + FRAME_WORDS - 1u, fef))
		return false;
	if (lm_q_data_type(fef) != LM_DTP_FEF_POINTER)
		return lm_t0_stop_at(vm, &in, LM_STOP_FAULT, "B16: A-INITIAL-FEF "
		    "is not a DTP-FEF-POINTER (ILLOP)", NULL, fef);
	if (!read_kind(vm, &in, lm_q_pointer(fef), LM_KIND_TRANSPORT_HEADER,
	    &header, NULL))
		return false;
	vm->state.fef = fef;
	vm->state.pc = LM_FIELD_GET(header, FEFH_PC);
	vm->state.ap = p + FRAME_WORDS - 1u;
	vm->state.ipmark = vm->state.ap;
	vm->state.sp = vm->state.ap;
	return true;
}

bool
lm_boot_enter(lm_t *vm)
{
	return scratch_pad(vm) && initial_function(vm) && stack_group(vm) &&
	    floating_zero(vm) && first_frame(vm);
}
