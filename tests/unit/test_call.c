/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Calls and returns (docs/instruction-contract.md section 14). The memory
 * image is synthetic, with invented values, laid out as the contract's
 * worked examples (14.12) are, and the tests named after an example check
 * it: the caller's frame at ap = 5000 (FEF-POINTER 600000, entry state
 * origin 3, the word at 5001 FIX 3, at 5003 FIX 7), ipmark = 5000, sp =
 * 5004, its instruction at pc 40. Its FEF slots name the callees.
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
#define H_FEF  0620000u /* fast, one argument, no locals, start 24 */
#define K_FEF  0630000u /* ADL: REQ, OPT with an alternate start, AUX */
#define L_FEF  0640000u /* fast, one argument and a rest argument */
#define F_FEF  0650000u /* fast, one argument, no locals */
#define G2_FEF 0660000u /* fast, one argument, no locals */
#define R_FEF  0670000u /* fast, one argument, one local; calls itself */
#define S_FEF  0700000u /* fast, one special argument */
#define A_FEF  0710000u /* ADL: special REQ, then REST */
#define Z_FEF  0720000u /* ADL, no entries */
#define MV_F   0730000u /* fast, no arguments, no locals; start 30 */
#define MV_H   0740000u /* fast, no arguments, no locals; start 30 */
#define FEF_WORDS 040u

#define AP     05000u
#define SP     05004u
#define CODE   040u
#define CELL   02000500u
#define SYM    0400000u
#define SPDL_O 05000000u
#define SPDL_H 05001000u

#define FIX(n)  w(0, LM_DTP_FIX, (n))
#define NIL     w(0, LM_DTP_SYMBOL, SYM)
#define T_WORD  w(0, LM_DTP_SYMBOL, SYM + 5)
#define FEFP(a) w(0, LM_DTP_FEF_POINTER, (a))
#define NEXT(q) lm_q_with_cdr_code((q), LM_CDR_NEXT)
#define LAST(q) lm_q_with_cdr_code((q), LM_CDR_NIL)

enum { D_IGNORE, D_PDL, D_RETURN, D_LAST };
enum { R_FEF_REG = 0, R_LOCAL = 5, R_ARG = 6 };
enum { OP_CALL = 0, OP_CALL0 = 1, OP_MOVE = 2 };

/* The caller's FEF slots. */
enum { S_G = 6, S_H = 7, S_K = 010, S_ONE = 011, S_TWO = 012, S_FOUR = 013,
    S_F = 014, S_G2 = 015, S_L = 016, S_S = 017 };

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
contains(const char *s, const char *part)
{
	return s != NULL && strstr(s, part) != NULL;
}

static bool
qbbfl(void)
{
	return (*a_word(LM_MVAR_MODE_FLAGS) & LM_M_FLAGS_QBBFL_MASK) != 0;
}

/* Puts halfword h at `pc` of the FEF at `at`. */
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

/* A FEF of FEF_WORDS words with the given header flags. */
static void
fef(lm_vaddr_t at, uint32_t start_pc, uint32_t flags, lm_q_t fast,
    lm_q_t misc)
{
	poke(at + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) | flags |
	    (start_pc << LM_FEF_START_PC_POS)));
	poke(at + LM_FEFHI_STORAGE_LENGTH, FIX(FEF_WORDS));
	poke(at + LM_FEFHI_FCTN_NAME, NIL);
	poke(at + LM_FEFHI_FAST_ARG_OPT, fast);
	poke(at + LM_FEFHI_SV_BITMAP, FIX(0));
	poke(at + LM_FEFHI_MISC, misc);
}

/* A fast-option FEF: min and max arguments, nloc locals. */
static void
fast_fef(lm_vaddr_t at, uint32_t start_pc, uint32_t min, uint32_t max,
    uint32_t nloc, uint32_t rest)
{
	fef(at, start_pc, LM_FEFH_FAST_ARG_MASK | LM_FEFH_NO_ADL_MASK,
	    FIX((min << LM_FEFHI_FSO_MIN_ARGS_POS) | max | rest), FIX(nloc));
}

static lm_q_t
adl(unsigned syntax, unsigned init, bool special)
{
	return FIX((syntax << LM_FEF_ARG_SYNTAX_POS) | init |
	    (special ? LM_FEF_SPECIAL_BIT_MASK : 0));
}

/* An ADL FEF whose `n` entries start at word 7. */
static void
adl_fef(lm_vaddr_t at, uint32_t start_pc, uint32_t n)
{
	fef(at, start_pc, 0, FIX(0),
	    FIX((7u << LM_FEFHI_MS_ARG_DESC_ORG_POS) |
	    (n << LM_FEFHI_MS_BIND_DESC_LENGTH_POS)));
}

static void
setup(void)
{
	static const uint32_t pages[] = {
		9, 10, 11, CALLER >> 8, G_FEF >> 8, H_FEF >> 8, K_FEF >> 8,
		L_FEF >> 8, F_FEF >> 8, G2_FEF >> 8, R_FEF >> 8, S_FEF >> 8,
		A_FEF >> 8, Z_FEF >> 8, SYM >> 8, CELL >> 8, SPDL_O >> 8,
		(SPDL_O >> 8) + 1, MV_F >> 8, MV_H >> 8,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	for (uint32_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		LM_CHECK(test_pht_map(pages[i], i + 1, LM_XLATE_READ_WRITE, 0));

	fef(CALLER, CODE, LM_FEFH_NO_ADL_MASK, FIX(0), FIX(0));
	poke(CALLER + S_G, FEFP(G_FEF));
	poke(CALLER + S_H, FEFP(H_FEF));
	poke(CALLER + S_K, FEFP(K_FEF));
	poke(CALLER + S_ONE, FIX(1));
	poke(CALLER + S_TWO, FIX(2));
	poke(CALLER + S_FOUR, FIX(4));
	poke(CALLER + S_F, FEFP(F_FEF));
	poke(CALLER + S_G2, FEFP(G2_FEF));
	poke(CALLER + S_L, FEFP(L_FEF));
	poke(CALLER + S_S, FEFP(S_FEF));

	fast_fef(G_FEF, 030, 0, 0, 1, 0);
	insn(G_FEF, 030, op(OP_MOVE, D_RETURN, R_LOCAL, 0));
	fast_fef(H_FEF, 024, 1, 1, 0, 0);
	insn(H_FEF, 024, op(OP_MOVE, D_RETURN, R_ARG, 0));
	fast_fef(F_FEF, 030, 1, 1, 0, 0);
	insn(F_FEF, 030, op(OP_MOVE, D_RETURN, R_ARG, 0));
	fast_fef(G2_FEF, 030, 1, 1, 0, 0);
	insn(G2_FEF, 030, op(OP_MOVE, D_RETURN, R_ARG, 0));
	fast_fef(L_FEF, 020, 1, 1, 1, LM_ARG_DESC_EVALED_REST_MASK);

	/* K: REQ; OPT, FEF-INI-OPT-SA, alternate start 36; AUX, FEF-INI-NIL. */
	adl_fef(K_FEF, 032, 3);
	poke(K_FEF + 7, adl(LM_FEF_ARG_REQ, LM_FEF_INI_NONE, false));
	poke(K_FEF + 010, adl(LM_FEF_ARG_OPT, LM_FEF_INI_OPT_SA, false));
	poke(K_FEF + 011, FIX(036));
	poke(K_FEF + 012, adl(LM_FEF_ARG_AUX, LM_FEF_INI_NIL, false));

	poke(05000 - 3, FIX(0));
	poke(05000 - 2, FIX(0));
	poke(05000 - 1, FIX(3));
	poke(AP, FEFP(CALLER));
	poke(AP + 1, FIX(3));
	poke(AP + 3, FIX(7));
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
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
}

/* Runs n instructions; true when all of them completed. */
static bool
run(uint32_t n)
{
	return lm_run(&vm, n) == LM_STOP_BUDGET;
}

/* Runs one instruction at the caller's pc; returns why it stopped. */
static lm_run_t
step_at(uint32_t pc, uint16_t h)
{
	insn(lm_q_pointer(vm.state.fef), pc, h);
	vm.state.pc = pc;
	return lm_run(&vm, 1);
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

LM_TEST(call_c1_call0_enters_a_fast_fef)
{
	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == FIX(0204010) && peek(05006) == FIX(0));
	LM_CHECK(peek(05007) == FIX(1) && peek(05010) == FEFP(G_FEF));
	LM_CHECK(peek(04776) == FIX(041) && peek(05011) == NIL);
	LM_CHECK(vm.state.ap == 05010 && vm.state.ipmark == 05010);
	LM_CHECK(vm.state.sp == 05011 && vm.state.fef == FEFP(G_FEF));
	LM_CHECK(vm.state.pc == 030 && vm.state.t == 0 && !qbbfl());
}

LM_TEST(call_c2_return_to_d_pdl)
{
	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(1));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(NIL));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP);
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.pc == 041);
	LM_CHECK(vm.state.t == NIL && !qbbfl());
}

LM_TEST(call_c3_one_argument_returns_to_d_ignore)
{
	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_H)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == FIX(04010) && peek(05010) == FEFP(H_FEF));
	LM_CHECK(vm.state.ipmark == 05010 && vm.state.sp == 05010);
	LM_CHECK(vm.state.ap == AP && vm.state.t == FEFP(H_FEF));
	LM_CHECK(step_at(042, op(OP_MOVE, D_LAST, R_ARG, 0)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05011) == LAST(FIX(3)) && peek(04776) == FIX(043));
	LM_CHECK(vm.state.ap == 05010 && peek(05007) == FIX(0402));
	LM_CHECK(vm.state.pc == 024 && vm.state.t == 0 && vm.state.sp == 05011);
	vm.localp_known = false;
	LM_CHECK(run(1));
	LM_CHECK(vm.state.sp == SP && vm.state.ap == AP && vm.state.ipmark == AP);
	LM_CHECK(vm.state.pc == 043 && vm.state.t == FIX(3));
	/* A return makes LOCAL addresses known (D7). */
	LM_CHECK(vm.localp_known);
}

LM_TEST(call_entry_makes_local_addresses_known)
{
	setup();
	vm.localp_known = false;
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.localp_known);
	/* G's MOVE D-RETURN LOCAL|0 runs before any frame has returned (D7). */
	LM_CHECK(run(1));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(NIL));
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.pc == 041);
}

/* Calls K with the arguments FIX 3 (ARG|0) and FIX 7 (LOCAL|0). */
static void
call_k(unsigned args)
{
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_K)) ==
	    LM_STOP_BUDGET);
	if (args == 2)
		LM_CHECK(step_at(041, op(OP_MOVE, D_PDL, R_ARG, 0)) ==
		    LM_STOP_BUDGET);
	LM_CHECK(step_at(042, op(OP_MOVE, D_LAST, R_LOCAL, 0)) ==
	    LM_STOP_BUDGET);
}

LM_TEST(call_c4_optional_argument_takes_its_alternate_start)
{
	setup();
	call_k(2);
	LM_CHECK(peek(05011) == NEXT(FIX(3)) && peek(05012) == LAST(FIX(7)));
	LM_CHECK(peek(05013) == NIL && vm.state.sp == 05013);
	LM_CHECK(peek(05007) == FIX(01003) && vm.state.pc == 036);
	LM_CHECK(vm.state.t == FEFP(K_FEF + 6) && vm.state.ipmark == 05010);
}

LM_TEST(call_c4_missing_optional_argument_starts_at_the_header)
{
	setup();
	call_k(1);
	LM_CHECK(peek(05012) == NIL && peek(05013) == NIL);
	LM_CHECK(vm.state.sp == 05013 && peek(05007) == FIX(0403));
	LM_CHECK(vm.state.pc == 032);
}

LM_TEST(call_adl_too_few_and_too_many_arguments_trap)
{
	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_K)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("FUNCTION-ENTRY") && vm.state.pc == 032);
	/* The report names the CALL: the caller's FEF with the CALL's pc. */
	LM_CHECK(vm.state.fef == FEFP(K_FEF) &&
	    vm.state.stop.fef == FEFP(CALLER) && vm.state.stop.pc == CODE);
	/* REQ, OPT and AUX each push NIL; then FIX of the too-few flag. */
	LM_CHECK(vm.state.sp == 05014 && peek(05014) == FIX(1));
	LM_CHECK(peek(05007) == FIX(03) && peek(05013) == NIL);

	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_K)) ==
	    LM_STOP_BUDGET);
	for (uint32_t pc = 041; pc < 044; pc++)
		LM_CHECK(step_at(pc, op(OP_MOVE, D_PDL, R_ARG, 0)) ==
		    LM_STOP_BUDGET);
	LM_CHECK(step_at(044, op(OP_MOVE, D_LAST, R_ARG, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	/* The AUX entry meets an argument: too many; it still pushes. */
	LM_CHECK(trapped("FUNCTION-ENTRY") && vm.state.sp == 05016);
	LM_CHECK(peek(05015) == NIL && peek(05016) == FIX(2));
	LM_CHECK(peek(05007) == FIX(02005) && vm.state.pc == 036);
}

LM_TEST(call_adl_with_no_entries_takes_every_argument_as_too_many)
{
	setup();
	adl_fef(Z_FEF, 030, 0);
	poke(CALLER + S_G, FEFP(Z_FEF));
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_LAST, R_ARG, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("FUNCTION-ENTRY") && peek(05012) == FIX(2));
	LM_CHECK(peek(05007) == FIX(0402) && vm.state.t == FEFP(Z_FEF + 6));
}

LM_TEST(call_c5_fast_rest_argument_lists_the_arguments_past_max)
{
	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_L)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_PDL, R_FEF_REG, S_ONE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(042, op(OP_MOVE, D_PDL, R_FEF_REG, S_TWO)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(043, op(OP_MOVE, D_LAST, R_FEF_REG, S_FOUR)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05014) == w(0, LM_DTP_LIST, 05012) && vm.state.sp == 05014);
	LM_CHECK(peek(05007) == FIX(0101404) && vm.state.pc == 020);
	LM_CHECK(peek(05013) == LAST(FIX(4)) && vm.state.t == 0);

	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_L)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_LAST, R_FEF_REG, S_ONE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05012) == NIL && vm.state.sp == 05012);
	LM_CHECK(peek(05007) == FIX(0402));
}

LM_TEST(call_adl_rest_argument_binds_specials_and_marks_the_frame_unsafe)
{
	setup();
	/* A: special REQ, then REST; S-V slot 0 names CELL. */
	adl_fef(A_FEF, 030, 2);
	poke(A_FEF + 6, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL));
	poke(A_FEF + 7, adl(LM_FEF_ARG_REQ, LM_FEF_INI_NONE, true));
	poke(A_FEF + 010, adl(LM_FEF_ARG_REST, LM_FEF_INI_NONE, false));
	poke(CELL, w(LM_CDR_NIL, LM_DTP_FIX, 077));
	poke(CALLER + S_G, FEFP(A_FEF));
	LM_CHECK(step_at(CODE, op(OP_CALL, D_PDL, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_PDL, R_FEF_REG, S_ONE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(042, op(OP_MOVE, D_PDL, R_FEF_REG, S_TWO)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(043, op(OP_MOVE, D_LAST, R_FEF_REG, S_FOUR)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05014) == w(0, LM_DTP_LIST, 05012) && vm.state.sp == 05014);
	/* Origin 4; three arguments with the unsafe flag (200). */
	LM_CHECK(peek(05007) == FIX(((3u | 0200u) << 8) | 4u));
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 1) && qbbfl());
	LM_CHECK(vm.state.t == FEFP(A_FEF + 7));
	/* The return unbinds the cell and restores the caller's qbbfl. */
	insn(A_FEF, 030, op(OP_MOVE, D_RETURN, R_ARG, 1));
	LM_CHECK(run(1));
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 077) && !qbbfl());
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(2)));
	LM_CHECK(vm.state.sb == SPDL_O - 1);
}

LM_TEST(call_c6_nested_call_delivers_to_d_last)
{
	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL, D_PDL, R_FEF_REG, S_F)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_CALL, D_LAST, R_FEF_REG, S_G2)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == FIX(0204010) && peek(05011) == FIX(0602014));
	LM_CHECK(vm.state.ipmark == 05014);
	LM_CHECK(step_at(042, op(OP_MOVE, D_LAST, R_LOCAL, 0)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.ap == 05014 && peek(05015) == LAST(FIX(7)));
	LM_CHECK(run(1));
	/* G2 returned into F's open block, which it then activated. */
	LM_CHECK(vm.state.ap == 05010 && vm.state.ipmark == 05010);
	LM_CHECK(peek(05011) == LAST(FIX(7)) && vm.state.sp == 05011);
	LM_CHECK(vm.state.fef == FEFP(F_FEF) && peek(04776) == FIX(043));
	LM_CHECK(run(1));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP);
	LM_CHECK(peek(05005) == NEXT(FIX(7)) && vm.state.sp == 05005);
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.pc == 043);
}

/*
 * R calls itself with D-RETURN `levels` times (CALL D-RETURN FEF|6, MOVE
 * D-LAST ARG|0 at its pc 30 and 31), from the caller's CALL D-PDL with
 * argument FIX 1; then the innermost frame returns FIX 1 (pc 32).
 */
static void
recurse(unsigned levels)
{
	fast_fef(R_FEF, 030, 1, 1, 1, 0);
	poke(R_FEF + 6, FEFP(R_FEF));
	insn(R_FEF, 030, op(OP_CALL, D_RETURN, R_FEF_REG, 6));
	insn(R_FEF, 031, op(OP_MOVE, D_LAST, R_ARG, 0));
	insn(R_FEF, 032, op(OP_MOVE, D_RETURN, R_ARG, 0));
	poke(CALLER + S_G, FEFP(R_FEF));
	LM_CHECK(step_at(CODE, op(OP_CALL, D_PDL, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_LAST, R_FEF_REG, S_ONE)) ==
	    LM_STOP_BUDGET);
	for (unsigned k = 0; k < levels; k++)
		LM_CHECK(run(2) && vm.state.pc == 030);
	vm.state.pc = 032;
}

LM_TEST(call_c7_recursive_call_returns_twice_in_one_instruction)
{
	setup();
	recurse(1);
	LM_CHECK(vm.state.ap == 05016 && peek(05013) == FIX(0403006));
	LM_CHECK(peek(05006) == FIX(032));
	LM_CHECK(run(1));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(1)));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP);
	LM_CHECK(vm.state.pc == 042 && vm.state.fef == FEFP(CALLER));
}

LM_TEST(call_deep_recursion_unwinds_every_level)
{
	setup();
	recurse(5);
	LM_CHECK(vm.state.ap == 05010 + 5 * 6);
	LM_CHECK(run(1));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(1)));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP);
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.pc == 042);
}

LM_TEST(call_c8_fast_entry_argument_count_traps)
{
	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_H)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("FUNCTION-ENTRY") && peek(05011) == NIL);
	LM_CHECK(peek(05007) == FIX(2) && vm.state.pc == 024);
	LM_CHECK(vm.state.ipmark == 05010 && vm.state.sp == 05012);
	LM_CHECK(peek(05012) == FIX(1));

	setup();
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_H)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_PDL, R_ARG, 0)) == LM_STOP_BUDGET);
	LM_CHECK(step_at(042, op(OP_MOVE, D_LAST, R_ARG, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("FUNCTION-ENTRY") && peek(05007) == FIX(01002));
	LM_CHECK(vm.state.sp == 05013 && peek(05013) == FIX(2));
}

/*
 * A frame of G at 5010, called from the caller with call state `cls`, its
 * code MOVE D-RETURN FEF|11 (FIX 1) at pc 30. The caller's exit PC is 41.
 */
static void
returning_frame(lm_q_t cls)
{
	poke(05005, cls);
	poke(05006, FIX(0));
	poke(05007, FIX(1));
	poke(05010, FEFP(G_FEF));
	poke(05011, NIL);
	poke(04776, FIX(041));
	poke(G_FEF + 011, FIX(1));
	insn(G_FEF, 030, op(OP_MOVE, D_RETURN, R_FEF_REG, 011));
	vm.state.ap = vm.state.ipmark = 05010;
	vm.state.sp = 05011;
	vm.state.fef = FEFP(G_FEF);
	vm.state.pc = 030;
}

static lm_q_t
call_state(unsigned dest)
{
	return FIX((dest << LM_LP_CLS_DESTINATION_POS) | 04010u);
}

LM_TEST(call_return_delivers_to_every_destination_code)
{
	setup();
	returning_frame(call_state(D_IGNORE));
	LM_CHECK(run(1) && vm.state.sp == SP && vm.state.t == FIX(1));
	LM_CHECK(vm.state.pc == 041 && vm.state.fef == FEFP(CALLER));

	setup();
	returning_frame(call_state(D_PDL));
	LM_CHECK(run(1) && vm.state.sp == 05005 && peek(05005) == NEXT(FIX(1)));

	/* D-LAST: the open block of H at 5004 receives the value. */
	setup();
	poke(05004, FEFP(H_FEF));
	returning_frame(FIX((D_LAST << LM_LP_CLS_DESTINATION_POS) |
	    (04u << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS) | 010u));
	LM_CHECK(run(1) && vm.state.ap == 05004 && vm.state.pc == 024);
	LM_CHECK(peek(05005) == LAST(FIX(1)) && peek(05003) == FIX(0402));
	/* The caller's exit state is written again by the activation. */
	LM_CHECK(peek(04776) == FIX(041));
}

LM_TEST(call_c9_destinations_4_to_17_stop)
{
	setup();
	returning_frame(call_state(4));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "D-MICRO with no continuation"));
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.ap == AP);

	for (unsigned dest = 5; dest < 8; dest++) {
		setup();
		returning_frame(call_state(dest));
		LM_CHECK(lm_run(&vm, 1) == LM_STOP_HALT);
		LM_CHECK(vm.state.pc == 041 && vm.state.ap == AP);
	}
	setup();
	returning_frame(call_state(012));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "8-entry"));
}

/* S: one special argument, bound through S-V slot 0 (CELL). */
static void
special_fef(lm_vaddr_t at, unsigned start)
{
	fef(at, start, LM_FEFH_FAST_ARG_MASK | LM_FEFH_NO_ADL_MASK |
	    LM_FEFH_SV_BIND_MASK, FIX((1u << LM_FEFHI_FSO_MIN_ARGS_POS) | 1u),
	    FIX(0));
	poke(at + LM_FEFHI_SV_BITMAP, FIX(LM_FEFHI_SVM_ACTIVE_MASK |
	    LM_FEFHI_SVM_HIGH_BIT_MASK));
	poke(at + 6, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL));
}

LM_TEST(call_special_arguments_bind_at_entry_and_unbind_at_return)
{
	setup();
	poke(CELL, w(LM_CDR_NIL, LM_DTP_FIX, 077));
	special_fef(S_FEF, 030);
	/* S calls itself once (CALL D-PDL FEF|10, D-LAST FEF|7, FIX 2). */
	poke(S_FEF + 7, FIX(2));
	poke(S_FEF + 010, FEFP(S_FEF));
	insn(S_FEF, 030, op(OP_CALL, D_PDL, R_FEF_REG, 010));
	insn(S_FEF, 031, op(OP_MOVE, D_LAST, R_FEF_REG, 7));
	insn(S_FEF, 032, op(OP_MOVE, D_RETURN, R_ARG, 0));
	poke(S_FEF + 6, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL));
	LM_CHECK(step_at(CODE, op(OP_CALL, D_PDL, R_FEF_REG, S_S)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_LAST, R_FEF_REG, S_ONE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 1) && qbbfl());
	LM_CHECK(vm.state.sb == SPDL_O + 1);
	LM_CHECK(run(2) && vm.state.ap == 05015);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 2) && qbbfl());
	/* S's exit state saved its qbbfl. */
	LM_CHECK(peek(05006) & LM_LP_EXS_BINDING_BLOCK_PUSHED_MASK);
	LM_CHECK(vm.state.sb == SPDL_O + 3);
	vm.state.pc = 032;
	LM_CHECK(run(1) && vm.state.ap == 05010 && vm.state.pc == 032);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 1) && qbbfl());
	LM_CHECK(vm.state.sb == SPDL_O + 1 && peek(05012) == NEXT(FIX(2)));
	LM_CHECK(run(1) && vm.state.ap == AP && vm.state.pc == 042);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 077) && !qbbfl());
	LM_CHECK(vm.state.sb == SPDL_O - 1 && peek(05005) == NEXT(FIX(1)));
}

LM_TEST(call_block_deltas_must_fit_eight_bits)
{
	setup();
	vm.state.sp = AP + 0373;
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_H)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(AP + 0374) == FIX(0377u << 8 | 0377u));
	setup();
	vm.state.sp = AP + 0374;
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_H)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "CU3"));
	LM_CHECK(vm.state.sp == AP + 0374 && vm.state.ipmark == AP);
}

LM_TEST(call_pushes_stop_at_the_pdl_limit)
{
	setup();
	vm.pdl_limit = SP + 4;
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_H)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "D6") && vm.state.ipmark == AP);
	/* G's local does not fit. */
	setup();
	vm.pdl_limit = SP + 5;
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "D6") && vm.state.sp == SP + 4);
}

LM_TEST(call_return_checks_the_frame_its_deltas_lead_to)
{
	const lm_q_t bad[] = {
		FIX(0),                    /* do = 0: S3.7 */
		FIX(04000u | 0u),          /* da = 0 */
		FIX(04000u | 0200u),       /* ap below the PDL */
		FIX(01000u | 010u),        /* ipmark above sp */
		FIX(014000u | 010u),       /* ipmark below the new ap */
	};

	for (size_t k = 0; k < sizeof(bad) / sizeof(bad[0]); k++) {
		setup();
		returning_frame(bad[k]);
		LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(contains(vm.state.stop.what, "14.8 step 7"));
		LM_CHECK(vm.state.ap == 05010);
	}
	/* The slot at the restored ap must hold a FEF the decoder accepts. */
	setup();
	returning_frame(call_state(D_IGNORE));
	poke(AP, FIX(0));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(contains(vm.state.stop.what, "%LP-FEF"));
	setup();
	returning_frame(call_state(D_IGNORE));
	poke(AP, FEFP(SYM));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_FAULT);
}

LM_TEST(call_activation_stops_where_other_packages_begin)
{
	/* A callee of a later S3.5 part, or a halt for ILLOP types. */
	setup();
	poke(CALLER + S_G, w(0, LM_DTP_SELECT_METHOD, SYM));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "S3.5"));
	LM_CHECK(vm.state.ap == AP && peek(04776) == FIX(0));
	setup();
	poke(CALLER + S_G, w(0, LM_DTP_HEADER, 0));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) !=
	    LM_STOP_BUDGET);
	/* TAIL-RECURSION-FLAG not NIL. */
	setup();
	*a_word(LM_AVAR_TAIL_RECURSION_FLAG) = T_WORD;
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "CU4") && vm.state.ap == AP);
	/* Function metering (D3). */
	setup();
	*a_word(LM_MVAR_METER_MICRO_ENABLES) = FIX(4);
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "D3"));
	/* A method FEF needing SELF-MAPPING-TABLE. */
	setup();
	poke(G_FEF, peek(G_FEF) | LM_FEFH_GET_SELF_MAPPING_TABLE_MASK);
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "SELF-MAPPING-TABLE"));
	/* M-TRAP-ON-CALLS: CALL-TRAP with the frame entered. */
	setup();
	*a_word(LM_MVAR_MODE_FLAGS) = LM_M_FLAGS_TRAP_ON_CALL_MASK;
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("CALL-TRAP") && vm.state.fef == FEFP(G_FEF));
	LM_CHECK(vm.state.pc == 030 && vm.state.ap == 05010);
}

LM_TEST(call_lexpr_calls_stop_at_a_rest_or_adl_entry)
{
	static const unsigned slots[] = {S_L, S_K};

	for (size_t k = 0; k < 2; k++) {
		setup();
		LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG,
		    slots[k])) == LM_STOP_BUDGET);
		poke(05007, FIX(LM_LP_ENS_LCTYP_MASK));
		LM_CHECK(step_at(041, op(OP_MOVE, D_LAST, R_ARG, 0)) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "CQ2"));
	}
	/* A fast rest entry with no locals (CU7). */
	setup();
	fast_fef(L_FEF, 020, 1, 1, 0, LM_ARG_DESC_EVALED_REST_MASK);
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_L)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_LAST, R_ARG, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "CU7"));
}

/* The *CATCH function word, DTP-U-ENTRY 0 (nonlocal contract 1). */
#define CATCH_WORD w(0, LM_DTP_U_ENTRY, 0)

/*
 * Opens a call block whose function word `fn` is at `at` above G's frame of
 * returning_frame, with `do` the delta down to the block below it; a catch
 * block's tag goes at `at` + 1.
 */
static void
open_block(lm_vaddr_t at, uint32_t to_open, lm_q_t fn)
{
	poke(at - 3, FIX((to_open << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS) |
	    (at - 05010)));
	poke(at - 2, FIX(0));
	poke(at - 1, FIX(0));
	poke(at, fn);
	vm.state.ipmark = vm.state.sp = at;
}

static void
open_catch(lm_vaddr_t at, uint32_t to_open, lm_q_t tag)
{
	open_block(at, to_open, CATCH_WORD);
	poke(at + 1, tag);
	vm.state.sp = at + 1;
}

static bool
catch_words(lm_q_t tag, lm_q_t count, lm_q_t action)
{
	return vm.a_memory[LM_AM_A_CATCH_TAG] == tag &&
	    vm.state.catch_count == count && vm.state.catch_action == action;
}

LM_TEST(call_return_drops_the_open_blocks_of_its_frame)
{
	/*
	 * 8.1: a catch-all at 5015 (tag NIL at 5016) and an ordinary block at
	 * 5022 are both skipped by a return's tag FIX 0; the return goes on.
	 */
	setup();
	returning_frame(call_state(D_IGNORE));
	open_catch(05015, 5, NEXT(NIL));
	open_block(05022, 5, FEFP(H_FEF));
	LM_CHECK(run(1));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP && vm.state.sp == SP);
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.pc == 041);
	LM_CHECK(vm.state.t == FIX(1));
	LM_CHECK(catch_words(FIX(0), NIL, NIL));
	/* An ordinary catch's tag is not compared with a return's. */
	setup();
	returning_frame(call_state(D_PDL));
	open_catch(05015, 5, NEXT(FIX(0)));
	LM_CHECK(run(1));
	LM_CHECK(vm.state.ap == AP && vm.state.sp == 05005);
	LM_CHECK(peek(05005) == NEXT(FIX(1)));
}

LM_TEST(call_return_stops_at_an_unwind_protect_open_in_its_frame)
{
	/* The inner block is skipped; the unwind-protect (tag T) is resumed. */
	setup();
	returning_frame(call_state(D_IGNORE));
	open_catch(05015, 5, NEXT(T_WORD));
	open_block(05022, 5, FEFP(H_FEF));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "9.5"));
	LM_CHECK(vm.state.stop.address == 05015 && vm.state.sp == 05022);
	LM_CHECK(vm.state.ap == 05010 && vm.state.ipmark == 05015);
	LM_CHECK(catch_words(FIX(0), NIL, NIL));
	/* The function word is compared by its typed pointer (section 1). */
	setup();
	returning_frame(call_state(D_IGNORE));
	open_catch(05015, 5, T_WORD);
	poke(05015, NEXT(CATCH_WORD));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "9.5"));
	/* Another microcode entry is an ordinary block, skipped. */
	setup();
	returning_frame(call_state(D_IGNORE));
	open_catch(05015, 5, T_WORD);
	poke(05015, w(0, LM_DTP_U_ENTRY, 1));
	LM_CHECK(run(1) && vm.state.ap == AP && vm.state.sp == SP);
}

LM_TEST(call_return_unwinds_the_open_blocks_of_each_frame_it_returns_from)
{
	/*
	 * The caller at 5000 holds an unwind-protect at 5010 (tag T at 5011);
	 * G, its block at 5015, returns to D-RETURN. The caller's return
	 * meets the unwind-protect.
	 */
	setup();
	poke(05005, FIX((010u << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS) | 010u));
	poke(05006, FIX(0));
	poke(05007, FIX(0));
	poke(05010, CATCH_WORD);
	poke(05011, NEXT(T_WORD));
	poke(05012, FIX((D_RETURN << LM_LP_CLS_DESTINATION_POS) |
	    (5u << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS) | 015u));
	poke(05013, FIX(0));
	poke(05014, FIX(1));
	poke(05015, FEFP(G_FEF));
	poke(05016, NIL);
	poke(G_FEF + 011, FIX(1));
	insn(G_FEF, 030, op(OP_MOVE, D_RETURN, R_FEF_REG, 011));
	vm.state.ap = vm.state.ipmark = 05015;
	vm.state.sp = 05016;
	vm.state.fef = FEFP(G_FEF);
	vm.state.pc = 030;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "9.5"));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == 05010);
	LM_CHECK(vm.state.sp == 05011 && catch_words(FIX(0), NIL, NIL));
}

LM_TEST(call_return_unwinds_its_open_blocks_before_its_exit_trap)
{
	/* 14.8 step 1 runs before step 3's EXIT-TRAP. */
	setup();
	returning_frame(call_state(D_IGNORE) | LM_LP_CLS_TRAP_ON_EXIT_MASK);
	open_block(05015, 5, FEFP(H_FEF));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("EXIT-TRAP") && vm.state.ipmark == 05010);
	LM_CHECK(vm.state.ap == 05010 && catch_words(FIX(0), NIL, NIL));
	/* Without NIL and T it stops before writing the A-CATCH- words. */
	setup();
	returning_frame(call_state(D_IGNORE));
	open_block(05015, 5, FEFP(H_FEF));
	vm.nil_known = false;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "NIL and T"));
	LM_CHECK(vm.state.ipmark == 05015 && catch_words(0, 0, 0));
}

LM_TEST(call_return_checks_the_open_blocks_it_walks)
{
	/* A catch block whose tag lies above sp (NU11). */
	setup();
	returning_frame(call_state(D_IGNORE));
	open_block(05015, 5, CATCH_WORD);
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "NU11"));
	LM_CHECK(vm.state.stop.address == 05015);
	/* A delta of 0, and one leading below ap (12.12). */
	setup();
	returning_frame(call_state(D_IGNORE));
	open_block(05015, 0, FEFP(H_FEF));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "12.12"));
	LM_CHECK(vm.state.ipmark == 05015);
	setup();
	returning_frame(call_state(D_IGNORE));
	open_block(05015, 6, FEFP(H_FEF));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "12.12"));
}

LM_TEST(call_return_stops_where_other_packages_begin)
{
	/* Trap on exit, with nothing changed. */
	setup();
	returning_frame(call_state(D_IGNORE) | LM_LP_CLS_TRAP_ON_EXIT_MASK);
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("EXIT-TRAP") && vm.state.ap == 05010);
	LM_CHECK(vm.state.sp == 05011);
	/* A stack closure returned, or the frame's environment copied. */
	setup();
	returning_frame(call_state(D_IGNORE));
	poke(G_FEF + 011, w(0, LM_DTP_STACK_CLOSURE, 05011));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "S3.5"));
	setup();
	returning_frame(call_state(D_IGNORE));
	poke(05007, FIX(1u | LM_LP_ENS_ENVIRONMENT_POINTER_POINTS_HERE_MASK));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "S3.5"));
	/* The caller's micro-stack saved, but the special PDL is empty: the
	 * pop would pass its origin (stack-group contract 5 step 8). */
	setup();
	returning_frame(call_state(D_IGNORE));
	poke(04776, FIX(041u | LM_LP_EXS_MICRO_STACK_SAVED_MASK));
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "below the special PDL") &&
	    vm.state.ap == AP && peek(04776) == FIX(041u));
}

LM_TEST(call_adl_initializes_auxiliary_variables_by_their_init_options)
{
	setup();
	adl_fef(Z_FEF, 044, 4);
	poke(Z_FEF + 7, adl(LM_FEF_ARG_AUX, LM_FEF_INI_PNTR, false));
	poke(Z_FEF + 010, FIX(11));
	poke(Z_FEF + 011, adl(LM_FEF_ARG_AUX, LM_FEF_INI_C_PNTR, false));
	poke(Z_FEF + 012, w(0, LM_DTP_LOCATIVE, Z_FEF + 020));
	poke(Z_FEF + 013, adl(LM_FEF_ARG_AUX, LM_FEF_INI_EFF_ADR, false));
	poke(Z_FEF + 014, FIX(021));          /* FEF word 21 */
	poke(Z_FEF + 015, adl(LM_FEF_ARG_AUX, LM_FEF_INI_EFF_ADR, false));
	poke(Z_FEF + 016, FIX(5u << 6));      /* LOCAL|0 */
	poke(Z_FEF + 020, FIX(22));
	poke(Z_FEF + 021, FIX(33));
	poke(CALLER + S_G, FEFP(Z_FEF));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05011) == FIX(11) && peek(05012) == FIX(22));
	LM_CHECK(peek(05013) == FIX(33) && peek(05014) == FIX(11));
	LM_CHECK(vm.state.sp == 05014 && peek(05007) == FIX(1));
	LM_CHECK(vm.state.pc == 044 && vm.state.t == FEFP(Z_FEF + 6));
}

LM_TEST(call_adl_skips_names_and_counts_free_and_internal_specials)
{
	setup();
	/* REQ with a name; FREE special; INTERNAL special; INTERNAL; REST. */
	adl_fef(Z_FEF, 044, 5);
	poke(Z_FEF + 7, adl(LM_FEF_ARG_REQ, LM_FEF_INI_NONE, false) |
	    LM_FEF_NAME_PRESENT_MASK);
	poke(Z_FEF + 010, NIL);               /* the name word */
	poke(Z_FEF + 011, adl(LM_FEF_ARG_FREE, LM_FEF_INI_NONE, true));
	poke(Z_FEF + 012, adl(LM_FEF_ARG_INTERNAL, LM_FEF_INI_NONE, true));
	poke(Z_FEF + 013, adl(LM_FEF_ARG_INTERNAL, LM_FEF_INI_NONE, false));
	poke(Z_FEF + 014, adl(LM_FEF_ARG_REST, LM_FEF_INI_NONE, false));
	poke(CALLER + S_G, FEFP(Z_FEF));
	LM_CHECK(step_at(CODE, op(OP_CALL, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_LAST, R_ARG, 0)) == LM_STOP_BUDGET);
	/* The internal local at 5012 locates the block; an empty rest. */
	LM_CHECK(peek(05012) == NIL && peek(05013) == NIL);
	LM_CHECK(vm.state.sp == 05013 && peek(05007) == FIX(0402));
	/* Two S-V slots consumed without a binding. */
	LM_CHECK(vm.state.t == FEFP(Z_FEF + 010) && vm.state.sb == SPDL_O - 1);
	LM_CHECK(vm.state.pc == 044 && !qbbfl());
}

LM_TEST(call_adl_absent_special_optional_binds_to_its_current_value)
{
	setup();
	adl_fef(Z_FEF, 044, 1);
	poke(Z_FEF + 6, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL));
	poke(Z_FEF + 7, adl(LM_FEF_ARG_OPT, LM_FEF_INI_NONE, true));
	poke(CELL, w(LM_CDR_NIL, LM_DTP_FIX, 077));
	poke(CALLER + S_G, FEFP(Z_FEF));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	/* The slot ends as NIL; the cell keeps its value, now bound. */
	LM_CHECK(peek(05011) == NIL && vm.state.sp == 05011);
	LM_CHECK(peek(CELL) == w(LM_CDR_NIL, LM_DTP_FIX, 077) && qbbfl());
	LM_CHECK(vm.state.sb == SPDL_O + 1 && vm.state.t == FEFP(Z_FEF + 7));
}

LM_TEST(call_adl_absent_special_optional_reads_a_null_cell_without_trapping)
{
	const lm_q_t null = w(LM_CDR_NIL, LM_DTP_NULL, SYM + 7);

	setup();
	adl_fef(Z_FEF, 044, 1);
	poke(Z_FEF + 6, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL));
	poke(Z_FEF + 7, adl(LM_FEF_ARG_OPT, LM_FEF_INI_NONE, true));
	poke(CELL, null);
	poke(CALLER + S_G, FEFP(Z_FEF));
	/* TRANSPORT-NO-TRAP reads the unbound cell; the binding keeps it. */
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05011) == NIL && vm.state.sp == 05011);
	LM_CHECK(peek(CELL) == null && qbbfl());
	LM_CHECK(vm.state.sb == SPDL_O + 1 && vm.state.t == FEFP(Z_FEF + 7));
	/* The binding saved the null word, so unbinding restores it. */
	LM_CHECK(lm_q_data_type(peek(SPDL_O)) == LM_DTP_NULL &&
	    lm_q_pointer(peek(SPDL_O)) == SYM + 7);
}

LM_TEST(call_fast_special_argument_past_the_fef_length_stops)
{
	setup();
	/*
	 * Length 8 with the start PC at word 7, the last word inside the FEF:
	 * S-V slots 0 and 1 are words 6 and 7, slot 2 is word 8. Word 7 is
	 * both slot 1 and the first code word; entry stops before any code
	 * runs, so it only matters as a slot.
	 */
	special_fef(S_FEF, 016);
	poke(S_FEF + LM_FEFHI_STORAGE_LENGTH, FIX(8));
	poke(S_FEF + LM_FEFHI_FAST_ARG_OPT,
	    FIX((3u << LM_FEFHI_FSO_MIN_ARGS_POS) | 3u));
	poke(S_FEF + LM_FEFHI_SV_BITMAP, FIX(LM_FEFHI_SVM_ACTIVE_MASK |
	    LM_FEFHI_SVM_HIGH_BIT_MASK | (LM_FEFHI_SVM_HIGH_BIT_MASK >> 1) |
	    (LM_FEFHI_SVM_HIGH_BIT_MASK >> 2)));
	poke(S_FEF + 7, w(0, LM_DTP_EXTERNAL_VALUE_CELL_POINTER, CELL + 1));
	poke(CELL, FIX(077));
	poke(CELL + 1, FIX(066));
	vm.localp_known = false;
	LM_CHECK(step_at(CODE, op(OP_CALL, D_PDL, R_FEF_REG, S_S)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(041, op(OP_MOVE, D_PDL, R_FEF_REG, S_ONE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(042, op(OP_MOVE, D_PDL, R_FEF_REG, S_TWO)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(043, op(OP_MOVE, D_LAST, R_FEF_REG, S_FOUR)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "S-V slot past the FEF's length"));
	/* The first two special arguments were bound. */
	LM_CHECK(vm.state.sb == SPDL_O + 3);
	LM_CHECK(peek(CELL) == FIX(1) && peek(CELL + 1) == FIX(2));
	/* An entry that stopped leaves LOCAL addresses unknown (D7). */
	LM_CHECK(!vm.localp_known);
}

LM_TEST(call_adl_entries_the_microcode_halts_on_or_the_contract_leaves_open_stop)
{
	const struct {
		lm_q_t      first, second;
		lm_run_t    reason;
		const char *part;
	} cases[] = {
		{adl(7, 0, false), FIX(0), LM_STOP_HALT, "syntax 7"},
		{adl(LM_FEF_ARG_AUX, 010, false), FIX(0), LM_STOP_UNIMPLEMENTED,
		    "10-17"},
		{adl(LM_FEF_ARG_AUX, LM_FEF_INI_NIL, false),
		    adl(LM_FEF_ARG_OPT, LM_FEF_INI_NIL, false), LM_STOP_HALT,
		    "after the local block"},
		{adl(LM_FEF_ARG_AUX, LM_FEF_INI_EFF_ADR, false), FIX(7u << 6),
		    LM_STOP_HALT, "register-7"},
	};

	for (size_t k = 0; k < sizeof(cases) / sizeof(cases[0]); k++) {
		setup();
		adl_fef(Z_FEF, 044, 2);
		poke(Z_FEF + 7, cases[k].first);
		poke(Z_FEF + 010, cases[k].second);
		poke(CALLER + S_G, FEFP(Z_FEF));
		LM_CHECK(step_at(CODE, op(OP_CALL0, D_IGNORE, R_FEF_REG, S_G)) ==
		    cases[k].reason);
		LM_CHECK(stopped(cases[k].reason, cases[k].part));
	}
}

/*
 * %OPEN-CALL-BLOCK and %ACTIVATE-OPEN-CALL-BLOCK (21.3). The operands
 * are pushed above the caller's sp: the function, the ADI pair count and
 * the destination, the last at sp.
 */
enum { M_OPEN_CALL_BLOCK = 347, M_ACTIVATE_OPEN_CALL_BLOCK = 349 };

#define ADI_FLAG LM_ADI_PREVIOUS_ADI_FLAG_MASK

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | ((number >> 9) << 13) | (13u << 9) |
	    (number & 0777u));
}

/* fn, n and d at `at` to at + 2, sp at the last. */
static void
open_operands(lm_vaddr_t at, lm_q_t fn, uint32_t n, uint32_t d)
{
	poke(at, NEXT(fn));
	poke(at + 1, NEXT(FIX(n)));
	poke(at + 2, NEXT(FIX(d)));
	vm.state.sp = at + 2;
}

/* 21.3: the block is section 14's; the activation enters the callee. */
LM_TEST(call_open_call_block_opens_a_block_that_activate_enters)
{
	setup();
	open_operands(05005, FEFP(H_FEF), 0, D_PDL);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == FIX(0204010) && peek(05006) == FIX(0));
	LM_CHECK(peek(05007) == FIX(0) && peek(05010) == FEFP(H_FEF));
	LM_CHECK(vm.state.ipmark == 05010 && vm.state.sp == 05010);
	LM_CHECK(vm.state.ap == AP && vm.state.t == FEFP(H_FEF));

	/* The argument, then the activation: its own destination unused. */
	LM_CHECK(step_at(042, op(OP_MOVE, D_PDL, R_FEF_REG, S_TWO)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(044, misc(M_ACTIVATE_OPEN_CALL_BLOCK, D_PDL)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05011) == LAST(FIX(2)) && vm.state.sp == 05011);
	LM_CHECK(vm.state.ap == 05010 && vm.state.fef == FEFP(H_FEF));
	LM_CHECK(vm.state.pc == 024);

	/* The value goes where the block's destination says. */
	LM_CHECK(run(1));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(2)));
	LM_CHECK(vm.state.ap == AP && vm.state.fef == FEFP(CALLER));
	LM_CHECK(vm.state.pc == 045 && vm.state.t == FIX(2));
}

/* 21.3 step 7: %OPEN-CALL-BLOCK delivers the function's typed pointer. */
LM_TEST(call_open_call_block_delivers_the_function)
{
	setup();
	open_operands(05005, FEFP(H_FEF), 0, D_IGNORE);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_PDL)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == FIX(04010) && peek(05010) == FEFP(H_FEF));
	LM_CHECK(vm.state.sp == 05011 && peek(05011) == NEXT(FEFP(H_FEF)));
	LM_CHECK(vm.state.ipmark == 05010);
}

/* 21.3: with no argument the function word itself gets CDR-NIL. */
LM_TEST(call_activate_open_call_block_with_no_argument_marks_the_function)
{
	setup();
	open_operands(05005, FEFP(G_FEF), 0, D_IGNORE);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(step_at(042, misc(M_ACTIVATE_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05010) == LAST(FEFP(G_FEF)));
	LM_CHECK(vm.state.ap == 05010 && vm.state.pc == 030);
}

/* 21.3 step 1: destination 4 is D-RETURN; 5 and above stop (OQ1). */
LM_TEST(call_open_call_block_maps_destination_4_and_stops_past_it)
{
	setup();
	open_operands(05005, FEFP(H_FEF), 0, 4);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == FIX(0404010));

	setup();
	open_operands(05005, FEFP(H_FEF), 0, 5);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "21.11 OQ1"));
	LM_CHECK(vm.state.stop.address == 5 && vm.state.sp == 05007);
	LM_CHECK(vm.state.t == FIX(1) && vm.state.ipmark == AP);
	LM_CHECK(peek(05007) == NEXT(FIX(5)));
}

/*
 * 21.3 step 6: one ADI pair at 05005 (the value) and 05006 (the info word,
 * a fexpr call): the flag set in the info word, cleared in the lowest;
 * LCTYP and ADI-PRESENT set. The activation of K, an ADL entry, then
 * stops (14.6, 14.13 CQ2).
 */
LM_TEST(call_open_call_block_marks_the_adi_and_a_fexpr_call)
{
	const lm_q_t info = FIX(LM_ADI_FEXPR_CALL << LM_ADI_TYPE_POS);

	setup();
	poke(05005, FIX(7) | ADI_FLAG);
	poke(05006, info);
	open_operands(05007, FEFP(K_FEF), 1, D_IGNORE);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == FIX(7) && peek(05006) == (info | ADI_FLAG));
	LM_CHECK(peek(05007) == (FIX(05012) | LM_LP_CLS_ADI_PRESENT_MASK));
	LM_CHECK(peek(05011) == (FIX(0) | LM_LP_ENS_LCTYP_MASK));
	LM_CHECK(vm.state.ipmark == 05012 && vm.state.sp == 05012);
	LM_CHECK(step_at(042, misc(M_ACTIVATE_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "14.13 CQ2"));

	/* Another ADI kind leaves LCTYP clear. */
	setup();
	poke(05005, FIX(7));
	poke(05006, FIX(LM_ADI_RETURN_INFO << LM_ADI_TYPE_POS));
	open_operands(05007, FEFP(H_FEF), 1, D_IGNORE);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05011) == FIX(0) && (peek(05006) & ADI_FLAG) != 0);
	LM_CHECK((peek(05007) & LM_LP_CLS_ADI_PRESENT_MASK) != 0);
}

/*
 * 21.3 step 4: an ADI whose lowest word s - 2n + 1 is at or below ap
 * stops, the state as at the start. s = 05004, n = 3: the lowest word is
 * 04777, below ap.
 */
LM_TEST(call_open_call_block_stops_when_the_adi_reaches_ap)
{
	setup();
	open_operands(05005, FEFP(H_FEF), 3, D_IGNORE);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "21.11 OQ2"));
	LM_CHECK(vm.state.stop.address == 3 && vm.state.sp == 05007);
	LM_CHECK(vm.state.ipmark == AP && peek(05006) == NEXT(FIX(3)));
}

/*
 * 21.3 step 4: 2n = s - ap is legal, the lowest ADI word at ap + 1.
 * s = 05004, n = 2: the pairs at 05001 to 05004, the flag cleared in
 * 05001 and set in the rest.
 */
LM_TEST(call_open_call_block_takes_an_adi_whose_lowest_word_is_above_ap)
{
	const lm_q_t info = FIX(LM_ADI_RETURN_INFO << LM_ADI_TYPE_POS);

	setup();
	poke(05001, FIX(1) | ADI_FLAG);
	poke(05002, info);
	poke(05003, FIX(3));
	poke(05004, info);
	open_operands(05005, FEFP(H_FEF), 2, D_IGNORE);
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05001) == FIX(1) && peek(05002) == (info | ADI_FLAG));
	LM_CHECK(peek(05003) == (FIX(3) | ADI_FLAG) &&
	    peek(05004) == (info | ADI_FLAG));
	LM_CHECK((peek(05005) & LM_LP_CLS_ADI_PRESENT_MASK) != 0);
	LM_CHECK(vm.state.ipmark == 05010 && vm.state.sp == 05010);
}

/* 21.10: a stop in lm_call_open restores the three operand words. */
LM_TEST(call_open_call_block_stop_at_the_pdl_limit_restores_the_operands)
{
	setup();
	open_operands(05005, FEFP(H_FEF), 0, D_PDL);
	vm.pdl_limit = 05010;
	LM_CHECK(step_at(CODE, misc(M_OPEN_CALL_BLOCK, D_IGNORE)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "limit"));
	LM_CHECK(vm.state.sp == 05007 && vm.state.t == FIX(1));
	LM_CHECK(vm.state.ipmark == AP && peek(05005) == NEXT(FEFP(H_FEF)));
	LM_CHECK(peek(05006) == NEXT(FIX(0)));
	LM_CHECK(peek(05007) == NEXT(FIX(D_PDL)));
}

/*
 * Multiple values (docs/nonlocal-contract.md 3.3, 4.3, 4.5, 6.1-6.3, 6.5,
 * 7.1-7.3, 7.5 and 8.2), laid out as its worked examples M1 to M4: the
 * caller's slots from 5005, its receiver pair above them, then the block.
 * MV_F and MV_H run the code each test gives them from pc 30; their FEF
 * slots hold the values they push.
 */
enum { M_CALL_MV = 254, M_CALL0_MV = 255, M_RETURN_2 = 256, M_RETURN_3 = 257,
    M_RETURN_N = 258, M_RETURN_NEXT_VALUE = 259,
    M_RETURN_N_KEEP_CONTROL = 494 };

/* The caller's FEF slots for these tests, and MV_F's and MV_H's. */
enum { S_MF = 030, S_MH = 031 }; /* above the code at pc 40 */
enum { V_1 = 6, V_2 = 7, V_3 = 010, V_5 = 011, V_F = 012, V_T = 013 };

#define LOC(a) w(0, LM_DTP_LOCATIVE, (a))
#define POP_REG 7u, 077u /* PDL-POP as a MOVE's register and offset */

static void
mv_setup(void)
{
	static const lm_vaddr_t fefs[] = { MV_F, MV_H };

	setup();
	poke(CALLER + S_MF, FEFP(MV_F));
	poke(CALLER + S_MH, FEFP(MV_H));
	for (size_t i = 0; i < 2; i++) {
		fast_fef(fefs[i], 030, 0, 0, 0, 0);
		poke(fefs[i] + V_1, FIX(1));
		poke(fefs[i] + V_2, FIX(2));
		poke(fefs[i] + V_3, FIX(3));
		poke(fefs[i] + V_5, FIX(5));
		poke(fefs[i] + V_F, FEFP(MV_F));
		poke(fefs[i] + V_T, T_WORD);
	}
}

/* Puts the halfwords h[0..n-1] from pc 30 of the FEF at `at`. */
static void
code(lm_vaddr_t at, const uint16_t *h, size_t n)
{
	for (size_t i = 0; i < n; i++)
		insn(at, 030 + (uint32_t)i, h[i]);
}

#define CODE_OF(at, ...) do { \
	const uint16_t h_[] = { __VA_ARGS__ }; \
	code((at), h_, sizeof(h_) / sizeof(h_[0])); \
} while (0)

/* The caller pushes fn and count at 5005 and 5006 and runs `number`. */
static lm_run_t
mv_call(unsigned number, lm_q_t fn, lm_q_t count)
{
	poke(05005, NEXT(fn));
	poke(05006, NEXT(count));
	vm.state.sp = 05006;
	return step_at(CODE, misc(number, D_IGNORE));
}

/* The caller after its two-slot receiver is filled and the call returned. */
static bool
two_slots_hold(lm_q_t a, lm_q_t b)
{
	return peek(05005) == NEXT(a) && peek(05006) == NEXT(b) &&
	    peek(05010) == 011234400200u && peek(05007) == LOC(05007) &&
	    vm.state.sp == 05006 && vm.state.ap == AP &&
	    vm.state.ipmark == AP && vm.state.fef == FEFP(CALLER) &&
	    vm.state.pc == 041;
}

/* M1: %CALL0-MULT-VALUE with FIX 2; F returns two values by %RETURN-2. */
LM_TEST(call_mv_m1_return_2_fills_both_slots)
{
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_2, D_IGNORE));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == NEXT(NIL) && peek(05006) == NEXT(NIL));
	LM_CHECK(peek(05007) == LOC(05005) && peek(05010) == 011204400202u);
	LM_CHECK(peek(05011) == 01204006014u);
	/* The function word is the popped word, CDR code included (4). */
	LM_CHECK(peek(05014) == NEXT(FEFP(MV_F)));
	LM_CHECK(vm.state.ap == 05014 && vm.state.ipmark == 05014);
	LM_CHECK(vm.state.fef == NEXT(FEFP(MV_F)) && vm.state.pc == 030);
	LM_CHECK(peek(04776) == FIX(041));
	LM_CHECK(run(3));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));
	LM_CHECK(vm.state.t == NEXT(FIX(2)));
}

/* 4.3: %CALL-MULT-VALUE opens the block without activating it; t is fn. */
LM_TEST(call_mv_call_mult_value_opens_the_block)
{
	mv_setup();
	LM_CHECK(mv_call(M_CALL_MV, FEFP(MV_F), FIX(1)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == NEXT(NIL) && peek(05006) == LOC(05005));
	LM_CHECK(peek(05007) == 011204400101u);
	LM_CHECK(peek(05010) == 01204005413u);
	LM_CHECK(peek(05013) == NEXT(FEFP(MV_F)));
	LM_CHECK(vm.state.ipmark == 05013 && vm.state.sp == 05013);
	LM_CHECK(vm.state.ap == AP && vm.state.t == NEXT(FEFP(MV_F)));
}

/* M2: one value returned to two slots goes to the first. */
LM_TEST(call_mv_m2_one_value_fills_the_first_slot)
{
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_RETURN, R_FEF_REG, V_5));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(1));
	LM_CHECK(peek(05005) == NEXT(FIX(5)) && peek(05006) == NEXT(NIL));
	LM_CHECK(peek(05010) == 011204400201u && peek(05007) == LOC(05006));
	LM_CHECK(vm.state.sp == 05006 && vm.state.ap == AP);
}

/* M3: a caller without ADI gets the first value. */
LM_TEST(call_mv_m3_return_2_to_a_single_value_caller)
{
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_2, D_IGNORE));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_MF)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(3));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(1)));
	LM_CHECK(vm.state.t == NEXT(FIX(1)) && vm.state.ap == AP);
}

/* M4: F's receiver is found through H's D-RETURN call state. */
LM_TEST(call_mv_m4_values_pass_through_a_d_return_frame)
{
	mv_setup();
	CODE_OF(MV_H, op(OP_CALL0, D_RETURN, R_FEF_REG, V_F));
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_2, D_IGNORE));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_H), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(4));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));
}

/* 7.1: %RETURN-3 returns the value at which the receiver is full. */
LM_TEST(call_mv_return_3_returns_the_value_the_receiver_stops_at)
{
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_3), misc(M_RETURN_3, D_IGNORE));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(4));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));
	LM_CHECK(vm.state.t == NEXT(FIX(2)));
}

/* 7.2: %RETURN-N offers n - 1 values and returns the last. */
LM_TEST(call_mv_return_n_offers_all_but_the_last)
{
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_N, D_IGNORE));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(3)) == LM_STOP_BUDGET);
	LM_CHECK(run(4));
	LM_CHECK(peek(05005) == NEXT(FIX(1)) && peek(05006) == NEXT(FIX(2)));
	LM_CHECK(peek(05007) == NEXT(NIL) && peek(05011) == 011204400301u);
	LM_CHECK(vm.state.sp == 05007 && vm.state.ap == AP);
	LM_CHECK(vm.state.t == NEXT(FIX(2)));

	/* No receiver: the first value is returned. */
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_3),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_N, D_IGNORE));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_MF)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(4));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(1)));
	LM_CHECK(vm.state.t == NEXT(FIX(1)));

	/* A receiver full before the last value: the value it stops at. */
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_3),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_N, D_IGNORE));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(1)) == LM_STOP_BUDGET);
	LM_CHECK(run(4));
	LM_CHECK(peek(05005) == NEXT(FIX(1)) && vm.state.t == NEXT(FIX(1)));
	LM_CHECK(peek(05007) == 011234400100u && vm.state.sp == 05005);
}

/*
 * 7.2 steps 1 and 2: the count is a fixnum from 1 to the words above ap;
 * otherwise %RETURN-N traps or stops with nothing popped.
 */
LM_TEST(call_mv_return_n_checks_its_count)
{
	const lm_q_t counts[] = { NIL, FIX(0), FIX(2) };

	for (size_t i = 0; i < 3; i++) {
		mv_setup();
		CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
		    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
		    misc(M_RETURN_N, D_IGNORE));
		poke(MV_F + V_2, counts[i]);
		LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_MF)) ==
		    LM_STOP_BUDGET);
		LM_CHECK(lm_run(&vm, 3) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(i == 0 ? trapped("ARGTYP FIXNUM PP NIL") :
		    stopped(LM_STOP_UNIMPLEMENTED, "NU3"));
		LM_CHECK(vm.state.sp == 05012 && vm.state.ap == 05010);
	}
}

/* 7.3: RETURN-NEXT-VALUE delivers while the receiver takes more. */
LM_TEST(call_mv_return_next_value_delivers_then_returns)
{
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    misc(M_RETURN_NEXT_VALUE, D_PDL),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
	    misc(M_RETURN_NEXT_VALUE, D_PDL));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(peek(05005) == NEXT(FIX(1)) && peek(05006) == NEXT(NIL));
	LM_CHECK(vm.state.ap == 05014 && vm.state.sp == 05015);
	LM_CHECK(peek(05015) == NEXT(FIX(1)) && vm.state.t == NEXT(FIX(1)));
	LM_CHECK(run(2));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));
	LM_CHECK(vm.state.t == NEXT(FIX(2)));

	/* A caller that wants one value: the first is returned at once. */
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    misc(M_RETURN_NEXT_VALUE, D_PDL));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_MF)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.ap == AP && vm.state.sp == 05005);
	LM_CHECK(peek(05005) == NEXT(FIX(1)));
}

/*
 * 4.5 count T (MULTIPLE-VALUE-PROG1): H opens F's block with an indirect
 * receiver to its own receiver; F's first value goes through the link,
 * its last comes back to H, whose return stores it.
 */
LM_TEST(call_mv_count_t_forwards_values_to_the_frames_receiver)
{
	mv_setup();
	CODE_OF(MV_H, op(OP_MOVE, D_PDL, R_FEF_REG, V_F),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_T), misc(M_CALL0_MV, D_PDL),
	    op(OP_MOVE, D_RETURN, POP_REG));
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_2, D_IGNORE));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_H), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(3));
	LM_CHECK(peek(05015) == LOC(05010) && peek(05016) == 011206000000u);
	LM_CHECK(peek(05017) == 01204203006u && vm.state.ap == 05022);
	LM_CHECK(run(3));
	LM_CHECK(peek(05005) == NEXT(FIX(1)) && peek(05006) == NEXT(NIL));
	LM_CHECK(vm.state.ap == 05014 && vm.state.sp == 05015);
	LM_CHECK(peek(05015) == NEXT(FIX(2)));
	LM_CHECK(run(1));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));
}

/*
 * 4.5, 6.5: in a frame whose caller wants one value the link is NIL; an
 * offer through it answers done when its pointer is 0, and stops when the
 * link does not lead down the PDL (the test's NIL is not at pointer 0).
 */
LM_TEST(call_mv_count_t_without_a_receiver_links_to_nil)
{
	for (int zero = 1; zero >= 0; zero--) {
		mv_setup();
		if (zero) {
			vm.nil = w(0, LM_DTP_SYMBOL, 0);
			*a_word(LM_AVAR_TAIL_RECURSION_FLAG) = vm.nil;
			*a_word(LM_AVAR_INHIBIT_SCHEDULING_FLAG) = vm.nil;
		}
		CODE_OF(MV_H, op(OP_MOVE, D_PDL, R_FEF_REG, V_F),
		    op(OP_MOVE, D_PDL, R_FEF_REG, V_T),
		    misc(M_CALL0_MV, D_PDL), op(OP_MOVE, D_RETURN, POP_REG));
		CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
		    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
		    misc(M_RETURN_2, D_IGNORE));
		LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_MH)) ==
		    LM_STOP_BUDGET);
		LM_CHECK(run(3));
		LM_CHECK(peek(05011) == vm.nil);
		if (!zero) {
			LM_CHECK(lm_run(&vm, 3) == LM_STOP_UNIMPLEMENTED);
			LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "6.5"));
			continue;
		}
		LM_CHECK(run(4));
		LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(1)));
		LM_CHECK(vm.state.ap == AP);
	}
}

/* 4.5: a count outside 1-77, or NIL, stops before anything is popped. */
LM_TEST(call_mv_opener_checks_its_count)
{
	const lm_q_t counts[] = { FIX(0), FIX(0100), FEFP(1) };

	for (size_t i = 0; i < 4; i++) {
		mv_setup();
		LM_CHECK(mv_call(M_CALL_MV, FEFP(MV_F),
		    i < 3 ? counts[i] : NIL) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, i < 3 ? "NU4" : "9.2"));
		LM_CHECK(vm.state.sp == 05006 && vm.state.ipmark == AP);
	}
	/* 77 slots are the most. */
	mv_setup();
	LM_CHECK(mv_call(M_CALL_MV, FEFP(MV_F), FIX(077)) == LM_STOP_BUDGET);
	LM_CHECK(peek(05004 + 077) == NEXT(NIL));
	LM_CHECK(peek(05005 + 077) == LOC(05005));
	LM_CHECK(peek(05006 + 077) == 011204407777u);
}

/* 7.5: RETURN-N-KEEP-CONTROL offers n - 1 values and leaves the last. */
LM_TEST(call_mv_return_n_keep_control_leaves_the_last_value)
{
	mv_setup();
	CODE_OF(MV_H, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
	    misc(M_RETURN_N_KEEP_CONTROL, D_IGNORE),
	    op(OP_MOVE, D_RETURN, POP_REG));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_H), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(4));
	LM_CHECK(peek(05005) == NEXT(FIX(1)) && vm.state.sp == 05015);
	LM_CHECK(peek(05015) == NEXT(FIX(2)) && vm.state.t == NEXT(FIX(2)));
	LM_CHECK(vm.state.ap == 05014);
	LM_CHECK(run(1));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));

	/* No receiver (NU2), or a destination other than D-IGNORE: stop. */
	for (unsigned dest = D_IGNORE; dest <= D_PDL; dest++) {
		mv_setup();
		CODE_OF(MV_H, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
		    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
		    op(OP_MOVE, D_PDL, R_FEF_REG, V_2),
		    misc(M_RETURN_N_KEEP_CONTROL, dest));
		if (dest == D_IGNORE)
			LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG,
			    S_MH)) == LM_STOP_BUDGET);
		else
			LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_H), FIX(2)) ==
			    LM_STOP_BUDGET);
		LM_CHECK(lm_run(&vm, 4) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED,
		    dest == D_IGNORE ? "NU2" : "D-IGNORE"));
		LM_CHECK(peek(vm.state.sp) == NEXT(FIX(2)) &&
		    vm.state.sp == vm.state.ap + 3);
	}
}

/*
 * 8.2 with 6.2, 6.3, 3.3 and section 12: G's frame at 5010 returns FIX 1
 * to a call state with ADI, the pair at 5003 (datum) and 5004 (info);
 * the regular PDL starts at `origin`.
 */
static lm_run_t
return_with_adi(lm_q_t datum, lm_q_t info, lm_vaddr_t origin)
{
	mv_setup();
	returning_frame(call_state(D_IGNORE) | LM_LP_CLS_ADI_PRESENT_MASK);
	poke(05003, datum);
	poke(05004, info);
	vm.pdl_origin = origin;
	return lm_run(&vm, 1);
}

LM_TEST(call_mv_return_stores_into_a_block_receiver_and_flushes)
{
	LM_CHECK(return_with_adi(LOC(05002), 011204400101u, 04700) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05002) == FIX(1) && peek(05004) == 011234400100u);
	LM_CHECK(peek(05003) == LOC(05003) && vm.state.sp == 05002);
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP);
	/* A pair of another kind is passed; the walk ends at its datum. */
	LM_CHECK(return_with_adi(FIX(0), 011210000000u, 04700) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == 05002 && vm.state.ap == AP);
}

LM_TEST(call_mv_return_stops_on_an_adi_the_openers_never_build)
{
	const lm_vaddr_t o = 04700;

	/* A non-fixnum info word: DATA-TYPE-SCREWUP ADI (NU5). */
	LM_CHECK(return_with_adi(LOC(05002), LOC(0), o) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "NU5"));
	/* Storing options 0, 2 and 5 halt. */
	LM_CHECK(return_with_adi(LOC(05002), 011204000000u, o) == LM_STOP_HALT);
	LM_CHECK(return_with_adi(LOC(05002), 011205000000u, o) == LM_STOP_HALT);
	LM_CHECK(return_with_adi(LOC(05002), 011206400000u, o) == LM_STOP_HALT);
	/* A block receiver with no value left halts. */
	LM_CHECK(return_with_adi(LOC(05002), 011204400000u, o) == LM_STOP_HALT);
	/* Its datum must be a locative from the PDL's origin to sp (NU11). */
	LM_CHECK(return_with_adi(LOC(05011), 011204400101u, o) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "NU11"));
	LM_CHECK(return_with_adi(FIX(05002), 011204400101u, o) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "NU11"));
	/* An info word without bit 30 halts. */
	LM_CHECK(return_with_adi(FIX(0), 01210000000u, o) == LM_STOP_HALT);
	/* The walk does not pass the PDL's origin. */
	LM_CHECK(return_with_adi(FIX(0) | ADI_FLAG, 011210000000u, 05003) !=
	    LM_STOP_BUDGET);
	/* Nor does the flush: an indirect pair takes the last value as is. */
	LM_CHECK(return_with_adi(FIX(0) | ADI_FLAG, 011206000000u, 05001) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "3.3"));
}

/* 6.1: a D-RETURN chain whose delta to the active block is 0 halts. */
LM_TEST(call_mv_receiver_chain_with_no_delta_halts)
{
	mv_setup();
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_2, D_IGNORE));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_RETURN, R_FEF_REG, S_MF)) ==
	    LM_STOP_BUDGET);
	poke(05005, FIX((uint32_t)D_RETURN << LM_LP_CLS_DESTINATION_POS));
	LM_CHECK(lm_run(&vm, 3) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT, "6.1"));
}

/*
 * Catches and lists (docs/nonlocal-contract.md 4.1, 4.2, 4.4, 5, 6.4, 7.4,
 * 7.6), laid out as its worked examples N1, N5 and M5: the special PDL at
 * level 11, the restart PC in the caller's slot S_RPC, the *CATCH entry
 * (microcode entry 0, misc 466) taking two arguments. A make-list
 * receiver conses from 2000770 through the list cons cache, whose region
 * 100's free pointer lies at 5100.
 */
enum { M_RETURN_LIST = 260, M_CATCH_OPEN = 302, M_CATCH_OPEN_MV = 303,
    M_CATCH_OPEN_MV_LIST = 309, M_CATCH = 310, M_CALL_MV_LIST = 355,
    M_CALL0_MV_LIST = 356, M_RETURN_SPREAD_KEEP_CONTROL = 495 };
enum { S_RPC = 032, S_FOO = 033, S_7 = 034, S_4 = 035, S_T = 036,
    S_CATCH = 037 };

#define CATCH_FN  w(0, LM_DTP_U_ENTRY, 0)
#define FOO       w(0, LM_DTP_SYMBOL, SYM + 010)
#define SLOT0     NEXT(w(0, LM_DTP_SYMBOL, 0)) /* the list slot (NU6) */
#define LST(a)    w(0, LM_DTP_LIST, (a))
#define NL_UENT   (SYM + 0100)
#define NL_UARGS  (SYM + 0140)
#define NL_CONS   02000770u
#define NL_LIST   (CELL + 0100)

/* The *CATCH entry taking min to max arguments. */
static void
catch_entry_args(uint32_t min, uint32_t max)
{
	poke(NL_UARGS, FIX((min << LM_ARG_DESC_MIN_ARGS_POS) | max));
}

static void
nl_setup(uint32_t rpc)
{
	mv_setup();
	vm.state.sb = SPDL_O + 011;
	vm.state.lcons_cache[0] = FIX(040);
	vm.state.lcons_cache[1] = 0100;
	vm.state.lcons_cache[2] = FIX(NL_CONS);
	vm.state.lcons_cache[3] = FIX(02001000);
	vm.state.lcons_cache[4] = 02000000;
	vm.a_memory[042] = FIX(040);
	vm.a_memory[LM_AM_A_AMCENT] = FIX(1);
	vm.a_memory[LM_AM_A_V_MICRO_CODE_ENTRY_AREA] = FIX(NL_UENT);
	vm.a_memory[LM_AM_A_V_MICRO_CODE_ENTRY_ARGS_INFO_AREA] = FIX(NL_UARGS);
	poke(NL_UENT, FIX(M_CATCH - 0200));
	catch_entry_args(2, 2);
	poke(CALLER + S_RPC, FIX(rpc));
	poke(CALLER + S_FOO, FOO);
	poke(CALLER + S_7, FIX(7));
	poke(CALLER + S_4, FIX(4));
	poke(CALLER + S_T, T_WORD);
	poke(CALLER + S_CATCH, CATCH_FN);
	/* (1 2 3), CDR-coded, in MV_F's and MV_H's slot V_5. */
	poke(NL_LIST, NEXT(FIX(1)));
	poke(NL_LIST + 1, NEXT(FIX(2)));
	poke(NL_LIST + 2, LAST(FIX(3)));
	poke(MV_F + V_5, LST(NL_LIST));
	poke(MV_H + V_5, LST(NL_LIST));
}

/* The caller's code from pc 40, its pc set there. */
#define CALLER_CODE(...) do { \
	const uint16_t h_[] = { __VA_ARGS__ }; \
	for (size_t i_ = 0; i_ < sizeof(h_) / sizeof(h_[0]); i_++) \
		insn(CALLER, CODE + (uint32_t)i_, h_[i_]); \
	vm.state.pc = CODE; \
} while (0)

/* The typed pointer of the word at va. */
static lm_q_t
peek_tp(lm_vaddr_t va)
{
	return lm_q_with_cdr_code(peek(va), 0);
}

/* N1: (CATCH 'FOO 7) to D-PDL opens, completes and leaves 7 at 5005. */
LM_TEST(nl_n1_catch_opens_and_completes)
{
	nl_setup(044);
	CALLER_CODE(op(OP_MOVE, D_PDL, R_FEF_REG, S_RPC),
	    misc(M_CATCH_OPEN, D_PDL), op(OP_MOVE, D_PDL, R_FEF_REG, S_FOO),
	    op(OP_MOVE, D_LAST, R_FEF_REG, S_7));
	LM_CHECK(run(2));
	LM_CHECK(peek(05005) == FIX(011) && peek(05006) == 011224000000u);
	LM_CHECK(peek(05007) == 011200000044u && peek(05010) == 011210000000u);
	LM_CHECK(peek(05011) == 01204206014u && peek(05014) == CATCH_FN);
	LM_CHECK(vm.state.ipmark == 05014 && vm.state.sp == 05014);
	LM_CHECK(vm.state.ap == AP && vm.state.t == CATCH_FN);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.ap == AP && vm.state.ipmark == AP);
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(7)));
	LM_CHECK(vm.state.fef == FEFP(CALLER) && vm.state.pc == 044);
}

/* An empty special PDL is level -1, stored in 25 bits (9.5 step 3). */
LM_TEST(nl_catch_open_stores_an_empty_special_pdl_as_177777777)
{
	nl_setup(044);
	vm.state.sb = SPDL_O - 1;
	CALLER_CODE(op(OP_MOVE, D_PDL, R_FEF_REG, S_RPC),
	    misc(M_CATCH_OPEN, D_IGNORE));
	LM_CHECK(run(2));
	LM_CHECK(peek(05005) == FIX(0177777777) && peek(05011) == 01204006014u);
}

/* 5: misc 466 executed directly pops the value and the tag, delivers. */
LM_TEST(nl_catch_executed_directly_delivers_the_value)
{
	nl_setup(044);
	poke(05005, NEXT(FOO));
	poke(05006, NEXT(FIX(7)));
	vm.state.sp = 05006;
	LM_CHECK(step_at(CODE, misc(M_CATCH, D_PDL)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(7)));
	LM_CHECK(vm.state.t == FIX(7) && vm.state.ap == AP);
}

/*
 * 5 with callee contract 3: *CATCH called as a function with no ADI
 * returns its value; a count other than two, which its args-info allowed,
 * stops in the entered frame.
 */
LM_TEST(nl_catch_entry_called_as_a_function)
{
	nl_setup(044);
	CALLER_CODE(op(OP_CALL, D_PDL, R_FEF_REG, S_CATCH),
	    op(OP_MOVE, D_PDL, R_FEF_REG, S_FOO),
	    op(OP_MOVE, D_LAST, R_FEF_REG, S_7));
	LM_CHECK(run(3));
	LM_CHECK(vm.state.ap == AP && vm.state.sp == 05005);
	LM_CHECK(peek(05005) == NEXT(FIX(7)) && vm.state.pc == 043);

	nl_setup(044);
	catch_entry_args(1, 3);
	CALLER_CODE(op(OP_CALL, D_PDL, R_FEF_REG, S_CATCH),
	    op(OP_MOVE, D_LAST, R_FEF_REG, S_7));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "argument count"));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05011);

	nl_setup(044);
	catch_entry_args(1, 3);
	CALLER_CODE(op(OP_CALL, D_PDL, R_FEF_REG, S_CATCH),
	    op(OP_MOVE, D_PDL, R_FEF_REG, S_FOO),
	    op(OP_MOVE, D_PDL, R_FEF_REG, S_FOO),
	    op(OP_MOVE, D_LAST, R_FEF_REG, S_7));
	LM_CHECK(lm_run(&vm, 4) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "argument count"));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05013);
}

/* 4.2 with 4.5: count T links the catch's receiver to the frame's (bit 30). */
LM_TEST(nl_catch_open_mv_count_t_links_to_the_frames_receiver)
{
	nl_setup(045);
	poke(CALLER + S_4, T_WORD);
	CALLER_CODE(op(OP_MOVE, D_PDL, R_FEF_REG, S_RPC),
	    op(OP_MOVE, D_PDL, R_FEF_REG, S_4),
	    misc(M_CATCH_OPEN_MV, D_PDL));
	LM_CHECK(run(3));
	/* The caller's caller wants one value: the link is NIL|P. */
	LM_CHECK(peek(05011) == (NIL | ADI_FLAG) && peek(05012) == 011206000000u);
	LM_CHECK(peek(05013) == 01204207016u && vm.state.ipmark == 05016);
}

/* 12.1, NU10: a RPLACD trap inside a make-list offer has no restart. */
LM_TEST(nl_make_list_trap_has_no_restart)
{
	nl_setup(044);
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_2, D_IGNORE));
	poke(05005, NEXT(FEFP(MV_F)));
	vm.state.sp = 05005;
	LM_CHECK(step_at(CODE, misc(M_CALL0_MV_LIST, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	/* The datum names a cell whose CDR code is CDR-ERROR. */
	poke(NL_LIST + 020, w(LM_CDR_ERROR, LM_DTP_FIX, 1));
	poke(05006, LST(NL_LIST + 020));
	LM_CHECK(lm_run(&vm, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "NU10"));
	LM_CHECK(vm.state.stop.trap != NULL);
	LM_CHECK(peek(05006) == LST(NL_CONS));
}

/* N5: an unwind-protect's normal exit stores the value in its first slot. */
LM_TEST(nl_n5_catch_open_mv_fills_the_first_of_four_slots)
{
	nl_setup(045);
	CALLER_CODE(op(OP_MOVE, D_PDL, R_FEF_REG, S_RPC),
	    op(OP_MOVE, D_PDL, R_FEF_REG, S_4),
	    misc(M_CATCH_OPEN_MV, D_IGNORE),
	    op(OP_MOVE, D_PDL, R_FEF_REG, S_T),
	    op(OP_MOVE, D_LAST, R_FEF_REG, S_7));
	LM_CHECK(run(3));
	for (lm_vaddr_t a = 05005; a <= 05010; a++)
		LM_CHECK(peek(a) == NEXT(NIL));
	LM_CHECK(peek(05011) == FIX(011) && peek(05012) == 011224000000u);
	LM_CHECK(peek(05013) == 011200000045u && peek(05014) == 011210000000u);
	LM_CHECK(peek(05015) == 013200005005u && peek(05016) == 011204400404u);
	LM_CHECK(peek(05017) == 01204011022u && peek(05022) == CATCH_FN);
	LM_CHECK(vm.state.ipmark == 05022 && vm.state.sp == 05022);
	LM_CHECK(run(2));
	LM_CHECK(peek(05005) == NEXT(FIX(7)) && peek(05006) == NEXT(NIL));
	LM_CHECK(peek(05016) == 011204400403u && peek(05015) == 013200005006u);
	LM_CHECK(vm.state.sp == 05010 && vm.state.ap == AP);
	LM_CHECK(vm.state.ipmark == AP && vm.state.pc == 045);
}

/* 4.2, 4.5: a count of NIL (part c's search) or 0 stops, nothing popped. */
LM_TEST(nl_catch_open_mv_checks_its_count)
{
	const lm_q_t counts[] = { NIL, FIX(0) };

	for (size_t i = 0; i < 2; i++) {
		nl_setup(045);
		poke(CALLER + S_4, counts[i]);
		CALLER_CODE(op(OP_MOVE, D_PDL, R_FEF_REG, S_RPC),
		    op(OP_MOVE, D_PDL, R_FEF_REG, S_4),
		    misc(M_CATCH_OPEN_MV, D_IGNORE));
		LM_CHECK(lm_run(&vm, 3) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, i == 0 ? "9.2" : "NU4"));
		LM_CHECK(vm.state.sp == 05006 && vm.state.ipmark == AP);
	}
}

/* 4.2, 6.4: (MULTIPLE-VALUE-LIST (CATCH 'FOO 7)) leaves the list (7). */
LM_TEST(nl_catch_open_mv_list_collects_the_value)
{
	nl_setup(044);
	CALLER_CODE(op(OP_MOVE, D_PDL, R_FEF_REG, S_RPC),
	    misc(M_CATCH_OPEN_MV_LIST, D_IGNORE),
	    op(OP_MOVE, D_PDL, R_FEF_REG, S_FOO),
	    op(OP_MOVE, D_LAST, R_FEF_REG, S_7));
	LM_CHECK(run(2));
	LM_CHECK(peek(05005) == SLOT0 && peek(05006) == FIX(011));
	LM_CHECK(peek(05007) == 011224000000u && peek(05010) == 011200000044u);
	LM_CHECK(peek(05011) == 011210000000u && peek(05012) == 013200005005u);
	LM_CHECK(peek(05013) == 011205400000u && peek(05014) == 01204007417u);
	LM_CHECK(peek(05017) == CATCH_FN && vm.state.sp == 05017);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.sp == 05005 && vm.state.ap == AP && vm.state.pc == 044);
	LM_CHECK(peek(05005) == NEXT(LST(NL_CONS)));
	LM_CHECK(peek_tp(NL_CONS) == FIX(7) && peek_tp(NL_CONS + 1) == NIL);
	LM_CHECK(peek(05012) == (LST(NL_CONS) | ADI_FLAG));
	LM_CHECK(peek(05013) == 011205400000u);
}

/* 4.4: %CALL-MULT-VALUE-LIST opens the block without activating it. */
LM_TEST(nl_call_mult_value_list_opens_the_block)
{
	nl_setup(044);
	poke(05005, NEXT(FEFP(MV_F)));
	vm.state.sp = 05005;
	LM_CHECK(step_at(CODE, misc(M_CALL_MV_LIST, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(peek(05005) == SLOT0 && peek(05006) == LOC(05005));
	LM_CHECK(peek(05007) == 011205400000u && peek(05010) == 01204005413u);
	LM_CHECK(peek(05013) == NEXT(FEFP(MV_F)));
	LM_CHECK(vm.state.ipmark == 05013 && vm.state.sp == 05013);
	LM_CHECK(vm.state.ap == AP && vm.state.t == NEXT(FEFP(MV_F)));
}

/* M5: %CALL0-MULT-VALUE-LIST of F, which returns 1 and 2, leaves (1 2). */
LM_TEST(nl_m5_call0_mult_value_list_lists_the_values)
{
	nl_setup(044);
	poke(05005, NEXT(FEFP(MV_F)));
	vm.state.sp = 05005;
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_1),
	    op(OP_MOVE, D_PDL, R_FEF_REG, V_2), misc(M_RETURN_2, D_IGNORE));
	LM_CHECK(step_at(CODE, misc(M_CALL0_MV_LIST, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.ap == 05013 && vm.state.pc == 030);
	LM_CHECK(run(3));
	LM_CHECK(vm.state.sp == 05005 && vm.state.ap == AP && vm.state.pc == 041);
	LM_CHECK(peek(05005) == NEXT(LST(NL_CONS)));
	LM_CHECK(peek_tp(NL_CONS) == FIX(1));
	LM_CHECK(peek_tp(NL_CONS + 1) == LST(NL_CONS + 2));
	LM_CHECK(peek_tp(NL_CONS + 2) == FIX(2) && peek_tp(NL_CONS + 3) == NIL);
	LM_CHECK(peek(05006) == LST(NL_CONS + 2));
}

/* F: (VALUES-LIST l) with l in V_5, compiled RETURN-LIST D-RETURN. */
static void
f_returns_list(lm_q_t l)
{
	poke(MV_F + V_5, l);
	CODE_OF(MV_F, op(OP_MOVE, D_PDL, R_FEF_REG, V_5),
	    misc(M_RETURN_LIST, D_RETURN));
}

/* 7.4: RETURN-LIST offers the elements, returning the one it stops at. */
LM_TEST(nl_return_list_offers_the_elements)
{
	/* (1 2 3) to two slots: full at 2. */
	nl_setup(044);
	f_returns_list(LST(NL_LIST));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));
	LM_CHECK(vm.state.t == FIX(2));

	/* (2 3) to three slots: the last returned, the third slot NIL. */
	nl_setup(044);
	f_returns_list(LST(NL_LIST + 1));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(3)) == LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(peek(05005) == NEXT(FIX(2)) && peek(05006) == NEXT(FIX(3)));
	LM_CHECK(peek(05007) == NEXT(NIL) && vm.state.sp == 05007);
	LM_CHECK(vm.state.ap == AP && vm.state.pc == 041);

	/* A caller that wants one value gets the first. */
	nl_setup(044);
	f_returns_list(LST(NL_LIST));
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_MF)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(FIX(1)));
	LM_CHECK(vm.state.ap == AP);
}

/* 7.4 with 6.4: (MULTIPLE-VALUE-LIST (VALUES-LIST l)) and of (VALUES). */
LM_TEST(nl_return_list_to_a_make_list_receiver)
{
	nl_setup(044);
	f_returns_list(LST(NL_LIST + 1));
	poke(05005, NEXT(FEFP(MV_F)));
	vm.state.sp = 05005;
	LM_CHECK(step_at(CODE, misc(M_CALL0_MV_LIST, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == NEXT(LST(NL_CONS)));
	LM_CHECK(peek_tp(NL_CONS) == FIX(2));
	LM_CHECK(peek_tp(NL_CONS + 1) == LST(NL_CONS + 2));
	LM_CHECK(peek_tp(NL_CONS + 2) == FIX(3) && peek_tp(NL_CONS + 3) == NIL);

	/* NIL: the receiver is used up (mode none), the slot untouched. */
	nl_setup(044);
	f_returns_list(NIL);
	poke(05005, NEXT(FEFP(MV_F)));
	vm.state.sp = 05005;
	LM_CHECK(step_at(CODE, misc(M_CALL0_MV_LIST, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.sp == 05005 && peek(05005) == SLOT0);
	LM_CHECK(peek(05007) == 011235400000u && vm.state.t == NIL);
	LM_CHECK(vm.state.lcons_cache[2] == FIX(NL_CONS));

	/* A datum other than a locative or a list stops (6.4, 13). */
	nl_setup(044);
	f_returns_list(LST(NL_LIST + 1));
	poke(05005, NEXT(FEFP(MV_F)));
	vm.state.sp = 05005;
	LM_CHECK(step_at(CODE, misc(M_CALL0_MV_LIST, D_IGNORE)) ==
	    LM_STOP_BUDGET);
	poke(05006, FIX(05005));
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "neither a locative"));
	LM_CHECK(peek(05006) == FIX(05005));
}

/* 12.1, NU10: a CAR trap after an offer changed the receiver stops. */
LM_TEST(nl_return_list_trap_after_an_offer_stops)
{
	nl_setup(044);
	poke(NL_LIST + 010, w(LM_CDR_NORMAL, LM_DTP_FIX, 1));
	poke(NL_LIST + 011, w(LM_CDR_ERROR, LM_DTP_FIX, 5));
	f_returns_list(LST(NL_LIST + 010));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "NU10"));
	LM_CHECK(peek(05005) == NEXT(FIX(1)));

	/* Before any offer the trap is the CAR step's own. */
	nl_setup(044);
	f_returns_list(FIX(5));
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_F), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(lm_run(&vm, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.trap != NULL &&
	    !stopped(LM_STOP_UNIMPLEMENTED, "NU10"));
}

/* H: (MULTIPLE-VALUE-PROG1 (VALUES-LIST l) ...) forwarding to its caller. */
static void
h_spreads(unsigned dest)
{
	CODE_OF(MV_H, op(OP_MOVE, D_PDL, R_FEF_REG, V_5),
	    misc(M_RETURN_SPREAD_KEEP_CONTROL, dest),
	    op(OP_MOVE, D_RETURN, POP_REG));
}

/* 7.6: RETURN-SPREAD-KEEP-CONTROL offers, then pushes the last value. */
LM_TEST(nl_return_spread_keep_control_pushes_the_value_it_stops_at)
{
	nl_setup(044);
	h_spreads(D_IGNORE);
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_H), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.ap == 05014 && vm.state.sp == 05015);
	LM_CHECK(peek(05015) == FIX(2) && peek(05005) == NEXT(FIX(1)));
	LM_CHECK(run(1));
	LM_CHECK(two_slots_hold(FIX(1), FIX(2)));

	/* A caller that wants one value: the first, pushed. */
	nl_setup(044);
	h_spreads(D_IGNORE);
	LM_CHECK(step_at(CODE, op(OP_CALL0, D_PDL, R_FEF_REG, S_MH)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.ap == 05010 && vm.state.sp == 05011);
	LM_CHECK(peek(05011) == FIX(1));

	/* NIL: no values; NIL pushed. */
	nl_setup(044);
	h_spreads(D_IGNORE);
	poke(MV_H + V_5, NIL);
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_H), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(peek(05015) == NIL && peek(05005) == NEXT(NIL));
	LM_CHECK(peek(05010) == 011204400201u);

	/* Section 2: the row delivers t; D-PDL pushes it again, CDR-NEXT. */
	nl_setup(044);
	h_spreads(D_PDL);
	LM_CHECK(mv_call(M_CALL0_MV, FEFP(MV_H), FIX(2)) == LM_STOP_BUDGET);
	LM_CHECK(run(2));
	LM_CHECK(vm.state.sp == 05016 && peek(05015) == FIX(2));
	LM_CHECK(peek(05016) == NEXT(FIX(2)));
}
