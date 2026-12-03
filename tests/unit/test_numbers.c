/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The number paths of the generic arithmetic (docs/numbers-contract.md):
 * bignum addition, subtraction, negation and comparison, the fixnum
 * overflow, float unpacking, packing and comparison, their traps and
 * stops. The tests named after a worked example (section 12) check it.
 *
 * Memory: the frame of test_arith.c moved to ap = 700000 (sp = 700010,
 * LOCAL|0 at 700003) and the allocator's tables of test_alloc.c. Numbers are consed in
 * area 056 (A-NUM-CNSADF), region 055 at 4000000, free pointer 0; the
 * operands are built at 3000000. The extra PDL is region 024 at 132400.
 * NIL is SYMBOL 400000, T SYMBOL 400005.
 */

#include <stddef.h>
#include <string.h>

#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm_test.h"
#include "test_pht.h"

#include "../../src/core/interp_internal.h"

#define FRAMES 64u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        0700000u
#define SP        0700010u
#define LOCAL0    0700003u
#define OPS       03000000u /* where the operands are built */
#define NUM       04000000u /* where the numbers are consed */
#define XPDL      0132400u  /* the extra PDL region */

#define NIL_WORD  lm_q_make(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD    lm_q_make(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)

enum { D_IGNORE, D_PDL };
enum { REG_LOCAL = 5 };
enum { ND1 = 9, ND2 = 10 };
enum { SUB_ADD = 1, SUB_SUB, SUB_MUL, SUB_DIV };
enum { SUB_EQL, SUB_GRP, SUB_LSP, SUB_SETE_1PLUS = 6 };
enum { M_1PLUS = 213, M_1MINUS = 214, M_ZEROP = 217, M_PLUSP = 236,
    M_MINUSP = 237, M_MINUS = 239, M_LESS = 265, M_GREATER = 266,
    M_EQUAL = 267, M_MAX = 370, M_MIN = 371, M_ABS = 407 };
enum { CONS_AREA = 040, NUM_AREA = 056, EXTRA = 024 };

static lm_t vm;
static uint32_t next_frame;

static lm_q_t
fix(int64_t n)
{
	return lm_q_make(0, LM_DTP_FIX, (uint32_t)n & LM_Q_POINTER_MASK);
}

static lm_q_t
next(lm_q_t q)
{
	return lm_q_with_cdr_code(q, LM_CDR_NEXT);
}

static lm_q_t
ext(uint32_t p)
{
	return lm_q_make(0, LM_DTP_EXTENDED_NUMBER, p);
}

static lm_q_t
sfl(uint32_t p)
{
	return lm_q_make(0, LM_DTP_SMALL_FLONUM, p);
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

static lm_q_t
big_header(bool neg, uint32_t n)
{
	return lm_q_make(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_BIGNUM << LM_HEADER_TYPE_FIELD_POS) |
	    (neg ? 1u << 18 : 0) | n);
}

/* The bignum with digits d[0..n-1] (least significant first) at va. */
static lm_q_t
big_at(lm_vaddr_t va, bool neg, uint32_t n, const uint32_t *d)
{
	poke(va, big_header(neg, n));
	for (uint32_t i = 0; i < n; i++)
		poke(va + 1 + i, d[i]);
	return ext(va);
}

/* The flonum (m, E) at va, as FLOPACK packs it. */
static lm_q_t
flo_at(lm_vaddr_t va, uint32_t m, uint32_t e)
{
	poke(va, lm_q_make(LM_CDR_NEXT, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FLONUM << LM_HEADER_TYPE_FIELD_POS) |
	    ((e & 03777u) << 8) | (m >> 24)));
	poke(va + 1, lm_q_make(LM_CDR_NIL, LM_DTP_FIX, m & 077777777u));
	return ext(va);
}

static void
map(uint32_t page, uint32_t flags)
{
	LM_CHECK(test_pht_map(page, next_frame++, LM_XLATE_READ_WRITE, flags));
}

static lm_q_t
bits(uint32_t space, uint32_t rep, bool extra_pdl)
{
	return fix((space << LM_REGION_SPACE_TYPE_POS) |
	    (rep << LM_REGION_REPRESENTATION_TYPE_POS) |
	    (1u << LM_REGION_OLDSPACE_META_BIT_POS) |
	    (extra_pdl ? 0 : 1u << LM_REGION_EXTRA_PDL_META_BIT_POS));
}

static void
region(uint32_t r, uint32_t origin, uint32_t length, lm_q_t b, uint32_t fp,
    lm_q_t thread)
{
	poke(LM_AREA_ORIGIN_REGION_ORIGIN + r, fix(origin));
	poke(LM_AREA_ORIGIN_REGION_LENGTH + r, fix(length));
	poke(LM_AREA_ORIGIN_REGION_BITS + r, b);
	poke(LM_AREA_ORIGIN_REGION_FREE_POINTER + r, fix(fp));
	poke(LM_AREA_ORIGIN_REGION_LIST_THREAD + r, thread);
}

static uint32_t
free_pointer(uint32_t r)
{
	return lm_q_pointer(peek(LM_AREA_ORIGIN_REGION_FREE_POINTER + r));
}

static void
setup(void)
{
	static const uint32_t pages[] = {
		0400, LM_AREA_ORIGIN_REGION_ORIGIN, LM_AREA_ORIGIN_REGION_LENGTH,
		LM_AREA_ORIGIN_REGION_BITS, LM_AREA_ORIGIN_REGION_FREE_POINTER,
		LM_AREA_ORIGIN_ADDRESS_SPACE_MAP,
		LM_AREA_ORIGIN_REGION_GC_POINTER,
		LM_AREA_ORIGIN_REGION_LIST_THREAD,
		LM_AREA_ORIGIN_AREA_REGION_LIST, LM_AREA_ORIGIN_AREA_REGION_BITS,
		LM_AREA_ORIGIN_AREA_REGION_SIZE,
		LM_AREA_ORIGIN_AREA_MAXIMUM_SIZE, FEF_AT, AP - 0400, AP, OPS,
		NUM, 04746400, 01100000,
	};

	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	next_frame = 0;
	for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++)
		map(pages[i] >> LM_PAGE_BITS, 0);
	map(XPDL >> LM_PAGE_BITS, LM_XLATE_EXTRA_PDL);

	poke(FEF_AT + LM_FEFHI_IPC, lm_q_make(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_FEF << LM_HEADER_TYPE_FIELD_POS) |
	    LM_FEFH_NO_ADL_MASK | (CODE_PC << LM_FEF_START_PC_POS)));
	poke(FEF_AT + LM_FEFHI_STORAGE_LENGTH, fix(FEF_WORDS));
	poke(FEF_AT + LM_FEFHI_FCTN_NAME, NIL_WORD);
	poke(FEF_AT + LM_FEFHI_FAST_ARG_OPT, fix(0));
	poke(FEF_AT + LM_FEFHI_SV_BITMAP, fix(0));
	poke(FEF_AT + LM_FEFHI_MISC, fix(0));
	poke(FEF_AT + FEF_WORDS - 1, 0xffffffffu);
	poke(AP - 1, fix(3));
	poke(AP, lm_q_make(0, LM_DTP_FEF_POINTER, FEF_AT));

	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + EXTRA, fix(EXTRA));
	region(EXTRA, XPDL, 045400, bits(LM_REGION_SPACE_EXTRA_PDL, 1, true),
	    037234, fix(LM_Q_BOXED_SIGN_BIT_MASK | EXTRA));
	poke(LM_AREA_ORIGIN_AREA_REGION_LIST + NUM_AREA, fix(055));
	region(055, NUM, 0400000, bits(LM_REGION_SPACE_NEW, 1, false), 0,
	    fix(056));
	region(056, 04740000, 01000000, bits(LM_REGION_SPACE_COPY, 1, false),
	    06455, fix(LM_Q_BOXED_SIGN_BIT_MASK | NUM_AREA));
	/* The address-space map, one byte a quantum: region 055's quantum
	 * (100) and region 056's (147), for UN-CONS. */
	poke(LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + 020, 055);
	poke(LM_AREA_ORIGIN_ADDRESS_SPACE_MAP + 031, 056u << 24);

	vm = (lm_t){
		.state = {
			.fef = lm_q_make(0, LM_DTP_FEF_POINTER, FEF_AT),
			.pc = CODE_PC, .ap = AP, .ipmark = AP, .sp = SP,
			.t = T_AT_START,
		},
		.pdl_origin = AP - 0100, .pdl_limit = AP + 0377,
		.special_pdl_origin = 1, .special_pdl_limit = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
	vm.a_memory[042] = fix(CONS_AREA);
	vm.a_memory[043] = fix(NUM_AREA);  /* A-NUM-CNSADF */
	vm.a_memory[064] = T_WORD;
	vm.a_memory[0106] = NIL_WORD;      /* A-ZUNDERFLOW: underflow traps */
	vm.a_memory[0133] = fix(NUM_AREA);
	vm.a_memory[LM_A_MEM_LOWEST_DIRECT_VIRTUAL_ADDRESS] = fix(077000000);
}

/* Runs one instruction from the frame's start; the memory, and so what
 * earlier runs consed, is kept. */
static lm_run_t
run1(uint16_t first)
{
	vm.state.pc = CODE_PC;
	vm.state.icount = 0;
	vm.state.sp = SP;
	vm.state.t = T_AT_START;
	poke(FEF_AT + CODE_PC / 2, first);
	return lm_run(&vm, 1);
}

static uint16_t
nd(unsigned opcode, unsigned sub)
{
	return (uint16_t)((sub << 13) | (opcode << 9) | (REG_LOCAL << 6));
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | (13u << 9) | number);
}

/* An ND1 or ND2 instruction on a, the word at sp, and b, LOCAL|0; the
 * operands are built after setup() by the caller. */
static lm_run_t
two(unsigned opcode, unsigned sub, lm_q_t a, lm_q_t b)
{
	poke(SP, next(a));
	poke(LOCAL0, b);
	return run1(nd(opcode, sub));
}

/* A misc instruction on the words args[0..n-1], the last at sp. */
static lm_run_t
misc_run(unsigned number, unsigned dest, const lm_q_t *args, size_t n)
{
	for (size_t i = 0; i < n; i++)
		poke(SP - (lm_vaddr_t)(n - 1 - i), args[i]);
	return run1(misc(number, dest));
}

static lm_run_t
one(unsigned number, lm_q_t arg)
{
	return misc_run(number, D_IGNORE, &arg, 1);
}

static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET;
}

/* An ND1 row completed with the number-path result r: pushed /NEXT at
 * sp = 5010, t = r with CDR code 0. */
static bool
pushed(lm_q_t r)
{
	return completed() && vm.state.sp == SP && peek(SP) == next(r) &&
	    vm.state.t == r;
}

/* The bignum consed at p has these words. */
static bool
consed(lm_vaddr_t p, bool neg, uint32_t n, const uint32_t *d)
{
	if (peek(p) != big_header(neg, n))
		return false;
	for (uint32_t i = 0; i < n; i++)
		if (peek(p + 1 + i) != d[i])
			return false;
	return true;
}

static bool
stopped_unchanged(lm_run_t reason, const char *needle)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && vm.state.icount == 0 &&
	    s->trap == NULL && s->what != NULL &&
	    (needle == NULL || strstr(s->what, needle) != NULL) &&
	    vm.state.sp == SP && free_pointer(055) == 0;
}

static bool
trapped(const char *name)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == LM_STOP_UNIMPLEMENTED && same(s->trap, name) &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1;
}

/* ---- 5.7: fixnum overflow ---- */

LM_TEST(numbers_b1_sum_overflow_conses_a_one_digit_bignum)
{
	static const uint32_t setz[] = {0100000000u}, setz1[] = {0100000001u};

	setup();
	LM_CHECK(two(ND1, SUB_ADD, fix(077777777), fix(1)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 1, setz));
	LM_CHECK(peek(NUM) == 01614000001u && free_pointer(055) == 2);
	setup();
	LM_CHECK(two(ND1, SUB_ADD, fix(-(1 << 24)), fix(-1)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && peek(NUM) == 01615000001u &&
	    consed(NUM, true, 1, setz1));
}

LM_TEST(numbers_b2_product_overflow_takes_one_or_two_digits)
{
	static const uint32_t setz[] = {0100000000u}, two46[] = {0, 0100000u};

	setup();
	LM_CHECK(two(ND1, SUB_MUL, fix(010000), fix(010000)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 1, setz));
	setup();
	LM_CHECK(two(ND1, SUB_MUL, fix(040000000), fix(040000000)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 2, two46));
	LM_CHECK(free_pointer(055) == 3);
}

LM_TEST(numbers_overflow_of_difference_quotient_minus_and_abs_is_2_to_24)
{
	static const uint32_t setz[] = {0100000000u};
	const lm_q_t most_negative = fix(-(1 << 24));

	setup();
	LM_CHECK(two(ND1, SUB_SUB, fix(0), most_negative) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 1, setz));
	setup();
	LM_CHECK(two(ND1, SUB_DIV, most_negative, fix(-1)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 1, setz));
	setup();
	LM_CHECK(one(M_MINUS, most_negative) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && vm.state.sp == SP - 1 &&
	    consed(NUM, false, 1, setz));
	setup();
	LM_CHECK(one(M_ABS, most_negative) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && consed(NUM, false, 1, setz));
	setup();
	LM_CHECK(one(M_1MINUS, most_negative) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && peek(NUM) == big_header(true, 1));
}

LM_TEST(numbers_more_overflows_by_sign_and_row)
{
	static const uint32_t setz1[] = {0100000001u}, setz[] = {0100000000u};
	static const uint32_t two48[] = {0, 0400000u};
	const lm_q_t most_negative = fix(-(1 << 24));

	setup();
	LM_CHECK(two(ND1, SUB_SUB, most_negative, fix(1)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, true, 1, setz1));
	setup();
	LM_CHECK(two(ND1, SUB_MUL, most_negative, fix(-1)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 1, setz));
	setup();
	LM_CHECK(two(ND1, SUB_MUL, fix(-010000), fix(010001)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, true, 1,
	    (const uint32_t[]){0100010000u}));
	/* The largest product, 2^48: two digits. */
	setup();
	LM_CHECK(two(ND1, SUB_MUL, most_negative, most_negative) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 2, two48));
	setup();
	LM_CHECK(one(M_1PLUS, fix(077777777)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && vm.state.sp == SP - 1 &&
	    consed(NUM, false, 1, setz));
}

LM_TEST(numbers_sete_1minus_stores_the_overflow_bignum)
{
	static const uint32_t setz1[] = {0100000001u};

	setup();
	poke(SP, fix(0));
	poke(LOCAL0, fix(-(1 << 24)));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS + 1)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP && vm.state.t == ext(NUM));
	LM_CHECK(typed_pointer(peek(LOCAL0)) == ext(NUM) &&
	    consed(NUM, true, 1, setz1));
}

LM_TEST(numbers_sete_1plus_stores_the_overflow_bignum)
{
	static const uint32_t setz[] = {0100000000u};

	setup();
	poke(SP, fix(0));
	poke(LOCAL0, next(fix(077777777)));
	LM_CHECK(run1(nd(ND2, SUB_SETE_1PLUS)) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP && vm.state.t == ext(NUM));
	/* The operand was pushed for X1PLS and popped again. */
	LM_CHECK(peek(SP + 1) == fix(077777777));
	LM_CHECK(typed_pointer(peek(LOCAL0)) == ext(NUM) &&
	    consed(NUM, false, 1, setz));
}

/* ---- 5.2: bignum addition and subtraction ---- */

LM_TEST(numbers_b3_back_to_a_fixnum_returns_the_words)
{
	static const uint32_t setz[] = {0100000000u};

	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, false, 1, setz), fix(1)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(fix(077777777)) && free_pointer(055) == 0);
	LM_CHECK(peek(NUM + 1) == 077777777u);
	/* MINUS of the bignum 2^24: FIX -2^24, nothing consed. */
	setup();
	LM_CHECK(one(M_MINUS, big_at(OPS, false, 1, setz)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(-(1 << 24)) && free_pointer(055) == 0);
}

LM_TEST(numbers_b4_carry_into_a_new_digit)
{
	static const uint32_t big[] = {017777777777u}, sum[] = {0, 1};

	setup();
	LM_CHECK(two(ND1, SUB_ADD, big_at(OPS, false, 1, big), fix(1)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && peek(NUM) == 01614000002u &&
	    consed(NUM, false, 2, sum) && free_pointer(055) == 3);
	/* 1+ of the same is the same sum. */
	setup();
	LM_CHECK(one(M_1PLUS, big_at(OPS, false, 1, big)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && consed(NUM, false, 2, sum));
}

LM_TEST(numbers_sum_without_carry_returns_the_top_word)
{
	static const uint32_t a[] = {5, 1}, b[] = {7, 2}, sum[] = {12, 3};

	setup();
	LM_CHECK(two(ND1, SUB_ADD, big_at(OPS, false, 2, a),
	    big_at(OPS + 010, false, 2, b)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 2, sum));
	LM_CHECK(free_pointer(055) == 3);
	/* Negative plus negative: the first operand's sign. */
	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, true, 2, a),
	    big_at(OPS + 010, false, 2, b)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, true, 2, sum));
}

LM_TEST(numbers_adding_zero_returns_the_bignum_itself)
{
	static const uint32_t big[] = {0, 1};

	setup();
	LM_CHECK(two(ND1, SUB_ADD, fix(0), big_at(OPS, false, 2, big)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(OPS)) && free_pointer(055) == 0);
	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, true, 2, big), fix(0)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(OPS)) && free_pointer(055) == 0);
}

LM_TEST(numbers_zero_minus_a_bignum_conses_a_negated_copy)
{
	static const uint32_t big[] = {3, 1};

	/* A positive b: the subtraction path, n + 1 words. */
	setup();
	LM_CHECK(two(ND1, SUB_SUB, fix(0), big_at(OPS, false, 2, big)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, true, 2, big) &&
	    free_pointer(055) == 3);
	/* A negative b: the addition path, n + 2 words, one returned. */
	setup();
	LM_CHECK(two(ND1, SUB_SUB, fix(0), big_at(OPS, true, 2, big)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 2, big) &&
	    free_pointer(055) == 3);
}

LM_TEST(numbers_equal_lengths_cons_up_to_the_highest_differing_digit)
{
	/* (2^62 + 5) - (2^62 + 3): 2 words consed, FIX 2, both returned. */
	static const uint32_t a[] = {5, 0, 1}, b[] = {3, 0, 1};
	static const uint32_t c[] = {0, 1, 1}, two31[] = {0, 1};

	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, false, 3, a),
	    big_at(OPS + 010, false, 3, b)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(fix(2)) && free_pointer(055) == 0);
	LM_CHECK(peek(NUM) == big_header(false, 1) && peek(NUM + 1) == 2);
	/* Equal magnitudes: FIX 0, nothing consed. */
	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, false, 3, a),
	    big_at(OPS + 010, false, 3, a)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(fix(0)) && free_pointer(055) == 0);
	/* (2^62 + 2^31) - 2^62 differs at digit 2: 3 words, canonical. */
	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, false, 3, c),
	    big_at(OPS + 010, false, 3, (const uint32_t[]){0, 0, 1})) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 2, two31) &&
	    free_pointer(055) == 3);
}

LM_TEST(numbers_a_shorter_difference_is_trimmed)
{
	/* 2^62 - 1: 4 words consed, two digits kept, one word returned. */
	static const uint32_t two62[] = {0, 0, 1};
	static const uint32_t diff[] = {017777777777u, 017777777777u};

	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, false, 3, two62), fix(1)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, false, 2, diff) &&
	    free_pointer(055) == 3);
	/* The smaller minus the larger flips the sign. */
	setup();
	LM_CHECK(two(ND1, SUB_SUB, fix(1), big_at(OPS, false, 3, two62)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(ext(NUM)) && consed(NUM, true, 2, diff));
}

/* ---- 5.6: one-operand rows of a bignum ---- */

LM_TEST(numbers_minus_and_abs_of_a_bignum)
{
	static const uint32_t big[] = {3, 1};

	setup();
	LM_CHECK(one(M_MINUS, big_at(OPS, false, 2, big)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && consed(NUM, true, 2, big) &&
	    free_pointer(055) == 3 && vm.state.sp == SP - 1);
	setup();
	LM_CHECK(one(M_ABS, big_at(OPS, true, 2, big)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && consed(NUM, false, 2, big));
	setup();
	LM_CHECK(one(M_ABS, big_at(OPS, false, 2, big)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(OPS) && free_pointer(055) == 0);
}

LM_TEST(numbers_sign_predicates_of_a_bignum)
{
	static const uint32_t big[] = {3, 1};

	setup();
	LM_CHECK(one(M_ZEROP, big_at(OPS, false, 2, big)) == LM_STOP_BUDGET &&
	    vm.state.t == NIL_WORD);
	setup();
	LM_CHECK(one(M_PLUSP, big_at(OPS, false, 2, big)) == LM_STOP_BUDGET &&
	    vm.state.t == T_WORD);
	setup();
	LM_CHECK(one(M_MINUSP, big_at(OPS, true, 2, big)) == LM_STOP_BUDGET &&
	    vm.state.t == T_WORD);
	setup();
	LM_CHECK(one(M_PLUSP, big_at(OPS, true, 2, big)) == LM_STOP_BUDGET &&
	    vm.state.t == NIL_WORD);
}

/* ---- 5.5, 4.4, 6.2: comparisons ---- */

static lm_q_t
compare(unsigned sub, lm_q_t a, lm_q_t b)
{
	LM_CHECK(two(ND2, sub, a, b) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	return vm.state.t;
}

LM_TEST(numbers_b7_comparisons)
{
	static const uint32_t setz[] = {0100000000u};

	setup();
	LM_CHECK(compare(SUB_LSP, fix(077777777),
	    big_at(OPS, false, 1, setz)) == T_WORD);
	LM_CHECK(compare(SUB_EQL, fix(077777777),
	    big_at(OPS, false, 1, setz)) == NIL_WORD);
	/* = of FIX 1 and 1.0. */
	LM_CHECK(compare(SUB_EQL, fix(1), flo_at(OPS + 010, 010000000000u,
	    02001)) == T_WORD);
	LM_CHECK(free_pointer(055) == 0);
}

LM_TEST(numbers_bignum_order_by_sign_length_and_digits)
{
	static const uint32_t a[] = {5, 1}, b[] = {7, 1}, c[] = {0, 0, 1};
	lm_q_t x, y, z, nx;

	setup();
	x = big_at(OPS, false, 2, a);
	y = big_at(OPS + 010, false, 2, b);
	z = big_at(OPS + 020, false, 3, c);
	nx = big_at(OPS + 030, true, 2, a);
	LM_CHECK(compare(SUB_LSP, x, y) == T_WORD);
	LM_CHECK(compare(SUB_GRP, x, y) == NIL_WORD);
	LM_CHECK(compare(SUB_GRP, z, y) == T_WORD);
	LM_CHECK(compare(SUB_GRP, nx, fix(-5)) == NIL_WORD);
	LM_CHECK(compare(SUB_LSP, nx, x) == T_WORD);
	LM_CHECK(compare(SUB_EQL, x, big_at(OPS + 040, false, 2, a)) == T_WORD);
	LM_CHECK(compare(SUB_EQL, x, nx) == NIL_WORD);
}

LM_TEST(numbers_conversions_compare_exactly)
{
	static const uint32_t two100[] = {0, 0, 0, 0200};

	setup();
	/* F4: the fixnum extremes. */
	LM_CHECK(compare(SUB_EQL, fix(077777777),
	    flo_at(OPS, 017777777600u, 02030)) == T_WORD);
	LM_CHECK(compare(SUB_EQL, fix(-(1 << 24)),
	    flo_at(OPS, 020000000000u, 02030)) == T_WORD);
	/* F1: FIX 1 against 1.0s0, and against 1.5s0. */
	LM_CHECK(compare(SUB_EQL, fix(1), sfl(0100600000u)) == T_WORD);
	LM_CHECK(compare(SUB_LSP, fix(1), sfl(0100700000u)) == T_WORD);
	/* B5: 2^100. */
	LM_CHECK(compare(SUB_EQL, big_at(OPS + 010, false, 4, two100),
	    flo_at(OPS, 010000000000u, 02145)) == T_WORD);
	/* Negative floats order by exponent the other way. */
	LM_CHECK(compare(SUB_GRP, sfl(0100500000u), fix(-2)) == T_WORD);
	LM_CHECK(compare(SUB_GRP, fix(-2), sfl(0100500000u)) == NIL_WORD);
}

LM_TEST(numbers_internal_comparisons_pop_both)
{
	const lm_q_t args[] = {fix(2), sfl(0100700000u)};

	setup();
	LM_CHECK(misc_run(M_GREATER, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == T_WORD && vm.state.sp == SP - 2);
	setup();
	LM_CHECK(misc_run(M_LESS, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == NIL_WORD);
	setup();
	LM_CHECK(misc_run(M_EQUAL, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == NIL_WORD);
}

/* ---- *MAX and *MIN ---- */

LM_TEST(numbers_max_and_min_of_integers_choose_an_operand)
{
	static const uint32_t big[] = {0, 1};
	lm_q_t args[2];

	setup();
	args[0] = lm_q_make(0, LM_DTP_CHARACTER, 0101);
	args[1] = big_at(OPS, false, 2, big);
	LM_CHECK(misc_run(M_MAX, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(OPS) && vm.state.sp == SP - 2);
	LM_CHECK(misc_run(M_MIN, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == fix(0101) && free_pointer(055) == 0);
}

LM_TEST(numbers_max_and_min_with_a_float_pack_the_chosen_value)
{
	lm_q_t args[2] = {fix(2), sfl(0100700000u)};

	setup();
	/* MAX of 2 and 1.5s0: 2.0s0, pushed at a's slot and popped. */
	LM_CHECK(misc_run(M_MAX, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0101200000u)) &&
	    vm.state.sp == SP - 2 && peek(SP - 1) == next(sfl(0101200000u)));
	LM_CHECK(misc_run(M_MIN, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0100700000u)));
	/* MIN of 1 and a flonum 1.5: 1.0, a new flonum (F1). */
	args[0] = fix(1);
	args[1] = flo_at(OPS, 014000000000u, 02001);
	LM_CHECK(misc_run(M_MIN, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM) && peek(NUM) == 031611000500u &&
	    peek(NUM + 1) == 021200000000u && free_pointer(055) == 2);
}

/* ---- 3.3, 3.4, 6.3: one-operand rows of a float ---- */

LM_TEST(numbers_f2_minus_and_abs_of_floats)
{
	setup();
	LM_CHECK(one(M_MINUS, sfl(0100700000u)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0100500000u)) &&
	    vm.state.sp == SP - 1 && peek(SP) == next(sfl(0100500000u)));
	LM_CHECK(one(M_ABS, sfl(0100500000u)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0100700000u)));
	/* -1.0 as a flonum: (20000000000, 2000). */
	LM_CHECK(one(M_MINUS, flo_at(OPS, 010000000000u, 02001)) ==
	    LM_STOP_BUDGET);
	flo_at(OPS + 010, 020000000000u, 02000);
	LM_CHECK(vm.state.t == ext(NUM) && peek(NUM) == peek(OPS + 010) &&
	    peek(NUM + 1) == peek(OPS + 011));
	/* ABS of a positive flonum still conses a copy. */
	LM_CHECK(one(M_ABS, flo_at(OPS, 010000000000u, 02001)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == ext(NUM + 2) && peek(NUM + 2) == peek(OPS));
}

LM_TEST(numbers_sign_predicates_of_floats)
{
	setup();
	LM_CHECK(one(M_ZEROP, sfl(0)) == LM_STOP_BUDGET && vm.state.t == T_WORD);
	LM_CHECK(one(M_MINUSP, sfl(0100500000u)) == LM_STOP_BUDGET &&
	    vm.state.t == T_WORD);
	LM_CHECK(one(M_PLUSP, flo_at(OPS, 010000000000u, 02001)) ==
	    LM_STOP_BUDGET && vm.state.t == T_WORD);
	/* A guest-made small flonum with exponent 0 is not zero (3.1). */
	LM_CHECK(one(M_ZEROP, sfl(4)) == LM_STOP_BUDGET &&
	    vm.state.t == NIL_WORD);
	LM_CHECK(free_pointer(055) == 0);
}

LM_TEST(numbers_float_pack_traps)
{
	/* MINUS of -1.0 * 2^1023: (2^30, 4000) overflows the flonum. */
	setup();
	LM_CHECK(one(M_MINUS, flo_at(OPS, 020000000000u, 03777)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13514 FLOATING-EXPONENT-OVERFLOW FLO") &&
	    vm.state.sp == SP - 1 && free_pointer(055) == 0);
	/* A non-zero mantissa with exponent 0 underflows. */
	setup();
	LM_CHECK(one(M_MINUS, flo_at(OPS, 010000000000u, 0)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13530 FLOATING-EXPONENT-UNDERFLOW FLO"));
	/* With A-ZUNDERFLOW non-NIL it continues with zero. */
	setup();
	vm.a_memory[0106] = T_WORD;
	LM_CHECK(one(M_MINUS, flo_at(OPS, 010000000000u, 0)) == LM_STOP_BUDGET);
	LM_CHECK(peek(NUM) == 031610000000u && peek(NUM + 1) == 021200000000u);
	/* Small flonums: -1.0 * 2^127 negated is 2^127, exponent 400. */
	setup();
	LM_CHECK(one(M_MINUS, sfl(0177400000u)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13504 FLOATING-EXPONENT-OVERFLOW SFL") &&
	    vm.state.sp == SP && peek(SP) == next(sfl(0200000u)) &&
	    vm.state.t == next(sfl(0200000u)));
	/* 2^-128 (exponent 1, +1/2) negated reaches exponent 0. */
	setup();
	LM_CHECK(one(M_MINUS, sfl(0400000u | 0200000u)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("13501 FLOATING-EXPONENT-UNDERFLOW SFL") &&
	    vm.state.sp == SP && peek(SP) == next(sfl(0)));
	setup();
	vm.a_memory[0106] = T_WORD;
	LM_CHECK(one(M_MINUS, sfl(0400000u | 0200000u)) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0)) && vm.state.sp == SP - 1);
}

LM_TEST(numbers_f9_small_flonum_rounding_ties_to_even)
{
	/* MAX of a fixnum and a smaller small flonum packs the fixnum as a
	 * small flonum, rounding its 25 bits to 17. 2^17 + 1 (bit 13 of m
	 * set, bits 0-12 zero, bit 14 zero): a tie kept even. 2^17 + 3
	 * (bit 14 set): up. 2^18 - 1 rounds up to 2^18, carrying into the
	 * exponent (3.4 step 1). */
	lm_q_t args[2] = {fix((1 << 17) + 1), sfl(0)};

	setup();
	LM_CHECK(misc_run(M_MAX, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0111200000u)));
	args[0] = fix((1 << 17) + 3);
	LM_CHECK(misc_run(M_MAX, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0111200002u)));
	args[0] = fix((1 << 18) - 1);
	LM_CHECK(misc_run(M_MAX, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl(0111600000u)));
	/* 2^19 - 1: the rounded sum passes 2^31 (m = 7777770000 octal plus
	 * 2^13) and carries into the exponent too: 2^19, not -2^19. */
	args[0] = fix((1 << 19) - 1);
	LM_CHECK(misc_run(M_MAX, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(vm.state.t == next(sfl((0224u << 17) | 0200000u)));
}

/* ---- 6.4: a wrong-type b after a number-class a ---- */

LM_TEST(numbers_wrong_second_operand_entry_follows_the_first_kind)
{
	static const uint32_t big[] = {0, 1};

	setup();
	LM_CHECK(two(ND1, SUB_ADD, sfl(0100600000u), NIL_WORD) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("14420 ARGTYP NUMBER M-T 1 ARITH-SFL-ANY") &&
	    vm.state.sp == SP && vm.state.t == NIL_WORD);
	setup();
	LM_CHECK(two(ND2, SUB_LSP, flo_at(OPS, 014000000000u, 02001),
	    NIL_WORD) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("14515 ARGTYP NUMBER M-T 1 ARITH-FLO-ANY") &&
	    vm.state.sp == SP - 1 && vm.state.t == NIL_WORD &&
	    vm.state.stop.has_m1 && vm.state.stop.m1 == INT32_C(0x60000000));
	setup();
	LM_CHECK(two(ND1, SUB_SUB, big_at(OPS, false, 2, big), NIL_WORD) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("15062 ARGTYP NUMBER M-T 1") &&
	    vm.state.sp == SP - 1 && !vm.state.stop.has_m1);
}

/* ---- 11: stops ---- */

LM_TEST(numbers_halt_kind_and_call_out_stop_unchanged)
{
	setup();
	poke(OPS, lm_q_make(0, LM_DTP_HEADER, 0)); /* header type 0 */
	LM_CHECK(two(ND1, SUB_ADD, fix(1), ext(OPS)) == LM_STOP_HALT);
	LM_CHECK(stopped_unchanged(LM_STOP_HALT, "ILLOP"));
	setup();
	poke(OPS, lm_q_make(0, LM_DTP_HEADER,
	    LM_HEADER_TYPE_RATIONAL << LM_HEADER_TYPE_FIELD_POS));
	LM_CHECK(two(ND1, SUB_ADD, ext(OPS), NIL_WORD) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "S3.11"));
	LM_CHECK(vm.state.stop.noperands == 2);
}

LM_TEST(numbers_part_two_operations_stop_naming_s3_11)
{
	static const uint32_t big[] = {0, 1};

	setup();
	LM_CHECK(two(ND1, SUB_MUL, big_at(OPS, false, 2, big), fix(3)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "S3.11"));
	setup();
	LM_CHECK(two(ND1, SUB_DIV, fix(3), big_at(OPS, false, 2, big)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "S3.11"));
	setup();
	LM_CHECK(two(ND1, SUB_ADD, flo_at(OPS, 010000000000u, 02001), fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "S3.11"));
	setup();
	LM_CHECK(one(M_1PLUS, sfl(0100600000u)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "S3.11"));
}

LM_TEST(numbers_unsupported_bignums_stop_unchanged)
{
	static const uint32_t top0[] = {5, 0}, bit31[] = {0x80000000u, 1};

	setup();
	LM_CHECK(two(ND1, SUB_ADD, big_at(OPS, false, 2, top0), fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "bit 31"));
	setup();
	LM_CHECK(two(ND1, SUB_ADD, big_at(OPS, false, 2, bit31), fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "bit 31"));
	setup();
	LM_CHECK(two(ND1, SUB_ADD, big_at(OPS, false, 0, NULL), fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "length 0"));
	/* A comparison reads only what decides it: by sign, nothing read. */
	setup();
	LM_CHECK(compare(SUB_GRP, big_at(OPS, true, 2, top0), fix(1)) ==
	    NIL_WORD);
}

LM_TEST(numbers_a_sum_too_long_for_the_header_stops_before_the_cons)
{
	setup();
	poke(OPS, big_header(false, 0777777));
	LM_CHECK(two(ND1, SUB_ADD, ext(OPS), fix(1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_unchanged(LM_STOP_UNIMPLEMENTED, "longer"));
}

/* ---- 9.2: an extra-PDL purge rewrites the root in place ---- */

LM_TEST(numbers_purge_copies_the_bignum_root_out_of_the_extra_pdl)
{
	static const uint32_t big[] = {010000000000u}, sum[] = {010000000001u};

	setup();
	vm.a_memory[043] = fix(EXTRA);
	poke(LM_AREA_ORIGIN_REGION_FREE_POINTER + EXTRA, fix(045400));
	vm.state.scons_cache[0] = 0;
	/* The operand in the extra PDL, where the reset puts the result. */
	LM_CHECK(two(ND1, SUB_ADD, big_at(XPDL, false, 1, big), fix(1)) ==
	    LM_STOP_BUDGET);
	/* The operand was copied to the background area first ... */
	LM_CHECK(consed(04746455, false, 1, big));
	/* ... and the sum, consed over its old place, read the copy. */
	LM_CHECK(pushed(ext(XPDL)) && consed(XPDL, false, 1, sum));
	LM_CHECK(free_pointer(EXTRA) == 2);
}
