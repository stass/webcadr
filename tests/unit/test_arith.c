/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * Fixnum arithmetic, comparison and logic (docs/instruction-contract.md
 * section 13). The memory image is synthetic, with invented values, laid
 * out as the contract's worked examples (13.10) are; the tests named
 * after an example check it.
 *
 * The frame: ap = 5000, the entry state at 4777 with local block origin 3
 * (so LOCAL|0 is the word at 5003), sp = 5010; t is FIX 1. NIL is
 * SYMBOL 400000 and T SYMBOL 400005. The running FEF is at 200000, its
 * code from PC 60; each test puts its instruction there.
 */

#include <stddef.h>
#include <string.h>

#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm_test.h"
#include "test_pht.h"

#define FRAMES 8u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        05000u
#define SP        05010u
#define LOCAL0    05003u

#define NIL_WORD  w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD    w(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)

#define MOST_POSITIVE INT32_C(16777215)
#define MOST_NEGATIVE INT32_C(-16777216)

enum { D_IGNORE, D_PDL };
enum { REG_LOCAL = 5, REG_PDL_POP = 7 };
enum { ND1 = 9, ND2 = 10 };
enum { SUB_UNUSED, SUB_ADD, SUB_SUB, SUB_MUL, SUB_DIV, SUB_AND, SUB_XOR,
    SUB_IOR };
enum { SUB_EQL, SUB_GRP, SUB_LSP, SUB_SETE_1PLUS = 6, SUB_SETE_1MINUS };
enum { M_LDB = 205, M_DPB = 206, M_1PLUS = 213, M_1MINUS = 214,
    M_ZEROP = 217, M_PLUSP = 236, M_MINUSP = 237, M_LESS = 265,
    M_GREATER = 266, M_EQUAL = 267, M_MINUS = 239, M_ABS = 407,
    M_MAX = 370, M_MIN = 371 };

static lm_t vm;

static lm_q_t
w(uint32_t cdr, uint32_t type, uint32_t pointer)
{
	return lm_q_make(cdr, type, pointer);
}

/* The fixnum word for n, CDR code 0: FIX n in the contract's notation. */
static lm_q_t
fix(int64_t n)
{
	return w(0, LM_DTP_FIX, (uint32_t)n & LM_Q_POINTER_MASK);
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
		.special_pdl_origin = 1, .special_pdl_limit = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
}

static lm_run_t
run1(uint16_t first)
{
	poke(FEF_AT + CODE_PC / 2, first);
	return lm_run(&vm, 1);
}

static uint16_t
nd(unsigned opcode, unsigned sub, unsigned reg, unsigned offset)
{
	return (uint16_t)((sub << 13) | (opcode << 9) | (reg << 6) | offset);
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | (13u << 9) | number);
}

/* An ND1 or ND2 instruction on a, the word at sp, and b, LOCAL|0. */
static lm_run_t
two(unsigned opcode, unsigned sub, lm_q_t a, lm_q_t b)
{
	setup();
	poke(SP, next(a));
	poke(LOCAL0, b);
	return run1(nd(opcode, sub, REG_LOCAL, 0));
}

/* A misc instruction on the words args[0..n-1], the last at sp. */
static lm_run_t
misc_run(unsigned number, unsigned dest, const lm_q_t *args, size_t n)
{
	setup();
	for (size_t i = 0; i < n; i++)
		poke(SP - (lm_vaddr_t)(n - 1 - i), args[i]);
	return run1(misc(number, dest));
}

static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET;
}

/* An ND1 row completed with the result r: pushed /NEXT at sp = 5010. */
static bool
pushed(int64_t r, bool t_next)
{
	return completed() && vm.state.sp == SP && peek(SP) == next(fix(r)) &&
	    vm.state.t == (t_next ? next(fix(r)) : fix(r));
}

static int64_t
add_result(lm_q_t a, lm_q_t b, unsigned sub)
{
	LM_CHECK(two(ND1, sub, a, b) == LM_STOP_BUDGET);
	return lm_q_fixnum_value(vm.state.t);
}

/* It stopped with `reason` at the instruction, pc past it. */
static bool
stopped(lm_run_t reason)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && vm.state.icount == 0 && s->pc == CODE_PC &&
	    vm.state.pc == CODE_PC + 1 && s->what != NULL && s->trap == NULL;
}

/* It stopped UNIMPLEMENTED naming S3.11 with these operands. */
static bool
s311(const lm_q_t *ops, size_t n)
{
	const lm_stop_t *s = &vm.state.stop;

	if (!stopped(LM_STOP_UNIMPLEMENTED) || strstr(s->what, "S3.11") == NULL ||
	    s->noperands != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (s->operands[i] != ops[i])
			return false;
	return true;
}

static bool
trapped(const char *name)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == LM_STOP_UNIMPLEMENTED && same(s->trap, name) &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1;
}

/* A stop of 13.9 for an ND row: as after the fetch of LOCAL|0. */
static bool
nd_unchanged(lm_q_t a, lm_q_t b)
{
	return vm.state.sp == SP && peek(SP) == next(a) && vm.state.t == b;
}

LM_TEST(arith_n1_add_pushes_the_sum_with_cdr_next_in_t)
{
	LM_CHECK(two(ND1, SUB_ADD, fix(5), fix(3)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(010, true));
}

LM_TEST(arith_n2_subtract_takes_the_pushed_operand_first)
{
	LM_CHECK(two(ND1, SUB_SUB, fix(3), fix(5)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(-2, true) && vm.state.t == next(w(0, LM_DTP_FIX, 0177777776)));
}

LM_TEST(arith_n3_overflow_by_one_stops_with_the_state_after_the_fetch)
{
	const lm_q_t ops[] = {next(fix(MOST_POSITIVE)), fix(1)};

	LM_CHECK(two(ND1, SUB_ADD, fix(MOST_POSITIVE), fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(ops, 2) && nd_unchanged(fix(MOST_POSITIVE), fix(1)));
	LM_CHECK(same(vm.state.stop.row, "QIND1 +"));
}

LM_TEST(arith_n4_add_and_subtract_at_the_most_negative_fixnum)
{
	LM_CHECK(add_result(fix(MOST_NEGATIVE), fix(1), SUB_ADD) ==
	    MOST_NEGATIVE + 1);
	LM_CHECK(two(ND1, SUB_ADD, fix(MOST_NEGATIVE), fix(-1)) ==
	    LM_STOP_UNIMPLEMENTED && nd_unchanged(fix(MOST_NEGATIVE), fix(-1)));
	LM_CHECK(add_result(fix(MOST_NEGATIVE), fix(-1), SUB_SUB) ==
	    MOST_NEGATIVE + 1);
	LM_CHECK(two(ND1, SUB_SUB, fix(MOST_NEGATIVE), fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(two(ND1, SUB_SUB, fix(0), fix(MOST_NEGATIVE)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(add_result(fix(-1), fix(MOST_NEGATIVE), SUB_SUB) == MOST_POSITIVE);
	LM_CHECK(add_result(fix(MOST_POSITIVE), fix(MOST_NEGATIVE), SUB_ADD) == -1);
}

LM_TEST(arith_n5_multiply_is_a_fixnum_exactly_when_bits_24_to_55_agree)
{
	LM_CHECK(add_result(fix(04000), fix(010000), SUB_MUL) == 040000000);
	LM_CHECK(two(ND1, SUB_MUL, fix(010000), fix(010000)) ==
	    LM_STOP_UNIMPLEMENTED && nd_unchanged(fix(010000), fix(010000)));
	/* -2^12 * 2^12 = -2^24: bits 24-55 all ones. */
	LM_CHECK(add_result(fix(-010000), fix(010000), SUB_MUL) == MOST_NEGATIVE);
	LM_CHECK(add_result(fix(MOST_NEGATIVE), fix(1), SUB_MUL) == MOST_NEGATIVE);
	LM_CHECK(two(ND1, SUB_MUL, fix(MOST_NEGATIVE), fix(-1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(add_result(fix(MOST_POSITIVE), fix(-1), SUB_MUL) ==
	    -MOST_POSITIVE);
	/* The largest product, 2^48: far past bit 24, still a stop. */
	LM_CHECK(two(ND1, SUB_MUL, fix(MOST_NEGATIVE), fix(MOST_NEGATIVE)) ==
	    LM_STOP_UNIMPLEMENTED);
	/* Each sign pair. */
	LM_CHECK(add_result(fix(3), fix(4), SUB_MUL) == 12);
	LM_CHECK(add_result(fix(-3), fix(4), SUB_MUL) == -12);
	LM_CHECK(add_result(fix(3), fix(-4), SUB_MUL) == -12);
	LM_CHECK(add_result(fix(-3), fix(-4), SUB_MUL) == 12);
	LM_CHECK(pushed(12, true));
}

LM_TEST(arith_n6_divide_truncates_toward_zero_for_each_sign_pair)
{
	LM_CHECK(add_result(fix(7), fix(2), SUB_DIV) == 3);
	LM_CHECK(add_result(fix(7), fix(-2), SUB_DIV) == -3);
	LM_CHECK(vm.state.t == next(w(0, LM_DTP_FIX, 0177777775)));
	LM_CHECK(add_result(fix(-7), fix(2), SUB_DIV) == -3);
	LM_CHECK(add_result(fix(-7), fix(-2), SUB_DIV) == 3);
	LM_CHECK(pushed(3, true));
	LM_CHECK(add_result(fix(MOST_NEGATIVE), fix(1), SUB_DIV) == MOST_NEGATIVE);
	LM_CHECK(add_result(fix(MOST_POSITIVE), fix(-1), SUB_DIV) ==
	    -MOST_POSITIVE);
	LM_CHECK(two(ND1, SUB_DIV, fix(MOST_NEGATIVE), fix(-1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(nd_unchanged(fix(MOST_NEGATIVE), fix(-1)));
}

LM_TEST(arith_n7_divide_by_zero_traps_with_a_popped)
{
	const lm_q_t zero_char = w(0, LM_DTP_CHARACTER, 0);

	LM_CHECK(two(ND1, SUB_DIV, fix(5), fix(0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12732 DIVIDE-BY-ZERO"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == fix(0));
	LM_CHECK(!vm.state.stop.has_m1);
	LM_CHECK(two(ND1, SUB_DIV, fix(MOST_NEGATIVE), zero_char) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12732 DIVIDE-BY-ZERO") && vm.state.t == zero_char);
}

LM_TEST(arith_n8_logic_leaves_t_with_cdr_code_zero)
{
	LM_CHECK(add_result(fix(-010), fix(017), SUB_AND) == 010);
	LM_CHECK(pushed(010, false));
	LM_CHECK(add_result(fix(-1), fix(1), SUB_XOR) == -2);
	LM_CHECK(pushed(-2, false));
	LM_CHECK(add_result(fix(MOST_NEGATIVE), fix(MOST_POSITIVE), SUB_IOR) == -1);
	LM_CHECK(pushed(-1, false) && vm.state.t == w(0, LM_DTP_FIX, 0177777777));
}

LM_TEST(arith_n9_comparisons_pop_a_and_leave_t_or_nil)
{
	LM_CHECK(two(ND2, SUB_LSP, fix(MOST_NEGATIVE), fix(MOST_POSITIVE)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_WORD && vm.state.sp == SP - 1);
	LM_CHECK(peek(SP) == next(fix(MOST_NEGATIVE)));
	LM_CHECK(two(ND2, SUB_GRP, fix(MOST_NEGATIVE), fix(MOST_POSITIVE)) ==
	    LM_STOP_BUDGET && vm.state.t == NIL_WORD);
	LM_CHECK(two(ND2, SUB_GRP, fix(1), fix(-1)) == LM_STOP_BUDGET &&
	    vm.state.t == T_WORD);
	LM_CHECK(two(ND2, SUB_EQL, w(0, LM_DTP_CHARACTER, 0101), fix(0101)) ==
	    LM_STOP_BUDGET && vm.state.t == T_WORD);
	LM_CHECK(two(ND2, SUB_EQL, fix(0101), fix(0102)) == LM_STOP_BUDGET &&
	    vm.state.t == NIL_WORD);
}

LM_TEST(arith_character_operand_is_a_fixnum_and_gives_a_fixnum)
{
	LM_CHECK(add_result(w(0, LM_DTP_CHARACTER, 0101), fix(1), SUB_ADD) == 0102);
	LM_CHECK(lm_q_data_type(vm.state.t) == LM_DTP_FIX);
}

LM_TEST(arith_n10_wrong_first_operand_traps_with_nothing_popped)
{
	LM_CHECK(two(ND1, SUB_ADD, NIL_WORD, fix(3)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13717 ARGTYP NUMBER PP 0 QIADD"));
	LM_CHECK(vm.state.sp == SP && vm.state.t == fix(3));
	LM_CHECK(!vm.state.stop.has_m1);
}

LM_TEST(arith_n11_wrong_second_operand_traps_with_a_in_m1)
{
	const lm_q_t list = w(0, LM_DTP_LIST, 0123456);

	LM_CHECK(two(ND1, SUB_ADD, fix(5), list) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13721 ARGTYP NUMBER M-T 1 QIADD0"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == list);
	LM_CHECK(vm.state.stop.has_m1 && vm.state.stop.m1 == 5);
	LM_CHECK(two(ND1, SUB_SUB, fix(-5), list) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.m1 == -5);
}

/* Each two-operand row's ARGTYP entries (13.5). */
LM_TEST(arith_every_two_operand_row_names_its_argtyp_entries)
{
	static const struct {
		unsigned opcode, sub;
		const char *a, *b;
	} rows[] = {
		{ND1, SUB_ADD, "13717 ARGTYP NUMBER PP 0 QIADD",
		    "13721 ARGTYP NUMBER M-T 1 QIADD0"},
		{ND1, SUB_SUB, "13726 ARGTYP NUMBER PP 0 QISUB",
		    "13730 ARGTYP NUMBER M-T 1 QISUB0"},
		{ND1, SUB_MUL, "13735 ARGTYP NUMBER PP 0 QIMUL",
		    "13737 ARGTYP NUMBER M-T 1 QIMUL0"},
		{ND1, SUB_DIV, "13752 ARGTYP NUMBER PP 0 QIDIV",
		    "13754 ARGTYP NUMBER M-T 1 QIDIV0"},
		{ND1, SUB_AND, "12337 ARGTYP (FIXNUM BIGNUM) PP 0 QIAND0",
		    "12341 ARGTYP (FIXNUM BIGNUM) M-T 1 QIAND1"},
		{ND1, SUB_XOR, "12361 ARGTYP (FIXNUM BIGNUM) PP 0 QIXOR0",
		    "12363 ARGTYP (FIXNUM BIGNUM) M-T 1 QIXOR1"},
		{ND1, SUB_IOR, "12350 ARGTYP (FIXNUM BIGNUM) PP 0 QIIOR0",
		    "12352 ARGTYP (FIXNUM BIGNUM) M-T 1 QIIOR1"},
		{ND2, SUB_EQL, "14174 ARGTYP NUMBER PP 0 QIEQL",
		    "14176 ARGTYP NUMBER M-T 1 QIEQL0"},
		{ND2, SUB_GRP, "14203 ARGTYP NUMBER PP 0 QIGRP",
		    "14205 ARGTYP NUMBER M-T 1 QIGRP0"},
		{ND2, SUB_LSP, "14212 ARGTYP NUMBER PP 0 QILSP",
		    "14214 ARGTYP NUMBER M-T 1 QILSP0"},
	};
	const lm_q_t sym = NIL_WORD;

	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		LM_CHECK(two(rows[i].opcode, rows[i].sub, sym, fix(0)) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].a));
		LM_CHECK(vm.state.sp == SP);
		LM_CHECK(two(rows[i].opcode, rows[i].sub, fix(2), sym) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].b));
		LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.m1 == 2);
	}
}

/* Each data type of the wrong-type class traps; each halt type halts. */
LM_TEST(arith_operand_classes_follow_the_dispatch_tables)
{
	static const uint32_t wrong[] = {3, 13, 14, 15, 16, 17, 19, 20, 22, 23,
	    24, 25, 26};
	static const uint32_t halt[] = {0, 1, 2, 4, 7, 8, 9, 10, 11, 12, 18, 27,
	    29, 30, 31};

	for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		LM_CHECK(two(ND1, SUB_ADD, fix(1), w(0, wrong[i], 0)) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped("13721 ARGTYP NUMBER M-T 1 QIADD0"));
	}
	for (size_t i = 0; i < sizeof(halt) / sizeof(halt[0]); i++) {
		/* Register 5 is a raw read, so any word reaches t. */
		LM_CHECK(two(ND1, SUB_ADD, fix(1), w(0, halt[i], 0)) ==
		    LM_STOP_HALT && stopped(LM_STOP_HALT));
		LM_CHECK(nd_unchanged(fix(1), w(0, halt[i], 0)));
	}
}

LM_TEST(arith_n12_flonum_or_bignum_operand_stops_naming_s3_11)
{
	const lm_q_t flonum = w(0, LM_DTP_SMALL_FLONUM, 0123);
	const lm_q_t bignum = w(0, LM_DTP_EXTENDED_NUMBER, 0123);
	const lm_q_t ops[] = {next(fix(5)), flonum};
	const lm_q_t ops2[] = {next(bignum), NIL_WORD};

	LM_CHECK(two(ND1, SUB_ADD, fix(5), flonum) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(ops, 2) && nd_unchanged(fix(5), flonum));
	/* The first operand decides, whatever the second is. */
	LM_CHECK(two(ND2, SUB_LSP, bignum, NIL_WORD) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(ops2, 2) && nd_unchanged(bignum, NIL_WORD));
}

LM_TEST(arith_n13_halt_class_first_operand_halts_before_the_second)
{
	const lm_q_t null = w(0, LM_DTP_NULL, 0300077);

	LM_CHECK(two(ND1, SUB_ADD, null, NIL_WORD) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT) && nd_unchanged(null, NIL_WORD));
	LM_CHECK(vm.state.stop.noperands == 2);
}

LM_TEST(arith_nd1_unused_halts_after_the_fetch)
{
	setup();
	poke(SP, fix(4));
	poke(SP - 1, fix(5));
	LM_CHECK(run1(nd(ND1, SUB_UNUSED, REG_PDL_POP, 077)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT) && same(vm.state.stop.row,
	    "QIND1 ND1-UNUSED"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == fix(4));
}

LM_TEST(arith_pdl_pop_address_moves_sp_by_one_more)
{
	setup();
	poke(SP, fix(4));
	poke(SP - 1, next(fix(5)));
	LM_CHECK(run1(nd(ND1, SUB_SUB, REG_PDL_POP, 077)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == SP - 1 && peek(SP - 1) == next(fix(1)));
	setup();
	poke(SP, fix(4));
	poke(SP - 1, fix(5));
	LM_CHECK(run1(nd(ND2, SUB_GRP, REG_PDL_POP, 077)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == T_WORD);
}

LM_TEST(arith_comparison_without_t_and_nil_stops_unchanged)
{
	LM_CHECK(two(ND2, SUB_EQL, fix(1), fix(1)) == LM_STOP_BUDGET);
	setup();
	vm.true_known = false;
	poke(SP, next(fix(1)));
	poke(LOCAL0, fix(2));
	LM_CHECK(run1(nd(ND2, SUB_EQL, REG_LOCAL, 0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && nd_unchanged(fix(1), fix(2)));
}

LM_TEST(arith_n14_sete_1plus_stores_with_cdr_code_zero)
{
	setup();
	poke(SP, fix(0));
	poke(LOCAL0, next(fix(MOST_POSITIVE - 1)));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS, REG_LOCAL, 0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && peek(LOCAL0) == fix(MOST_POSITIVE));
	LM_CHECK(vm.state.t == fix(MOST_POSITIVE) && vm.state.sp == SP);
	LM_CHECK(peek(SP + 1) == fix(MOST_POSITIVE - 1));
	/* Again: 2^24, a stop with the local unchanged. */
	vm.state.pc = CODE_PC;
	vm.state.icount = 0;
	LM_CHECK(lm_run(&vm, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP);
	LM_CHECK(peek(LOCAL0) == fix(MOST_POSITIVE) &&
	    vm.state.t == fix(MOST_POSITIVE));
}

LM_TEST(arith_sete_1minus_decrements_and_stops_below_the_range)
{
	setup();
	poke(LOCAL0, fix(0));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1MINUS, REG_LOCAL, 0)) == LM_STOP_BUDGET);
	LM_CHECK(peek(LOCAL0) == fix(-1) && vm.state.sp == SP);
	setup();
	poke(LOCAL0, fix(MOST_NEGATIVE));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1MINUS, REG_LOCAL, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(peek(LOCAL0) == fix(MOST_NEGATIVE) && vm.state.sp == SP);
}

LM_TEST(arith_sete_wrong_type_traps_with_the_copy_pushed)
{
	setup();
	poke(LOCAL0, NIL_WORD);
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS, REG_LOCAL, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13653 ARGTYP NUMBER PP T X1PLS"));
	LM_CHECK(vm.state.sp == SP + 1 && peek(SP + 1) == NIL_WORD &&
	    vm.state.t == NIL_WORD && peek(LOCAL0) == NIL_WORD);
	setup();
	poke(LOCAL0, NIL_WORD);
	LM_CHECK(run1(nd(ND2, SUB_SETE_1MINUS, REG_LOCAL, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13657 ARGTYP NUMBER PP T X1MNS"));
	setup();
	poke(LOCAL0, w(0, LM_DTP_SMALL_FLONUM, 1));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS, REG_LOCAL, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && vm.state.sp == SP);
}

LM_TEST(arith_n15_plusp_to_d_pdl_pushes_nil)
{
	const lm_q_t arg = next(fix(0));

	LM_CHECK(misc_run(M_PLUSP, D_PDL, &arg, 1) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL_WORD && vm.state.sp == SP);
	LM_CHECK(peek(SP) == next(NIL_WORD));
}

LM_TEST(arith_n16_internal_less_pops_both_arguments)
{
	const lm_q_t args[] = {fix(3), fix(4)};

	LM_CHECK(misc_run(M_LESS, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_WORD && vm.state.sp == SP - 2);
	LM_CHECK(misc_run(M_GREATER, D_IGNORE, args, 2) == LM_STOP_BUDGET &&
	    vm.state.t == NIL_WORD);
	LM_CHECK(misc_run(M_EQUAL, D_IGNORE, args, 2) == LM_STOP_BUDGET &&
	    vm.state.t == NIL_WORD);
	LM_CHECK(misc_run(M_EQUAL, D_PDL, (const lm_q_t[]){fix(-1),
	    w(LM_CDR_NIL, LM_DTP_CHARACTER, 0177777777)}, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == T_WORD && vm.state.sp == SP - 1 &&
	    peek(SP - 1) == next(T_WORD));
}

LM_TEST(arith_internal_comparison_traps_as_the_nd2_routine)
{
	const lm_q_t a_wrong[] = {NIL_WORD, fix(4)};
	const lm_q_t b_wrong[] = {fix(3), NIL_WORD};
	const lm_q_t number[] = {fix(3), w(0, LM_DTP_SMALL_FLONUM, 4)};

	LM_CHECK(misc_run(M_LESS, D_IGNORE, a_wrong, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("14212 ARGTYP NUMBER PP 0 QILSP"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == fix(4));
	LM_CHECK(misc_run(M_GREATER, D_IGNORE, b_wrong, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("14205 ARGTYP NUMBER M-T 1 QIGRP0"));
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == NIL_WORD &&
	    vm.state.stop.m1 == 3);
	LM_CHECK(misc_run(M_EQUAL, D_IGNORE, b_wrong, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("14176 ARGTYP NUMBER M-T 1 QIEQL0"));
	/* A stop leaves the state at the instruction's start. */
	LM_CHECK(misc_run(M_EQUAL, D_IGNORE, number, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(number, 2) && vm.state.sp == SP &&
	    vm.state.t == T_AT_START);
}

LM_TEST(arith_one_plus_and_one_minus_at_the_range_ends)
{
	lm_q_t arg = fix(MOST_POSITIVE - 1);

	LM_CHECK(misc_run(M_1PLUS, D_PDL, &arg, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(MOST_POSITIVE) && vm.state.sp == SP &&
	    peek(SP) == next(fix(MOST_POSITIVE)));
	arg = fix(MOST_POSITIVE);
	LM_CHECK(misc_run(M_1PLUS, D_PDL, &arg, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(&arg, 1) && vm.state.sp == SP && peek(SP) == arg &&
	    vm.state.t == T_AT_START);
	LM_CHECK(misc_run(M_1MINUS, D_IGNORE, &arg, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(MOST_POSITIVE - 1) && vm.state.sp == SP - 1);
	arg = fix(MOST_NEGATIVE);
	LM_CHECK(misc_run(M_1PLUS, D_IGNORE, &arg, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(MOST_NEGATIVE + 1));
	LM_CHECK(misc_run(M_1MINUS, D_IGNORE, &arg, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(&arg, 1) && vm.state.sp == SP);
	arg = w(LM_CDR_NEXT, LM_DTP_CHARACTER, 0101);
	LM_CHECK(misc_run(M_1PLUS, D_IGNORE, &arg, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(0102));
}

LM_TEST(arith_sign_predicates)
{
	static const struct {
		unsigned misc;
		int32_t value;
		bool truth;
	} cases[] = {
		{M_ZEROP, 0, true}, {M_ZEROP, -1, false}, {M_ZEROP, 1, false},
		{M_PLUSP, 1, true}, {M_PLUSP, 0, false},
		{M_PLUSP, MOST_NEGATIVE, false},
		{M_MINUSP, -1, true}, {M_MINUSP, 0, false},
		{M_MINUSP, MOST_POSITIVE, false},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const lm_q_t arg = fix(cases[i].value);

		LM_CHECK(misc_run(cases[i].misc, D_IGNORE, &arg, 1) ==
		    LM_STOP_BUDGET);
		LM_CHECK(vm.state.t == (cases[i].truth ? T_WORD : NIL_WORD) &&
		    vm.state.sp == SP - 1);
	}
}

LM_TEST(arith_one_operand_rows_trap_with_nothing_popped)
{
	static const struct {
		unsigned misc;
		const char *entry;
	} rows[] = {
		{M_1PLUS, "13653 ARGTYP NUMBER PP T X1PLS"},
		{M_1MINUS, "13657 ARGTYP NUMBER PP T X1MNS"},
		{M_ZEROP, "13622 ARGTYP NUMBER PP T XZEROP"},
		{M_PLUSP, "13627 ARGTYP NUMBER PP T XPLUSP"},
		{M_MINUSP, "13634 ARGTYP NUMBER PP T XMINUSP"},
	};
	const lm_q_t sym = NIL_WORD, null = w(0, LM_DTP_NULL, 0);

	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		LM_CHECK(misc_run(rows[i].misc, D_PDL, &sym, 1) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].entry));
		LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
		LM_CHECK(misc_run(rows[i].misc, D_PDL, &null, 1) == LM_STOP_HALT);
		LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
	}
}

LM_TEST(arith_predicate_without_t_and_nil_stops_unchanged)
{
	const lm_q_t arg = fix(0);

	LM_CHECK(misc_run(M_ZEROP, D_IGNORE, &arg, 1) == LM_STOP_BUDGET);
	setup();
	vm.nil_known = false;
	poke(SP, arg);
	LM_CHECK(run1(misc(M_ZEROP, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
}

static lm_run_t
ldb(uint32_t spec, lm_q_t word)
{
	const lm_q_t args[] = {fix(spec), word};

	return misc_run(M_LDB, D_IGNORE, args, 2);
}

LM_TEST(arith_n17_ldb_examples)
{
	LM_CHECK(ldb(01404, fix(0123456)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(012) && vm.state.sp == SP - 2);
	LM_CHECK(ldb(0777704, fix(-010)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(017));
	LM_CHECK(ldb(03030, fix(-1)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(MOST_POSITIVE));
	LM_CHECK(ldb(00031, fix(1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6744 ARGTYP FIXNUM-FIELD PP 0 XLDB0"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.m1 == 1);
}

LM_TEST(arith_ldb_field_edges)
{
	/* Size 0 is FIX 0, whatever the position. */
	LM_CHECK(ldb(07700, fix(-1)) == LM_STOP_BUDGET && vm.state.t == fix(0));
	/* Size 24 from position 0 drops the sign bit. */
	LM_CHECK(ldb(00030, fix(MOST_NEGATIVE)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(0));
	/* Positions 24 to 31 read the sign extension. */
	LM_CHECK(ldb(03001, fix(MOST_NEGATIVE)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(1));
	LM_CHECK(ldb(03701, fix(-2)) == LM_STOP_BUDGET && vm.state.t == fix(1));
	LM_CHECK(ldb(03701, fix(MOST_POSITIVE)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(0));
	/* 32 and past: the clamped shift gives s copies of the sign. */
	LM_CHECK(ldb(04030, fix(-1)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(MOST_POSITIVE));
	LM_CHECK(ldb(07777730, fix(MOST_NEGATIVE)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(MOST_POSITIVE));
	LM_CHECK(ldb(07777730, fix(MOST_POSITIVE)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(0));
	/* Bit 24 of the byte specifier is not read; a character passes. */
	LM_CHECK(ldb(0100000004, fix(0123)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(3));
	LM_CHECK(ldb(00004, w(0, LM_DTP_CHARACTER, 0123)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(3));
}

LM_TEST(arith_ldb_traps_and_stops)
{
	const lm_q_t bad_spec[] = {NIL_WORD, fix(-7)};
	const lm_q_t char_spec[] = {w(0, LM_DTP_CHARACTER, 0404), fix(0360)};
	const lm_q_t flonum = w(0, LM_DTP_SMALL_FLONUM, 0);

	LM_CHECK(ldb(00404, NIL_WORD) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6737 ARGTYP NUMBER PP 1 XLDB") && vm.state.sp == SP);
	LM_CHECK(!vm.state.stop.has_m1);
	LM_CHECK(misc_run(M_LDB, D_IGNORE, bad_spec, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6741 ARGTYP FIXNUM PP 0 XLDB0"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.has_m1 &&
	    vm.state.stop.m1 == -7);
	/* A number as the byte specifier traps too (TRAP-UNLESS-FIXNUM). */
	LM_CHECK(misc_run(M_LDB, D_IGNORE, (const lm_q_t[]){flonum, fix(1)}, 2) ==
	    LM_STOP_UNIMPLEMENTED && trapped("6741 ARGTYP FIXNUM PP 0 XLDB0"));
	LM_CHECK(ldb(00404, flonum) == LM_STOP_UNIMPLEMENTED && vm.state.sp == SP);
	LM_CHECK(misc_run(M_LDB, D_IGNORE, char_spec, 2) == LM_STOP_BUDGET &&
	    vm.state.t == fix(017));
}

static lm_run_t
dpb(lm_q_t byte, uint32_t spec, lm_q_t word)
{
	const lm_q_t args[] = {byte, fix(spec), word};

	return misc_run(M_DPB, D_IGNORE, args, 3);
}

LM_TEST(arith_n18_dpb_examples)
{
	LM_CHECK(dpb(fix(5), 00303, fix(0)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == fix(050) && vm.state.sp == SP - 3);
	LM_CHECK(dpb(fix(7), 00003, w(0, LM_DTP_CHARACTER, 0101)) ==
	    LM_STOP_BUDGET && vm.state.t == w(0, LM_DTP_CHARACTER, 0107));
	LM_CHECK(dpb(fix(1), 03001, fix(0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311((const lm_q_t[]){fix(1), fix(03001), fix(0)}, 3));
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
}

LM_TEST(arith_dpb_field_edges)
{
	/* Size 0: the word's bits as a fixnum, even for a character. */
	LM_CHECK(dpb(fix(7), 00100, w(0, LM_DTP_CHARACTER, 0101)) ==
	    LM_STOP_BUDGET && vm.state.t == fix(0101));
	/* Only the byte's low s bits are used. */
	LM_CHECK(dpb(fix(-1), 00402, fix(0)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(060));
	/* Bits 24-31 of a negative word: a fixnum while they stay equal. */
	LM_CHECK(dpb(fix(0), 00030, fix(-1)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(MOST_NEGATIVE));
	LM_CHECK(dpb(fix(0), 03001, fix(-1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(dpb(fix(-1), 03010, fix(0)) == LM_STOP_UNIMPLEMENTED);
	/* A byte reaching bit 31 changes the sign: a stop. */
	LM_CHECK(dpb(fix(1), 03701, fix(0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(dpb(fix(1), 03701, fix(-1)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(-1));
	/* p + s past 32: the bignum path. */
	LM_CHECK(dpb(fix(0), 03603, fix(0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(strstr(vm.state.stop.what, "bit 31") != NULL);
	LM_CHECK(dpb(fix(0), 07777701, fix(0)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(dpb(fix(3), 03602, fix(0)) == LM_STOP_UNIMPLEMENTED);
	/* p + s = 32 exactly runs: bit 31 equal to the word's sign. */
	LM_CHECK(dpb(fix(0), 03602, fix(5)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(5));
	LM_CHECK(dpb(fix(1), 03701, fix(MOST_NEGATIVE)) == LM_STOP_BUDGET &&
	    vm.state.t == fix(MOST_NEGATIVE));
	/* A character result is not range-checked. */
	LM_CHECK(dpb(fix(1), 03001, w(0, LM_DTP_CHARACTER, 0)) ==
	    LM_STOP_BUDGET && vm.state.t == w(0, LM_DTP_CHARACTER, 0100000000));
}

LM_TEST(arith_dpb_traps_in_the_microcode_order)
{
	LM_CHECK(dpb(NIL_WORD, 00303, NIL_WORD) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7124 ARGTYP FIXNUM (PP -2) 0 XDPB") &&
	    vm.state.sp == SP);
	LM_CHECK(dpb(fix(1), 00303, NIL_WORD) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7126 ARGTYP NUMBER PP T XDPB") && vm.state.sp == SP);
	LM_CHECK(misc_run(M_DPB, D_IGNORE, (const lm_q_t[]){fix(1), NIL_WORD,
	    fix(9)}, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7130 ARGTYP FIXNUM PP 1 XDPB0"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.m1 == 9);
	LM_CHECK(dpb(fix(1), 00031, fix(9)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7133 ARGTYP FIXNUM-FIELD PP 0 XDPB0"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.stop.m1 == 9);
	LM_CHECK(dpb(fix(1), 00303, w(0, LM_DTP_EXTENDED_NUMBER, 0)) ==
	    LM_STOP_UNIMPLEMENTED && vm.state.sp == SP);
	LM_CHECK(dpb(fix(1), 00303, w(0, LM_DTP_NULL, 0)) == LM_STOP_HALT);
}

LM_TEST(arith_wrong_first_operand_traps_before_a_number_second)
{
	const lm_q_t flonum = w(0, LM_DTP_SMALL_FLONUM, 1);

	LM_CHECK(two(ND1, SUB_ADD, NIL_WORD, flonum) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13717 ARGTYP NUMBER PP 0 QIADD") && vm.state.sp == SP);
}

LM_TEST(arith_number_operand_stops_the_logical_and_comparison_rows)
{
	const lm_q_t bignum = w(0, LM_DTP_EXTENDED_NUMBER, 1);
	const lm_q_t ops[] = {next(fix(1)), bignum};

	LM_CHECK(two(ND1, SUB_AND, fix(1), bignum) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(ops, 2) && nd_unchanged(fix(1), bignum));
	LM_CHECK(two(ND2, SUB_EQL, fix(1), bignum) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(ops, 2) && nd_unchanged(fix(1), bignum));
}

LM_TEST(arith_ldb_halt_class_word_halts_unchanged)
{
	LM_CHECK(ldb(00404, w(0, LM_DTP_NULL, 0)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT) && vm.state.sp == SP &&
	    vm.state.t == T_AT_START);
}

LM_TEST(arith_ldb_non_fixnum_byte_specifier_traps_before_size_zero)
{
	/* A list word with pointer 0: its size field reads 0. */
	const lm_q_t args[] = {w(0, LM_DTP_LIST, 0), fix(5)};

	LM_CHECK(misc_run(M_LDB, D_IGNORE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6741 ARGTYP FIXNUM PP 0 XLDB0"));
}

LM_TEST(arith_sete_1plus_of_a_character_stores_a_fixnum)
{
	setup();
	poke(LOCAL0, w(0, LM_DTP_CHARACTER, 0101));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS, REG_LOCAL, 0)) == LM_STOP_BUDGET);
	LM_CHECK(peek(LOCAL0) == fix(0102));
}

LM_TEST(arith_sete_1plus_into_a_fef_slot_keeps_its_cdr_code)
{
	setup();
	poke(FEF_AT + 012, next(fix(5)));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS, 0, 012)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && peek(FEF_AT + 012) == next(fix(6)) &&
	    vm.state.t == fix(6) && vm.state.sp == SP);
}

LM_TEST(arith_sete_1plus_to_pdl_pop_reaches_the_register_7_store_stop)
{
	setup();
	poke(SP, fix(3));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS, REG_PDL_POP, 077)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.trap == NULL && vm.state.t == fix(4) &&
	    vm.state.sp == SP - 1);
}

LM_TEST(arith_sete_push_at_the_pdl_limit_stops)
{
	setup();
	vm.pdl_limit = SP;
	poke(LOCAL0, fix(1));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS, REG_LOCAL, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.sp == SP && peek(LOCAL0) == fix(1));
}

LM_TEST(arith_misc_arguments_below_the_pdl_origin_fault_unchanged)
{
	const lm_q_t args[] = {fix(1), fix(2), fix(3)};

	LM_CHECK(misc_run(M_LESS, D_IGNORE, args, 3) == LM_STOP_BUDGET);
	setup();
	poke(SP, fix(2));
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	LM_CHECK(run1(misc(M_LESS, D_IGNORE)) == LM_STOP_FAULT);
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
	vm.state.pc = CODE_PC;
	LM_CHECK(run1(misc(M_DPB, D_IGNORE)) == LM_STOP_FAULT);
	vm.state.pc = CODE_PC;
	LM_CHECK(run1(misc(M_LDB, D_IGNORE)) == LM_STOP_FAULT);
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
}

/*
 * 13.8: LDB classifies the word at sp before it reads the byte specifier,
 * and DPB checks the new byte before it reads the word, so a trap on the
 * earlier operand comes first even where the later read would stop: the
 * specifier below the PDL origin, the word on an unmapped page.
 */
LM_TEST(arith_ldb_and_dpb_trap_before_reading_later_operands)
{
	setup();
	poke(SP, NIL_WORD);
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	LM_CHECK(run1(misc(M_LDB, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6737 ARGTYP NUMBER PP 1 XLDB") && vm.state.sp == SP);

	setup();
	vm.pdl_limit = 05777;
	vm.state.sp = 05400; /* the first word of an unmapped page */
	poke(05376, NIL_WORD);
	poke(05377, fix(01404));
	LM_CHECK(run1(misc(M_DPB, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("7124 ARGTYP FIXNUM (PP -2) 0 XDPB") &&
	    vm.state.sp == 05400);
}

/* MINUS and ABS (16.6): the value packed as a fixnum, pops 1. */
LM_TEST(arith_minus_and_abs_negate_and_take_the_magnitude)
{
	static const struct {
		unsigned misc;
		int32_t value, result;
	} cases[] = {
		{M_MINUS, 5, -5}, {M_MINUS, -5, 5}, {M_MINUS, 0, 0},
		{M_MINUS, MOST_POSITIVE, MOST_NEGATIVE + 1},
		{M_ABS, -7, 7}, {M_ABS, 7, 7}, {M_ABS, 0, 0},
		{M_ABS, MOST_NEGATIVE + 1, MOST_POSITIVE},
	};
	lm_q_t arg;

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		arg = next(fix(cases[i].value));
		LM_CHECK(misc_run(cases[i].misc, D_IGNORE, &arg, 1) ==
		    LM_STOP_BUDGET);
		LM_CHECK(completed() && vm.state.t == fix(cases[i].result) &&
		    vm.state.sp == SP - 1);
	}
	/* A character is a fixnum operand and gives a DTP-FIX result. */
	arg = w(LM_CDR_NEXT, LM_DTP_CHARACTER, 0101);
	LM_CHECK(misc_run(M_MINUS, D_PDL, &arg, 1) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(-0101) && peek(SP) == next(fix(-0101)));
	LM_CHECK(misc_run(M_ABS, D_IGNORE, &arg, 1) == LM_STOP_BUDGET &&
	    vm.state.t == fix(0101));
}

LM_TEST(arith_minus_and_abs_of_the_most_negative_fixnum_stop_unchanged)
{
	const lm_q_t arg = fix(MOST_NEGATIVE);

	LM_CHECK(misc_run(M_MINUS, D_IGNORE, &arg, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(&arg, 1) && vm.state.sp == SP && peek(SP) == arg &&
	    vm.state.t == T_AT_START);
	LM_CHECK(same(vm.state.stop.row, "MISC 239"));
	LM_CHECK(misc_run(M_ABS, D_IGNORE, &arg, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(&arg, 1) && vm.state.sp == SP && vm.state.t == T_AT_START);
	LM_CHECK(same(vm.state.stop.row, "MISC 407"));
}

LM_TEST(arith_minus_and_abs_trap_with_nothing_popped)
{
	static const struct {
		unsigned misc;
		const char *entry;
	} rows[] = {
		{M_MINUS, "13616 ARGTYP NUMBER PP T XMINUS"},
		{M_ABS, "13611 ARGTYP NUMBER PP T XABS"},
	};
	const lm_q_t sym = NIL_WORD, null = w(0, LM_DTP_NULL, 0);
	const lm_q_t flonum = w(0, LM_DTP_SMALL_FLONUM, 4);

	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		LM_CHECK(misc_run(rows[i].misc, D_PDL, &sym, 1) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].entry));
		LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
		LM_CHECK(misc_run(rows[i].misc, D_PDL, &null, 1) == LM_STOP_HALT);
		LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
		LM_CHECK(misc_run(rows[i].misc, D_PDL, &flonum, 1) ==
		    LM_STOP_UNIMPLEMENTED && s311(&flonum, 1));
		LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
	}
}

/* *MAX and *MIN (16.6): a below b, the chosen value as a fixnum, pops 2. */
LM_TEST(arith_max_and_min_choose_and_pack_as_a_fixnum)
{
	static const struct {
		unsigned misc;
		int32_t a, b, result;
	} cases[] = {
		{M_MAX, 3, 5, 5}, {M_MAX, 5, 3, 5}, {M_MAX, -1, -1, -1},
		{M_MAX, MOST_NEGATIVE, MOST_POSITIVE, MOST_POSITIVE},
		{M_MIN, 3, 5, 3}, {M_MIN, 5, 3, 3}, {M_MIN, -1, 2, -1},
		{M_MIN, MOST_NEGATIVE, MOST_POSITIVE, MOST_NEGATIVE},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const lm_q_t args[] = {next(fix(cases[i].a)), next(fix(cases[i].b))};

		LM_CHECK(misc_run(cases[i].misc, D_IGNORE, args, 2) ==
		    LM_STOP_BUDGET);
		LM_CHECK(completed() && vm.state.t == fix(cases[i].result) &&
		    vm.state.sp == SP - 2);
	}
	/* The chosen character comes back as DTP-FIX, pushed by D-PDL. */
	LM_CHECK(misc_run(M_MAX, D_PDL, (const lm_q_t[]){fix(2),
	    w(LM_CDR_NIL, LM_DTP_CHARACTER, 0101)}, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(0101) && vm.state.sp == SP - 1 &&
	    peek(SP - 1) == next(fix(0101)));
	LM_CHECK(misc_run(M_MIN, D_IGNORE, (const lm_q_t[]){
	    w(0, LM_DTP_CHARACTER, 0101), fix(0102)}, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(0101));
}

LM_TEST(arith_max_and_min_trap_a_after_b_is_popped_and_b_with_a_in_m1)
{
	static const struct {
		unsigned misc;
		const char *a_wrong, *b_wrong;
	} rows[] = {
		{M_MAX, "14221 ARGTYP NUMBER PP 0 XMAX",
		    "14223 ARGTYP NUMBER M-T 1 XMAX0"},
		{M_MIN, "14230 ARGTYP NUMBER PP 0 XMIN",
		    "14232 ARGTYP NUMBER M-T 1 XMIN0"},
	};
	const lm_q_t a_wrong[] = {NIL_WORD, next(fix(4))};
	const lm_q_t b_wrong[] = {fix(-3), next(NIL_WORD)};
	const lm_q_t halt[] = {fix(3), w(0, LM_DTP_NULL, 0)};
	const lm_q_t number[] = {w(0, LM_DTP_EXTENDED_NUMBER, 0400000), fix(4)};

	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		LM_CHECK(misc_run(rows[i].misc, D_IGNORE, a_wrong, 2) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].a_wrong));
		LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == fix(4));
		LM_CHECK(misc_run(rows[i].misc, D_IGNORE, b_wrong, 2) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].b_wrong));
		LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == NIL_WORD &&
		    vm.state.stop.has_m1 && vm.state.stop.m1 == -3);
		LM_CHECK(misc_run(rows[i].misc, D_IGNORE, halt, 2) == LM_STOP_HALT);
		LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
		LM_CHECK(misc_run(rows[i].misc, D_IGNORE, number, 2) ==
		    LM_STOP_UNIMPLEMENTED && s311(number, 2));
		LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
	}
}

/*
 * Section 18 part A: the remainder, the misc logical rows, the shifts,
 * *BOOLE, %LOGLDB and %LOGDPB. The expected values are computed here from
 * the contract's closed forms, written independently of src/core.
 */
enum { M_REM = 238, M_LOGAND = 277, M_LOGXOR = 278, M_LOGIOR = 279,
    M_LSH = 232, M_ASH = 446, M_BOOLE = 234, M_LOGLDB = 203,
    M_LOGDPB = 204 };

#define BIGNUM_WORD w(0, LM_DTP_EXTENDED_NUMBER, 0400000u)
#define FLONUM_WORD w(0, LM_DTP_SMALL_FLONUM, 4u)
#define NULL_WORD   w(0, LM_DTP_NULL, 0)

/* A misc row on a and b, b at sp, to D-IGNORE. */
static lm_run_t
misc2(unsigned number, lm_q_t a, lm_q_t b)
{
	const lm_q_t args[] = {a, b};

	return misc_run(number, D_IGNORE, args, 2);
}

/* A misc row on a, b and c, c at sp, to D-IGNORE. */
static lm_run_t
misc3(unsigned number, lm_q_t a, lm_q_t b, lm_q_t c)
{
	const lm_q_t args[] = {a, b, c};

	return misc_run(number, D_IGNORE, args, 3);
}

/* It completed with t = r and `pops` words popped. */
static bool
gave(lm_q_t r, unsigned pops)
{
	return completed() && vm.state.t == r && vm.state.sp == SP - pops;
}

/* A misc stop of 13.9: the state at the instruction's start. */
static bool
unchanged(void)
{
	return vm.state.sp == SP && vm.state.t == T_AT_START;
}

/* The fixnum word with pointer bits u. */
static lm_q_t
fixbits(uint32_t u)
{
	return w(0, LM_DTP_FIX, u & LM_Q_POINTER_MASK);
}

/* 18.A3: the remainder has the sign of the dividend. */
LM_TEST(arith_x1_remainder_takes_the_sign_of_the_dividend)
{
	static const struct {
		int32_t a, b, r;
	} cases[] = {
		{-7, 2, -1}, {7, -2, 1}, {7, 2, 1}, {-7, -2, -1}, {0, 5, 0},
		{6, 3, 0}, {MOST_NEGATIVE, -1, 0}, {MOST_NEGATIVE, 1, 0},
		{MOST_NEGATIVE, MOST_POSITIVE, -1},
		{MOST_POSITIVE, MOST_NEGATIVE, MOST_POSITIVE},
		{MOST_POSITIVE, -2, 1},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		LM_CHECK(misc2(M_REM, next(fix(cases[i].a)), next(fix(cases[i].b))) ==
		    LM_STOP_BUDGET);
		LM_CHECK(gave(fix(cases[i].r), 2));
	}
	/* A character is of the fixnum class; D-PDL pushes the remainder. */
	LM_CHECK(misc_run(M_REM, D_PDL, (const lm_q_t[]){
	    w(0, LM_DTP_CHARACTER, 0101), fix(010)}, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(1) && vm.state.sp == SP - 1 &&
	    peek(SP - 1) == next(fix(1)));
}

LM_TEST(arith_remainder_traps_with_both_arguments_popped)
{
	static const char argtyp[] = "13273 ARGTYP (FIXNUM BIGNUM) M-I NIL";
	const lm_q_t sym = NIL_WORD;

	/* Division by zero: t is b, whole, CDR code kept; M-1 a's value. */
	LM_CHECK(misc2(M_REM, fix(-7), next(fix(0))) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12732 DIVIDE-BY-ZERO") && vm.state.sp == SP - 2 &&
	    vm.state.t == next(fix(0)) && vm.state.stop.has_m1 &&
	    vm.state.stop.m1 == -7);
	/* X1: a wrong a, after b passed. */
	LM_CHECK(misc2(M_REM, sym, fix(3)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped(argtyp) && vm.state.sp == SP - 2 && vm.state.t == fix(3));
	/* b is checked first: a wrong b traps even before a bignum a. */
	LM_CHECK(misc2(M_REM, BIGNUM_WORD, next(sym)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped(argtyp) && vm.state.sp == SP - 2 &&
	    vm.state.t == next(sym));
	/* The halt types and the small flonum trap too: \ never halts. */
	LM_CHECK(misc2(M_REM, fix(3), NULL_WORD) == LM_STOP_UNIMPLEMENTED &&
	    trapped(argtyp) && vm.state.t == NULL_WORD);
	LM_CHECK(misc2(M_REM, FLONUM_WORD, fix(3)) == LM_STOP_UNIMPLEMENTED &&
	    trapped(argtyp) && vm.state.sp == SP - 2);
	LM_CHECK(misc2(M_REM, fix(3), FLONUM_WORD) == LM_STOP_UNIMPLEMENTED &&
	    trapped(argtyp));
}

LM_TEST(arith_remainder_of_a_bignum_stops_unchanged)
{
	const lm_q_t b_big[] = {fix(3), BIGNUM_WORD};
	const lm_q_t a_big[] = {BIGNUM_WORD, fix(3)};
	const lm_q_t b_big_a_wrong[] = {NIL_WORD, BIGNUM_WORD};

	LM_CHECK(misc2(M_REM, b_big[0], b_big[1]) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(b_big, 2) && unchanged() && peek(SP) == BIGNUM_WORD);
	LM_CHECK(same(vm.state.stop.row, "MISC 238"));
	LM_CHECK(misc2(M_REM, a_big[0], a_big[1]) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(a_big, 2) && unchanged());
	/* b decides: a bignum b stops before a wrong a is looked at. */
	LM_CHECK(misc2(M_REM, b_big_a_wrong[0], b_big_a_wrong[1]) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(s311(b_big_a_wrong, 2) && unchanged());
}

/* 18.A4: the misc forms of the ND1 logical rows. */
LM_TEST(arith_misc_logical_rows_compute_as_the_nd1_rows)
{
	static const struct {
		unsigned misc;
		int32_t a, b, r;
	} cases[] = {
		{M_LOGAND, 014, 012, 010}, {M_LOGXOR, 014, 012, 06},
		{M_LOGIOR, 014, 012, 016}, {M_LOGAND, -1, -2, -2},
		{M_LOGXOR, -1, 1, -2}, {M_LOGIOR, MOST_NEGATIVE, 1, MOST_NEGATIVE + 1},
		{M_LOGAND, MOST_NEGATIVE, MOST_POSITIVE, 0},
		{M_LOGXOR, MOST_NEGATIVE, MOST_POSITIVE, -1},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		LM_CHECK(misc2(cases[i].misc, next(fix(cases[i].a)),
		    next(fix(cases[i].b))) == LM_STOP_BUDGET);
		LM_CHECK(gave(fix(cases[i].r), 2));
	}
	/* X2: *LOGXOR to D-PDL. */
	LM_CHECK(misc_run(M_LOGXOR, D_PDL, (const lm_q_t[]){fix(-1), fix(1)}, 2) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(-2) && vm.state.sp == SP - 1 &&
	    peek(SP - 1) == next(fix(-2)));
}

LM_TEST(arith_misc_logical_rows_trap_and_stop_as_the_nd1_rows)
{
	static const struct {
		unsigned misc;
		const char *row, *a_wrong, *b_wrong;
	} rows[] = {
		{M_LOGAND, "MISC 277", "12337 ARGTYP (FIXNUM BIGNUM) PP 0 QIAND0",
		    "12341 ARGTYP (FIXNUM BIGNUM) M-T 1 QIAND1"},
		{M_LOGXOR, "MISC 278", "12361 ARGTYP (FIXNUM BIGNUM) PP 0 QIXOR0",
		    "12363 ARGTYP (FIXNUM BIGNUM) M-T 1 QIXOR1"},
		{M_LOGIOR, "MISC 279", "12350 ARGTYP (FIXNUM BIGNUM) PP 0 QIIOR0",
		    "12352 ARGTYP (FIXNUM BIGNUM) M-T 1 QIIOR1"},
	};
	const lm_q_t a_big[] = {BIGNUM_WORD, fix(4)};
	const lm_q_t b_flo[] = {fix(4), FLONUM_WORD};

	for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		LM_CHECK(misc2(rows[i].misc, NIL_WORD, next(fix(4))) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].a_wrong));
		LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == fix(4));
		LM_CHECK(same(vm.state.stop.row, rows[i].row));
		LM_CHECK(misc2(rows[i].misc, fix(-3), next(NIL_WORD)) ==
		    LM_STOP_UNIMPLEMENTED && trapped(rows[i].b_wrong));
		LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == NIL_WORD &&
		    vm.state.stop.has_m1 && vm.state.stop.m1 == -3);
		LM_CHECK(misc2(rows[i].misc, fix(3), NULL_WORD) == LM_STOP_HALT);
		LM_CHECK(unchanged());
		LM_CHECK(misc2(rows[i].misc, a_big[0], a_big[1]) ==
		    LM_STOP_UNIMPLEMENTED && s311(a_big, 2) && unchanged());
		LM_CHECK(misc2(rows[i].misc, b_flo[0], b_flo[1]) ==
		    LM_STOP_UNIMPLEMENTED && s311(b_flo, 2) && unchanged());
	}
}

/* LSH's closed form (18.A5), from the count read as a signed value. */
static uint32_t
lsh_expected(uint32_t u, int32_t c)
{
	if (c >= 0 && c <= 24)
		return (u << c) & LM_Q_POINTER_MASK;
	if (c < 0 && c >= -24)
		return u >> -c;
	return 0;
}

LM_TEST(arith_x3_lsh_examples)
{
	LM_CHECK(misc2(M_LSH, fix(-1), fix(1)) == LM_STOP_BUDGET &&
	    gave(fixbits(0177777776), 2));
	LM_CHECK(misc2(M_LSH, fix(-1), fix(-1)) == LM_STOP_BUDGET &&
	    gave(fixbits(077777777), 2));
	LM_CHECK(misc2(M_LSH, fix(1), fix(030)) == LM_STOP_BUDGET &&
	    gave(fixbits(0100000000), 2));
	LM_CHECK(misc2(M_LSH, fix(1), fix(031)) == LM_STOP_BUDGET &&
	    gave(fix(0), 2));
}

LM_TEST(arith_lsh_counts_across_and_beyond_the_25_bit_word)
{
	static const uint32_t patterns[] = {0x1ffffff, 0x1234567, 0x1000001, 1,
	    0x0aaaaaa};
	static const int32_t extremes[] = {MOST_NEGATIVE, MOST_NEGATIVE + 1,
	    MOST_POSITIVE, 1 << 20, -(1 << 20), 64, -64, 32, -32, 31, -31};

	for (size_t i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
		const lm_q_t n = next(fixbits(patterns[i]));

		for (int32_t c = -40; c <= 40; c++) {
			LM_CHECK(misc2(M_LSH, n, next(fix(c))) == LM_STOP_BUDGET);
			LM_CHECK(gave(fixbits(lsh_expected(patterns[i], c)), 2));
		}
		for (size_t j = 0; j < sizeof(extremes) / sizeof(extremes[0]); j++) {
			LM_CHECK(misc2(M_LSH, n, fix(extremes[j])) == LM_STOP_BUDGET);
			LM_CHECK(gave(fixbits(lsh_expected(patterns[i], extremes[j])), 2));
		}
	}
	/* Characters pass TRAP-UNLESS-FIXNUM; the result is a fixnum. */
	LM_CHECK(misc2(M_LSH, w(0, LM_DTP_CHARACTER, 0101),
	    w(0, LM_DTP_CHARACTER, 1)) == LM_STOP_BUDGET && gave(fix(0202), 2));
}

LM_TEST(arith_lsh_traps_on_the_count_then_on_the_number)
{
	static const char count[] = "12272 ARGTYP FIXNUM PP 1 XLSH";
	static const char number[] = "12274 ARGTYP FIXNUM PP 0 XLSH0";
	const lm_q_t wrong[] = {NIL_WORD, NULL_WORD, FLONUM_WORD, BIGNUM_WORD};

	for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		LM_CHECK(misc2(M_LSH, fix(2), wrong[i]) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped(count) && unchanged());
		LM_CHECK(misc2(M_LSH, wrong[i], fix(2)) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped(number) && vm.state.sp == SP - 1 &&
		    vm.state.t == T_AT_START);
	}
	/* The count is checked before the number is read. */
	setup();
	poke(SP, NIL_WORD);
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	LM_CHECK(run1(misc(M_LSH, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped(count) && vm.state.sp == SP);
	setup();
	poke(SP, fix(1));
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	LM_CHECK(run1(misc(M_LSH, D_IGNORE)) == LM_STOP_FAULT && unchanged());
}

/* floor(x / 2^min(-c, 31)) for c <= 0, by division (18.A6 step 5). */
static int64_t
ash_right_expected(int32_t x, int32_t c)
{
	const int64_t d = INT64_C(1) << (-(int64_t)c > 31 ? 31 : -(int64_t)c);
	const int64_t q = (int64_t)x / d;

	return (int64_t)x % d != 0 && x < 0 ? q - 1 : q;
}

LM_TEST(arith_x4_ash_examples)
{
	const lm_q_t big7[] = {fix(3), fix(7)};
	const lm_q_t over[] = {fix(01000000), fix(6)};

	LM_CHECK(misc2(M_ASH, fix(-7), fix(-1)) == LM_STOP_BUDGET &&
	    gave(fix(-4), 2));
	LM_CHECK(misc2(M_ASH, fix(-7), fix(-64)) == LM_STOP_BUDGET &&
	    gave(fix(-1), 2));
	LM_CHECK(misc2(M_ASH, fix(3), fix(6)) == LM_STOP_BUDGET &&
	    gave(fix(0300), 2));
	LM_CHECK(misc2(M_ASH, big7[0], big7[1]) == LM_STOP_UNIMPLEMENTED &&
	    s311(big7, 2) && unchanged());
	LM_CHECK(same(vm.state.stop.row, "MISC 446"));
	LM_CHECK(misc2(M_ASH, over[0], over[1]) == LM_STOP_UNIMPLEMENTED &&
	    s311(over, 2) && unchanged());
}

LM_TEST(arith_ash_right_shifts_clamp_and_left_shifts_stop_outside_the_range)
{
	static const int32_t values[] = {-7, 7, -1, 0, 1, MOST_NEGATIVE,
	    MOST_POSITIVE, 0x555555, -0x555555, 1 << 18, -(1 << 18)};
	static const int32_t far_right[] = {-25, -31, -32, -33, -64, -(1 << 20),
	    MOST_NEGATIVE};
	static const int32_t far_left[] = {7, 8, 10, 24, 25, 31, 32, 1 << 20,
	    MOST_POSITIVE};

	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		const int32_t x = values[i];

		for (int32_t c = -40; c <= 0; c++) {
			LM_CHECK(misc2(M_ASH, next(fix(x)), next(fix(c))) ==
			    LM_STOP_BUDGET);
			LM_CHECK(gave(fix(ash_right_expected(x, c)), 2));
		}
		for (size_t j = 0; j < sizeof(far_right) / sizeof(far_right[0]); j++) {
			LM_CHECK(misc2(M_ASH, fix(x), fix(far_right[j])) ==
			    LM_STOP_BUDGET);
			LM_CHECK(gave(fix(x < 0 ? -1 : 0), 2));
		}
		for (int32_t c = 1; c <= 6; c++) {
			const int64_t r = (int64_t)x * (INT64_C(1) << c);
			const lm_q_t ops[] = {fix(x), fix(c)};

			if (r >= MOST_NEGATIVE && r <= MOST_POSITIVE) {
				LM_CHECK(misc2(M_ASH, ops[0], ops[1]) == LM_STOP_BUDGET);
				LM_CHECK(gave(fix(r), 2));
			} else {
				LM_CHECK(misc2(M_ASH, ops[0], ops[1]) ==
				    LM_STOP_UNIMPLEMENTED);
				LM_CHECK(s311(ops, 2) && unchanged());
			}
		}
		/* 7 or more: the bignum DPB path, whatever x is (FQ4). */
		for (size_t j = 0; j < sizeof(far_left) / sizeof(far_left[0]); j++) {
			const lm_q_t ops[] = {fix(x), fix(far_left[j])};

			LM_CHECK(misc2(M_ASH, ops[0], ops[1]) == LM_STOP_UNIMPLEMENTED);
			LM_CHECK(s311(ops, 2) && unchanged());
		}
	}
	/* The edges of the left-shift range: -2^24 fits, 2^24 does not. */
	LM_CHECK(misc2(M_ASH, fix(-(1 << 18)), fix(6)) == LM_STOP_BUDGET &&
	    gave(fix(MOST_NEGATIVE), 2));
	LM_CHECK(misc2(M_ASH, fix((1 << 18) - 1), fix(6)) == LM_STOP_BUDGET &&
	    gave(fix(MOST_POSITIVE - 63), 2));
	/* A character n shifts as its value; the result is a fixnum. */
	LM_CHECK(misc2(M_ASH, w(0, LM_DTP_CHARACTER, 0101), fix(1)) ==
	    LM_STOP_BUDGET && gave(fix(0202), 2));
}

LM_TEST(arith_ash_traps_on_the_count_then_classifies_the_number)
{
	static const char count[] = "12535 ARGTYP FIXNUM PP 1 XASH";
	static const char number[] = "12540 ARGTYP NUMBER PP 0 XASH1";
	const lm_q_t wrong_count[] = {NIL_WORD, NULL_WORD, FLONUM_WORD,
	    BIGNUM_WORD};
	const lm_q_t big[] = {BIGNUM_WORD, fix(1)};
	const lm_q_t flo[] = {FLONUM_WORD, fix(-1)};

	for (size_t i = 0; i < sizeof(wrong_count) / sizeof(wrong_count[0]); i++) {
		LM_CHECK(misc2(M_ASH, fix(1), wrong_count[i]) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped(count) && unchanged());
	}
	LM_CHECK(misc2(M_ASH, NIL_WORD, fix(-3)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped(number) && vm.state.sp == SP - 1 &&
	    vm.state.t == T_AT_START && vm.state.stop.has_m1 &&
	    vm.state.stop.m1 == -3);
	LM_CHECK(misc2(M_ASH, NULL_WORD, fix(1)) == LM_STOP_HALT && unchanged());
	LM_CHECK(misc2(M_ASH, big[0], big[1]) == LM_STOP_UNIMPLEMENTED &&
	    s311(big, 2) && unchanged());
	LM_CHECK(misc2(M_ASH, flo[0], flo[1]) == LM_STOP_UNIMPLEMENTED &&
	    s311(flo, 2) && unchanged());
	/* The count is checked before the number is read. */
	setup();
	poke(SP, NIL_WORD);
	vm.pdl_origin = vm.state.ap = vm.state.ipmark = SP;
	LM_CHECK(run1(misc(M_ASH, D_IGNORE)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped(count) && vm.state.sp == SP);
}

/* The table of 18.A7 step 6, row by row. */
static int32_t
boole_expected(unsigned f, int32_t x, int32_t y)
{
	switch (f) {
	case 0:  return 0;
	case 1:  return x & y;
	case 2:  return ~x & y;
	case 3:  return y;
	case 4:  return x & ~y;
	case 5:  return x;
	case 6:  return x ^ y;
	case 7:  return x | y;
	case 8:  return ~x & ~y;
	case 9:  return ~(x ^ y);
	case 10: return ~x;
	case 11: return ~x | y;
	case 12: return ~y;
	case 13: return x | ~y;
	case 14: return ~x | ~y;
	default: return -1;
	}
}

LM_TEST(arith_boole_computes_all_sixteen_functions)
{
	static const struct {
		int32_t x, y;
	} pairs[] = {
		{014, 012}, {-1, 012}, {MOST_NEGATIVE, MOST_POSITIVE},
		{0x123456, -0x654321}, {0, 0},
	};

	for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++) {
		for (unsigned f = 0; f < 16; f++) {
			const int32_t x = pairs[i].x, y = pairs[i].y;

			LM_CHECK(misc3(M_BOOLE, next(fix(f)), next(fix(x)),
			    next(fix(y))) == LM_STOP_BUDGET);
			LM_CHECK(gave(fix(boole_expected(f, x, y)), 3));
			/* a was pushed back into fn's slot, CDR code 0. */
			LM_CHECK(peek(SP - 2) == fix(x));
		}
	}
}

LM_TEST(arith_x5_boole_examples_and_ignored_function_bits)
{
	static const struct {
		int32_t fn, a, r;
	} cases[] = {
		{6, 014, 6}, {2, 014, 2}, {4, 014, 4}, {021, 014, 010},
		{012, 0, -1}, {16, 014, 0}, {-1, 014, -1},
		{MOST_NEGATIVE + 7, 014, 016},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		LM_CHECK(misc3(M_BOOLE, fix(cases[i].fn), fix(cases[i].a), fix(012)) ==
		    LM_STOP_BUDGET);
		LM_CHECK(gave(fix(cases[i].r), 3));
	}
	/* Characters pass; D-PDL pushes the result over a's pushed copy. */
	LM_CHECK(misc_run(M_BOOLE, D_PDL, (const lm_q_t[]){
	    w(0, LM_DTP_CHARACTER, 7), w(0, LM_DTP_CHARACTER, 014), fix(012)}, 3) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(016) && vm.state.sp == SP - 2 &&
	    peek(SP - 2) == next(fix(016)));
}

LM_TEST(arith_boole_traps_in_the_microcode_order)
{
	const lm_q_t a_big[] = {fix(6), BIGNUM_WORD, fix(2)};
	const lm_q_t b_flo[] = {fix(6), fix(1), FLONUM_WORD};

	/* fn first: a and b popped, fn left at sp. */
	LM_CHECK(misc3(M_BOOLE, NIL_WORD, fix(1), next(fix(2))) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12370 ARGTYP FIXNUM PP 0 XBOOLE") &&
	    vm.state.sp == SP - 2 && vm.state.t == fix(2) &&
	    peek(SP - 2) == NIL_WORD && peek(SP - 1) == fix(1));
	LM_CHECK(misc3(M_BOOLE, NULL_WORD, BIGNUM_WORD, fix(2)) ==
	    LM_STOP_UNIMPLEMENTED && trapped("12370 ARGTYP FIXNUM PP 0 XBOOLE"));
	/* a: fn popped, a pushed back as a typed pointer, b in t. */
	LM_CHECK(misc3(M_BOOLE, fix(6), next(NIL_WORD), next(fix(2))) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12374 ARGTYP (FIXNUM BIGNUM) PP 1 XBOOLE1") &&
	    vm.state.sp == SP - 2 && vm.state.t == fix(2) &&
	    peek(SP - 2) == NIL_WORD);
	/* b: a popped, its value in M-1. */
	LM_CHECK(misc3(M_BOOLE, fix(6), next(fix(-3)), next(NIL_WORD)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12376 ARGTYP (FIXNUM BIGNUM) M-T 2 XBOOLE2") &&
	    vm.state.sp == SP - 3 && vm.state.t == NIL_WORD &&
	    peek(SP - 2) == fix(-3) && vm.state.stop.has_m1 &&
	    vm.state.stop.m1 == -3);
	/* a decides: a wrong a traps before a bignum b; a bignum a stops. */
	LM_CHECK(misc3(M_BOOLE, fix(6), NIL_WORD, BIGNUM_WORD) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12374 ARGTYP (FIXNUM BIGNUM) PP 1 XBOOLE1") &&
	    vm.state.sp == SP - 2 && vm.state.t == BIGNUM_WORD);
	LM_CHECK(misc3(M_BOOLE, fix(6), BIGNUM_WORD, NIL_WORD) ==
	    LM_STOP_UNIMPLEMENTED && unchanged());
	/* The halt and number classes stop with nothing changed. */
	LM_CHECK(misc3(M_BOOLE, fix(6), NULL_WORD, fix(2)) == LM_STOP_HALT);
	LM_CHECK(unchanged() && peek(SP - 2) == fix(6));
	LM_CHECK(misc3(M_BOOLE, fix(6), fix(2), NULL_WORD) == LM_STOP_HALT);
	LM_CHECK(unchanged() && peek(SP - 2) == fix(6));
	LM_CHECK(misc3(M_BOOLE, a_big[0], a_big[1], a_big[2]) ==
	    LM_STOP_UNIMPLEMENTED && s311(a_big, 3) && unchanged());
	LM_CHECK(peek(SP - 2) == fix(6));
	LM_CHECK(misc3(M_BOOLE, b_flo[0], b_flo[1], b_flo[2]) ==
	    LM_STOP_UNIMPLEMENTED && s311(b_flo, 3) && unchanged());
	LM_CHECK(same(vm.state.stop.row, "MISC 234"));
}

/* The byte specifier with position p and size s. */
static lm_q_t
ppss(unsigned p, unsigned s)
{
	return fixbits((p << 6) | s);
}

/* %LOGLDB's closed form (18.A8): u rotated right by p, its low s bits. */
static uint32_t
logldb_expected(uint32_t u, unsigned p, unsigned s)
{
	const uint64_t twice = ((uint64_t)u << 32) | u;

	return (uint32_t)(twice >> (p % 32)) & (uint32_t)((UINT64_C(1) << s) - 1);
}

LM_TEST(arith_x6_logldb_examples)
{
	LM_CHECK(misc2(M_LOGLDB, fix(03001), fixbits(0100000000)) ==
	    LM_STOP_BUDGET && gave(fix(1), 2));
	LM_CHECK(misc2(M_LOGLDB, fix(031), fixbits(0100000000)) ==
	    LM_STOP_BUDGET && gave(fixbits(0100000000), 2));
	LM_CHECK(misc2(M_LOGLDB, fix(032), fixbits(0100000000)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6731 ARGTYP FIXNUM-FIELD PP 0") &&
	    vm.state.sp == SP - 1 && vm.state.t == T_AT_START &&
	    vm.state.stop.has_m1 && vm.state.stop.m1 == 0100000000);
	LM_CHECK(same(vm.state.stop.row, "MISC 203"));
}

LM_TEST(arith_logldb_positions_0_to_32_and_sizes_to_25)
{
	const lm_q_t words[] = {
		w(0, LM_DTP_FIX, 0x1ffffff), w(0, LM_DTP_FIX, 0x1234567),
		w(LM_CDR_NEXT, LM_DTP_SYMBOL, 0x1000001), w(0, LM_DTP_NULL, 1),
		w(0, LM_DTP_LIST, 0x0aaaaaa),
	};
	static const unsigned sizes[] = {1, 2, 7, 24, 25};

	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		const uint32_t u = lm_q_pointer(words[i]);

		for (unsigned p = 0; p <= 32; p++) {
			for (size_t j = 0; j < sizeof(sizes) / sizeof(sizes[0]); j++) {
				LM_CHECK(misc2(M_LOGLDB, next(ppss(p, sizes[j])), words[i]) ==
				    LM_STOP_BUDGET);
				LM_CHECK(gave(fixbits(logldb_expected(u, p, sizes[j])), 2));
			}
		}
		/* Size 0 gives 0 at any position, before the position is looked at. */
		LM_CHECK(misc2(M_LOGLDB, ppss(077, 0), words[i]) == LM_STOP_BUDGET &&
		    gave(fix(0), 2));
	}
	/* Bits of the specifier above 11 are ignored; a character passes. */
	LM_CHECK(misc2(M_LOGLDB, w(0, LM_DTP_CHARACTER, (1u << 12) | (3u << 6) | 2u),
	    fixbits(030)) == LM_STOP_BUDGET && gave(fix(3), 2));
}

LM_TEST(arith_logldb_traps_and_stops_above_position_32)
{
	const lm_q_t word = w(0, LM_DTP_SYMBOL, 0400000u);

	for (unsigned p = 33; p <= 63; p++) {
		const lm_q_t ops[] = {ppss(p, 1), word};

		LM_CHECK(misc2(M_LOGLDB, ops[0], ops[1]) == LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED) && unchanged());
		LM_CHECK(vm.state.stop.noperands == 2 &&
		    vm.state.stop.operands[0] == ops[0]);
	}
	/* A size above 25 traps, before a position above 32 would stop. */
	for (unsigned s = 26; s <= 63; s++) {
		LM_CHECK(misc2(M_LOGLDB, ppss(s % 2 ? 0 : 63, s), word) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped("6731 ARGTYP FIXNUM-FIELD PP 0") &&
		    vm.state.sp == SP - 1 && vm.state.stop.m1 == 0400000);
	}
	LM_CHECK(misc2(M_LOGLDB, NIL_WORD, word) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6726 ARGTYP FIXNUM PP 0") && vm.state.sp == SP - 1 &&
	    vm.state.t == T_AT_START && vm.state.stop.has_m1 &&
	    vm.state.stop.m1 == 0400000);
	LM_CHECK(misc2(M_LOGLDB, NULL_WORD, word) == LM_STOP_UNIMPLEMENTED &&
	    trapped("6726 ARGTYP FIXNUM PP 0"));
}

/* %LOGDPB's I-DPB (18.A8 step 5), bit by bit. */
static uint32_t
logdpb_expected(uint32_t u, uint32_t v, unsigned p, unsigned s)
{
	for (unsigned i = p; i < p + s && i < 25; i++)
		u = (u & ~(UINT32_C(1) << i)) | (((v >> (i - p)) & 1u) << i);
	return u;
}

LM_TEST(arith_x7_logdpb_examples)
{
	const lm_q_t word = fix(0);

	LM_CHECK(misc3(M_LOGDPB, fix(1), fix(03001), word) == LM_STOP_BUDGET &&
	    gave(fixbits(0100000000), 3));
	LM_CHECK(misc3(M_LOGDPB, fix(3), fix(02702), word) == LM_STOP_BUDGET &&
	    gave(fixbits(0140000000), 3));
	LM_CHECK(misc3(M_LOGDPB, fix(3), fix(03002), word) == LM_STOP_BUDGET &&
	    gave(fixbits(0100000000), 3));
	LM_CHECK(misc3(M_LOGDPB, fix(3), fix(03101), fix(5)) == LM_STOP_BUDGET &&
	    gave(fix(5), 3));
}

LM_TEST(arith_logdpb_positions_sizes_and_kept_data_type)
{
	static const uint32_t pointers[] = {0, 0x1ffffff, 0x1234567};
	static const int32_t values[] = {-1, 0x0aaaaaa, 1, -0x555555};
	static const unsigned sizes[] = {0, 1, 5, 24, 25, 26, 63};

	for (size_t i = 0; i < sizeof(pointers) / sizeof(pointers[0]); i++) {
		for (size_t j = 0; j < sizeof(values) / sizeof(values[0]); j++) {
			const uint32_t v = (uint32_t)values[j] & LM_Q_POINTER_MASK;

			for (unsigned p = 0; p <= 30; p++) {
				for (size_t k = 0; k < sizeof(sizes) / sizeof(sizes[0]); k++) {
					LM_CHECK(misc3(M_LOGDPB, next(fix(values[j])),
					    next(ppss(p, sizes[k])), next(fixbits(pointers[i]))) ==
					    LM_STOP_BUDGET);
					LM_CHECK(gave(fixbits(logdpb_expected(pointers[i], v, p,
					    sizes[k])), 3));
				}
			}
		}
	}
	/* The word's data type is kept, CDR code 0; ppss is not checked. */
	LM_CHECK(misc3(M_LOGDPB, fix(1), w(0, LM_DTP_SYMBOL, 0001),
	    w(LM_CDR_NEXT, LM_DTP_SYMBOL, 0400000)) == LM_STOP_BUDGET &&
	    gave(w(0, LM_DTP_SYMBOL, 0400001), 3));
	LM_CHECK(misc3(M_LOGDPB, w(0, LM_DTP_CHARACTER, 7), NULL_WORD,
	    w(0, LM_DTP_LOCATIVE, 070)) == LM_STOP_BUDGET &&
	    gave(w(0, LM_DTP_LOCATIVE, 070), 3));
	LM_CHECK(misc3(M_LOGDPB, w(0, LM_DTP_CHARACTER, 7), ppss(0, 3),
	    NULL_WORD) == LM_STOP_BUDGET && gave(w(0, LM_DTP_NULL, 7), 3));
	/* Specifier bits above 11 are ignored. */
	LM_CHECK(misc3(M_LOGDPB, fix(1), fixbits((1u << 12) | (2u << 6) | 1u),
	    fix(0)) == LM_STOP_BUDGET && gave(fix(4), 3));
	/* D-PDL pushes the word. */
	LM_CHECK(misc_run(M_LOGDPB, D_PDL, (const lm_q_t[]){fix(1), fix(0001),
	    w(0, LM_DTP_SYMBOL, 0400000)}, 3) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.sp == SP - 2 &&
	    peek(SP - 2) == next(w(0, LM_DTP_SYMBOL, 0400001)));
}

LM_TEST(arith_logdpb_traps_on_the_value_with_word_and_specifier_popped)
{
	const lm_q_t wrong[] = {NIL_WORD, NULL_WORD, FLONUM_WORD, BIGNUM_WORD};

	for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		LM_CHECK(misc3(M_LOGDPB, wrong[i], fix(03001), fix(0)) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped("7101 ARGTYP FIXNUM PP 0") &&
		    vm.state.sp == SP - 2 && vm.state.t == T_AT_START);
		LM_CHECK(same(vm.state.stop.row, "MISC 204"));
	}
}
