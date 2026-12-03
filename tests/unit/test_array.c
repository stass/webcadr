/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The one-dimensional array reads, the array leader, the instance slot
 * accessors and LENGTH of an array (docs/instruction-contract.md
 * 16.5 step 5 and 16.7-16.13). The memory image is synthetic, with
 * invented values; the tests named after a worked example (16.14) check
 * it.
 *
 * The frame is test_arith.c's: ap = 5000, sp = 5010, t is FIX 1, NIL is
 * SYMBOL 400000 and T SYMBOL 400005, the running FEF at 200000 with its
 * code from PC 60. An array's header is at ARR (page 1400), with its
 * leader below it; DATA (page 1401) holds a displaced array's data; an
 * instance's header is at INST (page 1402), its descriptor at DESC.
 * RO (page 1403) is mapped read-only.
 */

#include <stddef.h>
#include <string.h>

#include "lm/fef_layout.h"
#include "lm/interp.h"
#include "lm/objects_table.h"
#include "lm_test.h"
#include "test_pht.h"

#define FRAMES 8u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        05000u
#define SP        05010u

#define ARR  0300020u
#define DATA 0300400u
#define INST 0301000u
#define DESC 0301100u
#define RO   0301420u
#define RO_FRAME 0u

#define NIL_WORD   w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD     w(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)

enum { D_IGNORE, D_PDL };
enum { M_AR_1 = 330, M_CL_AR_1 = 528, M_LEADER = 280, M_SET_LEADER = 485,
    M_INSTANCE_REF = 336, M_SET_INSTANCE_REF = 486, M_LENGTH = 212 };
enum { R_AR_1, R_LEADER, R_INSTANCE_REF, R_CL_AR_1, R_SET_AR_1,
    R_SET_LEADER, R_SET_INSTANCE_REF };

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
instance(lm_vaddr_t at)
{
	return w(0, LM_DTP_INSTANCE, at);
}

/* An array header: type, rank, the other bits, the short length. */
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

static void
setup(void)
{
	LM_CHECK(lm_mem_init(FRAMES) == LM_MEM_OK);
	LM_CHECK(test_pht_declare(FRAMES - 1));
	LM_CHECK(test_pht_map((AP - 1) >> 8, 3, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(AP >> 8, 1, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(FEF_AT >> 8, 2, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(ARR >> 8, 4, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(DATA >> 8, 5, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(INST >> 8, 6, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(RO >> 8, RO_FRAME, LM_XLATE_READ_ONLY, 0));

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
		.special_pdl_origin = 1, .special_pdl_limit = 1,
		.localp_known = true, .nil_known = true, .nil = NIL_WORD,
		.true_known = true, .true_value = T_WORD, .band = "LOD9",
	};
}

/* The operand words, the last at sp. */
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

static uint16_t
arefi(unsigned reg, unsigned dest, unsigned k)
{
	return (uint16_t)((dest << 14) | (16u << 9) | (reg << 6) | k);
}

static lm_run_t
run_misc(unsigned number, unsigned dest, const lm_q_t *args, size_t n)
{
	operands(args, n);
	return run1(misc(number, dest));
}

static lm_run_t
run_arefi(unsigned reg, unsigned dest, unsigned k, const lm_q_t *args,
    size_t n)
{
	operands(args, n);
	return run1(arefi(reg, dest, k));
}

static bool
completed(void)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET;
}

static bool
trapped(const char *name)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == LM_STOP_UNIMPLEMENTED && same(s->trap, name) &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1;
}

/* A stop of 16.13: no trap, sp and t as at the start. */
static bool
stopped_at_start(lm_run_t reason)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == reason && s->trap == NULL && s->what != NULL &&
	    strstr(s->what, "16.") != NULL && vm.state.icount == 0 &&
	    vm.state.sp == SP && vm.state.t == T_AT_START;
}

/* MISC AR-1 (or COMMON-LISP-AR-1) of the array at ARR, D-IGNORE. */
static lm_run_t
misc_ar(unsigned number, uint32_t q)
{
	const lm_q_t args[] = {arr(ARR), fix(q)};

	return run_misc(number, D_IGNORE, args, 2);
}

/*
 * 16.14: AREFI-NEW AR-1 (11) D-PDL on an ART-Q array of length 12. The
 * element keeps its CDR code only in the push.
 */
LM_TEST(array_arefi_ar_1_reads_an_art_q_element_as_the_worked_example)
{
	const lm_q_t args[] = {arr(ARR)};

	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 12));
	poke(ARR + 10, w(3, LM_DTP_SYMBOL, DATA + 0123));
	LM_CHECK(run_arefi(R_AR_1, D_PDL, 9, args, 1) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP);
	LM_CHECK(peek(SP) == w(3, LM_DTP_SYMBOL, DATA + 0123));
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, DATA + 0123));
}

/* 16.14: a string read as characters by COMMON-LISP-AR-1, as FIX by AR-1. */
LM_TEST(array_common_lisp_ar_1_reads_a_string_as_characters)
{
	setup();
	poke(ARR, header(LM_ART_STRING, 1, 0, 5));
	poke(ARR + 1, 0x00636261u);
	LM_CHECK(misc_ar(M_CL_AR_1, 2) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.sp == SP - 2);
	LM_CHECK(vm.state.t == w(0, LM_DTP_CHARACTER, 0x63));

	setup();
	poke(ARR, header(LM_ART_STRING, 1, 0, 5));
	poke(ARR + 1, 0x00636261u);
	LM_CHECK(misc_ar(M_AR_1, 2) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == fix(0x63));

	setup();
	poke(ARR, header(LM_ART_STRING, 1, 0, 5));
	poke(ARR + 2, 0x00000065u);
	{
		const lm_q_t a[] = {arr(ARR)};

		LM_CHECK(run_arefi(R_CL_AR_1, D_IGNORE, 4, a, 1) == LM_STOP_BUDGET);
	}
	LM_CHECK(completed() && vm.state.t == w(0, LM_DTP_CHARACTER, 0x65));
}

/* 16.8: each byte type, its element in the low bits first. */
LM_TEST(array_ar_1_reads_each_byte_type_by_its_width)
{
	static const struct {
		unsigned type, number;
		uint32_t q, word;
		lm_q_t   expect;
	} cases[] = {
		{LM_ART_1B, M_AR_1, 34, 0x00000004u, 1},
		{LM_ART_1B, M_AR_1, 35, 0x00000004u, 0},
		{LM_ART_1B, M_AR_1, 2, 0x00000004u, 1},
		{LM_ART_2B, M_AR_1, 2, 0x00000030u, 3},
		{LM_ART_4B, M_AR_1, 2, 0x00000500u, 5},
		{LM_ART_8B, M_AR_1, 2, 0x00AB0000u, 0xAB},
		{LM_ART_16B, M_AR_1, 1, 0x12345678u, 0x1234},
		{LM_ART_FAT_STRING, M_CL_AR_1, 1, 0x12345678u, 0x1234},
		{LM_ART_HALF_FIX, M_AR_1, 1, 0x80010000u, 0x1FF8001u},
		{LM_ART_HALF_FIX, M_AR_1, 0, 0x80017FFFu, 0x7FFF},
		{LM_ART_32B, M_AR_1, 0, 0xFFFFFFFFu, 0x1FFFFFFu},
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		setup();
		poke(ARR, header(cases[i].type, 1, 0, 100));
		unsigned bits = lm_array_bits_per_element[cases[i].type];
		uint32_t at = cases[i].type == LM_ART_32B ? cases[i].q :
		    cases[i].q / (32u / bits);

		poke(ARR + 1 + at, cases[i].word);
		poke(ARR + 2 - at, ~cases[i].word);
		LM_CHECK(misc_ar(cases[i].number, cases[i].q) == LM_STOP_BUDGET);
		LM_CHECK(completed() && vm.state.t == fix(cases[i].expect));
	}
}

/* 16.7 step 3: the long length is in the word after the header. */
LM_TEST(array_ar_1_takes_a_long_length_from_the_next_word)
{
	setup();
	poke(ARR, header(LM_ART_Q, 1, LM_ARRAY_LONG_LENGTH_FLAG_MASK, 0));
	poke(ARR + 1, fix(5));
	poke(ARR + 2 + 4, w(0, LM_DTP_SYMBOL, DATA + 0444));
	LM_CHECK(misc_ar(M_AR_1, 4) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, DATA + 0444));

	setup();
	poke(ARR, header(LM_ART_Q, 1, LM_ARRAY_LONG_LENGTH_FLAG_MASK, 0));
	poke(ARR + 1, fix(5));
	LM_CHECK(misc_ar(M_AR_1, 5) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10277 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A"));
}

/* 16.7: a displaced array's data is where its displacement word points. */
LM_TEST(array_ar_1_reads_a_displaced_array_at_its_displacement)
{
	setup();
	poke(ARR, header(LM_ART_8B, 1, LM_ARRAY_DISPLACED_BIT_MASK, 0));
	poke(ARR + 1, fix(DATA));
	poke(ARR + 2, fix(8));
	poke(DATA + 1, 0x44332211u);
	LM_CHECK(misc_ar(M_AR_1, 6) == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == fix(0x33));

	setup();
	poke(ARR, header(LM_ART_8B, 1, LM_ARRAY_DISPLACED_BIT_MASK, 0));
	poke(ARR + 1, fix(DATA));
	poke(ARR + 2, fix(8));
	LM_CHECK(misc_ar(M_AR_1, 8) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10277 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A"));
}

/* 16.13: an indirect array stops with the state as at the start. */
LM_TEST(array_ar_1_stops_on_an_indirect_array)
{
	setup();
	poke(ARR, header(LM_ART_8B, 1, LM_ARRAY_DISPLACED_BIT_MASK, 0));
	poke(ARR + 1, arr(DATA));
	poke(ARR + 2, fix(8));
	LM_CHECK(misc_ar(M_AR_1, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED));
}

/* 16.9 step 1: a non-fixnum index traps with nothing popped. */
LM_TEST(array_misc_ar_1_traps_on_a_non_fixnum_index_with_nothing_popped)
{
	const lm_q_t args[] = {arr(ARR), w(0, LM_DTP_SYMBOL, 0)};

	setup();
	LM_CHECK(run_misc(M_AR_1, D_IGNORE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10275 ARGTYP FIXNUM PP 1 XAR-1") && vm.state.sp == SP);

	setup();
	LM_CHECK(run_misc(M_CL_AR_1, D_IGNORE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10303 ARGTYP FIXNUM PP 1 XCOMMON-LISP-AR-1"));

	/* A character passes TRAP-UNLESS-FIXNUM. */
	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 3));
	poke(ARR + 2, fix(42));
	{
		const lm_q_t ch[] = {arr(ARR), w(0, LM_DTP_CHARACTER, 1)};

		LM_CHECK(run_misc(M_AR_1, D_IGNORE, ch, 2) == LM_STOP_BUDGET);
		LM_CHECK(vm.state.t == fix(42));
	}
}

/* 16.7 steps 1 and 3: a non-array, a non-header and rank 2 trap. */
LM_TEST(array_ar_1_traps_on_a_non_array_a_non_header_and_another_rank)
{
	const lm_q_t args[] = {fix(3), fix(0)};

	setup();
	LM_CHECK(run_misc(M_AR_1, D_IGNORE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10456 ARGTYP ARRAY M-A 0 FALL-THROUGH AREF"));
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == T_AT_START);

	setup();
	poke(ARR, fix(0));
	LM_CHECK(misc_ar(M_AR_1, 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10471 DATA-TYPE-SCREWUP ARRAY"));

	setup();
	poke(ARR, header(LM_ART_Q, 2, 0, 4));
	LM_CHECK(misc_ar(M_AR_1, 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10473 ARRAY-NUMBER-DIMENSIONS M-S 1 M-A ARRAY-DECODE-1-A"));
	LM_CHECK(vm.state.sp == SP - 2);
}

/* 16.9: each form's subscript trap; a negative index is a large q. */
LM_TEST(array_ar_1_traps_an_index_at_or_past_the_length_in_each_form)
{
	const lm_q_t args[] = {arr(ARR)};

	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 12));
	LM_CHECK(misc_ar(M_AR_1, 12) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10277 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A"));
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == T_AT_START);

	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 12));
	LM_CHECK(misc_ar(M_CL_AR_1, 0x1FFFFFFu) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10305 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A"));

	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 12));
	LM_CHECK(run_arefi(R_AR_1, D_IGNORE, 12, args, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10431 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A"));
	LM_CHECK(vm.state.sp == SP - 1);

	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 12));
	LM_CHECK(run_arefi(R_CL_AR_1, D_IGNORE, 63, args, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10436 SUBSCRIPT-OOB M-Q M-S (NIL XAREF-RECHECK-INDEX) M-A"));
}

/* 16.8: ART-ERROR and the unused codes trap; the float types stop. */
LM_TEST(array_ar_1_traps_a_bad_type_and_stops_on_a_float_type)
{
	const lm_q_t args[] = {arr(ARR)};

	setup();
	poke(ARR, header(LM_ART_ERROR, 1, 0, 4));
	LM_CHECK(misc_ar(M_AR_1, 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10300 BAD-ARRAY-TYPE M-B"));

	setup();
	poke(ARR, header(20, 1, 0, 4));
	LM_CHECK(run_arefi(R_CL_AR_1, D_IGNORE, 0, args, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10306 BAD-ARRAY-TYPE M-B"));

	setup();
	poke(ARR, header(LM_ART_FLOAT, 1, 0, 4));
	LM_CHECK(misc_ar(M_AR_1, 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start(LM_STOP_UNIMPLEMENTED));
	LM_CHECK(strstr(vm.state.stop.what, "S3.11") != NULL);
}

/* 16.12: a Q element's TRANS-TRAP runs 4.1's protocol, t unchanged. */
LM_TEST(array_ar_1_runs_the_transport_trap_protocol_on_a_q_element)
{
	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 4));
	poke(ARR + 3, w(0, LM_DTP_NULL, 0300077));
	LM_CHECK(misc_ar(M_AR_1, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP"));
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
	LM_CHECK(peek(SP - 1) == fix(0300077) && peek(SP) == fix(LM_DTP_NULL));
}

/* 16.2, 18.B5: a TRANS-TRAP on the header runs 4.1's protocol, t unchanged. */
LM_TEST(array_ar_1_runs_the_transport_trap_protocol_on_the_header)
{
	setup();
	poke(ARR, w(0, LM_DTP_NULL, ARR));
	LM_CHECK(misc_ar(M_AR_1, 0) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP"));
	LM_CHECK(vm.state.sp == SP && vm.state.t == T_AT_START);
	LM_CHECK(peek(SP - 1) == fix(ARR) && peek(SP) == fix(LM_DTP_NULL));
}

/* The leader of the array at ARR: n elements, element i at ARR - 2 - i. */
static void
leader(uint32_t n)
{
	poke(ARR, header(LM_ART_Q, 1, LM_ARRAY_LEADER_BIT_MASK, 4));
	poke(ARR - 1, w(0, LM_DTP_HEADER,
	    (LM_HEADER_TYPE_ARRAY_LEADER << LM_HEADER_TYPE_FIELD_POS) | n));
	poke(ARR - 2, fix(7));
	poke(ARR - 3, w(2, LM_DTP_SYMBOL, DATA + 0222));
}

/* 16.10: MISC ARRAY-LEADER reads leader element q. */
LM_TEST(array_misc_array_leader_reads_a_leader_element)
{
	const lm_q_t args[] = {arr(ARR), fix(1)};

	setup();
	leader(3);
	LM_CHECK(run_misc(M_LEADER, D_PDL, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	LM_CHECK(peek(SP - 1) == w(3, LM_DTP_SYMBOL, DATA + 0222));
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, DATA + 0222));
}

/* 16.14: ARRAY-LEADER without a leader traps 12121, both popped. */
LM_TEST(array_leader_without_a_leader_traps_as_the_worked_example)
{
	const lm_q_t args[] = {arr(ARR), fix(0)};

	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 4));
	LM_CHECK(run_misc(M_LEADER, D_PDL, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12121 ARRAY-HAS-NO-LEADER M-A XFLAD1-RESTART"));
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == T_AT_START);
}

/* 16.10: the index check and the leader length's bound. */
LM_TEST(array_leader_traps_a_non_fixnum_index_and_one_past_the_leader)
{
	const lm_q_t sym[] = {arr(ARR), w(0, LM_DTP_SYMBOL, 0)};
	const lm_q_t past[] = {arr(ARR), fix(3)};

	setup();
	leader(3);
	LM_CHECK(run_misc(M_LEADER, D_IGNORE, sym, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12115 ARGTYP FIXNUM PP 1") && vm.state.sp == SP);

	setup();
	leader(3);
	LM_CHECK(run_misc(M_LEADER, D_IGNORE, past, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12125 SUBSCRIPT-OOB M-Q RMD XFLAD1-A"));
	LM_CHECK(vm.state.sp == SP - 2);
}

/* 16.10: SET-ARRAY-LEADER writes the whole word with CDR code 0. */
LM_TEST(array_set_array_leader_writes_the_value_with_cdr_code_zero)
{
	const lm_q_t args[] = {arr(ARR), fix(1), w(0, LM_DTP_SYMBOL, DATA + 0555)};

	setup();
	leader(3);
	LM_CHECK(run_misc(M_SET_LEADER, D_IGNORE, args, 3) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 3);
	LM_CHECK(peek(ARR - 3) == w(0, LM_DTP_SYMBOL, DATA + 0555));
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, DATA + 0555));
}

/* 16.10: at SET-ARRAY-LEADER's index trap the value is popped into t. */
LM_TEST(array_set_array_leader_traps_with_the_value_in_t)
{
	const lm_q_t args[] = {arr(ARR), NIL_WORD, fix(9)};

	setup();
	leader(3);
	LM_CHECK(run_misc(M_SET_LEADER, D_IGNORE, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("12115 ARGTYP FIXNUM PP 1"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == fix(9));
}

/* 16.10: the AREFI-NEW forms take k as the index. */
LM_TEST(array_arefi_leader_forms_read_and_write_element_k)
{
	const lm_q_t read[] = {arr(ARR)};
	const lm_q_t write[] = {arr(ARR), fix(044)};

	setup();
	leader(3);
	LM_CHECK(run_arefi(R_LEADER, D_IGNORE, 0, read, 1) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1 && vm.state.t == fix(7));

	setup();
	leader(3);
	LM_CHECK(run_arefi(R_SET_LEADER, D_IGNORE, 1, write, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 2);
	LM_CHECK(peek(ARR - 3) == fix(044) && vm.state.t == fix(044));
}

/*
 * Section 1: a write fault in the store is not a stop of 16.13, so it
 * leaves the state as far as the instruction got.
 */
LM_TEST(array_set_array_leader_write_fault_stops_after_the_pops)
{
	const lm_q_t args[] = {arr(RO), fix(0), fix(5)};

	setup();
	LM_CHECK(lm_mem_write_phys(RO_FRAME * 0400u + (RO & 0377u),
	    header(LM_ART_Q, 1, LM_ARRAY_LEADER_BIT_MASK, 0)) == LM_MEM_OK);
	LM_CHECK(lm_mem_write_phys(RO_FRAME * 0400u + (RO & 0377u) - 1,
	    fix(1)) == LM_MEM_OK);
	LM_CHECK(run_misc(M_SET_LEADER, D_IGNORE, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.mem.status == LM_MEM_WRITE_FAULT);
	LM_CHECK(vm.state.sp == SP - 3 && vm.state.t == fix(5));
	LM_CHECK(vm.state.stop.has_mem);
}

/* 16.7: GAHDR traps on a non-array and halts on a non-header. */
LM_TEST(array_gahdr_traps_on_a_non_array_and_halts_on_a_non_header)
{
	const lm_q_t args[] = {fix(3), fix(0)};

	setup();
	LM_CHECK(run_misc(M_LEADER, D_IGNORE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10767 ARGTYP ARRAY M-A NIL GAHDR"));
	LM_CHECK(vm.state.sp == SP - 2);

	setup();
	poke(ARR, fix(0));
	{
		const lm_q_t a[] = {arr(ARR), fix(0)};

		LM_CHECK(run_misc(M_LEADER, D_IGNORE, a, 2) == LM_STOP_HALT);
	}
	LM_CHECK(stopped_at_start(LM_STOP_HALT));
}

/*
 * The instance at INST: header -> DESC, size 6 in the descriptor's word 2,
 * slot 3 holding a symbol with CDR code 2.
 */
static void
an_instance(void)
{
	poke(INST, w(0, LM_DTP_INSTANCE_HEADER, DESC));
	poke(DESC + LM_OBJ_INSTANCE_SIZE_WORD, fix(6));
	poke(INST + 3, w(2, LM_DTP_SYMBOL, DATA + 0333));
}

/* 16.11: MISC %INSTANCE-REF reads slot i by TRANSPORT. */
LM_TEST(instance_misc_instance_ref_reads_a_slot)
{
	const lm_q_t args[] = {instance(INST), fix(3)};

	setup();
	an_instance();
	LM_CHECK(run_misc(M_INSTANCE_REF, D_PDL, args, 2) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	LM_CHECK(peek(SP - 1) == w(3, LM_DTP_SYMBOL, DATA + 0333));
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, DATA + 0333));
}

/* 16.11 steps 3 and 4: slot 0 and a slot past the size trap. */
LM_TEST(instance_ref_traps_slot_zero_and_a_slot_past_the_size)
{
	const lm_q_t zero[] = {instance(INST), fix(0)};
	const lm_q_t past[] = {instance(INST), w(0, LM_DTP_SYMBOL, 6)};

	setup();
	an_instance();
	LM_CHECK(run_misc(M_INSTANCE_REF, D_IGNORE, zero, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("4105 ARGTYP PLUSP M-1 1 NIL %INSTANCE-LOC"));
	LM_CHECK(vm.state.sp == SP - 2 && vm.state.t == instance(INST));

	/* The index is not type-checked: its pointer is i. */
	setup();
	an_instance();
	LM_CHECK(run_misc(M_INSTANCE_REF, D_IGNORE, past, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("4107 SUBSCRIPT-OOB M-1 M-2 XINSTANCE-LOC-RESTART M-T"));
}

/* 16.11: a non-instance and a non-instance header trap. */
LM_TEST(instance_ref_traps_a_non_instance_and_a_bad_header)
{
	const lm_q_t not_inst[] = {fix(1), fix(3)};
	const lm_q_t args[] = {instance(INST)};

	setup();
	LM_CHECK(run_misc(M_INSTANCE_REF, D_IGNORE, not_inst, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("4074 ARGTYP INSTANCE PP 0 XINSTANCE-LOC %INSTANCE-LOC"));
	LM_CHECK(vm.state.sp == SP - 1);

	setup();
	LM_CHECK(run_arefi(R_INSTANCE_REF, D_IGNORE, 2, not_inst + 1, 1) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("10410 ARGTYP INSTANCE PP 0 XINSTANCE-LOC %INSTANCE-LOC"));
	LM_CHECK(vm.state.sp == SP);

	setup();
	poke(INST, w(0, LM_DTP_ARRAY_HEADER, DESC));
	LM_CHECK(run_arefi(R_INSTANCE_REF, D_IGNORE, 2, args, 1) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("4101 DATA-TYPE-SCREWUP DTP-INSTANCE-HEADER"));
	LM_CHECK(vm.state.t == T_AT_START);
}

/* 16.11: AREFI-NEW %INSTANCE-REF reads slot k + 1. */
LM_TEST(instance_arefi_instance_ref_reads_slot_k_plus_one)
{
	const lm_q_t args[] = {instance(INST)};

	setup();
	an_instance();
	LM_CHECK(run_arefi(R_INSTANCE_REF, D_IGNORE, 2, args, 1) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 1);
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, DATA + 0333));
}

/* 16.12: a TRANS-TRAP on the slot read leaves the locative in t. */
LM_TEST(instance_ref_transport_trap_leaves_the_slot_locative_in_t)
{
	const lm_q_t args[] = {instance(INST)};

	setup();
	an_instance();
	poke(INST + 3, w(0, LM_DTP_NULL, 0300077));
	LM_CHECK(run_arefi(R_INSTANCE_REF, D_IGNORE, 2, args, 1) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("TRANS-TRAP"));
	LM_CHECK(vm.state.t == w(0, LM_DTP_LOCATIVE, INST + 3));
	LM_CHECK(vm.state.sp == SP + 1);
}

/* 16.11: MISC SET-%INSTANCE-REF keeps the slot's CDR code. */
LM_TEST(instance_misc_set_instance_ref_keeps_the_slot_cdr_code)
{
	const lm_q_t args[] = {instance(INST), fix(3), w(3, LM_DTP_FIX, 0777)};

	setup();
	an_instance();
	LM_CHECK(run_misc(M_SET_INSTANCE_REF, D_IGNORE, args, 3) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 3);
	LM_CHECK(peek(INST + 3) == w(2, LM_DTP_FIX, 0777));
	LM_CHECK(vm.state.t == fix(0777));
}

/* 16.14: SET-%INSTANCE-REF (3) D-IGNORE writes CDR code 0 at L + 3. */
LM_TEST(instance_arefi_set_instance_ref_writes_cdr_code_zero_as_the_worked_example)
{
	const lm_q_t args[] = {instance(INST), w(1, LM_DTP_SYMBOL, DATA + 0666)};

	LM_CHECK(arefi(R_SET_INSTANCE_REF, D_IGNORE, 2) == 020602);
	setup();
	an_instance();
	operands(args, 2);
	LM_CHECK(run1(020602) == LM_STOP_BUDGET);
	LM_CHECK(completed() && vm.state.sp == SP - 2);
	LM_CHECK(peek(INST + 3) == w(0, LM_DTP_SYMBOL, DATA + 0666));
	LM_CHECK(vm.state.t == w(0, LM_DTP_SYMBOL, DATA + 0666));
}

/* MISC LENGTH of the array at ARR, D-IGNORE: the length is t. */
static lm_run_t
length_of_array(void)
{
	const lm_q_t args[] = {arr(ARR)};

	return run_misc(M_LENGTH, D_IGNORE, args, 1);
}

/* 16.5 step 5: the fill pointer, else the index length. */
LM_TEST(array_length_gives_the_fill_pointer_or_the_index_length)
{
	setup();
	leader(3);
	LM_CHECK(length_of_array() == LM_STOP_BUDGET && completed());
	LM_CHECK(vm.state.t == fix(7) && vm.state.sp == SP - 1);
	LM_CHECK(peek(SP) == arr(ARR));

	setup();
	leader(3);
	poke(ARR - 2, NIL_WORD);
	LM_CHECK(length_of_array() == LM_STOP_BUDGET && vm.state.t == fix(4));

	setup();
	poke(ARR, header(LM_ART_Q, 1, LM_ARRAY_LONG_LENGTH_FLAG_MASK, 0));
	poke(ARR + 1, fix(01234));
	LM_CHECK(length_of_array() == LM_STOP_BUDGET && vm.state.t == fix(01234));
}

/* 16.5 step 5: a displaced array's length is the word at E + 1. */
LM_TEST(array_length_of_a_displaced_array_is_its_displaced_length)
{
	setup();
	poke(ARR, header(LM_ART_8B, 1, LM_ARRAY_DISPLACED_BIT_MASK, 0));
	poke(ARR + 1, fix(DATA));
	poke(ARR + 2, fix(021));
	LM_CHECK(length_of_array() == LM_STOP_BUDGET && vm.state.t == fix(021));

	/* Rank 2: E is L + 2, so the length is at L + 3. */
	setup();
	poke(ARR, header(LM_ART_8B, 2, LM_ARRAY_DISPLACED_BIT_MASK, 0));
	poke(ARR + 3, fix(022));
	LM_CHECK(length_of_array() == LM_STOP_BUDGET && vm.state.t == fix(022));
}

/* 16.13: GAHDR's halt in LENGTH leaves the state as at the start. */
LM_TEST(array_length_halts_on_a_non_header)
{
	setup();
	poke(ARR, fix(0));
	LM_CHECK(length_of_array() == LM_STOP_HALT);
	LM_CHECK(stopped_at_start(LM_STOP_HALT));
	LM_CHECK(peek(SP) == next(arr(ARR)));
}

/*
 * 16.1: AREFI-NEW takes its row and k from the first halfword alone, so
 * register 7 with k = 62 (the displacement the decoder reads as an
 * extended address) is the unused row and stops as having no handler.
 */
LM_TEST(array_arefi_register_7_with_k_62_stops_without_running_ar_1)
{
	const lm_q_t args[] = {arr(ARR)};

	setup();
	poke(ARR, header(LM_ART_Q, 1, 0, 4));
	LM_CHECK(run_arefi(7, D_PDL, 62, args, 1) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(vm.state.stop.row == NULL && vm.state.sp == SP);
}
