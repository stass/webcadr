/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Special binding (docs/instruction-contract.md section 15; section
 * numbers below are the contract's): the BIND forms, %BIND, the UNBIND
 * rows, SPECIAL-PDL-INDEX and the UNBIND-TO-INDEX rows, and the entry,
 * exit and unwind operations of 15.9 that the call package uses.
 *
 * A binding is a two-word record pushed on the special PDL, which grows
 * upward with sb at its highest word: the lower word holds the bound
 * cell's old typed pointer and, in its CDR-code bits, the block-start
 * flag; the upper word is a locative to the cell (15.2). The bindings of
 * one frame form a block, whose lowest record carries the flag, and qbbfl
 * (bit 0 of %MODE-FLAGS) is set while the frame has one (15.3).
 *
 * Bounds. A bind traps PDL-OVERFLOW while sb + 24 >= the limit, so it
 * writes only below the limit; an unbind stops when it would read below
 * the origin, so every unbinding loop ends: each step lowers sb by 2.
 * lm_run checks both bounds lie in the paged space.
 *
 * A trap here stops the run with the state the contract defines at it,
 * the error handler (S3) not existing yet; the live values its
 * continuation names (15.8: L, the old word, the new value) are host
 * locals until the trap package records them (TODO.md).
 */

#include <stdbool.h>
#include <stdint.h>

#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/mem.h"
#include "lm/word.h"

#include "interp_internal.h"

/*
 * The overflow margin of 15.2: Q-POINTER-WIDTH minus 1 words, which leave
 * room for the trap path's own pushes.
 */
#define SPECIAL_PDL_MARGIN (LM_POINTER_BITS - 1u)

/* The A-memory window's bounds (15.6), from the generated window list. */
#define WINDOW_BOUNDS(name, lowest, limit) \
	WINDOW_##name##_LOWEST = (lowest), WINDOW_##name##_LIMIT = (limit),
enum { LM_WINDOWS(WINDOW_BOUNDS) };
#undef WINDOW_BOUNDS

static bool
in_a_memory_window(lm_vaddr_t a)
{
	return a >= (lm_vaddr_t)WINDOW_A_MEMORY_LOWEST &&
	    a < (lm_vaddr_t)WINDOW_A_MEMORY_LIMIT;
}

/* %MODE-FLAGS, where qbbfl and the deferred sequence-break bit live. */
static bool
read_flags(lm_t *vm, const insn_t *in, lm_q_t *flags)
{
	lm_mem_status_t status = lm_mem_read(LM_MVAR_MODE_FLAGS, flags);

	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the read of %MODE-FLAGS stopped");
	return true;
}

static bool
write_flags(lm_t *vm, const insn_t *in, lm_q_t flags)
{
	lm_mem_status_t status = lm_mem_write(LM_MVAR_MODE_FLAGS, flags);

	if (status != LM_MEM_OK)
		return lm_t0_mem_stop(vm, in, status,
		    "the write of %MODE-FLAGS stopped");
	return true;
}

bool
lm_t0_qbbfl(lm_t *vm, const insn_t *in, bool *set)
{
	lm_q_t flags;

	if (!read_flags(vm, in, &flags))
		return false;
	*set = (flags & LM_M_FLAGS_QBBFL_MASK) != 0;
	return true;
}

bool
lm_t0_set_qbbfl(lm_t *vm, const insn_t *in, bool set)
{
	lm_q_t flags;

	if (!read_flags(vm, in, &flags))
		return false;
	return write_flags(vm, in, set ? flags | LM_M_FLAGS_QBBFL_MASK :
	    flags & ~LM_M_FLAGS_QBBFL_MASK);
}

/* A raw read or write stopped: the report names the access. */
static bool
raw_read(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t *out,
    const char *what)
{
	lm_mem_status_t status = lm_mem_read(va, out);

	return status == LM_MEM_OK || lm_t0_mem_stop(vm, in, status, what);
}

static bool
raw_write(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t word,
    const char *what)
{
	lm_mem_status_t status = lm_mem_write(va, word);

	return status == LM_MEM_OK || lm_t0_mem_stop(vm, in, status, what);
}

/* A raw write after the GC write test: every write a bind makes (15.2). */
static bool
tested_write(lm_t *vm, const insn_t *in, lm_vaddr_t va, lm_q_t word,
    const char *what)
{
	return lm_t0_write_tested(vm, in, va, word, what);
}

/* The cell's own CDR-code bits with the typed pointer of v (15.4 B4). */
static lm_q_t
cell_word(lm_q_t cell, lm_q_t v)
{
	return (cell & LM_Q_CDR_CODE_MASK) | typed_pointer(v);
}

/*
 * The overflow check of 15.2 (step B1): trap PDL-OVERFLOW SPECIAL when
 * sb + 24 >= the limit, before anything of the binding is written. The
 * CADR has two entries, 600 octal for the instructions and 3620 for
 * entry (15.9), which resume differently; the report tells them apart
 * only by its row until the continuation is recorded (TODO.md).
 */
static bool
special_pdl_room(lm_t *vm, const insn_t *in)
{
	if ((uint64_t)vm->state.sb + SPECIAL_PDL_MARGIN >= vm->special_pdl_limit)
		return lm_t0_trap(vm, in, "PDL-OVERFLOW", 0);
	return true;
}

/*
 * Step A (15.4): the old word w of cell c and its location L, by
 * TRANSPORT-NO-EVCP-READ-WRITE, which follows forwards but returns an
 * external-value-cell pointer and an unbound marker as they are.
 */
static bool
read_cell(lm_t *vm, const insn_t *in, lm_vaddr_t c, lm_q_t *w, lm_vaddr_t *L)
{
	return lm_t0_read_typed(vm, in, c, LM_KIND_TRANSPORT_NO_EVCP_READ_WRITE,
	    vm->state.t, w, L);
}

/*
 * The block-start flag of the next record (15.4 B2): set, and qbbfl set
 * with it, when the frame has no block yet.
 */
static bool
block_start(lm_t *vm, const insn_t *in, lm_q_t *flag)
{
	bool open;

	if (!lm_t0_qbbfl(vm, in, &open))
		return false;
	*flag = open ? 0 : LM_SPECPDL_BLOCK_START_FLAG_MASK;
	return open || lm_t0_set_qbbfl(vm, in, true);
}

/*
 * Steps B2 and B3 (15.4): push the record of L's binding, old word w,
 * with `flags` (a closure binding's bit, callee contract 1.3) in its lower
 * word, flagging it as its block's first when qbbfl is clear and setting
 * qbbfl. The caller has made the overflow check, so both words lie below
 * the limit.
 */
static bool
push_record(lm_t *vm, const insn_t *in, lm_q_t w, lm_vaddr_t L, lm_q_t flags)
{
	lm_vaddr_t sb = vm->state.sb;
	lm_q_t start;

	if (!block_start(vm, in, &start))
		return false;
	if (!tested_write(vm, in, sb + 1, typed_pointer(w) | flags | start,
	    "the write of a binding's old value stopped") ||
	    !tested_write(vm, in, sb + 2, lm_q_make(0, LM_DTP_LOCATIVE, L),
	    "the write of a binding's cell locative stopped"))
		return false;
	vm->state.sb = sb + 2;
	return true;
}

/* Step B4 (15.4): store v in the cell at L, keeping w's CDR code; t := it. */
static bool
store_value(lm_t *vm, const insn_t *in, lm_q_t w, lm_vaddr_t L, lm_q_t v)
{
	lm_q_t word = cell_word(w, v);

	if (!tested_write(vm, in, L, word,
	    "the store of a bound cell's new value stopped"))
		return false;
	vm->state.t = word;
	return true;
}

/*
 * Steps A and B1-B3 for cell c: the record pushed, the cell unchanged.
 * *w and *L are the old word and the cell bound, for step B4.
 */
static bool
bind_record(lm_t *vm, const insn_t *in, lm_vaddr_t c, lm_q_t *w,
    lm_vaddr_t *L)
{
	return read_cell(vm, in, c, w, L) && special_pdl_room(vm, in) &&
	    push_record(vm, in, *w, *L, 0);
}

/*
 * The cell a BIND form binds (QADCM6, 15.5): through the FEF, the symbol's
 * value cell its external-value-cell pointer names; a LOCAL or ARG slot,
 * with the entry state's bit 15 set as PUSH-E does; register 4 and 7
 * trap ILLEGAL-INSTRUCTION with nothing changed.
 */
static bool
bind_cell(lm_t *vm, const insn_t *in, lm_vaddr_t *c)
{
	lm_vaddr_t va;
	lm_q_t q;

	switch (lm_t0_run_mode(&in->op)) {
	case LM_AMODE_FEF:
		if (!lm_t0_fef_address(vm, in, &va) ||
		    !lm_t0_read_typed(vm, in, va, LM_KIND_TRANSPORT_NO_EVCP,
		    vm->state.t, &q, NULL))
			return false;
		if (lm_q_data_type(q) != LM_DTP_EXTERNAL_VALUE_CELL_POINTER)
			return lm_t0_stop_at(vm, in, LM_STOP_HALT,
			    "a BIND's FEF slot is not an external-value-cell pointer (ILLOP)",
			    NULL, q);
		*c = lm_vaddr_of(q);
		return true;
	case LM_AMODE_LOCAL:
		return lm_t0_local_address(vm, in, c) &&
		    lm_t0_mark_slot_located(vm, in);
	case LM_AMODE_ARG:
		return lm_t0_arg_address(vm, in, c) &&
		    lm_t0_mark_slot_located(vm, in);
	case LM_AMODE_QAQT:
	case LM_AMODE_SELF:
	case LM_AMODE_SELF_MAP:
	case LM_AMODE_PDL_POP:
	case LM_AMODE_UNDEFINED:
		return lm_t0_trap(vm, in, "ILLEGAL-INSTRUCTION", 0);
	case LM_AMODE_NONE:
	case LM_AMODE_COUNT:
	default:
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a BIND form with no address mode", NULL, 0);
	}
}

/* QIND3 BIND-OBSOLETE?: bind the cell to its own value (15.5). */
bool
lm_t0_op_bind_obsolete(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t c, L;
	lm_q_t w;

	return bind_cell(vm, in, &c) && bind_record(vm, in, c, &w, &L);
}

/* QIND3 BIND-NIL: bind the cell to NIL; t := the stored word (15.5). */
bool
lm_t0_op_bind_nil(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t c, L;
	lm_q_t w;

	return nil_t_known(vm, in) && bind_cell(vm, in, &c) &&
	    bind_record(vm, in, c, &w, &L) && store_value(vm, in, w, L, nil(vm));
}

/*
 * QIND3 BIND-POP: bind the cell to the word popped; the pop follows the
 * record, so at an overflow trap the value is still at sp (15.5).
 */
bool
lm_t0_op_bind_pop(lm_t *vm, const insn_t *in)
{
	lm_vaddr_t c, L;
	lm_q_t w, v;

	return bind_cell(vm, in, &c) && bind_record(vm, in, c, &w, &L) &&
	    lm_t0_pop(vm, in, &v) && store_value(vm, in, w, L, v);
}

/*
 * MISC 262 %BIND (POINTER VALUE): t := the value popped; the locative
 * under it names the cell, bound to t's value; t := the stored word,
 * delivered (15.5).
 */
bool
lm_t0_op_misc_bind(lm_t *vm, const insn_t *in)
{
	lm_q_t locative, w;
	lm_vaddr_t L;

	if (!lm_t0_pop(vm, in, &vm->state.t) ||
	    !lm_t0_pdl_read(vm, in, vm->state.sp, 0, &locative))
		return false;
	if (lm_q_data_type(locative) != LM_DTP_LOCATIVE)
		return lm_t0_trap(vm, in, "ARGTYP", 0);
	vm->state.sp--;
	return bind_record(vm, in, lm_vaddr_of(locative), &w, &L) &&
	    store_value(vm, in, w, L, vm->state.t) && lm_t0_deliver(vm, in);
}

bool
lm_t0_bind_entry(lm_t *vm, const insn_t *in, lm_vaddr_t s, lm_q_t v)
{
	lm_q_t e, w;
	lm_vaddr_t L;

	/*
	 * 15.9 steps 1-6; the cell is written before the record. Step 1's raw
	 * read of the slot is kept although step 3 reads it again: it comes
	 * before the overflow check, so a fault on the slot is reported first.
	 */
	if (!raw_read(vm, in, s, &e, "the read of an S-V slot stopped") ||
	    !special_pdl_room(vm, in) ||
	    !lm_t0_read_typed(vm, in, s, LM_KIND_TRANSPORT_NO_EVCP_READ_WRITE,
	    vm->state.t, &e, NULL) ||
	    !lm_t0_read_typed(vm, in, lm_vaddr_of(e), LM_KIND_TRANSPORT_NO_EVCP,
	    vm->state.t, &w, &L) ||
	    !tested_write(vm, in, L, cell_word(w, v),
	    "the store of a special argument's value stopped"))
		return false;
	return push_record(vm, in, w, L, 0);
}

/*
 * bind-cell (callee contract 1.3, QBND4-CLOSURE): 15.4 step A on cell c;
 * unless the word read already has v's typed pointer (the cell forwarded
 * there), step B with the closure bit in the record and a store at L
 * without the write test. t is not changed.
 */
bool
lm_t0_bind_closure_cell(lm_t *vm, const insn_t *in, lm_vaddr_t c, lm_q_t v)
{
	lm_q_t w;
	lm_vaddr_t L;

	if (!read_cell(vm, in, c, &w, &L))
		return false;
	if (typed_pointer(w) == typed_pointer(v))
		return true;
	return special_pdl_room(vm, in) &&
	    push_record(vm, in, w, L, LM_SPECPDL_CLOSURE_BINDING_MASK) &&
	    raw_write(vm, in, L, cell_word(w, v),
	    "the store of a closure-bound cell stopped");
}

/*
 * The record of A-memory variable x's binding (callee contract 1.3), raw
 * written with the closure bit: the variable's typed pointer, then a
 * locative to it. A block-start flag only when `start`. The bound is
 * 15.2's: the overflow check of a bind-variable before it leaves room for
 * the save-variables after it, and the check here only guards that.
 */
static bool
push_variable_record(lm_t *vm, const insn_t *in, lm_vaddr_t x, bool start)
{
	lm_vaddr_t sb = vm->state.sb;
	lm_q_t old, flag = 0;

	if ((uint64_t)sb + 2 >= vm->special_pdl_limit)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a closure binding's record would pass the special PDL's limit",
		    NULL, sb);
	if (!raw_read(vm, in, x, &old, "the read of a bound variable stopped") ||
	    (start && !block_start(vm, in, &flag)) ||
	    !raw_write(vm, in, sb + 1,
	    typed_pointer(old) | LM_SPECPDL_CLOSURE_BINDING_MASK | flag,
	    "the write of a variable binding's old value stopped") ||
	    !raw_write(vm, in, sb + 2, lm_q_make(0, LM_DTP_LOCATIVE, x),
	    "the write of a variable binding's locative stopped"))
		return false;
	vm->state.sb = sb + 2;
	return true;
}

/* bind-variable (callee contract 1.3): x := the typed pointer of v. */
bool
lm_t0_bind_variable(lm_t *vm, const insn_t *in, lm_vaddr_t x, lm_q_t v)
{
	return special_pdl_room(vm, in) && push_variable_record(vm, in, x, true) &&
	    raw_write(vm, in, x, typed_pointer(v),
	    "the store of a closure-bound variable stopped");
}

/* save-variable (callee contract 1.3): x keeps its value. */
bool
lm_t0_save_variable(lm_t *vm, const insn_t *in, lm_vaddr_t x)
{
	return push_variable_record(vm, in, x, false);
}

/*
 * Unbind one binding (15.6 steps 1-7): pop the record at sb and restore
 * its cell, keeping the cell's CDR code except in the A-memory window.
 * *block_start says whether the record was its block's first, which
 * clears qbbfl. A stop below the origin comes before any read, so the
 * callers' loops end there.
 */
static bool
unbind_one(lm_t *vm, const insn_t *in, bool *block_start)
{
	lm_vaddr_t sb = vm->state.sb, a;
	lm_q_t upper, lower, cell;

	if ((int64_t)sb - 1 < (int64_t)vm->special_pdl_origin)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "an unbind would read below the special PDL's origin", NULL, sb);
	if (!lm_t0_read_typed(vm, in, sb, LM_KIND_TRANSPORT_NO_EVCP,
	    vm->state.t, &upper, NULL))
		return false;
	vm->state.sb = sb - 2;
	if (!lm_t0_read_typed(vm, in, sb - 1, LM_KIND_TRANSPORT_NO_EVCP,
	    vm->state.t, &lower, NULL))
		return false;
	if (lm_q_data_type(upper) != LM_DTP_LOCATIVE)
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "a special PDL record's upper word is not a locative (ILLOP)",
		    NULL, upper);
	a = lm_vaddr_of(upper);
	if (in_a_memory_window(a))
		cell = 0;
	else if (!raw_read(vm, in, a, &cell, "the read of a bound cell stopped"))
		return false;
	/* No write test on the restore (15.6 step 6). */
	if (!raw_write(vm, in, a, cell_word(cell, lower),
	    "the restore of a bound cell stopped"))
		return false;
	*block_start = (lower & LM_SPECPDL_BLOCK_START_FLAG_MASK) != 0;
	return !*block_start || lm_t0_set_qbbfl(vm, in, false);
}

/*
 * The sequence-break reinstatement of 15.6: a break deferred while
 * INHIBIT-SCHEDULING-FLAG was set is requested once it is NIL again.
 */
static bool
reinstate_sequence_break(lm_t *vm, const insn_t *in)
{
	lm_q_t flags, inhibit;

	if (!read_flags(vm, in, &flags))
		return false;
	if ((flags & LM_M_FLAGS_DEFERRED_SEQUENCE_BREAK_MASK) == 0)
		return true;
	if (!nil_t_known(vm, in) ||
	    !raw_read(vm, in, LM_AVAR_INHIBIT_SCHEDULING_FLAG, &inhibit,
	    "the read of INHIBIT-SCHEDULING-FLAG stopped"))
		return false;
	if (!is_nil(vm, inhibit))
		return true;
	vm->state.sb_request = true;
	return write_flags(vm, in,
	    flags & ~LM_M_FLAGS_DEFERRED_SEQUENCE_BREAK_MASK);
}

/*
 * One unbind of an UNBIND or UNBIND-TO-INDEX loop (15.7): with qbbfl clear
 * the unbind would pass the frame's block, on which the CADR halts.
 */
static bool
unbind_in_block(lm_t *vm, const insn_t *in)
{
	bool open, block_start;

	if (!lm_t0_qbbfl(vm, in, &open))
		return false;
	if (!open)
		return lm_t0_stop_at(vm, in, LM_STOP_HALT,
		    "an unbind past the frame's binding block (qbbfl clear; ILLOP)",
		    NULL, vm->state.sb);
	return unbind_one(vm, in, &block_start) &&
	    reinstate_sequence_break(vm, in);
}

bool
lm_t0_unbind_block(lm_t *vm, const insn_t *in)
{
	bool open, block_start = false;

	if (!lm_t0_qbbfl(vm, in, &open))
		return false;
	if (!open)
		return lm_t0_stop_at(vm, in, LM_STOP_FAULT,
		    "a block unbind with no block open (qbbfl clear)", NULL,
		    vm->state.sb);
	/* Ends: each unbind lowers sb by 2 and stops at the origin. */
	while (!block_start)
		if (!unbind_one(vm, in, &block_start))
			return false;
	return reinstate_sequence_break(vm, in);
}

bool
lm_t0_unbind_to(lm_t *vm, const insn_t *in, lm_vaddr_t d)
{
	/* Ends: each unbind lowers sb by 2 and stops at the origin. */
	while (d < vm->state.sb)
		if (!unbind_in_block(vm, in))
			return false;
	return true;
}

/* MISC 128-143 UNBIND-0 to UNBIND-17: undo k + 1 bindings (15.7). */
bool
lm_t0_op_unbind(lm_t *vm, const insn_t *in)
{
	uint32_t count = (in->op.misc & 017u) + 1;

	for (uint32_t i = 0; i < count; i++)
		if (!unbind_in_block(vm, in))
			return false;
	return lm_t0_deliver(vm, in);
}

/* MISC 420 SPECIAL-PDL-INDEX: t := a locative to sb (15.7). */
bool
lm_t0_op_special_pdl_index(lm_t *vm, const insn_t *in)
{
	vm->state.t = lm_q_make(0, LM_DTP_LOCATIVE, vm->state.sb);
	return lm_t0_deliver(vm, in);
}

/* Pop the index and unbind down to its pointer; t unchanged (15.7). */
static bool
unbind_to_popped_index(lm_t *vm, const insn_t *in)
{
	lm_q_t index;

	return lm_t0_pop(vm, in, &index) &&
	    lm_t0_unbind_to(vm, in, lm_vaddr_of(index)) && lm_t0_deliver(vm, in);
}

/* MISC 421 UNBIND-TO-INDEX (15.7). */
bool
lm_t0_op_unbind_to_index(lm_t *vm, const insn_t *in)
{
	return unbind_to_popped_index(vm, in);
}

/* MISC 422 UNBIND-TO-INDEX-MOVE: t := the value popped first (15.7). */
bool
lm_t0_op_unbind_to_index_move(lm_t *vm, const insn_t *in)
{
	lm_q_t v;

	if (!lm_t0_pop(vm, in, &v))
		return false;
	vm->state.t = typed_pointer(v);
	return unbind_to_popped_index(vm, in);
}

/*
 * MISC 261 UNBIND-TO-INDEX-UNDER-N: pop m; the index is the word m below
 * the new sp, removed by moving the m words above it down one (15.7).
 */
bool
lm_t0_op_unbind_to_index_under_n(lm_t *vm, const insn_t *in)
{
	lm_q_t count, index, q;
	lm_vaddr_t at;
	uint32_t m;

	if (!lm_t0_pop(vm, in, &count))
		return false;
	m = lm_q_pointer(count);
	if (m == 0)
		return lm_t0_stop_at(vm, in, LM_STOP_UNIMPLEMENTED,
		    "UNBIND-TO-INDEX-UNDER-N with a count of 0 reads above sp (exclusion X8)",
		    NULL, 0);
	if (!lm_t0_pdl_address(vm, in, vm->state.sp, -(int64_t)m, &at) ||
	    !lm_t0_pdl_read(vm, in, at, 0, &index))
		return false;
	/* Bounded by m, which the address check keeps within the PDL. */
	for (; at < vm->state.sp; at++)
		if (!lm_t0_pdl_read(vm, in, at + 1, 0, &q) ||
		    !raw_write(vm, in, at, q, "a PDL word's move stopped"))
			return false;
	vm->state.sp--;
	return lm_t0_unbind_to(vm, in, lm_vaddr_of(index)) &&
	    lm_t0_deliver(vm, in);
}
