/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * EQUAL, EQUALP, PUSH-CDR-IF-CAR-EQUAL, %STRING-EQUAL and
 * INTERNAL-CHAR-EQUAL (docs/instruction-contract.md section 17). The
 * memory image is synthetic, with invented values; the tests named after
 * a worked example (17.12) check it.
 *
 * The frame is test_array.c's: ap = 5000, sp = 5010, t is FIX 1, NIL is
 * SYMBOL 400000 and T SYMBOL 400005, the running FEF at 200000 with its
 * code from PC 60. List cells are allocated from CELLS, arrays live at
 * ARRAYS and other objects at OTHER, a page each. The symbols' page,
 * SYMBOLS, is mapped so that a TRANSPORT read of a word pointing to one
 * finds its map entry. The case variable, A-memory word 69, holds NIL
 * unless a test sets it.
 */

#include <stddef.h>
#include <string.h>

#include "lm/a_memory.h"
#include "lm/address_layout.h"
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
/* The FEF word PUSH-CDR-IF-CAR-EQUAL's operand is fetched from. */
#define OPERAND   020u

#define CELLS   0300000u
#define ARRAYS  0300400u
#define OTHER   0301000u
#define SYMBOLS 0400000u

#define NIL_WORD   w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD     w(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)
#define SYM_A      w(0, LM_DTP_SYMBOL, 0400100u)
#define SYM_B      w(0, LM_DTP_SYMBOL, 0400200u)
#define SYM_C      w(0, LM_DTP_SYMBOL, 0400300u)
#define CASE_WORD  (LM_AVAR_ALPHABETIC_CASE_AFFECTS_STRING_COMPARISON - \
	LM_WINDOW_BASE)

enum { D_IGNORE, D_PDL };
enum { M_EQUAL = 221, M_EQUALP = 466, M_STRING_EQUAL = 270,
    M_CHAR_EQUAL = 268 };
enum { ND4_PUSH_CDR_IF_CAR_EQUAL = 5 };

static lm_t vm;
static lm_vaddr_t free_cell;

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
chr(uint32_t n)
{
	return w(0, LM_DTP_CHARACTER, n);
}

static lm_q_t
next(lm_q_t q)
{
	return lm_q_with_cdr_code(q, LM_CDR_NEXT);
}

static lm_q_t
arr(lm_vaddr_t at)
{
	return w(0, LM_DTP_ARRAY_POINTER, at);
}

static lm_q_t
header(unsigned type, unsigned rank, uint32_t bits, uint32_t len)
{
	return w(0, LM_DTP_ARRAY_HEADER,
	    ((uint32_t)type << LM_ARRAY_TYPE_FIELD_POS) |
	    ((uint32_t)rank << LM_ARRAY_NUMBER_DIMENSIONS_POS) | bits | len);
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

/* A CDR-NORMAL cell (car . cdr) from the cell area. */
static lm_q_t
cons(lm_q_t car, lm_q_t cdr)
{
	lm_vaddr_t at = free_cell;

	free_cell += 2;
	poke(at, lm_q_with_cdr_code(car, LM_CDR_NORMAL));
	poke(at + 1, cdr);
	return w(0, LM_DTP_LIST, at);
}

/* A fresh list nested `depth` deep in its cars around the atom z. */
static lm_q_t
nested(unsigned depth, lm_q_t z)
{
	return depth == 0 ? z : cons(nested(depth - 1, z), NIL_WORD);
}

/*
 * A one-dimensional string of `type` (ART-STRING or ART-FAT-STRING) at
 * `at` with no leader, holding the n codes of `codes`.
 */
static lm_q_t
string_at(lm_vaddr_t at, unsigned type, const uint32_t *codes, uint32_t n)
{
	unsigned bits = type == LM_ART_STRING ? 8u : 16u;
	unsigned per = 32u / bits;

	poke(at, header(type, 1, 0, n));
	for (uint32_t i = 0; i < (n + per - 1) / per; i++) {
		uint32_t word = 0;

		for (uint32_t j = 0; j < per && i * per + j < n; j++)
			word |= codes[i * per + j] << (j * bits);
		poke(at + 1 + i, word);
	}
	return arr(at);
}

/* An ART-STRING of the C string s at `at`. */
static lm_q_t
text_at(lm_vaddr_t at, const char *s)
{
	uint32_t codes[16];
	uint32_t n = (uint32_t)strlen(s);

	for (uint32_t i = 0; i < n; i++)
		codes[i] = (unsigned char)s[i];
	return string_at(at, LM_ART_STRING, codes, n);
}

static void
setup(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	LM_CHECK(test_pht_map((AP - 1) >> 8, 3, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(AP >> 8, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(FEF_AT >> 8, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(CELLS >> 8, 4, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(SYMBOLS >> 8, 0, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(ARRAYS >> 8, 5, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(OTHER >> 8, 6, LM_XLATE_READ_WRITE, 0));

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
	vm.a_memory[CASE_WORD] = NIL_WORD;
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);
	free_cell = CELLS;
}

/* The operand words, the last at sp, each with CDR-NEXT. */
static void
operands(const lm_q_t *args, size_t n)
{
	for (size_t i = 0; i < n; i++)
		poke(SP - (lm_vaddr_t)(n - 1 - i), next(args[i]));
}

static lm_run_t
run1(uint16_t first)
{
	poke(FEF_AT + CODE_PC / 2, first);
	return lm_run(&vm, 1);
}

static uint16_t
misc(unsigned number, unsigned dest)
{
	return (uint16_t)((dest << 14) | ((number >> 9) << 13) | (13u << 9) |
	    (number & 0777u));
}

static lm_run_t
run_misc(unsigned number, unsigned dest, const lm_q_t *args, size_t n)
{
	operands(args, n);
	return run1(misc(number, dest));
}

/* A two-argument comparison with D-PDL: first, then second at sp. */
static lm_run_t
compare(unsigned number, lm_q_t first, lm_q_t second)
{
	const lm_q_t args[] = {first, second};

	return run_misc(number, D_PDL, args, 2);
}

static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET;
}

/* A two-argument comparison with D-PDL completed with `result`. */
static bool
pushed(lm_q_t result)
{
	return completed() && vm.state.sp == SP - 1 &&
	    vm.state.t == result && peek(SP - 1) == next(result);
}

static bool
trapped(const char *name)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == LM_STOP_UNIMPLEMENTED && same(s->trap, name) &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1;
}

/* A stop (no trap) whose report mentions `text`. */
static bool
stopped(lm_run_t reason, const char *text)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && s->trap == NULL && s->what != NULL &&
	    strstr(s->what, text) != NULL && vm.state.icount == 0;
}

/* A trap inside the routine, reported as a stop naming its token list. */
static bool
token_stop(const char *trap, const char *token)
{
	return trapped(trap) && strstr(vm.state.stop.what, token) != NULL &&
	    strstr(vm.state.stop.what, "S3.7") != NULL;
}

/* 17.12: EQUAL of two fixnums, and of a fixnum and a character. */
LM_TEST(equal_compares_fixnums_and_characters_as_the_worked_example)
{
	setup();
	LM_CHECK(compare(M_EQUAL, fix(5), fix(5)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, fix(5), fix(6)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	LM_CHECK(compare(M_EQUALP, fix(5), fix(6)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, fix(065), chr(0101)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
}

/* C1 compares typed pointers: the CDR codes of the arguments are ignored. */
LM_TEST(equal_c1_ignores_the_cdr_code)
{
	const lm_q_t args[] = {w(LM_CDR_NIL, LM_DTP_SYMBOL, 0400100u), SYM_A};

	setup();
	LM_CHECK(run_misc(M_EQUAL, D_IGNORE, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 2 && vm.state.t == T_WORD);
}

/* 17.12: EQUAL of (A B) and a copy, with the net stack effect. */
LM_TEST(equal_of_a_list_and_its_copy_as_the_worked_example)
{
	lm_q_t x, y;

	setup();
	x = cons(SYM_A, cons(SYM_B, NIL_WORD));
	y = cons(SYM_A, cons(SYM_B, NIL_WORD));
	LM_CHECK(compare(M_EQUAL, x, y) == LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	/*
	 * The last pending pair, of the (B) cells, is above sp: its y, from
	 * the first argument, at SP. (B) is the cell cons made first.
	 */
	LM_CHECK(peek(SP) == x - 2);
}

/* C8: a car that differs drops the pair; a cdr that differs gives NIL. */
LM_TEST(equal_of_lists_that_differ_is_nil)
{
	setup();
	LM_CHECK(compare(M_EQUAL, cons(SYM_A, cons(SYM_B, NIL_WORD)),
	    cons(SYM_A, cons(SYM_C, NIL_WORD))) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, cons(SYM_A, NIL_WORD), cons(SYM_A, SYM_B)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, cons(SYM_A, NIL_WORD), SYM_A) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
}

/*
 * 17.3, 17.12: with D-PDL (d0 = 1) the cars of a list nested 9 deep are
 * compared without a guest call; nested 10 deep, the call comes at level
 * 9 with 10 pairs pushed, the first being x (the second argument) then y.
 */
LM_TEST(equal_calls_the_guest_at_depth_10_with_d_pdl)
{
	lm_q_t x, y;

	setup();
	LM_CHECK(compare(M_EQUAL, nested(9, SYM_A), nested(9, SYM_A)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));

	setup();
	y = nested(10, SYM_A);
	x = nested(10, SYM_A);
	LM_CHECK(compare(M_EQUAL, y, x) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "17.7"));
	LM_CHECK(strstr(vm.state.stop.what, "SVC-EQUAL") != NULL);
	LM_CHECK(vm.state.sp == SP - 2 + 20);
	LM_CHECK(peek(SP - 1) == x && peek(SP) == y);
	/* Level 1's x is the car of level 0's y. */
	LM_CHECK(peek(SP + 1) == lm_q_with_cdr_code(peek(lm_q_pointer(y)), 0));
}

/* 17.3: with D-IGNORE (d0 = 0) the routine nests one level further. */
LM_TEST(equal_calls_the_guest_at_depth_10_with_d_ignore)
{
	setup();
	{
		const lm_q_t args[] = {nested(10, SYM_A), nested(10, SYM_A)};

		LM_CHECK(run_misc(M_EQUAL, D_IGNORE, args, 2) == LM_STOP_BUDGET);
		LM_CHECK(completed() && vm.state.sp == SP - 2 &&
		    vm.state.t == T_WORD);
	}
	setup();
	{
		const lm_q_t args[] = {nested(11, SYM_A), nested(11, SYM_A)};

		LM_CHECK(run_misc(M_EQUALP, D_IGNORE, args, 2) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "SVC-EQUALP"));
		LM_CHECK(vm.state.sp == SP - 2 + 22);
	}
}

/* 17.12: EQUALP of characters ignores font, bucky bits and case. */
LM_TEST(equalp_of_characters_as_the_worked_example)
{
	setup();
	LM_CHECK(compare(M_EQUALP, chr(0101), chr(0141)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	setup();
	LM_CHECK(compare(M_EQUALP, chr(0101), chr(01141)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, chr(0101), chr(0141)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	/* Codes 40 apart that are not letters differ. */
	setup();
	LM_CHECK(compare(M_EQUALP, chr(0133), chr(0173)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
}

/* C2 step 1: a number that is not a fixnum needs the generic = (S3.11). */
LM_TEST(equalp_of_a_flonum_stops_naming_s3_11)
{
	setup();
	LM_CHECK(compare(M_EQUALP, fix(1), w(0, LM_DTP_SMALL_FLONUM, 1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "S3.11"));
	/* EQUAL of the same pair is NIL by the types (C3). */
	setup();
	LM_CHECK(compare(M_EQUAL, fix(1), w(0, LM_DTP_SMALL_FLONUM, 1)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
}

/* C2 step 1: the number-halt types halt; only x's type decides whether y's is tested. */
LM_TEST(equalp_halts_on_the_number_halt_types)
{
	setup();
	LM_CHECK(compare(M_EQUALP, SYM_A, w(0, LM_DTP_TRAP, 1)) == LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT, "17."));
	setup();
	LM_CHECK(compare(M_EQUALP, w(0, LM_DTP_GC_FORWARD, 1), fix(1)) ==
	    LM_STOP_HALT);
	setup();
	LM_CHECK(compare(M_EQUALP, w(0, LM_DTP_GC_FORWARD, 1), SYM_A) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
}

/* C4: two distinct words of an atom-halt type halt. */
LM_TEST(equal_halts_on_the_atom_halt_types)
{
	setup();
	LM_CHECK(compare(M_EQUAL, w(0, LM_DTP_FREE, 1), w(0, LM_DTP_FREE, 2)) ==
	    LM_STOP_HALT);
	LM_CHECK(stopped(LM_STOP_HALT, "17."));
	/* C1 comes first: the same word of a halt type is T. */
	setup();
	LM_CHECK(compare(M_EQUAL, w(0, LM_DTP_FREE, 1), w(0, LM_DTP_FREE, 1)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	setup();
	LM_CHECK(compare(M_EQUALP, w(0, LM_DTP_TRAP, 1), w(0, LM_DTP_TRAP, 1)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, w(0, LM_DTP_LOCATIVE, 1),
	    w(0, LM_DTP_LOCATIVE, 2)) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
}

/* C5: extended numbers of different header types are not EQUAL. */
LM_TEST(equal_of_extended_numbers_by_their_header_types)
{
	const lm_q_t x = w(0, LM_DTP_EXTENDED_NUMBER, OTHER);
	const lm_q_t y = w(0, LM_DTP_EXTENDED_NUMBER, OTHER + 4);

	setup();
	poke(OTHER, w(0, LM_DTP_HEADER, 1u << LM_HEADER_TYPE_FIELD_POS));
	poke(OTHER + 4, w(0, LM_DTP_HEADER, 2u << LM_HEADER_TYPE_FIELD_POS));
	LM_CHECK(compare(M_EQUAL, x, y) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	poke(OTHER, w(0, LM_DTP_HEADER, 1u << LM_HEADER_TYPE_FIELD_POS));
	poke(OTHER + 4, w(0, LM_DTP_HEADER, 1u << LM_HEADER_TYPE_FIELD_POS));
	LM_CHECK(compare(M_EQUAL, x, y) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "S3.11"));
	/* A TRANS-TRAP in a header read has no restart (17.4). */
	setup();
	poke(OTHER, w(0, LM_DTP_HEADER, 1u << LM_HEADER_TYPE_FIELD_POS));
	poke(OTHER + 4, w(0, LM_DTP_NULL, OTHER + 4));
	LM_CHECK(compare(M_EQUAL, x, y) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "17.4"));
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.stop.has_mem);
	LM_CHECK(vm.state.stop.address == OTHER + 4);
	/* EQUALP of the same type reaches C2's generic = (S3.11). */
	setup();
	poke(OTHER, w(0, LM_DTP_HEADER, 1u << LM_HEADER_TYPE_FIELD_POS));
	poke(OTHER + 4, w(0, LM_DTP_HEADER, 2u << LM_HEADER_TYPE_FIELD_POS));
	LM_CHECK(compare(M_EQUALP, x, y) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "C2"));
}

/* 17.12: strings and case. */
LM_TEST(equal_of_strings_and_case_as_the_worked_example)
{
	setup();
	LM_CHECK(compare(M_EQUAL, text_at(ARRAYS, "abc"),
	    text_at(ARRAYS + 010, "ABC")) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	LM_CHECK(compare(M_EQUALP, text_at(ARRAYS, "abc"),
	    text_at(ARRAYS + 010, "ABC")) == LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	/* EQUALP with the case variable not NIL: case matters. */
	setup();
	vm.a_memory[CASE_WORD] = T_WORD;
	LM_CHECK(compare(M_EQUALP, text_at(ARRAYS, "abc"),
	    text_at(ARRAYS + 010, "ABC")) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, text_at(ARRAYS, "abc"),
	    text_at(ARRAYS + 010, "abc")) == LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
	setup();
	LM_CHECK(compare(M_EQUAL, text_at(ARRAYS, "abc"),
	    text_at(ARRAYS + 010, "abcd")) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
}

/*
 * C6 and 17.6 step 4: a displaced string's characters are at its
 * displacement, its length the displaced length.
 */
LM_TEST(equal_of_a_displaced_string)
{
	setup();
	text_at(ARRAYS + 040, "zzabc");
	poke(ARRAYS + 020, header(LM_ART_STRING, 1, LM_ARRAY_DISPLACED_BIT_MASK,
	    0));
	poke(ARRAYS + 021, fix(ARRAYS + 041));
	poke(ARRAYS + 022, fix(2));
	LM_CHECK(compare(M_EQUAL, arr(ARRAYS + 020), text_at(ARRAYS, "zz")) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
}

/* 17.6 notes: fat strings in EQUAL compare all 16 bits, in EQUALP bits 0-7. */
LM_TEST(equal_of_fat_strings_compares_the_font)
{
	const uint32_t plain[] = {0141, 0142};
	const uint32_t font[] = {0141, 01142};

	setup();
	LM_CHECK(compare(M_EQUAL, string_at(ARRAYS, LM_ART_FAT_STRING, plain, 2),
	    string_at(ARRAYS + 010, LM_ART_FAT_STRING, font, 2)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	LM_CHECK(compare(M_EQUALP, string_at(ARRAYS, LM_ART_FAT_STRING, plain, 2),
	    string_at(ARRAYS + 010, LM_ART_FAT_STRING, font, 2)) ==
	    LM_STOP_BUDGET);
	LM_CHECK(pushed(T_WORD));
}

/* C6: arrays other than two strings. */
LM_TEST(equal_of_other_arrays)
{
	const lm_q_t q1 = arr(ARRAYS), q2 = arr(ARRAYS + 010);

	/* Ranks that differ: NIL. */
	setup();
	poke(ARRAYS, header(LM_ART_Q, 1, 0, 2));
	poke(ARRAYS + 010, header(LM_ART_Q, 2, 0, 2));
	LM_CHECK(compare(M_EQUALP, q1, q2) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	/* Two ART-Q vectors: NIL in EQUAL, EQUALP-ARRAY in EQUALP. */
	setup();
	poke(ARRAYS, header(LM_ART_Q, 1, 0, 2));
	poke(ARRAYS + 010, header(LM_ART_Q, 1, 0, 2));
	LM_CHECK(compare(M_EQUAL, q1, q2) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	setup();
	poke(ARRAYS, header(LM_ART_Q, 1, 0, 2));
	poke(ARRAYS + 010, header(LM_ART_Q, 1, 0, 2));
	LM_CHECK(compare(M_EQUALP, q1, q2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "SVC-EQUALP-ARRAY"));
	/* Two bit vectors go to EQUALP-ARRAY in EQUAL too. */
	setup();
	poke(ARRAYS, header(LM_ART_1B, 1, 0, 2));
	poke(ARRAYS + 010, header(LM_ART_1B, 1, 0, 2));
	LM_CHECK(compare(M_EQUAL, q1, q2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "SVC-EQUALP-ARRAY"));
	/* A string and an ART-Q vector: NIL in EQUAL. */
	setup();
	text_at(ARRAYS, "ab");
	poke(ARRAYS + 010, header(LM_ART_Q, 1, 0, 2));
	LM_CHECK(compare(M_EQUAL, q1, q2) == LM_STOP_BUDGET);
	LM_CHECK(pushed(NIL_WORD));
	/* A header read that transport-traps stops (17.4). */
	setup();
	poke(ARRAYS, w(0, LM_DTP_NULL, ARRAYS));
	LM_CHECK(compare(M_EQUAL, q1, q2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "17.4"));
}

/* 17.10: a trap in a CAR or CDR step inside the routine names its token. */
LM_TEST(equal_traps_in_its_steps_stop_naming_the_token_list)
{
	const lm_q_t null = w(0, LM_DTP_NULL, CELLS + 0100);

	/* The CAR step on x, the second argument. */
	setup();
	LM_CHECK(compare(M_EQUAL, cons(SYM_A, NIL_WORD), cons(null, NIL_WORD)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(token_stop("TRANS-TRAP", "6461"));
	/* The CAR step on y. */
	setup();
	LM_CHECK(compare(M_EQUAL, cons(null, NIL_WORD), cons(SYM_A, NIL_WORD)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(token_stop("TRANS-TRAP", "6464"));
	/* The CDR step on p, the pair's y (the first argument). */
	setup();
	LM_CHECK(compare(M_EQUAL, cons(SYM_A, null), cons(SYM_A, NIL_WORD)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(token_stop("TRANS-TRAP", "6471"));
	/* The CDR step on q, the pair's x. */
	setup();
	LM_CHECK(compare(M_EQUAL, cons(SYM_A, NIL_WORD), cons(SYM_A, null)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(token_stop("TRANS-TRAP", "6474"));
}

/* 17.4 Bounds: two circular lists stop after 2^24 cdr steps in one level. */
LM_TEST(equal_of_circular_lists_stops_after_2_24_cdr_steps)
{
	lm_q_t x, y;

	setup();
	poke(CELLS, lm_q_with_cdr_code(SYM_A, LM_CDR_NORMAL));
	poke(CELLS + 1, w(0, LM_DTP_LIST, CELLS));
	poke(CELLS + 2, lm_q_with_cdr_code(SYM_A, LM_CDR_NORMAL));
	poke(CELLS + 3, w(0, LM_DTP_LIST, CELLS + 2));
	x = w(0, LM_DTP_LIST, CELLS);
	y = w(0, LM_DTP_LIST, CELLS + 2);
	LM_CHECK(compare(M_EQUAL, y, x) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "2^24"));
	LM_CHECK(vm.state.stop.address == x);
}

/* 17.5: INTERNAL-CHAR-EQUAL ignores font and bucky bits and case. */
LM_TEST(internal_char_equal_compares_bits_0_7_ignoring_case)
{
	const struct {
		lm_q_t ch1, ch2, result;
	} cases[] = {
		{fix(0141), fix(0101), T_WORD},
		{chr(01141), fix(0101), T_WORD},
		{fix(0101), chr(0377101), T_WORD},
		{fix(0141), fix(0142), NIL_WORD},
		{fix(0133), fix(0173), NIL_WORD},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		setup();
		LM_CHECK(compare(M_CHAR_EQUAL, cases[i].ch1, cases[i].ch2) ==
		    LM_STOP_BUDGET);
		LM_CHECK(pushed(cases[i].result));
	}
}

/* 17.5: the two argument traps, ch2 popped into t as the whole word. */
LM_TEST(internal_char_equal_traps_on_a_non_fixnum)
{
	setup();
	LM_CHECK(compare(M_CHAR_EQUAL, SYM_A, fix(0101)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12654 ARGTYP FIXNUM PP 0 FIXGET"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == next(fix(0101)));
	setup();
	LM_CHECK(compare(M_CHAR_EQUAL, fix(0101), SYM_A) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12656 ARGTYP FIXNUM M-T 1 FIXGET0"));
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == next(SYM_A));
}

/* %STRING-EQUAL with D-PDL on string1, index1, string2, index2, count. */
static lm_run_t
string_equal(lm_q_t s1, uint32_t i1, lm_q_t s2, uint32_t i2, lm_q_t count)
{
	const lm_q_t args[] = {s1, fix(i1), s2, fix(i2), count};

	return run_misc(M_STRING_EQUAL, D_PDL, args, 5);
}

/* %STRING-EQUAL's result with D-PDL: five popped, one pushed. */
static bool
string_result(lm_q_t result)
{
	return completed() && vm.state.sp == SP - 4 && vm.state.t == result &&
	    peek(SP - 4) == next(result);
}

/* 17.6: substrings, counts and the case variable. */
LM_TEST(string_equal_compares_substrings_by_the_case_variable)
{
	setup();
	LM_CHECK(string_equal(text_at(ARRAYS, "xabc"), 1,
	    text_at(ARRAYS + 010, "ABC"), 0, fix(3)) == LM_STOP_BUDGET);
	LM_CHECK(string_result(T_WORD));
	setup();
	vm.a_memory[CASE_WORD] = T_WORD;
	LM_CHECK(string_equal(text_at(ARRAYS, "xabc"), 1,
	    text_at(ARRAYS + 010, "ABC"), 0, fix(3)) == LM_STOP_BUDGET);
	LM_CHECK(string_result(NIL_WORD));
	/* Count NIL: the remaining lengths must agree. */
	setup();
	LM_CHECK(string_equal(text_at(ARRAYS, "xabc"), 1,
	    text_at(ARRAYS + 010, "abcd"), 0, NIL_WORD) == LM_STOP_BUDGET);
	LM_CHECK(string_result(NIL_WORD));
	setup();
	LM_CHECK(string_equal(text_at(ARRAYS, "xabc"), 1,
	    text_at(ARRAYS + 010, "abc"), 0, NIL_WORD) == LM_STOP_BUDGET);
	LM_CHECK(string_result(T_WORD));
	/* A count past either remainder: NIL; a count of 0: T. */
	setup();
	LM_CHECK(string_equal(text_at(ARRAYS, "abcd"), 0,
	    text_at(ARRAYS + 010, "abc"), 0, fix(4)) == LM_STOP_BUDGET);
	LM_CHECK(string_result(NIL_WORD));
	setup();
	LM_CHECK(string_equal(text_at(ARRAYS, "abcd"), 0,
	    text_at(ARRAYS + 010, "xyz"), 0, fix(0)) == LM_STOP_BUDGET);
	LM_CHECK(string_result(T_WORD));
}

/* 17.6 step 3: the active length is the fill pointer when there is one. */
LM_TEST(string_equal_takes_the_fill_pointer)
{
	setup();
	text_at(ARRAYS + 2, "abcd");
	poke(ARRAYS + 2, header(LM_ART_STRING, 1, LM_ARRAY_LEADER_BIT_MASK, 4));
	poke(ARRAYS + 1, fix(1));
	poke(ARRAYS, fix(2));
	LM_CHECK(string_equal(arr(ARRAYS + 2), 0, text_at(ARRAYS + 010, "ab"), 0,
	    NIL_WORD) == LM_STOP_BUDGET);
	LM_CHECK(string_result(T_WORD));
}

/* 17.6: the argument and rank traps, each after the pops before it. */
LM_TEST(string_equal_traps_on_its_arguments)
{
	const lm_q_t ok = arr(ARRAYS);

	setup();
	text_at(ARRAYS, "ab");
	{
		const lm_q_t args[] = {ok, fix(0), ok, SYM_A, fix(1)};

		LM_CHECK(run_misc(M_STRING_EQUAL, D_PDL, args, 5) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped("17463 ARGTYP FIXNUM PP 3 XSTRING-EQUAL"));
		LM_CHECK(vm.state.sp == SP - 1);
	}
	setup();
	text_at(ARRAYS, "ab");
	{
		const lm_q_t args[] = {ok, SYM_A, ok, fix(0), fix(1)};

		LM_CHECK(run_misc(M_STRING_EQUAL, D_PDL, args, 5) ==
		    LM_STOP_UNIMPLEMENTED);
		LM_CHECK(trapped("17474 ARGTYP FIXNUM PP 1"));
		LM_CHECK(vm.state.sp == SP - 3);
	}
	setup();
	text_at(ARRAYS, "ab");
	LM_CHECK(string_equal(ok, 0, ok, 0, SYM_A) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("17503 ARGTYP FIXNUM M-J 4") && vm.state.sp == SP - 5);
	setup();
	text_at(ARRAYS, "ab");
	poke(ARRAYS + 010, header(LM_ART_STRING, 2, 0, 2));
	LM_CHECK(string_equal(ok, 0, arr(ARRAYS + 010), 0, fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("17466 ARRAY-NUMBER-DIMENSIONS M-D 1 M-A"));
	LM_CHECK(vm.state.sp == SP - 3);
	setup();
	text_at(ARRAYS, "ab");
	poke(ARRAYS + 010, header(LM_ART_STRING, 2, 0, 2));
	LM_CHECK(string_equal(arr(ARRAYS + 010), 0, ok, 0, fix(1)) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("17477 ARRAY-NUMBER-DIMENSIONS M-D 1 M-A"));
	LM_CHECK(vm.state.sp == SP - 5);
	setup();
	text_at(ARRAYS, "ab");
	LM_CHECK(string_equal(ok, 0, SYM_A, 0, fix(1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10767 ARGTYP ARRAY M-A NIL GAHDR"));
	LM_CHECK(vm.state.sp == SP - 3);
}

/* 17.6 notes, 13.9: a Q element that transport-traps stops as at the start. */
LM_TEST(string_equal_stops_as_at_its_start_on_a_trapping_q_element)
{
	setup();
	poke(ARRAYS, header(LM_ART_Q, 1, 0, 1));
	poke(ARRAYS + 1, w(0, LM_DTP_NULL, ARRAYS));
	LM_CHECK(string_equal(arr(ARRAYS), 0, text_at(ARRAYS + 010, "a"), 0,
	    fix(1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped(LM_STOP_UNIMPLEMENTED, "17.6"));
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
}

/* PUSH-CDR-IF-CAR-EQUAL with its operand from the FEF word OPERAND. */
static lm_run_t
push_cdr_if_car_equal(lm_q_t list, lm_q_t operand)
{
	const lm_q_t args[] = {list};

	poke(FEF_AT + OPERAND, operand);
	operands(args, 1);
	return run1((uint16_t)((ND4_PUSH_CDR_IF_CAR_EQUAL << 13) | (14u << 9) |
	    OPERAND));
}

/* 17.12: PUSH-CDR-IF-CAR-EQUAL. */
LM_TEST(push_cdr_if_car_equal_as_the_worked_example)
{
	lm_q_t one_two = 0;

	setup();
	one_two = cons(fix(1), cons(fix(2), NIL_WORD));
	LM_CHECK(push_cdr_if_car_equal(cons(one_two, SYM_B),
	    cons(fix(1), cons(fix(2), NIL_WORD))) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == T_WORD && vm.state.sp == SP);
	LM_CHECK(peek(SP) == SYM_B);

	setup();
	LM_CHECK(push_cdr_if_car_equal(
	    cons(cons(fix(1), cons(fix(3), NIL_WORD)), SYM_B),
	    cons(fix(1), cons(fix(2), NIL_WORD))) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL_WORD && vm.state.sp == SP - 1);

	setup();
	LM_CHECK(push_cdr_if_car_equal(NIL_WORD, SYM_A) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.t == NIL_WORD && vm.state.sp == SP - 1);
}

/* 17.10: a trap in its CAR-and-CDR step names the token 635. */
LM_TEST(push_cdr_if_car_equal_trap_in_the_car_and_cdr_step)
{
	setup();
	LM_CHECK(push_cdr_if_car_equal(
	    cons(w(0, LM_DTP_NULL, CELLS + 0100), SYM_B), SYM_A) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(token_stop("TRANS-TRAP", "635"));
}

/* NIL and T come from the boot contract. */
LM_TEST(equal_without_t_and_nil_stops)
{
	setup();
	vm.nil_known = false;
	LM_CHECK(compare(M_EQUAL, fix(1), fix(1)) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.icount == 0 && vm.state.sp == SP);
}
