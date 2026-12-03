/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Stanislav Sedov <stas@deglitch.com> */

/*
 * The property-list rows, NTH and its relatives, and
 * TYPEP-STRUCTURE-OR-FLAVOR (docs/instruction-contract.md section 20).
 * AP-1 is tested with the array rows (test_array.c). The memory image is
 * synthetic, with invented values; the tests named after a worked example
 * (20.12) check it.
 *
 * The frame is test_pdl.c's: ap = 5000, sp = 5010, t is FIX 1, NIL is
 * SYMBOL 400000 and T SYMBOL 400005, the running FEF at 200000 with its
 * code from PC 60; the error modes have their initial values (12.2).
 * 20.12's symbols are on the page at 10000 (S, whose property cell 10003
 * holds its plist, then A, B, C, FOO) and its CDR-coded plist (A 5 B 7)
 * at 20000; other lists are on that page too. The page at 30000 holds
 * the support vector (A-V-SUPPORT-ENTRY-VECTOR = 30360), an instance and
 * its descriptor, and arrays. NIL's page is mapped, so a typed read of a
 * word pointing to NIL finds its page.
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

#define FRAMES 8u

#define FEF_AT    0200000u
#define FEF_WORDS 040u
#define CODE_PC   060u
#define AP        05000u
#define SP        05010u

#define SYMS   010000u
#define PLIST  020000u
#define OTHER  030000u

#define SYM_S   SYMS
#define SYM_A   (SYMS + 010)
#define SYM_B   (SYMS + 020)
#define SYM_C   (SYMS + 030)
#define SYM_FOO (SYMS + 040)

#define SUPPORT  (OTHER + 0360)
#define INSTANCE (OTHER + 0100)
#define DESC     (OTHER + 0200)
#define ARRAY    (OTHER + 0300)

#define NIL_WORD   w(0, LM_DTP_SYMBOL, 0400000u)
#define T_WORD     w(0, LM_DTP_SYMBOL, 0400005u)
#define T_AT_START fix(1)

#define INITIAL_MODES ((1u << LM_M_FLAGS_CAR_SYM_MODE_POS) | \
	(1u << LM_M_FLAGS_CDR_SYM_MODE_POS))

enum { D_IGNORE, D_PDL };
enum { M_GET_2 = 208, M_GETL = 209, M_NTH = 271, M_NTHCDR = 272,
    M_GET_LOCATION = 470, M_TYPEP = 511, M_NTHCDR_SAFE = 520,
    M_NTH_SAFE = 521, M_GET_3 = 530 };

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
sym(lm_vaddr_t at)
{
	return w(0, LM_DTP_SYMBOL, at);
}

static lm_q_t
list(lm_vaddr_t at)
{
	return w(0, LM_DTP_LIST, at);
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
	LM_CHECK(test_pht_map(SYMS >> 8, 4, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(PLIST >> 8, 5, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(OTHER >> 8, 6, LM_XLATE_READ_WRITE, 0));
	LM_CHECK(test_pht_map(lm_q_pointer(NIL_WORD) >> 8, 0,
	    LM_XLATE_READ_WRITE, 0));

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
	vm.a_memory[LM_AM_A_V_SUPPORT_ENTRY_VECTOR] = fix(SUPPORT);
	LM_CHECK(lm_a_memory_attach(&vm) == LM_MEM_OK);

	/* 20.12: S's plist (A 5 B 7), CDR-coded at 20000. */
	poke(SYM_S + 3, list(PLIST));
	poke(PLIST, w(LM_CDR_NEXT, LM_DTP_SYMBOL, SYM_A));
	poke(PLIST + 1, w(LM_CDR_NEXT, LM_DTP_FIX, 5));
	poke(PLIST + 2, w(LM_CDR_NEXT, LM_DTP_SYMBOL, SYM_B));
	poke(PLIST + 3, w(LM_CDR_NIL, LM_DTP_FIX, 7));
	poke(SYM_A + 3, NIL_WORD);
	poke(SYM_B + 3, NIL_WORD);
}

static lm_q_t
array(void)
{
	return w(0, LM_DTP_ARRAY_POINTER, ARRAY);
}

/* A rank-1 ART-Q header with the given flags and short length. */
static lm_q_t
array_header(uint32_t flags, uint32_t len)
{
	return w(0, LM_DTP_ARRAY_HEADER,
	    ((uint32_t)LM_ART_Q << LM_ARRAY_TYPE_FIELD_POS) |
	    (1u << LM_ARRAY_NUMBER_DIMENSIONS_POS) | flags | len);
}

/* The array at ARRAY, a named structure without a leader: element 0. */
static void
named_structure(lm_vaddr_t name)
{
	poke(ARRAY, array_header(LM_ARRAY_NAMED_STRUCTURE_FLAG_MASK, 3));
	poke(ARRAY + 1, sym(name));
}

/*
 * FOO's DEFSTRUCT-DESCRIPTION property (the support vector's entry 2 is
 * the symbol C here): a 14-element list d whose element 13 is `include`.
 */
static void
description(lm_q_t include)
{
	poke(SUPPORT + 2, sym(SYM_C));
	poke(SYM_FOO + 3, list(PLIST + 0160));
	poke(PLIST + 0160, w(LM_CDR_NEXT, LM_DTP_SYMBOL, SYM_C));
	poke(PLIST + 0161, w(LM_CDR_NIL, LM_DTP_LIST, PLIST + 0100));
	for (uint32_t i = 0; i < 13; i++)
		poke(PLIST + 0100 + i, w(LM_CDR_NEXT, LM_DTP_FIX, i));
	poke(PLIST + 0115, with_cdr(include, LM_CDR_NIL));
}

/* The argument words, the last at sp. */
static void
operands(const lm_q_t *args, size_t n)
{
	for (size_t i = 0; i < n; i++)
		poke(SP - (lm_vaddr_t)(n - 1 - i), with_cdr(args[i], LM_CDR_NEXT));
}

/* Runs one misc instruction, D-IGNORE, on the given arguments. */
static lm_run_t
run_misc(unsigned number, const lm_q_t *args, size_t n)
{
	operands(args, n);
	poke(FEF_AT + CODE_PC / 2, (uint16_t)((D_IGNORE << 14) |
	    ((number >> 9) << 13) | (13u << 9) | (number & 0777u)));
	return lm_run(&vm, 1);
}

/* It completed with t = result and n arguments popped. */
static bool
gave(lm_q_t result, size_t n)
{
	return vm.state.icount == 1 && vm.state.pc == CODE_PC + 1 &&
	    vm.state.stop.reason == LM_STOP_BUDGET && vm.state.t == result &&
	    vm.state.sp == SP - n;
}

static bool
trapped(const char *name)
{
	const lm_stop_t *s = &vm.state.stop;

	return s->reason == LM_STOP_UNIMPLEMENTED && same(s->trap, name) &&
	    vm.state.icount == 0 && vm.state.pc == CODE_PC + 1;
}

/* A stop naming `section`, the state as at the start with the arguments. */
static bool
stopped_at_start(const char *section, const lm_q_t *args, size_t n)
{
	const lm_stop_t *s = &vm.state.stop;

	if (s->reason != LM_STOP_UNIMPLEMENTED || s->trap != NULL ||
	    s->what == NULL || strstr(s->what, section) == NULL ||
	    vm.state.icount != 0 || vm.state.pc != CODE_PC + 1 ||
	    vm.state.sp != SP || vm.state.t != T_AT_START)
		return false;
	for (size_t i = 0; i < n; i++)
		if (peek(SP - (lm_vaddr_t)(n - 1 - i)) !=
		    with_cdr(args[i], LM_CDR_NEXT))
			return false;
	return true;
}

/* 20.12: INTERNAL-GET-2 S B is FIX 7; INTERNAL-GET-3 S C 0 the default. */
LM_TEST(plist_internal_get_finds_the_value_as_the_worked_example)
{
	const lm_q_t get2[] = {sym(SYM_S), sym(SYM_B)};
	const lm_q_t get3[] = {sym(SYM_S), sym(SYM_C), fix(0)};
	const lm_q_t first[] = {sym(SYM_S), sym(SYM_A), fix(9)};

	setup();
	LM_CHECK(run_misc(M_GET_2, get2, 2) == LM_STOP_BUDGET && gave(fix(7), 2));
	setup();
	LM_CHECK(run_misc(M_GET_3, get3, 3) == LM_STOP_BUDGET && gave(fix(0), 3));
	setup();
	LM_CHECK(run_misc(M_GET_3, first, 3) == LM_STOP_BUDGET && gave(fix(5), 3));
	/* INTERNAL-GET-2's default is NIL. */
	setup();
	LM_CHECK(run_misc(M_GET_2, (lm_q_t[]){sym(SYM_S), sym(SYM_C)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
}

/* A list or locative is a disembodied plist: its cdr is the plist. */
LM_TEST(plist_internal_get_of_a_list_or_locative_walks_its_cdr)
{
	setup();
	poke(PLIST + 010, w(LM_CDR_NORMAL, LM_DTP_SYMBOL, SYM_FOO));
	poke(PLIST + 011, list(PLIST));
	LM_CHECK(run_misc(M_GET_2, (lm_q_t[]){list(PLIST + 010), sym(SYM_B)}, 2) ==
	    LM_STOP_BUDGET && gave(fix(7), 2));
	setup();
	poke(PLIST + 011, list(PLIST + 2));
	LM_CHECK(run_misc(M_GET_2,
	    (lm_q_t[]){w(0, LM_DTP_LOCATIVE, PLIST + 011), sym(SYM_B)}, 2) ==
	    LM_STOP_BUDGET && gave(fix(7), 2));
}

/* Any other data type has no plist (XFALSE): the default. */
LM_TEST(plist_internal_get_of_a_fixnum_gives_the_default)
{
	setup();
	LM_CHECK(run_misc(M_GET_3, (lm_q_t[]){fix(3), sym(SYM_B), fix(4)}, 3) ==
	    LM_STOP_BUDGET && gave(fix(4), 3));
}

/* An instance would be sent :GET (20.2): the invoke stop, as at the start. */
LM_TEST(plist_internal_get_of_an_instance_stops_naming_the_operation)
{
	const lm_q_t args[] = {w(0, LM_DTP_INSTANCE, INSTANCE), sym(SYM_B), fix(4)};

	setup();
	LM_CHECK(run_misc(M_GET_3, args, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("20.2", args, 3));
	LM_CHECK(strstr(vm.state.stop.what, ":GET,") != NULL);
	LM_CHECK(vm.state.stop.address == w(0, LM_DTP_INSTANCE, INSTANCE));
}

/*
 * The plist of an array (20.2): NIL unless NAMED-STRUCTURE-P names it, when
 * the CADR would send it the row's operation.
 */
LM_TEST(plist_of_an_array_is_nil_unless_it_is_a_named_structure)
{
	const lm_q_t get[] = {array(), sym(SYM_B), fix(4)};
	const lm_q_t getl_args[] = {array(), list(PLIST)};

	setup();
	poke(ARRAY, array_header(0, 3));
	LM_CHECK(run_misc(M_GET_3, get, 3) == LM_STOP_BUDGET && gave(fix(4), 3));
	setup();
	named_structure(SYM_FOO);
	LM_CHECK(run_misc(M_GET_3, get, 3) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("20.2", get, 3));
	LM_CHECK(strstr(vm.state.stop.what, ":GET,") != NULL);
	setup();
	named_structure(SYM_FOO);
	LM_CHECK(run_misc(M_GETL, getl_args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("20.2", getl_args, 2));
	LM_CHECK(strstr(vm.state.stop.what, ":GETL,") != NULL);
}

/*
 * A trap inside the named-structure check (here 10471, a non-header word
 * where the element-0 decode reads the header) stops instead (20.2).
 */
LM_TEST(plist_trap_inside_the_named_structure_check_stops_as_at_the_start)
{
	const lm_q_t args[] = {array(), sym(SYM_B)};

	setup();
	poke(ARRAY, w(0, LM_DTP_HEADER, LM_ARRAY_NAMED_STRUCTURE_FLAG_MASK |
	    LM_ARRAY_DISPLACED_BIT_MASK));
	LM_CHECK(run_misc(M_GET_LOCATION, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("20.2", args, 2));
	LM_CHECK(strstr(vm.state.stop.what, "named-structure check") != NULL);
	/* The GET rows stop there too: 20.3 sets no M-A to save (TODO.md). */
	setup();
	poke(ARRAY, w(0, LM_DTP_HEADER, LM_ARRAY_NAMED_STRUCTURE_FLAG_MASK |
	    LM_ARRAY_DISPLACED_BIT_MASK));
	LM_CHECK(run_misc(M_GET_2, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("20.2", args, 2));
	LM_CHECK(strstr(vm.state.stop.what, "named-structure check") != NULL);
}

/*
 * TYPEP's walks share one budget (20.2): an include chain that cycles
 * (FOO's element 13 names FOO) stops at 2^24 links as at the start, its
 * pushes of x and y over the argument slots undone.
 */
LM_TEST(plist_typep_include_cycle_reaches_the_shared_walk_budget)
{
	const lm_q_t args[] = {array(), sym(SYM_B)};

	setup();
	named_structure(SYM_FOO);
	description(list(PLIST + 0140));
	poke(PLIST + 0140, w(LM_CDR_NIL, LM_DTP_SYMBOL, SYM_FOO));
	LM_CHECK(run_misc(M_TYPEP, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("20.2", args, 2));
}

/*
 * A plist ending in a symbol at step 5 takes the CAR-and-CDR step's
 * non-list path: the symbol pushed, the CAR of a symbol traps in mode 1.
 */
LM_TEST(plist_internal_get_of_a_dotted_plist_traps_in_the_car_step)
{
	setup();
	poke(PLIST + 3, w(LM_CDR_NORMAL, LM_DTP_FIX, 7));
	poke(PLIST + 4, sym(SYM_FOO));
	LM_CHECK(run_misc(M_GET_2, (lm_q_t[]){sym(SYM_S), sym(SYM_C)}, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("ARGTYP"));
	LM_CHECK(vm.state.t == sym(SYM_FOO) && vm.state.sp == SP - 1);
	LM_CHECK(peek(SP - 1) == sym(SYM_FOO));
}

/* 20.12: GET-LOCATION-OR-NIL S B is a locative to 20003; NIL if absent. */
LM_TEST(plist_get_location_or_nil_gives_the_value_cell)
{
	setup();
	LM_CHECK(run_misc(M_GET_LOCATION, (lm_q_t[]){sym(SYM_S), sym(SYM_B)}, 2) ==
	    LM_STOP_BUDGET && gave(w(0, LM_DTP_LOCATIVE, PLIST + 3), 2));
	setup();
	LM_CHECK(run_misc(M_GET_LOCATION, (lm_q_t[]){sym(SYM_S), sym(SYM_C)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	/* A matching last indicator of an odd-length plist: NIL's pointer. */
	setup();
	poke(PLIST + 3, w(LM_CDR_NEXT, LM_DTP_FIX, 7));
	poke(PLIST + 4, w(LM_CDR_NIL, LM_DTP_SYMBOL, SYM_C));
	LM_CHECK(run_misc(M_GET_LOCATION, (lm_q_t[]){sym(SYM_S), sym(SYM_C)}, 2) ==
	    LM_STOP_BUDGET &&
	    gave(w(0, LM_DTP_LOCATIVE, lm_q_pointer(NIL_WORD)), 2));
}

/* 20.12: GETL S (C B) is the plist from B, (B 7) at 20002. */
LM_TEST(plist_getl_gives_the_tail_at_the_first_match_as_the_worked_example)
{
	setup();
	poke(PLIST + 020, w(LM_CDR_NEXT, LM_DTP_SYMBOL, SYM_C));
	poke(PLIST + 021, w(LM_CDR_NIL, LM_DTP_SYMBOL, SYM_B));
	LM_CHECK(run_misc(M_GETL, (lm_q_t[]){sym(SYM_S), list(PLIST + 020)}, 2) ==
	    LM_STOP_BUDGET && gave(list(PLIST + 2), 2));
	/* No indicator matches: NIL. */
	setup();
	poke(PLIST + 020, w(LM_CDR_NIL, LM_DTP_SYMBOL, SYM_C));
	LM_CHECK(run_misc(M_GETL, (lm_q_t[]){sym(SYM_S), list(PLIST + 020)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
}

/*
 * A stop after GETL's pushes overwrote its argument slots (an instance in
 * the indicator list, 12.13) leaves them as at the start.
 */
LM_TEST(plist_getl_stop_after_its_pushes_restores_the_arguments)
{
	const lm_q_t args[] = {sym(SYM_S), list(PLIST + 020)};

	setup();
	poke(PLIST + 020, w(LM_CDR_NORMAL, LM_DTP_SYMBOL, SYM_C));
	poke(PLIST + 021, w(0, LM_DTP_INSTANCE, INSTANCE));
	LM_CHECK(run_misc(M_GETL, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("12.13", args, 2));
}

/* 20.12: NTH 2 of (A 5 B 7) is B; NTHCDR 5 of it NIL; NTHCDR 0 any object. */
LM_TEST(plist_nth_and_nthcdr_walk_as_the_worked_example)
{
	setup();
	LM_CHECK(run_misc(M_NTH, (lm_q_t[]){fix(2), list(PLIST)}, 2) ==
	    LM_STOP_BUDGET && gave(sym(SYM_B), 2));
	setup();
	LM_CHECK(run_misc(M_NTHCDR, (lm_q_t[]){fix(2), list(PLIST)}, 2) ==
	    LM_STOP_BUDGET && gave(list(PLIST + 2), 2));
	setup();
	LM_CHECK(run_misc(M_NTHCDR, (lm_q_t[]){fix(5), list(PLIST)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	setup();
	LM_CHECK(run_misc(M_NTHCDR, (lm_q_t[]){fix(0), fix(9)}, 2) ==
	    LM_STOP_BUDGET && gave(fix(9), 2));
	/* A character passes TRAP-UNLESS-FIXNUM. */
	setup();
	LM_CHECK(run_misc(M_NTH,
	    (lm_q_t[]){w(0, LM_DTP_CHARACTER, 1), list(PLIST)}, 2) ==
	    LM_STOP_BUDGET && gave(fix(5), 2));
}

/* 20.12: n = FIX -1 traps 6261, a symbol 6257; n at sp, the list in t. */
LM_TEST(plist_nth_of_a_negative_or_non_fixnum_count_traps_with_n_at_sp)
{
	setup();
	LM_CHECK(run_misc(M_NTH, (lm_q_t[]){fix(0177777777u), list(PLIST)}, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6261 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR0"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == list(PLIST));
	LM_CHECK(vm.state.stop.address == fix(0177777777u));
	setup();
	LM_CHECK(run_misc(M_NTHCDR_SAFE, (lm_q_t[]){sym(SYM_A), list(PLIST)}, 2) ==
	    LM_STOP_UNIMPLEMENTED);
	LM_CHECK(trapped("6315 ARGTYP POSITIVE-FIXNUM PP 0 XNTHCDR-SAFE-0"));
	LM_CHECK(vm.state.sp == SP - 1 && vm.state.t == list(PLIST));
}

/*
 * The safe rows follow the microcode's reuse of M-1 (20.5, PQ6): every
 * count of 1 or more walks to the end, so the result is NIL; n = 0 gives
 * the object, or its safe CAR.
 */
LM_TEST(plist_safe_rows_give_nil_for_a_count_of_one_or_more)
{
	setup();
	LM_CHECK(run_misc(M_NTHCDR_SAFE, (lm_q_t[]){fix(1), list(PLIST)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	setup();
	LM_CHECK(run_misc(M_NTH_SAFE, (lm_q_t[]){fix(1), list(PLIST)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	setup();
	LM_CHECK(run_misc(M_NTH_SAFE, (lm_q_t[]){fix(0), list(PLIST)}, 2) ==
	    LM_STOP_BUDGET && gave(sym(SYM_A), 2));
	/* A non-list is NIL to the safe CDR and CAR. */
	setup();
	LM_CHECK(run_misc(M_NTH_SAFE, (lm_q_t[]){fix(0), sym(SYM_A)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	setup();
	LM_CHECK(run_misc(M_NTHCDR_SAFE, (lm_q_t[]){fix(3), sym(SYM_A)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	setup();
	LM_CHECK(run_misc(M_NTHCDR_SAFE, (lm_q_t[]){fix(0), sym(SYM_A)}, 2) ==
	    LM_STOP_BUDGET && gave(sym(SYM_A), 2));
}

/*
 * The walk budget (20.2): NTHCDR-SAFE walks a circular list to 2^24 links
 * and stops as at the start, naming the list.
 */
LM_TEST(plist_walk_of_2_to_the_24_links_stops_as_at_the_start)
{
	const lm_q_t args[] = {fix(1), list(PLIST + 030)};

	setup();
	poke(PLIST + 030, w(LM_CDR_NORMAL, LM_DTP_FIX, 7));
	poke(PLIST + 031, list(PLIST + 030));
	LM_CHECK(run_misc(M_NTHCDR_SAFE, args, 2) == LM_STOP_UNIMPLEMENTED);
	LM_CHECK(stopped_at_start("20.2", args, 2));
	LM_CHECK(vm.state.stop.address == list(PLIST + 030));
}

/* TYPEP of an object neither an array nor an instance is NIL. */
LM_TEST(plist_typep_of_another_type_is_nil)
{
	setup();
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){fix(3), sym(SYM_A)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
}

/*
 * The flavor path (20.7): MEMQ of the type in the component names at word
 * 14 of the instance's descriptor; a non-list there is NIL.
 */
LM_TEST(plist_typep_of_an_instance_looks_in_its_component_names)
{
	const lm_q_t inst = w(0, LM_DTP_INSTANCE, INSTANCE);

	setup();
	poke(INSTANCE, w(0, LM_DTP_INSTANCE_HEADER, DESC));
	poke(DESC + 14, list(PLIST));
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){inst, sym(SYM_B)}, 2) ==
	    LM_STOP_BUDGET && gave(T_WORD, 2));
	setup();
	poke(INSTANCE, w(0, LM_DTP_INSTANCE_HEADER, DESC));
	poke(DESC + 14, list(PLIST));
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){inst, sym(SYM_C)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	setup();
	poke(INSTANCE, w(0, LM_DTP_INSTANCE_HEADER, DESC));
	poke(DESC + 14, sym(SYM_B));
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){inst, sym(SYM_B)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
}

/*
 * The structure path (20.7): T for the structure's own name; else the
 * include walk through element 13 of each description, x and y popped
 * again; an array that is not a named structure is of type NIL.
 */
LM_TEST(plist_typep_of_a_named_structure_follows_element_13)
{
	setup();
	named_structure(SYM_FOO);
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){array(), sym(SYM_FOO)}, 2) ==
	    LM_STOP_BUDGET && gave(T_WORD, 2));
	/* FOO includes B: element 13 is (B). */
	setup();
	named_structure(SYM_FOO);
	description(list(PLIST + 0140));
	poke(PLIST + 0140, w(LM_CDR_NIL, LM_DTP_SYMBOL, SYM_B));
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){array(), sym(SYM_B)}, 2) ==
	    LM_STOP_BUDGET && gave(T_WORD, 2));
	/* B has no description: NIL after the second GET. */
	setup();
	named_structure(SYM_FOO);
	description(list(PLIST + 0140));
	poke(PLIST + 0140, w(LM_CDR_NIL, LM_DTP_SYMBOL, SYM_B));
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){array(), sym(SYM_A)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	/* Element 13 NIL (System 100's DUMMY slot, PQ2): NIL. */
	setup();
	named_structure(SYM_FOO);
	description(NIL_WORD);
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){array(), sym(SYM_B)}, 2) ==
	    LM_STOP_BUDGET && gave(NIL_WORD, 2));
	setup();
	poke(ARRAY, array_header(0, 3));
	LM_CHECK(run_misc(M_TYPEP, (lm_q_t[]){array(), NIL_WORD}, 2) ==
	    LM_STOP_BUDGET && gave(T_WORD, 2));
}

/* The rows stop while NIL and T are unknown. */
LM_TEST(plist_rows_without_t_and_nil_stop)
{
	setup();
	vm.nil_known = false;
	LM_CHECK(run_misc(M_GET_2, (lm_q_t[]){sym(SYM_S), sym(SYM_B)}, 2) ==
	    LM_STOP_UNIMPLEMENTED && vm.state.sp == SP && vm.state.icount == 0);
}
