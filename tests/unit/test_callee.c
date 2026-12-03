/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Callees that are not FEFs (docs/callee-contract.md): the dispatch of
 * 1.1, the symbol (2), closures (4.1), MAKE-STACK-CLOSURE (4.2), the
 * entity (5), a number called (10) and the leave from a non-FEF frame
 * (12.1). The memory image is synthetic, with invented values, laid out
 * as the contract's worked examples (14) are: the caller's frame at ap =
 * 5000 (FEF-POINTER 600000, entry state origin 3), ipmark = ap, sp =
 * 5004, its instruction at pc 40.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm/state_layout.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"

#define FRAMES 32u

#define CALLER 0600000u
#define G_FEF  0610000u /* fast, no arguments, one local, start 30 */
#define FEF_WORDS 040u

#define AP     05000u
#define SP     05004u
#define CODE   040u
#define SYM    0400000u  /* NIL; T at SYM + 5; the symbol F at SYM + 10 */
#define F_SYM  (SYM + 010)
#define CLO    0401000u  /* closure lists */
#define CELL   0402000u  /* value cells */
#define SPEC   0403000u  /* a closure specification */
#define UENT   0404000u  /* MICRO-CODE-ENTRY-AREA */
#define UARGS  (UENT + 0200) /* MICRO-CODE-ENTRY-ARGS-INFO-AREA */
#define UCOUNT 020u      /* %NUMBER-OF-MICRO-ENTRIES */
#define SPDL_O 05000000u
#define SPDL_H 05001000u

#define FIX(n)  w(0, LM_DTP_FIX, (n))
#define NIL     w(0, LM_DTP_SYMBOL, SYM)
#define T_WORD  w(0, LM_DTP_SYMBOL, SYM + 5)
#define FEFP(a) w(0, LM_DTP_FEF_POINTER, (a))
#define EVCP(a) w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, (a))
#define LOC(a)  w(0, LM_DTP_LOCATIVE, (a))
#define LIST(a) w(0, LM_DTP_LIST, (a))
#define NEXT(q) lm_q_with_cdr_code((q), LM_CDR_NEXT)
#define LAST(q) lm_q_with_cdr_code((q), LM_CDR_NIL)

/* The special PDL record's flags (15.2, callee contract 1.3). */
#define CLOSURE_BIT LM_SPECPDL_CLOSURE_BINDING_MASK
#define START_BIT   LM_SPECPDL_BLOCK_START_FLAG_MASK

enum { D_IGNORE, D_PDL, D_RETURN, D_LAST };
enum { R_FEF_REG = 0, R_LOCAL = 5, R_ARG = 6 };
enum { OP_CALL = 0, OP_CALL0 = 1, OP_MOVE = 2 };

/* The caller's FEF slot holding the callee. */
enum { S_FN = 6 };

/* MAKE-STACK-CLOSURE with local index a (ND4 sub-opcode 2). */
#define MAKE_STACK_CLOSURE(a) ((uint16_t)(056000u | (a)))

static lm_t vm;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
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
qbbfl(void)
{
	return (*a_word(LM_MVAR_MODE_FLAGS) & LM_M_FLAGS_QBBFL_MASK) != 0;
}

static void
insn(lm_vaddr_t at, uint32_t pc, uint16_t h)
{
	lm_q_t q = peek(at + pc / 2);

	poke(at + pc / 2, pc % 2 ? (q & 0xffffu) | ((lm_q_t)h << 16) :
	    (q & 0xffff0000u) | h);
}

static uint16_t
op(unsigned opcode, unsigned dest, unsigned reg, unsigned offset)
{
	return (uint16_t)((dest << 14) | (opcode << 9) | (reg << 6) | offset);
}

/* A fast-option FEF of FEF_WORDS words: max arguments, nloc locals. */
static void
fast_fef(lm_vaddr_t at, uint32_t start_pc, uint32_t max, uint32_t nloc)
{
	poke(at + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_FAST_ARG_MASK | LM_FEFH_NO_ADL_MASK |
	    (start_pc << LM_FEF_START_PC_POS)));
	poke(at + LM_FEFHI_STORAGE_LENGTH, FIX(FEF_WORDS));
	poke(at + LM_FEFHI_FCTN_NAME, NIL);
	poke(at + LM_FEFHI_FAST_ARG_OPT,
	    FIX((max << LM_FEFHI_FSO_MIN_ARGS_POS) | max));
	poke(at + LM_FEFHI_SV_BITMAP, FIX(0));
	poke(at + LM_FEFHI_MISC, FIX(nloc));
}

static void
setup(void)
{
	static const uint32_t pages[] = {
		9, 10, 11, CALLER >> 8, G_FEF >> 8, SYM >> 8, CLO >> 8,
		CELL >> 8, SPEC >> 8, UENT >> 8, SPDL_O >> 8, (SPDL_O >> 8) + 1,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	for (uint32_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		LM_CHECK(test_pht_map(pages[i], i + 1, LM_XLATE_READ_WRITE, 0));

	/* The caller: ten locals, so MAKE-STACK-CLOSURE has room (4.2). */
	fast_fef(CALLER, CODE, 0, 012);
	fast_fef(G_FEF, 030, 0, 1);
	insn(G_FEF, 030, op(OP_MOVE, D_RETURN, R_LOCAL, 0));
	poke(CELL, FIX(5));
	poke(CELL + 1, FIX(6));

	poke(AP - 3, FIX(0));
	poke(AP - 2, FIX(0));
	poke(AP - 1, FIX(3));
	poke(AP, FEFP(CALLER));
	poke(AP + 1, FIX(3));
	vm = (lm_t){
		.state = {
			.fef = FEFP(CALLER), .pc = CODE,
			.ap = AP, .ipmark = AP, .sp = SP, .sb = SPDL_O - 1,
			.t = FIX(1),
		},
		.pdl_origin = 04700, .pdl_limit = 05777,
		.special_pdl_origin = SPDL_O, .special_pdl_limit = SPDL_H,
		.special_pdl_end = SPDL_H,
		.constants_known = true, .constants_origin = 0,
		.localp_known = true, .nil_known = true, .nil = NIL,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	*a_word(LM_AVAR_TAIL_RECURSION_FLAG) = NIL;
	*a_word(LM_AVAR_INHIBIT_SCHEDULING_FLAG) = NIL;
	*a_word(LM_AVAR_LEXICAL_ENVIRONMENT) = NIL;
	*a_word(LM_AVAR_SELF) = NIL;
	*a_word(LM_AVAR_METHOD_SUBROUTINE_POINTER) = FIX(021);
	*a_word(LM_AVAR_METHOD_SEARCH_POINTER) = FIX(022);
	vm.a_memory[LM_AM_A_AMCENT] = FIX(UCOUNT);
	vm.a_memory[LM_AM_A_V_MICRO_CODE_ENTRY_AREA] = FIX(UENT);
	vm.a_memory[LM_AM_A_V_MICRO_CODE_ENTRY_ARGS_INFO_AREA] = FIX(UARGS);
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
}

static lm_run_t
step_at(uint32_t pc, uint16_t h)
{
	insn(lm_q_pointer(vm.state.fef), pc, h);
	vm.state.pc = pc;
	return lm_run(&vm, 1);
}

/* CALL0 of the word in the caller's slot S_FN, with D-IGNORE. */
static lm_run_t
call0(lm_q_t fn)
{
	poke(CALLER + S_FN, fn);
	return step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_FN));
}

static bool
contains(const char *s, const char *part)
{
	return s != NULL && strstr(s, part) != NULL;
}

static bool
stopped(lm_run_t reason, const char *part)
{
	return vm.state.stop.reason == reason && contains(vm.state.stop.what, part);
}

static bool
trapped(const char *name)
{
	return vm.state.stop.reason == LM_STOP_UNIMPLEMENTED &&
	    vm.state.stop.trap != NULL && strcmp(vm.state.stop.trap, name) == 0;
}

/* G entered at 05010 with no arguments (14.4 step 4 after the redispatch). */
static bool
entered_g(void)
{
	return vm.state.ap == 05010 && vm.state.ipmark == 05010 &&
	    vm.state.fef == FEFP(G_FEF) && vm.state.pc == 030 &&
	    peek(05010) == FEFP(G_FEF) && peek(04776) == FIX(041);
}

LM_TEST(callee_symbol_stores_its_function_cell_and_redispatches)
{
	setup();
	poke(F_SYM + 2, NEXT(FEFP(G_FEF)));
	LM_CHECK(call0(w(0, LM_DTP_SYMBOL, F_SYM)) == LM_STOP_BUDGET);
	/* The whole word is stored (2 step 2) and entered as fn, CDR code
	 * included (14.7 step 1); one leave (2 step 3). */
	LM_CHECK(vm.state.ap == 05010 && vm.state.fef == NEXT(FEFP(G_FEF)));
	LM_CHECK(peek(05010) == NEXT(FEFP(G_FEF)) && peek(04776) == FIX(041));
}

LM_TEST(callee_undefined_function_traps_in_the_function_cell_read)
{
	setup();
	poke(F_SYM + 2, w(0, LM_DTP_NULL, F_SYM));
	LM_CHECK(call0(w(0, LM_DTP_SYMBOL, F_SYM)) == LM_STOP_UNIMPLEMENTED);
	/* Not left, not entered (13). */
	LM_CHECK(vm.state.stop.trap != NULL);
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == 05010);
	LM_CHECK(peek(04776) == FIX(0));
}

LM_TEST(callee_closure_binds_its_cell_and_enters_its_function)
{
	setup();
	poke(CLO, NEXT(FEFP(G_FEF)));
	poke(CLO + 1, NEXT(LOC(CELL)));
	poke(CLO + 2, LAST(LIST(CELL + 1)));
	poke(CELL, LAST(FIX(5)));
	LM_CHECK(call0(w(0, LM_DTP_CLOSURE, CLO)) == LM_STOP_BUDGET);
	LM_CHECK(entered_g());
	/* E2: the record, with the closure and block-start bits; the cell
	 * forwarded to the closure's value cell with its own CDR code. */
	LM_CHECK(vm.state.sb == SPDL_O + 1 && qbbfl());
	LM_CHECK(peek(SPDL_O) == (FIX(5) | CLOSURE_BIT | START_BIT));
	LM_CHECK(peek(SPDL_O + 1) == LOC(CELL));
	LM_CHECK(peek(CELL) == LAST(EVCP(CELL + 1)));
	/* G's return pops the binding (14.8 step 4). */
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(peek(CELL) == LAST(FIX(5)) && vm.state.sb == SPDL_O - 1);
	LM_CHECK(!qbbfl() && vm.state.ap == AP);
}

LM_TEST(callee_closure_skips_a_cell_already_forwarded_to_its_value_cell)
{
	setup();
	poke(CLO, NEXT(FEFP(G_FEF)));
	poke(CLO + 1, NEXT(LOC(CELL)));
	poke(CLO + 2, LAST(LIST(CELL + 1)));
	poke(CELL, EVCP(CELL + 1));
	LM_CHECK(call0(w(0, LM_DTP_CLOSURE, CLO)) == LM_STOP_BUDGET);
	LM_CHECK(entered_g());
	LM_CHECK(vm.state.sb == SPDL_O - 1 && !qbbfl());
}

LM_TEST(callee_closure_binds_its_lexical_environment)
{
	setup();
	poke(CLO, NEXT(FEFP(G_FEF)));
	poke(CLO + 1, LAST(LIST(CLO + 010)));
	*a_word(LM_AVAR_LEXICAL_ENVIRONMENT) = NEXT(LIST(CLO + 020));
	LM_CHECK(call0(w(0, LM_DTP_CLOSURE, CLO)) == LM_STOP_BUDGET);
	LM_CHECK(entered_g());
	/* bind-variable (1.3): the old typed pointer, raw, and a locative to
	 * the A-memory variable. */
	LM_CHECK(vm.state.sb == SPDL_O + 1 && qbbfl());
	LM_CHECK(peek(SPDL_O) == (LIST(CLO + 020) | CLOSURE_BIT | START_BIT));
	LM_CHECK(peek(SPDL_O + 1) == LOC(LM_AVAR_LEXICAL_ENVIRONMENT));
	LM_CHECK(*a_word(LM_AVAR_LEXICAL_ENVIRONMENT) == LIST(CLO + 010));

	/* The same environment already bound: no record (4.1 step 4). */
	setup();
	poke(CLO, NEXT(FEFP(G_FEF)));
	poke(CLO + 1, LAST(LIST(CLO + 010)));
	*a_word(LM_AVAR_LEXICAL_ENVIRONMENT) = LIST(CLO + 010);
	LM_CHECK(call0(w(0, LM_DTP_CLOSURE, CLO)) == LM_STOP_BUDGET);
	LM_CHECK(entered_g() && vm.state.sb == SPDL_O - 1 && !qbbfl());
}

LM_TEST(callee_closure_binding_traps_pdl_overflow_when_the_special_pdl_is_full)
{
	setup();
	poke(CLO, NEXT(FEFP(G_FEF)));
	poke(CLO + 1, LAST(LIST(CLO + 010)));
	vm.state.sb = SPDL_H - 030;
	LM_CHECK(call0(w(0, LM_DTP_CLOSURE, CLO)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("PDL-OVERFLOW") && vm.state.sb == SPDL_H - 030);
	/* Left and finished, the slot replaced (4.1 steps 1-3). */
	LM_CHECK(vm.state.ap == 05010 && peek(05010) == FEFP(G_FEF));
}

LM_TEST(callee_entity_binds_self_and_saves_the_method_pointers)
{
	setup();
	poke(CLO, LAST(FEFP(G_FEF)));
	LM_CHECK(call0(w(0, LM_DTP_ENTITY, CLO)) == LM_STOP_BUDGET);
	LM_CHECK(entered_g() && qbbfl() && vm.state.sb == SPDL_O + 5);
	/* SELF bound, then the two method pointers saved (5 steps 2-3). */
	LM_CHECK(peek(SPDL_O) == (NIL | CLOSURE_BIT | START_BIT));
	LM_CHECK(peek(SPDL_O + 1) == LOC(LM_AVAR_SELF));
	LM_CHECK(peek(SPDL_O + 2) == (FIX(021) | CLOSURE_BIT));
	LM_CHECK(peek(SPDL_O + 3) == LOC(LM_AVAR_METHOD_SUBROUTINE_POINTER));
	LM_CHECK(peek(SPDL_O + 4) == (FIX(022) | CLOSURE_BIT));
	LM_CHECK(peek(SPDL_O + 5) == LOC(LM_AVAR_METHOD_SEARCH_POINTER));
	LM_CHECK(*a_word(LM_AVAR_SELF) == w(0, LM_DTP_ENTITY, CLO));
	LM_CHECK(*a_word(LM_AVAR_METHOD_SUBROUTINE_POINTER) == FIX(021));
	/* G's return restores SELF. */
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET);
	LM_CHECK(*a_word(LM_AVAR_SELF) == NIL && vm.state.sb == SPDL_O - 1);
}

LM_TEST(callee_number_finishes_the_frame_and_traps)
{
	setup();
	poke(CALLER + S_FN, FIX(4));
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_FN)) ==
	    LM_STOP_BUDGET);
	poke(05007, FIX(LM_LP_ENS_LCTYP_MASK | 0377));
	LM_CHECK(step_at(042, op(OP_MOVE, D_PDL, R_ARG, 0)) == LM_STOP_BUDGET);
	LM_CHECK(step_at(044, op(OP_MOVE, D_LAST, R_ARG, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("NUMBER-CALLED-AS-FUNCTION"));
	/* Finish (1.2): two arguments, bit 16 kept, the rest cleared. */
	LM_CHECK(vm.state.ap == 05010 && peek(04776) == FIX(045));
	LM_CHECK(peek(05007) == FIX(LM_LP_ENS_LCTYP_MASK | 01000));

	setup();
	*a_word(LM_MVAR_MODE_FLAGS) |= LM_M_FLAGS_TRAP_ON_CALL_MASK;
	LM_CHECK(call0(FIX(4)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("CALL-TRAP") && vm.state.ap == 05010);
}

LM_TEST(callee_rows_of_later_parts_stop_before_the_leave)
{
	static const unsigned types[] = {
		LM_DTP_INSTANCE, LM_DTP_SELECT_METHOD,
		LM_DTP_ARRAY_POINTER, LM_DTP_LIST, LM_DTP_LOCATIVE,
		LM_DTP_STACK_GROUP,
	};

	for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
		setup();
		LM_CHECK(call0(w(0, types[i], CLO)) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(vm.state.stop.trap == NULL);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "S3.5 part") ||
		    stopped(LM_STOP_UNIMPLEMENTED, "S3.7"));
		LM_CHECK(vm.state.ap == AP && peek(04776) == FIX(0));
	}
	setup();
	LM_CHECK(call0(w(0, LM_DTP_HEADER, 0)) == LM_STOP_HALT);
}

LM_TEST(callee_leave_from_a_frame_without_a_fef_keeps_the_low_15_bits)
{
	setup();
	poke(CALLER + S_FN, FEFP(G_FEF));
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_FN)) ==
	    LM_STOP_BUDGET);
	/* 12.1: pc 43 + 2 * (600000 - 620000) taken mod 2^15. G takes no
	 * argument, so its entry traps after the leave. */
	poke(AP, w(0, LM_DTP_INSTANCE, 0620000));
	LM_CHECK(step_at(042, op(OP_MOVE, D_LAST, R_ARG, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("FUNCTION-ENTRY") && peek(04776) == FIX(040043));
}

/* E3's frame: locals 5003-5014 NIL, f pushed at 5015. */
static void
stack_closure_frame(void)
{
	poke(CALLER + 016, LIST(SPEC)); /* PC-IN-WORDS 20, less 2 */
	poke(SPEC, LAST(FIX(0)));
	for (lm_vaddr_t a = 05003; a <= 05014; a++)
		poke(a, NIL);
	poke(05015, FEFP(G_FEF));
	vm.state.sp = 05015;
	*a_word(LM_AVAR_LEXICAL_ENVIRONMENT) = LIST(CLO + 030);
}

LM_TEST(callee_e3_make_stack_closure_builds_the_vector_and_the_closure)
{
	setup();
	stack_closure_frame();
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(2)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == 05015 && vm.state.pc == 041);
	LM_CHECK(vm.state.t == FIX(1));
	LM_CHECK(peek(05015) == w(0, LM_DTP_STACK_CLOSURE, 05005));
	LM_CHECK(peek(04777) == FIX(3 | LM_LP_ENS_UNSAFE_REST_ARG_MASK));
	/* The closure vector (step 5). */
	LM_CHECK(peek(05012) == LAST(EVCP(05001)));
	LM_CHECK(peek(05011) == LIST(05000) && peek(05013) == LIST(05012));
	/* The four slots (step 6). */
	LM_CHECK(peek(05005) == NEXT(FEFP(G_FEF)));
	LM_CHECK(peek(05006) == LAST(LIST(05007)));
	LM_CHECK(peek(05007) == LIST(05012));
	LM_CHECK(peek(05010) == w(LM_CDR_ERROR, LM_DTP_LIST, CLO + 030));
}

LM_TEST(callee_make_stack_closure_built_before_only_pushes_it)
{
	setup();
	stack_closure_frame();
	poke(05005, NEXT(FEFP(G_FEF)));
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(2)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05015) == w(0, LM_DTP_STACK_CLOSURE, 05005));
	LM_CHECK(peek(05013) == NIL && peek(05012) == NIL);
}

LM_TEST(callee_make_stack_closure_marks_a_local_by_bit_24)
{
	setup();
	stack_closure_frame();
	/* Bit 24 marks a local: index 1 plus o = 5003 - 5000 - 1. */
	poke(SPEC, LAST(FIX((1u << 24) | 1)));
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(0)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05012) == LAST(EVCP(05004)));
	LM_CHECK(peek(05005) == LIST(05012));
}

LM_TEST(callee_make_stack_closure_reuses_the_frames_vector)
{
	setup();
	stack_closure_frame();
	poke(05013, LIST(05012));
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(0)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == LIST(05012) && peek(05012) == NIL);
	LM_CHECK(peek(05003) == NEXT(FEFP(G_FEF)));
}

LM_TEST(callee_make_stack_closure_stops_when_the_slots_leave_the_block)
{
	setup();
	stack_closure_frame();
	/* k + 3 = 5015 lies past the last local below sp (CE7). */
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(7)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "slots lie outside the local block"));
	LM_CHECK(vm.state.sp == 05015 && peek(04777) == FIX(3));
	/* The slots meet a vector whose list head is at 5005. */
	setup();
	stack_closure_frame();
	poke(05013, LIST(05006));
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "slots meet the frame's closure vector"));
	LM_CHECK(peek(05003) == NIL);
	/* A vector of four elements would reach the slots 5005-5010. */
	setup();
	stack_closure_frame();
	poke(SPEC, NEXT(FIX(0)));
	poke(SPEC + 1, NEXT(FIX(1)));
	poke(SPEC + 2, NEXT(FIX(2)));
	poke(SPEC + 3, LAST(FIX(3)));
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(2)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "vector meets its closure's slots"));
	LM_CHECK(peek(05012) == NEXT(EVCP(05001)) && peek(05011) == NIL);
}

LM_TEST(callee_make_stack_closure_with_no_specification_uses_t)
{
	setup();
	stack_closure_frame();
	poke(CALLER + 016, NIL);
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(2)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05013) == T_WORD && peek(05007) == T_WORD);
	LM_CHECK(peek(05012) == NIL);
}

LM_TEST(callee_stack_closure_call_binds_its_lexical_environment)
{
	setup();
	stack_closure_frame();
	LM_CHECK(step_at(CODE, MAKE_STACK_CLOSURE(2)) == LM_STOP_BUDGET);
	/* E3's closure: (G (cv . environment)) at 5005, the cons at 5007. */
	LM_CHECK(call0(w(0, LM_DTP_STACK_CLOSURE, 05005)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.ap == 05021 && vm.state.fef == FEFP(G_FEF));
	LM_CHECK(peek(05021) == FEFP(G_FEF) && vm.state.sb == SPDL_O + 1);
	LM_CHECK(*a_word(LM_AVAR_LEXICAL_ENVIRONMENT) == LIST(05007));
	LM_CHECK(peek(SPDL_O + 1) == LOC(LM_AVAR_LEXICAL_ENVIRONMENT));
}

LM_TEST(callee_closure_of_a_number_redispatches_and_traps)
{
	setup();
	poke(CLO, LAST(FIX(4)));
	LM_CHECK(call0(w(0, LM_DTP_CLOSURE, CLO)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("NUMBER-CALLED-AS-FUNCTION"));
	LM_CHECK(peek(05010) == FIX(4) && vm.state.ap == 05010);
	LM_CHECK(peek(04776) == FIX(041));
}

/*
 * Microcode entries (3). Misc numbers are decimal, as the catalog's rows
 * are; MICRO-CODE-ENTRY-AREA holds the number less 128 (octal 200).
 */
enum {
	MISC_PDL_POP = 146, MISC_CADDR = 171, MISC_TRUE = 225, MISC_CONS = 246,
	MISC_LIST = 286,
};

#define UE(u) w(0, LM_DTP_U_ENTRY, (u))

/* Entry u: misc `misc`, args-info min to max. */
static void
u_entry(uint32_t u, unsigned misc, uint32_t min, uint32_t max)
{
	poke(UENT + u, FIX(misc - 0200));
	poke(UARGS + u, FIX((min << LM_ARG_DESC_MIN_ARGS_POS) | max));
}

/* CALL of fn at pc 40, then the argument pushed by D-LAST at pc 42. */
static lm_run_t
call1(lm_q_t fn, lm_q_t arg)
{
	poke(CALLER + S_FN, fn);
	poke(CALLER + S_FN + 1, arg);
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_FN)) ==
	    LM_STOP_BUDGET);
	return step_at(042, op(OP_MOVE, D_LAST, R_FEF_REG, S_FN + 1));
}

/* The list (1 2 7), CDR-coded, at CLO + 40. */
static lm_q_t
list_127(void)
{
	poke(CLO + 040, NEXT(FIX(1)));
	poke(CLO + 041, NEXT(FIX(2)));
	poke(CLO + 042, LAST(FIX(7)));
	return LIST(CLO + 040);
}

LM_TEST(callee_u_entry_runs_its_misc_and_returns_its_value)
{
	setup();
	u_entry(012, MISC_CADDR, 1, 1);
	poke(CALLER + S_FN, UE(012));
	poke(CALLER + S_FN + 1, list_127());
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_FN)) ==
	    LM_STOP_BUDGET);
	poke(05007, FIX(LM_LP_ENS_LCTYP_MASK | 0377));
	LM_CHECK(step_at(042, op(OP_MOVE, D_LAST, R_FEF_REG, S_FN + 1)) ==
	    LM_STOP_BUDGET);
	/* E1: left, the entry state one argument with bit 16 cleared (3
	 * step 5), the misc run on the argument, the frame returned to the
	 * caller's D-IGNORE with the value in t. */
	LM_CHECK(peek(04776) == FIX(043) && peek(05007) == FIX(0400));
	LM_CHECK(lm_q_with_cdr_code(vm.state.t, 0) == FIX(7));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP && vm.state.sp == SP);
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.pc == 043);
}

LM_TEST(callee_u_entry_with_wrong_arguments_traps_function_entry)
{
	setup();
	u_entry(012, MISC_CADDR, 1, 1);
	LM_CHECK(call0(UE(012)) == LM_STOP_UNIMPLEMENTED);
	/* Entered, FIX e pushed (3 step 8, 13). */
	LM_CHECK(trapped("FUNCTION-ENTRY") && peek(04776) == FIX(041));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05011);
	LM_CHECK(peek(05011) == FIX(LM_M_ESUBS_TOO_FEW_ARGS_MASK));

	setup();
	u_entry(012, MISC_CADDR, 0, 0);
	LM_CHECK(call1(UE(012), list_127()) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("FUNCTION-ENTRY") && vm.state.sp == 05012);
	LM_CHECK(peek(05012) == FIX(LM_M_ESUBS_TOO_MANY_ARGS_MASK));
}

LM_TEST(callee_u_entry_out_of_range_traps_after_the_leave)
{
	/* A count word that is all pointer: the two readings of 3 step 1
	 * (the whole word, its pointer) agree. */
	setup();
	vm.a_memory[LM_AM_A_AMCENT] = UCOUNT;
	LM_CHECK(call0(UE(UCOUNT)) == LM_STOP_UNIMPLEMENTED);
	/* Left, not entered (3 step 1, 13). */
	LM_CHECK(trapped("MICRO-CODE-ENTRY-OUT-OF-RANGE"));
	LM_CHECK(peek(04776) == FIX(041) && vm.state.ap == AP);
	LM_CHECK(vm.state.ipmark == 05010 && vm.state.sp == 05010);

	/* A fixnum count: they disagree for u at or past the count. */
	setup();
	LM_CHECK(call0(UE(UCOUNT)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.trap == NULL && vm.state.ap == AP);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "%NUMBER-OF-MICRO-ENTRIES"));
}

LM_TEST(callee_u_entry_no_longer_microcoded_redispatches_on_its_word)
{
	setup();
	poke(UENT + 012, FEFP(G_FEF));
	LM_CHECK(call0(UE(012)) == LM_STOP_BUDGET);
	/* 3 step 3: the slot replaced, G entered with the one leave. */
	LM_CHECK(entered_g());
}

LM_TEST(callee_u_entry_trap_on_calls_traps_with_the_frame_entered)
{
	setup();
	u_entry(012, MISC_CADDR, 1, 1);
	*a_word(LM_MVAR_MODE_FLAGS) |= LM_M_FLAGS_TRAP_ON_CALL_MASK;
	LM_CHECK(call1(UE(012), list_127()) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("CALL-TRAP"));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05011);
	LM_CHECK(peek(05007) == FIX(0400));
}

LM_TEST(callee_u_entry_past_the_base_microcode_stops)
{
	setup();
	poke(UENT + 012, FIX(0600));
	poke(UARGS + 012, FIX(0));
	LM_CHECK(call0(UE(012)) == LM_STOP_UNIMPLEMENTED);
	/* CE2: entered (step 5 runs first), nothing run. */
	LM_CHECK(vm.state.stop.trap == NULL);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "CE2"));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05010);

	/* Misc 263 has no row; the stop comes before the trap-on-calls of
	 * step 7. */
	setup();
	u_entry(012, 263, 0, 0);
	*a_word(LM_MVAR_MODE_FLAGS) |= LM_M_FLAGS_TRAP_ON_CALL_MASK;
	LM_CHECK(call0(UE(012)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.trap == NULL);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "3 step 6"));
}

LM_TEST(callee_u_entry_misc_that_traps_traps_in_the_entered_frame)
{
	setup();
	u_entry(012, MISC_CADDR, 1, 1);
	LM_CHECK(call1(UE(012), FIX(3)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.trap != NULL && vm.state.ap == 05010);
}

LM_TEST(callee_u_entry_runs_only_rows_marked_callable)
{
	/* %SPREAD (201) would leave the frame unreturned. Its microcode entry
	 * stops before it runs: nothing popped, nothing pushed. */
	setup();
	u_entry(012, 201, 1, 1);
	LM_CHECK(call1(UE(012), NIL) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "not marked callable"));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05011);

	/* %ACTIVATE-OPEN-CALL-BLOCK (349) would activate the frame again. */
	setup();
	u_entry(012, 349, 0, 0);
	LM_CHECK(call0(UE(012)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "not marked callable"));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05010);

	/* A marked row runs and returns (NOT, 226). */
	setup();
	u_entry(012, 226, 1, 1);
	LM_CHECK(call1(UE(012), NIL) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == T_WORD && vm.state.ap == AP && vm.state.sp == SP);
}

LM_TEST(callee_u_entry_stops_for_a_misc_not_callable_as_a_function)
{
	static const struct {
		unsigned misc, min, max;
		const char *why;
	} cases[] = {
		{MISC_LIST, 0, 077, "not marked callable"},
		{MISC_PDL_POP, 0, 0, "not marked callable"},
		{MISC_CONS, 0, 0, "argument count differs"},
		{MISC_TRUE, 0, 0, "not marked callable"},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		setup();
		u_entry(012, cases[i].misc, cases[i].min, cases[i].max);
		LM_CHECK(call0(UE(012)) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(vm.state.stop.trap == NULL);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, cases[i].why));
		LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05010);
	}
}
