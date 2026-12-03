/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The misc primitives SYMBOLP, %DATA-TYPE, CAAAR to CDDDR and LENGTH
 * (docs/instruction-contract.md sections 16.3 to 16.5). MINUS, ABS, *MAX
 * and *MIN (16.6) share section 13's routines and are tested with them in
 * test_arith.c. The memory image is synthetic, with invented values.
 *
 * The frame: ap = 5000, the entry state at 4777, sp = 5010; t is FIX 1.
 * NIL is SYMBOL 400000 and T SYMBOL 400005; the error modes have their
 * initial values (12.2). The running FEF is at 200000, its code from PC
 * 60; list cells are on the page at 100000.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/interp_layout.h"
#include "lm_test.h"
#include "test_pht.h"

#define FRAMES 8u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        05000u
#define SP        05010u
#define LIST_AT   0100000u
#define UNMAPPED  0600000u

#define NIL_WORD   w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD     w(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)

/* The error modes' initial values: 1, 0, 1, 0 (section 12.2). */
#define INITIAL_MODES ((1u << LM_M_FLAGS_CAR_SYM_MODE_POS) | \
	(1u << LM_M_FLAGS_CDR_SYM_MODE_POS))

enum { D_IGNORE, D_PDL };
enum { M_CAAAR = 168, M_CAADR, M_CADAR, M_CDAAR = 172, M_CDADR, M_CDDAR,
    M_CDDDR, M_DATA_TYPE = 195, M_LENGTH = 212, M_SYMBOLP = 377,
    M_INDICATORS_VALUE = 525 };

static lm_t vm;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

static lm_q_t
fix(uint32_t n)
{
	return w(0, LM_DTP_FIX, n & LM_Q_POINTER_MASK);
}

static lm_q_t
list(uint32_t p)
{
	return w(0, LM_DTP_LIST, p);
}

static lm_q_t
next(lm_q_t q)
{
	return lm_q_with_cdr_code(q, LM_CDR_NEXT);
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
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	LM_CHECK(test_pht_map((AP - 1) >> 8, 3, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(AP >> 8, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(FEF_AT >> 8, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(LIST_AT >> 8, 4, LM_XLATE_READ_WRITE, 0));

	/* The FEF: no ADL, code from PC 60 to the limit PC 100. */
	poke(FEF_AT + LM_FEFHI_IPC, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, fix(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, fix(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, fix(0));
	poke(FEF_AT + LM_FEFHI_MISC, fix(0));
	poke(FEF_AT + FEF_WORDS - 1, 0xffffffffu);

	poke(AP - 1, fix(3));
	poke(AP, w(0, LM_DTP_FEF_POINTER, FEF_AT));
	vm = (lm_t){
		.state = {
			.fef = w(0, LM_DTP_FEF_POINTER, FEF_AT), .pc = CODE_PC,
			.ap = AP, .ipmark = AP, .sp = SP, .t = T_AT_START,
		},
		.pdl_origin = 04700, .pdl_limit = 05377,
		/* An empty special PDL from word 1 (sb = 0) with no room. */
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	vm.a_memory[LM_MVAR_MODE_FLAGS - LM_WINDOW_BASE] = INITIAL_MODES;
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | ((number >> 9) << 13) | (13u << 9) |
	    (number & 0777u));
}

/* A misc instruction on the one word arg at sp, on the machine as it is. */
static lm_run_t
again(unsigned number, unsigned dest, lm_q_t arg)
{
	vm.state.pc = CODE_PC;
	vm.state.sp = SP;
	vm.state.t = T_AT_START;
	vm.state.icount = 0;
	poke(SP, arg);
	poke(FEF_AT + CODE_PC / 2, misc(number, dest));
	return lm_run(&vm, 1);
}

/* The same on a fresh machine. */
static lm_run_t
run1(unsigned number, unsigned dest, lm_q_t arg)
{
	setup();
	return again(number, dest, arg);
}

static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET;
}

/* It stopped at the instruction, pc past it, by `reason` or the trap. */
static bool
stopped(lm_run_t reason, const char *trap)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && vm.state.icount == 0 && s->pc == CODE_PC &&
	    vm.state.pc == CODE_PC + 1 && s->what != NULL &&
	    (trap == NULL ? s->trap == NULL : same(s->trap, trap));
}

/* SYMBOLP (16.3): T for DTP-SYMBOL only, no trap for any data type. */
LM_TEST(misc_symbolp_is_t_for_a_symbol_and_nil_for_every_other_type)
{
	for (uint32_t type = 0; type < 32; type++) {
		LM_CHECK(run1(M_SYMBOLP, D_IGNORE, w(LM_CDR_NEXT, type, 0123)) ==
		    LM_STOP_BUDGET);
		LM_CHECK(completed() && vm.state.sp == SP - 1);
		LM_CHECK(vm.state.t == (type == LM_DTP_SYMBOL ? T_WORD : NIL_WORD));
	}
	LM_CHECK(run1(M_SYMBOLP, D_PDL, NIL_WORD) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == SP && peek(SP) == next(T_WORD));
}

LM_TEST(misc_symbolp_without_t_and_nil_stops)
{
	setup();
	vm.true_known = false;
	LM_CHECK(again(M_SYMBOLP, D_IGNORE, NIL_WORD) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL) && vm.state.sp == SP);
}

/* %DATA-TYPE (16.3): FIX of bits 25-29, CDR code 0, for every type. */
LM_TEST(misc_data_type_gives_the_data_type_as_a_fixnum)
{
	for (uint32_t type = 0; type < 32; type++) {
		LM_CHECK(run1(M_DATA_TYPE, D_IGNORE,
		    w(LM_CDR_ERROR, type, LM_Q_POINTER_MASK)) == LM_STOP_BUDGET);
		LM_CHECK(completed() && vm.state.sp == SP - 1 &&
		    vm.state.t == fix(type));
	}
}

/*
 * The tree for the three-step rows, of CDR-NORMAL cells at LIST_AT:
 * x = ((( 1 . 2) . (3 . 4)) . ((5 . 6) . (7 . 8))).
 */
static lm_q_t
tree(void)
{
	static const struct {
		uint32_t at;
		lm_q_t car, cdr;
	} cells[] = {
		{000, 1, 2}, {002, 3, 4}, {004, 0, 0},
		{006, 5, 6}, {010, 7, 8}, {012, 0, 0}, {014, 0, 0},
	};

	for (size_t i = 0; i < sizeof(cells) / sizeof(cells[0]); i++) {
		poke(LIST_AT + cells[i].at,
		    lm_q_with_cdr_code(fix(cells[i].car), LM_CDR_NORMAL));
		poke(LIST_AT + cells[i].at + 1, fix(cells[i].cdr));
	}
	poke(LIST_AT + 004, list(LIST_AT + 000));
	poke(LIST_AT + 005, list(LIST_AT + 002));
	poke(LIST_AT + 012, list(LIST_AT + 006));
	poke(LIST_AT + 013, list(LIST_AT + 010));
	poke(LIST_AT + 014, list(LIST_AT + 004));
	poke(LIST_AT + 015, list(LIST_AT + 012));
	return list(LIST_AT + 014);
}

/* CAAAR to CDDDR (16.4): the steps innermost first, pops 1. */
LM_TEST(misc_three_step_rows_run_their_steps_innermost_first)
{
	static const struct {
		unsigned misc;
		uint32_t result;
	} rows[] = {
		{M_CAAAR, 1}, {M_CAADR, 5}, {M_CADAR, 3}, {M_CDAAR, 2},
		{M_CDADR, 6}, {M_CDDAR, 4}, {M_CDDDR, 8},
	};

	setup();
	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		LM_CHECK(again(rows[i].misc, D_IGNORE, next(tree())) ==
		    LM_STOP_BUDGET);
		LM_CHECK(completed() && vm.state.sp == SP - 1 &&
		    vm.state.t == fix(rows[i].result));
	}
	LM_CHECK(again(M_CDDDR, D_PDL, tree()) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == SP && peek(SP) == next(fix(8)));
}

/* A step's trap stops the row with the argument popped and t its input. */
LM_TEST(misc_three_step_row_traps_in_the_step_that_cannot_take_t)
{
	setup();
	(void)tree();
	/* CAAAR of (1 . 2): the third CAR takes FIX 1; car-of-number mode 0. */
	LM_CHECK(again(M_CAAAR, D_IGNORE, list(LIST_AT + 004)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "ARGTYP"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == fix(1));
	LM_CHECK(same(vm.state.stop.row, "MISC 168"));
	/* CDDDR of NIL: cdr-of-symbol mode 1 gives NIL each time. */
	LM_CHECK(again(M_CDDDR, D_IGNORE, NIL_WORD) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL_WORD);
}

/*
 * LENGTH (16.5) on the cells at LIST_AT + 040: the worked example
 * (a b . c), a with CDR-NEXT and b with CDR-NORMAL, c a symbol on the
 * same page (a typed read looks up the map bits of the page a pointer
 * points to); and (1 2 3) at LIST_AT + 050 by CDR-NEXT and CDR-NIL.
 */
static void
lists(void)
{
	poke(LIST_AT + 040, w(LM_CDR_NEXT, LM_DTP_SYMBOL, 0400010));
	poke(LIST_AT + 041, w(LM_CDR_NORMAL, LM_DTP_SYMBOL, 0400020));
	poke(LIST_AT + 042, w(0, LM_DTP_SYMBOL, LIST_AT + 0100));
	poke(LIST_AT + 050, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	poke(LIST_AT + 051, w(LM_CDR_NEXT, LM_DTP_FIX, 2));
	poke(LIST_AT + 052, w(LM_CDR_NIL, LM_DTP_FIX, 3));
}

LM_TEST(misc_length_of_a_dotted_list_counts_its_links)
{
	setup();
	lists();
	LM_CHECK(again(M_LENGTH, D_IGNORE, next(list(LIST_AT + 040))) ==
	    LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(2) && vm.state.sp == SP - 1);
	/* The count was pushed over the argument and popped again. */
	LM_CHECK(peek(SP) == fix(2));
	LM_CHECK(again(M_LENGTH, D_PDL, list(LIST_AT + 050)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(3) && vm.state.sp == SP &&
	    peek(SP) == next(fix(3)));
	LM_CHECK(again(M_LENGTH, D_IGNORE, next(NIL_WORD)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(0) && peek(SP) == fix(0));
}

/* Any other argument is pushed back with CDR code 0 and traps 7644. */
LM_TEST(misc_length_of_an_atom_traps_with_the_argument_pushed_back)
{
	const lm_q_t atoms[] = {
		w(LM_CDR_NEXT, LM_DTP_FIX, 5), w(LM_CDR_NIL, LM_DTP_SYMBOL, 0400005),
		w(0, LM_DTP_LOCATIVE, LIST_AT), w(LM_CDR_NEXT, LM_DTP_NULL, 0),
	};

	for (size_t i = 0; i < sizeof(atoms) / sizeof(atoms[0]); i++) {
		LM_CHECK(run1(M_LENGTH, D_IGNORE, atoms[i]) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED,
		    "7644 ARGTYP LIST PP T LENGTH"));
		LM_CHECK(vm.state.sp == SP && peek(SP) == lm_q_with_cdr_code(
		    atoms[i], 0) && vm.state.t == peek(SP));
	}
}

/*
 * An array pointer goes to the array part, not the argument-type trap;
 * the array part stops here (its header is on an unmapped page), and
 * LENGTH leaves the state as at the instruction's start.
 */
LM_TEST(misc_length_of_an_array_takes_the_array_part)
{
	const lm_q_t array = w(LM_CDR_NEXT, LM_DTP_ARRAY_POINTER, UNMAPPED);

	LM_CHECK(run1(M_LENGTH, D_IGNORE, array) != LM_STOP_BUDGET);
	LM_CHECK(stopped(vm.state.stop.reason, NULL));
	LM_CHECK(same(vm.state.stop.row, "MISC 212"));
	LM_CHECK(vm.state.sp == SP && peek(SP) == array &&
	    vm.state.t == T_AT_START);
}

/* A stop inside the walk rewinds too: the argument back, the count gone. */
LM_TEST(misc_length_stop_in_a_cdr_step_leaves_the_state_at_its_start)
{
	const lm_q_t x = next(list(LIST_AT + 0100));

	setup();
	poke(LIST_AT + 0100, w(LM_CDR_NORMAL, LM_DTP_FIX, 1));
	poke(LIST_AT + 0101, list(UNMAPPED));
	LM_CHECK(again(M_LENGTH, D_IGNORE, x) != LM_STOP_BUDGET);
	LM_CHECK(stopped(vm.state.stop.reason, NULL) &&
	    vm.state.stop.reason != LM_STOP_HALT);
	LM_CHECK(vm.state.sp == SP && peek(SP) == x && vm.state.t == T_AT_START);
}

/* A halt type halts, with the state as at the instruction's start. */
LM_TEST(misc_length_of_a_forward_or_unused_type_halts_unchanged)
{
	const lm_q_t evcp = w(LM_CDR_NEXT, LM_DTP_EXTERNAL_VALUE_CELL_POINTER,
	    LIST_AT);

	LM_CHECK(run1(M_LENGTH, D_IGNORE, evcp) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT, NULL) && vm.state.sp == SP &&
	    peek(SP) == evcp && vm.state.t == T_AT_START);
	LM_CHECK(run1(M_LENGTH, D_IGNORE, w(0, 31, 0)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT, NULL) && vm.state.sp == SP);
}

/* A trap in a CDR step finds the count at sp and t the link it took. */
LM_TEST(misc_length_trap_in_a_cdr_step_keeps_the_count_at_sp)
{
	setup();
	poke(LIST_AT + 060, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	poke(LIST_AT + 061, w(LM_CDR_ERROR, LM_DTP_FIX, 2));
	LM_CHECK(again(M_LENGTH, D_IGNORE, list(LIST_AT + 060)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "BAD-CDR-CODE"));
	LM_CHECK(vm.state.sp == SP && peek(SP) == fix(1) &&
	    vm.state.t == list(LIST_AT + 061));
}

/* A walk that reaches 2^24 links stops as at the instruction's start. */
LM_TEST(misc_length_of_a_circular_list_stops_as_at_its_start)
{
	const lm_q_t x = next(list(LIST_AT + 070));

	setup();
	poke(LIST_AT + 070, w(LM_CDR_NORMAL, LM_DTP_FIX, 7));
	poke(LIST_AT + 071, list(LIST_AT + 070));
	LM_CHECK(again(M_LENGTH, D_IGNORE, x) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL));
	LM_CHECK(vm.state.stop.address == list(LIST_AT + 070));
	LM_CHECK(vm.state.sp == SP && peek(SP) == x && vm.state.t == T_AT_START);
}

LM_TEST(misc_length_without_t_and_nil_stops)
{
	setup();
	vm.nil_known = false;
	LM_CHECK(again(M_LENGTH, D_IGNORE, list(LIST_AT)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL) && vm.state.sp == SP);
}

/*
 * INDICATORS-VALUE (21.5): nothing popped or read; t, as the previous
 * instruction left it, delivered: D-PDL pushes its typed pointer with
 * CDR-NEXT, D-IGNORE changes nothing.
 */
LM_TEST(misc_indicators_value_delivers_t_unchanged_and_pops_nothing)
{
	const lm_q_t arg = next(list(UNMAPPED));

	LM_CHECK(run1(M_INDICATORS_VALUE, D_PDL, arg) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP + 1);
	LM_CHECK(peek(SP) == arg && peek(SP + 1) == next(T_AT_START));
	LM_CHECK(vm.state.t == T_AT_START);

	vm.state.t = w(LM_CDR_NIL, LM_DTP_SYMBOL, 0400000u);
	vm.state.pc = CODE_PC;
	vm.state.icount = 0;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_BUDGET && completed());
	LM_CHECK(peek(SP + 2) == next(NIL_WORD) && vm.state.sp == SP + 2);

	LM_CHECK(run1(M_INDICATORS_VALUE, D_IGNORE, arg) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP && vm.state.t == T_AT_START);
}
