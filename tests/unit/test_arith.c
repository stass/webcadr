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
