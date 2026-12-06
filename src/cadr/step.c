/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * One microinstruction step (docs/machine-contract.md sections 2 to 7,
 * with the instruction stream of 10.2 and the map mark of 8.11).
 *
 * lm_step() follows the twelve rules of contract 2.1 in order; each is
 * marked below by its number. The word is checked for every stop form of
 * contract 2.3, and against a due stream advance (10.2), before the step
 * has any effect, so a word that stops leaves the machine exactly as it
 * was. Memory cycles, the map, the bus
 * reset and the interrupt request are reached only through the bus
 * interface of lm/cadr_bus.h.
 */

#include <stddef.h>

#include "lm/cadr.h"
#include "lm/t1_seed.h"
#include "step.h"

#define BIT(n) (UINT32_C(1) << (n))
#define UPC_MASK LM_CADR_INDEX_MASK(LM_CADR_CONTROL_STORE_INDEX_BITS)
#define SPC_MASK LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_INDEX_BITS)
#define SPC_WORD_MASK LM_CADR_INDEX_MASK(LM_CADR_SPC_STACK_WORD_BITS)
/* The bits a dispatch word keeps: R, P, N and the target, below parity. */
#define DMEM_DATA_MASK LM_CADR_INDEX_MASK(LM_CADR_DMEM_PARITY_POS)
#define SIGN_BIT BIT(31)

/* spc_stack word: bit 14 marks the main loop's return address (7.2). */
#define SPC_ADVANCE BIT(14)
/* transfer_types RETURN: the bit of T a return sets when the advance it makes due will not fetch. */
#define RETURN_NO_FETCH BIT(1)
/* transfer_types WRITE-I-MEM: A[15-0] over M in the control-store word. */
#define CS_WRITE_A_MASK UINT32_C(0xffff)
/* dispatch map_select: the level-2 bits dispatch_map 1 and 2 choose. */
#define MAP_SELECT_1 BIT(18)
#define MAP_SELECT_2 BIT(19)
/* map map_write_fields: VMA bits 26 and 25 enable the level-1 and level-2 writes. */
#define VMA_MAP_LEVEL_1 BIT(LM_CADR_MAPWRITE_LEVEL_1_ENABLE_POS)
#define VMA_MAP_LEVEL_2 BIT(LM_CADR_MAPWRITE_LEVEL_2_ENABLE_POS)

#define IC_BYTE_MODE BIT(LM_CADR_IC_BYTE_MODE_POS)
#define IC_INTERRUPT_ENABLE BIT(LM_CADR_IC_INTERRUPT_ENABLE_POS)
#define IC_SEQUENCE_BREAK BIT(LM_CADR_IC_SEQUENCE_BREAK_POS)

/*
 * A body or helper that has one call in T0's step but is also reached
 * from an operation's entry (the operations, below): the compiler copies
 * it into both, so the entry's call does not turn it into a call in T0's
 * step. A helper T0's step calls from several places of its own, such as
 * write_destination() or advance(), stays a function and is not marked.
 */
#define STEP_INLINE static inline __attribute__((always_inline))

_Static_assert(LM_CADR_SPC_STACK_WORD_BITS > LM_CADR_CONTROL_STORE_INDEX_BITS,
               "an SPC word holds a return address and the advance bit");
_Static_assert(LM_CADR_XFER_BRANCH == 0 && LM_CADR_XFER_CALL == 1 && LM_CADR_XFER_RETURN == 2 &&
                   LM_CADR_XFER_FALL_THROUGH == 3,
               "a transfer type is R over P");
_Static_assert(LM_CADR_DMEM_N_SIZE == 1 && LM_CADR_DMEM_P_SIZE == 1 && LM_CADR_DMEM_R_SIZE == 1,
               "N, P and R are single bits of a dispatch word");
_Static_assert(LM_CADR_DMEM_TARGET_SIZE == LM_CADR_CONTROL_STORE_INDEX_BITS,
               "a dispatch target addresses the whole control store");
_Static_assert(LM_CADR_F_DISPATCH_ADDRESS_SIZE == LM_CADR_DISPATCH_MEMORY_INDEX_BITS,
               "a dispatch address addresses the whole dispatch memory");
_Static_assert(LM_CADR_F_JUMP_NEW_PC_SIZE == LM_CADR_CONTROL_STORE_INDEX_BITS,
               "a JUMP target addresses the whole control store");

/*
 * The working values (step.h) are one step's, or one block's in compiled
 * code. Nothing in them outlives lm_step() or lm_cadr_retire(): what the
 * next step needs is written to the machine or the measurement structure.
 */
#if defined(__wasm32__)
/* T1's interface table states the layout compiled code reaches (design-ucode-compiler 5.2, 6.2). */
#define T1_WORKING_FIELD(name, member, offset, width) \
	_Static_assert(offsetof(step_t, member) == (offset) && sizeof(((step_t *)0)->member) == (width), \
	               "T1 ABI: working value " #name);
LM_T1_WORKING_FIELDS(T1_WORKING_FIELD)
#undef T1_WORKING_FIELD
_Static_assert(sizeof(step_t) == LM_T1_WORKING_SIZE, "T1 ABI: the working values' size");
#endif

static lm_cadr_status_t
stop_step(step_t *s, lm_cadr_status_t status, lm_cadr_cause_t cause)
{
	*s->stop = (lm_cadr_stop_t){
	    .status = status, .cause = cause, .upc = s->pc, .word = s->word};
	return status;
}

/* Names the access in a report stop_step() made. */
static void
report_access(lm_cadr_stop_t *stop, lm_cadr_request_t request, const lm_cadr_access_t *access)
{
	stop->request = request;
	stop->access = *access;
}

/*
 * 8.11: the requests that read the map through MD in the step's own cycle
 * (source 9, a map dispatch). A started cycle and a map write reach the
 * map a cycle later, when the previous step's write has landed.
 */
static bool
uses_map(lm_cadr_request_t request)
{
	switch (request) {
	case LM_CADR_REQUEST_MAP_DATA:
	case LM_CADR_REQUEST_MAP_LEVEL_2:
		return true;
	case LM_CADR_REQUEST_READ:
	case LM_CADR_REQUEST_WRITE:
	case LM_CADR_REQUEST_MAP_WRITE:
	case LM_CADR_REQUEST_NONE:
	case LM_CADR_REQUEST_BUS_RESET:
	case LM_CADR_REQUEST_INTERRUPT:
		return false;
	}
	return false;
}

/*
 * A request of the memory side. An access that stops (8.12) is recorded,
 * the first only, and the step goes on; false means a FAULT ended it.
 * *value is written on every path: 0 unless the bus answered OK.
 */
STEP_INLINE bool
bus_request(step_t *s, lm_cadr_request_t request, uint32_t *value)
{
	uint32_t answer = 0;
	lm_cadr_access_t access = {0};

	if (uses_map(request))
		s->map_used = true;
	if (value != NULL && !LM_T1_SEED(STOPPED_ACCESS_KEEPS_VALUE))
		*value = 0;
	switch (s->bus->call(s->bus->context, s->m, request, &answer, &access)) {
	case LM_CADR_BUS_OK:
		if (request == LM_CADR_REQUEST_READ) {
			/* 8.4: the word is in flight, replacing any other. */
			s->m->pending.md_due = 2;
			s->m->pending.md_word = answer;
		}
		if (value != NULL)
			*value = answer;
		return true;
	case LM_CADR_BUS_UNIMPLEMENTED:
		/* The access did nothing; a read puts nothing in flight. */
		if (!s->access_stopped) {
			s->access_stopped = true;
			s->first_request = request;
			s->first_access = access;
		}
		return true;
	default: /* LM_CADR_BUS_FAULT */
		stop_step(s, LM_CADR_FAULT, LM_CADR_CAUSE_ACCESS);
		report_access(s->stop, request, &access);
		return false;
	}
}

/* The stop forms of contract 2.3 */

/* Functional sources 4, 14-19 and 23-31 (S2). */
static bool
is_stop_source(uint32_t code)
{
	return code == LM_CADR_MSRC_ILLEGAL_4 || (code >= 14 && code <= 19) || code >= 23;
}

/* Functional destinations 3-7, 20-23 and 28-31 (S4). */
static bool
is_stop_destination(uint32_t code)
{
	return (code >= 3 && code <= 7) || (code >= 20 && code <= 23) || code >= 28;
}

#define FORM(name) (UINT32_C(1) << LM_CADR_FORM_##name)

_Static_assert(LM_CADR_FORMS <= 32, "a form set fits in 32 bits");

/*
 * The census forms (lm_cadr_form_t) the word has, one bit each. The stop
 * forms of contract 2.3 are derived from this one classification.
 */
static uint32_t
word_forms(const lm_cadr_fields_t *f, uint64_t word)
{
	bool alu = f->opcode == LM_CADR_CLASS_ALU;
	bool alu_or_byte = alu || f->opcode == LM_CADR_CLASS_BYTE;
	bool jump = f->opcode == LM_CADR_CLASS_JUMP;
	bool dispatch = f->opcode == LM_CADR_CLASS_DISPATCH;
	bool writes_functional = alu_or_byte && !f->dest_a_select && !f->dest_unused_24;
	bool reads = f->m_functional != 0;
	uint32_t forms = 0;

	if (f->statistics)
		forms |= FORM(STATISTICS);
	if (reads && is_stop_source(f->m_address))
		forms |= FORM(M_SOURCE);
	if (alu_or_byte && f->dest_unused_24)
		forms |= FORM(DEST_UNUSED_24);
	if (writes_functional && is_stop_destination(f->dest_functional))
		forms |= FORM(DEST_FUNCTIONAL);
	if (writes_functional && f->dest_functional == LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH &&
	    reads && f->m_address == LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP)
		forms |= FORM(POP_AND_PUSH);
	if (jump && f->jump_transfer != LM_CADR_XFER_WRITE_I_MEM && f->jump_test_kind &&
	    (f->jump_test == LM_CADR_JCOND_ILLEGAL_0 || f->jump_test > LM_CADR_JCOND_JUMP_ALWAYS))
		forms |= FORM(JUMP_TEST);
	if (f->popj &&
	    ((dispatch && f->misc == LM_CADR_MISC_WRITE_DISPATCH_RAM) ||
	     (jump && f->jump_transfer == LM_CADR_XFER_WRITE_I_MEM) ||
	     (reads && f->m_address == LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP) ||
	     (writes_functional && f->dest_functional == LM_CADR_DEST_MICRO_STACK_DATA_PUSH)))
		forms |= FORM(POPJ);
	if (f->unused_47)
		forms |= FORM(UNUSED_47);
	if (reads && f->m_address == LM_CADR_MSRC_C_OPC_BUFFER)
		forms |= FORM(M_SOURCE_OPC);
	if (f->opcode == LM_CADR_CLASS_BYTE && f->byte_mode == LM_CADR_BYTE_MODE_UNNAMED_0)
		forms |= FORM(BYTE_MODE_0);
	if (jump && !f->jump_test_kind && f->misc == LM_CADR_MISC_INSTRUCTION_STREAM)
		forms |= FORM(JUMP_BIT_MISC_3);
	if (!jump && f->misc == LM_CADR_MISC_HALT_CONS)
		forms |= FORM(MISC_1);
	if (dispatch && f->misc == LM_CADR_MISC_WRITE_DISPATCH_RAM && f->dispatch_length != 0)
		forms |= FORM(DMEM_WRITE_LENGTH);
	if (alu && f->output_bus == LM_CADR_OBUS_BYTE_EXTRACTOR && word != 0)
		forms |= FORM(OUTPUT_BUS_0);
	if (alu && f->alu_unused_9)
		forms |= FORM(ALU_UNUSED_9);
	if (dispatch && f->dispatch_unused_23)
		forms |= FORM(DISPATCH_UNUSED_23);
	return forms;
}

/*
 * The first form S1 to S7 among the forms of the word f decodes, or
 * LM_CADR_CAUSE_NONE. Form DEST_UNUSED_24 is bit 24 of any ALU or BYTE
 * destination, as the census counts it; it stops (S3) only with
 * dest_a_select clear, since with bit 25 set bit 24 has no effect (4.2).
 */
static lm_cadr_cause_t
stop_form(const lm_cadr_fields_t *f, uint32_t forms)
{
	if (forms & FORM(STATISTICS))
		return LM_CADR_CAUSE_S1_STATISTICS;
	if (forms & FORM(M_SOURCE))
		return LM_CADR_CAUSE_S2_M_SOURCE;
	if ((forms & FORM(DEST_UNUSED_24)) && !f->dest_a_select)
		return LM_CADR_CAUSE_S3_DEST_UNUSED_24;
	if (forms & FORM(DEST_FUNCTIONAL))
		return LM_CADR_CAUSE_S4_DEST_FUNCTIONAL;
	if (forms & FORM(POP_AND_PUSH))
		return LM_CADR_CAUSE_S5_POP_AND_PUSH;
	if (forms & FORM(JUMP_TEST))
		return LM_CADR_CAUSE_S6_JUMP_TEST;
	if (forms & FORM(POPJ))
		return LM_CADR_CAUSE_S7_POPJ;
	return LM_CADR_CAUSE_NONE;
}

/*
 * 2.1 step 2, 10.2: with an advance due, a word that writes LC, or that
 * starts a memory cycle while the advance fetches, stops before the step
 * has any effect. Only an ALU or BYTE word writes a destination.
 */
static bool
due_advance_conflict(const lm_cadr_fields_t *f, bool need_fetch)
{
	bool writes_functional = (f->opcode == LM_CADR_CLASS_ALU || f->opcode == LM_CADR_CLASS_BYTE) &&
	                         !f->dest_a_select && !f->dest_unused_24;

	if (!writes_functional)
		return false;
	switch (f->dest_functional) {
	case LM_CADR_DEST_LOCATION_COUNTER:
		return true;
	case LM_CADR_DEST_VMA_START_READ:
	case LM_CADR_DEST_MD_START_READ:
	case LM_CADR_DEST_VMA_START_WRITE:
	case LM_CADR_DEST_MD_START_WRITE:
		return need_fetch;
	default:
		return false;
	}
}

/* 7.4 rule 6, 7.7: a DISPATCH that advances the stream of its own. */
static bool
dispatch_advances(const lm_cadr_fields_t *f)
{
	return f->opcode == LM_CADR_CLASS_DISPATCH && f->misc != LM_CADR_MISC_WRITE_DISPATCH_RAM &&
	       f->dispatch_advance_stream;
}

lm_cadr_word_class_t
lm_cadr_word_class(uint64_t word)
{
	lm_cadr_fields_t f = lm_cadr_decode(word);
	uint32_t forms = word_forms(&f, word);

	return (lm_cadr_word_class_t){
	    .forms = forms,
	    .stop = stop_form(&f, forms),
	    .reserved_source = f.m_functional &&
	                       (f.m_address == LM_CADR_MSRC_RESERVED_13 ||
	                        f.m_address == LM_CADR_MSRC_RESERVED_22)};
}

/*
 * H12 (engine 4.5): counts each form the executing word has that the
 * word as fetched, before OA modification, does not.
 */
static void
count_h12(lm_cadr_measure_t *measure, uint64_t fetched, uint32_t forms)
{
	lm_cadr_fields_t f = lm_cadr_decode(fetched);
	uint32_t built = forms & ~word_forms(&f, fetched);

	for (uint32_t i = 0; i < LM_CADR_FORMS; i++)
		if (built & (UINT32_C(1) << i))
			measure->h12[i]++;
}

/* The SPC stack (7.1) */

static void
spc_push(step_t *s, uint32_t value)
{
	lm_cadr_t *m = s->m;

	m->spc_pointer = (m->spc_pointer + 1u) & SPC_MASK;
	*lm_cadr_spc(m, m->spc_pointer) = value & SPC_WORD_MASK;
	s->marks.spc_marked = true;
	s->marks.spc_mark = m->spc_pointer;
}

static uint32_t
spc_pop(lm_cadr_t *m)
{
	uint32_t value = *lm_cadr_spc(m, m->spc_pointer);

	m->spc_pointer = (m->spc_pointer - 1u) & SPC_MASK;
	return value;
}

/*
 * The advance of the instruction stream (10.2), made at the end of the
 * step from LC, need-fetch and byte mode as the step began: LC moves on
 * one unit; if need-fetch was set, the word LC pointed at is fetched by a
 * read, whose VMA replaces one the step wrote. Nothing else in an
 * advancing step changes LC or need-fetch: a DISPATCH writes no
 * destination, and an LC write in a due step stops (due_advance_conflict()).
 */
static bool
advance(step_t *s)
{
	lm_cadr_t *m = s->m;
	uint32_t old = s->lc & LM_CADR_LC_MASK;

	m->lc = (old + (s->bytes ? 1u : 2u)) & LM_CADR_LC_MASK;
	if (s->need_fetch) {
		m->need_fetch = false;
		m->vma = old >> 2;
		if (!bus_request(s, LM_CADR_REQUEST_READ, NULL))
			return false;
	}
	/* Need-fetch: the new LC is at the first unit of a word. */
	m->need_fetch = (m->lc & (s->bytes ? 3u : 2u)) == 0;
	return true;
}

/* Call and return (7.2) */

/*
 * The pushed word is (unpc - n - b) mod 16384: a 14-bit address with the
 * software bits (18-14) zero.
 */
static void
call(step_t *s, uint32_t n, uint32_t b, uint32_t target)
{
	lm_cadr_pending_t *p = &s->m->pending;

	spc_push(s, (p->unpc - n - b) & UPC_MASK);
	p->unpc = target & UPC_MASK;
	if (n)
		p->inhibit = true;
}

/*
 * 7.2 rule 3: a return through a main-loop address sets bit 1 of the
 * target when need-fetch is clear, as this step's destinations left it
 * and before any advance this step makes at its end, and makes the
 * advance due at the end of the next step.
 */
static void
transfer_return(step_t *s)
{
	lm_cadr_t *m = s->m;
	uint32_t x = spc_pop(m);
	uint32_t target = x & UPC_MASK;

	if (x & SPC_ADVANCE) {
		if (!m->need_fetch)
			target |= RETURN_NO_FETCH;
		m->pending.advance_due = true;
	}
	m->pending.unpc = target;
}

/*
 * The rotation count of BYTE and DISPATCH (6.1): the word's, or with misc
 * 3 the one that selects the unit of the instruction stream LC names.
 */
static uint32_t
rotation_count(const lm_cadr_t *m, const lm_cadr_fields_t *f)
{
	uint32_t lc0 = m->lc & 1u, lc1 = (m->lc >> 1) & 1u;

	if (f->misc != LM_CADR_MISC_INSTRUCTION_STREAM)
		return f->rotation;
	if (m->interrupt_control & IC_BYTE_MODE)
		return f->rotation ^ (lc0 << 3) ^ ((lc1 ^ lc0) << 4);
	return f->rotation ^ ((lc1 ^ 1u) << 4);
}

/* Sources (2.2, 4.1) */

_Static_assert(UPC_MASK + 1u == LM_CADR_CONTROL_STORE_WORDS, "`this` indexes a slot of lm_cadr_address_counts_t");

/* Adds one to the H18 count and, when the host attached them, to the executing address's. */
static void
add_h18(const step_t *s)
{
	lm_cadr_address_counts_t *by_address = s->measure->h18_by_address;

	s->measure->h18++;
	if (by_address != NULL)
		(s->executed.prom ? by_address->prom : by_address->control)[s->pc]++;
}

/*
 * The H18 count (2.4): a read of the word the previous step wrote. It is
 * taken before the read because a pop moves the pointer it reads at.
 */
static void
count_h18(step_t *s, const lm_cadr_fields_t *f)
{
	const lm_cadr_t *m = s->m;
	const lm_cadr_marks_t *last = &s->measure->marks;
	bool stale = false;

	if (!f->m_functional)
		return;
	switch (f->m_address) {
	case LM_CADR_MSRC_C_PDL_BUFFER_INDEX:
		stale = last->pdl_marked && last->pdl_mark == m->pdl_index;
		break;
	case LM_CADR_MSRC_C_PDL_BUFFER_POINTER_POP:
	case LM_CADR_MSRC_C_PDL_BUFFER_POINTER:
		stale = last->pdl_marked && last->pdl_mark == m->pdl_pointer;
		break;
	case LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA:
	case LM_CADR_MSRC_MICRO_STACK_PNTR_AND_DATA_POP:
		stale = last->spc_marked && last->spc_mark == m->spc_pointer;
		break;
	default:
		break;
	}
	if (stale)
		add_h18(s);
}

/*
 * Both sources, written on every path: the M source is 0 where its access
 * stopped or faulted, as a fresh step's working values hold it. A read of
 * A memory has no effect, so it is made after a fault too.
 */
STEP_INLINE bool
read_sources(step_t *s, const lm_cadr_fields_t *f)
{
	lm_cadr_t *m = s->m;
	bool done = true;

	if (!f->m_functional) {
		s->m_value = *lm_cadr_m(m, f->m_address);
	} else if (f->m_address == LM_CADR_MSRC_MEMORY_MAP_DATA) {
		done = bus_request(s, LM_CADR_REQUEST_MAP_DATA, &s->m_value);
	} else if (lm_cadr_read_functional(m, f->m_address, &s->m_value) != LM_CADR_OK) {
		/* stop_form() refused every code read_functional refuses. */
		s->m_value = 0;
		stop_step(s, LM_CADR_FAULT, LM_CADR_CAUSE_INVARIANT);
		done = false;
	}
	s->a_value = *lm_cadr_a(m, f->a_source);
	return done;
}

/* The destination of an ALU or BYTE word (4.2) */

/* The write marks of destinations 8, 9, 10, 13, 19 and 27 (2.4, 8.11). */
static void
mark_destination(step_t *s, uint32_t code)
{
	const lm_cadr_t *m = s->m;

	switch (code) {
	case LM_CADR_DEST_C_PDL_BUFFER_POINTER:
	case LM_CADR_DEST_C_PDL_BUFFER_POINTER_PUSH:
		s->marks.pdl_marked = true;
		s->marks.pdl_mark = m->pdl_pointer;
		break;
	case LM_CADR_DEST_C_PDL_BUFFER_INDEX:
		s->marks.pdl_marked = true;
		s->marks.pdl_mark = m->pdl_index;
		break;
	case LM_CADR_DEST_MICRO_STACK_DATA_PUSH:
		s->marks.spc_marked = true;
		s->marks.spc_mark = m->spc_pointer;
		break;
	case LM_CADR_DEST_VMA_WRITE_MAP:
	case LM_CADR_DEST_MD_WRITE_MAP:
		if (m->vma & (VMA_MAP_LEVEL_1 | VMA_MAP_LEVEL_2))
			s->marks.map_marked = true;
		break;
	default:
		break;
	}
}

static bool
write_destination(step_t *s, const lm_cadr_fields_t *f, uint32_t o)
{
	lm_cadr_t *m = s->m;
	lm_cadr_request_t started;

	s->executed.written = true;
	s->executed.dest = f->destination;
	s->executed.out = o;
	/*
	 * With dest_a_select set, A memory at bits 23-14 is the one write and
	 * dest_unused_24 has no effect; with dest_a_select clear, stop_form()
	 * refused dest_unused_24 set (S3).
	 */
	if (f->dest_a_select) {
		*lm_cadr_a(m, f->dest_a_address) = o;
		return true;
	}
	if (lm_cadr_write_functional(m, f->dest_functional, o, &started) != LM_CADR_OK) {
		/* stop_form() refused every code write_functional refuses. */
		stop_step(s, LM_CADR_FAULT, LM_CADR_CAUSE_INVARIANT);
		return false;
	}
	mark_destination(s, f->dest_functional);
	if (started != LM_CADR_REQUEST_NONE && !bus_request(s, started, NULL))
		return false;
	*lm_cadr_m(m, f->dest_m_address) = o;
	*lm_cadr_a(m, f->dest_m_address) = o;
	return true;
}

/* JUMP (7.3) */

/* Signed 32-bit order: flipping the sign bits makes it the unsigned one. */
static bool
signed_less(uint32_t x, uint32_t y)
{
	return (x ^ SIGN_BIT) < (y ^ SIGN_BIT);
}

/*
 * A condition of jump_test_kind 1 on the sources m_value and a_value;
 * jump_test is 1-7 (S6 refused the rest).
 */
STEP_INLINE bool
jump_condition(step_t *s, const lm_cadr_fields_t *f, uint32_t m_value, uint32_t a_value, bool *condition)
{
	lm_cadr_t *m = s->m;
	uint32_t interrupt = 0;

	switch (f->jump_test) {
	case LM_CADR_JCOND_JUMP_LESS_THAN:
		*condition = signed_less(m_value, a_value);
		return true;
	case LM_CADR_JCOND_JUMP_LESS_OR_EQUAL:
		*condition = !signed_less(a_value, m_value);
		return true;
	case LM_CADR_JCOND_JUMP_EQUAL:
		*condition = m_value == a_value;
		return true;
	case LM_CADR_JCOND_JUMP_ON_PAGE_FAULT:
		*condition = m->page_fault;
		return true;
	case LM_CADR_JCOND_JUMP_ON_PAGE_FAULT_OR_INTERRUPT_PENDING:
	case LM_CADR_JCOND_JUMP_ON_PAGE_FAULT_OR_INTERRUPT_PENDING_OR_SEQUENCE_BREAK:
		/* The request counts only while interrupts are enabled (10.4). */
		if ((m->interrupt_control & IC_INTERRUPT_ENABLE) &&
		    !bus_request(s, LM_CADR_REQUEST_INTERRUPT, &interrupt))
			return false;
		*condition = m->page_fault || interrupt != 0 ||
		             (f->jump_test != LM_CADR_JCOND_JUMP_ON_PAGE_FAULT_OR_INTERRUPT_PENDING &&
		              (m->interrupt_control & IC_SEQUENCE_BREAK));
		return true;
	default: /* LM_CADR_JCOND_JUMP_ALWAYS */
		*condition = true;
		return true;
	}
}

/*
 * The control-store write (7.6): the word is stored at the end of the
 * next step. The push and pop leave the pointer where it was and unpc in
 * the word above it.
 */
static void
request_control_store_write(step_t *s, const lm_cadr_fields_t *f)
{
	lm_cadr_pending_t *p = &s->m->pending;

	p->cs_write_due = true;
	p->cs_write_address = f->jump_new_pc & UPC_MASK;
	p->cs_write_word = ((uint64_t)(s->a_value & CS_WRITE_A_MASK) << 32) | s->m_value;
	spc_push(s, p->unpc);
	(void)spc_pop(s->m);
}

/*
 * The transfer of a taken JUMP: its branch, call or return, each
 * inhibiting the next step for the N bit. A control-store write is no
 * transfer; execute() makes it without the condition, so here it is a
 * broken invariant.
 */
STEP_INLINE bool
jump_transfer(step_t *s, const lm_cadr_fields_t *f)
{
	lm_cadr_pending_t *p = &s->m->pending;

	switch (f->jump_transfer) {
	case LM_CADR_XFER_BRANCH:
		p->unpc = f->jump_new_pc & UPC_MASK;
		if (f->jump_n)
			p->inhibit = true;
		return true;
	case LM_CADR_XFER_CALL:
		call(s, f->jump_n, 0, f->jump_new_pc);
		return true;
	case LM_CADR_XFER_RETURN:
		transfer_return(s);
		if (f->jump_n)
			p->inhibit = true;
		return true;
	default: /* LM_CADR_XFER_WRITE_I_MEM */
		stop_step(s, LM_CADR_FAULT, LM_CADR_CAUSE_INVARIANT);
		return false;
	}
}

/* DISPATCH (7.4, 7.7) */

/*
 * The dispatch on m_value, or the dispatch-memory write of a_value;
 * *transferred says whether the dispatch word's transfer cancels the POPJ
 * bit (every type but fall-through).
 */
STEP_INLINE bool
dispatch(step_t *s, const lm_cadr_fields_t *f, uint32_t m_value, uint32_t a_value, bool *transferred)
{
	lm_cadr_t *m = s->m;
	lm_cadr_pending_t *p = &m->pending;

	*transferred = false;
	if (f->misc == LM_CADR_MISC_WRITE_DISPATCH_RAM) {
		*lm_cadr_dmem(m, f->dispatch_address) = a_value & DMEM_DATA_MASK;
		return true;
	}

	uint32_t byte = lm_cadr_rotate(m_value, rotation_count(m, f)) &
	                LM_CADR_INDEX_MASK(f->dispatch_length);
	uint32_t address = f->dispatch_address | byte;

	if (f->dispatch_map) {
		uint32_t entry = 0;
		uint32_t select = ((f->dispatch_map & 1u) ? MAP_SELECT_1 : 0) |
		                  ((f->dispatch_map & 2u) ? MAP_SELECT_2 : 0);

		if (!bus_request(s, LM_CADR_REQUEST_MAP_LEVEL_2, &entry))
			return false;
		address |= (entry & select) ? 1u : 0u;
	}

	uint32_t d = *lm_cadr_dmem(m, address);
	uint32_t target = (d >> LM_CADR_DMEM_TARGET_POS) & UPC_MASK;
	uint32_t n = (d >> LM_CADR_DMEM_N_POS) & 1u;
	uint32_t transfer = (((d >> LM_CADR_DMEM_R_POS) & 1u) << 1) | ((d >> LM_CADR_DMEM_P_POS) & 1u);
	uint32_t b = f->dispatch_push_own_address & n;

	m->dispatch_constant = f->dispatch_constant;
	if (n)
		p->inhibit = true;

	*transferred = transfer != LM_CADR_XFER_FALL_THROUGH;
	switch (transfer) {
	case LM_CADR_XFER_BRANCH:
		p->unpc = target;
		return true;
	case LM_CADR_XFER_CALL:
		call(s, n, b, target);
		return true;
	case LM_CADR_XFER_RETURN:
		transfer_return(s);
		return true;
	default: /* LM_CADR_XFER_FALL_THROUGH */
		p->unpc = (p->unpc - b) & UPC_MASK;
		return true;
	}
}

/*
 * The operations (docs/design-ucode-compiler.md 5.2, 5.3): the parts of
 * execute() that compiled code calls. Each has one body, which takes the
 * fields of the step's word and makes every effect of the operation; a
 * body that can fault returns false then, the stop record written.
 * execute() calls the bodies with the fields step() decoded. The entry
 * compiled code calls, op_*() in lm_t1_ops, decodes s->word, calls the
 * same body and returns its status through the funnel; it has no effect
 * of its own.
 *
 * Operation          Body
 * READ_SOURCES       read_sources()
 * WRITE_DESTINATION  write_destination()
 * JUMP_CONDITION     jump_test()
 * JUMP_TRANSFER      jump_transfer()
 * RETURN             transfer_return()
 * DISPATCH           dispatch_word()
 * ALU                alu()
 * BYTE               byte_extract()
 */

/* RESULT is 1 when the JUMP transfers: its bit test or condition after the word's inversion. */
STEP_INLINE bool
jump_test(step_t *s, const lm_cadr_fields_t *f, uint32_t m_value, uint32_t a_value)
{
	bool condition = false;
	bool done = true;

	if (!f->jump_test_kind)
		condition = (lm_cadr_rotate(m_value, f->jump_test) & 1u) != 0;
	else
		done = jump_condition(s, f, m_value, a_value, &condition);
	if (f->jump_invert)
		condition = !condition;
	s->result = done && condition;
	return done;
}

/*
 * The dispatch, then the POPJ bit's return unless the dispatch
 * transferred, then the stream advance of a DISPATCH that makes one
 * (7.4 rule 6): a step's one advance, whether or not one was also due.
 */
STEP_INLINE bool
dispatch_word(step_t *s, const lm_cadr_fields_t *f, uint32_t m_value, uint32_t a_value)
{
	bool transferred;
	bool done = dispatch(s, f, m_value, a_value, &transferred);

	if (done && f->popj && !transferred)
		transfer_return(s);
	if (done && dispatch_advances(f))
		done = advance(s);
	return done;
}

STEP_INLINE void
alu(step_t *s, const lm_cadr_fields_t *f, uint32_t m_value, uint32_t a_value)
{
	s->result = lm_cadr_alu_word(f, m_value, a_value, &s->m->q);
}

STEP_INLINE void
byte_extract(step_t *s, const lm_cadr_fields_t *f, uint32_t m_value, uint32_t a_value)
{
	s->result = lm_cadr_byte(f->byte_mode, rotation_count(s->m, f), f->byte_length_minus_1, m_value, a_value);
}

/*
 * The funnel (5.3), through which every entry returns: FAULT when the
 * body faulted, the stop record written; EXIT when the step after this one
 * is not quiet, or must wait for the run loop's tests, for a reason the
 * word does not show; CONTINUE otherwise. It tests the state, not the
 * operation that might have changed it, so an operation added later is
 * covered without being named. It only reads, so execute(), which ends
 * the step in any case, does not call it.
 */
static uint32_t
funnel(const step_t *s, bool done)
{
	const lm_cadr_t *m = s->m;

	if (!done)
		return LM_T1_STATUS_FAULT;
	if ((s->access_stopped && !LM_T1_SEED(FUNNEL_ACCESS)) || (m->pending.oa != 0 && !LM_T1_SEED(FUNNEL_OA)) ||
	    (m->pending.advance_due && !LM_T1_SEED(FUNNEL_ADVANCE)) ||
	    (lm_cadr_fetch_code(m->fetch) == NULL && !LM_T1_SEED(FUNNEL_CODE)) ||
	    (lm_cadr_bus_work(s->bus) != s->work && !LM_T1_SEED(FUNNEL_WORK)))
		return LM_T1_STATUS_EXIT;
	return LM_T1_STATUS_CONTINUE;
}

static uint32_t
op_read_sources(step_t *s, uint32_t unused_1, uint32_t unused_2, uint32_t unused_3)
{
	lm_cadr_fields_t f = lm_cadr_decode(s->word);

	(void)unused_1, (void)unused_2, (void)unused_3;
	return funnel(s, read_sources(s, &f));
}

static uint32_t
op_write_destination(step_t *s, uint32_t result, uint32_t unused_2, uint32_t unused_3)
{
	lm_cadr_fields_t f = lm_cadr_decode(s->word);

	(void)unused_2, (void)unused_3;
	return funnel(s, write_destination(s, &f, result));
}

static uint32_t
op_jump_condition(step_t *s, uint32_t m_value, uint32_t a_value, uint32_t unused_3)
{
	lm_cadr_fields_t f = lm_cadr_decode(s->word);

	(void)unused_3;
	return funnel(s, jump_test(s, &f, m_value, a_value));
}

static uint32_t
op_jump_transfer(step_t *s, uint32_t unused_1, uint32_t unused_2, uint32_t unused_3)
{
	lm_cadr_fields_t f = lm_cadr_decode(s->word);

	(void)unused_1, (void)unused_2, (void)unused_3;
	return funnel(s, jump_transfer(s, &f));
}

/* The return of a POPJ bit (7.5), which never inhibits. */
static uint32_t
op_return(step_t *s, uint32_t unused_1, uint32_t unused_2, uint32_t unused_3)
{
	(void)unused_1, (void)unused_2, (void)unused_3;
	transfer_return(s);
	return funnel(s, true);
}

static uint32_t
op_dispatch(step_t *s, uint32_t m_value, uint32_t a_value, uint32_t unused_3)
{
	lm_cadr_fields_t f = lm_cadr_decode(s->word);

	(void)unused_3;
	return funnel(s, dispatch_word(s, &f, m_value, a_value));
}

static uint32_t
op_alu(step_t *s, uint32_t m_value, uint32_t a_value, uint32_t unused_3)
{
	lm_cadr_fields_t f = lm_cadr_decode(s->word);

	(void)unused_3;
	alu(s, &f, m_value, a_value);
	return funnel(s, true);
}

static uint32_t
op_byte(step_t *s, uint32_t m_value, uint32_t a_value, uint32_t unused_3)
{
	lm_cadr_fields_t f = lm_cadr_decode(s->word);

	(void)unused_3;
	byte_extract(s, &f, m_value, a_value);
	return funnel(s, true);
}

/* In the interface table's order; LM_T1_OP_* place each, so a row's position is the table's. */
lm_t1_op_t *const lm_t1_ops[LM_T1_OPERATIONS] = {
    [LM_T1_OP_READ_SOURCES] = op_read_sources,
    [LM_T1_OP_WRITE_DESTINATION] = op_write_destination,
    [LM_T1_OP_JUMP_CONDITION] = op_jump_condition,
    [LM_T1_OP_JUMP_TRANSFER] = op_jump_transfer,
    [LM_T1_OP_RETURN] = op_return,
    [LM_T1_OP_DISPATCH] = op_dispatch,
    [LM_T1_OP_ALU] = op_alu,
    [LM_T1_OP_BYTE] = op_byte,
};
_Static_assert(LM_T1_OPERATIONS == 8, "every operation of the interface table has its function above");

/* Executing a word (2.2) */

/* POPJ (7.5): the return of the word's POPJ bit, if it has one. */
static void
popj(step_t *s, const lm_cadr_fields_t *f)
{
	if (f->popj)
		transfer_return(s);
}

/*
 * The word's class through the operations' bodies, in the order compiled
 * code calls the operations (5.5); false on a fault.
 */
static bool
execute(step_t *s, const lm_cadr_fields_t *f)
{
	count_h18(s, f);
	if (!read_sources(s, f))
		return false;
	switch (f->opcode) {
	case LM_CADR_CLASS_ALU:
		alu(s, f, s->m_value, s->a_value);
		if (!write_destination(s, f, s->result))
			return false;
		popj(s, f);
		return true;
	case LM_CADR_CLASS_BYTE:
		byte_extract(s, f, s->m_value, s->a_value);
		if (!write_destination(s, f, s->result))
			return false;
		popj(s, f);
		return true;
	case LM_CADR_CLASS_JUMP:
		if (f->jump_transfer == LM_CADR_XFER_WRITE_I_MEM) {
			/* No condition, and no POPJ bit: S7 refused one. */
			request_control_store_write(s, f);
			return true;
		}
		if (!jump_test(s, f, s->m_value, s->a_value))
			return false;
		/* A taken JUMP cancels its POPJ bit. */
		if (s->result)
			return jump_transfer(s, f);
		popj(s, f);
		return true;
	default: /* LM_CADR_CLASS_DISPATCH, whose body makes its own POPJ */
		return dispatch_word(s, f, s->m_value, s->a_value);
	}
}

/*
 * H14 (engine 4.5): what an executed word did to OA, the control store
 * and dispatch memory, counted in its space; a write by a control-store
 * word is also logged with its step while the log has room.
 */
static void
count_h14(const step_t *s, const lm_cadr_fields_t *f, lm_cadr_h14_t *h14)
{
	bool prom = s->executed.prom;
	lm_cadr_h14_write_t write = {.step = s->m->counts.steps, .pc = s->pc};

	h14->executed++;
	if (s->oa != 0)
		(prom ? h14->oa_modified.prom : h14->oa_modified.control)[s->pc]++;
	if (s->executed.written && !f->dest_a_select &&
	    (f->dest_functional == LM_CADR_DEST_OA_REG_LOW || f->dest_functional == LM_CADR_DEST_OA_REG_HIGH)) {
		(prom ? h14->oa_writes.prom : h14->oa_writes.control)[s->pc]++;
		if (f->dest_functional == LM_CADR_DEST_OA_REG_LOW)
			h14->oa_low++;
		else
			h14->oa_high++;
	}

	if (f->opcode == LM_CADR_CLASS_JUMP && f->jump_transfer == LM_CADR_XFER_WRITE_I_MEM) {
		write.memory = LM_CADR_H14_CONTROL_STORE;
		write.address = f->jump_new_pc & UPC_MASK; /* as request_control_store_write() */
		(prom ? h14->control_writes.prom : h14->control_writes.control)[write.address]++;
	} else if (f->opcode == LM_CADR_CLASS_DISPATCH && f->misc == LM_CADR_MISC_WRITE_DISPATCH_RAM) {
		write.memory = LM_CADR_H14_DISPATCH_MEMORY;
		write.address = f->dispatch_address & LM_CADR_INDEX_MASK(LM_CADR_DISPATCH_MEMORY_INDEX_BITS);
		(prom ? h14->dispatch_writes.prom : h14->dispatch_writes.control)[write.address]++;
	} else {
		return;
	}
	if (!prom && h14->after_load++ < LM_CADR_H14_LOG_ENTRIES)
		h14->log[h14->after_load - 1u] = write;
}

/* The step (2.1) */

/*
 * The working values as a step from the machine's state begins with them:
 * zero but for the pointers, the executing address and the stream and the
 * device work as the step began.
 */
static step_t
working_values(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus, lm_cadr_stop_t *stop)
{
	return (step_t){.m = m, .ops = lm_t1_ops, .measure = measure, .bus = bus, .stop = stop,
	                .pc = m->upc & UPC_MASK, .lc = m->lc, .need_fetch = m->need_fetch,
	                .bytes = (m->interrupt_control & IC_BYTE_MODE) != 0, .work = lm_cadr_bus_work(bus)};
}

static lm_cadr_status_t
step(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus, lm_cadr_stop_t *stop)
{
	lm_cadr_pending_t *p = &m->pending;
	uint32_t mode_at_start = lm_cadr_fetch_mode(m->fetch);
	step_t s = working_values(m, measure, bus, stop);
	lm_cadr_fields_t f = {0};
	bool halt = false;
	bool dispatch_advanced = false;

	*stop = (lm_cadr_stop_t){.status = LM_CADR_OK};

	/* 1. Fetch. */
	s.executed.prom = lm_cadr_fetch_from_prom(m->fetch);
	s.word = lm_cadr_fetch_word(m->fetch, s.pc);

	/*
	 * 2. Modify and check: a word that stops has no effect at all. A word
	 * that executes is counted by the forms OA modification gave it (H12).
	 */
	if (!p->inhibit) {
		uint64_t fetched = s.word;

		s.oa = p->oa & LM_CADR_WORD48_MASK;
		s.word |= s.oa;
		f = lm_cadr_decode(s.word);

		uint32_t forms = word_forms(&f, s.word);

		lm_cadr_cause_t form = stop_form(&f, forms);

		if (form != LM_CADR_CAUSE_NONE)
			return stop_step(&s, LM_CADR_UNIMPLEMENTED, form);
		if (p->advance_due && due_advance_conflict(&f, m->need_fetch))
			return stop_step(&s, LM_CADR_UNIMPLEMENTED, LM_CADR_CAUSE_DUE_ADVANCE);
		if (s.word != fetched)
			count_h12(measure, fetched, forms);
	}

	/* 3. Advance; OPC slot 0 gets `this`, inhibited or not. */
	m->upc = p->unpc & UPC_MASK;
	p->unpc = (p->unpc + 1u) & UPC_MASK;
	m->opc[0] = s.pc;

	/* 4. Take the control-store write and the stream advance the previous step left. */
	bool store = p->cs_write_due;
	uint32_t store_address = p->cs_write_address;
	uint64_t store_word = p->cs_write_word;
	bool advance_due = p->advance_due;

	p->cs_write_due = false;
	p->cs_write_address = 0;
	p->cs_write_word = 0;
	p->advance_due = false;

	/* 5. Deliver a read (8.4). */
	if (p->md_due != 0 && --p->md_due == 0) {
		m->md = p->md_word;
		p->md_word = 0;
	}

	/*
	 * 6, 7. An inhibited step has no effect and leaves OA; else execute.
	 * Either ends with the step's one stream advance (10.2): a DISPATCH
	 * that advances makes it in its operation, a due advance or both;
	 * otherwise a due advance is made here.
	 */
	s.executed.inhibited = p->inhibit;
	if (p->inhibit) {
		p->inhibit = false;
	} else {
		s.executed.word = s.word;
		p->oa = 0;
		if (!execute(&s, &f))
			return stop->status;
		halt = f.opcode == LM_CADR_CLASS_JUMP && f.misc == LM_CADR_MISC_HALT_CONS;
		dispatch_advanced = dispatch_advances(&f);
	}
	if (advance_due && !dispatch_advanced && !advance(&s))
		return stop->status;

	/* 8. Store the control-store write taken in 4. */
	if (store)
		lm_cadr_fetch_store(m->fetch, store_address, store_word);

	/* 9. PROM-disable (11.3 rule 1). */
	lm_cadr_fetch_end_step(m->fetch, mode_at_start);

	/* 10. Marks and what the step executed replace the previous step's (2.4, 8.11). */
	if (s.map_used && measure->marks.map_marked)
		add_h18(&s);
	measure->marks = s.marks;
	measure->executed = s.executed;

	/* 11. Count, and by address and H14's counts when the host attached them (H13, H14). */
	if (measure->h14 != NULL && !s.executed.inhibited)
		count_h14(&s, &f, measure->h14);
	m->counts.steps++;
	if (measure->steps_by_address != NULL)
		(s.executed.prom ? measure->steps_by_address->prom : measure->steps_by_address->control)[s.pc]++;

	/* 12. Halt, with the JUMP's transfer complete; an access stop wins. */
	if (halt)
		m->halted = true;
	if (s.access_stopped) {
		stop_step(&s, LM_CADR_UNIMPLEMENTED, LM_CADR_CAUSE_ACCESS);
		report_access(stop, s.first_request, &s.first_access);
		return LM_CADR_UNIMPLEMENTED;
	}
	if (halt)
		return stop_step(&s, LM_CADR_HALT, LM_CADR_CAUSE_HALT);
	return LM_CADR_OK;
}

/* Compiled code (docs/design-ucode-compiler.md 3) */

static bool
failed(uint32_t status)
{
	return (status & LM_T1_STATUS_FAULT) != 0;
}

/* A field added to the pending group, in padding or not, needs its quiet value in quiet(). */
_Static_assert(offsetof(lm_cadr_pending_t, unpc) == 0, "quiet(): the pending group's unpc");
_Static_assert(offsetof(lm_cadr_pending_t, inhibit) == 4, "quiet(): the pending group's inhibit");
_Static_assert(offsetof(lm_cadr_pending_t, oa) == 8, "quiet(): the pending group's oa");
_Static_assert(offsetof(lm_cadr_pending_t, md_due) == 16, "quiet(): the pending group's md_due");
_Static_assert(offsetof(lm_cadr_pending_t, md_word) == 20, "quiet(): the pending group's md_word");
_Static_assert(offsetof(lm_cadr_pending_t, advance_due) == 24, "quiet(): the pending group's advance_due");
_Static_assert(offsetof(lm_cadr_pending_t, cs_write_due) == 25, "quiet(): the pending group's cs_write_due");
_Static_assert(offsetof(lm_cadr_pending_t, cs_write_address) == 28, "quiet(): the pending group's cs_write_address");
_Static_assert(offsetof(lm_cadr_pending_t, cs_write_word) == 32, "quiet(): the pending group's cs_write_word");
_Static_assert(sizeof(lm_cadr_pending_t) == 40, "quiet(): the pending group's size");

/*
 * The quiet state (3.1): the pending group holds nothing but a read in
 * flight, each field tested on its stored value. With the fetch source's
 * answer (lm_cadr_fetch_code), nothing else decides whether compiled code
 * may run from a state. Each condition is one line; its seed removes it.
 */
static bool
quiet(const lm_cadr_t *m)
{
	const lm_cadr_pending_t *p = &m->pending;

	return (m->upc <= UPC_MASK || LM_T1_SEED(QUIET_UPC)) &&
	       (p->unpc == ((m->upc + 1u) & UPC_MASK) || LM_T1_SEED(QUIET_DELAY_SLOT)) &&
	       (!p->inhibit || LM_T1_SEED(QUIET_INHIBIT)) &&
	       (p->oa == 0 || LM_T1_SEED(QUIET_OA)) &&
	       (!p->advance_due || LM_T1_SEED(QUIET_ADVANCE)) &&
	       (!p->cs_write_due || LM_T1_SEED(QUIET_CS_WRITE_DUE)) &&
	       (p->cs_write_address == 0 || LM_T1_SEED(QUIET_CS_WRITE_ADDRESS)) &&
	       (p->cs_write_word == 0 || LM_T1_SEED(QUIET_CS_WRITE_WORD));
}

/*
 * A block (design 3.2), which leaves the machine as the steps it retired
 * leave it in T0, but for rule 9, which one call makes for the whole
 * block (3.2):
 * - no block is entered with a PROM-disable change due, since the fetch
 *   source then answers no code (lm_cadr_fetch_code);
 * - only the block's last step can change the mode register's bit, since
 *   the funnel ends the block at that instruction.
 * A block that retires nothing declined its address: OK, with the
 * machine unchanged. A function of its own, so that lm_cadr_retire(),
 * which holds T0's step, is not the frame every block is entered from.
 */
static __attribute__((noinline)) lm_cadr_status_t
run_block(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus, lm_cadr_code_t *enter,
          lm_cadr_stop_t *stop)
{
	uint64_t before = m->counts.steps;
	uint32_t mode = lm_cadr_fetch_mode(m->fetch);
	step_t s = working_values(m, measure, bus, stop);
	uint32_t status;

	*stop = (lm_cadr_stop_t){.status = LM_CADR_OK};
	s.word = lm_cadr_fetch_word(m->fetch, s.pc);
	status = enter(&s, s.pc);
	measure->compiled_steps += m->counts.steps - before;
	if (failed(status)) {
		/* As step(): the faulting step is not counted and rule 9 is not made. */
		if (stop->status != LM_CADR_FAULT)
			stop_step(&s, LM_CADR_FAULT, LM_CADR_CAUSE_INVARIANT); /* a block faulted with no stop written */
		m->stopped = *stop;
		return LM_CADR_FAULT;
	}
	if (m->counts.steps == before)
		return LM_CADR_OK;
	if (!LM_T1_SEED(RETIRE_END_STEP))
		lm_cadr_fetch_end_step(m->fetch, mode);
	if (s.access_stopped) {
		stop_step(&s, LM_CADR_UNIMPLEMENTED, LM_CADR_CAUSE_ACCESS);
		report_access(stop, s.first_request, &s.first_access);
		m->stopped = *stop;
		return LM_CADR_UNIMPLEMENTED;
	}
	return LM_CADR_OK;
}

/*
 * The run loop's step (design 3.2): a block when one is in force, the
 * machine is quiet and the units cover it; otherwise, or when the block
 * declined its address, T0's step. That step's terminal stop becomes the
 * stop record here, so every caller, the run loop or a host that steps,
 * leaves a machine that lm_cadr_run, lm_cadr_boot_signal and
 * lm_save_state see as stopped.
 */
lm_cadr_status_t
lm_cadr_retire(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus, uint64_t units,
               lm_cadr_stop_t *stop)
{
	lm_cadr_code_t *enter = lm_cadr_fetch_code(m->fetch);
	uint64_t before = m->counts.steps;
	lm_cadr_status_t status;

	if (enter != NULL && quiet(m) && (units >= LM_T1_BLOCK_STEPS + 1u || LM_T1_SEED(RETIRE_UNITS))) {
		status = run_block(m, measure, bus, enter, stop);
		if (status != LM_CADR_OK || m->counts.steps != before)
			return status;
	}
	status = step(m, measure, bus, stop);
	if (status == LM_CADR_UNIMPLEMENTED || status == LM_CADR_FAULT)
		m->stopped = *stop;
	return status;
}

/*
 * One step of T0: retire with no units, which never enter a block. The
 * run loop's step and a host's are one function, so T0's step is
 * compiled once, into it.
 */
lm_cadr_status_t
lm_step(lm_cadr_t *m, lm_cadr_measure_t *measure, const lm_cadr_bus_t *bus, lm_cadr_stop_t *stop)
{
	return lm_cadr_retire(m, measure, bus, 0, stop);
}
