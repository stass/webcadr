/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Special binding (docs/instruction-contract.md section 15). The memory
 * image is synthetic, with invented values, laid out as the contract's
 * worked examples (15.11) are; the tests named after an example check it.
 *
 * The frame: ap = 40100, the word at ap FEF-POINTER 3000000, the entry
 * state at 40077 with local block origin 3, sp = 40110 holding T with
 * CDR-NEXT; t is FIX 1. The special PDL: origin 5000000, limit 5001000,
 * sb = 5000177. The FEF's slot 12 is an external-value-cell pointer to
 * the cell 2000501, which holds FIX 7 with CDR-NIL; its slot 13 one to
 * 2000600 (on the same page), which holds a one-Q forward to INHIBIT-SCHEDULING-FLAG's
 * A-memory word, NIL. %MODE-FLAGS is 0, so qbbfl is clear.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"

#define FRAMES 16u

#define FEF_AT    03000000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define PDL_AT    040000u
#define AP        040100u
#define SP        040110u
#define CELL      02000501u
#define FWD_CELL  02000600u
#define SPDL_O    05000000u
#define SPDL_H    05001000u
#define SB        05000177u
#define NIL_AT    01000000u

#define ISF       LM_AVAR_INHIBIT_SCHEDULING_FLAG
#define QBBFL     LM_M_FLAGS_QBBFL_MASK
#define DEFERRED  LM_M_FLAGS_DEFERRED_SEQUENCE_BREAK_MASK
#define START     LM_SPECPDL_BLOCK_START_FLAG_MASK

#define FIX(n)    w(0, LM_DTP_FIX, (n))
#define NIL_WORD  w(0, LM_DTP_SYMBOL, NIL_AT)
#define T_WORD    w(0, LM_DTP_SYMBOL, NIL_AT + 5)
#define LOC(p)    w(0, LM_DTP_LOCATIVE, (p))

enum { D_IGNORE, D_PDL };
enum { REG_FEF = 0, REG_QAQT = 4, REG_LOCAL = 5, REG_ARG = 6, REG_SEVEN = 7 };
enum { SUB_BIND_OBSOLETE, SUB_BIND_NIL, SUB_BIND_POP };
enum { M_UNBIND_0 = 128, M_UNBIND_1 = 129, M_UNBIND_2 = 130,
    M_UNBIND_TO_INDEX_UNDER_N = 261, M_BIND = 262, M_SPECIAL_PDL_INDEX = 420,
    M_UNBIND_TO_INDEX = 421, M_UNBIND_TO_INDEX_MOVE = 422 };

static unsigned isf_reads; /* reads of INHIBIT-SCHEDULING-FLAG's word */

static lm_t vm;

/* What the 15.9 operations' reports name when called directly. */
static insn_t entry_insn;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

/* The A-memory window's device, counting the reads of ISF's word. */
static bool
a_memory(void *ctx, lm_device_op_t op, lm_vaddr_t vaddr, lm_q_t *word)
{
	isf_reads += op == LM_DEVICE_READ &&
	    vaddr == LM_AVAR_INHIBIT_SCHEDULING_FLAG;
	return lm_a_memory_device(ctx, op, vaddr, word);
}

static lm_q_t *
a_word(lm_vaddr_t va)
{
	return &vm.a_memory[va - LM_WINDOW_BASE];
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
	return a != NULL && b != NULL && strcmp(a, b) == 0;
}

static void
setup(void)
{
	static const uint32_t pages[] = {
		PDL_AT >> 8, FEF_AT >> 8, CELL >> 8, SPDL_O >> 8, (SPDL_O >> 8) + 1,
		NIL_AT >> 8,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	for (uint32_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		LM_CHECK(test_pht_map(pages[i], i + 1, LM_XLATE_READ_WRITE, 0));

	/* The FEF: no ADL, code from PC 60 to the limit PC 100. */
	poke(FEF_AT + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, FIX(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, FIX(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, FIX(0));
	poke(FEF_AT + LM_FEFHI_MISC, FIX(0));
	poke(FEF_AT + FEF_WORDS - 1, 0xffffffffu);
	poke(FEF_AT + 012, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL));
	poke(FEF_AT + 013, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, FWD_CELL));
	poke(CELL, w(LM_CDR_NIL, LM_DTP_FIX, 7));
	poke(FWD_CELL, w(0, LM_DTP_ONE_Q_FORWARD, ISF));

	poke(AP - 1, FIX(3));
	poke(AP, w(0, LM_DTP_FEF_POINTER, FEF_AT));
	poke(SP, w(LM_CDR_NEXT, LM_DTP_SYMBOL, NIL_AT + 5));
	vm = (lm_t){
		.state = {
			.fef = w(0, LM_DTP_FEF_POINTER, FEF_AT), .pc = CODE_PC,
			.ap = AP, .ipmark = AP, .sp = SP, .sb = SB, .t = FIX(1),
		},
		.pdl_origin = PDL_AT, .pdl_limit = PDL_AT + 0377,
		.special_pdl_origin = SPDL_O, .special_pdl_limit = SPDL_H,
		.special_pdl_end = SPDL_H,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	entry_insn = (insn_t){.fef = vm.state.fef, .pc = CODE_PC, .row = "test"};
	*a_word(ISF) = NIL_WORD;
	LM_CHECK(lm_mem_set_device(LM_WINDOW_A_MEMORY, a_memory, &vm,
	    LM_DEVICE_READS_PURE) == LM_MEM_OK);
	LM_CHECK(lm_mem_set_device(LM_DEVICE_M_MEMORY, a_memory, &vm,
	    LM_DEVICE_READS_PURE) == LM_MEM_OK);
}

static lm_run_t
run1(uint16_t first)
{
	vm.state.pc = CODE_PC;
	vm.state.icount = 0;
	poke(FEF_AT + CODE_PC / 2, first);
	return lm_run(&vm, 1);
}

static uint16_t
nd3(unsigned sub, unsigned reg, unsigned offset)
{
	return (uint16_t)((sub << 13) | (11u << 9) | (reg << 6) | offset);
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | (13u << 9) | number);
}

static lm_q_t
flags(void)
{
	return *a_word(LM_MVAR_MODE_FLAGS);
}

static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET;
}

static bool
stopped(lm_run_t reason)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && vm.state.icount == 0 && s->pc == CODE_PC &&
	    same(s->band, "LOD9") && s->what != NULL;
}

static bool
trapped(const char *name)
{
	return stopped(LM_STOP_UNIMPLEMENTED) && same(vm.state.stop.trap, name);
}

/* Worked example 1: BIND-POP of the special at FEF slot 12. */
static void
bind_first(void)
{
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_BUDGET);
}

/* Worked example 2: BIND-POP of INHIBIT-SCHEDULING-FLAG, T at sp. */
static void
bind_second(void)
{
	poke(SP, w(LM_CDR_NEXT, LM_DTP_SYMBOL, NIL_AT + 5));
	vm.state.sp = SP;
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 013)) == LM_STOP_BUDGET);
}

LM_TEST(bind_e1_bind_pop_through_the_fef)
{
	setup();
	bind_first();
	LM_CHECK(completed());
	LM_CHECK(peek(SB + 1) == (FIX(7) | START));
	LM_CHECK(peek(SB + 2) == LOC(CELL));
	LM_CHECK(vm.state.sb == SB + 2 && (flags() & QBBFL) != 0);
	LM_CHECK(vm.state.sp == SP - 1);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_SYMBOL, NIL_AT + 5));
	LM_CHECK(vm.state.t == peek(CELL));
}

LM_TEST(bind_e2_second_bind_follows_the_forward_into_the_a_memory_window)
{
	setup();
	bind_first();
	bind_second();
	LM_CHECK(completed());
	LM_CHECK(peek(SB + 3) == NIL_WORD);
	LM_CHECK(peek(SB + 4) == LOC(ISF));
	LM_CHECK(vm.state.sb == SB + 4);
	LM_CHECK(*a_word(ISF) == T_WORD && vm.state.t == T_WORD);
	LM_CHECK(peek(FWD_CELL) == w(0, LM_DTP_ONE_Q_FORWARD, ISF));
}

LM_TEST(unbind_e3_unbind_1_restores_both_and_requests_the_deferred_break)
{
	setup();
	bind_first();
	bind_second();
	*a_word(LM_MVAR_MODE_FLAGS) |= DEFERRED;
	*a_word(ISF) = w(LM_CDR_NIL, LM_DTP_SYMBOL, NIL_AT + 5);
	vm.state.t = FIX(9);
	/* It completes; the boundary after it takes the request (D8) and stops. */
	LM_CHECK(run1(misc(M_UNBIND_1, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    strstr(vm.state.stop.what, "sequence break") != NULL);
	/* The window word loses its CDR code; the cell keeps its own. */
	LM_CHECK(*a_word(ISF) == NIL_WORD);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
	LM_CHECK(vm.state.sb == SB && (flags() & QBBFL) == 0);
	LM_CHECK(vm.state.sb_request && (flags() & DEFERRED) == 0);
	LM_CHECK(vm.state.t == FIX(9) && vm.state.sp == SP - 1);
}

LM_TEST(unbind_e3_a_third_unbind_halts_on_qbbfl_clear)
{
	setup();
	bind_first();
	bind_second();
	LM_CHECK(run1(misc(M_UNBIND_2, D_IGNORE)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT));
	LM_CHECK(vm.state.sb == SB && (flags() & QBBFL) == 0);
	LM_CHECK(!vm.state.sb_request);
}

LM_TEST(unbind_0_delivers_t_unchanged)
{
	setup();
	bind_first();
	vm.state.t = FIX(5);
	LM_CHECK(run1(misc(M_UNBIND_0, D_PDL)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(5));
	LM_CHECK(vm.state.sp == SP && peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 5));
	LM_CHECK(vm.state.sb == SB && peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
}

LM_TEST(unbind_17_undoes_sixteen_bindings)
{
	setup();
	for (int i = 0; i < 16; i++) {
		poke(SP, FIX((uint32_t)i));
		vm.state.sp = SP;
		LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_BUDGET);
	}
	LM_CHECK(vm.state.sb == SB + 32 && peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 15));
	LM_CHECK(run1(misc(M_UNBIND_0 + 017, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sb == SB && peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
	LM_CHECK((flags() & QBBFL) == 0);
}

LM_TEST(bind_nil_stores_nil_with_the_cells_cdr_code)
{
	setup();
	LM_CHECK(run1(nd3(SUB_BIND_NIL, REG_FEF, 012)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_SYMBOL, NIL_AT));
	LM_CHECK(vm.state.t == peek(CELL));
	LM_CHECK(peek(SB + 1) == (FIX(7) | START) && vm.state.sb == SB + 2);
}

LM_TEST(bind_obsolete_saves_the_value_and_changes_neither_cell_nor_t)
{
	setup();
	LM_CHECK(run1(nd3(SUB_BIND_OBSOLETE, REG_FEF, 012)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(1) && vm.state.sp == SP);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
	LM_CHECK(peek(SB + 1) == (FIX(7) | START) && peek(SB + 2) == LOC(CELL));
}

LM_TEST(bind_second_in_a_block_leaves_the_start_flag_clear)
{
	setup();
	bind_first();
	poke(SP, FIX(2));
	vm.state.sp = SP;
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_BUDGET);
	/* The old word's own CDR code does not reach the flag bits. */
	LM_CHECK(peek(SB + 3) == w(0, LM_DTP_SYMBOL, NIL_AT + 5));
}

LM_TEST(bind_an_unbound_cell_saves_the_null_word)
{
	setup();
	poke(CELL, w(0, LM_DTP_NULL, CELL));
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_BUDGET);
	LM_CHECK(peek(SB + 1) == (w(0, LM_DTP_NULL, CELL) | START));
}

LM_TEST(bind_local_and_arg_bind_the_slot_and_set_entry_bit_15)
{
	setup();
	poke(AP + 3 + 2, FIX(4));
	LM_CHECK(run1(nd3(SUB_BIND_NIL, REG_LOCAL, 2)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP);
	LM_CHECK(peek(AP + 5) == NIL_WORD && peek(SB + 2) == LOC(AP + 5));
	LM_CHECK(peek(AP - 1) == (FIX(3) | LM_LP_ENS_UNSAFE_REST_ARG_MASK));

	setup();
	poke(AP + 1, FIX(4));
	LM_CHECK(run1(nd3(SUB_BIND_NIL, REG_ARG, 0)) == LM_STOP_BUDGET);
	LM_CHECK(peek(AP + 1) == NIL_WORD && peek(SB + 2) == LOC(AP + 1));
	LM_CHECK(peek(AP - 1) == (FIX(3) | LM_LP_ENS_UNSAFE_REST_ARG_MASK));
}

LM_TEST(bind_register_4_and_7_trap_illegal_instruction_unchanged)
{
	static const unsigned regs[] = { REG_QAQT, REG_SEVEN };

	for (size_t i = 0; i < 2; i++) {
		setup();
		LM_CHECK(run1(nd3(SUB_BIND_POP, regs[i], 077)) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped("ILLEGAL-INSTRUCTION"));
		LM_CHECK(vm.state.sb == SB && vm.state.sp == SP && flags() == 0);
		LM_CHECK(vm.state.t == FIX(1));
	}
}

LM_TEST(bind_fef_slot_not_an_evcp_halts_unchanged)
{
	setup();
	poke(FEF_AT + 012, FIX(3));
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT) && vm.state.stop.address == FIX(3));
	LM_CHECK(vm.state.sb == SB && vm.state.sp == SP && flags() == 0);
}

LM_TEST(bind_halts_on_a_gc_forward_in_the_cell)
{
	setup();
	poke(CELL, w(0, LM_DTP_GC_FORWARD, CELL));
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_HALT);
	LM_CHECK(vm.state.stop.has_mem && vm.state.sb == SB);
}

LM_TEST(bind_overflow_traps_before_writing_and_keeps_the_value_at_sp)
{
	setup();
	/* sb + 24 = h - 1: room. */
	vm.state.sb = SPDL_H - 25;
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_BUDGET);

	setup();
	vm.state.sb = SPDL_H - 24;
	poke(SPDL_H - 23, FIX(0));
	poke(SPDL_H - 22, FIX(0));
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("PDL-OVERFLOW"));
	LM_CHECK(vm.state.sb == SPDL_H - 24 && vm.state.sp == SP);
	LM_CHECK(peek(SPDL_H - 23) == FIX(0) && peek(SPDL_H - 22) == FIX(0));
	LM_CHECK(flags() == 0 && peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
	LM_CHECK(vm.state.t == FIX(1));
}

LM_TEST(bind_of_a_stack_closure_stops_on_the_write_test)
{
	setup();
	poke(SP, w(0, LM_DTP_STACK_CLOSURE, PDL_AT));
	LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.has_mem &&
	    vm.state.stop.mem.status == LM_MEM_UNIMPLEMENTED);
	/* As written so far: the record and the pop, not the cell. */
	LM_CHECK(vm.state.sb == SB + 2 && vm.state.sp == SP - 1);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
}

LM_TEST(misc_bind_binds_the_located_cell_and_delivers_the_stored_word)
{
	setup();
	poke(SP - 1, LOC(CELL));
	poke(SP, w(LM_CDR_NEXT, LM_DTP_FIX, 42));
	LM_CHECK(run1(misc(M_BIND, D_PDL)) == LM_STOP_BUDGET);
	LM_CHECK(completed());
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 42));
	LM_CHECK(vm.state.t == w(LM_CDR_NIL, LM_DTP_FIX, 42));
	LM_CHECK(vm.state.sp == SP - 1 &&
	    peek(SP - 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 42));
	LM_CHECK(peek(SB + 1) == (FIX(7) | START) && peek(SB + 2) == LOC(CELL));
}

LM_TEST(misc_bind_does_not_follow_an_evcp_in_the_cell_it_names)
{
	setup();
	poke(SP - 1, LOC(FEF_AT + 012));
	poke(SP, FIX(42));
	LM_CHECK(run1(misc(M_BIND, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(peek(FEF_AT + 012) == FIX(42) &&
	    peek(SB + 1) == (w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL) |
	    START));
}

LM_TEST(misc_bind_traps_argtyp_with_the_value_in_t)
{
	setup();
	poke(SP - 1, FIX(3));
	poke(SP, w(LM_CDR_NEXT, LM_DTP_FIX, 42));
	LM_CHECK(run1(misc(M_BIND, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP"));
	LM_CHECK(vm.state.t == w(LM_CDR_NEXT, LM_DTP_FIX, 42));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.sb == SB);
}

LM_TEST(misc_bind_overflow_keeps_the_value_in_t)
{
	setup();
	vm.state.sb = SPDL_H - 24;
	poke(SP - 1, LOC(CELL));
	poke(SP, FIX(42));
	LM_CHECK(run1(misc(M_BIND, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("PDL-OVERFLOW"));
	LM_CHECK(vm.state.t == FIX(42) && vm.state.sp == SP - 2);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
}

LM_TEST(unbind_below_the_origin_stops)
{
	setup();
	vm.state.sb = SPDL_O;
	poke(SPDL_O, LOC(CELL));
	*a_word(LM_MVAR_MODE_FLAGS) = QBBFL;
	LM_CHECK(run1(misc(M_UNBIND_0, D_IGNORE)) == LM_STOP_FAULT);
	LM_CHECK(stopped(LM_STOP_FAULT) && vm.state.sb == SPDL_O);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
}

LM_TEST(unbind_of_a_record_without_a_locative_halts_with_sb_lowered)
{
	setup();
	poke(SB + 1, FIX(1) | START);
	poke(SB + 2, FIX(CELL));
	vm.state.sb = SB + 2;
	*a_word(LM_MVAR_MODE_FLAGS) = QBBFL;
	LM_CHECK(run1(misc(M_UNBIND_0, D_IGNORE)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT) && vm.state.sb == SB);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
}

LM_TEST(unbind_keeps_the_deferred_break_while_scheduling_is_inhibited)
{
	setup();
	bind_first();
	*a_word(LM_MVAR_MODE_FLAGS) |= DEFERRED;
	*a_word(ISF) = T_WORD;
	LM_CHECK(run1(misc(M_UNBIND_0, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(!vm.state.sb_request && (flags() & DEFERRED) != 0);
}

LM_TEST(special_pdl_index_pushes_a_locative_to_sb)
{
	setup();
	LM_CHECK(run1(misc(M_SPECIAL_PDL_INDEX, D_PDL)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == LOC(SB));
	LM_CHECK(vm.state.sp == SP + 1 &&
	    peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_LOCATIVE, SB));
}

LM_TEST(unbind_to_index_unbinds_to_an_earlier_index)
{
	setup();
	bind_first();
	bind_second();
	poke(SP, LOC(SB + 2));
	vm.state.sp = SP;
	vm.state.t = FIX(9);
	LM_CHECK(run1(misc(M_UNBIND_TO_INDEX, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sb == SB + 2 && vm.state.sp == SP - 1);
	LM_CHECK(*a_word(ISF) == NIL_WORD && (flags() & QBBFL) != 0);
	LM_CHECK(vm.state.t == FIX(9));
}

LM_TEST(unbind_to_index_below_the_block_halts_on_qbbfl)
{
	setup();
	bind_first();
	poke(SP, LOC(SB - 2));
	vm.state.sp = SP;
	LM_CHECK(run1(misc(M_UNBIND_TO_INDEX, D_IGNORE)) == LM_STOP_HALT);
	LM_CHECK(vm.state.sb == SB && (flags() & QBBFL) == 0);
}

LM_TEST(unbind_to_index_off_a_record_boundary_stops_one_word_below)
{
	setup();
	bind_first();
	bind_second();
	LM_CHECK(lm_t0_unbind_to(&vm, &entry_insn, SB + 3));
	LM_CHECK(vm.state.sb == SB + 2);
}

LM_TEST(unbind_to_on_a_corrupted_special_pdl_ends_at_the_origin)
{
	setup();
	/* Records with no block start: qbbfl never clears, the origin
	 * stops the loop. */
	for (uint32_t i = 0; i < 4; i++) {
		poke(SPDL_O + 2 * i, FIX(i));
		poke(SPDL_O + 2 * i + 1, LOC(CELL));
	}
	vm.state.sb = SPDL_O + 7;
	*a_word(LM_MVAR_MODE_FLAGS) = QBBFL;
	LM_CHECK(!lm_t0_unbind_to(&vm, &entry_insn, 0));
	LM_CHECK(vm.state.stop.reason == LM_STOP_FAULT);
	LM_CHECK(vm.state.sb == SPDL_O - 1 &&
	    peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 0));
}

LM_TEST(unbind_to_index_move_moves_the_value_into_t)
{
	setup();
	bind_first();
	poke(SP - 1, LOC(SB));
	poke(SP, w(LM_CDR_NEXT, LM_DTP_FIX, 33));
	vm.state.sp = SP;
	LM_CHECK(run1(misc(M_UNBIND_TO_INDEX_MOVE, D_PDL)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == FIX(33) && vm.state.sb == SB);
	LM_CHECK(vm.state.sp == SP - 1 &&
	    peek(SP - 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 33));
}

LM_TEST(unbind_to_index_under_n_removes_the_index_under_the_values)
{
	setup();
	bind_first();
	poke(SP - 3, LOC(SB));
	poke(SP - 2, FIX(10));
	poke(SP - 1, FIX(11));
	poke(SP, FIX(2));
	vm.state.sp = SP;
	vm.state.t = FIX(9);
	LM_CHECK(run1(misc(M_UNBIND_TO_INDEX_UNDER_N, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sb == SB && vm.state.sp == SP - 2);
	LM_CHECK(peek(SP - 3) == FIX(10) && peek(SP - 2) == FIX(11));
	LM_CHECK(vm.state.t == FIX(9));
}

LM_TEST(unbind_to_index_under_n_stops_on_zero_or_below_the_pdl)
{
	setup();
	poke(SP, FIX(0));
	LM_CHECK(run1(misc(M_UNBIND_TO_INDEX_UNDER_N, D_IGNORE)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP - 1);

	setup();
	poke(SP, FIX(SP - PDL_AT));
	LM_CHECK(run1(misc(M_UNBIND_TO_INDEX_UNDER_N, D_IGNORE)) ==
	    LM_STOP_FAULT);
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.sb == SB);
}

LM_TEST(bind_entry_writes_the_cell_before_the_record_and_keeps_t)
{
	setup();
	LM_CHECK(lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 012, FIX(5)));
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 5));
	LM_CHECK(peek(SB + 1) == (FIX(7) | START) && peek(SB + 2) == LOC(CELL));
	LM_CHECK(vm.state.sb == SB + 2 && (flags() & QBBFL) != 0);
	LM_CHECK(vm.state.t == FIX(1));
}

LM_TEST(bind_entry_overflow_traps_before_reading_the_cell)
{
	setup();
	vm.state.sb = SPDL_H - 24;
	poke(CELL, w(0, LM_DTP_GC_FORWARD, CELL));
	LM_CHECK(!lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 012, FIX(5)));
	LM_CHECK(same(vm.state.stop.trap, "PDL-OVERFLOW"));
	LM_CHECK(vm.state.sb == SPDL_H - 24 && flags() == 0);
}

LM_TEST(bind_entry_of_a_stack_closure_stops_before_the_record)
{
	setup();
	LM_CHECK(!lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 012,
	    w(0, LM_DTP_STACK_CLOSURE, PDL_AT)));
	LM_CHECK(vm.state.stop.has_mem && vm.state.sb == SB && flags() == 0);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
}

LM_TEST(unbind_block_pops_only_the_current_frames_block)
{
	bool open = false;

	setup();
	/* The caller's block: one binding. */
	LM_CHECK(lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 012, FIX(5)));
	/* A call: qbbfl saved and cleared; the callee binds two. */
	LM_CHECK(lm_t0_set_qbbfl(&vm, &entry_insn, false));
	LM_CHECK(lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 012, FIX(6)));
	LM_CHECK(lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 013, T_WORD));
	LM_CHECK(peek(SB + 3) == (FIX(5) | START) && peek(SB + 5) == NIL_WORD);
	*a_word(LM_MVAR_MODE_FLAGS) |= DEFERRED;
	LM_CHECK(lm_t0_unbind_block(&vm, &entry_insn));
	LM_CHECK(vm.state.sb == SB + 2 && peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 5));
	LM_CHECK(*a_word(ISF) == NIL_WORD);
	LM_CHECK(lm_t0_qbbfl(&vm, &entry_insn, &open) && !open);
	LM_CHECK(vm.state.sb_request && (flags() & DEFERRED) == 0);
	/* The return restores the caller's qbbfl; its block pops next. */
	LM_CHECK(lm_t0_set_qbbfl(&vm, &entry_insn, true));
	LM_CHECK(lm_t0_unbind_block(&vm, &entry_insn));
	LM_CHECK(vm.state.sb == SB && peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 7));
}

LM_TEST(unbind_block_with_no_block_open_stops)
{
	setup();
	bind_first();
	*a_word(LM_MVAR_MODE_FLAGS) = 0;
	LM_CHECK(!lm_t0_unbind_block(&vm, &entry_insn));
	LM_CHECK(vm.state.stop.reason == LM_STOP_FAULT && vm.state.sb == SB + 2);
}

LM_TEST(run_refuses_special_pdl_bounds_out_of_order)
{
	setup();
	vm.special_pdl_origin = 0;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.state.sb = SPDL_O - 2;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.special_pdl_limit = LM_PAGED_LIMIT + 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	/* sb above the limit, and an origin above the limit. */
	setup();
	vm.state.sb = SPDL_H + 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.state.sb = SPDL_O - 1;
	vm.special_pdl_limit = SPDL_O - 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	/* sb at the end, both at the end of the paged space. */
	setup();
	vm.state.sb = LM_PAGED_LIMIT;
	vm.special_pdl_limit = vm.special_pdl_end = LM_PAGED_LIMIT;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	/* The end is exclusive, at most LM_PAGED_LIMIT, and the soft limit
	 * never exceeds it. */
	setup();
	vm.state.sb = SPDL_H;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.special_pdl_end = LM_PAGED_LIMIT + 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
	setup();
	vm.special_pdl_end = SPDL_H - 1;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
}

/* A trap lets sb pass the soft limit; the entry check bounds it by the
 * array's end (stack-group contract 11). */
LM_TEST(run_accepts_sb_above_the_soft_limit_below_the_end)
{
	setup();
	vm.special_pdl_end = SPDL_H + 010;
	vm.state.sb = SPDL_H + 1;
	LM_CHECK(lm_run(&vm, 0) == LM_STOP_BUDGET);
	vm.state.sb = SPDL_H + 007;
	LM_CHECK(lm_run(&vm, 0) == LM_STOP_BUDGET);
	vm.state.sb = SPDL_H + 010;
	LM_CHECK(lm_run(&vm, 0) == LM_STOP_FAULT);
}

LM_TEST(unbind_block_tests_the_deferred_break_once_after_the_block)
{
	setup();
	/* The block binds INHIBIT-SCHEDULING-FLAG twice: T saved, then NIL. */
	*a_word(ISF) = T_WORD;
	LM_CHECK(lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 013, NIL_WORD));
	LM_CHECK(lm_t0_bind_entry(&vm, &entry_insn, FEF_AT + 013, T_WORD));
	*a_word(LM_MVAR_MODE_FLAGS) |= DEFERRED;
	LM_CHECK(lm_t0_unbind_block(&vm, &entry_insn));
	/* Between the pops the flag was NIL; the one test after sees T. */
	LM_CHECK(*a_word(ISF) == T_WORD && vm.state.sb == SB);
	LM_CHECK(!vm.state.sb_request && (flags() & DEFERRED) != 0);
}

LM_TEST(unbind_restores_without_the_write_test)
{
	setup();
	poke(SB + 1, w(0, LM_DTP_STACK_CLOSURE, PDL_AT) | START);
	poke(SB + 2, LOC(CELL));
	vm.state.sb = SB + 2;
	*a_word(LM_MVAR_MODE_FLAGS) = QBBFL;
	LM_CHECK(run1(misc(M_UNBIND_0, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_STACK_CLOSURE, PDL_AT));
}

LM_TEST(unbind_does_not_read_the_a_memory_window_word)
{
	setup();
	bind_first();
	bind_second();
	isf_reads = 0;
	LM_CHECK(run1(misc(M_UNBIND_0, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(isf_reads == 0 && *a_word(ISF) == NIL_WORD);
}

LM_TEST(unbind_to_index_at_or_above_sb_does_nothing)
{
	setup();
	bind_first();
	poke(SP, LOC(SB + 2));
	vm.state.sp = SP;
	LM_CHECK(run1(misc(M_UNBIND_TO_INDEX, D_IGNORE)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sb == SB + 2 && vm.state.sp == SP - 1);
	LM_CHECK(lm_t0_unbind_to(&vm, &entry_insn, SB + 9));
	LM_CHECK(vm.state.sb == SB + 2 && (flags() & QBBFL) != 0);
}

LM_TEST(bind_of_trap_and_free_cells_saves_them_without_trapping)
{
	static const uint32_t types[] = { LM_DTP_TRAP, LM_DTP_FREE };

	for (size_t i = 0; i < 2; i++) {
		setup();
		poke(CELL, w(0, types[i], 1));
		LM_CHECK(run1(nd3(SUB_BIND_POP, REG_FEF, 012)) == LM_STOP_BUDGET);
		LM_CHECK(peek(SB + 1) == (w(0, types[i], 1) | START));
	}
}
