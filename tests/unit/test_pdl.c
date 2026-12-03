/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The PDL rows of docs/instruction-contract.md section 19.9:
 * %ASSURE-PDL-ROOM, %MAKE-EXPLICIT-STACK-LIST(*), %SPREAD and
 * SHRINK-PDL-SAVE-TOP. The memory image is synthetic, with invented
 * values.
 *
 * The frame: ap = 5000 (octal), the entry state at 4777, sp = 5010; t is
 * FIX 1. After a row pops its last argument the frame size d of 19.2 is
 * 5007 - 5000 - 1 = 6. NIL is SYMBOL 400000 and T SYMBOL 400005; the
 * error modes have their initial values (12.2). The running FEF is at
 * 200000, its code from PC 60; list cells are on the page at 100000.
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

#define NIL_WORD   w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD     w(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)

/* The frame size after the last argument's pop, and the limit (19.2). */
#define D_AFTER_POP 6u
#define FRAME_LIMIT 0370u

#define INITIAL_MODES ((1u << LM_M_FLAGS_CAR_SYM_MODE_POS) | \
	(1u << LM_M_FLAGS_CDR_SYM_MODE_POS))

enum { D_IGNORE, D_PDL, D_RETURN, D_LAST };
enum { M_SPREAD = 201, M_ASSURE = 350, M_SHRINK = 419, M_MESL = 447,
    M_MESL_STAR = 467 };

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
with_cdr(lm_q_t q, uint32_t code)
{
	return lm_q_with_cdr_code(q, code);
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
		.special_pdl_origin = 1, .special_pdl_limit = 1, .special_pdl_end = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	vm.a_memory[LM_MVAR_MODE_FLAGS - LM_WINDOW_BASE] = INITIAL_MODES;
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
}

/* Runs one misc instruction on the machine as it is. */
static lm_run_t
run_misc(unsigned number, unsigned dest)
{
	poke(FEF_AT + CODE_PC / 2,
	    (uint16_t)((dest << 14) | (13u << 9) | number));
	return lm_run(&vm, 1);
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

/* %ASSURE-PDL-ROOM (19.9): d + n' up to 248 passes t through unchanged. */
LM_TEST(pdl_assure_room_within_the_limit_delivers_t_unchanged)
{
	setup();
	poke(SP, fix(FRAME_LIMIT - D_AFTER_POP));
	LM_CHECK(run_misc(M_ASSURE, D_PDL) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.sp == SP && peek(SP) == with_cdr(T_AT_START, LM_CDR_NEXT));

	/* n's pointer is taken whatever its data type. */
	setup();
	poke(SP, w(LM_CDR_NEXT, LM_DTP_SYMBOL, 0));
	LM_CHECK(run_misc(M_ASSURE, D_IGNORE) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == T_AT_START);
}

/* Past the limit: trap 2604, n popped, its pointer the report's argument. */
LM_TEST(pdl_assure_room_past_the_limit_traps_with_n_popped)
{
	setup();
	poke(SP, fix(FRAME_LIMIT - D_AFTER_POP + 1));
	LM_CHECK(run_misc(M_ASSURE, D_PDL) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "2604 STACK-FRAME-TOO-LARGE"));
	LM_CHECK(vm.state.stop.address == FRAME_LIMIT - D_AFTER_POP + 1);
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == T_AT_START);
}

/* The frame size is taken modulo 1024: sp = ap after the pop makes it 1023. */
LM_TEST(pdl_assure_room_takes_the_frame_size_modulo_1024)
{
	setup();
	vm.state.ap = vm.state.ipmark = SP - 1;
	poke(SP, fix(0));
	LM_CHECK(run_misc(M_ASSURE, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "2604 STACK-FRAME-TOO-LARGE"));
}

/* The worked example of 19.14: two elements become (a b) in place. */
LM_TEST(pdl_make_explicit_stack_list_links_the_words_below_the_count)
{
	const lm_q_t a = fix(7), b = w(LM_CDR_NIL, LM_DTP_SYMBOL, 0123);

	setup();
	poke(SP - 3, fix(5));
	poke(SP - 2, a);
	poke(SP - 1, b);
	poke(SP, fix(2));
	LM_CHECK(run_misc(M_MESL, D_PDL) == LM_STOP_BUDGET && completed());
	LM_CHECK(peek(SP - 3) == fix(5));
	LM_CHECK(peek(SP - 2) == with_cdr(a, LM_CDR_NEXT));
	LM_CHECK(peek(SP - 1) == with_cdr(b, LM_CDR_NIL));
	LM_CHECK(vm.state.t == list(SP - 2));
	LM_CHECK(vm.state.sp == SP && peek(SP) == with_cdr(list(SP - 2), LM_CDR_NEXT));
}

LM_TEST(pdl_make_explicit_stack_list_of_no_elements_is_nil)
{
	setup();
	poke(SP - 1, fix(5));
	poke(SP, fix(0));
	LM_CHECK(run_misc(M_MESL, D_IGNORE) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == NIL_WORD && vm.state.sp == SP - 1 &&
	    peek(SP - 1) == fix(5));
}

/* Up to sp - ap elements; one more would reach the function word: stop. */
LM_TEST(pdl_make_explicit_stack_list_reaching_the_function_word_stops)
{
	const uint32_t room = SP - 1 - AP;

	setup();
	poke(SP, fix(room));
	LM_CHECK(run_misc(M_MESL, D_IGNORE) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == list(AP + 1) && lm_q_cdr_code(peek(SP - 1)) == LM_CDR_NIL);

	setup();
	poke(SP - 1, fix(5));
	poke(SP, fix(room + 1));
	LM_CHECK(run_misc(M_MESL, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL));
	LM_CHECK(vm.state.stop.address == room + 1);
	LM_CHECK(vm.state.sp == SP && peek(SP) == fix(room + 1) &&
	    peek(SP - 1) == fix(5) && vm.state.t == T_AT_START);
	LM_CHECK(peek(AP) == w(0, LM_DTP_FEF_POINTER, FEF_AT));
}

/* The starred form: (e1 e2 . e3), the last two words CDR-NORMAL, CDR-ERROR. */
LM_TEST(pdl_make_explicit_stack_list_star_makes_a_dotted_list)
{
	setup();
	poke(SP - 3, w(LM_CDR_NIL, LM_DTP_FIX, 1));
	poke(SP - 2, w(LM_CDR_NIL, LM_DTP_FIX, 2));
	poke(SP - 1, w(LM_CDR_NIL, LM_DTP_FIX, 3));
	poke(SP, fix(3));
	LM_CHECK(run_misc(M_MESL_STAR, D_IGNORE) == LM_STOP_BUDGET && completed());
	LM_CHECK(peek(SP - 3) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(peek(SP - 2) == w(LM_CDR_NORMAL, LM_DTP_FIX, 2));
	LM_CHECK(peek(SP - 1) == w(LM_CDR_ERROR, LM_DTP_FIX, 3));
	LM_CHECK(vm.state.t == list(SP - 3) && vm.state.sp == SP - 1);
}

/* The starred form of fewer than two elements stops, unchanged (MQ4). */
LM_TEST(pdl_make_explicit_stack_list_star_of_fewer_than_two_stops)
{
	for (uint32_t n = 0; n < 2; n++) {
		setup();
		poke(SP - 1, fix(5));
		poke(SP, fix(n));
		LM_CHECK(run_misc(M_MESL_STAR, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL));
		LM_CHECK(vm.state.sp == SP && peek(SP) == fix(n) &&
		    peek(SP - 1) == fix(5) && vm.state.t == T_AT_START);
	}
}

/* A CDR-coded list (a b c) at LIST_AT. */
static void
poke_list_abc(void)
{
	poke(LIST_AT, w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	poke(LIST_AT + 1, w(LM_CDR_NEXT, LM_DTP_FIX, 2));
	poke(LIST_AT + 2, w(LM_CDR_NIL, LM_DTP_FIX, 3));
}

/* %SPREAD (19.9): the elements pushed CDR-NEXT, no misc delivery. */
LM_TEST(pdl_spread_pushes_the_elements_and_delivers_nothing)
{
	for (unsigned dest = D_IGNORE; dest <= D_RETURN; dest++) {
		setup();
		poke_list_abc();
		poke(SP, with_cdr(list(LIST_AT), LM_CDR_NIL));
		LM_CHECK(run_misc(M_SPREAD, dest) == LM_STOP_BUDGET && completed());
		LM_CHECK(vm.state.sp == SP + 2 && vm.state.t == NIL_WORD);
		LM_CHECK(peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
		LM_CHECK(peek(SP + 1) == w(LM_CDR_NEXT, LM_DTP_FIX, 2));
		LM_CHECK(peek(SP + 2) == w(LM_CDR_NEXT, LM_DTP_FIX, 3));
		LM_CHECK(vm.state.ap == AP && vm.state.fef ==
		    w(0, LM_DTP_FEF_POINTER, FEF_AT));
	}

	setup();
	poke(SP, NIL_WORD);
	LM_CHECK(run_misc(M_SPREAD, D_PDL) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == NIL_WORD);
}

/*
 * To D-LAST the top word becomes CDR-NIL and the open call is activated:
 * here a call to a symbol, which stops in 14.4 step 2 after the marking.
 */
LM_TEST(pdl_spread_to_d_last_ends_the_arguments_and_activates_the_call)
{
	/* A select-method callee stops before the leave (a later S3.5 part). */
	const lm_q_t fn = w(0, LM_DTP_SELECT_METHOD, 0400100u);

	setup();
	poke_list_abc();
	poke(SP - 1, fn);
	vm.state.ipmark = SP - 1;
	poke(SP, list(LIST_AT + 1));
	LM_CHECK(run_misc(M_SPREAD, D_LAST) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL) &&
	    vm.state.stop.address == LM_DTP_SELECT_METHOD);
	LM_CHECK(vm.state.sp == SP + 1);
	LM_CHECK(peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 2));
	LM_CHECK(peek(SP + 1) == w(LM_CDR_NIL, LM_DTP_FIX, 3));

	/* An empty list marks the word already at sp. */
	setup();
	poke(SP - 1, fn);
	vm.state.ipmark = SP - 1;
	poke(SP, NIL_WORD);
	LM_CHECK(run_misc(M_SPREAD, D_LAST) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.sp == SP - 1 && peek(SP - 1) == with_cdr(fn, LM_CDR_NIL));
}

/*
 * The frame limit: with d = 6 the frame takes 242 more words; the 243rd
 * push traps 2677 after its CDR step, t the rest of the list (here a
 * circular one, so the rest is the list again).
 */
LM_TEST(pdl_spread_past_the_frame_limit_traps_after_the_push)
{
	const uint32_t allowed = FRAME_LIMIT - D_AFTER_POP;

	setup();
	poke(LIST_AT, w(LM_CDR_NORMAL, LM_DTP_FIX, 7));
	poke(LIST_AT + 1, list(LIST_AT));
	poke(SP, list(LIST_AT));
	LM_CHECK(run_misc(M_SPREAD, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "2677 STACK-FRAME-TOO-LARGE"));
	LM_CHECK(vm.state.sp == SP - 1 + allowed + 1);
	LM_CHECK(peek(vm.state.sp) == w(LM_CDR_NEXT, LM_DTP_FIX, 7));
	LM_CHECK(vm.state.t == list(LIST_AT));
}

/* A list ending in an atom takes the atom into the CAR step (12.3). */
LM_TEST(pdl_spread_of_a_dotted_list_takes_the_atom_into_the_car_step)
{
	const lm_q_t atom = w(0, LM_DTP_SMALL_FLONUM, 0123);

	setup();
	poke(LIST_AT, w(LM_CDR_NORMAL, LM_DTP_FIX, 1));
	poke(LIST_AT + 1, atom);
	poke(SP, list(LIST_AT));
	LM_CHECK(run_misc(M_SPREAD, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "ARGTYP"));
	LM_CHECK(vm.state.sp == SP && peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(vm.state.t == atom);
}

/* A stop inside the loop leaves the state as at the instruction's start. */
LM_TEST(pdl_spread_stop_in_a_step_leaves_the_state_at_its_start)
{
	const lm_q_t x = with_cdr(list(LIST_AT), LM_CDR_NEXT);

	setup();
	poke(LIST_AT, w(LM_CDR_NORMAL, LM_DTP_FIX, 1));
	poke(LIST_AT + 1, w(0, LM_DTP_INSTANCE, 0123));
	poke(SP, x);
	LM_CHECK(run_misc(M_SPREAD, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL));
	LM_CHECK(vm.state.sp == SP && peek(SP) == x && vm.state.t == T_AT_START);
}

/*
 * A frame already at the limit traps on the first push, even when that
 * push took the last element and t is NIL. With sp = ap after the pop, d
 * is 1023 (19.2's modulo), so b starts positive.
 */
LM_TEST(pdl_spread_traps_on_the_first_push_of_a_full_frame)
{
	setup();
	vm.state.ap = vm.state.ipmark = SP - 1;
	poke(LIST_AT, w(LM_CDR_NIL, LM_DTP_FIX, 1));
	poke(SP, list(LIST_AT));
	LM_CHECK(run_misc(M_SPREAD, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "2677 STACK-FRAME-TOO-LARGE"));
	LM_CHECK(vm.state.sp == SP && peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(vm.state.t == NIL_WORD);
}

/* A trap in the CDR step keeps the element pushed: no rewind. */
LM_TEST(pdl_spread_trap_in_a_cdr_step_keeps_the_pushed_element)
{
	setup();
	poke(LIST_AT, w(LM_CDR_ERROR, LM_DTP_FIX, 1));
	poke(SP, list(LIST_AT));
	LM_CHECK(run_misc(M_SPREAD, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "BAD-CDR-CODE"));
	LM_CHECK(vm.state.sp == SP && peek(SP) == w(LM_CDR_NEXT, LM_DTP_FIX, 1));
	LM_CHECK(vm.state.t == list(LIST_AT));
}

/* The count is the pointer of the word at sp, whatever its data type. */
LM_TEST(pdl_make_explicit_stack_list_takes_the_count_from_any_data_type)
{
	setup();
	poke(SP, w(LM_CDR_NEXT, LM_DTP_SYMBOL, 1));
	LM_CHECK(run_misc(M_MESL, D_IGNORE) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == list(SP - 1) && vm.state.sp == SP - 1 &&
	    lm_q_cdr_code(peek(SP - 1)) == LM_CDR_NIL);
}

/* SHRINK-PDL-SAVE-TOP (19.9): pop n, the value, then n more; deliver it. */
LM_TEST(pdl_shrink_save_top_pops_n_words_and_delivers_the_value)
{
	const lm_q_t value = w(LM_CDR_NIL, LM_DTP_SYMBOL, 0123);

	setup();
	poke(SP - 1, value);
	poke(SP, fix(3));
	LM_CHECK(run_misc(M_SHRINK, D_PDL) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, 0123));
	LM_CHECK(vm.state.sp == SP - 4 &&
	    peek(SP - 4) == w(LM_CDR_NEXT, LM_DTP_SYMBOL, 0123));
	LM_CHECK(vm.state.ipmark == AP);
}

/* The open call blocks above the new sp are flushed as POPPDL's (12.12). */
LM_TEST(pdl_shrink_save_top_flushes_the_open_call_blocks_above_sp)
{
	setup();
	vm.state.ipmark = AP + 4;
	poke(AP + 1u /* the call state, ipmark - 3 */, fix(4u << LM_LP_CLS_DELTA_TO_OPEN_BLOCK_POS));
	poke(SP - 1, fix(9));
	poke(SP, fix(3));
	LM_CHECK(run_misc(M_SHRINK, D_IGNORE) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.sp == AP + 3 && vm.state.ipmark == AP &&
	    vm.state.t == fix(9));
}

/* A count past sp - ap stops (MQ4); a flush that stops rewinds (19.11). */
LM_TEST(pdl_shrink_save_top_stops_leave_the_state_at_its_start)
{
	const uint32_t room = SP - 2 - AP;

	setup();
	poke(SP - 1, fix(9));
	poke(SP, fix(room));
	LM_CHECK(run_misc(M_SHRINK, D_IGNORE) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.sp == AP && vm.state.t == fix(9));

	setup();
	poke(SP - 1, fix(9));
	poke(SP, fix(room + 1));
	LM_CHECK(run_misc(M_SHRINK, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL) &&
	    vm.state.stop.address == room + 1);
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);

	/* A call-state delta of 0 does not lead down: POPPDL's stop. */
	setup();
	vm.state.ipmark = AP + 4;
	poke(AP + 1u /* the call state, ipmark - 3 */, fix(0));
	poke(SP - 1, fix(9));
	poke(SP, fix(3));
	LM_CHECK(run_misc(M_SHRINK, D_IGNORE) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, NULL));
	LM_CHECK(vm.state.sp == SP && vm.state.ipmark == AP + 4 &&
	    vm.state.t == T_AT_START);
}
